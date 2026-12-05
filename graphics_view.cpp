#include <cstring>
#include <cstddef>
/* Field of view and world distance (v1.01 hooks installed by tools/apply_v101_view_hooks.py).
 *
 * Field of view: CCamera's projection builder (0x538548) reads the vertical FOV at camera+0x114
 * (45 degrees in the field, CAMERA_FOV_DEFAULT). For gameplay and battle cameras the field is widened
 * for that call only and restored, so CopyFrom hand-overs and event cameras keep the game's own value.
 * The widening is a ratio on tan(fov/2), so the game's own zooms (CAMERA_FOV_LIMIT 25..65) keep their
 * proportions. Event, diorama, Crystal Shot and combo cameras are left as authored.
 *
 * World distance: the map's per-instance cull and LOD band selection (0x2CD994) compare view distance
 * against a stack copy of the instance's render record {near, far, e0, e1, e2}; the copy is scaled.
 * The band clip windows (0x2D7FC0) get the same factor, so straddling meshes are clipped at the
 * moved edges. Vegetation only uses the windows, so its reach scales too.
 */
#include "ppu_recomp.h"
#include "graphics_settings.h"
#include "graphics_view_math.h"   // WKC local (world distance fix)
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <mutex>
#include <string>

namespace {
// Diagnostics go to WKC2_VIEW_LOG_FILE when set (player-mode runs discard stderr), else stderr.
FILE* view_out() {
    static FILE* f = [] { const char* p = std::getenv("WKC2_VIEW_LOG_FILE"); FILE* o = p && *p ? std::fopen(p, "a") : nullptr; if (o) std::setvbuf(o, nullptr, _IONBF, 0); return o ? o : stderr; }();
    return f;
}
}
namespace {
// vptr = vtable + 8 (intel/data/vtable_index.json, v1.01).
struct CameraClass { uint32_t vtable; const char* name; bool gameplay; };
constexpr CameraClass camera_classes[] = {
    {0x135d5f0, "CGameCamera", true},        {0x135d2f0, "CChaseCamera", true},
    {0x135d370, "CCollidableCamera", true},  {0x135d188, "CBattleCamera", true},
    {0x135d770, "CWKBattleCamera", true},    {0x135d6f0, "CSubjectiveCamera", true},
    {0x135d228, "CCamera", false},           {0x135d3f0, "CComboCamera", false},
    {0x135d470, "CCrystalShotCamera", false},{0x135d4f0, "CDioramaCamera", false},
    {0x135cc68, "CEventCamera", false},      {0x135ccf0, "CEventCameraMotion", false},
    {0x135d570, "CFreeCamera", false},       {0x135d670, "CManualEventCamera", false},
};
constexpr float original_fov_degrees = 45.0f;
constexpr float field_of_view_degrees[] = {45.0f, 50.0f, 55.0f, 60.0f, 65.0f, 70.0f};
constexpr float world_distance_scales[] = {1.0f, 1.5f, 2.0f, 3.0f};

std::atomic<float> world_scale{1.0f};
float env_float(const char* name, float fallback) {
    const char* v = std::getenv(name);
    if (!v || !*v) return fallback;
    const float f = float(std::atof(v));
    return f > 0.0f ? f : fallback;
}
bool log_enabled() { static const bool on = std::getenv("WKC2_VIEW_LOG") && *std::getenv("WKC2_VIEW_LOG") == '1'; return on; }
float f32(uint32_t address) { return std::bit_cast<float>(uint32_t(vm_read32(address))); }

const CameraClass* camera_class(uint32_t camera) {
    const uint32_t vtable = uint32_t(vm_read32(camera)) - 8;
    for (const auto& c : camera_classes) if (c.vtable == vtable) return &c;
    return nullptr;
}

void log_camera(uint32_t camera, const CameraClass* c, float fov, float used) {
    if (!log_enabled()) return;
    static std::mutex m; static uint32_t seen[64][2]; static unsigned count = 0, lines = 0;
    const std::lock_guard lock(m);
    const uint32_t vtable = uint32_t(vm_read32(camera)) - 8, key = std::bit_cast<uint32_t>(fov);
    for (unsigned i = 0; i < count; ++i) if (seen[i][0] == vtable && seen[i][1] == key) return;
    if (count < 64) { seen[count][0] = vtable; seen[count][1] = key; ++count; }
    if (lines++ > 200) return;
    std::fprintf(view_out(), "[view] camera %08x %s fov %.2f deg -> %.2f, aspect %.3f, near %.2f, far %.0f, world x%.2f\n",
        camera, c ? c->name : "(unknown class)", fov * 57.29578f, used * 57.29578f,
        f32(camera + 0x118), f32(camera + 0x11c), f32(camera + 0x120), world_scale.load(std::memory_order_relaxed));
}
}

/* What the factor moves (WKC2_WORLD_MODE for tests): bit 0 the whole-instance far cull, bit 1 the
 * LOD band edges of placed objects (selection + their clip windows), bit 2 the vegetation windows. */
/* WKC local (world distance fix): test control file WKC2_VIEW_FILE ("world <x>", "mode <n>", "npc <x>", one per
 * line, polled ~twice a second) so one launch can compare every setting from the same spot. */
std::atomic<unsigned> world_mode_live{~0u};
std::atomic<float> world_live{0.0f}, npc_live{0.0f};
std::atomic<unsigned> world_fix_live{~0u}, world_veg_live{~0u};
unsigned world_mode() {
    static const unsigned mode = [] { const char* v = std::getenv("WKC2_WORLD_MODE"); return v && *v ? unsigned(std::atoi(v)) : 3u; }();
    const unsigned live = world_mode_live.load(std::memory_order_relaxed);
    return live != ~0u ? live : mode;
}
void view_file_poll() {
    static const char* path = [] { const char* p = std::getenv("WKC2_VIEW_FILE"); return p && *p ? p : nullptr; }();
    if (!path) return;
    static std::atomic<unsigned> calls{0};
    if (calls.fetch_add(1, std::memory_order_relaxed) % 30) return;
    FILE* f = std::fopen(path, "rb");
    if (!f) return;
    char line[128];
    while (std::fgets(line, sizeof line, f)) {
        float v = 0.0f; unsigned m = 0;
        if (std::sscanf(line, "world %f", &v) == 1) world_live.store(v, std::memory_order_relaxed);
        else if (std::sscanf(line, "mode %u", &m) == 1) world_mode_live.store(m, std::memory_order_relaxed);
        else if (std::sscanf(line, "npc %f", &v) == 1) npc_live.store(v, std::memory_order_relaxed);
        else if (std::sscanf(line, "fix %u", &m) == 1) world_fix_live.store(m, std::memory_order_relaxed);
        else if (std::sscanf(line, "veg %u", &m) == 1) world_veg_live.store(m, std::memory_order_relaxed);
    }
    std::fclose(f);
}
/* WKC local (world distance fix) diagnostics: the placed-object clip windows and the draw list they go into. */
struct WindowStats { unsigned calls, scaled, list_full, missing, veg_scaled; uint32_t min_room, max_count, max_cap, scratch_max; };
WindowStats window_stats{0, 0, 0, 0, 0, ~0u, 0, 0, 0};
/* WKC local (world distance fix): the edges 0x2CD994 used for each instance this frame, for its clip windows
 * in fn_2BFA64 (same PPU thread; direct-mapped by instance address, a collision only costs a lookup miss). */
struct EdgeEntry { uint32_t inst; float orig[3], used[3]; };
EdgeEntry edge_table[1u << 15];
EdgeEntry* edge_slot(uint32_t inst) { return &edge_table[(inst >> 3) & ((1u << 15) - 1)]; }
const EdgeEntry* edge_lookup(uint32_t inst) { const EdgeEntry* e = edge_slot(inst); return e->inst == inst ? e : nullptr; }
unsigned world_veg() {
    static const unsigned env = [] { const char* v = std::getenv("WKC2_WORLD_VEG"); return v && *v ? unsigned(std::atoi(v)) : 2u; }();
    const unsigned live = world_veg_live.load(std::memory_order_relaxed);
    return live != ~0u ? live : env;
}
constexpr uint32_t object_window_caller = 0x002BFF64;   // fn_2BFA64 (placed objects)

using wkc_view::band_set;
struct WorldStats { unsigned instances, shown_before, shown_after, bands_changed, blanked, kept, by_content[8], fixed, instanced; };
WorldStats world_stats{};
std::atomic<unsigned> world_frames{0};
/* WKC local (world distance fix): which bands of an instance have something to draw. 0x2CD994 keeps the
 * instance's items as three groups of 8-byte records (bases on its stack at +0x7C/+0x80/+0x84; first item u16 at
 * inst+0x12+2g, count u16 at inst+0x18+2g); an item's u16 at +6 holds its class's band set in bits 2-4 and the band
 * it was emitted for in bits 5-6 (RUNTIME-LOD-BANDS.md 1.1). fn_2BFA64 draws an item only on a band of the
 * instance's set that is its own and in its class, so the instance draws something in band b only if such an
 * item exists. */
unsigned instance_bands(const ppu_context* ctx) {
    const uint32_t inst = uint32_t(ctx->gpr[3]), sp = uint32_t(ctx->gpr[1]);
    unsigned P = 0;
    for (uint32_t g = 0; g < 3; ++g) {
        const uint32_t base = uint32_t(vm_read32(sp + 0x7C + 4 * g));
        const uint32_t first = vm_read16(inst + 0x12 + 2 * g), count = vm_read16(inst + 0x18 + 2 * g);
        if (!base || !count) continue;
        for (uint32_t i = 0; i < count && i < 4096; ++i) {
            const uint32_t flags = vm_read16(base + 8 * (first + i) + 6);
            P |= ((flags >> 2) & 7u) & (1u << ((flags >> 5) & 3u));
            if (flags & 3u) P |= 8u;                       // an instanced-group item (drawn outside fn_2BFA64)
        }
    }
    return P;
}
unsigned world_fix() {
    static const unsigned env = [] { const char* v = std::getenv("WKC2_WORLD_FIX"); return v && *v ? unsigned(std::atoi(v)) : 1u; }();
    const unsigned live = world_fix_live.load(std::memory_order_relaxed);
    return live != ~0u ? live : env;
}

/* Called once per projection build (a few per frame): refreshes the live settings, then widens. */
extern "C" int wkc2_view_projection_begin(uint32_t camera, uint32_t* saved) {
    const auto s = wkc::graphics_snapshot();
    static const float env_fov = env_float("WKC2_FOV", 0.0f), env_world = env_float("WKC2_WORLD_DISTANCE", 0.0f);
    view_file_poll();
    const float live = world_live.load(std::memory_order_relaxed);
    const float world = live > 0.0f ? live : env_world > 0.0f ? env_world
        : world_distance_scales[s.world_distance < 4 ? s.world_distance : 0];
    world_scale.store(world, std::memory_order_relaxed);
    if (log_enabled() && (world_frames.fetch_add(1, std::memory_order_relaxed) % 600) == 599 && world_stats.instances) {
        std::fprintf(view_out(), "[view] world x%.2f mode %u: %u instance tests, shown %u -> %u, band set changed %u\n",
            world, world_mode(), world_stats.instances, world_stats.shown_before, world_stats.shown_after, world_stats.bands_changed);
        std::fprintf(view_out(), "[view]   fix %u: drawn where Original draws nothing %u, BLANKED where Original draws %u, reverted %u; instances by bands with content {-,0,1,01,2,02,12,012}: %u %u %u %u %u %u %u %u\n",
            world_fix(), world_stats.kept, world_stats.blanked, world_stats.fixed, world_stats.by_content[0], world_stats.by_content[1], world_stats.by_content[2],
            world_stats.by_content[3], world_stats.by_content[4], world_stats.by_content[5], world_stats.by_content[6], world_stats.by_content[7]);
        std::fprintf(view_out(), "[view]   instances with instanced-group items: %u\n", world_stats.instanced);
        const WindowStats w = window_stats;
        std::fprintf(view_out(), "[view] object windows: %u calls, %u moved, %u without an edge entry, %u with the draw list FULL; list count max %u cap max %u, min room %u; window scratch max %u; veg %u: %u outer edges moved\n",
            w.calls, w.scaled, w.missing, w.list_full, w.max_count, w.max_cap, w.min_room == ~0u ? 0u : w.min_room, w.scratch_max, world_veg(), w.veg_scaled);
        world_stats = {};
        window_stats = {0, 0, 0, 0, 0, ~0u, 0, 0, 0};
    }
    const float target = env_fov > 0.0f ? env_fov
        : field_of_view_degrees[s.field_of_view < 6 ? s.field_of_view : 0];
    const CameraClass* c = camera_class(camera);
    const float fov = f32(camera + 0x114);
    if (target == original_fov_degrees || !c || !c->gameplay || !(fov > 0.0f && fov < 3.0f)) {
        log_camera(camera, c, fov, fov);
        return 0;
    }
    const float ratio = std::tan(target * 0.5f * 0.0174532925f) / std::tan(original_fov_degrees * 0.5f * 0.0174532925f);
    const float wide = 2.0f * std::atan(std::tan(fov * 0.5f) * ratio);
    log_camera(camera, c, fov, wide);
    *saved = uint32_t(vm_read32(camera + 0x114));
    vm_write32(camera + 0x114, std::bit_cast<uint32_t>(wide));
    return 1;
}

extern "C" void wkc2_view_projection_end(uint32_t camera, uint32_t saved) {
    vm_write32(camera + 0x114, saved);
}

/* Inside 0x2CD994, right after the copy of an instance's render record {near, far, e0, e1, e2} to the
 * stack (r11). Positive finite thresholds scale; the "no near cull" -1e6 and FLT_MAX "unused band"
 * slots stay. r6+0x48 = instance position, f31/f30/f29 = eye x/y/z, f28/f27/f26 = forward x/y/z,
 * f8 = radius, r22 = pass (0 = main), r3 = the instance.
 *
 * WKC local (world distance fix). Scaling every band edge made the setting work BACKWARDS (report 2026-12-01:
 * "Original is the furthest and as you increase it the distance gets closer"). Measured at the Logic Stone
 * (measured): ~93 % of the field's instances are INSTANCED GROUPS (item flag bits 0-1; trees,
 * rocks, scattered props). fn_2BFA64 skips them; the game draws them through its own pre-recorded group draws,
 * which draw a band-0 (near) piece only close to the camera. With e0 x k such an instance is put in band 0 out
 * to k*e0: its far piece is switched off and no near piece is drawn -- it disappears, and the ring of missing
 * scenery grows with the setting (the tree across the river and the far tree line: gone at 3x with e0 moved,
 * back with e0 kept; draw lists never full, max ~670 of 5120). The fix (WKC2_WORLD_FIX, default 1):
 *   - the far cull moves (k * far) for every instance: more of the world is drawn further away;
 *   - instanced groups keep e0 (their near/far switch stays the game's own), their later edges move;
 *   - other instances (drawn by fn_2BFA64, which does its own band test) move an edge only if the instance has
 *     something to draw below it, and never end up with nothing where Original draws something;
 *   - their clip windows use exactly those edges (edge_table).
 * fix 0 = the old behaviour, 2 = content rule without the revert, 3 = only edges between two bands with content,
 * 4 = instanced groups keep every edge (diagnostics). */
extern "C" void wkc2_view_scale_record(ppu_context* ctx) {
    const float k = world_scale.load(std::memory_order_relaxed);
    if ((ctx->gpr[22] & 0xFF) != 0) return;             // shadow pass: 0x2CD994 overwrites far + edges with 100000
    const bool stats = log_enabled();
    if (k == 1.0f && !stats) return;                    // Original: the game's own record, untouched
    const uint32_t record = uint32_t(ctx->gpr[11]);
    float before[5], after[5];
    for (uint32_t i = 0; i < 5; ++i) before[i] = after[i] = f32(record + 4 * i);
    const unsigned mode = world_mode(), fix = world_fix();
    unsigned P = 7u;
    if (k != 1.0f && (mode & 2) && (fix || stats)) P = instance_bands(ctx);
    float d = 0.0f, D = 0.0f, radius = 0.0f;
    const auto measure = [&] {
        const uint32_t pos = uint32_t(ctx->gpr[6] + 0x48);
        const float x = f32(pos) - float(ctx->fpr[31]), y = f32(pos + 4) - float(ctx->fpr[30]), z = f32(pos + 8) - float(ctx->fpr[29]);
        d = std::sqrt(x * x + y * y + z * z);
        D = float(ctx->fpr[28]) * x + float(ctx->fpr[27]) * y + float(ctx->fpr[26]) * z;
        radius = float(ctx->fpr[8]);
    };
    bool measured = false;
    if (k != 1.0f) {
        if ((fix == 1 || fix == 4) && (mode & 2)) { measure(); measured = true; }
        const unsigned keep = wkc_view::instanced_keep((P & 8u) != 0, fix) | ((mode >> 3) & 7u);   // mode bits 3-5: diagnostics
        if (wkc_view::world_edges(before, P & 7u, k, mode, fix == 4 ? 1u : fix, d, D, radius, after, keep) && stats) ++world_stats.fixed;
        for (uint32_t i = 1; i < 5; ++i)
            if (after[i] != before[i]) vm_write32(record + 4 * i, std::bit_cast<uint32_t>(after[i]));
        if (mode & 2) {
            EdgeEntry* e = edge_slot(uint32_t(ctx->gpr[3]));
            e->inst = uint32_t(ctx->gpr[3]);
            for (int j = 0; j < 3; ++j) { e->orig[j] = before[2 + j]; e->used[j] = after[2 + j]; }
        }
    }
    if (!stats) return;
    if (!measured) measure();
    const int b = band_set(before, d, D, radius), a = band_set(after, d, D, radius);
    ++world_stats.instances;
    world_stats.shown_before += b > 0; world_stats.shown_after += a > 0;
    world_stats.bands_changed += a != b;
    if (k != 1.0f && (mode & 2)) {
        ++world_stats.by_content[P & 7u];
        if (P & 8u) ++world_stats.instanced;
        if (b > 0 && (unsigned(b) & P) && !(a > 0 && (unsigned(a) & P))) ++world_stats.blanked;
        if (!(b > 0 && (unsigned(b) & P)) && a > 0 && (unsigned(a) & P)) ++world_stats.kept;
    }
}

/* Band window in view distance: lo is the camera near plane (1.0) for band 0 and stays; hi is the
 * band's far edge + 20.
 * WKC local (world distance fix): placed objects (fn_2BFA64, r20 = the instance, r27 = its render record) get
 * exactly the edges 0x2CD994 chose for that instance this frame (edge_table), so a straddling instance is clipped
 * where it was selected; vegetation (fn_2C0F7C, r26 = band, r15 -> this band's edge in the group record) by
 * WKC2_WORLD_VEG: 0 = Original windows, 1 = every edge (the old bit-2 mode: empties grass rings near the camera),
 * 2 = only the far edge of the outermost band, so grass reaches further and no inner ring moves. */
extern "C" void wkc2_view_band_window(double* lo, double* hi, uint32_t caller) {
    const float k = world_scale.load(std::memory_order_relaxed);
    // lo is &ctx->fpr[5] (the wrapper passes &ctx->fpr[5], &ctx->fpr[6]).
    const ppu_context* ctx = reinterpret_cast<const ppu_context*>(reinterpret_cast<const char*>(lo) - offsetof(ppu_context, fpr) - 5 * sizeof(double));
    if (log_enabled() && caller == object_window_caller) {
        // the caller's r29 is the draw list {+4 count, +8 capacity} the window goes into.
        const uint32_t list = uint32_t(ctx->gpr[29]), count = uint32_t(vm_read32(list + 4)), cap = uint32_t(vm_read32(list + 8));
        const uint32_t scratch = uint32_t(vm_read32(0x014E1CA0 + 4));
        ++window_stats.calls;
        if (count >= cap) ++window_stats.list_full;
        window_stats.max_count = std::max(window_stats.max_count, count);
        window_stats.max_cap = std::max(window_stats.max_cap, cap);
        if (cap >= count) window_stats.min_room = std::min(window_stats.min_room, cap - count);
        window_stats.scratch_max = std::max(window_stats.scratch_max, scratch);
    }
    if (k == 1.0f) return;                              // Original: the game's own window
    const unsigned mode = world_mode();
    if (caller == object_window_caller) {
        if (!(mode & 2u)) return;
        if (world_fix() == 0) {                          // the old behaviour (diagnostics only)
            if (*lo > 1.0 && *lo < 1.0e30) *lo = double(float(*lo * k));
            if (*hi > 1.0 && *hi < 1.0e30) *hi = double(float(*hi * k));
            return;
        }
        const EdgeEntry* e = edge_lookup(uint32_t(ctx->gpr[20]));
        if (!e) { if (log_enabled()) ++window_stats.missing; return; }
        const float l = float(*lo), h = float(*hi);
        for (int b = 0; b < 3; ++b) {
            if (l == e->orig[b] && b < 2) *lo = double(e->used[b]);                    // lo of band b+1 = e_b
            if (h == float(e->orig[b] + 20.0f)) *hi = double(float(e->used[b] + 20.0f)); // hi of band b = e_b + 20
        }
        if (log_enabled() && (float(*lo) != l || float(*hi) != h)) ++window_stats.scaled;
        return;
    }
    const unsigned veg = world_veg();
    if (!veg && !(mode & 4u)) return;
    if (veg == 1 || (!veg && (mode & 4u))) {
        if (*lo > 1.0 && *lo < 1.0e30) *lo = double(float(*lo * k));
        if (*hi > 1.0 && *hi < 1.0e30) *hi = double(float(*hi * k));
        return;
    }
    // veg 2: the outermost band's far edge only (its next edge unused, or band 2); 100000 = "no far edge" stays.
    const uint32_t band = uint32_t(ctx->gpr[26]), edge = uint32_t(ctx->gpr[15]);
    if (band > 2) return;
    const float h = float(*hi), moved = wkc_view::veg_outer_hi(band, f32(edge), band < 2 ? f32(edge + 4) : 3.0e38f, h, k);
    if (moved == h) return;
    *hi = double(moved);
    if (log_enabled()) ++window_stats.veg_scaled;
}

/* NPC distance. CNPCManager (step 0x21FF98, pre-draw 0x21B114) holds every placed NPC of the area in
 * 0x180-byte slots (s16 count at mgr+0x118, from mgr+0x190); +0xC8 = squared horizontal distance from the
 * player to the NPC's home position (0x215B68). Each pre-draw, 0x214CA8 puts an NPC on the active list
 * (pointers at mgr+0x1D194, u16 count at mgr+0x1D254; sorted by distance, 48 entries, the farthest is
 * evicted when full) when it is within TOC-0x4740 = 500 units; 0x2155B0 takes it off beyond
 * sqrt(TOC-0x4888) = 530 units. Only NPCs on the list are created and drawn. The setting rewrites those two
 * TOC constants (v1.01 TOC 0x013F9858; read only by the NPC code -- the one other reference, in the
 * 0x900000 band, reads them as pointers under a different TOC). WKC2_NPC_LOG=1 prints the live picture. */
namespace {
constexpr uint32_t npc_queue_radius = 0x013F9858 - 0x4740;      // 500.0
constexpr uint32_t npc_release_radius_sq = 0x013F9858 - 0x4888; // 280900.0 = 530^2
constexpr float npc_scales[] = {1.0f, 1.5f, 2.0f};
bool npc_log() { static const bool on = std::getenv("WKC2_NPC_LOG") && *std::getenv("WKC2_NPC_LOG") == '1'; return on; }
bool npc_constants_checked = false, npc_constants_ok = false;
}
extern "C" void wkc2_npc_step(uint32_t manager) {
    // Guard: only touch the constants if they still hold the shipped values (or ours).
    static float applied = 1.0f;
    if (!npc_constants_checked) {
        npc_constants_checked = true;
        npc_constants_ok = f32(npc_queue_radius) == 500.0f && f32(npc_release_radius_sq) == 280900.0f;
        if (!npc_constants_ok) std::fprintf(view_out(), "[npc] distance constants not as expected (%f, %f): NPC Distance disabled\n",
            f32(npc_queue_radius), f32(npc_release_radius_sq));
    }
    static unsigned steps = 0;
    ++steps;
    if (npc_constants_ok && (steps % 30) == 1) {
        static const float env = env_float("WKC2_NPC_DISTANCE", 0.0f);
        const unsigned choice = wkc::graphics_snapshot().npc_distance;
        const float live = npc_live.load(std::memory_order_relaxed);   // WKC local (world distance fix): test control file
        const float k = live > 0.0f ? live : env > 0.0f ? env : npc_scales[choice < 3 ? choice : 0];
        if (k != applied) {
            float queue = 0.0f, release_sq = 0.0f;
            wkc_view::npc_radii(k, queue, release_sq);
            vm_write32(npc_queue_radius, std::bit_cast<uint32_t>(queue));
            vm_write32(npc_release_radius_sq, std::bit_cast<uint32_t>(release_sq));
            applied = k;
            if (npc_log()) std::fprintf(view_out(), "[npc] distance x%.2f: queue %.0f, release %.0f\n", k, 500.0f * k, 530.0f * k);
        }
    }
    if (!npc_log() || (steps % 150)) return;
    const int slots = int16_t(vm_read16(manager + 0x118));
    const unsigned listed = vm_read16(manager + 0x1D254);
    float list_far = 0;
    for (unsigned i = 0; i < listed && i < 48; ++i) {
        const uint32_t npc = uint32_t(vm_read32(manager + 0x1D194 + 4 * i));
        if (npc) list_far = std::max(list_far, std::sqrt(std::max(0.0f, f32(npc + 0xC8))));
    }
    unsigned within[4] = {};   // slots within 500 / 750 / 1000 / 1500 units
    for (int i = 0; i < slots && i < 512; ++i) {
        const float d = std::sqrt(std::max(0.0f, f32(manager + 0x190 + uint32_t(i) * 0x180 + 0xC8)));
        within[0] += d <= 500; within[1] += d <= 750; within[2] += d <= 1000; within[3] += d <= 1500;
    }
    std::fprintf(view_out(), "[npc] x%.2f: %d placed, %u on the active list (farthest %.0f); placed within 500/750/1000/1500: %u/%u/%u/%u\n",
        applied, slots, listed, list_far, within[0], within[1], within[2], within[3]);
}

/* Character detail (the "clothes vanish in town" fix). Characters have two ways into reduced
 * drawing: the detail level in model+0x2C0 bits 38-41 (0 = full .. 4, from the camera distance) and
 * the alternate-part mask model+0x2E8 (0x47E when the camera is close behind and above). In this port
 * a character drawn either way loses parts -- cloak and hair vanish, the torso turns flat grey or
 * disappears -- and in Balandor's streets a walking character is in that state most of the time.
 * Before each part walk (0x1AF270) both are set to zero and left so until the game recomputes them.
 * Measured 2026-11-23: narrower versions (only
 * at the level's source, only the mask, or restoring both after the walk) still lose parts.
 * Since 2026-11-24 this is off (see below): WKC2_CHARACTER_LOD=0 turns it on. */
extern "C" void wkc2_character_full_detail(uint32_t model) {
    /* 2026-11-24: the parts vanished because the Vulkan backend ran out of pipeline slots (512;
     * rsx_vulkan_backend.c VK_ENG_MAX_PIPE, now 4096): the reduced meshes' pipelines, created
     * while walking through town, failed and their draws were dropped for the rest of the session.
     * With that fixed the game's own selection draws correctly and saves ~2.5 ms a frame in
     * Balandor. WKC2_CHARACTER_LOD=0 forces full detail as before. */
    static const bool original = !(std::getenv("WKC2_CHARACTER_LOD") && *std::getenv("WKC2_CHARACTER_LOD") == '0');
    /* Diagnostic: WKC2_CHARACTER_FORCE=<hex mask>[,<level>] puts every character on the alternate set of
     * those parts (model+0x2E8) and that detail level, so the reduced drawing can be reproduced anywhere. */
    static const long force_mask = [] { const char* e = std::getenv("WKC2_CHARACTER_FORCE"); return e ? std::strtol(e, nullptr, 16) : -1L; }();
    static const unsigned force_level = [] { const char* e = std::getenv("WKC2_CHARACTER_FORCE"); const char* c = e ? std::strchr(e, ',') : nullptr; return c ? unsigned(std::atoi(c + 1)) & 15u : 0u; }();
    if (force_mask >= 0 && model) {
        const uint32_t word = uint32_t(vm_read32(model + 0x2C0));
        vm_write32(model + 0x2C0, (word & ~(0xFu << 6)) | (force_level << 6));
        vm_write32(model + 0x2E8, uint32_t(force_mask));
        return;
    }
    if (original || !model) return;
    constexpr uint32_t level_bits = 0xFu << 6;   // u64 bits 38-41 = bits 6-9 of the word at +0x2C0
    const uint32_t word = uint32_t(vm_read32(model + 0x2C0));
    if (word & level_bits) vm_write32(model + 0x2C0, word & ~level_bits);
    if (vm_read32(model + 0x2E8)) vm_write32(model + 0x2E8, 0);
}

/* Profile-guided optimisation (build_v101.ps1 -Pgo gen only). The test scripts end a run with
 * taskkill /F, which skips the instrumented runtime's write at exit, so the counters are saved on
 * demand instead: while the file named by WKC_PGO_DUMP exists, the counters so far are written to
 * LLVM_PROFILE_FILE (each write replaces the last; counts are cumulative) and the file is deleted. */
#ifdef WKC_PGO_GEN
#include <windows.h>
extern "C" int __llvm_profile_write_file(void);
namespace {
DWORD WINAPI wkc_pgo_dump_thread(LPVOID) {
    const char* trigger = std::getenv("WKC_PGO_DUMP");
    if (!trigger || !*trigger) return 0;
    for (;;) {
        Sleep(500);
        if (GetFileAttributesA(trigger) == INVALID_FILE_ATTRIBUTES) continue;
        const int rc = __llvm_profile_write_file();
        std::fprintf(stderr, "[pgo] profile written (rc=%d)\n", rc);
        DeleteFileA(trigger);
    }
}
struct WkcPgoInit { WkcPgoInit() { CreateThread(nullptr, 0, wkc_pgo_dump_thread, nullptr, 0, nullptr); } } s_wkc_pgo_init;
}
#endif
