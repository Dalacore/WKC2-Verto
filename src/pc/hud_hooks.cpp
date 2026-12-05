/* WKC local (hotbar P6): the HUD editor's guest side (game thread). Installed into the v1.01 lifted code by
 * tools/apply_v101_input_hooks.py (P6 section). Model, ini and editor maths: libs/input/pc_hud.c.
 *
 *  SCOPES   Every frame binding of the game's app unit is called by RunFrame func_009BA15C through ONE indirect call
 *           (r31 = the binding record, u16 id at +0). The hook pushes an element scope by the binding's id around that
 *           call (minimap 0x1836, quest info 0x1894, target window 0x1880, message window 0x1871, loading mark 0x18B3,
 *           network icon 0x18C7, the battle bar 0x183C as a container, the full-screen menus as MENU, every other binding
 *           as NONE). Functions inside a binding are wrapped (the lifted function renamed, a wrapper with its old name
 *           pushes the scope, calls it and drains its tail calls, then pops):
 *              0x7FBD8C chat window, 0x8069E8 Live Log (both under DrawChatMenu), 0x8D3A4C quest info,
 *              0x8A76F8 the target menu's world overheads (NONE: they never follow the window), inside it
 *              0x8A689C one name per character (world), 0x8A2FB0 the cursor over the target (world),
 *              0x8A4E1C the party list (tail-called by 0x8A76F8), 0x68FFB8 one damage popup (world),
 *              0x518354 CEventMapCaption::vf12 (area caption),
 *              0x5204C one layout node: inside the battle bar container the node's top group in battle14 picks the
 *                      element (63 command circle, 64 AC gauge, 35 + 79 command bar + cursors, 120 directive ring).
 *  FLUSH    func_000D19D4 (renderer, builder) copies the 2D builder into the deferred draw list: its wrapper transforms
 *           the builder's four corners (x[4] +0x00, y[4] +0x10, normalised device coords) by the active scope's element
 *           and multiplies the corner alphas (+0x5C + 0x10 i) by its opacity; hidden = the four corners collapsed (no
 *           area). The original values are written back right after the copy, so nothing persists. The untransformed
 *           corners are also measured: each element's rect this frame (the editor's boxes).
 *  OPTIONS  the game's own display options (CGDDSystemStatus D block): read every 15 frames, written on request the way
 *           the game's own Game Settings / Text Settings panels write them (bits + live objects + the game's
 *           "ExecAutoSave" flag).
 *  STATE    WKC_STATE_FILE=<path>: a few facts for the test routes (input context slot, battle, target kind, menu focus
 *           and cursor row, bindings drawn) every 200 ms -- scripts press nothing unless the state says where they are. */
#include "ppu_recomp.h"
#include "pc_input.h"
#include "pc_hotbar.h"
#include "pc_hud.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#ifdef _WIN32
#include <windows.h>
#endif

extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
extern void func_0068CD7C(ppu_context*);
extern void func_00806964(ppu_context*);
extern void func_00806C8C(ppu_context*);
extern void func_0080614C(ppu_context*);
extern void func_00076A8C(ppu_context*);
extern void func_003E20F0(ppu_context*);
extern "C" int wkc2_menu_focus_info(char* cls, int n, int* col, int* row, double* age_ms);   /* mouse_hooks.cpp */

namespace {
constexpr uint32_t kTOC = 0x013F9858u;
constexpr uint32_t kGame = 0x014FB0FCu;
constexpr uint32_t kApp = 0x014A5730u;
bool ok_ptr(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u; }
uint32_t r32(uint32_t a) { return ok_ptr(a) ? (uint32_t)vm_read32(a) : 0; }
uint16_t r16(uint32_t a) { return ok_ptr(a) ? (uint16_t)vm_read16(a) : 0; }
uint8_t r8(uint32_t a) { return ok_ptr(a) ? (uint8_t)vm_read8(a) : 0; }
float rf(uint32_t a) { const uint32_t v = (uint32_t)vm_read32(a); float f; std::memcpy(&f, &v, 4); return f; }
void wf(uint32_t a, float f) { uint32_t v; std::memcpy(&v, &f, 4); vm_write32(a, v); }
double now_ms() {
#ifdef _WIN32
    static LARGE_INTEGER f = {}; if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER c; QueryPerformanceCounter(&c); return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
#else
    return 0;
#endif
}
bool g_log = false;
#define DLOG(...) do { if (g_log) { std::printf("[hud] " __VA_ARGS__); std::fflush(stdout); } } while (0)

uint32_t call(ppu_context* src, void (*fn)(ppu_context*), uint32_t a, uint32_t b = 0, uint32_t c = 0, uint32_t d = 0, uint32_t e = 0, uint32_t f = 0) {
    ppu_context n = *src;
    n.gpr[2] = kTOC;
    n.gpr[3] = a; n.gpr[4] = b; n.gpr[5] = c; n.gpr[6] = d; n.gpr[7] = e; n.gpr[8] = f;
    n.gpr[1] = src->gpr[1] - 0x400;
    const auto outer = g_trampoline_fn; g_trampoline_fn = nullptr;
    fn(&n);
    while (g_trampoline_fn) { const auto next = g_trampoline_fn; g_trampoline_fn = nullptr; next(&n); }
    g_trampoline_fn = outer;
    return (uint32_t)n.gpr[3];
}

/* ---------------------------------------------------------------- scopes */
enum Kind : uint8_t { K_NONE = 0, K_ELEM = 1, K_BATTLE = 2, K_MENU = 3 };
struct Scope { int16_t elem; uint8_t kind; uint8_t anchored; float acx, acy; uint16_t bind; uint32_t layout; };
constexpr int kDepth = 32;
PPU_THREAD_LOCAL Scope t_stack[kDepth];
PPU_THREAD_LOCAL int t_depth;
int push(uint8_t kind, int elem) {
    if (t_depth >= kDepth) return -1;
    Scope& s = t_stack[t_depth]; s.kind = kind; s.elem = (int16_t)elem; s.anchored = 0; s.acx = s.acy = 0;
    s.bind = t_depth ? t_stack[t_depth - 1].bind : 0; s.layout = t_depth ? t_stack[t_depth - 1].layout : 0;
    return t_depth++;
}
void pop(int tok) { if (tok >= 0 && tok < t_depth + 1) t_depth = tok; }

/* the layout the game uses (copied from the overlay on the game thread) */
PhdLayout g_lay; uint32_t g_ver = 0; bool g_ident[PHD_COUNT]; bool g_have = false; float g_menu = 1.0f;
void take_layout() {
    PhdLayout l;
    if (phd_take(&l, &g_ver)) {
        g_lay = l; g_have = true;
        for (int e = 0; e < PHD_COUNT; e++) g_ident[e] = phd_xf_is_identity(&g_lay.e[e]);
    }
    g_menu = phd_menu_scale() / 100.0f;
}
/* measured rects this frame (untransformed) */
float g_acc[PHD_COUNT][4]; uint32_t g_acc_mask = 0;
float g_mm[256][4]; int g_nmm = 0;   /* the minimap's quads this frame */
void minimap_box() {   /* median of the quad centres, then the union of the quads within 150 px of it */
    if (!g_nmm) return;
    float cx[256], cy[256];
    for (int i = 0; i < g_nmm; i++) { cx[i] = (g_mm[i][0] + g_mm[i][2]) * 0.5f; cy[i] = (g_mm[i][1] + g_mm[i][3]) * 0.5f; }
    std::nth_element(cx, cx + g_nmm / 2, cx + g_nmm); std::nth_element(cy, cy + g_nmm / 2, cy + g_nmm);
    const float mx = cx[g_nmm / 2], my = cy[g_nmm / 2];
    float r[4] = {1e9f, 1e9f, -1e9f, -1e9f}; int n = 0;
    for (int i = 0; i < g_nmm; i++) {
        const float qx = (g_mm[i][0] + g_mm[i][2]) * 0.5f, qy = (g_mm[i][1] + g_mm[i][3]) * 0.5f;
        if (std::fabs(qx - mx) > 150.0f || std::fabs(qy - my) > 150.0f) continue;
        r[0] = std::fmin(r[0], g_mm[i][0]); r[1] = std::fmin(r[1], g_mm[i][1]); r[2] = std::fmax(r[2], g_mm[i][2]); r[3] = std::fmax(r[3], g_mm[i][3]); n++;
    }
    if (n) { std::memcpy(g_acc[PHD_MINIMAP], r, sizeof r); g_acc_mask |= 1u << PHD_MINIMAP; }
    g_nmm = 0;
}
/* bindings seen this frame (for the state file) */
uint16_t g_binds[192]; int g_nbinds = 0; uint16_t g_last_binds[192]; int g_last_nbinds = 0;
bool g_menu_drawn = false, g_menu_drawn_last = false;
unsigned g_frame = 0;
/* NDC <-> game space: x_ndc = 2 xn - K1 (func_000CD320), y_ndc = yn K2 + K1 (func_000CD330) */
float g_k1 = 1.0f, g_k2 = -2.0f; bool g_k_read = false;
void read_k() {
    if (g_k_read) return;
    const float a = rf(kTOC - 0x6DF4), b = rf(kTOC - 0x6DF0);
    if (std::isfinite(a) && std::isfinite(b) && std::fabs(b) > 0.1f) { g_k1 = a; g_k2 = b; }
    g_k_read = true;
    DLOG("2D space: x_ndc = 2x - %.3f, y_ndc = %.3f y + %.3f\n", g_k1, g_k2, g_k1);
}

int elem_of_binding(uint16_t id, uint8_t* kind) {
    *kind = K_ELEM;
    switch (id) {
    case 0x1836: return PHD_MINIMAP;
    case 0x1894: return PHD_QUEST;
    case 0x1880: return PHD_TARGET;
    case 0x1871: return PHD_MESSAGE;
    case 0x18B3: return PHD_LOADING;
    case 0x18C7: return PHD_NETWORK;
    case 0x1854: return PHD_PARTY;   /* DrawEasyMenu: the party status (its popup sub-menu is NONE, wkc2_hud_popup_*) */
    case 0x183C: *kind = K_BATTLE; return -1;
    /* full-screen menus (their backgrounds DrawBGMenu 0x1868 / EndDrawCap 0x18AC are NOT scaled) */
    case 0x181E: case 0x1865: case 0x1851: case 0x185B: case 0x1891: case 0x18A4: case 0x184E: case 0x1849: case 0x18A7:
    case 0x18C2: case 0x18C3: case 0x18C4: case 0x18C5: case 0x18C6: case 0x1874: case 0x18BF: case 0x18B0: case 0x18CC:
        *kind = K_MENU; return -1;
    default: *kind = K_NONE; return -1;
    }
}
bool is_menu_binding(uint16_t id) { uint8_t k; elem_of_binding(id, &k); return k == K_MENU; }

/* ---------------------------------------------------------------- battle14 groups */
struct Groups { uint32_t layout = 0; uint32_t g[5] = {}; unsigned frame = 0; } G5;   /* 63, 64, 35, 120, 79 */
uint32_t find_node(uint32_t layout, uint32_t key_want) {   /* the layout's node map (P3 / P4) */
    const uint32_t lm = layout + 0x24;
    const unsigned subs = r16(lm + 4);
    const uint32_t lbase = r32(r32(lm + 0x0C)), lidx = lbase + r32(lm + 0x10);
    for (unsigned i = 0; i < subs && i < 64 && lbase; i++) {
        const unsigned e = r16(lidx + 2 * i);
        if (!e) continue;
        const uint32_t S = r32(lbase + (e - 1) * 12);
        if (!ok_ptr(S)) continue;
        const uint32_t m = S + 0x0C;
        const unsigned cnt = r16(m + 4);
        const uint32_t base = r32(r32(m + 0x0C)), idx = base + r32(m + 0x10);
        for (unsigned k = 0; k < cnt && k < 6000 && base; k++) {
            const unsigned q = r16(idx + 2 * k);
            if (!q) continue;
            const uint32_t ent = base + (q - 1) * 12;
            if (r32(ent + 4) == key_want && ok_ptr(r32(ent))) return r32(ent);
        }
    }
    return 0;
}
uint32_t battle_layout() { const uint32_t ctrl = r32(r32(kGame) + 0x24); return ctrl ? ctrl + 0x110 : 0; }
int classify_node(uint32_t layout, uint32_t node) {
    if (layout != G5.layout || g_frame - G5.frame > 600) {
        static const uint32_t keys[5] = {63, 64, 35, 120, 79};
        G5.layout = layout; G5.frame = g_frame;
        for (int i = 0; i < 5; i++) G5.g[i] = find_node(layout, keys[i]);
        DLOG("battle14 groups: 63 0x%08X 64 0x%08X 35 0x%08X 120 0x%08X 79 0x%08X\n", G5.g[0], G5.g[1], G5.g[2], G5.g[3], G5.g[4]);
    }
    uint32_t n = node;
    for (int i = 0; i < 24 && ok_ptr(n); i++) {
        for (int k = 0; k < 5; k++) if (n == G5.g[k]) {
            static const int el[5] = {PHD_CIRCLE, PHD_ACGAUGE, PHD_CMDBAR, PHD_DIRECTIVES, PHD_CMDBAR};
            return el[k];
        }
        const uint32_t p = r32(n + 0x38);
        if (!p || (int32_t)r32(p + 0x30) == -1) break;
        n = p;
    }
    return -1;
}

/* ---------------------------------------------------------------- diagnostics (HUD_FILE "dumpbinds") */
bool g_diag = false;
struct DiagRect { uint16_t bind; uint8_t kind; int16_t elem; uint32_t layout; float r[4]; unsigned n; };
DiagRect g_dg[96]; int g_ndg = 0;
void diag_note(const Scope& s, uint32_t b) {
    if (!ok_ptr(b)) return;
    float gx[4], gy[4];
    for (int i = 0; i < 4; i++) {
        const float x = rf(b + 4 * i), y = rf(b + 0x10 + 4 * i);
        gx[i] = (x + g_k1) * 0.5f * PHD_W; gy[i] = (y - g_k1) / g_k2 * PHD_H;
    }
    DiagRect* d = nullptr;
    for (int i = 0; i < g_ndg; i++) if (g_dg[i].bind == s.bind && g_dg[i].elem == s.elem && g_dg[i].layout == s.layout) { d = &g_dg[i]; break; }
    if (!d) {
        if (g_ndg >= 96) return;
        d = &g_dg[g_ndg++]; d->bind = s.bind; d->kind = s.kind; d->elem = s.elem; d->layout = s.layout; d->n = 0;
        d->r[0] = d->r[1] = 1e9f; d->r[2] = d->r[3] = -1e9f;
    }
    for (int i = 0; i < 4; i++) { d->r[0] = std::fmin(d->r[0], gx[i]); d->r[1] = std::fmin(d->r[1], gy[i]); d->r[2] = std::fmax(d->r[2], gx[i]); d->r[3] = std::fmax(d->r[3], gy[i]); }
    d->n++;
}
unsigned g_diag_frames = 0;

/* ---------------------------------------------------------------- the flush */
struct Saved { uint32_t b; uint32_t x[4], y[4], a[4]; uint8_t mode; uint32_t wx[4], wy[4], wa[4]; };   /* WKC local (freeze fix): + what we wrote */
PPU_THREAD_LOCAL Saved t_saved[4];
PPU_THREAD_LOCAL int t_nsaved;
unsigned g_skipped_mode = 0;

/* WKC local (freeze fix): what the transform left in the builder (leave restores only words still equal), and a
 * one-line warning if a builder ever sits in RSX-visible memory (the IO-mapped buffers 0x46000000-0x46A00000,
 * 0x47100000-0x47600000, 0x4A600000-0x4A700000 of this title): a write there would be a write into the GPU's input. */
void note_written(Saved& sv) {
    for (int i = 0; i < 4; i++) {
        sv.wx[i] = (uint32_t)vm_read32(sv.b + 4 * i); sv.wy[i] = (uint32_t)vm_read32(sv.b + 0x10 + 4 * i);
        sv.wa[i] = (uint32_t)vm_read32(sv.b + 0x5C + 0x10 * i);
    }
    const uint32_t b = sv.b;
    if ((b >= 0x46000000u && b < 0x46A00000u) || (b >= 0x47100000u && b < 0x47600000u) || (b >= 0x4A600000u && b < 0x4A700000u)) {
        static int n = 0; if (n++ < 16) { std::fprintf(stderr, "[hud] builder 0x%08X is in RSX-mapped memory\n", b); std::fflush(stderr); }
    }
}

/* ---------------------------------------------------------------- game options */
uint32_t opt_block() {
    const uint32_t a = r32(r32(kApp) + 0x6C); if (!a) return 0;
    const uint32_t b = r32(a + 8); if (!b) return 0;
    const uint32_t S = r32(b + 0x100); if (!S) return 0;
    return r32(S + 4);
}
void read_options() {
    PhdGame g{};
    const uint32_t D = opt_block();
    if (D) {
        const uint8_t b0 = r8(D), b1 = r8(D + 1), b2 = r8(D + 2);
        g.valid = 1;
        g.v[PHD_OPT_MINIMAP] = (b0 & 0x02) ? 0 : (b0 & 0x04) ? 2 : 1;
        g.v[PHD_OPT_HPMP] = (b0 & 0x01) ? 0 : 1;
        g.v[PHD_OPT_NAMES] = (b1 & 0x80) ? 0 : 1;
        g.v[PHD_OPT_DAMAGE] = (b1 & 0x20) ? 0 : 1;
        g.v[PHD_OPT_RANGE] = (b2 & 0x20) ? 0 : 1;
        const uint8_t n = r8(D + 0x24);
        g.v[PHD_OPT_LINES] = (b1 & 0x04) ? 1 : n;
        g.v[PHD_OPT_TRANSP] = r8(D + 0x46);
        g.v[PHD_OPT_POS] = (b1 & 0x10) ? 1 : 0;
        g.v[PHD_OPT_FONT] = r8(D + 0x25);
    }
    phd_game_publish(&g);
}
void set_bit(uint32_t a, uint8_t mask, bool on) { const uint8_t v = r8(a); vm_write8(a, on ? (uint8_t)(v | mask) : (uint8_t)(v & ~mask)); }
void set_lines(ppu_context* ctx, uint32_t D, int v) {
    const uint32_t G = r32(kGame);
    const uint32_t w = r32(G + 0x58), LB = r32(r32(G + 0x68) + 8);
    if (v == 7 && r8(D + 0x25) == 0) v = 5;   /* the game's rule: Large font shows at most 5 lines */
    const bool sys = v == 1;
    if (w) vm_write32(w + 0x14, sys ? (r32(w + 0x14) | 2u) : (r32(w + 0x14) & ~2u));
    set_bit(D + 1, 0x04, sys);
    vm_write8(D + 0x24, (uint8_t)(sys ? 3 : v));
    if (LB) call(ctx, func_00806964, LB, (uint32_t)(sys ? 3 : v));
}
void apply_option(ppu_context* ctx, int opt, int v, int autosave) {
    const uint32_t D = opt_block();
    if (!D) { DLOG("option %d = %d: the options block is not there yet\n", opt, v); return; }
    const uint32_t G = r32(kGame);
    switch (opt) {
    case PHD_OPT_MINIMAP: {
        set_bit(D, 0x02, v == 0);
        if (v) set_bit(D, 0x04, v == 2);
        const uint32_t mm = r32(G + 0x1C);
        if (mm) {
            if (v == 0) vm_write32(mm + 0x288, r32(mm + 0x288) | 0x40000000u);
            else {
                vm_write32(mm + 0x288, r32(mm + 0x288) & ~0x40000000u);
                const uint32_t own = r32(mm + 0x118);
                if (own) vm_write32(own + 0x910, v == 2 ? (r32(own + 0x910) | 0x14u) : (r32(own + 0x910) & ~0x4u));
            }
        }
        break; }
    case PHD_OPT_HPMP: set_bit(D, 0x01, v == 0); break;
    case PHD_OPT_NAMES: set_bit(D + 1, 0x80, v == 0); break;
    case PHD_OPT_DAMAGE: {
        if (v == 0) { const uint32_t p = r32(G + 0x28); if (p) call(ctx, func_0068CD7C, p); }
        set_bit(D + 1, 0x20, v == 0);
        break; }
    case PHD_OPT_RANGE: set_bit(D + 2, 0x20, v == 0); break;
    case PHD_OPT_LINES: set_lines(ctx, D, v); break;
    case PHD_OPT_TRANSP: vm_write8(D + 0x46, (uint8_t)v); break;
    case PHD_OPT_POS: set_bit(D + 1, 0x10, v == 1); break;
    case PHD_OPT_FONT: {
        const uint32_t LB = r32(r32(G + 0x68) + 8);
        if (LB) { call(ctx, func_00806C8C, LB, (uint32_t)v); call(ctx, func_0080614C, LB); }
        else vm_write8(D + 0x25, (uint8_t)v);
        if (v == 0 && !(r8(D + 1) & 0x04) && r8(D + 0x24) == 7) set_lines(ctx, D, 5);
        break; }
    default: return;
    }
    DLOG("game option %d = %d written%s\n", opt, v, autosave ? " (+ the game's ExecAutoSave flag)" : "");
    if (autosave) {   /* exactly what the game's panels do after a change: raise the named flag "ExecAutoSave" */
        const uint32_t b = r32(r32(r32(kApp) + 0x6C) + 8);
        const uint32_t bank = r32(b + 0x108);
        if (bank) {
            const uint32_t h = call(ctx, func_00076A8C, r32(kTOC + 0x2D64), r32(kTOC + 0x2D68), 0, 0xFFFFFFFFu, 0, 0);
            call(ctx, func_003E20F0, bank, h, 1);
        }
    }
    read_options();
}

/* ---------------------------------------------------------------- HUD_FILE harness */
void harness(ppu_context* ctx) {
    char line[256];
    for (int i = 0; i < 4 && phd_file_poll(line, sizeof line); i++) {
        DLOG("HUD_FILE: %s\n", line);
        char cmd[32] = "", key[32] = ""; float a = 0, b = 0, c = 1; int op = 100, hid = 0, v = 0, s = 0;
        const int n = std::sscanf(line, "%31s %31s", cmd, key);
        if (n < 1) continue;
        PhdLayout l; phd_get(&l);
        if (!std::strcmp(cmd, "xf") && std::sscanf(line, "%*s %*s %f %f %f %d %d", &a, &b, &c, &op, &hid) >= 3) {
            const int e = phd_find(key); if (e < 0) continue;
            float nat[4]; phd_native(&l, e, nat);
            PhdXform& x = l.e[e]; phd_xf_identity(&x); phd_fix_anchor(&x, nat);
            x.sx = x.sy = c; if (!(phd_info(e)->flags & PHD_F_WORLD)) { x.dx = a; x.dy = b; }
            x.opacity = (uint8_t)(op < 0 ? 0 : op > 100 ? 100 : op); x.hidden = hid ? 1 : 0;
            phd_publish(&l);
        } else if (!std::strcmp(cmd, "reset")) { const int e = phd_find(key); if (e >= 0) { phd_reset(&l, e); phd_publish(&l); } }
        else if (!std::strcmp(cmd, "resetall")) { for (int e = 0; e < PHD_COUNT; e++) phd_reset(&l, e); phd_publish(&l); }
        else if (!std::strcmp(cmd, "save")) DLOG("saved: %d\n", phd_save(&l));
        else if (!std::strcmp(cmd, "menuscale") && std::sscanf(line, "%*s %d", &v) == 1) phd_set_menu_scale(v);
        else if (!std::strcmp(cmd, "opt") && std::sscanf(line, "%*s %*s %d %d", &v, &s) >= 1) {
            static const char* names[PHD_OPT_COUNT] = {"minimap", "hpmp", "names", "damage", "range", "lines", "transp", "pos", "font"};
            for (int o = 0; o < PHD_OPT_COUNT; o++) if (!std::strcmp(key, names[o]) && phd_opt_valid(o, v)) apply_option(ctx, o, v, s);
        } else if (!std::strcmp(cmd, "dumpbinds")) { g_diag = true; g_ndg = 0; g_diag_frames = 3; read_k();
        } else if (!std::strcmp(cmd, "dump")) {
            float r[PHD_COUNT][4]; uint32_t fr = 0; const uint32_t m = phd_measured(r, &fr);
            for (int e = 0; e < PHD_COUNT; e++)
                if (m & (1u << e)) std::printf("[hud] measured %-12s %7.1f %7.1f %7.1f %7.1f (frame %u)\n", phd_info(e)->key, r[e][0], r[e][1], r[e][2], r[e][3], fr);
            std::fflush(stdout);
        }
    }
}

/* ---------------------------------------------------------------- state file */
int target_kind() {
    const uint32_t tm = r32(r32(kGame) + 0x64);
    if (!ok_ptr(tm)) return -1;
    const uint32_t cur = r32(tm + 0x21C);
    if (!cur) return 0;
    for (int kind = 1; kind <= 12; kind++) {
        const uint32_t list = tm + 0x194 + 0xC * (uint32_t)kind;
        const unsigned cnt = r16(list + 0x0A);
        uint32_t tp = r32(list);
        for (unsigned i = 0; i < cnt && i < 160 && ok_ptr(tp); i++, tp = r32(tp + 0x08)) if (tp == cur) return kind;
    }
    return 99;
}
}   // namespace
extern "C" int sdui_state_text(char* out, unsigned size);   /* WKC local (save fix): SDK savedata_ui.c */
namespace {
void write_state(int slot) {
    static char path[512]; static int have = -1; static double next = 0;
    if (have < 0) have = phd_state_file(path, sizeof path);
    if (!have) return;
    const double t = now_ms(); if (t < next) return; next = t + 200.0;
    const uint32_t G = r32(kGame);
    const uint32_t ctrl = r32(G + 0x24);
    const uint32_t bg = r32(G + 0x60);
    char cls[96] = "-"; int col = -1, row = -1; double age = 1e9;
    wkc2_menu_focus_info(cls, sizeof cls, &col, &row, &age);
    PchState st{}; const int fresh = pc_hotbar_state(&st);
    std::string b;
    for (int i = 0; i < g_last_nbinds; i++) { char h[8]; std::snprintf(h, sizeof h, "%s%04X", i ? "," : "", g_last_binds[i]); b += h; }
    char tmp[600]; std::snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = std::fopen(tmp, "wb"); if (!f) return;
    std::fprintf(f, "t=%.0f\nframe=%u\nslot=%d\nbattle=%u\nbar_shown=%u\ntarget=%d\nfocus=%s\ncol=%d\nrow=%d\nfocus_age=%.0f\n"
                    "menu_bg=%d\nworldmap=%u\nchar=0x%08X\nfresh=%d\nhud=0x%05X\nbinds=%s\n",
                 t, g_frame, slot, ctrl ? r32(ctrl + 0x110C) : 0u, ctrl && r32(ctrl + 0x10DC) ? 1u : 0u, target_kind(), cls, col, row, age,
                 bg ? (int)r32(bg + 0x10C0) : -1, r32(G + 0x54) ? 1u : 0u, fresh ? st.char_id : 0u, fresh, g_acc_mask, b.c_str());
    { char sd[1024]; if (sdui_state_text(sd, sizeof sd) > 0) std::fputs(sd, f); }   /* WKC local (save fix): the save screens */
    { char as[512]; if (pc_hotbar_assign_state_text(as, sizeof as) > 0) std::fputs(as, f); }   /* WKC local (assign buttons): the prompt */
    std::fprintf(f, "exit=%d\n", pc_input_exit_state());   /* WKC local (exit game): 0 none, 1 asking, 2 quitting */
    std::fclose(f);
#ifdef _WIN32
    MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING);
#endif
}
}   // namespace

/* ===================================================================== hooks */
/* RunFrame func_009BA15C, around the indirect call of one binding (r31 = the record) */
extern "C" void wkc2_hud_bind_enter(ppu_context* ctx) {
    const uint16_t id = r16((uint32_t)ctx->gpr[31]);
    if (g_nbinds < 192) g_binds[g_nbinds++] = id;
    uint8_t kind; const int e = elem_of_binding(id, &kind);
    if (kind == K_MENU) g_menu_drawn = true;
    const int tok = push(kind, e);
    if (tok >= 0) t_stack[tok].bind = id;
}
extern "C" void wkc2_hud_bind_leave(ppu_context*) { if (t_depth > 0) t_depth--; }

/* function wrappers: 1 chat, 2 live log, 3 quest, 4 overheads (NONE), 5 names, 6 target cursor, 7 party, 8 damage,
 * 9 area caption, 10 layout node (battle groups). Returns the token for leave (-1 = nothing pushed). */
extern "C" int wkc2_hud_fn_enter(ppu_context* ctx, int id) {
    switch (id) {
    case 1: return push(K_ELEM, PHD_CHAT);
    case 2: return push(K_ELEM, PHD_LIVELOG);
    case 3: return push(K_ELEM, PHD_QUEST);
    case 4: return push(K_NONE, -1);
    case 5: return push(K_ELEM, PHD_NAMES);
    case 6: return push(K_ELEM, PHD_TARROW);
    case 7: return push(K_ELEM, PHD_TMARKER);
    case 8: return push(K_ELEM, PHD_DAMAGE);
    case 9: return push(K_ELEM, PHD_CAPTION);
    case 10: {
        if (!t_depth || t_stack[t_depth - 1].kind != K_BATTLE) return -1;
        const uint32_t layout = (uint32_t)ctx->gpr[3];
        if (layout != battle_layout()) return -1;
        const int e = classify_node(layout, (uint32_t)ctx->gpr[4]);
        return e >= 0 ? push(K_ELEM, e) : -1;
    }
    default: return -1;
    }
}
extern "C" void wkc2_hud_fn_leave(ppu_context*, int, int tok) { pop(tok); }

/* func_000D19D4 (r3 renderer, r4 builder): 1 = values to put back after the copy */
extern "C" int wkc2_hud_flush_enter(ppu_context* ctx) {
    if (!t_depth) return 0;
    Scope& s = t_stack[t_depth - 1];
    if (g_diag) diag_note(s, (uint32_t)ctx->gpr[4]);
    if (s.kind == K_NONE || s.kind == K_BATTLE) return 0;
    if (s.kind == K_MENU && g_menu == 1.0f) return 0;
    const uint32_t b = (uint32_t)ctx->gpr[4];
    if (!ok_ptr(b) || t_nsaved >= 4) return 0;
    read_k();
    const bool mode9 = ((r32(b + 0xE0) >> 25) & 1u) != 0;   /* the builder's other layout (s16 points): not moved */
    float gx[4], gy[4];
    Saved& sv = t_saved[t_nsaved];
    sv.b = b; sv.mode = mode9;
    for (int i = 0; i < 4; i++) {
        sv.x[i] = (uint32_t)vm_read32(b + 4 * i); sv.y[i] = (uint32_t)vm_read32(b + 0x10 + 4 * i);
        sv.a[i] = (uint32_t)vm_read32(b + 0x5C + 0x10 * i);
        float x, y; std::memcpy(&x, &sv.x[i], 4); std::memcpy(&y, &sv.y[i], 4);
        gx[i] = (x + g_k1) * 0.5f * PHD_W; gy[i] = (y - g_k1) / g_k2 * PHD_H;
    }
    if (s.kind == K_MENU) {
        if (mode9) return 0;
        for (int i = 0; i < 4; i++) {
            const float nx = 640.0f + (gx[i] - 640.0f) * g_menu, ny = 360.0f + (gy[i] - 360.0f) * g_menu;
            wf(b + 4 * i, nx / PHD_W * 2.0f - g_k1); wf(b + 0x10 + 4 * i, ny / PHD_H * g_k2 + g_k1);
        }
        note_written(sv);   /* WKC local (freeze fix) */
        t_nsaved++;
        return 1;
    }
    const int e = s.elem;
    if (e < 0 || e >= PHD_COUNT) return 0;
    /* measure (untransformed); quads of background size do not count (the minimap's map texture is a big quad
       cut by its mask: the box is what shows) */
    if (!mode9) {
        float x0 = gx[0], x1 = gx[0], y0 = gy[0], y1 = gy[0];
        for (int i = 1; i < 4; i++) { x0 = std::fmin(x0, gx[i]); x1 = std::fmax(x1, gx[i]); y0 = std::fmin(y0, gy[i]); y1 = std::fmax(y1, gy[i]); }
        if (e == PHD_MINIMAP && x1 - x0 < 330.0f && y1 - y0 < 330.0f && g_nmm < 256) {
            g_mm[g_nmm][0] = x0; g_mm[g_nmm][1] = y0; g_mm[g_nmm][2] = x1; g_mm[g_nmm][3] = y1; g_nmm++;
        } else if (e != PHD_MINIMAP && x1 - x0 < 0.8f * PHD_W && y1 - y0 < 0.8f * PHD_H) {
            if (!(g_acc_mask & (1u << e))) { g_acc[e][0] = x0; g_acc[e][1] = y0; g_acc[e][2] = x1; g_acc[e][3] = y1; g_acc_mask |= 1u << e; }
            else { g_acc[e][0] = std::fmin(g_acc[e][0], x0); g_acc[e][1] = std::fmin(g_acc[e][1], y0); g_acc[e][2] = std::fmax(g_acc[e][2], x1); g_acc[e][3] = std::fmax(g_acc[e][3], y1); }
        }
    }
    if (!g_have || g_ident[e]) return 0;
    const PhdXform& x = g_lay.e[e];
    bool changed = false;
    if (x.hidden) {
        if (!mode9) for (int i = 1; i < 4; i++) { vm_write32(b + 4 * i, sv.x[0]); vm_write32(b + 0x10 + 4 * i, sv.y[0]); }
        for (int i = 0; i < 4; i++) wf(b + 0x5C + 0x10 * i, 0.0f);
        changed = true;
    } else {
        if (!mode9 && (x.sx != 1.0f || x.sy != 1.0f || x.dx != 0.0f || x.dy != 0.0f)) {
            const bool world = (phd_info(e)->flags & PHD_F_WORLD) != 0;
            if (world && !s.anchored) { s.anchored = 1; s.acx = (gx[0] + gx[2]) * 0.5f; s.acy = (gy[0] + gy[2]) * 0.5f; }
            for (int i = 0; i < 4; i++) {
                float nx, ny;
                if (world) phd_apply_world(&x, s.acx, s.acy, gx[i], gy[i], &nx, &ny);
                else phd_apply(&x, gx[i], gy[i], &nx, &ny);
                wf(b + 4 * i, nx / PHD_W * 2.0f - g_k1); wf(b + 0x10 + 4 * i, ny / PHD_H * g_k2 + g_k1);
            }
            changed = true;
        } else if (mode9 && (x.sx != 1.0f || x.dx != 0.0f || x.dy != 0.0f)) g_skipped_mode++;
        if (x.opacity < 100) {
            for (int i = 0; i < 4; i++) { float a; std::memcpy(&a, &sv.a[i], 4); wf(b + 0x5C + 0x10 * i, a * (x.opacity / 100.0f)); }
            changed = true;
        }
    }
    if (!changed) return 0;
    note_written(sv);
    t_nsaved++;
    return 1;
}
extern "C" void wkc2_hud_flush_leave(ppu_context*, int tok) {
    if (!tok || t_nsaved <= 0) return;
    const Saved& sv = t_saved[--t_nsaved];
    /* WKC local (freeze fix): put a word back only while it still holds what the transform wrote -- if the copy (or
     * anything else) changed it, it is no longer ours to restore, and writing the old value would corrupt whatever
     * now lives there. Counted and logged (first 16) on stderr. */
    unsigned bad = 0;
    for (int i = 0; i < 4; i++) {
        if ((uint32_t)vm_read32(sv.b + 4 * i) == sv.wx[i]) vm_write32(sv.b + 4 * i, sv.x[i]); else bad |= 1u << i;
        if ((uint32_t)vm_read32(sv.b + 0x10 + 4 * i) == sv.wy[i]) vm_write32(sv.b + 0x10 + 4 * i, sv.y[i]); else bad |= 0x10u << i;
        if ((uint32_t)vm_read32(sv.b + 0x5C + 0x10 * i) == sv.wa[i]) vm_write32(sv.b + 0x5C + 0x10 * i, sv.a[i]); else bad |= 0x100u << i;
    }
    if (bad) { static int n = 0; if (n++ < 16) { std::fprintf(stderr, "[hud] builder 0x%08X changed under the transform (words mask 0x%03X): not restored\n", sv.b, bad); std::fflush(stderr); } }
}

/* every game frame (StepInputMan, from pc_input_hooks.cpp): slot = the pad record's input-context slot */
extern "C" void wkc2_hud_frame(ppu_context* ctx, int slot) {
    static bool started = false;
    if (!started) { started = true; g_log = phd_log() != 0; }
    ++g_frame;
    minimap_box();
    phd_measured_publish(g_acc, g_acc_mask, g_frame);
    std::memcpy(g_last_binds, g_binds, sizeof g_binds); g_last_nbinds = g_nbinds; g_nbinds = 0;
    g_menu_drawn_last = g_menu_drawn; g_menu_drawn = false;
    { const uint32_t bg = r32(r32(kGame) + 0x60); phd_set_menu_up(bg && (int32_t)r32(bg + 0x10C0) != 3); }   /* hotbars hide under menus */
    write_state(slot);
    g_acc_mask = 0;
    if (g_diag && g_diag_frames && --g_diag_frames == 0) {   /* HUD_FILE dumpbinds: what every binding drew (2 frames) */
        for (int i = 0; i < g_ndg; i++)
            std::printf("[hud] drawn by binding 0x%04X kind %u elem %d layout 0x%08X: %u quads %7.1f %7.1f %7.1f %7.1f\n", g_dg[i].bind, g_dg[i].kind,
                        g_dg[i].elem, g_dg[i].layout, g_dg[i].n, g_dg[i].r[0], g_dg[i].r[1], g_dg[i].r[2], g_dg[i].r[3]);
        std::fflush(stdout);
        g_diag = false;
    }
    take_layout();
    harness(ctx);
    int o, v, s;
    for (int i = 0; i < 4 && phd_game_take(&o, &v, &s); i++) apply_option(ctx, o, v, s);
    if (g_frame % 15 == 1) read_options();
    if (g_log && g_skipped_mode && g_frame % 600 == 0) DLOG("%u quads in the builder's s16 layout were left in place\n", g_skipped_mode);
}

/* P3's menu clicks: the pointer back into the list's own space -- the party list (easy menu) moved / sized by the HUD
 * layout, or a full-screen menu drawn at a UI scale */
extern "C" void wkc2_hud_menu_unscale(uint32_t layout, float* gx, float* gy) {
    const uint32_t easy = r32(r32(kGame) + 0x90);
    if (easy && layout == easy + 0x118) {
        if (g_have && !g_ident[PHD_PARTY]) phd_inverse(&g_lay.e[PHD_PARTY], *gx, *gy, gx, gy);
        return;
    }
    if (!g_menu_drawn_last || g_menu == 1.0f) return;
    *gx = 640.0f + (*gx - 640.0f) / g_menu;
    *gy = 360.0f + (*gy - 360.0f) / g_menu;
}
/* DrawEasyMenu's popup sub-menu (0x8B78E0 at 0x8AD39C: item lists, target commands): never moves with the party status */
extern "C" void wkc2_hud_popup_enter(ppu_context*) { push(K_NONE, -1); }
extern "C" void wkc2_hud_popup_leave(ppu_context*) { if (t_depth > 0) t_depth--; }
