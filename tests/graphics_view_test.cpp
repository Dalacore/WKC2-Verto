// WKC local (world distance fix): World Distance / NPC Distance scaling DIRECTION, host-side (graphics_view_math.h).
// Report (2026-12-01): "World distance settings is backwards Original is the furthest and as you increase it the
// distance gets closer and closer to the player character." Each step up must draw at least as far as the step
// below, for every kind of placed object, and Original must be the game's own record.
#undef NDEBUG
#include "graphics_view_math.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

using namespace wkc_view;
static int checks = 0;
#define CHECK(x) do { assert(x); ++checks; } while (0)

constexpr float BIG = 3.4e38f;
constexpr float scales[] = {1.0f, 1.5f, 2.0f, 3.0f};

// The record the game uses at factor k for an instance (the hook's fix 1 path).
static void edges(const float r[5], unsigned P, float k, float d, float D, float rad, float out[5], unsigned fix = 1) {
    world_edges(r, P, k, 3u, fix, d, D, rad, out);
}
// Draws something at view distance x (camera looking straight at it: d == D)?
static bool visible(const float r[5], unsigned P, float k, float x, float rad, unsigned fix = 1) {
    float e[5]; edges(r, P, k, x, x, rad, e, fix);
    return draws(band_set(e, x, x, rad), P);
}
// The farthest distance (1-unit steps up to 20000) at which the instance draws something.
static float reach(const float r[5], unsigned P, float k, float rad, unsigned fix = 1) {
    float last = 0.0f;
    for (float x = 1.0f; x < 20000.0f; x += 1.0f) if (visible(r, P, k, x, rad, fix)) last = x;
    return last;
}
// The farthest distance at which band 0 (full detail) is what the instance draws.
static float full_detail(const float r[5], unsigned P, float k, float rad) {
    float last = 0.0f;
    for (float x = 1.0f; x < 20000.0f; x += 1.0f) {
        float e[5]; edges(r, P, k, x, x, rad, e);
        const int S = band_set(e, x, x, rad);
        if (S > 0 && (unsigned(S) & P & 1u)) last = x;
    }
    return last;
}

int main() {
    // Shapes measured from the game's records (RUNTIME-LOD-BANDS.md 2.2: e0 = 400/500/650/800, e1 = 2000, far 3000..).
    const float lod_pair[5]   = {-1.0e6f, 3000.0f, 500.0f, BIG, BIG};      // near mesh band 0, far card band 1
    const float three_band[5] = {-1.0e6f, 6000.0f, 650.0f, 2000.0f, BIG};
    const float far_only[5]   = {-1.0e6f, 4000.0f, 400.0f, BIG, BIG};      // a stand-in: content only in band 1

    // 1. Original = the game's record, bit for bit, whatever the content.
    for (unsigned P = 0; P < 8; ++P) {
        float out[5]; const bool rev = world_edges(three_band, P, 1.0f, 3u, 1u, 900.0f, 900.0f, 30.0f, out);
        CHECK(!rev && std::memcmp(out, three_band, sizeof out) == 0);
    }

    // 2. THE BUG: with every edge x k (fix 0) a far-only stand-in vanishes out to k*e0 -- each step up draws it
    //    from FARTHER away, i.e. the visible world ends closer to the player.
    CHECK(visible(far_only, 2u, 1.0f, 700.0f, 20.0f, 0));
    CHECK(!visible(far_only, 2u, 3.0f, 700.0f, 20.0f, 0));                  // the old code: gone at 3x
    CHECK(!visible(far_only, 2u, 2.0f, 700.0f, 20.0f, 0));
    //    fixed: drawn at every setting where Original draws it.
    for (float k : scales) for (float x = 430.0f; x < 3900.0f; x += 37.0f) CHECK(visible(far_only, 2u, k, x, 20.0f));

    // 3. Each step up reaches at least as far as the step below, for every content set and record shape.
    const float* shapes[] = {lod_pair, three_band, far_only};
    for (const float* r : shapes) for (unsigned P = 1; P < 8; ++P) for (float rad : {0.0f, 20.0f}) {
        float prev = 0.0f;
        for (float k : scales) { const float now = reach(r, P, k, rad); CHECK(now >= prev); prev = now; }
    }
    //    and the far cull really moves: a normal LOD pair is drawn out to k * far.
    CHECK(reach(lod_pair, 3u, 1.0f, 20.0f) < 3001.0f && reach(lod_pair, 3u, 3.0f, 20.0f) > 8990.0f);

    // 4. Full detail goes further with each step for an instance that has a near mesh.
    {
        float prev = 0.0f;
        for (float k : scales) { const float now = full_detail(lod_pair, 3u, k, 20.0f); CHECK(now > prev); prev = now; }
        CHECK(full_detail(lod_pair, 3u, 1.0f, 20.0f) < 530.0f && full_detail(lod_pair, 3u, 3.0f, 20.0f) > 1470.0f);
    }

    // 5. Nothing the Original draws is ever lost (fix 1), any content, any distance, both radius rules.
    for (const float* r : shapes) for (unsigned P = 1; P < 8; ++P) for (float k : scales)
        for (float rad : {0.0f, 25.0f}) for (float x = 5.0f; x < 7000.0f; x += 53.0f)
            if (draws(band_set(r, x, x, rad), P)) CHECK(visible(r, P, k, x, rad));

    // 6. Edge rules: an edge with nothing below it stays; edges stay ordered; unused bands stay unused.
    {
        float out[5];
        world_edges(three_band, 2u | 4u, 3.0f, 3u, 2u, 0, 0, 0, out);        // no band-0 content
        CHECK(out[2] == 650.0f && out[3] == 6000.0f && out[1] == 18000.0f);
        world_edges(three_band, 1u | 4u, 3.0f, 3u, 2u, 0, 0, 0, out);        // band 1 empty: e1 kept but ordered
        CHECK(out[2] == 1950.0f && out[3] >= out[2]);
        world_edges(lod_pair, 7u, 2.0f, 3u, 2u, 0, 0, 0, out);
        CHECK(out[3] == BIG && out[4] == BIG && out[0] == -1.0e6f);
        world_edges(lod_pair, 7u, 2.0f, 1u, 2u, 0, 0, 0, out);               // mode 1: far cull only
        CHECK(out[1] == 6000.0f && out[2] == 500.0f);
    }

    // 6b. Instanced groups (the trees that vanished): the game draws their band-0 piece only where Original puts
    //     them in band 0, so with e0 kept they are never in band 0 farther out than Original -- and they still
    //     reach further (far cull), with every later edge moving out.
    CHECK(instanced_keep(true, 1u) == 1u && instanced_keep(false, 1u) == 0u && instanced_keep(true, 0u) == 0u);
    for (const float* r : shapes) for (float k : scales) for (float rad : {0.0f, 20.0f}) {
        float prev_reach = 0.0f;
        for (float x = 3.0f; x < 12000.0f; x += 7.0f) {
            float e[5]; world_edges(r, 7u, k, 3u, 1u, x, x, rad, e, instanced_keep(true, 1u));
            const int now = band_set(e, x, x, rad), orig = band_set(r, x, x, rad);
            if (now > 0 && (now & 1)) CHECK(orig > 0 && (orig & 1));          // band 0 only where Original has it
            if (orig > 0) CHECK(now > 0);                                         // drawn wherever Original draws
            if (now > 0) prev_reach = x;
        }
        CHECK(prev_reach >= reach(r, 7u, 1.0f, rad) - 7.0f);
    }
    {
        float e[5]; world_edges(three_band, 7u, 3.0f, 3u, 1u, 0, 0, 0, e, instanced_keep(true, 1u));
        CHECK(e[2] == 650.0f && e[3] == 6000.0f && e[1] == 18000.0f);
    }

    // 7. Vegetation (veg 2): only the outermost band's far edge moves, outward; inner rings stay.
    CHECK(veg_outer_hi(1, 300.0f, BIG, 320.0f, 3.0f) == 920.0f);
    CHECK(veg_outer_hi(0, 100.0f, 300.0f, 120.0f, 3.0f) == 120.0f);
    CHECK(veg_outer_hi(2, 900.0f, 0.0f, 920.0f, 2.0f) == 1820.0f);
    CHECK(veg_outer_hi(1, 300.0f, BIG, 320.0f, 1.0f) == 320.0f);
    CHECK(veg_outer_hi(1, 300.0f, BIG, 100000.0f, 3.0f) == 100000.0f);     // "no far edge" stays
    { float prev = 0.0f; for (float k : scales) { const float h = veg_outer_hi(1, 300.0f, BIG, 320.0f, k); CHECK(h >= prev); prev = h; } }

    // 8. NPC Distance: Original = the game's 500 / 530^2, and each step up reaches further.
    {
        float q = 0, r = 0; npc_radii(1.0f, q, r); CHECK(q == 500.0f && r == 280900.0f);
        float pq = 0, pr = 0;
        for (float k : {1.0f, 1.5f, 2.0f}) { npc_radii(k, q, r); CHECK(q > pq && r > pr && r > q * q); pq = q; pr = r; }
    }

    std::printf("graphics_view_test: %d checks passed\n", checks);
    return 0;
}
