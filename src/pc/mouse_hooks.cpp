/* WKC local (hotbar P3): mouse clicks on the game's own screens (menu rows) and on targets (field / battle).
 * Installed into the v1.01 lifted code by tools/apply_v101_input_hooks.py (P3 section).
 * Pure math lives in libs/input/pc_mouse.c (unit tested); pc_input.c holds the cursor, clicks and options.
 *
 * MENUS -- every menu screen moves its cursor with ONE shared helper: CLiaLayout::Step pass 1 calls
 * func_00045CC0(layout, dt, chan, ev), which gets the widget's cursor block P = widget->vf15() and runs
 * func_00045320(layout, dt, P, ev) (d-pad / stick / OK / Cancel -> P, event block ev for Update).
 *   P (s16): +0x00 column, +0x02 row (inside the visible window), +0x04 left, +0x06 top, +0x08/+0x0A absolute,
 *            +0x38 visible columns, +0x3A visible rows, +0x3C/+0x3E total columns / rows.
 * Hooks in func_00045CC0: enter (r5 = channel, r3 = layout), pre (r5 = P, r6 = ev, before 45320), post (after it).
 * Post, for the FOCUSED channel in state 3 (the only one that takes input): the list's cells are measured from the
 * layout's own nodes (node map, screen position = parent chain of +0x04/+0x08, size = pieces), the cell under the
 * cursor found (pc_mouse), and the game's cursor moved there with one-frame synthetic d-pad presses (closed loop on
 * P+0x00/+0x02); a click presses Cross once the cursor is on that row. Nothing is written into the game: all
 * movement and choices go through the game's own input (StepInputMan's synthetic mask, P1).
 *
 * TARGETS -- PreDrawTargetManager func_004C688C, right after the target points are refreshed (call returning to
 * 0x4C69BC): r29 = target manager TM, r1+0x70..+0xAF = the game's View x Projection (row-vector, row-major).
 * Points: per-kind lists TM+0x194+0xC*kind (head, u16 count at +0xA, next at point+0x08); point +0x00 entity id,
 * +0x0C/+0x10/+0x14 aim position, +0x18 flags (bit31 targetable, bit29 whole object, bit23 line of sight blocked,
 * bits 24-27 body part). Current target = TM+0x21C (point pointer). A click picks the point under the cursor and
 * makes it current through the game's own target cycling (field: d-pad Left/Right; battle: L2/R2 -- the game sorts
 * on-screen targets left to right), pressing until TM+0x21C is that point; if it is not reachable that way
 * (WKC_CLICK_TARGET_SETTER=1, default) the game's own setter func_002930E0(record, player, id, part, 0, 1) that the
 * field step uses is called once. Double-click an enemy outside battle = Cross once it is the target (option). */
#include "ppu_recomp.h"
#include "pc_input.h"
#include "pc_mouse.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#endif

extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
extern void func_002E9B6C(ppu_context*);
extern void func_00291CF4(ppu_context*);
extern void func_00168790(ppu_context*);
extern void func_002930E0(ppu_context*);

extern "C" void wkc2_hud_menu_unscale(uint32_t layout, float* gx, float* gy);   /* WKC local (hotbar P6): hud_hooks.cpp */
namespace {
struct ClassName { uint32_t vt; const char* name; };
const ClassName k_classes[] = {
#include "mouse_classes.inc"
};
const char* class_name(uint32_t vptr) {
    for (const auto& c : k_classes) if (c.vt == vptr || c.vt + 8 == vptr) return c.name;
    return "?";
}
bool ok_ptr(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u; }
uint32_t r32(uint32_t a) { return ok_ptr(a) ? (uint32_t)vm_read32(a) : 0; }
uint16_t r16(uint32_t a) { return ok_ptr(a) ? (uint16_t)vm_read16(a) : 0; }
int16_t s16(uint32_t a) { return (int16_t)r16(a); }
float rf(uint32_t a) { const uint32_t v = r32(a); float f; std::memcpy(&f, &v, 4); return f; }
bool log_on() { return pc_input_log() != 0; }
double now_ms() {
#ifdef _WIN32
    static LARGE_INTEGER f = {}; if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER c; QueryPerformanceCounter(&c); return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
#else
    return 0;
#endif
}

/* nested call of a lifted function (game thread), as graphics_menu.cpp does */
uint32_t call(ppu_context* src, void (*fn)(ppu_context*), uint32_t a, uint32_t b = 0, uint32_t c = 0, uint32_t d = 0,
              uint32_t e = 0, uint32_t f = 0) {
    ppu_context n = *src;
    n.gpr[2] = 0x013F9858u;   /* the main TOC (all functions called here use it) */
    n.gpr[3] = a; n.gpr[4] = b; n.gpr[5] = c; n.gpr[6] = d; n.gpr[7] = e; n.gpr[8] = f;
    n.gpr[1] = src->gpr[1] - 0x400;   /* below the hooked frame's own slots */
    const auto outer = g_trampoline_fn; g_trampoline_fn = nullptr;
    fn(&n);
    while (g_trampoline_fn) { const auto next = g_trampoline_fn; g_trampoline_fn = nullptr; next(&n); }
    g_trampoline_fn = outer;
    return (uint32_t)n.gpr[3];
}

/* ===================================================================== menus */
struct Hint { const char* cls; uint16_t ids[4]; };
/* Row node ids per screen (read from the game's code by the P3 research; a hint -- when the hinted nodes do not
 * form a list, every family of the layout is tried). */
const Hint k_hints[] = {
    {"LanguageList(unnamed)", {7, 12, 0, 0}},
    {"CMenu_MainMenu_Top", {87, 90, 0, 0}},
    {"CMenu_MainMenu_GameSetting", {566, 568, 0, 0}},
    {"CMenu_MainMenu_SoundSetting", {566, 568, 0, 0}},
    {"CMenu_MainMenu_Subtop", {253, 0, 0, 0}},
    {"CMenu_ItemAction", {253, 0, 0, 0}},
    {"CMenu_MainMenu_CharaSelect", {253, 0, 0, 0}},
    {"CMenu_MainMenu_Equipment", {343, 0, 0, 0}},
    {"CMenu_MainMenu_Equipment_Select", {541, 0, 0, 0}},
    {"CMenu_MainMenu_FcPallet_List", {47, 0, 0, 0}},
    {"CMenu_MainMenu_Party", {197, 0, 0, 0}},
    {"CMenu_Title_Load", {49, 50, 0, 0}},
    {"CMenu_BaseLoadWindow", {49, 50, 0, 0}},
};
/* Title screen: row i = these node ids (instance 0): text, highlight (TOC table 0x11B4D90, read by 0x6A2A78) */
const uint16_t k_title_rows[4 * 2] = {19, 21, 20, 22, 29, 28, 70, 69};
bool excluded(const char* cls) { return !std::strncmp(cls, "CMenu_WKB_", 10); }   /* the battle command bar */
/* name | value panels (Game / Sound / Chat Settings; the port's Graphics Settings, Key Bind & Controls and HUD
 * panels are the Game Settings panel) */
bool is_settings(const char* cls) {
    return !std::strcmp(cls, "CMenu_MainMenu_GameSetting") || !std::strcmp(cls, "CMenu_MainMenu_SoundSetting") ||
           !std::strcmp(cls, "CMenu_MainMenu_ChatSetting");
}

struct NodeRef { uint32_t node; };
constexpr int kMaxNodes = 4096;
PcmNode g_nodes[kMaxNodes];
uint32_t g_node_ptr[kMaxNodes];
int g_node_count = 0;

/* screen position + shown (func_00048910: the parent chain, stopping at a parent whose +0x30 is -1; visibility is
 * bit 0 of +0x78 AND-ed up the chain, alpha +0x74 multiplied down it -- a faded-out screen is not "shown") */
bool node_pos(uint32_t node, float* x, float* y, float* alpha, int depth = 0) {
    if (!ok_ptr(node) || depth > 24) { *x = *y = 0; *alpha = 0; return false; }
    const uint32_t parent = r32(node + 0x38);
    const bool vis = (r32(node + 0x78) & 1) != 0;
    const float a = rf(node + 0x74);
    if (parent && (int32_t)r32(parent + 0x30) != -1) {
        float px, py, pa; const bool pv = node_pos(parent, &px, &py, &pa, depth + 1);
        *x = px + rf(node + 0x04); *y = py + rf(node + 0x08); *alpha = pa * a;
        return pv && vis;
    }
    *x = rf(node + 0x04); *y = rf(node + 0x08); *alpha = a;
    return vis;
}
/* the node's pieces (and its shown children, a few levels) as one rectangle at (x, y) */
PcmRect node_rect(uint32_t node, float x, float y, int depth, int* budget) {
    PcmRect u = {0, 0, 0, 0};
    if (!ok_ptr(node) || depth > 4 || --*budget < 0) return u;
    const unsigned count = r16(node + 0x10);
    const uint32_t base = r32(r32(node + 0x1C));
    unsigned e = count, guard = 0;
    while (e && base && guard++ <= count + 1 && guard < 64) {
        const uint32_t ref = base + (e - 1) * 12;
        const uint32_t piece = r32(ref);
        if (piece) {
            const float rx = rf(piece + 0x08), ry = rf(piece + 0x0C);
            const float w = (float)r16(piece + 0x10) * (rx > 0 && rx < 64 ? rx : 0.0f);
            const float h = (float)r16(piece + 0x12) * (ry > 0 && ry < 64 ? ry : 0.0f);
            if (w > 0 && h > 0 && w < 2600 && h < 1500) {
                const float px = x + (float)s16(piece + 0x04), py = y + (float)s16(piece + 0x06);
                u = pcm_rect_union(u, PcmRect{px, py, px + w, py + h});
            }
        }
        e = r16(ref + 8);
    }
    unsigned kids = 0;
    for (uint32_t c = r32(node + 0x3C); c && kids < 32; c = r32(c + 0x44), kids++) {
        if (!(r32(c + 0x78) & 1)) continue;
        u = pcm_rect_union(u, node_rect(c, x + rf(c + 0x04), y + rf(c + 0x08), depth + 1, budget));
    }
    return u;
}
/* All nodes of the layout (every sub-layout's node map; key = id*10000 + instance). Rectangles only for nodes
 * that can be list cells: instances != 0, or a hinted id. */
int collect(uint32_t layout, const uint16_t* want_ids, int want_n) {
    int n = 0;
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
        for (unsigned k = 0; k < cnt && k < 6000 && base && n < kMaxNodes; k++) {
            const unsigned q = r16(idx + 2 * k);
            if (!q) continue;
            const uint32_t ent = base + (q - 1) * 12;
            const uint32_t node = r32(ent), key = r32(ent + 4);
            if (!ok_ptr(node)) continue;
            PcmNode& o = g_nodes[n];
            /* key = id*10000 + instance for clones; the layout's own nodes are keyed by their plain id */
            if (key < 10000u) { o.id = (uint16_t)key; o.inst = 0; }
            else { o.id = (uint16_t)(key / 10000u); o.inst = (uint16_t)(key % 10000u); }
            o.visible = 0; o.r = PcmRect{0, 0, 0, 0};
            bool wanted = o.inst != 0;
            for (int w = 0; w < want_n && !wanted; w++) if (want_ids[w] == o.id) wanted = true;
            if (wanted) {
                float x, y, a; o.visible = (node_pos(node, &x, &y, &a) && a > 0.02f) ? 1 : 0;
                if (o.visible) { int budget = 96; o.r = node_rect(node, x, y, 0, &budget); }
            }
            g_node_ptr[n] = node;
            n++;
        }
    }
    return n;
}

struct MenuState {
    uint32_t widget = 0, P = 0; const char* cls = "?";
    PcmList list{}; bool have_list = false; unsigned geom_frame = 0;
    PcmChase chase{}; unsigned last_seq = 0; int last_cell = -1;
    unsigned frame = 0; double cost_ms = 0; unsigned cost_n = 0;
    int logged_col = -99, logged_row = -99;
    int last_col = -99, last_row = -99, last_top = -99, last_left = -99, settle = 0;
} M;
PPU_THREAD_LOCAL uint32_t t_layout, t_chan, t_P, t_ev;
/* WKC local (hotbar P6): the focused list's class and cursor, for the test routes' state file (hud_hooks.cpp) */
struct FocusNote { char cls[96] = "-"; int col = -1, row = -1; double t = 0; } g_focus;
/* WKC local (slot labels): the last focused Edit Commands widget (wkc2_fc_focus) */
struct FcNote { uint32_t widget = 0, vt = 0, layout = 0; double t = 0; } g_fc;
FcNote g_anyfocus;   /* WKC local (slot labels): any focused list (its layout): the screen's own pop-ups ("Save or load a command set?") */
void focus_note(const char* cls, int col, int row) {
    std::snprintf(g_focus.cls, sizeof g_focus.cls, "%s", cls ? cls : "?"); g_focus.col = col; g_focus.row = row; g_focus.t = now_ms();
}

void log_list(const char* why) {
    if (!log_on()) return;
    std::printf("[menu] %s %s: %d cells (%d cols x %d rows, ids", why, M.cls, M.list.count, M.list.cols, M.list.rows);
    for (int i = 0; i < M.list.id_count; i++) std::printf(" %u", M.list.ids[i]);
    std::printf(", inst0 %u, %d fitting groups):", M.list.inst0, M.list.candidates);
    for (int i = 0; i < M.list.count && i < 16; i++)
        std::printf(" [%d,%d %.0f,%.0f-%.0f,%.0f]", M.list.col[i], M.list.row[i], M.list.cell[i].x0, M.list.cell[i].y0, M.list.cell[i].x1, M.list.cell[i].y1);
    std::printf("\n"); std::fflush(stdout);
}
/* PC_INPUT_LOG + WKC_MENU_DUMP=1: every node family of the focused layout once per focus (for adding hints):
 * id, instances, shown count, union of the shown ones; and the layout's own (instance 0) shown nodes. */
void dump_families(int n) {
    static int on = -1; if (on < 0) { const char* e = std::getenv("WKC_MENU_DUMP"); on = e && *e == '1'; }
    if (!on || !log_on()) return;
    static uint8_t done[65536]; std::memset(done, 0, sizeof done);
    int lines = 0;
    for (int i = 0; i < n && lines < 400; i++) {
        const uint16_t id = g_nodes[i].id;
        if (!g_nodes[i].inst || done[id]) continue;
        done[id] = 1;
        int cnt = 0, shown = 0; unsigned lo = 65535, hi = 0; PcmRect u{0, 0, 0, 0};
        for (int j = 0; j < n; j++) if (g_nodes[j].id == id && g_nodes[j].inst) {
            cnt++; if (g_nodes[j].inst < lo) lo = g_nodes[j].inst; if (g_nodes[j].inst > hi) hi = g_nodes[j].inst;
            if (g_nodes[j].visible && !pcm_rect_empty(g_nodes[j].r)) { shown++; u = pcm_rect_union(u, g_nodes[j].r); }
        }
        if (!shown) continue;
        std::printf("[menu-dump] family id %u: %d clones (inst %u..%u), %d shown, union %.0f,%.0f-%.0f,%.0f", id, cnt, lo, hi, shown, u.x0, u.y0, u.x1, u.y1);
        int k = 0;
        for (int j = 0; j < n && k < 12; j++) if (g_nodes[j].id == id && g_nodes[j].inst && g_nodes[j].visible && !pcm_rect_empty(g_nodes[j].r)) {
            std::printf(" [%u %.0f,%.0f-%.0f,%.0f]", g_nodes[j].inst, g_nodes[j].r.x0, g_nodes[j].r.y0, g_nodes[j].r.x1, g_nodes[j].r.y1); k++; }
        std::printf("\n"); lines++;
    }
    for (int i = 0; i < n && lines < 460; i++)
        if (!g_nodes[i].inst && g_nodes[i].visible && !pcm_rect_empty(g_nodes[i].r)) {
            std::printf("[menu-dump] node %u rect %.0f,%.0f-%.0f,%.0f\n", g_nodes[i].id, g_nodes[i].r.x0, g_nodes[i].r.y0, g_nodes[i].r.x1, g_nodes[i].r.y1); lines++; }
    std::fflush(stdout);
}

bool measure(uint32_t layout, int vis_cols, int vis_rows, int tot_rows, int top, bool first) {
    const double t0 = now_ms();
    const Hint* hint = nullptr;
    for (const auto& h : k_hints) if (!std::strcmp(h.cls, M.cls)) hint = &h;
    const bool title = !std::strcmp(M.cls, "CMenu_Title_Top");
    uint16_t ids[8]; int nid = 0;
    if (hint) for (int i = 0; i < 4 && hint->ids[i]; i++) ids[nid++] = hint->ids[i];
    if (title) for (int i = 0; i < 8; i++) ids[nid++] = k_title_rows[i];
    const int n = collect(layout, ids, nid);
    g_node_count = n;
    const int want = (vis_rows > 1 && tot_rows > 1) ? (tot_rows - top < vis_rows ? tot_rows - top : vis_rows) * (vis_cols > 1 ? vis_cols : 1)
                                                    : (vis_rows > 1 ? vis_rows : 1) * (vis_cols > 1 ? vis_cols : 1);
    PcmList l{};
    bool ok = false;
    if (title) ok = pcm_list_from_ids(g_nodes, n, k_title_rows, 4, 2, &l);
    if (!ok && hint) ok = pcm_find_list(g_nodes, n, vis_cols, vis_rows, want, ids, nid, &l);
    if (!ok) ok = pcm_find_list(g_nodes, n, vis_cols, vis_rows, want, nullptr, 0, &l);
    M.list = l; M.have_list = ok;
    const double dt = now_ms() - t0;
    M.cost_ms += dt; M.cost_n++;
    if (first) { if (log_on()) std::printf("[menu] measured %d nodes in %.3f ms (want %d)\n", n, dt, want); log_list(ok ? "list" : "NO list"); dump_families(n); }
    return ok;
}
}   // namespace

extern "C" void wkc2_menu_cursor_enter(ppu_context* ctx) { t_layout = (uint32_t)ctx->gpr[3]; t_chan = (uint32_t)ctx->gpr[5]; t_P = 0; }
extern "C" void wkc2_menu_cursor_pre(ppu_context* ctx) { t_P = (uint32_t)ctx->gpr[5]; t_ev = (uint32_t)ctx->gpr[6]; }
extern "C" void wkc2_menu_cursor_post(ppu_context*) {
    const uint32_t layout = t_layout, chan = t_chan, P = t_P;
    t_P = 0;
    if (!P || !ok_ptr(layout) || !ok_ptr(chan)) return;
    if (r32(layout + 0xFA0) != chan || r32(chan + 8) != 3) {   /* only the focused, active widget takes input */
        if (log_on() && r32(chan + 8) == 3 && (s16(P + 0x3A) > 1 || s16(P + 0x38) > 1)) {   /* diagnostics: lists that are not focused */
            static uint32_t said[32]; static unsigned n_said;
            const uint32_t w = r32(chan + 4); bool seen = false;
            for (unsigned i = 0; i < n_said && i < 32; i++) if (said[i] == w) seen = true;
            if (!seen && n_said < 32) {
                said[n_said++] = w;
                std::printf("[menu] (not focused) %s vptr 0x%08X widget 0x%08X vis %dx%d chan mode %u layout 0x%08X\n", class_name(r32(w)), r32(w), w,
                            s16(P + 0x38), s16(P + 0x3A), r32(chan + 0x20), layout), std::fflush(stdout);
            }
        }
        return;
    }
    const uint32_t widget = r32(chan + 4);
    if (!ok_ptr(widget)) return;
    { /* WKC local (slot labels): the Edit Commands screen's widgets (FcPallet = the command lines, _List = the skill list,
         _SaveLoad = Access command sets, _Input) -- which one has the focus, and their layout, for hotbar_hooks.cpp */
        static const uint32_t kFcVts[4] = {0x0135DF80u, 0x0135DFE8u, 0x0135E050u, 0x0135E0B8u};
        const uint32_t vp = r32(widget);
        for (uint32_t vt : kFcVts)
            if (vp == vt || vp == vt + 8) { g_fc.widget = widget; g_fc.vt = vt; g_fc.layout = layout; g_fc.t = now_ms(); break; }
        g_anyfocus.widget = widget; g_anyfocus.vt = vp; g_anyfocus.layout = layout; g_anyfocus.t = now_ms();
    }
    const int vis_cols = s16(P + 0x38), vis_rows = s16(P + 0x3A), tot_rows = s16(P + 0x3E);
    if (vis_cols <= 1 && vis_rows <= 1) return;   /* no list (e.g. a single OK window): P1's click = Cross applies */
    const char* cls = class_name(r32(widget));
    if (excluded(cls)) return;
    focus_note(cls, s16(P + 0x00), s16(P + 0x02));   /* WKC local (hotbar P6): the route state file */
    pc_input_menu_list_seen();
    if (!pc_input_menu_mode()) return;
    PciConfig cfg; pc_input_get_config(&cfg);
    if (!cfg.click_menus) return;
    M.frame++;
    const int col = s16(P + 0x00), row = s16(P + 0x02), top = s16(P + 0x06);
    const bool focus_changed = widget != M.widget || P != M.P;
    if (focus_changed) {
        M.widget = widget; M.P = P; M.cls = cls; M.chase = PcmChase{}; M.last_cell = -1; M.have_list = false;
        if (log_on()) std::printf("[menu] focus %s (vptr 0x%08X) widget 0x%08X P 0x%08X vis %dx%d total %dx%d cursor %d,%d top %d layout 0x%08X\n",
                                  cls, r32(widget), widget, P, vis_cols, vis_rows, s16(P + 0x3C), tot_rows, col, row, top, layout), std::fflush(stdout);
    }
    float gx = 0, gy = 0; unsigned seq = 0;
    const bool have_mouse = pc_input_mouse_game(&gx, &gy, &seq) != 0;
    PciClick ck{}; const bool click = pc_input_click_take(PCI_CLICK_MENU, &ck) != 0;
    wkc2_hud_menu_unscale(layout, &gx, &gy); if (click) wkc2_hud_menu_unscale(layout, &ck.gx, &ck.gy);   /* WKC local (hotbar P6): menu UI scale / moved party list */
    const bool moved = have_mouse && seq != M.last_seq;
    /* measure (about 1 ms on the biggest layouts): on focus, on a click, when the list scrolls, a few frames after
     * the cursor moved (rows animate), and every 30 frames; hovering uses the last measurement */
    const bool scrolled = top != M.last_top || s16(P + 0x04) != M.last_left;
    if (col != M.last_col || row != M.last_row) { M.last_col = col; M.last_row = row; M.settle = 6; }
    const bool settled = M.settle > 0 && --M.settle == 0;
    M.last_top = top; M.last_left = s16(P + 0x04);
    if (focus_changed || click || scrolled || settled || M.frame - M.geom_frame >= 30) {
        measure(layout, vis_cols, vis_rows, tot_rows, top, focus_changed);
        M.geom_frame = M.frame;
    }
    pc_input_menu_rows(M.have_list && M.list.count > 0);
    if (log_on() && (col != M.logged_col || row != M.logged_row)) {
        M.logged_col = col; M.logged_row = row;
        std::printf("[menu] %s cursor %d,%d (top %d)\n", M.cls, col, row, top); std::fflush(stdout);
        if (!focus_changed) log_list("at cursor move");
    }
    /* settings panels (name | value rows): the value side of the cursor's row changes the value (Left / Right, also
     * with the wheel); a click on another row only selects it, a click on the selected row's name = Cross */
    const bool settings = is_settings(M.cls);
    if (M.have_list && settings) {
        for (int i = 0; i < M.list.count; i++)
            if (M.list.col[i] == col && M.list.row[i] == row) {
                const PcmRect c = M.list.cell[i];
                const float z[4] = { c.x0 + 0.6f * (c.x1 - c.x0), c.y0, c.x1, c.y1 };
                pc_input_menu_value_zone(z);
            }
    }
    if (M.have_list) {
        if (click) {
            const int cell = pcm_cell_at(&M.list, ck.gx, ck.gy);
            if (log_on()) std::printf("[menu] click %.0f,%.0f -> cell %d%s\n", ck.gx, ck.gy, cell,
                                      cell >= 0 ? "" : " (not on a row: nothing)"), std::fflush(stdout);
            if (cell >= 0 && settings) {
                const PcmRect c = M.list.cell[cell];
                const float split = c.x0 + 0.6f * (c.x1 - c.x0);
                if (M.list.col[cell] == col && M.list.row[cell] == row) {
                    const uint32_t press = ck.gx < split ? PCM_PAD_CROSS : (ck.gx < 0.5f * (split + c.x1) ? PCM_PAD_LEFT : PCM_PAD_RIGHT);
                    pc_input_synthetic_queue(press);
                    if (log_on()) std::printf("[menu] settings row %d: %s\n", row, press == PCM_PAD_CROSS ? "Cross" : press == PCM_PAD_LEFT ? "Left" : "Right"), std::fflush(stdout);
                } else pcm_chase_start(&M.chase, col, row, M.list.col[cell], M.list.row[cell], 0);
            } else if (cell >= 0) pcm_chase_start(&M.chase, col, row, M.list.col[cell], M.list.row[cell], 1);
            M.last_seq = seq;
        } else if (moved) {
            M.last_seq = seq;
            const int cell = pcm_cell_at(&M.list, gx, gy);
            if (cell >= 0 && cell != M.last_cell && !(M.chase.active && M.chase.confirm)) {
                if (M.list.col[cell] != col || M.list.row[cell] != row) {
                    pcm_chase_start(&M.chase, col, row, M.list.col[cell], M.list.row[cell], 0);
                    if (log_on()) std::printf("[menu] hover cell %d -> cursor %d,%d (now %d,%d)\n", cell, M.list.col[cell], M.list.row[cell], col, row), std::fflush(stdout);
                }
            }
            M.last_cell = cell;
        }
    }
    int done = 0;
    const uint32_t press = pcm_chase_frame(&M.chase, col, row, &done);
    if (press) {
        pc_input_synthetic_queue(press);
        if (log_on() && press == PCM_PAD_CROSS) std::printf("[menu] Cross on %d,%d\n", col, row), std::fflush(stdout);
    }
    if (done && log_on() && !press && (col != M.chase.tgt_col || row != M.chase.tgt_row))
        std::printf("[menu] gave up reaching %d,%d (cursor %d,%d)\n", M.chase.tgt_col, M.chase.tgt_row, col, row), std::fflush(stdout);
    if (log_on() && M.cost_n >= 300) {
        std::printf("[menu] measuring cost: %.3f ms average over %u (frame %u)\n", M.cost_ms / M.cost_n, M.cost_n, M.frame);
        std::fflush(stdout); M.cost_ms = 0; M.cost_n = 0;
    }
}

/* ===================================================================== targets */
namespace {
struct TgtState {
    uint32_t want = 0;            /* point to make current */
    uint32_t want_id = 0;
    int presses = 0, wait = 0, engage = 0, kind = 0;
    bool setter_tried = false, by_setter = false;
    float want_x = 0, want_depth = 0;
    unsigned last_seq = 0;
    uint32_t hover = 0;
    unsigned frame = 0;
} T;
constexpr uint32_t kG = 0x014FB0FCu;
const char* kind_name(int k) {
    switch (k) { case 2: return "enemy"; case 3: return "NPC"; case 6: return "treasure"; case 8: return "Logic Stone"; default: return "object"; }
}
/* WKC_CLICK_TARGET_SETTER=1: a clicked target the game's cycling cannot reach (out of its range) is set with the game's
 * own setter anyway. Default 0: the game's rules decide (in the field its own targeting takes over again anyway). */
int setter_mode() { static int m = -1; if (m < 0) { const char* e = std::getenv("WKC_CLICK_TARGET_SETTER"); m = (e && *e == '0') ? 0 : 1; } return m; }
/* the game's own cycle list (what L2/R2 or the d-pad can reach; FUN_0030fc88 fills it, FUN_0030f9d8 steps it):
 * list L = TM+0x04, 32 entries of 8 bytes at L+4 {u32 id, u8 part}, u16 count at L+0x104 */
unsigned cycle_count(uint32_t tm) { const unsigned c = r16(tm + 0x04 + 0x104); return c <= 32 ? c : 0; }
/* camera-space depth of a target the game's field range (25 m around the player, the camera about 5 m behind) can
 * reach: a stand-in for colouring the hover outline while the game's list is empty (it is built on a press) */
constexpr float kReachDepth = 300.0f;
bool in_cycle(uint32_t tm, uint32_t id);
bool reachable(uint32_t tm, uint32_t id, float depth);
bool in_cycle(uint32_t tm, uint32_t id) {
    const unsigned cn = cycle_count(tm);
    for (unsigned i = 0; i < cn; i++) if (r32(tm + 0x04 + 4 + 8 * i) == id) return true;
    return false;
}
bool reachable(uint32_t tm, uint32_t id, float depth) { return cycle_count(tm) ? in_cycle(tm, id) : depth <= kReachDepth; }
}   // namespace

extern "C" void wkc2_mouse_targets(ppu_context* ctx) {
    const uint32_t tm = (uint32_t)ctx->gpr[29], sp = (uint32_t)ctx->gpr[1];
    if (!ok_ptr(tm)) return;
    T.frame++;
    PciConfig cfg; pc_input_get_config(&cfg);
    if (!cfg.click_target || pc_input_menu_mode()) { T.want = 0; return; }
    float gx = 0, gy = 0; unsigned seq = 0;
    const bool have_mouse = pc_input_mouse_game(&gx, &gy, &seq) != 0;
    PciClick ck{}; const bool click = pc_input_click_take(PCI_CLICK_WORLD, &ck) != 0;
    if (!have_mouse && !click && !T.want) return;
    float m[16];
    for (int i = 0; i < 16; i++) m[i] = rf(sp + 0x70 + 4 * i);
    /* the candidate points */
    constexpr int kMax = 160;
    PcmTarget tg[kMax]; int kinds[kMax]; uint32_t pts[kMax]; int n = 0;
    static const int k_kinds[] = {2, 3, 6, 7, 8, 9, 10};
    for (int kind : k_kinds) {
        const uint32_t list = tm + 0x194 + 0xC * (uint32_t)kind;
        const unsigned cnt = r16(list + 0x0A);
        uint32_t tp = r32(list);
        for (unsigned i = 0; i < cnt && i < 128 && ok_ptr(tp) && n < kMax; i++, tp = r32(tp + 0x08)) {
            const uint32_t flags = r32(tp + 0x18);
            if (!(flags & 0x80000000u) || (flags & 0x00800000u)) continue;
            const float p[3] = { rf(tp + 0x0C), rf(tp + 0x10), rf(tp + 0x14) };
            const bool whole = (flags & 0x20000000u) != 0;
            PcmRect box;
            if (!pcm_target_box(m, p, whole ? 18.0f : 8.0f, whole ? 1 : 0, 40.0f, 640.0f, &box)) continue;
            float sx, sy, w; pcm_project(m, p, &sx, &sy, &w);
            tg[n].box = box; tg[n].depth = w; tg[n].ref = tp; kinds[n] = kind; pts[n] = tp; n++;
        }
    }
    const uint32_t cur = r32(tm + 0x21C);
    /* hover outline */
    int hv = have_mouse ? pcm_pick_target(tg, n, gx, gy) : -1;
    if (hv >= 0) {
        const float b[4] = { tg[hv].box.x0, tg[hv].box.y0, tg[hv].box.x1, tg[hv].box.y1 };
        pc_input_target_hover(b, kinds[hv], pts[hv] == cur ? 2 : 1);
        if (log_on() && pts[hv] != T.hover)
            std::printf("[target] hover %s id 0x%08X box %.0f,%.0f-%.0f,%.0f (current 0x%08X)\n", kind_name(kinds[hv]), r32(pts[hv]),
                        tg[hv].box.x0, tg[hv].box.y0, tg[hv].box.x1, tg[hv].box.y1, cur ? r32(cur) : 0), std::fflush(stdout);
        T.hover = pts[hv];
    } else T.hover = 0;
    if (log_on() && (T.frame % 300) == 1) {
        std::printf("[target] %d targetable points on screen, current 0x%08X, battle %d, game list %u\n", n, cur ? r32(cur) : 0, pc_input_battle(), cycle_count(tm));
        static int dump = -1; if (dump < 0) { const char* e = std::getenv("WKC_MENU_DUMP"); dump = e && *e == '1'; }
        if (dump) {
            std::printf("[target-dump] VP rows: %.4f %.4f %.4f %.4f | %.4f %.4f %.4f %.4f | %.4f %.4f %.4f %.4f | %.3f %.3f %.3f %.3f\n",
                        m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
            const uint32_t app = r32(0x014A5730u), rc = r32(app + 0x50);
            if (ok_ptr(rc)) {
                std::printf("[target-dump] RC view:"); for (int i = 0; i < 16; i++) std::printf(" %.3f", rf(rc + 0x60 + 4 * i));
                std::printf(" proj:"); for (int i = 0; i < 16; i++) std::printf(" %.3f", rf(rc + 0x20 + 4 * i));
                std::printf("\n");
            }
        }
        for (int i = 0; dump && i < n && i < 24; i++) {
            const float p[3] = { rf(pts[i] + 0x0C), rf(pts[i] + 0x10), rf(pts[i] + 0x14) };
            float sx = 0, sy = 0, w = 0; pcm_project(m, p, &sx, &sy, &w);
            std::printf("[target-dump] %s id 0x%08X flags 0x%08X pos %.2f %.2f %.2f -> %.1f,%.1f box %.0f,%.0f-%.0f,%.0f depth %.1f%s\n", kind_name(kinds[i]),
                        r32(pts[i]), r32(pts[i] + 0x18), p[0], p[1], p[2], sx, sy,
                        tg[i].box.x0, tg[i].box.y0, tg[i].box.x1, tg[i].box.y1, tg[i].depth, pts[i] == cur ? " CURRENT" : "");
        }
        std::fflush(stdout);
    }
    if (click) {
        const int pick = pcm_pick_target(tg, n, ck.gx, ck.gy);
        if (log_on()) std::printf("[target] click %.0f,%.0f%s -> %s\n", ck.gx, ck.gy, ck.dbl ? " (double)" : "",
                                  pick >= 0 ? kind_name(kinds[pick]) : "nothing"), std::fflush(stdout);
        if (pick >= 0) {
            T.want = pts[pick]; T.want_id = r32(pts[pick]); T.kind = kinds[pick]; T.presses = 0; T.wait = 0; T.setter_tried = false;
            T.want_x = 0.5f * (tg[pick].box.x0 + tg[pick].box.x1);
            T.want_depth = tg[pick].depth;
            T.engage = ck.dbl && cfg.dblclick_engage && kinds[pick] == 2 && !pc_input_battle();
            T.by_setter = false;
        }
    }
    if (!T.want) return;
    if (cur == T.want) {
        if (log_on()) std::printf("[target] target set: %s id 0x%08X after %d presses%s\n", kind_name(T.kind), T.want_id, T.presses,
                                  T.engage ? " -> Cross (engage)" : ""), std::fflush(stdout);
        /* engage only when the game holds this target on its own (it was already its target, or its cycling reached
         * it): after the setter the field's own targeting may take its pick back before the Cross lands */
        if (T.engage && !T.by_setter) pc_input_synthetic_queue(PCM_PAD_CROSS);
        T.want = 0; return;
    }
    if (T.wait > 0) { T.wait--; return; }
    const bool battle = pc_input_battle() != 0;
    /* the game builds its list when the cycle button is pressed: an empty list gets one press (when the target looks
     * within the game's reach) and is judged again */
    /* field: the d-pad only cycles people right next to you (and the party), so anything it cannot reach is set with
     * the game's own setter (the one the field step uses); battle: L2 / R2 cycle the fight's targets (an empty list
     * gets one press first, which builds it) */
    const bool battle_now = pc_input_battle() != 0;
    const bool listed = in_cycle(tm, T.want_id) || (battle_now && cycle_count(tm) == 0 && T.presses == 0);
    if (listed && T.presses < (n + 1 < 8 ? n + 1 : 8)) {
        /* the game cycles its on-screen targets left to right: go toward the clicked one */
        float cx = -1;
        for (int i = 0; i < n; i++) if (pts[i] == cur) cx = 0.5f * (tg[i].box.x0 + tg[i].box.x1);
        const bool right = cx < 0 || T.want_x >= cx;
        const uint32_t press = battle ? (right ? 0x0200u : 0x0100u) : (right ? 0x0020u : 0x0080u);   /* R2/L2, d-pad Right/Left */
        pc_input_synthetic_queue(press);
        T.presses++; T.wait = 3;
        return;
    }
    /* the setter only in the field: in battle the game's own list (L2 / R2) is the rule -- an enemy it does not list
     * (out of the fight's range) is left alone (run 9: the setter there cleared the target for a frame) */
    if (setter_mode() && !T.setter_tried && !battle_now) {
        T.setter_tried = true;
        const uint32_t G = r32(kG);
        if (ok_ptr(G)) {
            const uint32_t id = call(ctx, func_002E9B6C, r32(G));
            const uint32_t record = call(ctx, func_00291CF4, r32(G + 0xA0), id);
            const uint32_t player = call(ctx, func_00168790, r32(G + 4), id);
            const uint32_t part = (r32(T.want + 0x18) >> 24) & 0xF;
            if (record && player) { call(ctx, func_002930E0, record, player, T.want_id, part, 0, 1); T.by_setter = true; }
            if (log_on()) std::printf("[target] cycling did not reach it: game setter (record 0x%08X player 0x%08X id 0x%08X part %u) -> current 0x%08X\n",
                                      record, player, T.want_id, part, r32(tm + 0x21C) ? r32(r32(tm + 0x21C)) : 0), std::fflush(stdout);
        }
        T.wait = 2;
        return;
    }
    if (log_on()) std::printf("[target] id 0x%08X is not in the game's target list (out of range / not reachable): left as is\n", T.want_id), std::fflush(stdout);
    T.want = 0;
}
/* WKC local (hotbar P6): the last focused list (class, cursor) and how long ago it took input */
extern "C" int wkc2_menu_focus_info(char* cls, int n, int* col, int* row, double* age_ms) {
    std::snprintf(cls, (size_t)n, "%s", g_focus.cls); *col = g_focus.col; *row = g_focus.row;
    *age_ms = g_focus.t > 0 ? now_ms() - g_focus.t : 1e9;
    return g_focus.t > 0;
}
/* WKC local (slot labels): the Edit Commands widget that had the focus last (vt = its class's RTTI vtable), its layout,
 * and how long ago (game thread) */
extern "C" int wkc2_fc_focus(uint32_t* widget, uint32_t* vt, uint32_t* layout, double* age_ms) {
    *widget = g_fc.widget; *vt = g_fc.vt; *layout = g_fc.layout;
    *age_ms = g_fc.t > 0 ? now_ms() - g_fc.t : 1e9;
    return g_fc.t > 0;
}
/* WKC local (slot labels): the layout of whatever list had the focus last, and how long ago */
extern "C" int wkc2_any_focus(uint32_t* layout, double* age_ms) {
    *layout = g_anyfocus.layout;
    *age_ms = g_anyfocus.t > 0 ? now_ms() - g_anyfocus.t : 1e9;
    return g_anyfocus.t > 0;
}
