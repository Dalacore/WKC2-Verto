#pragma once
/* WKC local (world distance fix): the pure maths of the World Distance / NPC Distance settings
 * (graphics_view.cpp), kept apart so tests/graphics_view_test.cpp can check the scaling DIRECTION host-side.
 *
 * Render record of a placed instance (RUNTIME-LOD-BANDS.md 1.2): r = {near, far, e0, e1, e2}; e_b is the far edge
 * of LOD band b (band 0 = nearest, full detail). "content" P = the bands in which the instance has something to
 * draw (bit b = band b), from its items. */
#include <cstdint>

namespace wkc_view {

/* Band set of one instance, as 0x2CD994 computes it; -1 = culled by near/far. d = distance to the eye, D = view
 * depth, radius = bounding sphere radius (zero radius: the one band of the distance). */
inline int band_set(const float r[5], float d, float D, float radius) {
    if (d > r[1] || d < r[0]) return -1;
    int S = 0;
    for (int k = 0; k < 3; ++k) {
        const float e = r[2 + k];
        if (D + radius <= e && D - radius < e) { S |= 1 << k; break; }
        if (D + radius > e && D - radius < e) S |= 1 << k;
    }
    if (radius == 0.0f) {
        const float sd = d - radius;
        const int kk = sd < r[2] ? 0 : sd < r[3] ? 1 : sd < r[4] ? 2 : -1;
        if (kk >= 0) S = 1 << kk;
    }
    return S;
}

/* Does the instance draw anything with this band set? */
inline bool draws(int S, unsigned P) { return S > 0 && (unsigned(S) & P) != 0; }

inline bool scalable(float v) { return v > 0.0f && v < 1.0e30f; }

/* The record the game should use at World Distance factor k.
 * mode: bit 0 = far cull, bit 1 = band edges (WKC2_WORLD_MODE, default 3).
 * fix:  0 = every edge x k (the old, BACKWARDS behaviour: near-empty stand-ins vanish out to k*e0);
 *       2 = edge e_b moves only if band b has content;
 *       1 = as 2, and if that would still leave the instance with nothing to draw where Original draws it
 *           (d, D, radius of this frame), Original's edges for this instance (the default);
 *       3 = edge e_b moves only if bands b and b+1 both have content.
 * keep: edges that never move (bit b = e_b) -- e0 of an instance with instanced-group items (instanced_keep()).
 * Returns true when fix 1 reverted the edges. k == 1 copies the record unchanged. */
inline bool world_edges(const float before[5], unsigned P, float k, unsigned mode, unsigned fix,
                        float d, float D, float radius, float after[5], unsigned keep = 0) {
    for (int i = 0; i < 5; ++i) after[i] = before[i];
    if (k == 1.0f) return false;
    for (int i = 1; i < 5; ++i) {
        if ((i == 1 && !(mode & 1)) || (i >= 2 && !(mode & 2))) continue;
        if (!scalable(before[i])) continue;
        if (i >= 2 && (keep & (1u << (i - 2)))) continue;
        if (i >= 2 && fix) {
            const unsigned band = unsigned(i - 2);
            if (!(P & (1u << band))) continue;
            if (fix == 3 && band < 2 && !(P & (2u << band))) continue;
        }
        after[i] = before[i] * k;
    }
    for (int i = 3; i < 5; ++i)                       // keep the edges in order
        if (after[i] < after[i - 1] && scalable(before[i])) after[i] = after[i - 1];
    if (fix == 1 && (mode & 2) && draws(band_set(before, d, D, radius), P) && !draws(band_set(after, d, D, radius), P)) {
        for (int i = 2; i < 5; ++i) after[i] = before[i];
        return true;
    }
    return false;
}

/* Edges an instance keeps at Original. Items with flag bits 0-1 set are the instanced groups (trees, rocks,
 * scattered props: ~93 % of the field's instances); they are not drawn by fn_2BFA64 but by the game's own
 * pre-recorded group draws, which only ever draw a band-0 (near) piece close to the camera. Moving e0 out for them
 * puts the instance in band 0 at a distance where no band-0 piece is drawn and its far piece is switched off:
 * it disappears (measured 2026-12-01: the tree across the river at the Logic Stone vanishes at 3x with e0 moved
 * and comes back with e0 kept, while e1 can move). fix 4 (diagnostic): they keep every edge. */
inline unsigned instanced_keep(bool instanced, unsigned fix) {
    if (!instanced || fix == 0) return 0u;
    return fix == 4 ? 7u : 1u;
}

/* Vegetation (fn_2C0F7C) window far edge for band `band` with edge e_b and the next edge e_next (FLT_MAX-ish when
 * unused). veg 2: only the outermost band's far edge moves (hi = e_b*k + 20); inner rings stay. Returns the new
 * hi, or `hi` unchanged. */
inline float veg_outer_hi(unsigned band, float e_b, float e_next, float hi, float k) {
    if (k == 1.0f || band > 2) return hi;
    if (band < 2 && !(e_next >= 1.0e30f)) return hi;
    if (!scalable(e_b) || hi != float(e_b + 20.0f)) return hi;
    return float(e_b * k + 20.0f);
}

/* NPC Distance: the game's active-list radius (500) and squared release radius (530^2) at factor k. */
inline void npc_radii(float k, float& queue, float& release_sq) {
    queue = 500.0f * k;
    release_sq = 530.0f * k * 530.0f * k;
}

}  // namespace wkc_view
