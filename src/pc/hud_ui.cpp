/* WKC local (hotbar P6): the HUD LAYOUT EDITOR on the overlay (Dear ImGui, Vulkan) and the HUD window's Layout /
 * Elements / UI scale contents.
 *
 * WKC local (hotbar HB4): THE ONE ARRANGE MODE (Request: "being able to move the Hot bars and Cross Bars is difficult same
 * with resizing them"). F3, HUD > Layout, the hotbar editor's "Move / resize bars" (the pencil) and HUD > Hotbar
 * Display's "Move / resize" all open THIS editor (the hotbars only, or the whole HUD); the slot editor no longer moves
 * bars by its own handles. Every part has a clear outline and its name ("Hotbar 1", "Cross Hotbar - left", ...).
 *   Mouse      drag ANYWHERE on a part = move (slots never fire while arranging); big corner + edge handles (16 px at
 *              1080p, scaled with the window) = size, the opposite corner / edge stays put, the aspect is kept (Shift:
 *              free where the part allows it -- a keyboard bar then changes its SHAPE, 12x1 .. 1x12); the wheel over a
 *              part = size (Ctrl: 1 % steps); right-click = reset that part; the eye = hide / show.
 *   Snapping   to the screen edges, the screen's centre lines and the other parts (their edges and middles) with guide
 *              lines while dragging; hold Alt = no snapping; a grid snap option.
 *   Exact      a properties panel for the selected part (X, Y in the game's 1280 x 720 space, size %, opacity, Cross:
 *              the other side's opacity, split / join the sides; keyboard bars: shape, lock), arrow keys = 1 px
 *              (Shift 10 px), + / - = size (Ctrl 1 %), Ctrl+Z / Ctrl+Y = undo / redo, "Reset this", "Reset all bars",
 *              "Bring all bars on screen".
 *   Controller D-pad = choose a part, left stick = move, R2 / L2 = size, Square = reset, Triangle = hide / show,
 *              Select = undo, Start = save, Circle = cancel.
 *   Never lost a part always stays fully on screen (dragging, sizing, and when drawn at any window size); positions are
 *              resolution independent (hud-layout.ini: 1280 x 720 space; hotbars.ini: 1/10000 of the screen).
 *   Saved      hud-layout.ini (HUD parts) and hotbars.ini (bars: written at the end of each operation; Cancel puts
 *              back what was there when the editor opened).
 * The maths (handles, snapping, resize with a pinned side, whole-percent sizes, clamp, undo / redo) is pure and unit
 * tested in libs/input/pc_hud.c (tests/pc_hud_test.cpp).
 *
 *   Elements   show / hide list; where the game has its own option (Display: Minimap, HP / MP, Names, Damage,
 *              Command Range, Live Log: Display / Transparency / Position / Font Size) the GAME's option is shown and
 *              set, in the game's own words, exactly as its System menu does.
 *   UI scale   one size for the full-screen menus (main menu, shop, GeoNet, world map ...). */
#include "imgui.h"
#include "imgui_internal.h"   /* WKC local (hotbar HB4): BringWindowToDisplayFront (the outlines above the bars) */
#include "rsx_vk_overlay.h"
#include "pc_input.h"
#include "pc_hotbar.h"
#include "pc_hud.h"
#include "hotbar_assets.h"
#include <algorithm>
#include <cstdarg>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

struct WkcHudHost { int id; char label[48]; float r[4]; int shown; };
struct WkcHostProps { int kind; int pct, lo, hi; int op, op_lo, op_hi; int op2; int locked; int cols; int split; };
extern "C" int wkc_hotbar_ui_hud_items(const RsxOverlayFrame* f, WkcHudHost* out, int max);
extern "C" int wkc_hotbar_ui_hud_props(int id, WkcHostProps* p);
extern "C" void wkc_hotbar_ui_hud_size(int id, int pct, int cols, float* w, float* h);
extern "C" void wkc_hotbar_ui_hud_place(int id, float x0, float y0, int pct, int cols);
extern "C" void wkc_hotbar_ui_hud_set(int id, int what, int v);
extern "C" void wkc_hotbar_ui_hud_split(const RsxOverlayFrame* f, int on);
extern "C" void wkc_hotbar_ui_hud_live(int on);
extern "C" int wkc_hotbar_ui_hud_commit(void);
extern "C" void wkc_hotbar_ui_hud_toggle(int id);
extern "C" void wkc_hotbar_ui_hud_reset(int id);
extern "C" int wkc_hotbar_ui_hud_snapshot(void* buf, int size);
extern "C" void wkc_hotbar_ui_hud_restore(const void* buf, int size);
extern "C" void wkc_hotbar_ui_edit(int on);
extern "C" int wkc_hotbar_ui_editing(void);

namespace {
const ImVec4 kGold(1.00f, 0.82f, 0.40f, 1.0f), kDim(0.62f, 0.64f, 0.70f, 1.0f), kWarn(1.00f, 0.62f, 0.20f, 1.0f);
double now_ms() { using namespace std::chrono; return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count(); }
void mark_rect(const char* name, ImVec2 a, ImVec2 b) {   /* WKC_OVERLAY_LOG=1: where things are, for the closed-loop tests */
    static int on = -1;
    if (on < 0) { const char* e = getenv("WKC_OVERLAY_LOG"); on = e && *e == '1'; }
    if (!on) return;
    struct M { std::string n; int r[4]; };
    static std::vector<M> seen;
    const int r[4] = {(int)a.x, (int)a.y, (int)b.x, (int)b.y};
    for (auto& m : seen) if (m.n == name) { if (!std::memcmp(m.r, r, sizeof r)) return; std::memcpy(m.r, r, sizeof r); goto print; }
    seen.push_back(M{name, {r[0], r[1], r[2], r[3]}});
print:
    std::fprintf(stderr, "[overlay-ui] %s %d %d %d %d\n", name, r[0], r[1], r[2], r[3]);
}
void mark(const char* name) { mark_rect(name, ImGui::GetItemRectMin(), ImGui::GetItemRectMax()); }
void alog(const char* fmt, ...) {   /* HUD_LOG: what the arrange mode did (the visible checks read it) */
    if (!phd_log()) return;
    char b[400]; va_list ap; va_start(ap, fmt); std::vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    std::fprintf(stderr, "[arrange] %s\n", b);
}

/* one part: a HUD element (e >= 0) or a hotbar (host id) */
struct Item { int e; int host; std::string label; float shown[4]; bool on_screen; bool hidden; bool world; bool ghost_never; WkcHostProps hp; };
enum { CH_NONE = 0, CH_WHEEL, CH_NUDGE, CH_PAD, CH_KEYSIZE, CH_FIELD, CH_OTHER };
struct Ed {
    bool open = false, want_open = false, want_close = false; int want_mode = 0;
    bool bars_only = false, nested = false;
    PhdLayout lay{}, start{}; PhdGame game_start{}; bool have_game_start = false;
    uint8_t hb_start[PHD_EXTRA_MAX]; int hb_start_len = 0;
    PhdHistory* hist = nullptr;
    std::vector<Item> items;
    int sel = 0, sel_key = -1, hover_prev = -1;
    PhdPad pad{}; double pad_t = 0; bool pad_ready = false; bool pad_moving = false; float pad_k = 1.0f;
    /* mouse drag */
    int drag = -1, drag_h = PHD_H_NONE, drag_key = -1;
    ImVec2 m0; float r0[4]; float nat0[4]; PhdXform xf0{}; int pct0 = 100, cols0 = 12; bool changed = false;
    PhdGuide guide{}; bool guide_on = false;
    /* small steps (wheel, arrows, pad, +/-) grouped into one undo step */
    int group_kind = CH_NONE, group_key = -1; double group_t = 0;
    double commit_due = 0;   /* hotbars.ini written this long after the last small step */
    bool dirty = false, confirm = false, show_ghosts = true, snap_lines = true;
    bool asking = false, popup_close = false;   /* the "Save the HUD layout?" box is up / to be closed */
    std::string note; double note_until = 0;
    float meas[PHD_COUNT][4]; uint32_t mask = 0;
    WkcHudHost hosts[16]; int nhosts = 0;
};
Ed E;
PhdSnap g_before;   /* the state when a drag began (pushed on its first real change) */
void say(const std::string& s) { E.note = s; E.note_until = now_ms() + 4000.0; }

ImVec2 to_win(float gx, float gy) { const ImVec2 ds = ImGui::GetIO().DisplaySize; return ImVec2(gx * ds.x / PHD_W, gy * ds.y / PHD_H); }
ImVec2 to_game(ImVec2 w) { const ImVec2 ds = ImGui::GetIO().DisplaySize; return ImVec2(w.x * PHD_W / ds.x, w.y * PHD_H / ds.y); }
int key_of(const Item& it) { return it.e >= 0 ? it.e : 1000 + it.host; }
bool is_bar(const Item& it) { return it.e < 0; }

void snap(PhdSnap* s) {
    s->lay = E.lay;
    s->extra_len = (uint16_t)wkc_hotbar_ui_hud_snapshot(s->extra, PHD_EXTRA_MAX);
    PhdGame g{}; phd_game_get(&g);
    std::memcpy(s->game, g.v, std::min(sizeof s->game, sizeof g.v));
}
void apply_game(const uint8_t* want, bool autosave) {   /* bring the game's options back to `want` */
    PhdGame g{}; if (!phd_game_get(&g)) return;
    for (int o = 0; o < PHD_OPT_COUNT && o < 16; o++) if (g.v[o] != want[o] && phd_opt_valid(o, want[o])) phd_game_request(o, want[o], autosave ? 1 : 0);
}
void restore(const PhdSnap& s) {
    E.lay = s.lay; phd_publish(&E.lay);
    if (s.extra_len) wkc_hotbar_ui_hud_restore(s.extra, s.extra_len);
    apply_game(s.game, false);
}
/* a change is about to happen: the state before it goes on the undo list (small steps of one kind on one part within
 * 0.7 s are one step) */
void begin_change(int kind, int key) {
    const double t = now_ms();
    const bool same = kind != CH_OTHER && kind != CH_FIELD && kind == E.group_kind && key == E.group_key && t - E.group_t < 700.0;
    E.group_kind = kind; E.group_key = key; E.group_t = t;
    E.dirty = true;
    if (same || !E.hist) return;
    static PhdSnap s; snap(&s); phd_hist_push(E.hist, &s);
}
void commit_soon() { E.commit_due = now_ms() + 400.0; }
void commit_now() { E.commit_due = 0; if (!wkc_hotbar_ui_hud_commit()) say("Could not save hotbars.ini"); }
void undo() {
    static PhdSnap cur, out;
    snap(&cur);
    if (!E.hist || !phd_hist_undo(E.hist, &cur, &out)) { say("Nothing to undo."); return; }
    restore(out); E.group_kind = CH_NONE; E.commit_due = 0;
    say("Undone."); alog("undo");
}
void redo() {
    static PhdSnap cur, out;
    snap(&cur);
    if (!E.hist || !phd_hist_redo(E.hist, &cur, &out)) { say("Nothing to redo."); return; }
    restore(out); E.group_kind = CH_NONE; E.commit_due = 0;
    say("Redone."); alog("redo");
}

void open_editor(int mode) {
    if (E.open) return;
    E.nested = mode == 2; E.bars_only = mode >= 1;
    if (!E.hist) E.hist = (PhdHistory*)std::calloc(1, sizeof(PhdHistory));
    if (E.hist) phd_hist_clear(E.hist);
    if (!E.nested && wkc_hotbar_ui_editing()) wkc_hotbar_ui_edit(0);
    phd_get(&E.lay); E.start = E.lay;
    wkc_hotbar_ui_hud_live(1);
    E.hb_start_len = wkc_hotbar_ui_hud_snapshot(E.hb_start, PHD_EXTRA_MAX);
    E.have_game_start = phd_game_get(&E.game_start) != 0;
    E.open = true; E.dirty = false; E.confirm = false; E.drag = -1; E.sel = 0; E.sel_key = -1; E.pad = PhdPad{}; E.pad_ready = false;
    E.group_kind = CH_NONE; E.commit_due = 0; E.guide_on = false; E.pad_moving = false; E.pad_k = 1.0f;
    phd_set_editing(1);
    say(E.bars_only ? "Drag a bar to move it, a corner or edge (or the wheel) to size it. Save when done."
                    : "Drag a box to move it, a corner or edge (or the wheel) to size it. Save when done.");
    alog("open mode %d (bars only %d, nested %d)", mode, E.bars_only ? 1 : 0, E.nested ? 1 : 0);
}
void close_editor(bool save) {
    if (!E.open) return;
    if (save) {
        PhdLayout cur; phd_get(&cur);   /* keep the latest measured "seen" rects */
        std::memcpy(E.lay.seen, cur.seen, sizeof cur.seen); std::memcpy(E.lay.has_seen, cur.has_seen, sizeof cur.has_seen);
        const bool ok = phd_save(&E.lay) != 0;
        const bool okb = wkc_hotbar_ui_hud_commit() != 0;
        /* game options changed in the editor: the game's own autosave flag, as its System menu raises after a change */
        if (E.have_game_start) { PhdGame g{}; if (phd_game_get(&g)) for (int o = 0; o < PHD_OPT_COUNT; o++) if (g.v[o] != E.game_start.v[o]) { phd_game_request(o, g.v[o], 1); break; } }
        say(ok && okb ? (E.bars_only ? "Hotbar places and sizes saved." : "HUD layout saved.") : "Could not save hud-layout.ini / hotbars.ini (is the game folder read-only?)");
    } else {
        phd_publish(&E.start);
        if (E.hb_start_len) wkc_hotbar_ui_hud_restore(E.hb_start, E.hb_start_len);
        if (E.have_game_start) apply_game(E.game_start.v, false);
        say("Changes thrown away.");
    }
    alog("close %s", save ? "save" : "cancel");
    E.open = false; E.drag = -1; E.confirm = false; E.commit_due = 0;
    wkc_hotbar_ui_hud_live(0);
    phd_set_editing(0);
}

/* the parts this frame */
void build_items(const RsxOverlayFrame* f) {
    E.items.clear();
    uint32_t fr = 0; E.mask = phd_measured(E.meas, &fr);
    if (!E.bars_only)
        for (int e = 0; e < PHD_COUNT; e++) {
            const PhdInfo* in = phd_info(e);
            Item it{}; it.e = e; it.host = 0; it.label = in->label;
            it.on_screen = (E.mask & (1u << e)) != 0;
            it.world = (in->flags & PHD_F_WORLD) != 0;
            it.hidden = E.lay.e[e].hidden != 0;
            float nat[4];
            if (it.on_screen) std::memcpy(nat, E.meas[e], sizeof nat); else phd_native(&E.lay, e, nat);
            it.ghost_never = !it.on_screen && !E.lay.has_seen[e];
            if (it.world) {   /* scaled about the middle of what is shown (each item scales about its own anchor in game) */
                const float cx = (nat[0] + nat[2]) * 0.5f, cy = (nat[1] + nat[3]) * 0.5f, k = E.lay.e[e].sx;
                it.shown[0] = cx + (nat[0] - cx) * k; it.shown[1] = cy + (nat[1] - cy) * k; it.shown[2] = cx + (nat[2] - cx) * k; it.shown[3] = cy + (nat[3] - cy) * k;
            } else phd_apply_rect(&E.lay.e[e], nat, it.shown);
            E.items.push_back(it);
        }
    E.nhosts = wkc_hotbar_ui_hud_items(f, E.hosts, 16);
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    for (int i = 0; i < E.nhosts; i++) {
        const WkcHudHost& h = E.hosts[i];
        Item it{}; it.e = -1; it.host = h.id; it.label = h.label; it.on_screen = true; it.hidden = !h.shown;
        wkc_hotbar_ui_hud_props(h.id, &it.hp);
        it.shown[0] = h.r[0] * PHD_W / ds.x; it.shown[1] = h.r[1] * PHD_H / ds.y; it.shown[2] = h.r[2] * PHD_W / ds.x; it.shown[3] = h.r[3] * PHD_H / ds.y;
        E.items.push_back(it);
    }
    /* the selection follows its part (the list changes when the Cross Hotbar is split / joined, a bar is shown ...) */
    int found = -1;
    for (int i = 0; i < (int)E.items.size(); i++) if (key_of(E.items[i]) == E.sel_key) found = i;
    if (found < 0) {   /* first frame / gone: the first bar, else the first part */
        found = 0;
        for (int i = 0; i < (int)E.items.size(); i++) if (is_bar(E.items[i])) { found = i; break; }
    }
    E.sel = E.items.empty() ? 0 : found;
    if (!E.items.empty()) E.sel_key = key_of(E.items[E.sel]);
    if (E.drag >= 0) {   /* the dragged part by identity too */
        E.drag = -1;
        for (int i = 0; i < (int)E.items.size(); i++) if (key_of(E.items[i]) == E.drag_key) E.drag = i;
    }
}
void select_item(int i) { if (i >= 0 && i < (int)E.items.size()) { E.sel = i; E.sel_key = key_of(E.items[i]); } }

/* ------------------------------------------------------------------ operations (game space) */
void native_of(const Item& it, float nat[4]) {
    if (E.mask & (1u << it.e)) std::memcpy(nat, E.meas[it.e], 4 * sizeof(float)); else phd_native(&E.lay, it.e, nat);
}
void host_size_game(const Item& it, int pct, int cols, float* w, float* h) {
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    float ww, hh; wkc_hotbar_ui_hud_size(it.host, pct, cols, &ww, &hh);
    *w = ww * PHD_W / ds.x; *h = hh * PHD_H / ds.y;
}
void host_place_game(const Item& it, const float r[4], int pct, int cols) {
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    wkc_hotbar_ui_hud_place(it.host, r[0] * ds.x / PHD_W, r[1] * ds.y / PHD_H, pct, cols);
}
void on_screen(float r[4]) { float dx, dy; phd_keep_on_screen(r, PHD_W, PHD_H, &dx, &dy); r[0] += dx; r[2] += dx; r[1] += dy; r[3] += dy; }
bool refuse_locked(const Item& it) {
    if (is_bar(it) && it.hp.locked == 1) { say(it.label + " is locked (untick Locked in this panel to move or size it)."); return true; }
    return false;
}
/* move a part to have its shown rect at r (on screen) */
void move_to(Item& it, float r[4], bool commit) {
    on_screen(r);
    if (it.e >= 0) {
        if (it.world) return;
        float nat[4]; native_of(it, nat);
        PhdXform& x = E.lay.e[it.e];
        phd_move(&x, nat, r[0] - it.shown[0], r[1] - it.shown[1], 0);
        phd_publish(&E.lay);
    } else {
        host_place_game(it, r, it.hp.pct, 0);
        if (commit) commit_soon();
    }
    std::memcpy(it.shown, r, 4 * sizeof(float));
}
void move_by(Item& it, float dx, float dy) {
    float r[4] = {it.shown[0] + dx, it.shown[1] + dy, it.shown[2] + dx, it.shown[3] + dy};
    move_to(it, r, true);
}
/* size about the centre: elements by k, bars to a whole percent (at least 1 % a step) */
void scale_item(Item& it, float k) {
    if (it.e >= 0) {
        float nat[4]; native_of(it, nat);
        PhdXform& x = E.lay.e[it.e];
        if (it.world) { x.sx = x.sy = std::max(PHD_SCALE_MIN, std::min(PHD_SCALE_MAX, x.sx * k)); }
        else {
            phd_scale_by(&x, nat, k);
            float r[4]; phd_apply_rect(&x, nat, r); float dx, dy; phd_keep_on_screen(r, PHD_W, PHD_H, &dx, &dy);
            if (dx != 0 || dy != 0) phd_move(&x, nat, dx, dy, 0);
        }
        phd_publish(&E.lay);
        return;
    }
    const int pct = phd_step_pct(it.hp.pct, k, it.hp.lo, it.hp.hi);
    if (pct == it.hp.pct) return;
    float w, h; host_size_game(it, pct, 0, &w, &h);
    const float cx = (it.shown[0] + it.shown[2]) * 0.5f, cy = (it.shown[1] + it.shown[3]) * 0.5f;
    float r[4] = {cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f};
    on_screen(r);
    host_place_game(it, r, pct, 0);
    it.hp.pct = pct; std::memcpy(it.shown, r, sizeof r);
    commit_soon();
}
void set_pct(Item& it, int pct) {   /* the panel's size slider: exact */
    if (it.e >= 0 || pct == it.hp.pct) return;
    pct = std::max(it.hp.lo, std::min(it.hp.hi, pct));
    float w, h; host_size_game(it, pct, 0, &w, &h);
    const float cx = (it.shown[0] + it.shown[2]) * 0.5f, cy = (it.shown[1] + it.shown[3]) * 0.5f;
    float r[4] = {cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f};
    on_screen(r);
    host_place_game(it, r, pct, 0);
    it.hp.pct = pct; std::memcpy(it.shown, r, sizeof r);
    commit_soon();
}
void set_cols(Item& it, int cols) {   /* a keyboard bar's shape, its top-left kept */
    float w, h; host_size_game(it, it.hp.pct, cols, &w, &h);
    float r[4] = {it.shown[0], it.shown[1], it.shown[0] + w, it.shown[1] + h};
    on_screen(r);
    host_place_game(it, r, it.hp.pct, cols);
    commit_now();
}
/* the game's own option that hides this element, if any */
int game_opt_of(int e) {
    for (int o = 0; o < PHD_OPT_COUNT; o++) if (phd_opt_element(o) == e) return o;
    return -1;
}
bool element_shown(int e) {
    const int o = game_opt_of(e);
    PhdGame g{};
    if (o >= 0 && phd_game_get(&g)) return g.v[o] != 0;
    return !E.lay.e[e].hidden;
}
void set_element_shown(int e, bool on, bool autosave) {
    const int o = game_opt_of(e);
    PhdGame g{};
    if (o >= 0 && phd_game_get(&g)) {
        int v = on ? 1 : 0;
        if (on && o == PHD_OPT_MINIMAP) v = 1;                 /* Static */
        if (on && o == PHD_OPT_LINES) v = 5;                   /* 5 Lines (the game's default) */
        phd_game_request(o, v, autosave ? 1 : 0);
        E.lay.e[e].hidden = 0;                                 /* the game's option decides */
        return;
    }
    E.lay.e[e].hidden = on ? 0 : 1;
}
void op_toggle(Item& it) {
    begin_change(CH_OTHER, key_of(it));
    if (it.e >= 0) { set_element_shown(it.e, !element_shown(it.e), false); phd_publish(&E.lay); }
    else wkc_hotbar_ui_hud_toggle(it.host);
    alog("toggle %s", it.label.c_str());
}
void op_reset(Item& it) {
    begin_change(CH_OTHER, key_of(it));
    if (it.e >= 0) { const uint8_t h = E.lay.e[it.e].hidden; phd_reset(&E.lay, it.e); E.lay.e[it.e].hidden = h; phd_publish(&E.lay); }
    else wkc_hotbar_ui_hud_reset(it.host);
    say(it.label + " back to its own place and size.");
    alog("reset %s", it.label.c_str());
}
void reset_all_bars() {
    begin_change(CH_OTHER, -2);
    bool cross = false;
    for (int i = 0; i < E.nhosts; i++) { const int id = E.hosts[i].id; if (id >= 100 && id <= 102) cross = true; else wkc_hotbar_ui_hud_reset(id); }
    if (cross) wkc_hotbar_ui_hud_reset(100);
    say("Every hotbar back to its own place and size.");
    alog("reset all bars");
}
void reset_all() {
    begin_change(CH_OTHER, -3);
    for (int e = 0; e < PHD_COUNT; e++) phd_reset(&E.lay, e);
    phd_publish(&E.lay);
    bool cross = false;
    for (int i = 0; i < E.nhosts; i++) { const int id = E.hosts[i].id; if (id >= 100 && id <= 102) cross = true; else wkc_hotbar_ui_hud_reset(id); }
    if (cross) wkc_hotbar_ui_hud_reset(100);
    say("Every part back to the game's own place and size.");
}
void bring_on_screen() {   /* every bar where it is drawn (drawing already keeps them on screen), shown */
    begin_change(CH_OTHER, -4);
    int n = 0;
    for (auto& it : E.items) {
        if (!is_bar(it)) continue;
        float r[4] = {it.shown[0], it.shown[1], it.shown[2], it.shown[3]};
        on_screen(r);
        host_place_game(it, r, it.hp.pct, 0);
        if (it.hidden && it.hp.kind == 1) wkc_hotbar_ui_hud_set(it.host, 4, 1);
        n++;
    }
    commit_now();
    say(n ? "Every hotbar is on the screen (and shown)." : "No hotbar is on (Key Bind & Controls > Control Type).");
    alog("bring all bars on screen (%d)", n);
}
void split(const RsxOverlayFrame* f, bool on) {
    begin_change(CH_OTHER, -5);
    wkc_hotbar_ui_hud_split(f, on ? 1 : 0);
    commit_now();
    E.sel_key = 1000 + (on ? 101 : 100);
    say(on ? "The two sides now move and size on their own. \"Join sides\" puts them back together." : "The sides are one Cross Hotbar again.");
    alog("%s sides", on ? "split" : "join");
}

/* ------------------------------------------------------------------ drawing */
void eye(ImDrawList* dl, ImVec2 c, float r, bool open, ImU32 col) {
    dl->AddCircleFilled(c, r * 1.35f, IM_COL32(0, 0, 0, 150));
    dl->AddBezierQuadratic(ImVec2(c.x - r, c.y), ImVec2(c.x, c.y - r * 1.1f), ImVec2(c.x + r, c.y), col, 1.6f);
    dl->AddBezierQuadratic(ImVec2(c.x - r, c.y), ImVec2(c.x, c.y + r * 1.1f), ImVec2(c.x + r, c.y), col, 1.6f);
    if (open) dl->AddCircleFilled(c, r * 0.32f, col);
    else dl->AddLine(ImVec2(c.x - r, c.y + r * 0.8f), ImVec2(c.x + r, c.y - r * 0.8f), col, 2.0f);
}
void dashed(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 col, float th) {
    const float L = 7.0f;
    auto seg = [&](ImVec2 p, ImVec2 q) {
        const float len = std::hypot(q.x - p.x, q.y - p.y); if (len <= 0) return;
        for (float t = 0; t < len; t += 2 * L) {
            const float t1 = std::min(len, t + L);
            dl->AddLine(ImVec2(p.x + (q.x - p.x) * t / len, p.y + (q.y - p.y) * t / len), ImVec2(p.x + (q.x - p.x) * t1 / len, p.y + (q.y - p.y) * t1 / len), col, th);
        }
    };
    seg(a, ImVec2(b.x, a.y)); seg(ImVec2(b.x, a.y), b); seg(b, ImVec2(a.x, b.y)); seg(ImVec2(a.x, b.y), a);
}
/* window-pixel geometry of a part: box, eye (above the top-right corner, outside the handles), handle sizes */
/* handle / outline scale: 1 up to 1080p, the window height / 1080 above (2 at 2160p) */
float hs_scale() { return std::max(1.0f, ImGui::GetIO().DisplaySize.y / 1080.0f); }
struct Box { ImVec2 a, b; ImVec2 eye; float hs, edge; bool below; };
Box box_of(const RsxOverlayFrame* f, const Item& it) {
    Box bx; bx.a = to_win(it.shown[0], it.shown[1]); bx.b = to_win(it.shown[2], it.shown[3]);
    const float s = hs_scale();   /* handles: 16 px at 1080p, 32 px at 2160p */
    bx.hs = 12.0f * s;      /* corner hit: +-12 px (drawn 16 x 16) */
    bx.edge = 9.0f * s;     /* edge hit: 9 px either side of the outline */
    bx.below = bx.a.y < 30.0f * s;   /* no room above: label and eye under the box */
    bx.eye = ImVec2(bx.b.x - 30.0f * s, bx.below ? bx.b.y + 14.0f * s : bx.a.y - 14.0f * s);
    /* a hotbar: the eye beside its right edge (bars are often stacked: above it would sit on the next bar) */
    if (is_bar(it) && bx.b.x + 40.0f * s < ImGui::GetIO().DisplaySize.x) bx.eye = ImVec2(bx.b.x + 26.0f * s, (bx.a.y + bx.b.y) * 0.5f);
    return bx;
}
bool handles_shown(int i) { return i == E.sel || i == E.hover_prev || i == E.drag || (E.bars_only && is_bar(E.items[i])); }
bool item_drawn(int i) { const Item& it = E.items[i]; return it.on_screen || (E.show_ghosts && !it.ghost_never) || i == E.sel; }
void draw_items(const RsxOverlayFrame* f, int hover, int hover_part) {
    /* a full-screen canvas window ABOVE the bars' windows (the background list was under them), the toolbar above it */
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ds, ImGuiCond_Always);
    ImGui::Begin("##wkc_arrange_canvas", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float s = hs_scale();
    /* guides while dragging */
    if (E.drag >= 0 && E.guide_on) {
        const ImU32 gc = IM_COL32(90, 230, 255, 235);
        if (E.guide.vx) { const float x = to_win(E.guide.x, 0).x; dl->AddLine(ImVec2(x, 0), ImVec2(x, ds.y), gc, 2.0f * s); }
        if (E.guide.hy) { const float y = to_win(0, E.guide.y).y; dl->AddLine(ImVec2(0, y), ImVec2(ds.x, y), gc, 2.0f * s); }
    }
    for (int i = 0; i < (int)E.items.size(); i++) {
        const Item& it = E.items[i];
        if (!item_drawn(i)) continue;
        const Box bx = box_of(f, it);
        const bool sel = i == E.sel, hov = i == hover;
        const bool shown = it.e >= 0 ? element_shown(it.e) : !it.hidden;
        const bool bar = is_bar(it), locked = bar && it.hp.locked == 1;
        ImU32 col = !it.on_screen ? IM_COL32(170, 170, 180, 150) : sel ? IM_COL32(255, 215, 110, 255) : hov ? IM_COL32(255, 255, 255, 235)
                  : bar ? IM_COL32(120, 200, 255, 235) : IM_COL32(236, 200, 120, 190);
        if (!shown && !(bar && it.hp.kind != 1)) col = IM_COL32(255, 110, 100, sel ? 255 : 200);
        if (sel) dl->AddRectFilled(bx.a, bx.b, IM_COL32(255, 215, 110, 34));
        else if (bar) dl->AddRectFilled(bx.a, bx.b, IM_COL32(120, 200, 255, 18));
        if (!it.on_screen) dashed(dl, bx.a, bx.b, col, (sel ? 2.5f : 1.5f) * s);
        else {   /* a dark line under the coloured one: readable on any background */
            dl->AddRect(ImVec2(bx.a.x - 1, bx.a.y - 1), ImVec2(bx.b.x + 1, bx.b.y + 1), IM_COL32(0, 0, 0, 160), 0, 0, (sel ? 4.5f : 3.2f) * s);
            dl->AddRect(bx.a, bx.b, col, 0, 0, (sel || bar ? 2.5f : 1.8f) * s);
        }
        /* handles: big squares on the corners, bars on the edges (hovered one bright) */
        if (handles_shown(i) && !locked) {
            const float hz = 8.0f * s;   /* 16 px squares at 1080p */
            for (int c = 0; c < 4; c++) {
                const ImVec2 p(c == 0 || c == 3 ? bx.a.x : bx.b.x, c < 2 ? bx.a.y : bx.b.y);
                const bool hh = hov && hover_part == c;
                dl->AddRectFilled(ImVec2(p.x - hz - 1.5f * s, p.y - hz - 1.5f * s), ImVec2(p.x + hz + 1.5f * s, p.y + hz + 1.5f * s), IM_COL32(0, 0, 0, 200), 3.0f * s);
                dl->AddRectFilled(ImVec2(p.x - hz, p.y - hz), ImVec2(p.x + hz, p.y + hz), hh ? IM_COL32(255, 255, 255, 255) : col, 2.0f * s);
            }
            if (!it.world) {
                const float cx = (bx.a.x + bx.b.x) * 0.5f, cy = (bx.a.y + bx.b.y) * 0.5f, L = 14.0f * s, T = 5.0f * s;
                const float lw = std::min(L, (bx.b.x - bx.a.x) * 0.5f - hz - 2 * s), lh = std::min(L, (bx.b.y - bx.a.y) * 0.5f - hz - 2 * s);
                struct Eh { int h; ImVec2 a, b; };
                const Eh eh[4] = {{PHD_H_T, ImVec2(cx - lw, bx.a.y - T), ImVec2(cx + lw, bx.a.y + T)}, {PHD_H_B, ImVec2(cx - lw, bx.b.y - T), ImVec2(cx + lw, bx.b.y + T)},
                                  {PHD_H_L, ImVec2(bx.a.x - T, cy - lh), ImVec2(bx.a.x + T, cy + lh)}, {PHD_H_R, ImVec2(bx.b.x - T, cy - lh), ImVec2(bx.b.x + T, cy + lh)}};
                for (const Eh& e : eh) {
                    if (e.b.x - e.a.x < 2 * T - 0.5f && e.b.y - e.a.y < 2 * T - 0.5f) continue;
                    if ((e.h == PHD_H_T || e.h == PHD_H_B) ? lw < 4 * s : lh < 4 * s) continue;   /* too small: corners only */
                    const bool hh = hov && hover_part == e.h;
                    dl->AddRectFilled(ImVec2(e.a.x - 1.5f * s, e.a.y - 1.5f * s), ImVec2(e.b.x + 1.5f * s, e.b.y + 1.5f * s), IM_COL32(0, 0, 0, 200), T);
                    dl->AddRectFilled(e.a, e.b, hh ? IM_COL32(255, 255, 255, 255) : col, T);
                }
            }
        }
        eye(dl, bx.eye, 8.0f * s, shown, col);
        /* the name tag */
        std::string label = it.label;
        if (bar) {
            char pc[24]; std::snprintf(pc, sizeof pc, "  %d %%", it.hp.pct); label += pc;
            if (locked) label += "  (locked)";
            if (it.hp.kind != 1 && it.hidden) label += "  (shown only while L2 / R2 is held)";
            else if (!shown) label += "  HIDDEN";
        } else {
            if (!it.on_screen) label += it.ghost_never ? "  (not seen yet)" : "  (not on screen)";
            if (it.world) label += "  (size / hide)";
            if (!shown) label += "  HIDDEN";
        }
        const float fs = ImGui::GetFontSize() * (bar ? 1.0f : 0.9f);
        const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0, label.c_str());
        ImVec2 tp(std::min(bx.a.x + 2 * s, ds.x - ts.x - 4 * s), bx.below ? bx.b.y + 4 * s : bx.a.y - ts.y - 5 * s);
        if (bar && bx.a.x - ts.x - 18 * s >= 4 * s) tp = ImVec2(bx.a.x - ts.x - 18 * s, (bx.a.y + bx.b.y - ts.y) * 0.5f);   /* a hotbar: its name left of it */
        dl->AddRectFilled(ImVec2(tp.x - 4 * s, tp.y - 2 * s), ImVec2(tp.x + ts.x + 4 * s, tp.y + ts.y + 2 * s), IM_COL32(0, 0, 0, 185), 4.0f * s);
        dl->AddText(nullptr, fs, tp, bar ? (sel ? IM_COL32(255, 225, 140, 255) : IM_COL32(170, 225, 255, 255)) : col, label.c_str());
        { char nm[64]; std::snprintf(nm, sizeof nm, "hudbox:%s", it.e >= 0 ? phd_info(it.e)->key : it.label.c_str()); mark_rect(nm, bx.a, bx.b); }
    }
    ImGui::End();
    /* the toolbar above the outlines */
    if (ImGuiWindow* w = ImGui::FindWindowByName("Arrange###wkc_hud_edit")) ImGui::BringWindowToDisplayFront(w);
}

/* ------------------------------------------------------------------ mouse */
void lines_for(int except, PhdLines* L) {
    phd_lines_screen(L, PHD_W, PHD_H);
    for (int i = 0; i < (int)E.items.size(); i++) {
        if (i == except || E.items[i].world || !item_drawn(i)) continue;
        if (E.items[i].e >= 0 && !E.items[i].on_screen) continue;   /* ghosts are guesses: no snapping to them */
        phd_lines_add_rect(L, E.items[i].shown);
    }
}
ImGuiMouseCursor cursor_for(int h) {
    switch (h) {
    case PHD_H_TL: case PHD_H_BR: return ImGuiMouseCursor_ResizeNWSE;
    case PHD_H_TR: case PHD_H_BL: return ImGuiMouseCursor_ResizeNESW;
    case PHD_H_T: case PHD_H_B: return ImGuiMouseCursor_ResizeNS;
    case PHD_H_L: case PHD_H_R: return ImGuiMouseCursor_ResizeEW;
    case PHD_H_MOVE: return ImGuiMouseCursor_ResizeAll;
    default: return ImGuiMouseCursor_Arrow;
    }
}
/* one drag frame: the start state + the whole pointer delta (nothing accumulates) */
void drag_step(const RsxOverlayFrame* f, ImVec2 m) {
    (void)f;
    Item& it = E.items[E.drag];
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 g = to_game(m);
    const float dx = g.x - E.m0.x, dy = g.y - E.m0.y;
    if (!E.changed && std::fabs(dx) + std::fabs(dy) < 1.5f) return;   /* a click, not a drag (yet) */
    if (!E.changed) {
        if (refuse_locked(it)) { E.drag = -1; return; }
        E.changed = true; E.dirty = true;
        if (E.hist) phd_hist_push(E.hist, &g_before);
        E.group_kind = CH_NONE;
    }
    const bool alt = io.KeyAlt;
    PhdLines L; lines_for(E.drag, &L);
    const PhdLines* lp = E.snap_lines && !alt ? &L : nullptr;
    const int grid = E.lay.snap && !alt ? E.lay.grid : 0;
    PhdGuide gd{};
    if (E.drag_h == PHD_H_MOVE) {
        if (it.world) return;
        float ox, oy; phd_snap_move(E.r0, dx, dy, lp, PHD_SNAP_PX, grid, &ox, &oy, &gd);
        float r[4] = {E.r0[0] + ox, E.r0[1] + oy, E.r0[2] + ox, E.r0[3] + oy};
        if (it.e >= 0) {
            on_screen(r);
            PhdXform x = E.xf0;
            phd_move(&x, E.nat0, r[0] - E.r0[0], r[1] - E.r0[1], 0);
            E.lay.e[it.e] = x; phd_publish(&E.lay);
            std::memcpy(it.shown, r, sizeof r);
        } else {
            on_screen(r);
            host_place_game(it, r, E.pct0, 0);
            std::memcpy(it.shown, r, sizeof r);
        }
    } else {
        const bool shift = io.KeyShift;
        if (it.e >= 0) {
            const bool free_ok = shift && (phd_info(it.e)->flags & PHD_F_FREE) && !it.world;
            const float s0 = std::max(0.01f, E.xf0.sx);
            const float kmin = free_ok ? 0.05f : PHD_SCALE_MIN / s0, kmax = free_ok ? 20.0f : PHD_SCALE_MAX / s0;
            float out[4], kx, ky;
            phd_resize_rect(E.r0, E.drag_h, g.x, g.y, free_ok ? 1 : 0, kmin, kmax, it.world ? nullptr : lp, PHD_SNAP_PX, out, &kx, &ky, &gd);
            PhdXform x = E.xf0;
            if (it.world) { x.sx = x.sy = std::max(PHD_SCALE_MIN, std::min(PHD_SCALE_MAX, E.xf0.sx * kx)); }
            else {
                phd_xf_fit(&x, E.nat0, out, free_ok ? 1 : 0);
                float r[4]; phd_apply_rect(&x, E.nat0, r); float ddx, ddy; phd_keep_on_screen(r, PHD_W, PHD_H, &ddx, &ddy);
                if (ddx != 0 || ddy != 0) phd_move(&x, E.nat0, ddx, ddy, 0);
            }
            E.lay.e[it.e] = x; phd_publish(&E.lay);
        } else if (shift && it.hp.kind == 1) {
            /* a keyboard bar + Shift: its SHAPE follows the drag (12x1 6x2 4x3 3x4 2x6 1x12), the opposite corner stays */
            float out[4], kx, ky;
            phd_resize_rect(E.r0, E.drag_h, g.x, g.y, 1, 0.05f, 20.0f, nullptr, 0, out, &kx, &ky, &gd);
            const float ww = std::max(4.0f, out[2] - out[0]), wh = std::max(4.0f, out[3] - out[1]);
            static const int shapes[6] = {12, 6, 4, 3, 2, 1};
            int best = E.cols0; float bd = FLT_MAX, bw = 1, bh = 1;
            for (int c : shapes) {
                float w, h; host_size_game(it, E.pct0, c, &w, &h);
                const float d = std::fabs(std::log((w / h) / (ww / wh)));
                if (d < bd) { bd = d; best = c; bw = w; bh = h; }
            }
            int pct = (int)std::lround(E.pct0 * std::sqrt((ww * wh) / (bw * bh)));
            pct = std::max(it.hp.lo, std::min(it.hp.hi, pct));
            float w, h; host_size_game(it, pct, best, &w, &h);
            const int hd = E.drag_h;
            const float x0 = (hd == PHD_H_TL || hd == PHD_H_BL || hd == PHD_H_L) ? E.r0[2] - w : E.r0[0];
            const float y0 = (hd == PHD_H_TL || hd == PHD_H_TR || hd == PHD_H_T) ? E.r0[3] - h : E.r0[1];
            float r[4] = {x0, y0, x0 + w, y0 + h};
            on_screen(r);
            host_place_game(it, r, pct, best);
            gd = PhdGuide{};
        } else {
            const float kmin = (float)it.hp.lo / E.pct0, kmax = (float)it.hp.hi / E.pct0;
            float out[4], kx, ky;
            phd_resize_rect(E.r0, E.drag_h, g.x, g.y, 0, kmin, kmax, lp, PHD_SNAP_PX, out, &kx, &ky, &gd);
            float r[4];
            const int pct = phd_resize_pct(E.r0, E.drag_h, E.pct0, kx, it.hp.lo, it.hp.hi, &gd, r);
            on_screen(r);
            host_place_game(it, r, pct, 0);
        }
    }
    E.guide = gd; E.guide_on = gd.vx || gd.hy;
}
void mouse(const RsxOverlayFrame* f, int* hover_out, int* part_out) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool over_ui = ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) || ImGui::IsAnyItemActive();
    const ImVec2 m = io.MousePos;
    int hover = -1, part = PHD_H_NONE;
    if (E.drag < 0 && !over_ui) {
        /* 1. handles of the parts that show them (the selected one first) */
        for (int pass = 0; pass < 2 && hover < 0; pass++)
            for (int i = 0; i < (int)E.items.size() && hover < 0; i++) {
                if ((pass == 0) != (i == E.sel) || !item_drawn(i) || !handles_shown(i)) continue;
                const Item& it = E.items[i];
                if (is_bar(it) && it.hp.locked == 1) continue;
                const Box bx = box_of(f, it);
                const float r[4] = {bx.a.x, bx.a.y, bx.b.x, bx.b.y};
                int h = phd_hit_handles(r, m.x, m.y, bx.hs, bx.edge);
                if (it.world && h >= PHD_H_T && h <= PHD_H_L) h = PHD_H_NONE;
                if (h >= PHD_H_TL && h <= PHD_H_L) { hover = i; part = h; }
            }
        /* 2. an eye */
        for (int i = 0; i < (int)E.items.size() && hover < 0; i++) {
            if (!item_drawn(i)) continue;
            const Box bx = box_of(f, E.items[i]);
            if (std::hypot(m.x - bx.eye.x, m.y - bx.eye.y) <= 11.0f * hs_scale()) { hover = i; part = 100; }
        }
        /* 3. inside: the selected part, then the smallest box under the pointer */
        if (hover < 0) {
            float best = FLT_MAX;
            for (int i = 0; i < (int)E.items.size(); i++) {
                if (!item_drawn(i)) continue;
                const Box bx = box_of(f, E.items[i]);
                if (m.x < bx.a.x || m.x > bx.b.x || m.y < bx.a.y || m.y > bx.b.y) continue;
                const float area = (bx.b.x - bx.a.x) * (bx.b.y - bx.a.y) * (i == E.sel ? 0.25f : 1.0f);
                if (area < best) { best = area; hover = i; part = PHD_H_MOVE; }
            }
        }
    }
    *hover_out = E.drag >= 0 ? E.drag : hover;
    *part_out = E.drag >= 0 ? E.drag_h : part;
    E.hover_prev = *hover_out;
    if (*hover_out >= 0 && *part_out >= PHD_H_TL && *part_out <= PHD_H_MOVE && !(E.items[*hover_out].world && *part_out == PHD_H_MOVE))
        ImGui::SetMouseCursor(cursor_for(*part_out));
    /* wheel over a part = size about its middle (Ctrl: 1 %) */
    if (E.drag < 0 && !over_ui && hover >= 0 && io.MouseWheel != 0.0f) {
        Item& it = E.items[hover];
        select_item(hover);
        if (!refuse_locked(it)) {
            begin_change(CH_WHEEL, key_of(it));
            const float k = std::pow(io.KeyCtrl ? 1.01f : 1.05f, io.MouseWheel);
            scale_item(it, k);
            alog("wheel %s %+.0f -> %d %%", it.label.c_str(), io.MouseWheel, is_bar(it) ? it.hp.pct : (int)std::lround(E.lay.e[it.e].sx * 100));
        }
    }
    if (E.drag < 0 && !over_ui && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hover >= 0) { select_item(hover); op_reset(E.items[hover]); return; }
    if (E.drag < 0 && !over_ui && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hover >= 0) {
        select_item(hover);
        if (part == 100) { op_toggle(E.items[hover]); return; }
        Item& it = E.items[hover];
        if (it.world && part == PHD_H_MOVE) { say(it.label + " follows what it belongs to: size and hide only."); return; }
        E.drag = hover; E.drag_key = key_of(it); E.drag_h = part; E.m0 = to_game(m); E.changed = false; E.guide_on = false;
        std::memcpy(E.r0, it.shown, sizeof E.r0);
        if (it.e >= 0) { native_of(it, E.nat0); E.xf0 = E.lay.e[it.e]; }
        else { E.pct0 = it.hp.pct; E.cols0 = it.hp.cols; }
        snap(&g_before);
        return;
    }
    if (E.drag >= 0 && E.drag < (int)E.items.size()) {
        const bool release = !ImGui::IsMouseDown(ImGuiMouseButton_Left);
        drag_step(f, m);
        if (release && E.drag >= 0) {
            Item& it = E.items[E.drag];
            if (E.changed) {
                if (is_bar(it)) commit_now();
                const char* what = E.drag_h == PHD_H_MOVE ? "move" : "resize";
                WkcHostProps p{}; if (is_bar(it)) wkc_hotbar_ui_hud_props(it.host, &p);
                alog("%s %s handle %d -> %.1f %.1f %.1f %.1f (%d %%)%s%s", what, it.label.c_str(), E.drag_h, it.shown[0], it.shown[1], it.shown[2], it.shown[3],
                     is_bar(it) ? p.pct : (int)std::lround(E.lay.e[std::max(0, it.e)].sx * 100), E.guide.vx ? " guide-x" : "", E.guide.hy ? " guide-y" : "");
            }
            E.drag = -1; E.guide_on = false;
        } else if (release) { E.drag = -1; E.guide_on = false; }
    }
}

/* ------------------------------------------------------------------ controller + keyboard */
void pad_and_keys(const RsxOverlayFrame* f) {
    PciPadState p; pc_input_raw_pad(&p);
    const double t = now_ms();
    /* WKC local (freeze fix): Escape from the window (ImGui) or from KEY_FILE (test runs) */
    const bool esc = pc_input_key_file_pressed(0x1B) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (!E.pad_ready) { E.pad.prev = p.buttons; E.pad_t = t; E.pad_ready = true; return; }   /* the press that opened the editor */
    PhdPadIn in{}; in.buttons = p.buttons;
    in.lx = (p.lx - 128) / 127.0f; in.ly = (p.ly - 128) / 127.0f;
    float mx, my, k;
    const double dt = std::min(100.0, t - E.pad_t); E.pad_t = t;
    if (E.asking) {   /* the "Save?" box: Cross save, Square throw away, Circle keep editing */
        const uint16_t pressed = (uint16_t)(p.buttons & ~E.pad.prev); E.pad.prev = p.buttons;
        if (pressed & 0x4000) close_editor(true);
        else if (pressed & 0x8000) close_editor(false);
        else if (pressed & 0x2000) E.popup_close = true;
        else if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) close_editor(true);
        else if (esc) E.popup_close = true;
        return;
    }
    if (E.items.empty()) {
        if (esc) close_editor(false);
        return;
    }
    E.pad.sel = E.sel;
    const int r = phd_pad_step(&E.pad, &in, t, dt, (int)E.items.size(), &mx, &my, &k);
    if (r & PHD_PAD_SEL) { select_item(E.pad.sel); alog("pad select %s", E.items[E.sel].label.c_str()); }
    Item& it = E.items[E.sel];
    if (r & (PHD_PAD_MOVE | PHD_PAD_SCALE)) {
        if (!refuse_locked(it)) {
            begin_change(CH_PAD, key_of(it));
            if (!E.pad_moving) alog("pad %s %s", r & PHD_PAD_MOVE ? "move" : "size", it.label.c_str());
            E.pad_moving = true;
            if (r & PHD_PAD_MOVE) move_by(it, mx, my);
            if (r & PHD_PAD_SCALE) {
                if (is_bar(it)) {   /* whole percents: the factor collects until it makes one */
                    E.pad_k *= k;
                    const int want = (int)std::lround(it.hp.pct * E.pad_k);
                    if (want != it.hp.pct) { set_pct(it, want); E.pad_k = 1.0f; }
                } else scale_item(it, k);
            }
        }
    } else if (E.pad_moving) {
        E.pad_moving = false; E.pad_k = 1.0f;
        alog("pad done %s at %.1f %.1f (%d %%)", it.label.c_str(), it.shown[0], it.shown[1], is_bar(it) ? it.hp.pct : 0);
    }
    if (r & PHD_PAD_HIDE) op_toggle(it);
    if (r & PHD_PAD_RESET) op_reset(it);
    if (r & PHD_PAD_UNDO) undo();
    if (r & PHD_PAD_SAVE) { close_editor(true); return; }
    if (r & PHD_PAD_CANCEL) { if (E.dirty) E.confirm = true; else close_editor(false); return; }
    /* keyboard (not while typing into the panel) */
    if (ImGui::GetIO().WantTextInput) return;
    const bool sh = ImGui::GetIO().KeyShift, ctrl = ImGui::GetIO().KeyCtrl;
    if (ImGui::IsKeyPressed(ImGuiKey_Tab)) select_item((E.sel + (sh ? (int)E.items.size() - 1 : 1)) % (int)E.items.size());
    const float step = sh ? 10.0f : 1.0f;
    float kx = 0, ky = 0;
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) kx -= step;
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) kx += step;
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) ky -= step;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) ky += step;
    Item& cur = E.items[E.sel];
    if ((kx || ky) && !refuse_locked(cur)) { begin_change(CH_NUDGE, key_of(cur)); move_by(cur, kx, ky); alog("nudge %s %+.0f %+.0f", cur.label.c_str(), kx, ky); }
    const float ks = ctrl ? 1.01f : 1.05f;
    if ((ImGui::IsKeyPressed(ImGuiKey_Equal) || ImGui::IsKeyPressed(ImGuiKey_KeypadAdd)) && !refuse_locked(cur)) { begin_change(CH_KEYSIZE, key_of(cur)); scale_item(cur, ks); }
    if ((ImGui::IsKeyPressed(ImGuiKey_Minus) || ImGui::IsKeyPressed(ImGuiKey_KeypadSubtract)) && !refuse_locked(cur)) { begin_change(CH_KEYSIZE, key_of(cur)); scale_item(cur, 1.0f / ks); }
    if (ImGui::IsKeyPressed(ImGuiKey_H, false) && !ctrl) op_toggle(cur);
    if (ctrl && !sh && ImGui::IsKeyPressed(ImGuiKey_Z, false)) undo();
    if (ctrl && (ImGui::IsKeyPressed(ImGuiKey_Y, false) || (sh && ImGui::IsKeyPressed(ImGuiKey_Z, false)))) redo();
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) { close_editor(true); return; }
    if (esc) { if (E.dirty) E.confirm = true; else close_editor(false); }
    (void)f;
}

/* ------------------------------------------------------------------ the panel */
void toolbar(const RsxOverlayFrame* f) {
    const float s = f->scale;
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * (E.bars_only ? 0.05f : 0.30f)), ImGuiCond_Appearing, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.90f);
    const char* title = E.bars_only ? "Move / resize hotbars###wkc_hud_edit" : "Edit HUD Layout###wkc_hud_edit";
    ImGui::Begin(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    /* row 1: save / cancel / undo / redo / resets */
    if (ImGui::Button(E.nested ? "Save (back to slots)" : "Save")) close_editor(true);
    mark("hudedit:save");
    ImGui::SameLine(); if (ImGui::Button("Cancel")) { if (E.dirty) E.confirm = true; else close_editor(false); }
    mark("hudedit:cancel");
    if (!E.open) { ImGui::End(); return; }
    ImGui::SameLine(0, 14 * s);
    ImGui::BeginDisabled(!E.hist || E.hist->undo.n == 0); if (ImGui::Button("Undo")) undo(); ImGui::EndDisabled();
    mark("hudedit:undo");
    ImGui::SameLine(); ImGui::BeginDisabled(!E.hist || E.hist->redo.n == 0); if (ImGui::Button("Redo")) redo(); ImGui::EndDisabled();
    mark("hudedit:redo");
    ImGui::SameLine(0, 14 * s);
    if (ImGui::Button("Bring all bars on screen")) bring_on_screen();
    mark("hudedit:bring");
    ImGui::SameLine(); if (ImGui::Button("Reset all bars")) reset_all_bars();
    mark("hudedit:resetbars");
    if (!E.bars_only) { ImGui::SameLine(); if (ImGui::Button("Reset whole HUD")) reset_all(); mark("hudedit:resetall"); }
    /* row 2: snapping, what is shown */
    bool sl = E.snap_lines; if (ImGui::Checkbox("Snap to edges, middle and other parts", &sl)) E.snap_lines = sl;
    mark("hudedit:snaplines");
    ImGui::SameLine(); ImGui::TextColored(kDim, "(hold Alt: off)");
    ImGui::SameLine(0, 14 * s);
    bool sn = E.lay.snap != 0; if (ImGui::Checkbox("Grid", &sn)) { E.lay.snap = sn; phd_publish(&E.lay); }
    mark("hudedit:snap");
    ImGui::SameLine(); ImGui::SetNextItemWidth(96 * s);
    int g = E.lay.grid; if (ImGui::SliderInt("##grid", &g, 2, 32, "%d px")) { E.lay.grid = (uint8_t)g; phd_publish(&E.lay); }
    if (!E.nested) {
        ImGui::SameLine(0, 14 * s);
        bool bo = E.bars_only; if (ImGui::Checkbox("Hotbars only", &bo)) { E.bars_only = bo; E.sel_key = -1; }
        mark("hudedit:barsonly");
        if (!E.bars_only) { ImGui::SameLine(); ImGui::Checkbox("Boxes of parts not on screen", &E.show_ghosts); }
    }
    /* the selected part */
    ImGui::Separator();
    if (E.items.empty()) ImGui::TextColored(kWarn, "No hotbar is on: Key Bind & Controls > Control Type (Cross Hotbar or Keyboard Hotbar).");
    if (E.sel >= 0 && E.sel < (int)E.items.size()) {
        Item& it = E.items[E.sel];
        const int key = key_of(it);
        ImGui::TextColored(kGold, "%s", it.label.c_str());
        ImGui::SameLine(); ImGui::TextColored(kDim, "%s", !it.on_screen ? (it.ghost_never ? "(not seen yet: its box is a guess until it is drawn once)" : "(not on screen now: the box is where it was last seen)")
                                                        : it.world ? "(follows what it belongs to: size, hide, opacity)" : is_bar(it) ? "(drag it anywhere; corners / edges / wheel = size)" : "");
        /* X / Y (the game's 1280 x 720 space) */
        if (!it.world) {
            ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted("X"); ImGui::SameLine(); ImGui::SetNextItemWidth(80 * s);
            float x = std::round(it.shown[0]), y = std::round(it.shown[1]);
            const float x_old = x, y_old = y;
            ImGui::BeginDisabled(is_bar(it) && it.hp.locked == 1);
            const bool cx = ImGui::DragFloat("##px", &x, 1.0f, -2000.0f, 4000.0f, "%.0f");
            if (ImGui::IsItemActivated()) begin_change(CH_FIELD, key);
            mark("hudedit:x");
            ImGui::SameLine(); ImGui::TextUnformatted("Y"); ImGui::SameLine(); ImGui::SetNextItemWidth(80 * s);
            const bool cy = ImGui::DragFloat("##py", &y, 1.0f, -2000.0f, 4000.0f, "%.0f");
            if (ImGui::IsItemActivated()) begin_change(CH_FIELD, key);
            mark("hudedit:y");
            ImGui::EndDisabled();
            if (cx || cy) move_by(it, x - x_old, y - y_old);
            ImGui::SameLine(); ImGui::TextColored(kDim, "(of 1280 x 720)");
            ImGui::SameLine(0, 14 * s);
        }
        if (is_bar(it)) {
            ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted("Size"); ImGui::SameLine(); ImGui::SetNextItemWidth(150 * s);
            int pct = it.hp.pct;
            ImGui::BeginDisabled(it.hp.locked == 1);
            if (ImGui::SliderInt("##psize", &pct, it.hp.lo, it.hp.hi, "%d %%")) set_pct(it, pct);
            if (ImGui::IsItemActivated()) begin_change(CH_FIELD, key);
            ImGui::EndDisabled();
            mark("hudedit:size");
            ImGui::SameLine(); ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted(it.hp.kind == 1 ? "Opacity" : "Opacity, held side"); ImGui::SameLine(); ImGui::SetNextItemWidth(120 * s);
            int op = it.hp.op;
            if (ImGui::SliderInt("##pop", &op, it.hp.op_lo, it.hp.op_hi, "%d %%")) { wkc_hotbar_ui_hud_set(it.host, 1, op); commit_soon(); }
            if (ImGui::IsItemActivated()) begin_change(CH_FIELD, key);
            if (it.hp.op2 >= 0) {
                ImGui::SameLine(); ImGui::TextUnformatted("other"); ImGui::SameLine(); ImGui::SetNextItemWidth(120 * s);
                int o2 = it.hp.op2;
                if (ImGui::SliderInt("##pop2", &o2, 0, 100, "%d %%")) { wkc_hotbar_ui_hud_set(it.host, 2, o2); commit_soon(); }
                if (ImGui::IsItemActivated()) begin_change(CH_FIELD, key);
            }
            /* second line: shape / lock (keyboard), split / join (Cross), reset, hide */
            if (it.hp.kind == 1) {
                ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted("Shape"); ImGui::SameLine(); ImGui::SetNextItemWidth(90 * s);
                char cur[16]; std::snprintf(cur, sizeof cur, "%dx%d", it.hp.cols, PCH_SLOTS / std::max(1, it.hp.cols));
                if (ImGui::BeginCombo("##pshape", cur)) {
                    static const int shapes[] = {12, 6, 4, 3, 2, 1};
                    for (int c : shapes) { char t2[16]; std::snprintf(t2, sizeof t2, "%dx%d", c, PCH_SLOTS / c); if (ImGui::Selectable(t2, it.hp.cols == c) && c != it.hp.cols) { begin_change(CH_OTHER, key); set_cols(it, c); } }
                    ImGui::EndCombo();
                }
                ImGui::SameLine(); ImGui::TextColored(kDim, "(or Shift + drag a corner)");
                ImGui::SameLine(0, 14 * s);
                bool lk = it.hp.locked == 1; if (ImGui::Checkbox("Locked", &lk)) { begin_change(CH_OTHER, key); wkc_hotbar_ui_hud_set(it.host, 3, lk ? 1 : 0); commit_now(); }
                mark("hudedit:lock");
                ImGui::SameLine(0, 14 * s);
            } else {
                if (it.hp.split == 1) { if (ImGui::Button("Join sides")) split(f, false); mark("hudedit:join"); }
                else { if (ImGui::Button("Split sides")) split(f, true); mark("hudedit:split"); }
                ImGui::SameLine(); ImGui::TextColored(kDim, it.hp.split == 1 ? "(each side moves and sizes on its own)" : "(place / size the left and right sides on their own)");
                ImGui::SameLine(0, 14 * s);
            }
            if (ImGui::Button("Reset this bar")) op_reset(it);
            mark("hudedit:resetthis");
            ImGui::SameLine();
            if (it.hp.kind == 1) { bool on = !it.hidden; if (ImGui::Checkbox("Shown", &on)) op_toggle(it); }
            else { bool on = !it.hidden; if (ImGui::Checkbox("Always shown", &on)) op_toggle(it); if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off = only while L2 / R2 is held."); }
        } else if (it.e >= 0) {
            PhdXform& x = E.lay.e[it.e];
            ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted("Size"); ImGui::SameLine(); ImGui::SetNextItemWidth(170 * s);
            float pct = x.sx * 100.0f;
            if (ImGui::SliderFloat("##hs", &pct, PHD_SCALE_MIN * 100, PHD_SCALE_MAX * 100, "%.0f %%", ImGuiSliderFlags_Logarithmic)) scale_item(it, (pct / 100.0f) / std::max(0.01f, x.sx));
            if (ImGui::IsItemActivated()) begin_change(CH_FIELD, key);
            ImGui::SameLine(); ImGui::TextUnformatted("Opacity"); ImGui::SameLine(); ImGui::SetNextItemWidth(130 * s);
            int op = x.opacity;
            if (ImGui::SliderInt("##ho", &op, 0, 100, "%d %%")) { x.opacity = (uint8_t)op; phd_publish(&E.lay); }
            if (ImGui::IsItemActivated()) begin_change(CH_FIELD, key);
            ImGui::SameLine();
            bool shown = element_shown(it.e);
            if (ImGui::Checkbox("Shown##hsh", &shown)) op_toggle(it);
            ImGui::SameLine(); if (ImGui::Button("Reset this")) op_reset(it);
            if (game_opt_of(it.e) >= 0) { ImGui::SameLine(); ImGui::TextColored(kDim, "Shown / hidden = the game's own option."); }
        }
    }
    ImGui::Separator();
    if (ImGui::TreeNode("How to use it")) {   /* the window can be dragged by its title */
        ImGui::TextColored(kDim, "Mouse: drag a part anywhere = move; its corners / edges = size (Shift: free; a keyboard bar changes shape);");
        ImGui::TextColored(kDim, "       the wheel over it = size (Ctrl: 1 %% steps); right-click = reset it; the eye = hide / show.");
        ImGui::TextColored(kDim, "Snapping: screen edges, the middle lines and the other parts, with guide lines; hold Alt = no snapping.");
        ImGui::TextColored(kDim, "Keys: Tab next, arrows move 1 px (Shift 10), + / - size, Ctrl+Z undo, Ctrl+Y redo, Enter save, Escape cancel.");
        ImGui::TextColored(kDim, "Controller: D-pad choose, left stick move, R2 / L2 size, Square reset, Triangle hide, Select undo, Start save, Circle cancel.");
        ImGui::TextColored(kDim, "A part always stays on the screen. Drag this window by its title if it covers something.");
        ImGui::TreePop();
    }
    if (!E.note.empty() && now_ms() < E.note_until) ImGui::TextColored(kGold, "%s", E.note.c_str());
    ImGui::End();
    /* leaving with changes */
    if (E.confirm) { ImGui::OpenPopup("Save the changes?"); E.confirm = false; }
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Save the changes?", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
        ImGui::TextUnformatted(E.bars_only ? "You moved or resized hotbars." : "You changed the HUD layout.");
        if (E.popup_close) { E.popup_close = false; ImGui::CloseCurrentPopup(); }
        if (ImGui::Button("Save")) { close_editor(true); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine(); if (ImGui::Button("Throw away")) { close_editor(false); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine(); if (ImGui::Button("Keep editing")) ImGui::CloseCurrentPopup();
        ImGui::TextColored(kDim, "Controller: Cross = Save, Square = Throw away, Circle = Keep editing.  Keys: Enter = Save, Escape = Keep editing.");
        ImGui::EndPopup();
    }
    E.asking = ImGui::IsPopupOpen("Save the changes?");
}
}   // namespace

/* ===================================================================== called by overlay_ui.cpp / hotbar_ui.cpp */
extern "C" void wkc_hud_ui_edit(int on) { if (on) { E.want_open = true; E.want_mode = 0; } else E.want_close = true; }
/* WKC local (hotbar HB4): the arrange mode for the hotbars (bars_only) -- nested = from the slot editor (its pause stays,
 * Save / Cancel go back to it) */
extern "C" void wkc_hud_ui_arrange(int bars_only, int nested) { E.want_open = true; E.want_mode = nested ? 2 : bars_only ? 1 : 0; }
extern "C" int wkc_hud_ui_editing(void) { return E.open; }
extern "C" int wkc_hud_ui_nested(void) { return E.open && E.nested; }
/* every present: the F3 key and the harness can open the editor even when nothing else is on the overlay */
extern "C" int wkc_hud_ui_wanted(void) {
    if (pc_input_ui_pressed(PCI_UI_HUD_EDIT)) { if (E.open) E.want_close = true; else { E.want_open = true; E.want_mode = 0; } }
    const int r = phd_take_edit_request();
    if (r == 1 || r == 2) { E.want_open = true; E.want_mode = r == 2 ? 1 : 0; } else if (r == 0) E.want_close = true;
    return (E.open || E.want_open || E.want_close) ? 1 : 0;
}
extern "C" int wkc_hud_ui_frame(const RsxOverlayFrame* f) {
    if (E.want_open) { E.want_open = false; open_editor(E.want_mode); }
    if (E.want_close) { E.want_close = false; close_editor(true); }
    if (!E.open) return 0;
    if (E.nested && !wkc_hotbar_ui_editing()) { close_editor(true); return 0; }   /* the slot editor closed under it */
    build_items(f);
    int hover = -1, part = PHD_H_NONE;
    toolbar(f);
    if (!E.open) return 0;
    mouse(f, &hover, &part);
    pad_and_keys(f);
    if (!E.open) return 0;
    if (E.commit_due > 0 && E.drag < 0 && now_ms() >= E.commit_due) commit_now();
    draw_items(f, hover, part);
    return RSX_OVL_WANT_MOUSE | RSX_OVL_WANT_KEYS | RSX_OVL_WANT_PAD | RSX_OVL_NO_PAD_NAV | RSX_OVL_INTERACTIVE;
}

/* ---- HUD window tabs ---- */
namespace {
const char* menu_text(uint32_t id, const char* fallback) { const char* t = id ? hb_assets_menu_text(id) : nullptr; return t && *t ? t : fallback; }
std::string opt_value_text(int o, int v) {
    const uint32_t id = phd_opt_value_id(o, v);
    if (!id) return std::to_string(v);
    return menu_text(id, std::to_string(v).c_str());
}
void option_row(int o, float s, void (*saved)(const char*)) {
    static const int vals_minimap[] = {0, 1, 2}, vals_onoff[] = {1, 0}, vals_lines[] = {0, 1, 3, 5, 7}, vals_pos[] = {0, 1}, vals_font[] = {2, 1, 0};
    const int* vals = vals_onoff; int nv = 2;
    if (o == PHD_OPT_MINIMAP) { vals = vals_minimap; nv = 3; }
    else if (o == PHD_OPT_LINES) { vals = vals_lines; nv = 5; }
    else if (o == PHD_OPT_POS) { vals = vals_pos; nv = 2; }
    else if (o == PHD_OPT_FONT) { vals = vals_font; nv = 3; }
    PhdGame g{}; const bool have = phd_game_get(&g) != 0;
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(kGold, "%s", menu_text(phd_opt_name_id(o), "?"));
    ImGui::SameLine(330 * s);
    ImGui::BeginDisabled(!have);
    ImGui::PushID(500 + o);
    if (o == PHD_OPT_TRANSP) {
        int v = have ? g.v[o] : 0; ImGui::SetNextItemWidth(220 * s);
        if (ImGui::SliderInt("##tr", &v, 0, 10)) {}
        if (ImGui::IsItemDeactivatedAfterEdit()) { phd_game_request(o, v, 1); if (saved) saved("Changed in the game's own settings."); }
    } else {
        for (int i = 0; i < nv; i++) {
            if (i) ImGui::SameLine();
            const std::string lab = opt_value_text(o, vals[i]) + "##v" + std::to_string(vals[i]);
            if (ImGui::RadioButton(lab.c_str(), have && g.v[o] == vals[i])) { phd_game_request(o, vals[i], 1); if (saved) saved("Changed in the game's own settings."); }
            { char nm[48]; std::snprintf(nm, sizeof nm, "opt:%d:%d", o, vals[i]); mark(nm); }
        }
    }
    ImGui::PopID();
    ImGui::EndDisabled();
}
}   // namespace
extern "C" void wkc_hud_ui_layout_tab(float s, void (*saved)(const char*)) {
    static bool started = false; if (!started) { started = true; hb_assets_start(nullptr, nullptr); }
    PciConfig c; pc_input_get_config(&c);
    char key[40] = ""; pci_code_name(c.bind[PCI_UI_HUD_EDIT][0], key, sizeof key);
    ImGui::Spacing();
    if (ImGui::Button("Edit HUD Layout")) { wkc_hud_ui_edit(1); if (saved) saved("edit"); }
    mark("hud:edit");
    ImGui::SameLine(); ImGui::TextColored(kDim, "Move, resize and hide every part of the HUD by dragging.%s%s%s", key[0] ? "  Key: " : "", key, key[0] ? "" : "");
    ImGui::Spacing();
    PhdLayout l; phd_get(&l);
    int changed = 0, hidden = 0;
    for (int e = 0; e < PHD_COUNT; e++) { if (!phd_xf_is_identity(&l.e[e])) changed++; if (l.e[e].hidden) hidden++; }
    ImGui::TextColored(kDim, "%d of %d parts changed, %d hidden. Saved in hud-layout.ini (works at every window size).", changed, PHD_COUNT, hidden);
    if (ImGui::Button("Reset the whole HUD layout")) {
        for (int e = 0; e < PHD_COUNT; e++) phd_reset(&l, e);
        if (saved) saved(phd_save(&l) ? "HUD layout reset. Saved." : "Could not save hud-layout.ini");
    }
    mark("hud:resetlayout");
    ImGui::SameLine(); ImGui::TextColored(kDim, "Everything back to the game's own places (the hotbars keep theirs).");
}
extern "C" void wkc_hud_ui_elements_tab(float s, void (*saved)(const char*)) {
    static bool started = false; if (!started) { started = true; hb_assets_start(nullptr, nullptr); }
    PhdLayout l; phd_get(&l);
    PhdGame g{}; const bool have = phd_game_get(&g) != 0;
    ImGui::Spacing();
    ImGui::TextColored(kDim, "Tick = shown. Where the game has its own option, this IS that option (the game's System menu shows the same).");
    if (!have) ImGui::TextColored(kWarn, "The game's own options can be changed once the game has started (after the title screen).");
    if (ImGui::BeginTable("##hudel", 2, ImGuiTableFlags_SizingStretchSame)) {
        for (int e = 0; e < PHD_COUNT; e++) {
            ImGui::TableNextColumn();
            const int o = game_opt_of(e);
            bool on = o >= 0 && have ? g.v[o] != 0 : !l.e[e].hidden;
            ImGui::BeginDisabled(o >= 0 && !have);
            char lab[96]; std::snprintf(lab, sizeof lab, "%s%s##el%d", phd_info(e)->label, o >= 0 ? "  (game option)" : "", e);
            if (ImGui::Checkbox(lab, &on)) {
                if (o >= 0) { int v = on ? 1 : 0; if (on && o == PHD_OPT_LINES) v = 5; phd_game_request(o, v, 1); if (saved) saved("Changed in the game's own settings."); }
                else { l.e[e].hidden = on ? 0 : 1; if (saved) saved(phd_save(&l) ? "Saved." : "Could not save hud-layout.ini"); }
            }
            { char nm[48]; std::snprintf(nm, sizeof nm, "el:%s", phd_info(e)->key); mark(nm); }
            ImGui::EndDisabled();
        }
        ImGui::EndTable();
    }
    ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
    ImGui::TextColored(kGold, "%s", menu_text(0x72D28D54u, "Game Settings"));
    for (int o : {PHD_OPT_MINIMAP, PHD_OPT_HPMP, PHD_OPT_NAMES, PHD_OPT_DAMAGE, PHD_OPT_RANGE}) option_row(o, s, saved);
    ImGui::Spacing();
    ImGui::TextColored(kGold, "%s", menu_text(0x9CDCEC78u, "Text Settings"));
    for (int o : {PHD_OPT_LINES, PHD_OPT_TRANSP, PHD_OPT_POS, PHD_OPT_FONT}) option_row(o, s, saved);
}
/* HUD > Overlay: the UI scale of the full-screen menus (hud-settings.ini ui_scale) */
extern "C" int wkc_hud_ui_scale_row(float s, int* pct) {
    ImGui::TextColored(kGold, "UI scale"); ImGui::SameLine(0, 18 * s);
    ImGui::SetNextItemWidth(260 * s);
    int v = std::max(PHD_MENU_SCALE_MIN, std::min(PHD_MENU_SCALE_MAX, *pct));
    bool done = false;
    if (ImGui::SliderInt("##uiscale", &v, PHD_MENU_SCALE_MIN, PHD_MENU_SCALE_MAX, "%d %%")) { *pct = v; phd_set_menu_scale(v); }
    mark("hud:uiscale");
    if (ImGui::IsItemDeactivatedAfterEdit()) done = true;
    ImGui::SameLine(); if (ImGui::Button("100 %##uis")) { *pct = 100; phd_set_menu_scale(100); done = true; }
    ImGui::TextColored(kDim, "Size of the full-screen menus (main menu, Logic Stone, shop, GeoNet, world map ...) about the middle of the screen.");
    ImGui::TextColored(kDim, "The HUD in the field and in battle has its own sizes (Layout > Edit HUD Layout).");
    return done;
}

/* WKC local (exit game): quitting to desktop writes a hotbars.ini change still waiting for its 0.4 s (frame thread) */
extern "C" void wkc_hud_ui_flush(void) { if (E.commit_due > 0) commit_now(); }
