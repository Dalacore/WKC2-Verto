/* WKC local (hotbar P4): the KEYBOARD HOTBAR on the overlay (Dear ImGui, Vulkan), plus the hotbar parts of the
 * "Key Bind & Controls" (Control Type) and "HUD" (Hotbar Display) windows.
 *
 *   Bars       up to 10 bars of 12 slots (shape 12x1 .. 1x12, scale, opacity, lock, show / hide), drawn at their
 *              place on screen. Each slot: the game's own icon (btico01 from the player's game files), the shared
 *              Action Gauge as a clockwise sweep over every combat slot (the game has one gauge per character, no
 *              per-skill cooldowns), AC pips (red when not enough AC / MP), grey when the game's own check refuses
 *              it, a gold glow while its combo runs, the key on the corner, the name under it (option).
 *              Left click = use (the same request as its key). Hover = tooltip: the game's name, description, AC
 *              alone / in a combo, MP, and the game's own refusal message.
 *   Cooldown   WKC local (hotbar HB3): the slot that was used owns the cooldown (pc_hotbar.c PchCd, unit tested): a
 *              darker sweep + the seconds until the character can act again, (1 - gauge) / the refill rate measured
 *              live from the game's own gauge; every other combat slot shows the dimmer shared sweep; a short flash
 *              when it is ready. HUD > Hotbar Display: Cooldown numbers (Used slot / All slots / Off), Hide Command
 *              Circle with hotbars (the game's own circle is then not drawn: hotbar_hooks.cpp).
 *   Editing    "Edit hotbars" (HUD > Hotbar Display, Key Bind & Controls > Control Type, or the pencil beside bar 1):
 *              the game pauses (its own Start, D8), every bar shows its slots, an editor panel lists the command
 *              lines, the learned skills / combos and the system actions; drag from the panel onto a slot = put it
 *              there, slot onto slot = swap, slot off the bars = clear, right-click a slot = menu; drag a bar by its
 *              handle to move it. The drag logic is pc_hotbar.c's PchDrag (unit tested).
 * Engine: libs/input/pc_hotbar.c (model, requests) + src/hotbar_hooks.cpp (game thread). Game text and icons:
 * src/hotbar_assets.cpp (read from the player's installed game, never shipped). */
#include "imgui.h"
#include "imgui_internal.h"   /* RegisterUserTexture */
#include "rsx_vk_overlay.h"
#include "pc_input.h"
#include "pc_hotbar.h"
#include "pc_hud.h"   /* WKC local (hotbar P6): phd_menu_up */
#include "hotbar_assets.h"
#include "pc_bindings.h"   /* WKC local (assign buttons): the key capture of Key Bind & Controls */
#ifndef NOMINMAX
#define NOMINMAX   /* WKC local (hotbar P5): the trace header brings windows.h (std::max below) */
#endif
#include "ps3emu/wkc_frame_trace.h"   /* WKC local (hotbar P5): WT_HOTBAR spans (the fps dip check) */
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <chrono>
#include <algorithm>
#include <atomic>   /* WKC local (hotbar HB2) */

namespace {
const ImVec4 kGold(1.00f, 0.82f, 0.40f, 1.0f), kDim(0.62f, 0.64f, 0.70f, 1.0f), kWarn(1.00f, 0.62f, 0.20f, 1.0f), kRed(1.0f, 0.45f, 0.40f, 1.0f);
double now_ms() { using namespace std::chrono; return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count(); }
void mark(const char* name) {
    static int on = -1;
    if (on < 0) { const char* e = getenv("WKC_OVERLAY_LOG"); on = e && *e == '1'; }
    if (!on) return;
    struct M { std::string n; int r[4]; };
    static std::vector<M> seen;
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    const int r[4] = {(int)a.x, (int)a.y, (int)b.x, (int)b.y};
    for (auto& m : seen) if (m.n == name) { if (!std::memcmp(m.r, r, sizeof r)) return; std::memcpy(m.r, r, sizeof r); goto print; }
    seen.push_back(M{name, {r[0], r[1], r[2], r[3]}});
print:
    std::fprintf(stderr, "[overlay-ui] %s %d %d %d %d\n", name, r[0], r[1], r[2], r[3]);
}
void mark_rect(const char* name, ImVec2 a, ImVec2 b) {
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

struct Ui {
    PchConfig cfg{}; bool have_cfg = false; double cfg_t = 0;
    PchLayout lay{}; char profile[64] = ""; double lay_t = 0;
    PchState st{}; bool fresh = false;
    PchCatalog cat{}; bool have_cat = false;
    ImTextureData* atlas = nullptr; bool atlas_failed = false;
    bool editing = false; int edit_set = 0; bool paused_by_us = false; bool want_edit = false; bool want_close = false;
    PchDrag drag{};
    int hover_bar = -1, hover_slot = -1;
    int menu_bar = -1, menu_slot = -1;
    int panel_tab = 0;
    std::string note; double note_until = 0;
    double flash_t[PCH_BARS][PCH_SLOTS] = {};   /* last time the slot was used (click / key) */
    uint32_t last_seen_seq = 0;
};
Ui U;
bool g_live = false;   /* WKC local (hotbar HB4): the arrange mode's working copy is in U.cfg (no reload) */
PchCd CD;   /* WKC local (hotbar HB3): the cooldown, sampled from every fresh state snapshot (wkc_hotbar_ui_frame) */
bool g_cd_init = false;
void say(const std::string& s) { U.note = s; U.note_until = now_ms() + 4000.0; }

/* WKC local (hotbar HB2): COMBAT-ONLY BARS (Request: "hide the Combat UI when not engaging in combat"). Who is shown is
 * pc_hotbar.c's pch_kb_visible / pcx_visible (unit tested); here: the fade (PCH_FADE_MS, only when the change comes with
 * the start / end of a fight -- menus, editors and L2 / R2 are instant) and the alpha scale of what was drawn (every
 * vertex of the bar's window: icons, sweep, AC pips, set number, glow, names, glyphs alike). A bar that is fading out
 * takes no mouse (ImGuiWindowFlags_NoInputs, no RSX_OVL_INTERACTIVE), so clicks reach the game at once. */
struct Fade { float kb = 0, x = 0; double t = 0; int battle = -1; double battle_t = -1e9; };
Fade F;
std::atomic<int> g_fading{0};   /* a fade-out is still running: the overlay stays wanted until it ends */
void fade_alpha(ImDrawList* dl, int from, float k) {
    if (k >= 0.999f) return;
    for (int i = from; i < dl->VtxBuffer.Size; i++) {
        ImU32& c = dl->VtxBuffer[i].col;
        const ImU32 a = (ImU32)(((c >> IM_COL32_A_SHIFT) & 0xFFu) * k + 0.5f);
        c = (c & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
    }
}
PchVisIn vis_in(int fresh, const PchState& s, bool editing, int xactive, int held) {
    PchVisIn in{};
    in.fresh = (uint8_t)(fresh != 0); in.menu = (uint8_t)(s.menu || phd_menu_up()); in.battle = (uint8_t)(s.battle != 0);
    in.editing = (uint8_t)editing; in.hud_editing = (uint8_t)(phd_editing() != 0);
    in.xhb_active = (uint8_t)(xactive != 0); in.held = (uint8_t)(held != 0);
    return in;
}
/* one frame of the fade for *v (F.kb or F.x); returns the alpha to draw with (0 = draw nothing) */
float fade_tick(float* v, int target, bool instant_show) {
    const double t = now_ms();
    double dt = F.t > 0 ? t - F.t : 0; if (dt > 50.0) dt = 50.0;   /* the overlay was idle: no jump past the fade */
    F.t = t;
    const int b = U.st.battle != 0;
    if (b != F.battle) { if (F.battle >= 0) F.battle_t = t; F.battle = b; }
    const bool with_fight = t - F.battle_t < PCH_FADE_MS + 100.0;   /* the change came with a fight's start / end */
    const bool instant = (target && instant_show) || !with_fight;
    *v = pch_fade_step(*v, target, instant, dt);
    return *v;
}

void reload(bool force) {
    const double t = now_ms();
    if ((force || t - U.cfg_t > 500.0) && !g_live) { pc_hotbar_get_config(&U.cfg); U.have_cfg = true; U.cfg_t = t; }   /* WKC local (hotbar HB4): not while arranging */
    if (force || t - U.lay_t > 500.0 || !U.editing) { if (!U.drag.active) pc_hotbar_get_layout(&U.lay, U.profile, sizeof U.profile); U.lay_t = t; }
}
void save_cfg(const char* what) { if (!pc_hotbar_set_config(&U.cfg)) say("Could not save hotbars.ini"); else if (what) say(what); }
void save_layout(const char* what) { if (!pc_hotbar_set_layout(&U.lay)) say("Could not save hotbars.ini"); else if (what) say(what); }
/* ===================================================================== WKC local (hotbar P5): the CROSS HOTBAR
 * Two sides (left = L2, right = R2), each a d-pad diamond and a face-button diamond, drawn like the keyboard bars' slots
 * (draw_action: the game's icons, the shared Action Gauge sweep, AC pips red when unaffordable, refusal grey, combo
 * glow, pressed flash). The armed side is drawn larger and brighter, the other one fainter (HUD > Hotbar Display >
 * Cross Hotbar: always shown / only while held, opacity armed / other, names, button guide, size, sides apart).
 * Between the sides: the set number with eight pips; it flashes gold when the set changes. Expanded hold / WXHB
 * show their set's side above the pair. The input itself is pc_input.c's filter (cellPadGetData); this draws its
 * state (pc_input_xhb_status) and lets the mouse use / edit the slots.
 * Editing (the game's pause, as for the keyboard bars): the editor panel (drag from it onto a slot, slot onto slot =
 * swap, off = clear, right-click menu) AND the controller alone (pc_hotbar.c PcxPadEdit: d-pad slot, L1 / R1 set,
 * Cross = choose from the panel, Square = clear, Triangle = swap, Circle / Start = done). */
struct NavItem { PchAction a; ImVec2 c; };
}   // namespace
extern "C" void wkc_hotbar_ui_edit(int on);
/* WKC local (hotbar HB4): the one arrange mode (hud_ui.cpp); nested = opened from this editor (its pause stays) */
extern "C" void wkc_hud_ui_arrange(int bars_only, int nested);
extern "C" int wkc_hud_ui_editing(void);
extern "C" int wkc_hud_ui_nested(void);
extern "C" void wkc_hud_ui_edit(int on);
namespace {
struct XUi {
    PcxLayout lay{}; double lay_t = 0;
    PcxStatus st{}; bool on = false;
    int edit_form = 0, edit_set = 0;
    PcxPadEdit pe{}; uint16_t pad_prev = 0; uint16_t rep_btn = 0; double rep_t = 0;
    std::vector<NavItem> nav; int panel_sel = 0; bool scroll_panel = false; int tab_req = -1, tab_cur = 0, tab_count = 4;
    ImVec2 ra[2][PCX_SLOTS], rb[2][PCX_SLOTS]; bool rok[2][PCX_SLOTS] = {};
    int hov_side = -1, hov_slot = -1; bool hov_extra = false;
    int seen_set = -1; double cue_until = 0; int seen_form = -1;
};
XUi X;
const char* xbtn_name(int b) { return pci_pad_name(b); }
void x_reload(bool force) {
    const double t = now_ms();
    if (force || (!U.editing && t - X.lay_t > 500.0)) { if (!U.drag.active) pc_hotbar_get_cross(&X.lay); X.lay_t = t; }
}
void x_save(const char* what) { if (!pc_hotbar_set_cross(&X.lay)) say("Could not save hotbars.ini"); else if (what) say(what); }

void x_enter_edit();
void x_leave_edit();

/* ---------------------------------------------------------------- game text */
std::string clean(const char* s) {
    if (!s) return "";
    std::string o;
    for (const char* p = s; *p;) {
        if (*p == '[') { const char* e = std::strchr(p, ']'); if (e) { p = e + 1; continue; } }
        if (*p == '{') { const char* e = std::strchr(p, '}'); if (e) { p = e + 1; if (p[0] == '\'' && p[1] == 's' && p[2] == ' ') p += 3; continue; } }
        if (p[0] == '\\' && p[1] == 'n') { o += '\n'; p += 2; continue; }
        o += *p++;
    }
    while (!o.empty() && (o[0] == ' ' || o[0] == '\n')) o.erase(0, 1);
    if (!o.empty() && o[0] >= 'a' && o[0] <= 'z') o[0] = (char)(o[0] - 32);
    return o;
}
std::string skill_name(const PchSlotInfo* i) {
    if (!i) return "";
    if (i->combo) return i->cname[0] ? clean(i->cname) : "Combo";
    const char* n = hb_assets_skill_name(i->name_tid);
    if (n) return clean(n);
    if (i->cname[0]) return clean(i->cname);   /* WKC local (hotbar P5): the name the running game holds (its language) */
    char b[24]; std::snprintf(b, sizeof b, "0x%08X", i->id); return b;
}
std::string action_name(const PchAction& a, const PchView& v, bool battle) {
    if (a.kind == PCH_SYSTEM) return pch_sys_label((int)a.id, battle);
    if (a.kind == PCH_NONE) return "";
    if (v.info) return skill_name(v.info);
    if (a.kind == PCH_PALETTE) { char b[32]; std::snprintf(b, sizeof b, "Line %s slot %d", a.line == 3 ? "S" : std::to_string(a.line + 1).c_str(), a.slot + 1); return b; }
    return a.kind == PCH_COMBO ? "Combo" : "Skill";
}
/* the game's own words for why it would refuse (battle log / main menu text) */
std::string refusal(const PchState& s, const PchView& v, const PchAction& a) {
    auto log = [](uint32_t k) { const char* t = hb_assets_log_text(k); return t ? clean(t) : std::string(); };
    auto menu = [](uint32_t k) { const char* t = hb_assets_menu_text(k); return t ? clean(t) : std::string(); };
    if (a.kind == PCH_SYSTEM || a.kind == PCH_NONE) return "";
    if (!s.battle) return menu(0x1FD2AEC3u);   /* "You are not in battle." */
    if (v.needs_staging && !U.cfg.staging) return "Not on your command lines. (Any learned skill is off: Key Bind & Controls > Control Type.)";
    if (v.needs_staging && a.kind == PCH_COMBO && !U.cfg.staging_combos) return "Not on your command lines. (Combos too is off: Key Bind & Controls > Control Type.)";
    const PchSlotInfo* i = v.info;
    if (i && i->known) {
        switch (i->code1) {
        case -7: return log(0x4C64C9D8u); case -4: return log(0x8947FB37u); case -3: return log(0x5CC9B4B2u);
        case -2: return log(0x19F8E6A6u); case -1: return log(0x6EFFD630u); case -5: return log(0xCB1B6D3Au); default: break;
        }
        switch (i->code2) {
        case -3: return log(0x3B63F94Eu); case -2: case -1: case -10: return log(0xCB1B6D3Au);
        case -5: return log(0x19F8E6A6u); case -6: return log(0x6EFFD630u); default: break;
        }
    } else if (i && !v.affordable) return s.mp < (int)i->mp ? log(0x19F8E6A6u) : log(0x6EFFD630u);
    if (s.gauge < 1.0f) return menu(0x41DE7707u);   /* "Gauge not full." */
    return "";
}

/* ---------------------------------------------------------------- drawing */
void ensure_atlas() {
    if (U.atlas || U.atlas_failed) return;
    const int r = hb_assets_ready();
    if (r < 0) { U.atlas_failed = true; return; }
    if (r == 0) return;
    int w = 0, h = 0; const uint8_t* px = hb_assets_atlas(&w, &h);
    if (!px || w <= 0 || h <= 0) { U.atlas_failed = true; return; }
    ImTextureData* t = IM_NEW(ImTextureData)();
    t->Create(ImTextureFormat_RGBA32, w, h);
    std::memcpy(t->GetPixels(), px, (size_t)w * h * 4);
    t->UsedRect.w = (unsigned short)w; t->UsedRect.h = (unsigned short)h;
    { const uint64_t wt0 = wt_begin(); ImGui::RegisterUserTexture(t); wt_end(WT_HOTBAR, 5, 0, wt0); }   /* WKC local (hotbar P5) */
    U.atlas = t;
}
void draw_icon(ImDrawList* dl, int cell, ImVec2 a, ImVec2 b, ImU32 tint) {
    if (!U.atlas || cell < 0 || cell >= 25 * 17) return;
    const float W = (float)U.atlas->Width, H = (float)U.atlas->Height;
    const float x = (float)(cell % 25) * 30.0f, y = (float)(cell / 25) * 30.0f;
    ImTextureRef ref; ref._TexData = U.atlas;
    dl->AddImage(ref, a, b, ImVec2(x / W, y / H), ImVec2((x + 30.0f) / W, (y + 30.0f) / H), tint);
}
void pad_glyph(ImDrawList* dl, ImVec2 c, float r, int button, ImU32 alpha_mul) {
    const ImU32 a = alpha_mul;
    auto col = [&](int R, int G, int Bc) { return IM_COL32(R, G, Bc, a); };
    switch (button) {
    case PCI_CROSS: { const float k = r * 0.7f; const ImU32 cc = col(120, 170, 255);
        dl->AddLine(ImVec2(c.x - k, c.y - k), ImVec2(c.x + k, c.y + k), cc, r * 0.35f); dl->AddLine(ImVec2(c.x - k, c.y + k), ImVec2(c.x + k, c.y - k), cc, r * 0.35f); break; }
    case PCI_CIRCLE: dl->AddCircle(c, r * 0.75f, col(255, 105, 105), 20, r * 0.3f); break;
    case PCI_SQUARE: dl->AddRect(ImVec2(c.x - r * 0.7f, c.y - r * 0.7f), ImVec2(c.x + r * 0.7f, c.y + r * 0.7f), col(240, 130, 210), 0, r * 0.3f); break;
    case PCI_TRIANGLE: dl->AddTriangle(ImVec2(c.x, c.y - r * 0.8f), ImVec2(c.x - r * 0.8f, c.y + r * 0.6f), ImVec2(c.x + r * 0.8f, c.y + r * 0.6f), col(90, 220, 170), r * 0.3f); break;
    case PCI_UP: case PCI_DOWN: case PCI_LEFT: case PCI_RIGHT: {
        const float k = r * 0.75f; ImVec2 p0, p1, p2;
        if (button == PCI_UP) { p0 = ImVec2(c.x, c.y - k); p1 = ImVec2(c.x - k, c.y + k * 0.6f); p2 = ImVec2(c.x + k, c.y + k * 0.6f); }
        else if (button == PCI_DOWN) { p0 = ImVec2(c.x, c.y + k); p1 = ImVec2(c.x + k, c.y - k * 0.6f); p2 = ImVec2(c.x - k, c.y - k * 0.6f); }
        else if (button == PCI_LEFT) { p0 = ImVec2(c.x - k, c.y); p1 = ImVec2(c.x + k * 0.6f, c.y + k); p2 = ImVec2(c.x + k * 0.6f, c.y - k); }
        else { p0 = ImVec2(c.x + k, c.y); p1 = ImVec2(c.x - k * 0.6f, c.y - k); p2 = ImVec2(c.x - k * 0.6f, c.y + k); }
        dl->AddTriangleFilled(p0, p1, p2, col(235, 235, 235)); break; }
    default: dl->AddCircleFilled(c, r * 0.35f, col(200, 200, 200)); break;
    }
}
/* the system action's look: the controller button it presses (+ "R1" for the chords) */
void draw_system(ImDrawList* dl, int sys, ImVec2 a, ImVec2 b, float alpha) {
    const ImU32 al = (ImU32)(255 * alpha);
    const ImVec2 c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
    const float r = (b.x - a.x) * 0.26f;
    int btn = -1; bool r1 = false; const char* txt = nullptr;
    switch (sys) {
    case PCH_SYS_DEFEND: btn = PCI_CROSS; r1 = true; break;
    case PCH_SYS_DIR_UP: btn = PCI_UP; r1 = true; break;
    case PCH_SYS_DIR_RIGHT: btn = PCI_RIGHT; r1 = true; break;
    case PCH_SYS_DIR_DOWN: btn = PCI_DOWN; r1 = true; break;
    case PCH_SYS_DIR_LEFT: btn = PCI_LEFT; r1 = true; break;
    case PCH_SYS_CUE_SQUARE: btn = PCI_SQUARE; r1 = true; break;
    case PCH_SYS_CUE_CIRCLE: btn = PCI_CIRCLE; r1 = true; break;
    case PCH_SYS_HANDS_OFF: btn = PCI_CIRCLE; txt = "hold"; break;
    case PCH_SYS_SUBCMD: btn = PCI_TRIANGLE; break;
    case PCH_SYS_TARGET_NEXT: txt = "R2"; break;
    case PCH_SYS_TARGET_PREV: txt = "L2"; break;
    case PCH_SYS_TARGET_CHANGE: txt = "L1"; break;
    case PCH_SYS_TARGET_NEAREST: txt = "L1"; break;
    case PCH_SYS_CHAT: btn = PCI_SQUARE; break;
    case PCH_SYS_PAUSE: txt = "START"; break;
    case PCH_SYS_CANCEL: btn = PCI_CIRCLE; break;
    case PCH_SYS_CONFIRM: btn = PCI_CROSS; break;
    }
    if (btn >= 0) pad_glyph(dl, ImVec2(c.x, c.y + (r1 ? r * 0.35f : 0)), r, btn, al);
    const float fs = (b.y - a.y) * 0.26f;
    if (r1) dl->AddText(nullptr, fs, ImVec2(a.x + (b.x - a.x) * 0.08f, a.y + (b.y - a.y) * 0.06f), IM_COL32(230, 230, 230, al), "R1");
    if (txt) {
        const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0, txt);
        dl->AddText(nullptr, fs, ImVec2(c.x - ts.x * 0.5f, btn >= 0 ? b.y - ts.y - 2 : c.y - ts.y * 0.5f), IM_COL32(230, 230, 230, al), txt);
    }
}
/* the Action Gauge sweep: the part not yet charged is darkened, clockwise from 12 o'clock */
void draw_sweep(ImDrawList* dl, ImVec2 a, ImVec2 b, float gauge, ImU32 col) {
    if (gauge >= 1.0f) return;
    if (gauge < 0) gauge = 0;
    const ImVec2 c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
    const float hw = (b.x - a.x) * 0.5f, hh = (b.y - a.y) * 0.5f;
    const float start = -IM_PI * 0.5f + gauge * 2.0f * IM_PI, end = -IM_PI * 0.5f + 2.0f * IM_PI;
    const int n = 40;
    ImVec2 pts[n + 2]; pts[0] = c;
    for (int i = 0; i <= n; i++) {
        const float t = start + (end - start) * (float)i / n;
        const float dx = std::cos(t), dy = std::sin(t);
        const float k = std::fmin(hw / std::fmax(std::fabs(dx), 1e-4f), hh / std::fmax(std::fabs(dy), 1e-4f));
        pts[i + 1] = ImVec2(c.x + dx * k, c.y + dy * k);
    }
    for (int i = 1; i <= n; i++) dl->AddTriangleFilled(c, pts[i], pts[i + 1], col);
}

/* WKC local (hotbar HB4): the bars' size follows the WINDOW height exactly (1.0 at 1080p, 2.0 at 2160p, 0.667 at 720p),
 * like the HUD layout in the game's 1280 x 720 space; HB3F used the overlay's UI scale, which is clamped to 0.75 .. 3,
 * so at 720p the bars were 12 % bigger against the screen than at 1080p / 4K. */
float bar_gs() { const float h = ImGui::GetIO().DisplaySize.y; return h > 0 ? h / 1080.0f : 1.0f; }
float slot_px_at(const PchBar& b, int pct) { (void)b; return 54.0f * bar_gs() * (U.cfg.scale / 100.0f) * (pct / 100.0f); }
float slot_px(const RsxOverlayFrame* f, const PchBar& b) {
    (void)f;
    return slot_px_at(b, b.scale);
}
/* a keyboard bar's box at a size / shape (window pixels) */
ImVec2 kb_size(const PchBar& b, int pct, int cols) {
    if (!pch_cols_valid(cols)) cols = 12;
    const int rows = PCH_SLOTS / cols;
    const float px = slot_px_at(b, pct), gap = px * 0.10f;
    return ImVec2(cols * px + (cols - 1) * gap, rows * px + (rows - 1) * gap + (U.cfg.show_names ? rows * px * 0.32f : 0));
}
void bar_pos(const RsxOverlayFrame* f, int i, ImVec2* pos, ImVec2* size) {
    const PchBar& b = U.cfg.bar[i];
    const float px = slot_px(f, b);
    *size = kb_size(b, b.scale, b.cols);
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    if (b.x >= 0 && b.y >= 0) *pos = ImVec2(b.x / 10000.0f * ds.x, b.y / 10000.0f * ds.y);
    else {
        /* default places: centred above the bottom edge, bar 1 lowest (above the game's own HUD line) */
        /* WKC local (hotbar HB4): each bar's top = the top of the shown bar under it - a quarter slot - ITS OWN height
         * (HB3F subtracted the lower bar's height, so a taller bar -- 6x2, 4x3 ... -- reached down into the bar under it;
         * equal one-row bars land where they did) */
        float y = ds.y * 0.80f; int below = -1;
        for (int k = 0; k <= i && k < 6; k++) {
            if (k != i && !(U.cfg.bar[k].shown || U.editing)) continue;
            if (below >= 0) y -= slot_px(f, U.cfg.bar[below]) * 0.25f + kb_size(U.cfg.bar[k], U.cfg.bar[k].scale, U.cfg.bar[k].cols).y;
            below = k;
        }
        if (i >= 6) *pos = ImVec2(ds.x * 0.97f - size->x, ds.y * 0.25f + (i - 6) * px * 1.4f);
        else *pos = ImVec2((ds.x - size->x) * 0.5f, y);
    }
    /* WKC local (hotbar HB4): never lost -- the whole bar on screen at any window size (HB3F clamped only the top-left) */
    const float r[4] = {pos->x, pos->y, pos->x + size->x, pos->y + size->y};
    float dx, dy; phd_keep_on_screen(r, ds.x, ds.y, &dx, &dy);
    pos->x += dx; pos->y += dy;
}

struct SlotRect { ImVec2 a, b; };
SlotRect g_rects[PCH_BARS][PCH_SLOTS];
bool g_rect_ok[PCH_BARS][PCH_SLOTS];

/* WKC local (hotbar P5): one slot's look (plate, icon, gauge sweep, AC pips, refusal grey, combo glow, pressed flash,
 * hover, name) -- shared by the keyboard bars and the cross hotbar */
/* WKC local (hotbar HB3): the cooldown number, outlined, centred on the icon */
void cd_number(ImDrawList* dl, ImVec2 ia, ImVec2 ib, const char* txt, float fs, ImU32 col, float alpha) {
    const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0, txt);
    const ImVec2 p((ia.x + ib.x - ts.x) * 0.5f, (ia.y + ib.y - ts.y) * 0.5f);
    const ImU32 o = IM_COL32(0, 0, 0, (int)(230 * alpha));
    const float d = std::fmax(1.0f, fs * 0.06f);
    static const float ox[8] = {-1, 1, 0, 0, -1, -1, 1, 1}, oy[8] = {0, 0, -1, 1, -1, 1, -1, 1};
    for (int k = 0; k < 8; k++) dl->AddText(nullptr, fs, ImVec2(p.x + ox[k] * d, p.y + oy[k] * d), o, txt);
    dl->AddText(nullptr, fs, p, col, txt);
}
void draw_action(ImDrawList* dl, const RsxOverlayFrame* f, const PchAction& act, ImVec2 a, ImVec2 b, float alpha, bool edit, bool hovered,
                 double since, bool names, int cd_bar, int cd_slot) {   /* WKC local (hotbar HB3): + cd_bar / cd_slot (who owns the cooldown) */
    PchView v; pch_view(&U.st, U.have_cat ? &U.cat : nullptr, &act, &v);
    const ImU32 A = (ImU32)(255 * alpha);
    const float px = b.x - a.x, rr = px * 0.12f;
    /* plate */
    dl->AddRectFilled(a, b, IM_COL32(16, 18, 24, (int)(200 * alpha)), rr);
    if (act.kind == PCH_NONE || (act.kind == PCH_PALETTE && !v.info)) {   /* empty slot, or an empty command-line slot */
        dl->AddRect(a, b, IM_COL32(120, 110, 90, (int)((edit ? 160 : 70) * alpha)), rr, 1.5f * f->scale);
    } else {
        const ImVec2 ia(a.x + px * 0.06f, a.y + px * 0.06f), ib(b.x - px * 0.06f, b.y - px * 0.06f);
        const bool combat = act.kind != PCH_SYSTEM;
        const bool battle = U.st.battle != 0;
        ImU32 tint = IM_COL32(255, 255, 255, A);
        if (combat && battle && v.info && !v.affordable) tint = IM_COL32(255, 110, 100, A);
        else if (combat && battle && v.info && v.info->known && (v.info->code1 || v.info->code2)) tint = IM_COL32(130, 130, 130, A);
        if (combat && v.needs_staging && (!U.cfg.staging || (act.kind == PCH_COMBO && !U.cfg.staging_combos))) tint = IM_COL32(110, 110, 110, A);
        if (act.kind == PCH_SYSTEM) draw_system(dl, (int)act.id, ia, ib, alpha);
        else if (v.info && v.info->icon >= 0 && U.atlas) draw_icon(dl, v.info->icon, ia, ib, tint);
        else {
            const std::string n = action_name(act, v, battle);
            const float fs = px * 0.24f;
            dl->AddText(nullptr, fs, ImVec2(ia.x + 2, ia.y + px * 0.3f), IM_COL32(220, 220, 220, A), n.substr(0, 6).c_str());
        }
        /* the shared Action Gauge (combat slots, in battle). WKC local (hotbar HB3): the slot that was used owns the cooldown
         * (darker sweep + its number); the other combat slots get the dimmer shared sweep (one gauge per character) */
        int ob = -1, os = -1;
        const bool owned = battle && !edit && pch_cd_owner(&CD, &ob, &os);
        const bool mine = owned && cd_bar >= 0 && ob == cd_bar && os == cd_slot;
        if (combat && battle) draw_sweep(dl, ia, ib, U.st.gauge, IM_COL32(0, 0, 0, (int)((mine ? 175 : owned ? 95 : 130) * alpha)));
        if (battle && !edit && U.cfg.cd_numbers != PCH_CDN_OFF && (mine || (U.cfg.cd_numbers == PCH_CDN_ALL && combat && U.st.gauge < 1.0f))) {
            char num[16]; pch_cd_format(pch_cd_remaining_ms(&CD, pc_hotbar_now_ms()), num, sizeof num);
            if (num[0]) cd_number(dl, ia, ib, num, px * (mine ? 0.42f : 0.34f), mine ? IM_COL32(255, 255, 255, A) : IM_COL32(205, 205, 205, (int)(200 * alpha)), alpha);
        }
        /* AC pips: cost alone (combo: its total) */
        if (combat && v.info) {
            const int ac = v.info->combo ? v.info->ac_in : v.info->ac_out;
            const float pr = px * 0.055f;
            for (int k = 0; k < ac && k < 15; k++) {
                const ImVec2 c(ia.x + pr * 1.3f + (k % 8) * pr * 2.3f, ib.y - pr * 1.3f - (k / 8) * pr * 2.3f);
                const ImU32 pc = !v.affordable && battle ? IM_COL32(255, 80, 70, A) : IM_COL32(110, 200, 255, A);
                dl->AddQuadFilled(ImVec2(c.x, c.y - pr), ImVec2(c.x + pr, c.y), ImVec2(c.x, c.y + pr), ImVec2(c.x - pr, c.y), pc);
            }
        }
        if (v.needs_staging) dl->AddText(nullptr, px * 0.26f, ImVec2(ia.x + 1, ia.y), IM_COL32(255, 220, 140, A), "+");
        /* frame: gold glow while its combo runs; gold on hover; pressed flash */
        if (v.combo_glow) {
            const float pulse = 0.6f + 0.4f * std::sin((float)now_ms() * 0.012f);
            dl->AddRect(ImVec2(a.x - 2, a.y - 2), ImVec2(b.x + 2, b.y + 2), IM_COL32(255, 210, 90, (int)(255 * pulse * alpha)), rr, 3.0f * f->scale);
        }
        const ImU32 border = since < 180 ? IM_COL32(255, 240, 200, A) : hovered ? IM_COL32(255, 210, 120, A) : IM_COL32(150, 128, 80, (int)(200 * alpha));
        dl->AddRect(a, b, border, rr, (since < 180 || hovered ? 2.5f : 1.5f) * f->scale);
        /* WKC local (hotbar HB3): ready flash on the slot whose cooldown just ended */
        const float fl = edit || cd_bar < 0 ? 0.0f : pch_cd_flash(&CD, cd_bar, cd_slot, pc_hotbar_now_ms());
        if (fl > 0.0f) {
            const float grow = (1.0f - fl) * px * 0.22f;
            dl->AddRectFilled(ia, ib, IM_COL32(255, 238, 180, (int)(130 * fl * alpha)), rr);
            dl->AddRect(ImVec2(a.x - grow, a.y - grow), ImVec2(b.x + grow, b.y + grow), IM_COL32(255, 222, 120, (int)(255 * fl * alpha)), rr + grow, 0, 3.0f * f->scale);
        }
    }
    /* name under the slot */
    if (names && act.kind != PCH_NONE) {
        std::string n = action_name(act, v, U.st.battle != 0);
        const float fs = px * 0.22f;
        while (n.size() > 3 && ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0, n.c_str()).x > px * 1.08f) n.resize(n.size() - 1);
        const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0, n.c_str());
        dl->AddText(nullptr, fs, ImVec2((a.x + b.x - ts.x) * 0.5f + 1, b.y + 2), IM_COL32(0, 0, 0, A), n.c_str());
        dl->AddText(nullptr, fs, ImVec2((a.x + b.x - ts.x) * 0.5f, b.y + 1), IM_COL32(235, 230, 215, A), n.c_str());
    }
}
void draw_slot(ImDrawList* dl, const RsxOverlayFrame* f, int bi, int si, ImVec2 a, ImVec2 b, float alpha, bool edit) {
    const int set = U.editing ? U.edit_set : (U.st.transformed ? 1 : 0);
    const PchAction& act = U.lay.a[set][bi][si];
    const ImU32 A = (ImU32)(255 * alpha);
    const float px = b.x - a.x;
    draw_action(dl, f, act, a, b, alpha, edit, U.hover_bar == bi && U.hover_slot == si, now_ms() - U.flash_t[bi][si], U.cfg.show_names != 0, bi, si);
    /* key guide */
    if (U.cfg.key_guide && U.cfg.key[bi][si]) {
        char k[16]; pch_key_label(U.cfg.key[bi][si], 1, k, sizeof k);
        const float fs = px * 0.25f;
        const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0, k);
        const ImVec2 p(b.x - ts.x - px * 0.06f, a.y + px * 0.02f);
        dl->AddText(nullptr, fs, ImVec2(p.x + 1, p.y + 1), IM_COL32(0, 0, 0, A), k);
        dl->AddText(nullptr, fs, p, IM_COL32(245, 235, 210, A), k);
    }
}

void tooltip_action(const PchAction& act, const char* key);
void tooltip(int bi, int si) {
    const int set = U.editing ? U.edit_set : (U.st.transformed ? 1 : 0);
    char k[40]; pch_key_label(U.cfg.key[bi][si], 0, k, sizeof k);
    tooltip_action(U.lay.a[set][bi][si], k);
}
/* WKC local (hotbar P5): the tooltip of any action (keyboard bar or cross slot); key = its key / button, may be "" */
void tooltip_action(const PchAction& act, const char* key) {
    if (act.kind == PCH_NONE) {
        if (U.editing) ImGui::SetTooltip("Empty. Drag a command here from the editor panel.");
        return;
    }
    PchView v; pch_view(&U.st, U.have_cat ? &U.cat : nullptr, &act, &v);
    const bool battle = U.st.battle != 0;
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 22.0f);
    ImGui::TextColored(kGold, "%s", action_name(act, v, battle).c_str());
    if (key && key[0]) { ImGui::SameLine(); ImGui::TextColored(kDim, "  [%s]", key); }
    if (act.kind == PCH_SYSTEM) {
        ImGui::TextColored(kDim, "Presses %s for you.", pch_sys_help((int)act.id));
    } else if (v.info) {
        if (!v.info->combo) {
            const char* d = hb_assets_skill_desc(v.info->desc_tid);
            if (d) ImGui::TextUnformatted(clean(d).c_str());
            ImGui::Text("AC %u alone, %u in a combo", v.info->ac_out, v.info->ac_in);
        } else ImGui::Text("Combo of %u steps, AC %u", v.info->steps, v.info->ac_in);
        if (v.info->mp) ImGui::Text("MP %u", v.info->mp);
        if (act.kind == PCH_PALETTE) ImGui::TextColored(kDim, "Command line %s, slot %d", act.line == 3 ? "S" : std::to_string(act.line + 1).c_str(), act.slot + 1);
        else if (v.needs_staging) ImGui::TextColored(kDim, "Not on your command lines: used through one spare slot for a moment (Any learned skill).");
        const std::string why = refusal(U.st, v, act);
        if (!why.empty()) ImGui::TextColored(kRed, "%s", why.c_str());
    } else if (act.kind == PCH_PALETTE) ImGui::TextColored(kDim, "This command line slot is empty.");
    else ImGui::TextColored(kDim, "Not learned by this character.");
    if (U.editing) ImGui::TextColored(kDim, "Drag to move or swap; drag off the bars to clear; right-click for more.");
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

/* use a slot (click): the same request a key makes */
void use_slot(int bi, int si) {
    U.flash_t[bi][si] = now_ms();
    pc_hotbar_request_slot(bi, si, PCH_SRCQ_CLICK);
}

/* ---------------------------------------------------------------- editor */
void enter_edit(bool on) {
    if (on == U.editing) return;
    U.editing = on; pc_hotbar_set_editing(on);
    U.drag.active = 0; U.menu_bar = -1;
    if (on) {
        U.edit_set = U.st.transformed ? 1 : 0;
        if (pc_hotbar_cross_active()) x_enter_edit();   /* WKC local (hotbar P5) */
        pc_hotbar_want_catalog();
        U.paused_by_us = false;
        if (U.cfg.pause_edit && U.fresh && !U.st.menu) { pc_input_synthetic_queue(0x0008u); U.paused_by_us = true; }   /* Start: the game's own pause */
        reload(true);
    } else {
        if (wkc_hud_ui_editing() && wkc_hud_ui_nested()) wkc_hud_ui_edit(0);   /* WKC local (hotbar HB4): a nested arrange closes (kept) */
        if (U.paused_by_us) pc_input_synthetic_queue(0x0008u);   /* Start again: un-pause */
        U.paused_by_us = false;
        if (pc_hotbar_cross_active()) x_leave_edit();   /* WKC local (hotbar P5) */
        else save_layout(nullptr);
    }
}

struct PanelItem { PchAction a; std::string name; int icon; int sys; };
void panel_item(const PanelItem& it, float sz, int id) {
    ImGui::PushID(id);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##it", ImVec2(sz, sz));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = p, b(p.x + sz, p.y + sz);
    /* WKC local (hotbar P5): every item is also a stop for the controller's cursor (Cross Hotbar pad editing) */
    const int nav = (int)X.nav.size();
    X.nav.push_back(NavItem{it.a, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f)});
    const bool padsel = X.pe.in_panel && nav == X.panel_sel;
    if (padsel && X.scroll_panel) { ImGui::SetScrollHereY(0.5f); X.scroll_panel = false; }
    dl->AddRectFilled(a, b, IM_COL32(16, 18, 24, 230), sz * 0.12f);
    if (it.a.kind == PCH_SYSTEM) draw_system(dl, it.sys, a, b, 1.0f);
    else if (it.icon >= 0 && U.atlas) draw_icon(dl, it.icon, ImVec2(a.x + 2, a.y + 2), ImVec2(b.x - 2, b.y - 2), IM_COL32_WHITE);
    dl->AddRect(a, b, ImGui::IsItemHovered() ? IM_COL32(255, 210, 120, 255) : IM_COL32(150, 128, 80, 200), sz * 0.12f, 1.5f);
    if (padsel) { dl->AddRect(ImVec2(a.x - 3, a.y - 3), ImVec2(b.x + 3, b.y + 3), IM_COL32(255, 220, 110, 255), sz * 0.14f, 0, 3.0f); ImGui::SetTooltip("%s\nCross: put it on the slot.  Circle: back.", it.name.c_str()); }
    if (ImGui::IsItemActivated()) { const ImVec2 m = ImGui::GetIO().MousePos; pch_drag_begin_panel(&U.drag, &it.a, m.x, m.y); }
    if (ImGui::IsItemHovered() && !U.drag.active) ImGui::SetTooltip("%s\nDrag it onto a hotbar slot.", it.name.c_str());
    ImGui::PopID();
}
void editor_panel(const RsxOverlayFrame* f) {
    const float s = f->scale;
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.02f, ds.y * 0.06f), ImGuiCond_Appearing);
    ImGui::SetNextWindowSize(ImVec2(std::fmin(ds.x * 0.36f, 620 * s), ds.y * 0.62f), ImGuiCond_Appearing);
    bool open = true;
    const bool xm = pc_hotbar_cross_active() != 0;   /* WKC local (hotbar P5): editing the Cross Hotbar */
    X.nav.clear();
    const int eform = xm ? X.edit_form : U.edit_set;
    ImGui::Begin("Hotbar Editor###wkc_hotbar_editor", &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);
    {   /* WKC local (hotbar HB4): the editor does two things -- the slots (here) and moving / resizing the bars (the one
         * arrange mode, the same as F3; the game stays paused) */
        const ImVec2 bsz(std::fmax(180 * s, ImGui::CalcTextSize("Move / resize bars").x + 30 * s), 34 * s);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.42f, 0.16f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.55f, 0.42f, 0.16f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.55f, 0.42f, 0.16f, 1.0f));
        ImGui::Button("Slots (drag skills)", bsz);
        ImGui::PopStyleColor(3);
        mark("hb:mode:slots");
        ImGui::SameLine();
        if (ImGui::Button("Move / resize bars", bsz)) wkc_hud_ui_arrange(1, 1);
        mark("hb:mode:arrange");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drag a bar anywhere to move it, its corners / edges or the mouse wheel to size it.\nSnaps to the screen edges, the middle and the other bars (hold Alt: no snapping).");
        ImGui::Separator();
    }
    ImGui::TextColored(kDim, xm ? "Drag a command onto a Cross Hotbar slot. Slot onto slot = swap; off the bar = clear."
                                : "Drag a command onto a slot. Slot onto slot = swap; off the bars = clear.");
    ImGui::TextColored(kDim, "Profile: %s", U.profile);
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Editing"); ImGui::SameLine();
    if (xm) {
        if (ImGui::RadioButton("Normal form", X.edit_form == 0)) X.edit_form = 0;
        ImGui::SameLine(); if (ImGui::RadioButton("Incorruptus", X.edit_form == 1)) X.edit_form = 1;
        ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Set"); ImGui::SameLine();
        for (int k = 0; k < PCX_SETS; k++) {
            char id[16]; std::snprintf(id, sizeof id, "%d##xset%d", k + 1, k);
            if (k) ImGui::SameLine();
            if (ImGui::RadioButton(id, X.edit_set == k)) { X.edit_set = k; X.pe.mark = -1; }
            { char nm[24]; std::snprintf(nm, sizeof nm, "xe:set:%d", k + 1); mark(nm); }
        }
    } else {
        if (ImGui::RadioButton("Normal form", U.edit_set == 0)) U.edit_set = 0;
        ImGui::SameLine(); if (ImGui::RadioButton("Incorruptus", U.edit_set == 1)) U.edit_set = 1;
    }
    if (ImGui::Button("Done")) open = false;
    mark("hb:done");
    ImGui::SameLine();
    if (ImGui::Button(xm ? "Reset the Cross Hotbar" : "Reset these bars")) ImGui::OpenPopup("reset?");
    if (ImGui::BeginPopup("reset?")) {
        ImGui::TextUnformatted(xm ? "Put this character's Cross Hotbar back to its command lines (sets 1-2; 3-8 empty)?" : "Put this character's bars back to its command lines?");
        if (ImGui::Button("Yes, reset")) {
            if (xm) { pc_hotbar_reset_cross(); x_reload(true); say("Cross Hotbar reset to the command lines. Saved."); }
            else { pc_hotbar_reset_layout(); reload(true); say("Bars reset to the command lines. Saved."); }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(); if (ImGui::Button("No")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (xm) ImGui::TextColored(kDim, "Controller: D-pad = slot, L1 / R1 = set, Cross = choose (D-pad, L1 / R1 tabs, Cross = put it there),\n"
                                     "Square = clear, Triangle = swap with another slot, Circle / Start = done.");
    ImGui::Separator();
    const float sz = 46 * s;
    auto tabf = [&](int i) { return xm && X.tab_req == i ? ImGuiTabItemFlags_SetSelected : 0; };
    if (ImGui::BeginTabBar("##hbtabs")) {
        if (ImGui::BeginTabItem("Command lines", nullptr, tabf(0))) {
            X.tab_cur = 0;
            ImGui::TextColored(kDim, "The game's own slots: whatever you put on these lines in Combat Setup shows here.");
            const int lines = eform ? 2 : 4;
            for (int l = 0; l < lines; l++) {
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(kGold, "%s", l == lines - 1 ? "S " : (std::to_string(l + 1) + " ").c_str());
                for (int k = 0; k < PCH_LINE_SLOTS; k++) {
                    ImGui::SameLine();
                    PanelItem it; it.a.kind = PCH_PALETTE; it.a.line = (uint8_t)l; it.a.slot = (uint8_t)k; it.a.id = 0; it.sys = 0;
                    const PchSlotInfo* i = (U.st.transformed ? 1 : 0) == eform && l < U.st.lines ? &U.st.pal[l][k] : nullptr;
                    it.icon = i && i->filled ? i->icon : -1;
                    it.name = i && i->filled ? skill_name(i) : std::string("Line ") + (l == lines - 1 ? "S" : std::to_string(l + 1)) + " slot " + std::to_string(k + 1);
                    panel_item(it, sz, 100 + l * 10 + k);
                }
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Learned skills", nullptr, tabf(1))) {
            X.tab_cur = 1;
            if (!U.cfg.staging) ImGui::TextColored(kWarn, "Any learned skill is off: these only work if they are also on your command lines.");
            if (!U.have_cat) ImGui::TextColored(kDim, "Reading the list...");
            else {
                static const char* cats[] = {"", "Sword", "Longsword", "Axe", "Spear", "Bow", "Staff", "Elemental magic", "Divine magic", "Other"};
                for (int c = 1; c <= 9; c++) {
                    int n = 0; for (int i = 0; i < U.cat.learned_n; i++) n += U.cat.learned[i].cat == c;
                    if (!n) continue;
                    ImGui::TextColored(kGold, "%s", cats[c]);
                    int col = 0; const int per = std::max(1, (int)((ImGui::GetContentRegionAvail().x) / (sz + 8 * s)));
                    for (int i = 0; i < U.cat.learned_n; i++) {
                        const PchSlotInfo& si = U.cat.learned[i];
                        if (si.cat != c) continue;
                        if (col % per) ImGui::SameLine();
                        PanelItem it; it.a.kind = PCH_SKILL; it.a.line = it.a.slot = 0; it.a.id = si.id; it.icon = si.icon; it.name = skill_name(&si); it.sys = 0;
                        panel_item(it, sz, 1000 + i); col++;
                    }
                }
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Combos", nullptr, tabf(2))) {
            X.tab_cur = 2;
            if (!U.cfg.staging) ImGui::TextColored(kWarn, "Any learned skill is off: a combo only works if it is also on your command lines.");
            if (U.have_cat && !U.cat.combos_n) ImGui::TextColored(kDim, "No saved combos (make them in Combat Setup).");
            for (int i = 0; U.have_cat && i < U.cat.combos_n; i++) {
                const PchSlotInfo& si = U.cat.combos[i];
                PanelItem it; it.a.kind = PCH_COMBO; it.a.line = it.a.slot = 0; it.a.id = si.id; it.icon = si.icon; it.name = skill_name(&si); it.sys = 0;
                panel_item(it, sz, 3000 + i); ImGui::SameLine(); ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted(it.name.c_str());
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("System", nullptr, tabf(3))) {
            X.tab_cur = 3;
            ImGui::TextColored(kDim, "The game's own controller buttons, pressed for you.");
            for (int sys = 1; sys < PCH_SYS_COUNT; sys++) {
                PanelItem it; it.a.kind = PCH_SYSTEM; it.a.line = it.a.slot = 0; it.a.id = (uint32_t)sys; it.icon = -1; it.sys = sys;
                it.name = std::string(pch_sys_label(sys, 1)) + " (" + pch_sys_help(sys) + ")";
                panel_item(it, sz, 4000 + sys); ImGui::SameLine(); ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(pch_sys_label(sys, 1)); ImGui::SameLine(); ImGui::TextColored(kDim, "%s", pch_sys_help(sys));
            }
            ImGui::EndTabItem();
        }
        if (!xm && ImGui::BeginTabItem("Bars")) {
            bool changed = false;
            for (int b = 0; b < PCH_BARS; b++) {
                PchBar& r = U.cfg.bar[b];
                ImGui::PushID(b);
                bool on = r.shown != 0; if (ImGui::Checkbox("##on", &on)) { r.shown = on; changed = true; }
                ImGui::SameLine(); ImGui::TextColored(kGold, "Bar %d", b + 1);
                ImGui::SameLine(); ImGui::SetNextItemWidth(90 * s);
                static const int shapes[] = {12, 6, 4, 3, 2, 1};
                char cur[16]; std::snprintf(cur, sizeof cur, "%dx%d", r.cols, PCH_SLOTS / (r.cols ? r.cols : 12));
                if (ImGui::BeginCombo("##shape", cur)) {
                    for (int c : shapes) { char t[16]; std::snprintf(t, sizeof t, "%dx%d", c, PCH_SLOTS / c); if (ImGui::Selectable(t, r.cols == c)) { r.cols = (uint8_t)c; changed = true; } }
                    ImGui::EndCombo();
                }
                ImGui::SameLine(); ImGui::SetNextItemWidth(110 * s);
                int sc = r.scale; if (ImGui::SliderInt("##sc", &sc, 50, 200, "%d%%")) r.scale = (uint8_t)sc;
                if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;
                ImGui::SameLine(); ImGui::SetNextItemWidth(110 * s);
                int op = r.opacity; if (ImGui::SliderInt("##op", &op, 20, 100, "%d%%")) r.opacity = (uint8_t)op;
                if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;
                ImGui::SameLine(); bool lk = r.locked != 0; if (ImGui::Checkbox("lock", &lk)) { r.locked = lk; changed = true; }
                ImGui::PopID();
            }
            if (changed) save_cfg("Bars changed. Saved.");
            ImGui::TextColored(kDim, "Tick = shown. Shape = columns x rows. Then size, see-through, lock.");
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    X.tab_req = -1;
    if (!U.note.empty() && now_ms() < U.note_until) ImGui::TextColored(kGold, "%s", U.note.c_str());
    ImGui::End();
    if (!open) U.want_close = true;
}
void slot_menu() {
    if (U.menu_bar < 0) return;
    if (ImGui::BeginPopup("##slotmenu")) {
        const int set = U.edit_set;
        PchAction& a = U.lay.a[set][U.menu_bar][U.menu_slot];
        ImGui::TextColored(kGold, "Bar %d, slot %d", U.menu_bar + 1, U.menu_slot + 1);
        if (ImGui::MenuItem("Clear", nullptr, false, a.kind != PCH_NONE)) { std::memset(&a, 0, sizeof a); save_layout("Slot cleared. Saved."); }
        if (ImGui::BeginMenu("Command line slot")) {
            const int lines = set ? 2 : 4;
            for (int l = 0; l < lines; l++)
                for (int k = 0; k < PCH_LINE_SLOTS; k++) {
                    char t[48]; std::snprintf(t, sizeof t, "Line %s slot %d", l == lines - 1 ? "S" : std::to_string(l + 1).c_str(), k + 1);
                    if (ImGui::MenuItem(t)) { a.kind = PCH_PALETTE; a.line = (uint8_t)l; a.slot = (uint8_t)k; a.id = 0; save_layout("Slot set. Saved."); }
                }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("System action")) {
            for (int sys = 1; sys < PCH_SYS_COUNT; sys++)
                if (ImGui::MenuItem(pch_sys_label(sys, 1))) { a.kind = PCH_SYSTEM; a.id = (uint32_t)sys; a.line = a.slot = 0; save_layout("Slot set. Saved."); }
            ImGui::EndMenu();
        }
        ImGui::EndPopup();
    } else U.menu_bar = -1;
}

/* ---------------------------------------------------------------- the bars */
int draw_bars(const RsxOverlayFrame* f, float fade, bool interactive) {   /* WKC local (hotbar HB2): + fade, interactive */
    int flags = 0;
    const float s = f->scale;
    U.hover_bar = U.hover_slot = -1;
    std::memset(g_rect_ok, 0, sizeof g_rect_ok);
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool battle = U.st.battle != 0;
    for (int bi = 0; bi < PCH_BARS; bi++) {
        const PchBar& b = U.cfg.bar[bi];
        if (!b.shown && !U.editing) continue;
        if (!b.shown && U.editing && bi >= 4) continue;   /* hidden bars 5-10: shown when ticked in the editor */
        if (!b.shown && bi > 0 && phd_editing()) continue;   /* WKC local (hotbar HB4): arranging shows only the bars that are on (bar 1 always: it has a box) */
        ImVec2 pos, size; bar_pos(f, bi, &pos, &size);
        const float px = slot_px(f, b), gap = px * 0.10f;
        const int cols = pch_cols_valid(b.cols) ? b.cols : 12;
        char wn[32]; std::snprintf(wn, sizeof wn, "##hotbar%d", bi);
        /* WKC local (hotbar HB4): no move handle here any more -- moving / resizing is the arrange mode ("Move / resize
         * bars" in the editor, F3, HUD > Hotbar Display), the same everywhere; the window takes no mouse while it is up */
        const bool arranging = phd_editing() != 0;
        ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(size.x + 4, size.y + 4), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(U.editing && !arranging ? 0.35f : 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, U.editing && !arranging ? 1.0f : 0.0f);
        ImGui::Begin(wn, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                  ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse |
                                  (interactive && !arranging ? 0 : ImGuiWindowFlags_NoInputs));   /* WKC local (hotbar HB2): fading out = no mouse */
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const int vtx0 = dl->VtxBuffer.Size;   /* WKC local (hotbar HB2): the fade scales what this bar draws */
        const float alpha = (U.cfg.opacity / 100.0f) * (b.opacity / 100.0f) * (U.editing && !b.shown ? 0.45f : 1.0f);
        if (U.editing && !arranging) {   /* WKC local (hotbar HB4): the bar's name (the slot editor) */
            char nm[24]; std::snprintf(nm, sizeof nm, "Hotbar %d%s", bi + 1, b.shown ? "" : " (hidden)");
            const float fs = ImGui::GetFontSize() * 0.85f;
            ImGui::GetForegroundDrawList()->AddText(nullptr, fs, ImVec2(pos.x + 2, pos.y - fs - 2), IM_COL32(236, 200, 120, 230), nm);
        }
        for (int si = 0; si < PCH_SLOTS; si++) {
            const int c = si % cols, r = si / cols;
            const ImVec2 a(pos.x + c * (px + gap), pos.y + r * (px + gap + (U.cfg.show_names ? px * 0.32f : 0)));
            const ImVec2 z(a.x + px, a.y + px);
            g_rects[bi][si] = {a, z}; g_rect_ok[bi][si] = true;
            ImGui::SetCursorScreenPos(a);
            ImGui::PushID(si);
            ImGui::InvisibleButton("##slot", ImVec2(px, px), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
            const bool hov = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
            if (hov) { U.hover_bar = bi; U.hover_slot = si; }
            { char nm[32]; std::snprintf(nm, sizeof nm, "hb:slot:%d:%d", bi + 1, si + 1); mark(nm); }
            const int set = U.editing ? U.edit_set : (U.st.transformed ? 1 : 0);
            if (U.editing && !arranging) {
                if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && U.lay.a[set][bi][si].kind != PCH_NONE)
                    pch_drag_begin_slot(&U.drag, bi, si, &U.lay.a[set][bi][si], mouse.x, mouse.y);
                if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) { U.menu_bar = bi; U.menu_slot = si; ImGui::OpenPopup("##slotmenu"); }
            } else if (interactive && !arranging && ImGui::IsItemClicked(ImGuiMouseButton_Left)) use_slot(bi, si);   /* WKC local (hotbar HB4): never while arranging */
            ImGui::PopID();
            draw_slot(dl, f, bi, si, a, z, alpha, U.editing);
        }
        if (U.editing && U.menu_bar == bi) slot_menu();
        fade_alpha(dl, vtx0, fade);   /* WKC local (hotbar HB2) */
        ImGui::End();
        ImGui::PopStyleVar(2);
        if (interactive) flags |= RSX_OVL_INTERACTIVE;   /* locked bars are still clicked; WKC local (hotbar HB2): not while fading out */
    }
    /* the pencil beside bar 1 (not editing): open the editor */
    if (!U.editing && U.cfg.bar[0].shown && interactive && !phd_editing()) {   /* WKC local (hotbar HB2): not while fading out; HB4: nor arranging */
        ImVec2 pos, size; bar_pos(f, 0, &pos, &size);
        const float px = 22 * s;
        ImGui::SetNextWindowPos(ImVec2(pos.x + size.x + 8 * s, pos.y + size.y - px), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(px + 4, px + 4), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(2, 2));
        ImGui::Begin("##hb_pencil", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##pen", ImVec2(px, px))) U.want_edit = true;
        mark("hb:pencil");
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const bool h = ImGui::IsItemHovered();
        dl->AddRectFilled(p, ImVec2(p.x + px, p.y + px), IM_COL32(20, 22, 28, h ? 230 : 120), 4);
        dl->AddLine(ImVec2(p.x + px * 0.25f, p.y + px * 0.75f), ImVec2(p.x + px * 0.75f, p.y + px * 0.25f), IM_COL32(236, 200, 120, h ? 255 : 160), 3.0f * s);
        dl->AddTriangleFilled(ImVec2(p.x + px * 0.18f, p.y + px * 0.82f), ImVec2(p.x + px * 0.22f, p.y + px * 0.66f), ImVec2(p.x + px * 0.34f, p.y + px * 0.78f), IM_COL32(236, 200, 120, h ? 255 : 160));
        if (h) ImGui::SetTooltip("Edit hotbars: slots, or move / resize the bars (the game pauses)");   /* WKC local (hotbar HB4) */
        fade_alpha(dl, 0, fade);   /* WKC local (hotbar HB2): the pencil fades in with the bars */
        ImGui::End();
        ImGui::PopStyleVar();
    }
    /* tooltips */
    if (interactive && U.hover_bar >= 0 && !U.drag.active && U.cfg.tooltips && !phd_editing()) tooltip(U.hover_bar, U.hover_slot);
    (void)battle;
    return flags;
}

void drag_tick() {
    if (!U.drag.active) return;
    const ImVec2 m = ImGui::GetIO().MousePos;
    pch_drag_move(&U.drag, m.x, m.y);
    if (U.drag.moved) {   /* the dragged icon follows the cursor */
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        const float sz = 40.0f * ImGui::GetIO().DisplaySize.y / 1080.0f;
        const ImVec2 a(m.x - sz * 0.5f, m.y - sz * 0.5f), b(m.x + sz * 0.5f, m.y + sz * 0.5f);
        fg->AddRectFilled(a, b, IM_COL32(16, 18, 24, 200), 5);
        PchView v; pch_view(&U.st, U.have_cat ? &U.cat : nullptr, &U.drag.action, &v);
        if (U.drag.action.kind == PCH_SYSTEM) draw_system(fg, (int)U.drag.action.id, a, b, 0.9f);
        else if (v.info && v.info->icon >= 0) draw_icon(fg, v.info->icon, a, b, IM_COL32(255, 255, 255, 220));
        fg->AddRect(a, b, IM_COL32(255, 210, 120, 255), 5, 2);
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && pc_hotbar_cross_active()) {   /* WKC local (hotbar P5): onto a cross slot */
        int td = -1, tk = -1;
        for (int sd = 0; sd < 2 && td < 0; sd++)
            for (int k = 0; k < PCX_SLOTS; k++)
                if (X.rok[sd][k] && m.x >= X.ra[sd][k].x && m.y >= X.ra[sd][k].y && m.x < X.rb[sd][k].x && m.y < X.rb[sd][k].y) { td = sd; tk = k; break; }
        const int r = pcx_drag_end(&U.drag, &X.lay, X.edit_form, X.edit_set, td, tk);
        if (r == PCH_DROP_ASSIGN) x_save("Slot set. Saved.");
        else if (r == PCH_DROP_SWAP) x_save("Slots swapped. Saved.");
        else if (r == PCH_DROP_CLEAR) x_save("Slot cleared. Saved.");
        return;
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        int tb = -1, ts = -1;
        for (int bi = 0; bi < PCH_BARS && tb < 0; bi++)
            for (int si = 0; si < PCH_SLOTS; si++)
                if (g_rect_ok[bi][si] && m.x >= g_rects[bi][si].a.x && m.y >= g_rects[bi][si].a.y && m.x < g_rects[bi][si].b.x && m.y < g_rects[bi][si].b.y) { tb = bi; ts = si; break; }
        /* a drop over the editor panel is "nowhere" for a panel item and a clear for a slot */
        const int r = pch_drag_end(&U.drag, &U.lay, U.edit_set, &U.cfg, tb, ts);
        if (r == PCH_DROP_ASSIGN) save_layout("Slot set. Saved.");
        else if (r == PCH_DROP_SWAP) save_layout("Slots swapped. Saved.");
        else if (r == PCH_DROP_CLEAR) save_layout("Slot cleared. Saved.");
    }
}
/* WKC local (hotbar HB4): + k[2] = each side's own size against the pair's (split sides, x_side_scale), the geometry
 * from a given config (the arrange editor asks for sizes it has not set yet) and the on-screen clamp (never lost) */
struct XGeo { float px, step, cw; ImVec2 pair, side[2]; float k[2]; };
int x_side_pct(const PcxConfig& c, int sd) { const int v = sd ? c.rscale : c.lscale; return c.separate && v ? v : c.scale; }
/* a side's box around its centre sc at size factor k (window pixels) */
void x_side_rect(const XGeo& g, ImVec2 sc, float k, float out[4]) {
    const float w = (g.cw + g.step + g.px * 0.6f) * k, h = (g.step + g.px * 0.6f) * k;
    out[0] = sc.x - w; out[1] = sc.y - h; out[2] = sc.x + w; out[3] = sc.y + h + g.px * 0.5f * k;
}
XGeo x_geo_c(const PcxConfig& c, bool clamp) {
    XGeo g;
    g.px = 44.0f * bar_gs() * (c.scale / 100.0f);
    g.step = g.px * 1.06f;
    g.cw = g.step * 1.62f;
    g.k[0] = x_side_pct(c, 0) / (float)(c.scale ? c.scale : 100);
    g.k[1] = x_side_pct(c, 1) / (float)(c.scale ? c.scale : 100);
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    g.pair = (c.x >= 0 && c.y >= 0) ? ImVec2(c.x / 10000.0f * ds.x, c.y / 10000.0f * ds.y) : ImVec2(ds.x * 0.5f, ds.y * 0.79f);   /* above the game's AC gauge line */
    const float half = g.cw + g.step + g.px * 0.5f, gap = g.px * 1.7f;
    g.side[0] = ImVec2(g.pair.x - half - gap * 0.5f, g.pair.y);
    g.side[1] = ImVec2(g.pair.x + half + gap * 0.5f, g.pair.y);
    if (c.separate) {
        if (c.lx >= 0 && c.ly >= 0) g.side[0] = ImVec2(c.lx / 10000.0f * ds.x, c.ly / 10000.0f * ds.y);
        if (c.rx >= 0 && c.ry >= 0) g.side[1] = ImVec2(c.rx / 10000.0f * ds.x, c.ry / 10000.0f * ds.y);
    }
    if (clamp) {
        float a[4], b[4], dx, dy;
        x_side_rect(g, g.side[0], g.k[0], a); x_side_rect(g, g.side[1], g.k[1], b);
        if (c.separate) {
            phd_keep_on_screen(a, ds.x, ds.y, &dx, &dy); g.side[0].x += dx; g.side[0].y += dy;
            phd_keep_on_screen(b, ds.x, ds.y, &dx, &dy); g.side[1].x += dx; g.side[1].y += dy;
            /* the set number between the two sides wherever they are (HB3F: where the pair used to be) */
            g.pair = ImVec2((g.side[0].x + g.side[1].x) * 0.5f, (g.side[0].y + g.side[1].y) * 0.5f);
        } else {
            const float u[4] = {std::fmin(a[0], b[0]), std::fmin(a[1], b[1]), std::fmax(a[2], b[2]), std::fmax(a[3], b[3])};
            phd_keep_on_screen(u, ds.x, ds.y, &dx, &dy);
            g.pair.x += dx; g.pair.y += dy; g.side[0].x += dx; g.side[0].y += dy; g.side[1].x += dx; g.side[1].y += dy;
        }
    }
    return g;
}
XGeo x_geo(const RsxOverlayFrame* f) { (void)f; return x_geo_c(U.cfg.x, true); }
/* slot centre in a side drawn at centre sc with scale k */
ImVec2 x_slot_c(const XGeo& g, ImVec2 sc, int k, float s) {
    static const float dx[4] = {0, 1, 0, -1}, dy[4] = {-1, 0, 1, 0};
    const float cx = sc.x + (k < 4 ? -g.cw : g.cw) * s;
    return ImVec2(cx + dx[k % 4] * g.step * s, sc.y + dy[k % 4] * g.step * s);
}
/* one side: 8 slots; gid 0/1 = the pair's sides, 2 = the expanded / WXHB group above */
void x_side(ImDrawList* dl, const RsxOverlayFrame* f, const XGeo& g, ImVec2 sc, float s, float alpha, int form, int set, int side, bool armed,
            bool edit, int gid) {
    const float px = g.px * s;
    const ImU32 A = (ImU32)(255 * alpha);
    if (armed) {   /* the armed side: a soft gold backing */
        const float w = (g.cw + g.step) * s + px * 0.62f, h = g.step * s + px * 0.62f;
        dl->AddRectFilled(ImVec2(sc.x - w, sc.y - h), ImVec2(sc.x + w, sc.y + h), IM_COL32(60, 46, 20, (int)(110 * alpha)), px * 0.3f);
        dl->AddRect(ImVec2(sc.x - w, sc.y - h), ImVec2(sc.x + w, sc.y + h), IM_COL32(236, 200, 120, (int)(200 * alpha)), px * 0.3f, 0, 2.0f * f->scale);
    }
    const double now = X.st.now;
    for (int k = 0; k < PCX_SLOTS; k++) {
        const ImVec2 c = x_slot_c(g, sc, k, s);
        const ImVec2 a(c.x - px * 0.5f, c.y - px * 0.5f), b(c.x + px * 0.5f, c.y + px * 0.5f);
        const PchAction& act = X.lay.a[form][set][side][k];
        const bool hov = X.hov_side == side && X.hov_slot == k && X.hov_extra == (gid == 2);
        const double since = now - X.st.fire_t[set][side][k];
        draw_action(dl, f, act, a, b, alpha, edit, hov, since, U.cfg.x.names != 0, PCX_REQ_BAR(set, side), k);   /* WKC local (hotbar HB3) */
        if (gid < 2) { X.ra[gid][k] = a; X.rb[gid][k] = b; X.rok[gid][k] = true; }
        if (U.cfg.x.guide) {   /* the button on the slot's corner (game-style glyph) */
            const float r = px * 0.17f;
            const ImVec2 gc(a.x + r * 0.95f, a.y + r * 0.95f);
            dl->AddCircleFilled(gc, r * 1.05f, IM_COL32(10, 10, 14, (int)(200 * alpha)));
            pad_glyph(dl, gc, r * 0.8f, pcx_slot_button(k), A);
        }
        if (edit && gid < 2) {   /* pad editing: the cursor (gold) and the marked slot (cyan) */
            const int idx = side * PCX_SLOTS + k;
            if (X.pe.mark == idx) dl->AddRect(ImVec2(a.x - 4, a.y - 4), ImVec2(b.x + 4, b.y + 4), IM_COL32(120, 230, 255, 255), px * 0.15f, 0, 3.0f * f->scale);
            if (X.pe.sel == idx && !X.pe.in_panel) {
                const float pulse = 0.6f + 0.4f * std::sin((float)now_ms() * 0.01f);
                dl->AddRect(ImVec2(a.x - 3, a.y - 3), ImVec2(b.x + 3, b.y + 3), IM_COL32(255, 220, 110, (int)(255 * pulse)), px * 0.15f, 0, 3.5f * f->scale);
            } else if (X.pe.sel == idx) dl->AddRect(ImVec2(a.x - 3, a.y - 3), ImVec2(b.x + 3, b.y + 3), IM_COL32(255, 220, 110, 170), px * 0.15f, 0, 2.0f * f->scale);
        }
    }
    /* which trigger: L2 / R2 under the side */
    const char* tag = side ? "R2" : "L2";
    const float fs = px * 0.42f;
    const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0, tag);
    const ImVec2 tp(sc.x - ts.x * 0.5f, sc.y + g.step * s + px * 0.55f + (U.cfg.x.names ? px * 0.3f : 0));
    dl->AddText(nullptr, fs, ImVec2(tp.x + 1, tp.y + 1), IM_COL32(0, 0, 0, A), tag);
    dl->AddText(nullptr, fs, tp, armed ? IM_COL32(255, 220, 130, A) : IM_COL32(220, 215, 200, A), tag);
}
/* the set number between the sides: 1-8, eight pips (filled = this set, bright = has slots), a gold cue on change */
void x_set_badge(ImDrawList* dl, const RsxOverlayFrame* f, const XGeo& g, int set, uint8_t nonempty, float alpha) {
    const double t = now_ms();
    const bool cue = t < X.cue_until;
    const float k = cue ? 1.0f + 0.35f * (float)((X.cue_until - t) / 700.0) : 1.0f;
    const float r = g.px * 0.42f * k;
    const ImVec2 c(g.pair.x, g.pair.y - g.px * 0.15f);
    const ImU32 A = (ImU32)(255 * alpha);
    dl->AddCircleFilled(c, r, cue ? IM_COL32(120, 90, 30, (int)(235 * alpha)) : IM_COL32(18, 20, 26, (int)(215 * alpha)), 28);
    dl->AddCircle(c, r, cue ? IM_COL32(255, 220, 120, A) : IM_COL32(170, 145, 90, A), 28, 2.0f * f->scale);
    char num[4]; std::snprintf(num, sizeof num, "%d", set + 1);
    const float fs = r * 1.25f;
    const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0, num);
    dl->AddText(nullptr, fs, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), cue ? IM_COL32(255, 240, 200, A) : IM_COL32(240, 230, 205, A), num);
    const float pr = g.px * 0.055f, py = c.y + g.px * 0.62f;
    for (int i = 0; i < PCX_SETS; i++) {
        const ImVec2 p(c.x + (i - 3.5f) * pr * 2.8f, py);
        if (i == set) dl->AddCircleFilled(p, pr * 1.3f, IM_COL32(255, 215, 110, A));
        else if ((nonempty >> i) & 1) dl->AddCircleFilled(p, pr, IM_COL32(200, 190, 170, (int)(200 * alpha)));
        else dl->AddCircle(p, pr, IM_COL32(150, 145, 135, (int)(150 * alpha)), 10, 1.0f);
    }
}

/* the pad editor's own buttons (read from the physical controller; the game gets a neutral pad while editing) */
uint16_t x_pad_pressed() {
    PciPadState p; pc_input_raw_pad(&p);
    const uint16_t now_b = p.buttons;
    uint16_t pr = (uint16_t)(now_b & ~X.pad_prev);
    const uint16_t dpad = (uint16_t)((1u << PCI_UP) | (1u << PCI_DOWN) | (1u << PCI_LEFT) | (1u << PCI_RIGHT));
    const double t = now_ms();
    if (pr & dpad) { X.rep_btn = (uint16_t)(pr & dpad); X.rep_t = t + 380.0; }
    else if (X.rep_btn && (now_b & X.rep_btn) == X.rep_btn && t >= X.rep_t) { pr |= X.rep_btn; X.rep_t = t + 110.0; }
    else if (!(now_b & X.rep_btn)) X.rep_btn = 0;
    X.pad_prev = now_b;
    return pr;
}
int x_nav_move(int cur, int dir) {   /* the panel cursor: 0 left, 1 right, 2 up, 3 down (by screen position) */
    const int n = (int)X.nav.size();
    if (n <= 0) return 0;
    if (cur < 0 || cur >= n) cur = 0;
    if (dir == 0) return cur > 0 ? cur - 1 : cur;
    if (dir == 1) return cur + 1 < n ? cur + 1 : cur;
    const ImVec2 c = X.nav[cur].c;
    int best = cur; float bd = FLT_MAX;
    for (int i = 0; i < n; i++) {
        const float dy = X.nav[i].c.y - c.y;
        if ((dir == 2 && dy > -4.0f) || (dir == 3 && dy < 4.0f)) continue;
        const float d = std::fabs(dy) * 4.0f + std::fabs(X.nav[i].c.x - c.x);
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}
void x_pad_edit() {
    const uint16_t pr = x_pad_pressed();
    if (!pr) return;
    if (X.pe.in_panel) {
        if (pr & (1u << PCI_LEFT)) { X.panel_sel = x_nav_move(X.panel_sel, 0); X.scroll_panel = true; }
        if (pr & (1u << PCI_RIGHT)) { X.panel_sel = x_nav_move(X.panel_sel, 1); X.scroll_panel = true; }
        if (pr & (1u << PCI_UP)) { X.panel_sel = x_nav_move(X.panel_sel, 2); X.scroll_panel = true; }
        if (pr & (1u << PCI_DOWN)) { X.panel_sel = x_nav_move(X.panel_sel, 3); X.scroll_panel = true; }
        if (pr & (1u << PCI_L1)) { X.tab_req = (X.tab_cur + X.tab_count - 1) % X.tab_count; X.panel_sel = 0; }
        if (pr & (1u << PCI_R1)) { X.tab_req = (X.tab_cur + 1) % X.tab_count; X.panel_sel = 0; }
        if ((pr & (1u << PCI_CROSS)) && X.panel_sel >= 0 && X.panel_sel < (int)X.nav.size()) {
            const PchAction a = X.nav[X.panel_sel].a;
            if (pcx_pad_edit_assign(&X.pe, &X.lay, X.edit_form, X.edit_set, &a) == PCX_PE_CHANGED) x_save("Slot set. Saved.");
            return;
        }
        pcx_pad_edit_bar(&X.pe, &X.lay, X.edit_form, &X.edit_set, (uint16_t)(pr & (1u << PCI_CIRCLE)));
        return;
    }
    const int r = pcx_pad_edit_bar(&X.pe, &X.lay, X.edit_form, &X.edit_set, pr);
    if (r == PCX_PE_CHANGED) x_save("Saved.");
    else if (r == PCX_PE_OPEN_PANEL) { X.panel_sel = 0; X.scroll_panel = true; }
    else if (r == PCX_PE_DONE) U.want_close = true;
}

/* the pair, the extra group, the set badge; mouse: hover = tooltip, click = use, editing = drag / right-click */
/* WKC local (hotbar HB2): fade = alpha scale, interactive = takes the mouse (not while fading out), held_only = outside
 * combat while L2 / R2 is held: only the held side (and the set number) */
int x_draw(const RsxOverlayFrame* f, float fade, bool interactive, bool held_only) {
    const PcxConfig& c = U.cfg.x;
    const XGeo g = x_geo(f);
    const int form = U.editing ? X.edit_form : X.st.form;
    const int set = U.editing ? X.edit_set : X.st.set;
    const uint8_t nonempty = pcx_nonempty(&X.lay, form);
    if (set != X.seen_set || form != X.seen_form) {   /* the set-change cue */
        if (X.seen_set >= 0 && form == X.seen_form) X.cue_until = now_ms() + 700.0;
        X.seen_set = set; X.seen_form = form;
    }
    const int view = U.editing ? PCX_V_NONE : X.st.view;
    const int armed = view == PCX_V_LEFT ? 0 : view == PCX_V_RIGHT ? 1 : -1;
    const bool extra = view == PCX_V_EXP_LR || view == PCX_V_EXP_RL || view == PCX_V_WX_L || view == PCX_V_WX_R;
    const float opA = c.op_active / 100.0f, opI = c.op_inactive / 100.0f;
    std::memset(X.rok, 0, sizeof X.rok);
    /* one input window over the whole area (so the mouse is ours over the bars, the game's elsewhere) */
    /* WKC local (hotbar HB4): from the two side boxes (each side may have its own size and place) */
    const bool arranging = phd_editing() != 0;
    float ra_[4], rb_[4]; x_side_rect(g, g.side[0], g.k[0], ra_); x_side_rect(g, g.side[1], g.k[1], rb_);
    const float km_ = std::fmax(g.k[0], g.k[1]);   /* margins: the armed side is drawn 1.12 x, the L2 / R2 tag and names below */
    /* WKC local (hotbar HB4): split sides = one input window per side (one window over both would take the mouse in the
     * whole space between them -- in a fight that blocked click-to-target there); the set number and the expanded /
     * WXHB group then go on the foreground list (they sit between the sides) */
    const bool split_ = c.separate != 0;
    bool hov_other = false;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (split_ && !(held_only && armed == 0)) {
        const ImVec2 lo2(rb_[0] - g.px * 0.5f * g.k[1], rb_[1] - g.px * 0.5f * g.k[1]);
        const ImVec2 hi2(rb_[2] + g.px * 0.5f * g.k[1], rb_[3] + g.px * (c.names ? 1.0f : 0.6f) * g.k[1]);
        ImGui::SetNextWindowPos(lo2, ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(hi2.x - lo2.x, hi2.y - lo2.y), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(U.editing && !arranging ? 0.30f : 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, U.editing && !arranging ? 1.0f : 0.0f);
        ImGui::Begin("##crosshotbar_r", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                               ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse |
                                               (interactive && !arranging ? 0 : ImGuiWindowFlags_NoInputs));
        ImDrawList* dl2 = ImGui::GetWindowDrawList();
        const int v2 = dl2->VtxBuffer.Size;
        const bool is_armed = armed == 1;
        const float a = U.editing ? 1.0f : (armed < 0 && !extra ? opI : is_armed ? opA : opI * (extra ? 0.7f : 1.0f));
        x_side(dl2, f, g, g.side[1], (is_armed ? 1.12f : 1.0f) * g.k[1], a, form, set, 1, is_armed, U.editing && !arranging, 1);
        hov_other = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        fade_alpha(dl2, v2, fade);
        ImGui::End();
        ImGui::PopStyleVar(2);
    }
    ImVec2 lo(std::fmin(ra_[0], rb_[0]) - g.px * 0.5f * km_, std::fmin(ra_[1], rb_[1]) - g.px * 0.5f * km_);
    ImVec2 hi(std::fmax(ra_[2], rb_[2]) + g.px * 0.5f * km_, std::fmax(ra_[3], rb_[3]) + g.px * (c.names ? 1.0f : 0.6f) * km_);
    if (split_) {
        lo = ImVec2(ra_[0] - g.px * 0.5f * g.k[0], ra_[1] - g.px * 0.5f * g.k[0]);
        hi = ImVec2(ra_[2] + g.px * 0.5f * g.k[0], ra_[3] + g.px * (c.names ? 1.0f : 0.6f) * g.k[0]);
    } else if (extra) lo.y = std::fmin(lo.y, g.pair.y - g.step * 4.4f - g.px);
    ImGui::SetNextWindowPos(lo, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(hi.x - lo.x, hi.y - lo.y), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(U.editing && !arranging ? 0.30f : 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, U.editing && !arranging ? 1.0f : 0.0f);
    ImGui::Begin("##crosshotbar", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse |
                                         (interactive && !arranging ? 0 : ImGuiWindowFlags_NoInputs));   /* WKC local (hotbar HB2); HB4: none while arranging */
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const int vtx0 = dl->VtxBuffer.Size;   /* WKC local (hotbar HB2): the fade scales everything drawn below */
    /* sides */
    for (int sd = 0; sd < (split_ ? 1 : 2); sd++) {   /* WKC local (hotbar HB4): split = the right side drew in its own window */
        if (held_only && armed >= 0 && sd != armed) continue;   /* WKC local (hotbar HB2): field: only the held side */
        const bool is_armed = armed == sd;
        const float s = is_armed ? 1.12f : 1.0f;
        const float a = U.editing ? 1.0f : (armed < 0 && !extra ? opI : is_armed ? opA : opI * (extra ? 0.7f : 1.0f));
        x_side(dl, f, g, g.side[sd], s * g.k[sd], a, form, set, sd, is_armed, U.editing && !arranging, sd);   /* WKC local (hotbar HB4): the side's own size */
    }
    ImDrawList* bdl = split_ ? ImGui::GetForegroundDrawList() : dl;   /* WKC local (hotbar HB4) */
    const int vb0 = bdl->VtxBuffer.Size;
    x_set_badge(bdl, f, g, set, nonempty, U.editing ? 1.0f : std::fmax(opI, armed >= 0 || extra ? opA : opI));
    /* expanded hold / WXHB: that set's side above the pair */
    int xs = -1, xd = -1;
    if (extra && X.st.view_set >= 0) {
        xs = X.st.view_set; xd = X.st.view_side;
        const ImVec2 ec(g.pair.x, g.pair.y - g.step * 3.3f);
        x_side(bdl, f, g, ec, 1.1f, opA, form, xs, xd, true, false, 2);
        const char* cap = view == PCX_V_EXP_LR ? "L2 > R2" : view == PCX_V_EXP_RL ? "R2 > L2" : view == PCX_V_WX_L ? "L2 L2" : "R2 R2";
        char t[48]; std::snprintf(t, sizeof t, "%s   %d", cap, xs + 1);
        const float fs = g.px * 0.42f;
        const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0, t);
        bdl->AddText(nullptr, fs, ImVec2(ec.x - ts.x * 0.5f, ec.y - g.step * 1.1f - g.px * 0.55f - ts.y), IM_COL32(255, 220, 130, 255), t);
    }
    if (split_) fade_alpha(bdl, vb0, fade);
    /* mouse */
    X.hov_side = X.hov_slot = -1; X.hov_extra = false;
    for (int sd = 0; sd < 2 && X.hov_side < 0; sd++)
        for (int k = 0; k < PCX_SLOTS; k++)
            if (X.rok[sd][k] && mouse.x >= X.ra[sd][k].x && mouse.y >= X.ra[sd][k].y && mouse.x < X.rb[sd][k].x && mouse.y < X.rb[sd][k].y) { X.hov_side = sd; X.hov_slot = k; break; }
    const bool in_win = interactive && !arranging && (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) || hov_other);   /* WKC local (hotbar HB2); HB4: + the right side's own window */
    if (X.hov_side >= 0 && in_win) {
        { char nm[40]; std::snprintf(nm, sizeof nm, "xhb:slot:%d:%d", X.hov_side, X.hov_slot); (void)nm; }
        const PchAction& act = X.lay.a[form][set][X.hov_side][X.hov_slot];
        if (U.editing) {
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && act.kind != PCH_NONE) pch_drag_begin_slot(&U.drag, X.hov_side, X.hov_slot, &act, mouse.x, mouse.y);
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) { U.menu_bar = 100 + X.hov_side; U.menu_slot = X.hov_slot; ImGui::OpenPopup("##xslotmenu"); }
        } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) pc_hotbar_request_cross(form, set, X.hov_side, X.hov_slot);
    }
    for (int sd = 0; sd < 2; sd++)   /* marks for the harness (WKC_OVERLAY_LOG) */
        for (int k = 0; k < PCX_SLOTS; k += 1) if (X.rok[sd][k] && (k == 0 || k == 6)) { char nm[32]; std::snprintf(nm, sizeof nm, "xhb:%d:%d", sd, k); mark_rect(nm, X.ra[sd][k], X.rb[sd][k]); }
    /* WKC local (hotbar HB4): no move handles here any more (the arrange mode moves / sizes / splits the Cross Hotbar);
     * the side names in the slot editor */
    if (U.editing && !arranging) {
        const float fs = ImGui::GetFontSize() * 0.85f;
        for (int sd = 0; sd < 2; sd++) {
            const float* r = sd ? rb_ : ra_;
            ImGui::GetForegroundDrawList()->AddText(nullptr, fs, ImVec2(r[0] + 2, r[1] - fs - 2), IM_COL32(236, 200, 120, 230), c.separate ? (sd ? "Cross Hotbar - right" : "Cross Hotbar - left") : (sd ? "" : "Cross Hotbar"));
        }
    }
    /* right-click menu (editing) */
    if (U.editing && U.menu_bar >= 100 && ImGui::BeginPopup("##xslotmenu")) {
        PchAction& a = X.lay.a[X.edit_form][X.edit_set][U.menu_bar - 100][U.menu_slot];
        ImGui::TextColored(kGold, "%s side, %s", U.menu_bar == 100 ? "Left" : "Right", pcx_slot_name(U.menu_slot));
        if (ImGui::MenuItem("Clear", nullptr, false, a.kind != PCH_NONE)) { std::memset(&a, 0, sizeof a); x_save("Slot cleared. Saved."); }
        if (ImGui::BeginMenu("Command line slot")) {
            const int lines = X.edit_form ? 2 : 4;
            for (int l = 0; l < lines; l++)
                for (int k = 0; k < PCH_LINE_SLOTS; k++) {
                    char t[48]; std::snprintf(t, sizeof t, "Line %s slot %d", l == lines - 1 ? "S" : std::to_string(l + 1).c_str(), k + 1);
                    if (ImGui::MenuItem(t)) { std::memset(&a, 0, sizeof a); a.kind = PCH_PALETTE; a.line = (uint8_t)l; a.slot = (uint8_t)k; x_save("Slot set. Saved."); }
                }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("System action")) {
            for (int sys = 1; sys < PCH_SYS_COUNT; sys++)
                if (ImGui::MenuItem(pch_sys_label(sys, 1))) { std::memset(&a, 0, sizeof a); a.kind = PCH_SYSTEM; a.id = (uint32_t)sys; x_save("Slot set. Saved."); }
            ImGui::EndMenu();
        }
        ImGui::EndPopup();
    } else if (U.menu_bar >= 100 && !ImGui::IsPopupOpen("##xslotmenu")) U.menu_bar = -1;
    fade_alpha(dl, vtx0, fade);   /* WKC local (hotbar HB2) */
    ImGui::End();
    ImGui::PopStyleVar(2);
    /* tooltip */
    if (X.hov_side >= 0 && in_win && !U.drag.active && U.cfg.tooltips) {
        const int b = pcx_slot_button(X.hov_slot);
        char key[40]; std::snprintf(key, sizeof key, "%s + %s", X.hov_side ? xbtn_name(c.pad[PCX_B_ARM_R]) : xbtn_name(c.pad[PCX_B_ARM_L]), xbtn_name(b));
        tooltip_action(X.lay.a[form][set][X.hov_side][X.hov_slot], key);
    }
    return interactive ? RSX_OVL_INTERACTIVE : 0;   /* WKC local (hotbar HB2): fading out = clicks reach the game */
}

void x_enter_edit() {
    X.edit_form = X.st.form; X.edit_set = X.st.set;
    pcx_pad_edit_begin(&X.pe);
    PciPadState p; pc_input_raw_pad(&p); X.pad_prev = p.buttons; X.rep_btn = 0;   /* the press that opened the editor is not an edit */
    X.panel_sel = 0; X.tab_req = 0;
    x_reload(true);
}
void x_leave_edit() {
    x_save(nullptr);
    pc_input_xhb_set(X.edit_form, X.edit_set);   /* the set that was being edited becomes the current one */
}

/* the frame for the Cross Hotbar control type */
int x_frame(const RsxOverlayFrame* f) {
    X.on = pc_input_xhb_status(&X.st) != 0;
    x_reload(false);
    if (f->open && !U.editing) return 0;
    /* WKC local (hotbar HB2): who is shown = pcx_visible (combat only by default; editor, F3, L2 / R2 held in the field);
     * active = field / battle camera, no menu (not the title, cutscenes); menu = + the menu background (P6) */
    const bool held = X.st.view != PCX_V_NONE;
    const PchVisIn in = vis_in(U.fresh, U.st, U.editing, X.st.active, held);
    const int vis = pcx_visible(&U.cfg, &in);
    const float fade = fade_tick(&F.x, vis != PCH_VIS_HIDDEN, held || U.editing || in.hud_editing);
    g_fading.store(vis == PCH_VIS_HIDDEN && fade > 0.0f ? 1 : 0);
    if (fade <= 0.0f) return 0;
    if (U.editing && !wkc_hud_ui_editing()) x_pad_edit();
    else if (U.editing) x_pad_pressed();   /* WKC local (hotbar HB4): arranging -- keep the pad's last state (Start / Circle there is not an edit here) */
    const uint64_t wt0 = wt_begin();
    int flags = x_draw(f, fade, vis != PCH_VIS_HIDDEN, vis == PCH_VIS_HELD);
    wt_end(WT_HOTBAR, 4, 0, wt0);
    return flags;
}
bool x_wanted() {
    PcxStatus st; if (!pc_input_xhb_status(&st)) return false;
    PchState s; const int fresh = pc_hotbar_state(&s);
    PchConfig c; pc_hotbar_get_config(&c);
    const PchVisIn in = vis_in(fresh, s, false, st.active, st.view != PCX_V_NONE);   /* WKC local (hotbar HB2) */
    return pcx_visible(&c, &in) != PCH_VIS_HIDDEN || g_fading.load() != 0;
}


/* Key Bind & Controls > Control Type, when the Cross Hotbar is chosen */
void x_set_side_combo(const char* id, uint8_t* set, uint8_t* side, float s, bool* changed) {
    ImGui::SetNextItemWidth(70 * s);
    char cur[8]; std::snprintf(cur, sizeof cur, "%u", *set + 1u);
    char cid[40]; std::snprintf(cid, sizeof cid, "##%s_set", id);
    if (ImGui::BeginCombo(cid, cur)) {
        for (int k = 0; k < PCX_SETS; k++) { char t[8]; std::snprintf(t, sizeof t, "%d", k + 1); if (ImGui::Selectable(t, *set == k)) { *set = (uint8_t)k; *changed = true; } }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    char l[40]; std::snprintf(l, sizeof l, "left##%s_l", id); if (ImGui::RadioButton(l, *side == 0)) { *side = 0; *changed = true; }
    ImGui::SameLine();
    char r[40]; std::snprintf(r, sizeof r, "right##%s_r", id); if (ImGui::RadioButton(r, *side == 1)) { *side = 1; *changed = true; }
}
void x_control_options(float s, void (*saved)(const char*)) {
    pc_hotbar_get_config(&U.cfg);
    PcxConfig& x = U.cfg.x;
    bool changed = false;
    const float col = 300 * s;
    ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
    ImGui::TextColored(kGold, "Cross Hotbar");
    ImGui::SameLine(0, 18 * s);
    ImGui::TextColored(kDim, "Nothing held = the original controls. While L2 / R2 is held: R1 = next set, L1 = previous set.");
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Activation"); ImGui::SameLine(col);
    for (int m = 0; m < PCX_MODE_COUNT; m++) {
        if (m) ImGui::SameLine();
        if (ImGui::RadioButton(pcx_mode_label(m), x.mode == m)) { x.mode = (uint8_t)m; changed = true; }
        { char nm[24]; std::snprintf(nm, sizeof nm, "xc:mode:%d", m); mark(nm); }
    }
    ImGui::SameLine(); ImGui::TextColored(kDim, x.mode == PCX_HOLD ? "Hold L2 / R2 while you press." : x.mode == PCX_TOGGLE ? "A press keeps the side up; press again to put it away."
                                                                   : "A quick tap keeps the side up, a long press only while held.");
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "L2 / R2 tap = their own use"); ImGui::SameLine(col);
    bool pass = x.passthrough != 0; if (ImGui::Checkbox("##xpass", &pass)) { x.passthrough = pass; changed = true; }
    mark("xc:pass");
    ImGui::SameLine(); ImGui::SetNextItemWidth(200 * s);
    int tap = x.tap_ms; if (ImGui::SliderInt("##xtap", &tap, 150, 400, "tap under %d ms")) x.tap_ms = (uint16_t)tap;
    if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;
    ImGui::SameLine(); ImGui::TextColored(kDim, x.mode == PCX_HOLD ? "Emote / full map / cycle targets on a quick tap." : "Toggle / Mixed: a quick double tap.");
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Double tap = WXHB"); ImGui::SameLine(col);
    ImGui::BeginDisabled(x.mode != PCX_HOLD);
    bool wx = x.wxhb != 0; if (ImGui::Checkbox("##xwx", &wx)) { x.wxhb = wx; changed = true; }
    mark("xc:wxhb");
    ImGui::SameLine(); ImGui::TextColored(kDim, "L2 L2:"); ImGui::SameLine(); x_set_side_combo("wxl", &x.wx_set[0], &x.wx_side[0], s, &changed);
    ImGui::SameLine(); ImGui::TextColored(kDim, "  R2 R2:"); ImGui::SameLine(); x_set_side_combo("wxr", &x.wx_set[1], &x.wx_side[1], s, &changed);
    ImGui::EndDisabled();
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Double-tap time"); ImGui::SameLine(col); ImGui::SetNextItemWidth(200 * s);
    int dt = x.wxhb_ms; if (ImGui::SliderInt("##xdt", &dt, 200, 600, "%d ms")) x.wxhb_ms = (uint16_t)dt;
    if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;
    ImGui::SameLine(); ImGui::TextColored(kDim, "With WXHB on, a single tap waits this long before L2 / R2 does its own thing.");
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Expanded hold"); ImGui::SameLine(col);
    ImGui::BeginDisabled(x.mode == PCX_TOGGLE);
    bool ex = x.expanded != 0; if (ImGui::Checkbox("##xexp", &ex)) { x.expanded = ex; changed = true; }
    mark("xc:expanded");
    ImGui::SameLine(); ImGui::TextColored(kDim, "L2 > R2:"); ImGui::SameLine(); x_set_side_combo("elr", &x.exp_set[0], &x.exp_side[0], s, &changed);
    ImGui::SameLine(); ImGui::TextColored(kDim, "  R2 > L2:"); ImGui::SameLine(); x_set_side_combo("erl", &x.exp_set[1], &x.exp_side[1], s, &changed);
    ImGui::EndDisabled();
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Tap R1 alone = next set"); ImGui::SameLine(col);
    bool r1 = x.r1_cycle != 0; if (ImGui::Checkbox("##xr1", &r1)) { x.r1_cycle = r1; changed = true; }
    mark("xc:r1");
    ImGui::SameLine(); ImGui::TextColored(kDim, "Off by default (R1 alone is still R1 for the game either way).");
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Skip empty sets"); ImGui::SameLine(col);
    bool se = x.skip_empty != 0; if (ImGui::Checkbox("##xse", &se)) { x.skip_empty = se; changed = true; }
    ImGui::SameLine(); ImGui::TextColored(kDim, "Next / previous set jumps over sets with nothing on them.");
    if (changed && saved) saved(pc_hotbar_set_config(&U.cfg) ? "Cross Hotbar changed. Saved." : "Could not save hotbars.ini");
}
/* HUD > Hotbar Display: the Cross Hotbar's look */
void x_display_options(float s, void (*saved)(const char*)) {
    PcxConfig& x = U.cfg.x;
    bool changed = false;
    const float col = std::max(230 * s, ImGui::CalcTextSize("Show Cross Hotbar while held outside combat").x + 16 * s);   /* WKC local (hotbar HB2) */
    ImGui::TextColored(kGold, "Cross Hotbar");
    if (pc_hotbar_style() != 1) { ImGui::SameLine(); ImGui::TextColored(kWarn, "(off: Key Bind & Controls > Control Type)"); }
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Shown"); ImGui::SameLine(col);
    if (ImGui::RadioButton("Always##xal", x.always != 0)) { x.always = 1; changed = true; }
    mark("xd:always");
    ImGui::SameLine(); if (ImGui::RadioButton("Only while L2 / R2 is held##xho", x.always == 0)) { x.always = 0; changed = true; }
    mark("xd:hold");
    struct Opt { const char* label; uint8_t* v; const char* help; };
    const Opt opts[] = {
        {"Show names##x", &x.names, "The command's name under each slot."},
        {"Button guide##x", &x.guide, "The controller button on each slot."},
        {"Show Cross Hotbar while held outside combat##x", &x.show_held, "With \"In combat only\": holding L2 / R2 in the field shows that side\n"
                                                                         "(a combat slot on a targeted enemy starts the fight and uses it)."},   /* WKC local (hotbar HB2) */
        {"Sides apart##x", &x.separate, "The left and right sides placed and sized on their own (Move / resize > Split sides)."},
    };
    for (const Opt& o : opts) {
        ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "%.*s", (int)(std::strchr(o.label, '#') - o.label), o.label); ImGui::SameLine(col);
        bool on = *o.v != 0; char id[48]; std::snprintf(id, sizeof id, "##xd%s", o.label);
        if (ImGui::Checkbox(id, &on)) { *o.v = on; changed = true; }
        ImGui::SameLine(); ImGui::TextColored(kDim, "%s", o.help);
    }
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Size"); ImGui::SameLine(col); ImGui::SetNextItemWidth(260 * s);
    int sc = x.scale; if (ImGui::SliderInt("##xdscale", &sc, 50, 200, "%d %%")) x.scale = (uint8_t)sc;
    if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Opacity, side held"); ImGui::SameLine(col); ImGui::SetNextItemWidth(260 * s);
    int oa = x.op_active; if (ImGui::SliderInt("##xdopa", &oa, 20, 100, "%d %%")) x.op_active = (uint8_t)oa;
    if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Opacity, other"); ImGui::SameLine(col); ImGui::SetNextItemWidth(260 * s);
    int oi = x.op_inactive; if (ImGui::SliderInt("##xdopi", &oi, 0, 100, "%d %%")) x.op_inactive = (uint8_t)oi;
    if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;
    ImGui::SameLine(); ImGui::TextColored(kDim, "The other side, and both when nothing is held.");
    ImGui::BeginDisabled(pc_hotbar_style() != 1);   /* WKC local (hotbar HB4) */
    if (ImGui::Button("Move / resize##x")) wkc_hud_ui_arrange(1, 0);
    mark("xd:arrange");
    ImGui::SameLine();
    if (ImGui::Button("Edit slots##x")) wkc_hotbar_ui_edit(1);
    mark("xd:edit");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Reset position##x")) { x.x = x.y = x.lx = x.ly = x.rx = x.ry = -1; x.separate = 0; x.lscale = x.rscale = 0; changed = true; }
    mark("xd:reset");
    ImGui::SameLine(); ImGui::TextColored(kDim, "Move / resize: drag it anywhere, its corners or the wheel to size it; split the two sides there.");
    if (changed && saved) saved(pc_hotbar_set_config(&U.cfg) ? "Cross Hotbar display changed. Saved." : "Could not save hotbars.ini");
}
}   // namespace

/* ===================================================================== WKC local (slot labels): THE EDIT COMMANDS BADGES
 * Combat Setup > Edit Commands: a small badge in the bottom-right corner of every command slot's icon says where that slot
 * lands on the PC bars (pc_hotbar.c pch_slot_label: Keyboard Hotbar = its key, Cross Hotbar = the side + the button glyph,
 * the set first when not set 1), "+n" in the icon's top-right corner when more bar slots fire it. Original control type:
 * nothing is drawn (the screen looks exactly as before). The screen's rows, their lines and the icon boxes come from the
 * game every frame (hotbar_hooks.cpp cmd_screen_tick), so the badges follow the edits, the line scrolling and the
 * "Access command sets" preview live; the bars / keys / control type are read every frame too. Drawn on the background
 * list: under any overlay window, never on the skill names (they start right of the icon). */
namespace {
std::string g_lbl_last;   /* HOTBAR_LOG: the labels last printed */
void lbl_badge(ImDrawList* dl, float x1, float y1, float max_w, float k, const char* txt, int glyph, float a, float* rect_out = nullptr) {
    float fs = 11.5f * k;   /* game px: 23 px on a 4K screen, 17 px at 1080p */
    const float padx = 2.0f * k, pady = 0.4f * k;
    auto width = [&](float f) {
        const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(f, FLT_MAX, 0, txt);
        const float gw = glyph >= 0 ? f * 0.95f : 0.0f, gap = glyph >= 0 && txt[0] ? f * 0.15f : 0.0f;
        return ts.x + gap + gw + 2 * padx;
    };
    float w = width(fs);
    if (w > max_w) { fs *= std::fmax(0.7f, max_w / w); w = width(fs); }   /* long keys ("Shift+5") get a smaller font */
    const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0, txt);
    const float gw = glyph >= 0 ? fs * 0.95f : 0.0f;
    const float h = std::fmax(ts.y, gw) + 2 * pady;
    const ImVec2 b0(x1 - w, y1 - h), b1(x1, y1);
    if (rect_out) { rect_out[0] = b0.x; rect_out[1] = b0.y; rect_out[2] = b1.x; rect_out[3] = b1.y; }   /* WKC local (assign buttons) */
    if (!dl) return;   /* WKC local (assign buttons): measure only */
    const int A = (int)(255 * a);
    dl->AddRectFilled(b0, b1, IM_COL32(22, 17, 10, (int)(215 * a)), 2.2f * k);
    dl->AddRect(b0, b1, IM_COL32(236, 200, 120, (int)(230 * a)), 2.2f * k, 0, std::fmax(1.0f, 0.7f * k));
    dl->AddText(nullptr, fs, ImVec2(b0.x + padx, b0.y + (h - ts.y) * 0.5f), IM_COL32(246, 238, 222, A), txt);
    if (glyph >= 0) pad_glyph(dl, ImVec2(b1.x - padx - gw * 0.5f, (b0.y + b1.y) * 0.5f), gw * 0.5f, glyph, (ImU32)A);
}
void lbl_more(ImDrawList* dl, float x1, float y0, float k, int more, float a) {
    char t[8]; std::snprintf(t, sizeof t, "+%d", more);
    const float fs = 9.0f * k, padx = 1.4f * k;
    const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0, t);
    const ImVec2 b0(x1 - ts.x - 2 * padx, y0), b1(x1, y0 + ts.y);
    dl->AddRectFilled(b0, b1, IM_COL32(22, 17, 10, (int)(200 * a)), 2.0f * k);
    dl->AddText(nullptr, fs, ImVec2(b0.x + padx, b0.y), IM_COL32(255, 209, 102, (int)(255 * a)), t);
}
}   // namespace
extern "C" int wkc_slot_labels_wanted(void) { return pc_hotbar_cmdscreen_up() && pc_hotbar_active(); }
/* ===================================================================== WKC local (assign buttons): CHOOSE THE BUTTON / KEY
 * Request: "I want to be able to edit what each bar is correlated to ... choose what button that is on the controller and/or
 * choose what button on my keyboard are used for every ability." On Edit Commands (a hotbar control type only):
 *   - open the prompt for a command slot: click its badge (or the faint "+" that shows on a slot that is on no bar while the
 *     mouse is over its icon), or press L3 on the highlighted command slot ("Choose a command slot"; L3 does nothing on this
 *     screen in the game: CMenu_MainMenu_FcPallet vf21 / _List vf21 test only the menu bits of Triangle, L2, R2, R3, L1, R1,
 *     Select -- FUN_00045320 maps L3 to menu bit 0x100, which neither reads). A hint sits in the game's help bar.
 *   - Cross Hotbar: hold L2 or R2 (as bound) and press a D-pad / face button; L1 / R1 (as bound) change the set, or click a
 *     button of the set shown. Keyboard Hotbar: press the key (Shift / Ctrl / Alt combinations; the Key Bind & Controls rules:
 *     a mouse button cannot be a hotbar key). Triangle: this line back to its first-use buttons. Circle / Escape: cancel.
 *   - what happens is pc_hotbar.c's pcx_assign / pch_assign_key (swap with whatever the button / key fired, unit tested); the
 *     character's own bars (hotbars.ini profile) and, for a key no bar slot has, the shared slot keys are written at once, so
 *     the badges, the bars, the cross editor and Key Bind & Controls show it the next frame. */
namespace {
struct AsHit { float r[4], icon[4]; int line, slot; bool plus; };
struct AsUi {
    bool open = false; int mode = 0;          /* 1 Cross Hotbar, 2 Keyboard Hotbar */
    uint32_t char_id = 0; int line = 0, slot = 0; std::string name;
    PcxCapture xc{}; PcbCapture kc{}; uint16_t pad_prev = 0;
    std::string msg; double msg_until = 0;    /* inside the prompt */
    std::string notice; double notice_until = 0;
    uint16_t l3_prev = 0xFFFF;                /* L3 edge (0xFFFF: not read yet -> a held L3 is not a press) */
    bool ui_hover = false;
    int seq = 0; std::string last, state_said;
    AsHit hit[PCH_LINES * PCH_LINE_SLOTS]; int hits = 0; int hover = -1;
};
AsUi AS;
std::string as_plain(const std::string& s) {   /* glyph markers -> words (logs, the state file) */
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\x01' && i + 1 < s.size()) { o += pci_pad_name(s[i + 1] - 'A'); i++; }
        else if (s[i] == '\n') o += " | ";
        else o += s[i];
    }
    return o;
}
std::string as_glyph(int button) { std::string g = "\x01"; g += (char)('A' + button); return g; }
/* text with inline controller glyphs (\x01 + 'A' + button) */
void as_rich(const std::string& s, ImU32 col) {
    const float fs = ImGui::GetFontSize();
    bool first = true; std::string seg;
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    auto flush = [&]() { if (seg.empty()) return; if (!first) ImGui::SameLine(0, 0); ImGui::TextUnformatted(seg.c_str()); first = false; seg.clear(); };
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\x01' && i + 1 < s.size()) {
            flush(); if (!first) ImGui::SameLine(0, 0);
            ImGui::Dummy(ImVec2(fs * 1.1f, fs));
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            pad_glyph(ImGui::GetWindowDrawList(), ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), fs * 0.42f, s[i + 1] - 'A', 255);
            first = false; i++; continue;
        }
        if (s[i] == '\n') { flush(); first = true; continue; }
        seg += s[i];
    }
    flush();
    ImGui::PopStyleColor();
}
std::string as_xpos(const PchConfig& c, int set, int side, int xslot) {
    const int arm = c.x.pad[side ? PCX_B_ARM_R : PCX_B_ARM_L];
    std::string s = set ? "Set " + std::to_string(set + 1) + " " : "";
    s += arm < 16 ? pci_pad_name(arm) : (side ? "R2" : "L2");
    return s + " " + as_glyph(pcx_slot_button(xslot));
}
std::string as_key(uint16_t key) { char b[48] = ""; pci_code_name(key, b, sizeof b); return b[0] ? b : "-"; }
std::string as_kpos(const PchConfig& c, int bar, int slot) {
    const uint16_t k = c.key[bar][slot];
    if (k & 0xFF) return as_key(k);
    return "bar " + std::to_string(bar + 1) + " slot " + std::to_string(slot + 1) + " (no key)";
}
std::string as_line_name(const PchCmdScreen& cs, int l, int s) {
    if (l >= 0 && l < PCH_LINES && s >= 0 && s < PCH_LINE_SLOTS && cs.name[l][s][0]) return clean(cs.name[l][s]);
    if (l < 3) return "Empty slot (line " + std::to_string(l + 1) + " slot " + std::to_string(s + 1) + ")";
    return std::string("Line S slot ") + std::to_string(s + 1);
}
std::string as_action_name(const PchCmdScreen& cs, const PchAction& a) {
    switch (a.kind) {
    case PCH_NONE: return "";
    case PCH_PALETTE: return as_line_name(cs, a.line, a.slot);
    case PCH_SYSTEM: return pch_sys_label((int)a.id, 1);
    default: {
        const PchSlotInfo* i = U.have_cat ? pch_catalog_find(&U.cat, a.kind == PCH_COMBO, a.id) : nullptr;
        if (i) return skill_name(i);
        return a.kind == PCH_COMBO ? "a combo" : "a skill";
    }
    }
}
uint16_t as_game_buttons(const PciConfig& pc, bool with_keys) {
    PciPadState p; pc_input_raw_pad(&p);
    uint16_t b = pci_pad_identity(&pc) ? p.buttons : pci_pad_remap(&pc, p.buttons);
    if (with_keys) { PciKeys k; pc_input_keys_now(&k); b |= (uint16_t)(pci_actions_down(&pc, &k) & 0xFFFFu); }
    return b;
}
uint32_t as_xkeys(const PchConfig& c) {
    PciKeys k; pc_input_keys_now(&k); uint32_t m = 0;
    for (int b = 0; b < PCX_BINDS; b++) if (c.x.key[b] && pch_code_active((const PchKeys*)&k, c.x.key[b])) m |= PCX_IN_KEY(b);
    return m;
}
void as_keys_now(uint8_t keys[256]) {   /* as Key Bind & Controls: keyboard + mouse buttons */
    PciKeys k; pc_input_keys_now(&k); std::memcpy(keys, k.down, 256);
    static const int vk_of[5] = { PCI_VK_LBUTTON, PCI_VK_RBUTTON, PCI_VK_MBUTTON, PCI_VK_XBUTTON1, PCI_VK_XBUTTON2 };
    for (int b = 0; b < 5; b++) keys[vk_of[b]] = ImGui::IsMouseDown(b) ? 1 : 0;
}
void as_say(const std::string& s) {
    AS.notice = s; AS.notice_until = now_ms() + 6000.0; AS.last = as_plain(s); AS.seq++;
    std::printf("[assign] %s\n", AS.last.c_str()); std::fflush(stdout);
}
void as_close() { AS.open = false; pcb_capture_cancel(&AS.kc); AS.xc.active = 0; AS.msg.clear(); }
void as_open(const PchCmdScreen& cs, const PchConfig& cfg, int mode, int line, int slot) {
    AS.open = true; AS.mode = mode; AS.char_id = cs.char_id; AS.line = line; AS.slot = slot;
    AS.name = as_line_name(cs, line, slot); AS.msg.clear();
    PciConfig pc; pc_input_get_config(&pc);
    int set = 0;
    PchLayout kb; PcxLayout x; pc_hotbar_get_profile(cs.char_id, &kb, &x);
    PchSlotLabel L; if (mode == 1 && pch_slot_label(1, &cfg, &kb, &x, 0, cs.live, line, slot, &L)) set = L.set;
    pcx_capture_begin(&AS.xc, set, as_game_buttons(pc, true), as_xkeys(cfg));
    uint8_t keys[256]; as_keys_now(keys);
    AS.pad_prev = as_game_buttons(pc, false);
    PcbInput in = { keys, AS.pad_prev, 0 };
    pcb_capture_begin(&AS.kc, 0, PCB_COL_KEY1, &in, now_ms());
    std::printf("[assign] prompt open: %s, line %d slot %d (%s), character 0x%08X\n", mode == 1 ? "Cross Hotbar" : "Keyboard Hotbar", line + 1, slot + 1,
                AS.name.c_str(), cs.char_id);
    std::fflush(stdout);
}
void as_apply_cross(const PchCmdScreen& cs, const PchConfig& cfg, int set, int side, int xslot) {
    PcxLayout x; pc_hotbar_get_profile(AS.char_id, nullptr, &x);
    PchAssign r; pcx_assign(&x, 0, cs.live, AS.line, AS.slot, set, side, xslot, &r);
    const std::string me = AS.name, at = as_xpos(cfg, set, side, xslot);
    if (r.result == PCH_AS_SAME) { as_say(me + " is already on " + at + "."); return; }
    if (r.result == PCH_AS_FAIL) { as_say("Not changed."); return; }
    if (!pc_hotbar_set_profile(AS.char_id, nullptr, &x)) { as_say("Could not save hotbars.ini - not changed."); return; }
    std::string s = me + ": " + at + ".";
    const std::string other = as_action_name(cs, r.other);
    if (r.result == PCH_AS_SWAPPED) s += other.empty() ? "\n" + as_xpos(cfg, r.oset, r.oside, r.oxslot) + " is empty now."
                                                       : "\n" + other + " moved to " + as_xpos(cfg, r.oset, r.oside, r.oxslot) + ".";
    else if (!other.empty()) s += "\n" + other + " is no longer on the Cross Hotbar (put it back in the cross hotbar editor).";
    as_say(s);
}
void as_apply_key(const PchCmdScreen& cs, uint16_t key) {
    PchConfig c; pc_hotbar_get_config(&c);
    PchLayout kb; pc_hotbar_get_profile(AS.char_id, &kb, nullptr);
    PchAssign r; pch_assign_key(&c, &kb, 0, cs.live, AS.line, AS.slot, key, &r);
    const std::string me = AS.name, k = as_key(key);
    std::string also;
    {   /* the Key Bind & Controls rule: a key used by the bars is not also given to the game (outside menus) */
        PciConfig pc; pc_input_get_config(&pc);
        for (int a = 0; a < PCI_ACTION_COUNT && also.empty(); a++)
            for (int b = 0; b < PCI_BINDS; b++) if (pc.bind[a][b] == key) { also = "\n(" + k + " is also " + pci_action_label(a) + " in Key Binds; outside menus the bar takes it.)"; break; }
    }
    bool ok = true;
    switch (r.result) {
    case PCH_AS_SAME: as_say(me + " is already on " + k + "."); return;
    case PCH_AS_NO_ROOM: AS.msg = "No empty bar slot for " + me + ". Clear one in Edit hotbars first."; AS.msg_until = now_ms() + 6000.0; return;
    case PCH_AS_FAIL: as_say("Not changed."); return;
    case PCH_AS_SWAPPED: case PCH_AS_PLACED: ok = pc_hotbar_set_profile(AS.char_id, &kb, nullptr) != 0; break;
    case PCH_AS_KEY_SET: ok = pc_hotbar_set_config(&c) != 0; break;
    case PCH_AS_NEW_SLOT: ok = pc_hotbar_set_profile(AS.char_id, &kb, nullptr) && pc_hotbar_set_config(&c); break;
    }
    if (!ok) { as_say("Could not save hotbars.ini - not changed."); return; }
    std::string s = me + ": " + k + ".";
    const std::string other = as_action_name(cs, r.other);
    if (r.result == PCH_AS_SWAPPED) s += other.empty() ? "" : "\n" + other + " moved to " + as_kpos(c, r.obar, r.oslot) + ".";
    else if (r.result == PCH_AS_PLACED && !other.empty()) s += "\n" + other + " is no longer on your bars.";
    else if (r.result == PCH_AS_KEY_SET) s += "\n(bar " + std::to_string(r.bar + 1) + " slot " + std::to_string(r.slot + 1) + ")" +
        ((r.freed_key & 0xFF) ? " " + as_key(r.freed_key) + " now fires nothing." : "") + " Keys are shared by all characters.";
    else if (r.result == PCH_AS_NEW_SLOT) s += "\n(on bar " + std::to_string(r.bar + 1) + " slot " + std::to_string(r.slot + 1) + ")" +
        (c.bar[r.bar].shown ? "" : " - that bar is hidden; its keys still work (HUD > Hotbar Display shows it).");
    as_say(s + also);
}
void as_reset(const PchCmdScreen& cs, const PchConfig& cfg) {
    if (AS.line > 2) return;
    if (AS.mode == 1) {
        PcxLayout x; pc_hotbar_get_profile(AS.char_id, nullptr, &x);
        pcx_reset_line(&x, 0, AS.line);
        int set = 0, side = 0; pcx_default_side(AS.line, &set, &side);
        if (!pc_hotbar_set_profile(AS.char_id, nullptr, &x)) { as_say("Could not save hotbars.ini - not changed."); return; }
        as_say("Line " + std::to_string(AS.line + 1) + " is back on " + as_xpos(cfg, set, side, 0) + " .. " + as_glyph(pcx_slot_button(6)) +
               " (" + as_glyph(PCI_SQUARE) + ": " + as_action_name(cs, x.a[0][set][side][7]) + ").");
    } else {
        PchConfig c; pc_hotbar_get_config(&c);
        PchLayout kb; pc_hotbar_get_profile(AS.char_id, &kb, nullptr);
        pch_reset_line(&c, &kb, 0, AS.line);
        if (!pc_hotbar_set_profile(AS.char_id, &kb, nullptr) || !pc_hotbar_set_config(&c)) { as_say("Could not save hotbars.ini - not changed."); return; }
        as_say("Line " + std::to_string(AS.line + 1) + " is back on bar " + std::to_string(AS.line + 1) + " slots 1-7, keys " +
               as_key(c.key[AS.line][0]) + " .. " + as_key(c.key[AS.line][6]) + ". Keys are shared by all characters.");
    }
}
bool lbl_fires_ui(const PchAction& a, const PchCmdScreen& cs, int line, int slot) {   /* pc_hotbar.c lbl_fires, on the live lines */
    if (a.kind == PCH_PALETTE) return a.line == line && a.slot == slot;
    if (a.kind != PCH_SKILL && a.kind != PCH_COMBO) return false;
    const bool combo = a.kind == PCH_COMBO; const PchCmdEntry& e = cs.live[line][slot];
    if (!e.filled || (e.combo != 0) != combo || e.id != a.id) return false;
    for (int l = 0; l < PCH_LINES; l++) for (int k = 0; k < PCH_LINE_SLOTS; k++) {
        const PchCmdEntry& o = cs.live[l][k];
        if (o.filled && (o.combo != 0) == combo && o.id == a.id) return l == line && k == slot;
    }
    return false;
}
/* the prompt (game style: dark panel, gold edge, the help line at the bottom) */
void as_prompt(const PchCmdScreen& cs, const PchConfig& cfg, float s) {
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * 0.52f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::fmin(ds.x * 0.9f, 760.0f * s), 0), ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.086f, 0.067f, 0.04f, 0.95f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.925f, 0.784f, 0.47f, 0.9f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2.0f * s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22 * s, 16 * s));
    ImGui::SetNextWindowFocus();
    ImGui::Begin("##wkc_assign", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoNav);
    AS.ui_hover = false;
    const bool cross = AS.mode == 1;
    ImGui::TextColored(kGold, "%s", cross ? "Choose its Cross Hotbar button" : "Choose its key");
    ImGui::Spacing();
    const bool empty_slot = !cs.name[AS.line][AS.slot][0];
    ImGui::SetWindowFontScale(1.25f); ImGui::TextUnformatted(empty_slot ? "Empty slot" : AS.name.c_str()); ImGui::SetWindowFontScale(1.0f);
    ImGui::SameLine(); ImGui::TextColored(kDim, "(line %d, slot %d)", AS.line + 1, AS.slot + 1);
    PchLayout kb; PcxLayout x; pc_hotbar_get_profile(AS.char_id, &kb, &x);
    PchSlotLabel L; std::string now = "not on any bar";
    if (pch_slot_label(AS.mode, &cfg, &kb, &x, 0, cs.live, AS.line, AS.slot, &L))
        now = L.kind == PCH_LBL_CROSS ? as_xpos(cfg, L.set, L.side, L.xslot) : as_kpos(cfg, L.bar, L.slot);
    as_rich("Now: " + now, IM_COL32(230, 222, 205, 255));
    ImGui::Separator(); ImGui::Spacing();
    if (cross) {
        const int armL = cfg.x.pad[PCX_B_ARM_L], armR = cfg.x.pad[PCX_B_ARM_R], nx = cfg.x.pad[PCX_B_NEXT], pv = cfg.x.pad[PCX_B_PREV];
        ImGui::Text("Hold %s or %s, then press a D-pad or face button.", armL < 16 ? pci_pad_name(armL) : "L2", armR < 16 ? pci_pad_name(armR) : "R2");
        ImGui::PushStyleColor(ImGuiCol_Text, kDim);
        ImGui::TextWrapped("%s / %s: set.  Or click a button below.  Whatever that button fired takes this slot's old button.",
                           pv < 16 ? pci_pad_name(pv) : "-", nx < 16 ? pci_pad_name(nx) : "-");
        ImGui::PopStyleColor();
        ImGui::Spacing();
        if (ImGui::ArrowButton("##setl", ImGuiDir_Left)) AS.xc.set = (AS.xc.set + PCX_SETS - 1) % PCX_SETS;
        AS.ui_hover |= ImGui::IsItemHovered();
        ImGui::SameLine(); ImGui::TextColored(kGold, "Set %d", AS.xc.set + 1); ImGui::SameLine();
        if (ImGui::ArrowButton("##setr", ImGuiDir_Right)) AS.xc.set = (AS.xc.set + 1) % PCX_SETS;
        AS.ui_hover |= ImGui::IsItemHovered();
        const float bw = (ImGui::GetContentRegionAvail().x - 7 * ImGui::GetStyle().ItemSpacing.x - 70 * s) / 8.0f;
        for (int d = 0; d < PCX_SIDES; d++) {
            const int arm = d ? armR : armL;
            ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "%s", arm < 16 ? pci_pad_name(arm) : (d ? "R2" : "L2"));
            ImGui::SameLine(70 * s);
            for (int k = 0; k < PCX_SLOTS; k++) {
                if (k) ImGui::SameLine();
                const PchAction& a = x.a[0][AS.xc.set][d][k];
                std::string nm = as_action_name(cs, a); if (nm.size() > 9) nm = nm.substr(0, 8) + ".";
                const bool mine = lbl_fires_ui(a, cs, AS.line, AS.slot);
                char id[64]; std::snprintf(id, sizeof id, "\n%s##x%d%d", nm.c_str(), d, k);
                if (mine) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.42f, 0.16f, 0.9f));
                const bool hit = ImGui::Button(id, ImVec2(bw, ImGui::GetFontSize() * 2.6f));
                if (mine) ImGui::PopStyleColor();
                AS.ui_hover |= ImGui::IsItemHovered();
                const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
                pad_glyph(ImGui::GetWindowDrawList(), ImVec2((mn.x + mx.x) * 0.5f, mn.y + ImGui::GetFontSize() * 0.75f), ImGui::GetFontSize() * 0.42f, pcx_slot_button(k), 255);
                { char mk[24]; std::snprintf(mk, sizeof mk, "as:x:%d:%d", d, k); mark(mk); }
                if (hit) { as_apply_cross(cs, cfg, AS.xc.set, d, k); as_close(); }
            }
        }
    } else {
        ImGui::TextUnformatted("Press the key for it.");
        ImGui::PushStyleColor(ImGuiCol_Text, kDim);
        ImGui::TextWrapped("Hold Shift / Ctrl / Alt first for a combination. A key another bar slot has: the two swap. "
                           "A key no bar slot has (say Q): this bar slot gets it (keys are shared by all characters).");
        ImGui::PopStyleColor();
    }
    if (!AS.msg.empty() && now_ms() < AS.msg_until) { ImGui::Spacing(); ImGui::TextColored(kWarn, "%s", AS.msg.c_str()); }
    ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
    /* the help line, as the game's: glyph + word */
    char rl[48]; std::snprintf(rl, sizeof rl, "Reset line %d to default", AS.line + 1);
    ImGui::BeginDisabled(AS.line > 2);
    if (ImGui::Button(rl)) { as_reset(cs, cfg); as_close(); }
    ImGui::EndDisabled();
    AS.ui_hover |= ImGui::IsItemHovered(); mark("as:reset");
    ImGui::SameLine(); if (ImGui::Button("Cancel")) { as_say("Not changed."); as_close(); }
    AS.ui_hover |= ImGui::IsItemHovered(); mark("as:cancel");
    ImGui::SameLine(0, 24 * s);
    as_rich(as_glyph(PCI_TRIANGLE) + " Reset line   " + as_glyph(PCI_CIRCLE) + std::string(cross ? " / Esc Cancel" : " / Esc Cancel"), IM_COL32(200, 196, 186, 255));
    ImGui::End();
    ImGui::PopStyleVar(2); ImGui::PopStyleColor(2);
}
void as_feed(const PchCmdScreen& cs, const PchConfig& cfg) {
    if (!AS.open) return;
    PciConfig pc; pc_input_get_config(&pc);
    if (AS.mode == 1) {
        int side = -1, xslot = -1;
        const int r = pcx_capture_feed(&AS.xc, &cfg.x, as_game_buttons(pc, true), as_xkeys(cfg), &side, &xslot);
        PciKeys k; pc_input_keys_now(&k);
        static bool esc_prev = true; const bool esc = k.down[0x1B] != 0; const bool esc_fresh = esc && !esc_prev; esc_prev = esc;
        if (r == PCX_CAP_PICK) { as_apply_cross(cs, cfg, AS.xc.set, side, xslot); as_close(); }
        else if (r == PCX_CAP_CANCEL || esc_fresh) { as_say("Not changed."); as_close(); }
        else if (r == PCX_CAP_RESET) { as_reset(cs, cfg); as_close(); }
        if (!AS.open) esc_prev = true;
        return;
    }
    /* keyboard: Key Bind & Controls' capture (pc_bindings.c); the controller's Circle cancels, Triangle resets the line */
    const uint16_t pad = as_game_buttons(pc, false), fresh = (uint16_t)(pad & ~AS.pad_prev); AS.pad_prev = pad;
    if (fresh & (1u << PCI_TRIANGLE)) { as_reset(cs, cfg); as_close(); return; }
    uint8_t keys[256]; as_keys_now(keys);
    PcbInput in = { keys, pad, AS.ui_hover ? 1 : 0 };
    uint16_t v = 0;
    const int r = pcb_capture_feed(&AS.kc, &in, now_ms(), &v);
    auto restart = [&]() { uint8_t k2[256]; as_keys_now(k2); PcbInput i2 = { k2, pad, 0 }; pcb_capture_begin(&AS.kc, 0, PCB_COL_KEY1, &i2, now_ms()); };
    if (r == PCB_CAP_CANCEL) { as_say("Not changed."); as_close(); }
    else if (r == PCB_CAP_TIMEOUT) restart();
    else if (r == PCB_CAP_BOUND) {
        if ((v & 0xFF) == 0x1B) { as_say("Not changed."); as_close(); }
        else if ((v & 0xFF) <= 6) { AS.msg = "A mouse button cannot be a hotbar key (as in Key Bind & Controls). Press a key."; AS.msg_until = now_ms() + 5000.0; restart(); }
        else { AS.msg.clear(); as_apply_key(cs, v); if (AS.msg.empty() || now_ms() >= AS.msg_until) as_close(); else restart(); }
    }
}
void as_notice(float s) {
    if (AS.notice.empty() || now_ms() >= AS.notice_until) return;
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    const float a = (float)std::fmin(1.0, (AS.notice_until - now_ms()) / 600.0);
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * 0.80f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(0.92f * a);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, a);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.086f, 0.067f, 0.04f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.925f, 0.784f, 0.47f, 0.9f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2.0f * s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * s, 12 * s));
    if (ImGui::Begin("##wkc_assign_notice", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove))
        as_rich(AS.notice, IM_COL32(246, 238, 222, 255));
    ImGui::End();
    ImGui::PopStyleVar(3); ImGui::PopStyleColor(2);
}
void as_state(const PchCmdScreen* cs) {
    char t[480];
    std::snprintf(t, sizeof t, "as_up=%d\nas_open=%d\nas_mode=%d\nas_line=%d\nas_slot=%d\nas_set=%d\nas_focus=%d\nas_cur=%d,%d\nas_seq=%d\nas_last=%s\n",
                  cs ? 1 : 0, AS.open ? 1 : 0, AS.open ? AS.mode : 0, AS.line + 1, AS.slot + 1, AS.xc.set + 1, cs ? cs->focus : -1,
                  cs ? cs->cur_line + 1 : 0, cs ? cs->cur_slot + 1 : 0, AS.seq, AS.last.substr(0, 200).c_str());
    if (AS.state_said != t) { AS.state_said = t; pc_hotbar_assign_state_set(t); }
}
}   // namespace
extern "C" int wkc_slot_labels_frame(const RsxOverlayFrame* f) {
    if (!pc_hotbar_cmdscreen_up()) { if (AS.open) as_close(); AS.l3_prev = 0xFFFF; as_state(nullptr); return 0; }
    const int style = pc_hotbar_style();
    if (style != 1 && style != 2) { if (AS.open) as_close(); as_state(nullptr); return 0; }   /* Original: nothing at all */
    if (f->open) { if (AS.open) as_close(); return 0; }   /* a settings window is up over the menu */
    static PchCmdScreen cs; if (!pc_hotbar_cmdscreen(&cs)) return 0;
    static PchConfig cfg; pc_hotbar_get_config(&cfg);
    static PchLayout kb; static PcxLayout xl; pc_hotbar_get_profile(cs.char_id, &kb, &xl);
    if (AS.open && (AS.char_id != cs.char_id || AS.mode != style)) as_close();   /* the character / control type changed under it */
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    const float kx = ds.x / 1280.0f, ky = ds.y / 720.0f;
    const float m = phd_menu_scale() > 0 ? phd_menu_scale() / 100.0f : 1.0f;   /* full-screen menus' UI scale (P6), about the centre */
    const float k = ky * m;
    auto X = [&](float gx) { return (640.0f + (gx - 640.0f) * m) * kx; };
    auto Y = [&](float gy) { return (360.0f + (gy - 360.0f) * m) * ky; };
    const bool log = pc_hotbar_log() != 0;
    const ImVec2 mp = ImGui::GetIO().MousePos;
    std::string sig;
    AS.hits = 0;
    for (int r = 0; r < cs.rows; r++) {
        const PchCmdRow& R = cs.row[r];
        if (!R.used) continue;
        const PchCmdEntry (*lines)[PCH_LINE_SLOTS] = R.preview ? cs.setl : cs.live;
        if (log) { char h[48]; std::snprintf(h, sizeof h, "%s%sline %d%s:", sig.empty() ? "" : " | ", R.preview ? "set preview " : "", R.line + 1, R.top && !R.preview ? " (top)" : ""); sig += h; }
        for (int s = 0; s < PCH_LINE_SLOTS; s++) {
            if (!R.shown[s]) continue;
            const float* ib = R.icon[s];
            const float iw = (ib[2] - ib[0]) * m * kx;
            const float a = std::fmin(1.0f, R.alpha) * (R.top ? 1.0f : 0.82f) * (R.e[s].filled ? 1.0f : 0.6f);
            const bool live = !R.preview && R.alpha > 0.5f && AS.hits < (int)(sizeof AS.hit / sizeof AS.hit[0]);
            PchSlotLabel L;
            if (!pch_slot_label(style, &cfg, &kb, &xl, 0, lines, R.line, s, &L)) {
                if (log) sig += " -";
                /* WKC local (assign buttons): a filled live slot on no bar: a faint "+" while the mouse is over its icon */
                if (live && R.e[s].filled) {
                    AsHit& H = AS.hit[AS.hits]; float rc[4];
                    lbl_badge(nullptr, X(ib[2]) - 0.5f * k, Y(ib[3]) - 0.8f * k, iw + 8.0f * k, k, "+", -1, a, rc);
                    const float ic[4] = {X(ib[0]), Y(ib[1]), X(ib[2]), Y(ib[3])};
                    std::memcpy(H.r, rc, sizeof rc); std::memcpy(H.icon, ic, sizeof ic); H.line = R.line; H.slot = s; H.plus = true; AS.hits++;
                    const bool over = mp.x >= ic[0] && mp.y >= ic[1] && mp.x < ic[2] && mp.y < ic[3];
                    if ((over || (AS.open && AS.line == R.line && AS.slot == s)) && a > 0.02f)
                        lbl_badge(dl, X(ib[2]) - 0.5f * k, Y(ib[3]) - 0.8f * k, iw + 8.0f * k, k, "+", -1, a * 0.7f);
                }
                continue;
            }
            char txt[40]; int glyph = -1; pch_slot_label_text(&L, &cfg, txt, sizeof txt, &glyph);
            if (log) { sig += ' '; sig += txt; if (glyph >= 0) { sig += '['; sig += pci_pad_name(glyph); sig += ']'; } if (L.count > 1) { char c[8]; std::snprintf(c, sizeof c, "+%d", L.count - 1); sig += c; } }
            /* faded with the menu; the lines under the cursor's line are drawn dimmer by the game, so are their badges; a
               bar slot that fires an EMPTY command slot (P<line>.<slot>) shows where a skill put there will land, fainter */
            if (a <= 0.02f) continue;
            float rc[4];
            lbl_badge(dl, X(ib[2]) - 0.5f * k, Y(ib[3]) - 0.8f * k, iw + 8.0f * k, k, txt, glyph, a, rc);
            if (L.count > 1) lbl_more(dl, X(ib[2]) - 0.5f * k, Y(ib[1]) + 0.6f * k, k, L.count - 1, a);
            if (live) {   /* WKC local (assign buttons): the badge is clickable */
                AsHit& H = AS.hit[AS.hits];
                const float ic[4] = {X(ib[0]), Y(ib[1]), X(ib[2]), Y(ib[3])};
                std::memcpy(H.r, rc, sizeof rc); std::memcpy(H.icon, ic, sizeof ic); H.line = R.line; H.slot = s; H.plus = false; AS.hits++;
            }
        }
    }
    if (log && sig != g_lbl_last) {
        g_lbl_last = sig;
        std::printf("[labels] %s, character 0x%08X: %s\n", style == 1 ? "Cross Hotbar" : "Keyboard Hotbar", cs.char_id, sig.c_str());
        std::fflush(stdout);
    }
    /* WKC local (assign buttons): hover / click / L3, the prompt, the notice, the hint in the game's help bar */
    int flags = RSX_OVL_INTERACTIVE;
    AS.hover = -1;
    if (!AS.open) {
        for (int i = 0; i < AS.hits; i++) {
            const float* r = AS.hit[i].r; const float g = 3.0f * k;
            if (mp.x >= r[0] - g && mp.y >= r[1] - g && mp.x < r[2] + g && mp.y < r[3] + g) { AS.hover = i; break; }
        }
        if (AS.hover >= 0) {
            const float* r = AS.hit[AS.hover].r;
            dl->AddRect(ImVec2(r[0] - 1.5f * k, r[1] - 1.5f * k), ImVec2(r[2] + 1.5f * k, r[3] + 1.5f * k), IM_COL32(255, 230, 150, 255), 2.5f * k, 0, std::fmax(1.5f, 1.2f * k));
            flags |= RSX_OVL_WANT_MOUSE;
            if (ImGui::IsMouseClicked(0)) as_open(cs, cfg, style, AS.hit[AS.hover].line, AS.hit[AS.hover].slot);
        }
        PciConfig pc; pc_input_get_config(&pc);
        const uint16_t b = as_game_buttons(pc, true), l3 = (uint16_t)(1u << PCI_L3);
        if (AS.l3_prev != 0xFFFF && (b & l3) && !(AS.l3_prev & l3) && cs.focus == 1 && !cs.moving && cs.cur_line >= 0 && cs.cur_line < 3)
            as_open(cs, cfg, style, cs.cur_line, cs.cur_slot);
        AS.l3_prev = b;
        /* the hint: in the game's help bar, right of the game's own words (only with a hotbar control type).
         * WKC local (hint fix): only while the command slots have the focus -- where L3 works and the game's help bar is short;
         * on the skill list the game's words ("... Access command sets") reach the right edge and the hint covered them */
        if (cs.focus == 1 && !cs.moving) {
            const char* t = style == 1 ? "Choose button  (or click a badge)" : "Choose key  (or click a badge)";
            const float fs = 13.0f * k;
            const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0, t);
            const float cy = Y(654.0f), x1 = X(1250.0f), bx = fs * 1.7f;
            const ImVec2 p0(x1 - ts.x - bx - 6.0f * k, cy - fs * 0.62f);
            dl->AddRectFilled(p0, ImVec2(p0.x + bx, cy + fs * 0.62f), IM_COL32(70, 70, 76, 235), fs * 0.6f);
            dl->AddRect(p0, ImVec2(p0.x + bx, cy + fs * 0.62f), IM_COL32(210, 210, 215, 235), fs * 0.6f, 0, std::fmax(1.0f, 0.8f * k));
            const ImVec2 l3s = ImGui::GetFont()->CalcTextSizeA(fs * 0.8f, FLT_MAX, 0, "L3");
            dl->AddText(nullptr, fs * 0.8f, ImVec2(p0.x + (bx - l3s.x) * 0.5f, cy - l3s.y * 0.5f), IM_COL32(245, 245, 245, 255), "L3");
            dl->AddText(nullptr, fs, ImVec2(x1 - ts.x + 1, cy - ts.y * 0.5f + 1), IM_COL32(0, 0, 0, 200), t);
            dl->AddText(nullptr, fs, ImVec2(x1 - ts.x, cy - ts.y * 0.5f), IM_COL32(240, 236, 226, 255), t);
        }
    } else {
        for (int i = 0; i < AS.hits; i++)   /* the slot being assigned: a gold frame on its icon */
            if (AS.hit[i].line == AS.line && AS.hit[i].slot == AS.slot) {
                const float* r = AS.hit[i].icon;
                dl->AddRect(ImVec2(r[0] - 2 * k, r[1] - 2 * k), ImVec2(r[2] + 2 * k, r[3] + 2 * k), IM_COL32(255, 215, 110, 255), 3.0f * k, 0, 2.2f * k);
            }
        as_prompt(cs, cfg, f->scale);
        as_feed(cs, cfg);
        flags |= RSX_OVL_WANT_MOUSE | RSX_OVL_WANT_KEYS | RSX_OVL_WANT_PAD;
        AS.l3_prev = 0xFFFF;
    }
    as_notice(f->scale);
    as_state(&cs);
    return flags;
}

/* ===================================================================== called by overlay_ui.cpp */
extern "C" int wkc_hotbar_ui_frame(const RsxOverlayFrame* f) {
    if (!pc_hotbar_active()) { if (U.editing) enter_edit(false); return 0; }
    static bool started = false;
    if (!started) { started = true; hb_assets_start(nullptr, nullptr); }
    reload(false);
    U.fresh = pc_hotbar_state(&U.st) != 0;
    if (!g_cd_init) { pch_cd_reset(&CD); g_cd_init = true; }   /* WKC local (hotbar HB3): the cooldown follows the game's gauge */
    pch_cd_sample(&CD, U.st.char_id, U.fresh && U.st.battle, U.st.gauge, U.st.t_ms, U.st.used_bar, U.st.used_slot, U.st.used_t);
    if (pc_hotbar_log()) {   /* WKC local (hotbar HB3): HOTBAR_LOG -- the first number shown vs the real wait (the check) */
        static int was = 0; static double t0 = 0, pred = -1, pred_t = 0; static int ob0 = -1, os0 = -1;
        const double tn = U.st.t_ms;
        if (CD.run && !was) { t0 = tn; pred = -1; ob0 = CD.owner_bar; os0 = CD.owner_slot;
            std::printf("[hotbar] cooldown start: gauge %.3f, owner bar %d slot %d\n", CD.g, ob0, os0); }
        if (CD.run && pred < 0) { const double r = pch_cd_remaining_ms(&CD, tn);
            if (r > 0) { pred = r; pred_t = tn; std::printf("[hotbar] cooldown first number %.0f ms at +%.0f ms (rate %.3f per s, %s)\n", r, tn - t0,
                                                            pch_cd_rate(&CD) * 1000.0, CD.rate_live > 0 ? "live" : "this character's last refill"); } }
        if (!CD.run && was) std::printf("[hotbar] cooldown end after %.0f ms (gauge %.3f): the first number said %.0f ms at +%.0f -> off by %+.0f ms; ready flash %s\n",
                                        tn - t0, CD.g, pred, pred_t - t0, pred >= 0 ? (tn - pred_t) - pred : 0.0,
                                        CD.ready_bar == ob0 && CD.ready_slot == os0 && ob0 >= 0 && pch_cd_flash(&CD, ob0, os0, pc_hotbar_now_ms()) > 0 ? "on the used slot" : "none");
        std::fflush(stdout);
        was = CD.run;
    }
    static uint32_t last_char = 0xFFFFFFFFu; static double asked = 0;
    if (U.fresh && U.st.char_id != last_char) { last_char = U.st.char_id; U.have_cat = false; pc_hotbar_want_catalog(); asked = now_ms(); }
    if (U.editing || !U.have_cat) {
        PchCatalog c; const int h = pc_hotbar_catalog(&c);
        if (h && (U.editing || c.seq != U.cat.seq || !U.have_cat)) { U.cat = c; U.have_cat = true; }
    }
    if (!U.have_cat && U.fresh && now_ms() - asked > 2000.0) { pc_hotbar_want_catalog(); asked = now_ms(); }
    ensure_atlas();
    if (U.want_edit) { U.want_edit = false; enter_edit(true); }
    { const bool ext = pc_hotbar_editing() != 0; if (ext != U.editing && !U.want_close) enter_edit(ext); }   /* HOTBAR_FILE "edit 0|1" */
    if (U.want_close) { U.want_close = false; enter_edit(false); }
    if (U.st.last_seq != U.last_seen_seq) U.last_seen_seq = U.st.last_seq;
    if (pc_hotbar_cross_active()) {   /* WKC local (hotbar P5): the Cross Hotbar */
        int flags = x_frame(f);
        if (U.editing && !wkc_hud_ui_editing()) {   /* WKC local (hotbar HB4): not while the arrange mode is up */
            editor_panel(f);
            drag_tick();
            flags |= RSX_OVL_WANT_MOUSE | RSX_OVL_WANT_KEYS | RSX_OVL_WANT_PAD;
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) enter_edit(false);
        }
        return flags;
    }
    if (f->open && !U.editing) return 0;   /* a settings window is up: no bars under it */
    /* WKC local (hotbar HB2): pch_kb_visible (combat only by default; editor, F3); P6: + menu background */
    const PchVisIn in = vis_in(U.fresh, U.st, U.editing, 0, 0);
    const int vis = pch_kb_visible(&U.cfg, &in);
    const float fade = fade_tick(&F.kb, vis != PCH_VIS_HIDDEN, U.editing || in.hud_editing);
    g_fading.store(vis == PCH_VIS_HIDDEN && fade > 0.0f ? 1 : 0);
    if (fade <= 0.0f) return 0;
    const uint64_t wt0 = wt_begin();   /* WKC local (hotbar P5): WT_HOTBAR span */
    int flags = draw_bars(f, fade, vis != PCH_VIS_HIDDEN);
    wt_end(WT_HOTBAR, 4, 0, wt0);
    if (U.editing && !wkc_hud_ui_editing()) {   /* WKC local (hotbar HB4): not while the arrange mode is up */
        editor_panel(f);
        drag_tick();
        flags |= RSX_OVL_WANT_MOUSE | RSX_OVL_WANT_KEYS | RSX_OVL_WANT_PAD;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) enter_edit(false);
    }
    return flags;
}
extern "C" int wkc_hotbar_ui_wanted(void) {
    if (!pc_hotbar_active()) return 0;
    if (U.editing) return 1;
    if (pc_hotbar_cross_active()) return x_wanted() ? 1 : 0;   /* WKC local (hotbar P5) */
    PchState s; const int fresh = pc_hotbar_state(&s);
    PchConfig c; pc_hotbar_get_config(&c);
    const PchVisIn in = vis_in(fresh, s, false, 0, 0);   /* WKC local (hotbar HB2) */
    return pch_kb_visible(&c, &in) != PCH_VIS_HIDDEN || g_fading.load() != 0;
}
extern "C" void wkc_hotbar_ui_edit(int on) { if (on) U.want_edit = true; else U.want_close = true; }
extern "C" int wkc_hotbar_ui_editing(void) { return U.editing; }

/* Key Bind & Controls > Control Type */
extern "C" void wkc_hotbar_ui_control_type(float s, void (*saved)(const char*)) {
    PciConfig c; pc_input_get_config(&c);
    pc_hotbar_get_config(&U.cfg);
    ImGui::Spacing();
    ImGui::TextColored(kGold, "Control type"); ImGui::SameLine(0, 18 * s); ImGui::TextColored(kDim, "Switches at once.");
    ImGui::Spacing();
    int t = c.hotbar_style;
    if (ImGui::RadioButton("Original", t == 0)) { c.hotbar_style = 0; pc_input_set_config(&c); if (saved) saved("Control type: Original. Saved."); }
    mark("ct:original");
    ImGui::SameLine(0, 18 * s); ImGui::TextColored(kDim, "The game's own command bar (D-pad + Cross, as on the PS3).");
    if (ImGui::RadioButton("Cross Hotbar", t == 1)) { c.hotbar_style = 1; pc_input_set_config(&c); if (saved) saved("Control type: Cross Hotbar. Saved."); }   /* WKC local (hotbar P5) */
    mark("ct:cross");
    ImGui::SameLine(0, 18 * s); ImGui::TextColored(kDim, "Controller bars: hold L2 or R2, then the D-pad / face buttons (FFXIV style).");
    if (ImGui::RadioButton("Keyboard Hotbar", t == 2)) { c.hotbar_style = 2; pc_input_set_config(&c); if (saved) saved("Control type: Keyboard Hotbar. Saved."); }
    mark("ct:keyboard");
    ImGui::SameLine(0, 18 * s); ImGui::TextColored(kDim, "MMO-style bars: keys 1-0 - = (Shift / Ctrl / Alt for bars 2-4), click to use.");
    ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
    ImGui::BeginDisabled(t == 0);
    if (ImGui::Button(t == 1 ? "Edit cross hotbar" : "Edit hotbars")) { wkc_hotbar_ui_edit(1); }
    mark("ct:edit");
    ImGui::SameLine(); ImGui::TextColored(kDim, "Closes this window, pauses the game and opens the bar editor (slots; \"Move / resize bars\" at its top).");
    struct Opt { const char* label; uint8_t* v; const char* help; };
    const Opt opts[] = {
        {"Any learned skill", &U.cfg.staging, "Put skills and combos that are NOT on your command lines on the bars too (used through one spare slot\n"
                                               "for a moment, put back at once; the save is never changed). Off = only your command lines."},
        {"Combos too", &U.cfg.staging_combos, "Saved combos that are not on your command lines too (kept in the spare slot while the combo runs).\n"
                                               "Off by default: not yet proven by a save test."},
        {"Pause while editing", &U.cfg.pause_edit, "The game's own pause while you edit the bars."},
        {"Engage outside battle", &U.cfg.engage, "Outside battle, a combat slot with an enemy targeted starts the fight (Cross) and uses it."},
    };
    for (const Opt& o : opts) {
        ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "%s", o.label); ImGui::SameLine(230 * s);
        bool on = *o.v != 0; char id[48]; std::snprintf(id, sizeof id, "##%s", o.label);
        if (ImGui::Checkbox(id, &on)) { *o.v = on; if (!pc_hotbar_set_config(&U.cfg)) { if (saved) saved("Could not save hotbars.ini"); } else if (saved) saved("Saved."); }
        { char nm[48]; std::snprintf(nm, sizeof nm, "ct:%s", o.label); mark(nm); }
        ImGui::SameLine(); ImGui::TextColored(kDim, "%s", o.help);
    }
    ImGui::EndDisabled();
    if (t == 1) x_control_options(s, saved);   /* WKC local (hotbar P5) */
    ImGui::Spacing();
    ImGui::TextColored(kDim, "The original command bar is hidden while the Cross Hotbar or the Keyboard Hotbar is on (the AC gauge stays);");
    ImGui::TextColored(kDim, "so is the Command Circle unless HUD > Hotbar Display says otherwise. Cooldowns show on the slots.");   /* WKC local (hotbar HB3) */
    ImGui::TextColored(kDim, t == 1 ? "Cross Hotbar buttons: Key Binds tab, group Cross Hotbar. How it looks: HUD > Hotbar Display."
                                    : "Slot keys: Key Binds tab, group Hotbars. How the bars look: HUD > Hotbar Display.");
}
/* HUD > Hotbar Display */
extern "C" void wkc_hotbar_ui_display_tab(float s, void (*saved)(const char*)) {
    pc_hotbar_get_config(&U.cfg);
    bool changed = false;
    ImGui::Spacing();
    {   /* WKC local (hotbar HB2): Request: "hide the Combat UI when not engaging in combat" -- both control types */
        ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Show hotbars"); ImGui::SameLine(230 * s);
        for (int m = PCH_SHOW_COMBAT; m <= PCH_SHOW_ALWAYS; m++) {
            if (m != PCH_SHOW_COMBAT) ImGui::SameLine();
            char id[40]; std::snprintf(id, sizeof id, "%s##hdshow%d", pch_show_label(m), m);
            if (ImGui::RadioButton(id, U.cfg.show == m)) {
                U.cfg.show = (uint8_t)m;
                if (saved) saved(pc_hotbar_set_config(&U.cfg) ? "Show hotbars changed. Saved." : "Could not save hotbars.ini");
            }
            char nm[24]; std::snprintf(nm, sizeof nm, "hd:show:%d", m); mark(nm);
        }
        ImGui::SameLine(); ImGui::TextColored(kDim, U.cfg.show == PCH_SHOW_COMBAT ? "Shown when a fight starts, gone when it ends (keys and buttons work either way)."
                                                                                : "Also shown in the field.");
        /* WKC local (hotbar HB3): Request: "just give the action on the Bar or the Crossbar a cool down of how ever long the cool down is" */
        ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Cooldown numbers"); ImGui::SameLine(230 * s);
        for (int m = 0; m < PCH_CDN_COUNT; m++) {
            if (m) ImGui::SameLine();
            char id[40]; std::snprintf(id, sizeof id, "%s##hdcd%d", pch_cdn_label(m), m);
            if (ImGui::RadioButton(id, U.cfg.cd_numbers == m)) {
                U.cfg.cd_numbers = (uint8_t)m;
                if (saved) saved(pc_hotbar_set_config(&U.cfg) ? "Cooldown numbers changed. Saved." : "Could not save hotbars.ini");
            }
            char nm[24]; std::snprintf(nm, sizeof nm, "hd:cd:%d", m); mark(nm);
        }
        ImGui::SameLine(); ImGui::TextColored(kDim, U.cfg.cd_numbers == PCH_CDN_USED ? "Seconds until you can act again, on the slot you used."
                                                  : U.cfg.cd_numbers == PCH_CDN_ALL ? "Seconds until you can act again, on every combat slot."
                                                  : "No numbers (the sweep still shows it).");
        /* WKC local (hotbar HB3): Request: "get rid of the Circle action that says sting thats only for the OG battle system" */
        ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Hide Command Circle with hotbars"); ImGui::SameLine(230 * s);
        for (int m = 1; m >= 0; m--) {
            if (m == 0) ImGui::SameLine();
            char id[24]; std::snprintf(id, sizeof id, "%s##hdcirc%d", m ? "On" : "Off", m);
            if (ImGui::RadioButton(id, (U.cfg.hide_circle != 0) == (m != 0))) {
                U.cfg.hide_circle = (uint8_t)m;
                if (saved) saved(pc_hotbar_set_config(&U.cfg) ? "Command Circle setting changed. Saved." : "Could not save hotbars.ini");
            }
            char nm[24]; std::snprintf(nm, sizeof nm, "hd:circle:%d", m); mark(nm);
        }
        ImGui::SameLine(); ImGui::TextColored(kDim, U.cfg.hide_circle ? "The game's circle around the command name is not drawn while a hotbar is your control type."
                                                                     : "The game's circle is drawn as in the original (the Original control type always draws it).");
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
    }
    x_display_options(s, saved);   /* WKC local (hotbar P5): the Cross Hotbar's look first */
    pc_hotbar_get_config(&U.cfg);
    ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
    ImGui::TextColored(kGold, "Keyboard Hotbar");
    if (pc_hotbar_style() != 2) ImGui::TextColored(kWarn, "The Keyboard Hotbar is off (Key Bind & Controls > Control Type). These options apply when it is on.");
    struct Opt { const char* label; uint8_t* v; const char* help; };
    const Opt opts[] = {
        {"Show names", &U.cfg.show_names, "The command's name under each slot."},
        {"Button guide", &U.cfg.key_guide, "The slot's key in its corner."},
        {"Tooltips", &U.cfg.tooltips, "Name, description, AC / MP and the game's reason when it cannot be used, on hover."},
    };
    for (const Opt& o : opts) {
        ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "%s", o.label); ImGui::SameLine(230 * s);
        bool on = *o.v != 0; char id[48]; std::snprintf(id, sizeof id, "##hd%s", o.label);
        if (ImGui::Checkbox(id, &on)) { *o.v = on; changed = true; }
        { char nm[48]; std::snprintf(nm, sizeof nm, "hd:%s", o.label); mark(nm); }
        ImGui::SameLine(); ImGui::TextColored(kDim, "%s", o.help);
    }
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Size"); ImGui::SameLine(230 * s); ImGui::SetNextItemWidth(260 * s);
    int sc = U.cfg.scale; if (ImGui::SliderInt("##hdscale", &sc, 50, 200, "%d %%")) U.cfg.scale = (uint8_t)sc;
    if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Opacity"); ImGui::SameLine(230 * s); ImGui::SetNextItemWidth(260 * s);
    int op = U.cfg.opacity; if (ImGui::SliderInt("##hdop", &op, 20, 100, "%d %%")) U.cfg.opacity = (uint8_t)op;
    if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(kGold, "Bars shown"); ImGui::SameLine(230 * s);
    for (int b = 0; b < PCH_BARS; b++) {
        if (b) ImGui::SameLine();
        bool on = U.cfg.bar[b].shown != 0; char id[16]; std::snprintf(id, sizeof id, "%d##bs%d", b + 1, b);
        if (ImGui::Checkbox(id, &on)) { U.cfg.bar[b].shown = on; changed = true; }
    }
    ImGui::Spacing();
    ImGui::BeginDisabled(pc_hotbar_style() != 2);   /* WKC local (hotbar HB4) */
    if (ImGui::Button("Move / resize bars")) wkc_hud_ui_arrange(1, 0);
    mark("hd:arrange");
    ImGui::SameLine();
    if (ImGui::Button("Edit slots")) wkc_hotbar_ui_edit(1);
    mark("hd:edit");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Reset positions")) { for (int b = 0; b < PCH_BARS; b++) U.cfg.bar[b].x = U.cfg.bar[b].y = -1; changed = true; }
    mark("hd:reset");
    ImGui::SameLine(); ImGui::TextColored(kDim, "Move / resize: drag a bar anywhere, its corners or the wheel to size it.");
    if (changed && saved) saved(pc_hotbar_set_config(&U.cfg) ? "Hotbar display changed. Saved." : "Could not save hotbars.ini");
}

/* ===================================================================== WKC local (hotbar P6): the HUD editor's view of the bars
 * The HUD layout editor (hud_ui.cpp) shows the hotbars as elements too: the Cross Hotbar (or its two sides when they are
 * placed apart) and every shown keyboard bar. Rects in window pixels; moving / sizing writes hotbars.ini (the bars' own
 * position and size), so the hotbar editor and the HUD editor always agree.
 * WKC local (hotbar HB4): THE ARRANGE MODE's view of the bars. hud_ui.cpp is the one arrange mode (F3, the pencil's
 * "Move / resize bars", HUD > Hotbar Display); it asks for a bar's box at any size, places a bar EXACTLY (box top-left +
 * size in whole percents; no more 100 ms buffered moves and 4 % size steps), sets opacity / lock / shape, splits and
 * joins the Cross Hotbar's sides. While it is open the bars use a working copy of the config (no reload from the
 * engine), published + saved at the end of each operation (commit), so a drag is smooth and writes hotbars.ini once. */
struct WkcHudHost { int id; char label[48]; float r[4]; int shown; };
struct WkcHostProps { int kind; int pct, lo, hi; int op, op_lo, op_hi; int op2; int locked; int cols; int split; };
namespace {
int16_t to10k(float v, float full) { const int q = (int)std::lround(v / full * 10000.0f); return (int16_t)std::max(0, std::min(9999, q)); }
/* the Cross box (pair: both sides; side: one) at a size, relative to its centre (window pixels) */
void x_rel_box(int id, int pct, float out[4]) {
    PcxConfig c = U.cfg.x;
    if (id == 100) {
        c.scale = (uint8_t)pct; c.separate = 0; c.x = c.y = 0;
        XGeo g = x_geo_c(c, false);
        float a[4], b[4]; x_side_rect(g, g.side[0], 1.0f, a); x_side_rect(g, g.side[1], 1.0f, b);
        out[0] = std::min(a[0], b[0]) - g.pair.x; out[1] = std::min(a[1], b[1]) - g.pair.y;
        out[2] = std::max(a[2], b[2]) - g.pair.x; out[3] = std::max(a[3], b[3]) - g.pair.y;
    } else {
        XGeo g = x_geo_c(c, false);
        x_side_rect(g, ImVec2(0, 0), pct / (float)(c.scale ? c.scale : 100), out);
    }
}
int cross_id_ok(int id) { return id >= 100 && id <= 102; }
int kb_id_ok(int id) { return id >= 110 && id < 110 + PCH_BARS; }
}   // namespace
extern "C" int wkc_hotbar_ui_hud_items(const RsxOverlayFrame* f, WkcHudHost* out, int max) {
    reload(true);
    const int style = pc_hotbar_style();
    int n = 0;
    if (style == 1) {
        const XGeo g = x_geo(f);
        const PcxConfig& c = U.cfg.x;
        if (c.separate) {
            for (int s = 0; s < 2 && n < max; s++) {
                WkcHudHost& h = out[n++]; h.id = 101 + s; std::snprintf(h.label, sizeof h.label, s ? "Cross Hotbar - right" : "Cross Hotbar - left");
                x_side_rect(g, g.side[s], g.k[s], h.r); h.shown = c.always != 0;
            }
        } else if (n < max) {
            WkcHudHost& h = out[n++]; h.id = 100; std::snprintf(h.label, sizeof h.label, "Cross Hotbar");
            float a[4], b[4]; x_side_rect(g, g.side[0], g.k[0], a); x_side_rect(g, g.side[1], g.k[1], b);
            h.r[0] = std::min(a[0], b[0]); h.r[1] = std::min(a[1], b[1]); h.r[2] = std::max(a[2], b[2]); h.r[3] = std::max(a[3], b[3]); h.shown = c.always != 0;
        }
    } else if (style == 2) {
        for (int b = 0; b < PCH_BARS && n < max; b++) {
            if (!U.cfg.bar[b].shown && b > 0) continue;
            ImVec2 pos, size; bar_pos(f, b, &pos, &size);
            WkcHudHost& h = out[n++]; h.id = 110 + b; std::snprintf(h.label, sizeof h.label, "Hotbar %d", b + 1);
            h.r[0] = pos.x; h.r[1] = pos.y; h.r[2] = pos.x + size.x; h.r[3] = pos.y + size.y; h.shown = U.cfg.bar[b].shown != 0;
        }
    }
    return n;
}
extern "C" int wkc_hotbar_ui_hud_props(int id, WkcHostProps* p) {
    std::memset(p, 0, sizeof *p);
    p->lo = 50; p->hi = 200; p->op2 = -1; p->locked = -1; p->split = -1; p->cols = 0;
    if (kb_id_ok(id)) {
        const PchBar& b = U.cfg.bar[id - 110];
        p->kind = 1; p->pct = b.scale; p->op = b.opacity; p->op_lo = 20; p->op_hi = 100; p->locked = b.locked; p->cols = pch_cols_valid(b.cols) ? b.cols : 12;
        return 1;
    }
    if (cross_id_ok(id)) {
        const PcxConfig& c = U.cfg.x;
        p->kind = id == 100 ? 2 : 3; p->pct = id == 100 ? c.scale : x_side_pct(c, id - 101);
        p->op = c.op_active; p->op_lo = 20; p->op_hi = 100; p->op2 = c.op_inactive; p->split = c.separate;
        return 1;
    }
    return 0;
}
/* the bar's box size (window pixels) at a size in percent (keyboard: and a shape; cols <= 0 = its own) */
extern "C" void wkc_hotbar_ui_hud_size(int id, int pct, int cols, float* w, float* h) {
    *w = *h = 0;
    if (kb_id_ok(id)) { const PchBar& b = U.cfg.bar[id - 110]; const ImVec2 z = kb_size(b, pct, cols > 0 ? cols : b.cols); *w = z.x; *h = z.y; }
    else if (cross_id_ok(id)) { float r[4]; x_rel_box(id, pct, r); *w = r[2] - r[0]; *h = r[3] - r[1]; }
}
/* place a bar: its box's top-left at (x0, y0) window pixels, at size pct (and shape cols for a keyboard bar; <= 0 = keep).
 * Only the working copy; wkc_hotbar_ui_hud_commit() publishes + saves. */
extern "C" void wkc_hotbar_ui_hud_place(int id, float x0, float y0, int pct, int cols) {
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    pct = std::max(50, std::min(200, pct));
    if (kb_id_ok(id)) {
        PchBar& b = U.cfg.bar[id - 110];
        b.scale = (uint8_t)pct; if (cols > 0 && pch_cols_valid(cols)) b.cols = (uint8_t)cols;
        b.x = to10k(x0, ds.x); b.y = to10k(y0, ds.y);
    } else if (cross_id_ok(id)) {
        PcxConfig& c = U.cfg.x;
        float r[4]; x_rel_box(id, pct, r);
        const float cx = x0 - r[0], cy = y0 - r[1];
        if (id == 100) { c.scale = (uint8_t)pct; c.x = to10k(cx, ds.x); c.y = to10k(cy, ds.y); }
        else if (id == 101) { c.lscale = (uint8_t)pct; c.lx = to10k(cx, ds.x); c.ly = to10k(cy, ds.y); }
        else { c.rscale = (uint8_t)pct; c.rx = to10k(cx, ds.x); c.ry = to10k(cy, ds.y); }
    }
}
/* what: 1 opacity (Cross: the held side), 2 opacity of the other side (Cross), 3 lock (keyboard), 4 shown */
extern "C" void wkc_hotbar_ui_hud_set(int id, int what, int v) {
    if (kb_id_ok(id)) {
        PchBar& b = U.cfg.bar[id - 110];
        if (what == 1) b.opacity = (uint8_t)std::max(20, std::min(100, v));
        else if (what == 3) b.locked = v ? 1 : 0;
        else if (what == 4) b.shown = v ? 1 : 0;
    } else if (cross_id_ok(id)) {
        PcxConfig& c = U.cfg.x;
        if (what == 1) c.op_active = (uint8_t)std::max(20, std::min(100, v));
        else if (what == 2) c.op_inactive = (uint8_t)std::max(0, std::min(100, v));
        else if (what == 4) c.always = v ? 1 : 0;
    }
}
/* the Cross Hotbar's sides: split = each side placed and sized on its own, where it is now; join = one pair again,
 * centred between the two sides, at the sides' mean size */
extern "C" void wkc_hotbar_ui_hud_split(const RsxOverlayFrame* f, int on) {
    PcxConfig& c = U.cfg.x;
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    const XGeo g = x_geo(f);
    if (on && !c.separate) {
        c.separate = 1;
        c.lx = to10k(g.side[0].x, ds.x); c.ly = to10k(g.side[0].y, ds.y); c.rx = to10k(g.side[1].x, ds.x); c.ry = to10k(g.side[1].y, ds.y);
        c.lscale = c.rscale = c.scale;
    } else if (!on && c.separate) {
        const int pct = (int)std::lround((x_side_pct(c, 0) + x_side_pct(c, 1)) * 0.5);
        c.separate = 0; c.scale = (uint8_t)std::max(50, std::min(200, pct)); c.lscale = c.rscale = 0;
        c.x = to10k((g.side[0].x + g.side[1].x) * 0.5f, ds.x); c.y = to10k((g.side[0].y + g.side[1].y) * 0.5f, ds.y);
        c.lx = c.ly = c.rx = c.ry = -1;
    }
}
extern "C" void wkc_hotbar_ui_hud_live(int on) {
    if (on && !g_live) { pc_hotbar_get_config(&U.cfg); U.cfg_t = now_ms(); }
    g_live = on != 0;
    if (!on) reload(true);
}
extern "C" int wkc_hotbar_ui_hud_commit(void) { return pc_hotbar_set_config(&U.cfg) ? 1 : 0; }
/* WKC local (hotbar P6; HB4 = through the exact placement): move by (dx, dy) window pixels, scale by k */
extern "C" void wkc_hotbar_ui_hud_move(const RsxOverlayFrame* f, int id, float dx, float dy, int save) {
    WkcHostProps p; if (!wkc_hotbar_ui_hud_props(id, &p)) return;
    WkcHudHost hs[16]; const int n = wkc_hotbar_ui_hud_items(f, hs, 16);
    for (int i = 0; i < n; i++) if (hs[i].id == id) wkc_hotbar_ui_hud_place(id, hs[i].r[0] + dx, hs[i].r[1] + dy, p.pct, 0);
    if (save) wkc_hotbar_ui_hud_commit();
}
extern "C" void wkc_hotbar_ui_hud_scale(int id, float k, int save) {
    auto sc = [&](int v) { const float s = std::max(50.0f, std::min(200.0f, v * k)); return (uint8_t)std::lround(s); };
    if (id == 100) U.cfg.x.scale = sc(U.cfg.x.scale);
    else if (id == 101) U.cfg.x.lscale = sc(x_side_pct(U.cfg.x, 0));
    else if (id == 102) U.cfg.x.rscale = sc(x_side_pct(U.cfg.x, 1));
    else if (kb_id_ok(id)) U.cfg.bar[id - 110].scale = sc(U.cfg.bar[id - 110].scale);
    else return;
    if (save) wkc_hotbar_ui_hud_commit();
}
/* the eye: a keyboard bar shown / hidden; the Cross Hotbar "always shown" <-> "only while L2 / R2 is held" */
extern "C" void wkc_hotbar_ui_hud_toggle(int id) {
    if (cross_id_ok(id)) U.cfg.x.always = U.cfg.x.always ? 0 : 1;
    else if (kb_id_ok(id)) U.cfg.bar[id - 110].shown = U.cfg.bar[id - 110].shown ? 0 : 1;
    else return;
    wkc_hotbar_ui_hud_commit();
}
/* WKC local (hotbar HB4): reset = the game's default place and 100 %; the Cross pair also joins its sides again; a split
 * side goes back to its place beside the pair at the pair's size */
extern "C" void wkc_hotbar_ui_hud_reset(int id) {
    PcxConfig& c = U.cfg.x;
    if (id == 100) { c.x = c.y = c.lx = c.ly = c.rx = c.ry = -1; c.scale = 100; c.separate = 0; c.lscale = c.rscale = 0; }
    else if (id == 101) { c.lx = c.ly = -1; c.lscale = 0; }
    else if (id == 102) { c.rx = c.ry = -1; c.rscale = 0; }
    else if (kb_id_ok(id)) { PchBar& b = U.cfg.bar[id - 110]; b.x = b.y = -1; b.scale = 100; b.cols = 12; }   /* + its shape */
    else return;
    wkc_hotbar_ui_hud_commit();
}
/* undo / cancel: the bars' whole config (the working copy while arranging) */
extern "C" int wkc_hotbar_ui_hud_snapshot(void* buf, int size) {
    PchConfig c; if (g_live) c = U.cfg; else pc_hotbar_get_config(&c);
    if (size < (int)sizeof c) return 0;
    std::memcpy(buf, &c, sizeof c); return (int)sizeof c;
}
extern "C" void wkc_hotbar_ui_hud_restore(const void* buf, int size) {
    if (size != (int)sizeof(PchConfig)) return;
    std::memcpy(&U.cfg, buf, sizeof U.cfg);
    pc_hotbar_set_config(&U.cfg);
}
