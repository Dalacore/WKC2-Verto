/* WKC local (hotbar P2): the overlay's windows (drawn with Dear ImGui by rsx_vk_overlay.cpp, Vulkan only).
 *   - "Key Bind & Controls" (F1, rebindable; controller: hold Select + Start 1 s; System > Key Bind & Controls):
 *       tabs Key Binds (presets + one row per game action, grouped; Key 1 / Key 2 / Controller boxes: click or
 *       Cross, then press the new key / mouse button / controller button; conflict warnings with "Remove it
 *       there", Reset row), Mouse (look mode, sensitivity, invert), Control Type (Original; hotbars coming soon);
 *       Reset Controls. Saved to controls.ini at once (pc_input_set_config).
 *   - "HUD" (F2, rebindable; System > HUD): tabs Layout, Elements, Hotbar Display (placeholders for the HUD editor
 *       and hotbar display options of later phases) and Overlay (the FPS / frame-time readout, UI scale
 *       placeholder); saved in hud-settings.ini next to the exe.
 *   - the start-up hint ("F1: Key Bind & Controls") until the window has been opened once.
 * Tabs: click them, or L1 / R1 on the controller. The binding logic (capture, conflicts, resets, ini) is
 * pc_bindings.c, unit tested; this file only draws and feeds it. */
#include "imgui.h"
#include "rsx_vk_overlay.h"
#include "pc_bindings.h"
#include "pc_hotbar.h"   /* WKC local (hotbar P4) */
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <chrono>
#include <vector>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <cstdlib>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

/* WKC local (hotbar P4): the keyboard hotbar (hotbar_ui.cpp) */
extern "C" int wkc_hotbar_ui_frame(const RsxOverlayFrame* f);
extern "C" int wkc_hotbar_ui_wanted(void);
extern "C" int wkc_slot_labels_frame(const RsxOverlayFrame* f);   /* WKC local (slot labels): hotbar_ui.cpp; WKC local (assign buttons): + input flags */
extern "C" int wkc_slot_labels_wanted(void);
extern "C" void wkc_hotbar_ui_edit(int on);
extern "C" int wkc_hotbar_ui_editing(void);
extern "C" void wkc_hotbar_ui_control_type(float s, void (*saved)(const char*));
extern "C" void wkc_hotbar_ui_display_tab(float s, void (*saved)(const char*));
/* WKC local (hotbar P6): the HUD layout editor + the HUD window's Layout / Elements / UI scale (hud_ui.cpp) */
extern "C" int wkc_hud_ui_frame(const RsxOverlayFrame* f);
extern "C" int wkc_hud_ui_wanted(void);
extern "C" int wkc_hud_ui_editing(void);
extern "C" void wkc_hud_ui_layout_tab(float s, void (*saved)(const char*));
extern "C" void wkc_hud_ui_elements_tab(float s, void (*saved)(const char*));
extern "C" int wkc_hud_ui_scale_row(float s, int* pct);
extern "C" void phd_set_menu_scale(int pct);
namespace {
struct UiState {
    PciConfig cfg{};
    PcbCapture cap{};
    std::string note; double note_until = 0;
    bool capture_ui_hover = false;   /* the left button is over the capture box's own buttons */
    bool open_capture_popup = false;
    bool focus_first = false;   /* on opening: the controller cursor starts on the first key box (never on a Reset button) */
    int tab = 0, tab_request = -1;   /* the tab shown / one to select (L1 / R1) */
    bool close_for_edit = false;     /* WKC local (hotbar P4): "Edit hotbars" closes the window */
};
/* HUD window settings (hud-settings.ini next to the exe). */
struct HudSettings { unsigned fps_readout = 0; unsigned ui_scale = 100; };
HudSettings H;
std::string s_hud_path;
bool hud_parse(const std::string& text, HudSettings& out)
{
    HudSettings h; bool version = false;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t e = text.find('\n', pos); if (e == std::string::npos) e = text.size();
        std::string line = text.substr(pos, e - pos); pos = e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('='); if (eq == std::string::npos) return false;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        char* end = nullptr; const unsigned long n = std::strtoul(v.c_str(), &end, 10);
        if (v.empty() || *end) return false;
        if (k == "version") { if (n != 1) return false; version = true; }
        else if (k == "fps_readout") { if (n > 2) return false; h.fps_readout = (unsigned)n; }
        else if (k == "ui_scale") { if (n < 50 || n > 200) return false; h.ui_scale = (unsigned)n; }
        else return false;
    }
    if (!version) return false;
    out = h; return true;
}
std::string hud_serialize(const HudSettings& h)
{
    return "version=1\nfps_readout=" + std::to_string(h.fps_readout) + "\nui_scale=" + std::to_string(h.ui_scale) + "\n";
}
bool hud_save()
{
    if (s_hud_path.empty()) return true;
    const std::string tmp = s_hud_path + ".tmp", text = hud_serialize(H);
    { std::ofstream f(tmp, std::ios::binary | std::ios::trunc); if (!f) return false; f << text; if (!f.flush()) return false; }
#ifdef _WIN32
    return MoveFileExA(tmp.c_str(), s_hud_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
#else
    std::error_code ec; std::filesystem::rename(tmp, s_hud_path, ec); return !ec;
#endif
}
UiState U;
float s_cell_rect[PCI_ACTION_COUNT][PCB_COLS][4];
/* WKC_OVERLAY_LOG=1: "[overlay-ui] <name> x0 y0 x1 y1" (window pixels) for the last item, when it first shows
 * or moves -- the closed-loop tests click there with posted mouse messages. */
void mark(const char* name)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("WKC_OVERLAY_LOG"); on = e && *e == '1'; }
    if (!on) return;
    struct M { std::string n; int r[4]; };
    static std::vector<M> seen;
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    const int r[4] = {(int)a.x, (int)a.y, (int)b.x, (int)b.y};
    for (auto& m : seen)
        if (m.n == name) { if (!std::memcmp(m.r, r, sizeof r)) return; std::memcpy(m.r, r, sizeof r); goto print; }
    seen.push_back(M{name, {r[0], r[1], r[2], r[3]}});
print:
    std::fprintf(stderr, "[overlay-ui] %s %d %d %d %d\n", name, r[0], r[1], r[2], r[3]);
}

double now_ms()
{
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}
void say(const std::string& s) { U.note = s; U.note_until = now_ms() + 5000.0; }
/* WKC local (hotbar P4): hotbar_ui changed controls.ini / hotbars.ini: re-read our copy so we never write back an old one;
 * "edit" = the Edit hotbars button: close this window (the editor opens over the game) */
void hb_saved(const char* msg)
{
    pc_input_get_config(&U.cfg);
    if (msg && !std::strcmp(msg, "edit")) { U.close_for_edit = true; return; }
    if (msg) say(msg);
}
void save(const char* what)
{
    if (!pc_input_set_config(&U.cfg)) { say("Could not save controls.ini (is the game folder read-only?)"); return; }
    if (what && *what) say(what);
}
const char* col_name(int col) { return col == PCB_COL_KEY1 ? "Key 1" : col == PCB_COL_KEY2 ? "Key 2" : "Controller"; }

const ImVec4 kGold(1.00f, 0.82f, 0.40f, 1.0f), kWarn(1.00f, 0.62f, 0.20f, 1.0f), kDim(0.62f, 0.64f, 0.70f, 1.0f);

/* A small PlayStation-style mark for a controller button (drawn, not a font glyph). */
void pad_glyph(ImDrawList* dl, ImVec2 c, float r, int button)
{
    const ImU32 white = IM_COL32(235, 235, 235, 255);
    switch (button) {
    case PCI_CROSS: { const ImU32 col = IM_COL32(120, 170, 255, 255); const float k = r * 0.7f;
        dl->AddLine(ImVec2(c.x - k, c.y - k), ImVec2(c.x + k, c.y + k), col, r * 0.35f);
        dl->AddLine(ImVec2(c.x - k, c.y + k), ImVec2(c.x + k, c.y - k), col, r * 0.35f); break; }
    case PCI_CIRCLE: dl->AddCircle(c, r * 0.75f, IM_COL32(255, 105, 105, 255), 20, r * 0.3f); break;
    case PCI_SQUARE: dl->AddRect(ImVec2(c.x - r * 0.7f, c.y - r * 0.7f), ImVec2(c.x + r * 0.7f, c.y + r * 0.7f),
                                 IM_COL32(240, 130, 210, 255), 0, 0, r * 0.3f); break;
    case PCI_TRIANGLE: dl->AddTriangle(ImVec2(c.x, c.y - r * 0.8f), ImVec2(c.x - r * 0.8f, c.y + r * 0.6f),
                                       ImVec2(c.x + r * 0.8f, c.y + r * 0.6f), IM_COL32(90, 220, 170, 255), r * 0.3f); break;
    case PCI_UP: case PCI_DOWN: case PCI_LEFT: case PCI_RIGHT: {
        const float k = r * 0.75f;
        ImVec2 a, b, d;
        if (button == PCI_UP) { a = ImVec2(c.x, c.y - k); b = ImVec2(c.x - k, c.y + k * 0.6f); d = ImVec2(c.x + k, c.y + k * 0.6f); }
        else if (button == PCI_DOWN) { a = ImVec2(c.x, c.y + k); b = ImVec2(c.x + k, c.y - k * 0.6f); d = ImVec2(c.x - k, c.y - k * 0.6f); }
        else if (button == PCI_LEFT) { a = ImVec2(c.x - k, c.y); b = ImVec2(c.x + k * 0.6f, c.y + k); d = ImVec2(c.x + k * 0.6f, c.y - k); }
        else { a = ImVec2(c.x + k, c.y); b = ImVec2(c.x - k * 0.6f, c.y - k); d = ImVec2(c.x - k * 0.6f, c.y + k); }
        dl->AddTriangleFilled(a, b, d, white); break; }
    default: dl->AddCircleFilled(c, r * 0.35f, IM_COL32(200, 200, 200, 255)); break;
    }
}

/* One binding cell; returns true when it was activated (click / Enter / Cross). */
bool cell(int action, int col, bool capturing, bool conflict, bool* clear_request)
{
    char text[64];
    pcb_cell_text(&U.cfg, action, col, text, sizeof text);
    const bool pad_col = col == PCB_COL_PAD;
    const int pad_button = pad_col && U.cfg.pad[action] < PCI_PAD_BUTTONS ? U.cfg.pad[action] : -1;
    char label[96];
    if (capturing) std::snprintf(label, sizeof label, "%s##c%d_%d", pad_col ? "press a button..." : "press a key...", action, col);
    else std::snprintf(label, sizeof label, "%s%s%s##c%d_%d", pad_button >= 0 ? "     " : "", text, conflict ? "  !" : "", action, col);
    if (conflict) ImGui::PushStyleColor(ImGuiCol_Text, kWarn);
    if (capturing) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    if (U.focus_first && action == PCI_LS_UP && col == PCB_COL_KEY1) { ImGui::SetKeyboardFocusHere(); U.focus_first = false; }
    const bool pressed = ImGui::Button(label, ImVec2(-FLT_MIN, 0));
    {   /* where the box is (window pixels), for the host test */
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        float* r = s_cell_rect[action][col]; r[0] = mn.x; r[1] = mn.y; r[2] = mx.x; r[3] = mx.y;
        if (action == PCI_CROSS || action == PCI_SQUARE) {
            char nm[48]; std::snprintf(nm, sizeof nm, "cell:%s:%d", pci_action_key(action), col); mark(nm);
        }
    }
    if (capturing) ImGui::PopStyleColor();
    if (conflict) ImGui::PopStyleColor();
    if (pad_button >= 0 && !capturing) {
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        const float h = mx.y - mn.y;
        pad_glyph(ImGui::GetWindowDrawList(), ImVec2(mn.x + h * 0.6f, (mn.y + mx.y) * 0.5f), h * 0.28f, pad_button);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip(pad_col ? "Click (or Cross), then press the controller button for this.\nRight-click or Square: no button."
                                  : "Click (or Cross / Enter), then press the new key or mouse button.\n"
                                    "Hold Shift / Ctrl / Alt while pressing it for a combination.\nRight-click, Delete or Square: clear.");
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right) ||
        (ImGui::IsItemFocused() && (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false) || ImGui::IsKeyPressed(ImGuiKey_Delete, false))))
        *clear_request = true;
    return pressed;
}

void fps_readout(const RsxOverlayFrame* f)
{
    const float s = f->scale;
    ImGui::SetNextWindowPos(ImVec2(12 * s, (float)f->height * 0.04f + 6 * s), ImGuiCond_Always);   /* below the classic counter */
    ImGui::SetNextWindowBgAlpha(0.55f);
    const ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;
    if (ImGui::Begin("##wkc_fps", nullptr, fl)) {
        const ImVec4 col = f->fps <= 0 ? kDim : f->fps < 29.5 ? ImVec4(1.0f, 0.45f, 0.40f, 1) : f->fps < 34.0 ? kWarn : ImVec4(0.85f, 1.0f, 0.85f, 1);
        ImGui::TextColored(col, "%5.1f FPS", f->fps);
        ImGui::SameLine();
        ImGui::TextColored(kDim, "%5.1f ms", f->frame_ms);
        if (f->fps_mode == 2) {
            ImGui::TextColored(kDim, "slowest %5.1f ms", f->worst_ms);
            float v[RSX_OVL_HISTORY]; int n = f->history_count;
            for (int i = 0; i < n; i++) v[i] = f->history[(f->history_head - n + i + 2 * RSX_OVL_HISTORY) % RSX_OVL_HISTORY];
            if (n > 1) ImGui::PlotLines("##ft", v, n, 0, nullptr, 0.0f, 50.0f, ImVec2(220 * s, 44 * s));
        }
    }
    ImGui::End();
}

void key_input_now(uint8_t keys[256])
{
    PciKeys k; pc_input_keys_now(&k);
    std::memcpy(keys, k.down, 256);
    static const int vk_of[5] = { PCI_VK_LBUTTON, PCI_VK_RBUTTON, PCI_VK_MBUTTON, PCI_VK_XBUTTON1, PCI_VK_XBUTTON2 };
    for (int b = 0; b < 5; b++) keys[vk_of[b]] = ImGui::IsMouseDown(b) ? 1 : 0;
}

void start_capture(int action, int col)
{
    uint8_t keys[256]; key_input_now(keys);
    PciPadState pad; pc_input_raw_pad(&pad);
    PcbInput in = { keys, pad.buttons, 0 };
    pcb_capture_begin(&U.cap, action, col, &in, now_ms());
    U.open_capture_popup = true;
}

void feed_capture()
{
    if (!U.cap.active) return;
    uint8_t keys[256]; key_input_now(keys);
    PciPadState pad; pc_input_raw_pad(&pad);
    PcbInput in = { keys, pad.buttons, U.capture_ui_hover ? 1 : 0 };
    uint16_t v = 0;
    const int a = U.cap.action, col = U.cap.col;
    const int r = pcb_capture_feed(&U.cap, &in, now_ms(), &v);
    if (a >= 3000 && a < 3100) {   /* WKC local (hotbar P5): a Cross Hotbar button (3000 + b * 2 + 1) or key (+ 0) */
        if (r == PCB_CAP_BOUND) {
            PchConfig h; pc_hotbar_get_config(&h);
            const int b = (a - 3000) / 2, pad = (a - 3000) % 2;
            if (b >= 0 && b < PCX_BINDS) {
                std::string msg;
                if (pad) {   /* the physical button -> the game button it presses (controller remap) */
                    int g = (int)v; for (int k = 0; k < PCI_PAD_BUTTONS; k++) if (U.cfg.pad[k] == v) { g = k; break; }
                    h.x.pad[b] = (uint8_t)g;
                    msg = std::string(pcx_bind_label(b)) + " = " + pci_pad_name(g) + ". Saved.";
                } else if ((v & 0xFF) > 6) {
                    h.x.key[b] = v; char t[40]; pci_code_name(v, t, sizeof t);
                    msg = std::string(pcx_bind_label(b)) + " = " + t + ". Saved.";
                } else { say("Not changed (a mouse button cannot be a Cross Hotbar key)."); return; }
                say(pc_hotbar_set_config(&h) ? msg : std::string("Could not save hotbars.ini"));
            }
        } else if (r == PCB_CAP_CANCEL) say("Not changed.");
        else if (r == PCB_CAP_TIMEOUT) say("Not changed (nothing pressed).");
        return;
    }
    if (r == PCB_CAP_BOUND && a >= 1000) {   /* WKC local (hotbar P4): a hotbar slot key */
        PchConfig h; pc_hotbar_get_config(&h);
        const int b = (a - 1000) / PCH_SLOTS, k = (a - 1000) % PCH_SLOTS;
        if (b >= 0 && b < PCH_BARS && (v & 0xFF) > 6) {   /* keys only (mouse buttons click the bars) */
            h.key[b][k] = v;
            char t[40]; pch_key_label(v, 0, t, sizeof t);
            say(pc_hotbar_set_config(&h) ? (std::string("Bar ") + std::to_string(b + 1) + " slot " + std::to_string(k + 1) + " = " + t + ". Saved.")
                                         : std::string("Could not save hotbars.ini"));
        } else say("Not changed (a mouse button cannot be a hotbar key).");
        return;
    }
    if (r == PCB_CAP_BOUND) {
        pcb_set(&U.cfg, a, col, v);
        char t[64]; pcb_cell_text(&U.cfg, a, col == PCB_COL_KEY2 && !U.cfg.bind[a][1] ? PCB_COL_KEY1 : col, t, sizeof t);
        std::string msg = std::string(pci_action_label(a)) + " (" + col_name(col) + ") = " + t + ". Saved.";
        if (col != PCB_COL_PAD && U.cfg.bind[a][1] == 0 && col == PCB_COL_KEY2) msg = std::string(pci_action_label(a)) + " (Key 1) = " + t + ". Saved.";
        PcbCell others[4];
        const int n = pcb_conflicts(&U.cfg, a, col == PCB_COL_KEY2 && !U.cfg.bind[a][1] ? PCB_COL_KEY1 : col, others, 4);
        if (n > 0) msg += std::string("  Also used by ") + pci_action_label(others[0].action) + (n > 1 ? " and others" : "") + ".";
        save(msg.c_str());
    } else if (r == PCB_CAP_CANCEL) say("Not changed.");
    else if (r == PCB_CAP_TIMEOUT) say("Not changed (no key pressed).");
}

void keys_preset_row(float s)
{
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(kGold, "Key preset"); ImGui::SameLine(0, 14 * s);
    ImGui::TextUnformatted(pci_preset_label(pci_preset_of(&U.cfg))); ImGui::SameLine(0, 24 * s);
    if (ImGui::Button("Default PC keys")) { pcb_apply_preset(&U.cfg, PCI_PRESET_DEFAULT); save("Default PC keys set. Saved."); }
    ImGui::SameLine();
    if (ImGui::Button("Classic keys")) { pcb_apply_preset(&U.cfg, PCI_PRESET_CLASSIC); save("Classic keys set (arrows, Z/X/A/S). Saved."); }
    ImGui::SameLine();
    if (ImGui::Button("Reset keys & buttons")) { pcb_reset_all(&U.cfg); save("Every key and controller button reset. Saved."); }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("Every key back to the %s preset and every controller button back to itself.\nMouse settings are kept.",
                          pci_preset_label(U.cfg.base_preset == PCI_PRESET_CLASSIC ? PCI_PRESET_CLASSIC : PCI_PRESET_DEFAULT));
}
void mouse_tab(float s)
{
    const float label_w = 230 * s;
    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(kGold, "Mouse look"); ImGui::SameLine(label_w);
    ImGui::SetNextItemWidth(320 * s);
    const int look = U.cfg.look_mode;
    if (ImGui::BeginCombo("##look", pci_look_label(look))) {
        for (int m = 0; m < PCI_LOOK_COUNT; m++)
            if (ImGui::Selectable(pci_look_label(m), m == look)) { U.cfg.look_mode = (uint8_t)m; save("Mouse look changed. Saved."); }
        ImGui::EndCombo();
    }
    ImGui::SameLine(); ImGui::TextColored(kDim, "Hold Right Mouse = MMO style; Always = hold Alt for the cursor.");
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(kGold, "Sensitivity"); ImGui::SameLine(label_w);
    ImGui::SetNextItemWidth(320 * s);
    int sens = U.cfg.sensitivity;
    if (ImGui::SliderInt("##sens", &sens, PCI_SENS_MIN, PCI_SENS_MAX, "%d  (5 = default)")) U.cfg.sensitivity = (uint8_t)sens;
    if (ImGui::IsItemDeactivatedAfterEdit()) save("Mouse sensitivity changed. Saved.");
    ImGui::SameLine(); ImGui::TextColored(kDim, "1 slow .. 10 fast. Drag it, or Cross then Left / Right.");
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(kGold, "Invert mouse Y"); ImGui::SameLine(label_w);
    bool inv = U.cfg.invert_y != 0;
    if (ImGui::Checkbox("##inv", &inv)) { U.cfg.invert_y = inv ? 1 : 0; save("Invert mouse Y changed. Saved."); }
    ImGui::SameLine(); ImGui::TextColored(kDim, "The game's own Camera Control setting still applies on top.");
    /* WKC local (hotbar P3): clicking the game's screens and targets */
    ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
    struct Opt { const char* label; const char* id; uint8_t* v; const char* help; const char* saved; };
    const Opt opts[] = {
        {"Click menus", "##clickmenus", &U.cfg.click_menus,
         "Point at a row to highlight it, left click to choose it, right click = back, wheel = scroll.", "Click menus changed. Saved."},
        {"Click to target", "##clicktarget", &U.cfg.click_target,
         "Left click an enemy, person or object in the field or in battle to target it.", "Click to target changed. Saved."},
        {"Double-click to engage", "##dblengage", &U.cfg.dblclick_engage,
         "Outside battle: double-click an enemy = target it and press Cross (engage).", "Double-click to engage changed. Saved."},
        {"Game-style cursor", "##gamecursor", &U.cfg.game_cursor,
         "Draw a gold game-style pointer instead of the Windows arrow (Vulkan).", "Cursor style changed. Saved."},
    };
    for (const Opt& o : opts) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(kGold, "%s", o.label); ImGui::SameLine(label_w);
        bool on = *o.v != 0;
        if (ImGui::Checkbox(o.id, &on)) { *o.v = on ? 1 : 0; save(o.saved); }
        mark(o.id + 2);
        ImGui::SameLine(); ImGui::TextColored(kDim, "%s", o.help);
    }
    ImGui::TextColored(kDim, "Hold the right mouse button to turn the camera; the cursor stays free otherwise.");
}
void control_type_tab(float s)
{
    /* WKC local (hotbar P4): Original / (Cross: coming) / Keyboard Hotbar + the engine's options (hotbar_ui.cpp) */
    wkc_hotbar_ui_control_type(s, hb_saved);
}
/* L1 / R1 change tabs (when nothing else is going on); returns the flags for BeginTabItem of tab `i`. */
ImGuiTabItemFlags tab_flags(int i) { return U.tab_request == i ? ImGuiTabItemFlags_SetSelected : 0; }
void tab_keys(int count)
{
    const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    U.tab_request = -1;
    if (U.cap.active || popup || !ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) return;
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false)) U.tab_request = (U.tab + count - 1) % count;
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false)) U.tab_request = (U.tab + 1) % count;
}

/* WKC local (hotbar P4): the keyboard hotbar's slot keys (hotbars.ini): bars 1-4 open, 5-10 folded. Click a box, press
 * the key (Shift / Ctrl / Alt for a combination); right-click clears. Capture action ids >= 1000 = bar * 12 + slot. */
constexpr int kHbCap = 1000;
bool hb_key_conflict(const PchConfig& h, uint16_t code, int bar, int slot)
{
    if (!code) return false;
    for (int b = 0; b < PCH_BARS; b++) for (int k = 0; k < PCH_SLOTS; k++) if ((b != bar || k != slot) && h.key[b][k] == code) return true;
    for (int a = 0; a < PCI_ACTION_COUNT; a++) for (int c = 0; c < PCI_BINDS; c++) if (U.cfg.bind[a][c] == code) return true;
    return false;
}
void hotbar_key_rows(float s)
{
    PchConfig h; pc_hotbar_get_config(&h);
    ImGui::Spacing();
    ImGui::TextColored(kGold, "Hotbars"); ImGui::SameLine(0, 14 * s);
    ImGui::TextColored(kDim, "Keyboard Hotbar slot keys. A key used here is not also given to the game.");
    ImGui::SameLine();
    if (ImGui::Button("Reset hotbar keys")) { pch_default_keys(h.key); say(pc_hotbar_set_config(&h) ? "Hotbar keys reset. Saved." : "Could not save hotbars.ini"); }
    const float w = (ImGui::GetContentRegionAvail().x - 90 * s) / PCH_SLOTS - ImGui::GetStyle().ItemSpacing.x;
    bool more = false;
    for (int b = 0; b < PCH_BARS; b++) {
        if (b == 4) { more = ImGui::TreeNode("##morebars", "Bars 5-10"); if (!more) break; }
        ImGui::PushID(2000 + b);
        ImGui::AlignTextToFramePadding(); ImGui::Text("Bar %d", b + 1); ImGui::SameLine(80 * s);
        for (int k = 0; k < PCH_SLOTS; k++) {
            if (k) ImGui::SameLine();
            const int capid = kHbCap + b * PCH_SLOTS + k;
            const bool capturing = U.cap.active && U.cap.action == capid;
            char t[40]; pch_key_label(h.key[b][k], 0, t, sizeof t);
            const bool conflict = hb_key_conflict(h, h.key[b][k], b, k);
            char label[64]; std::snprintf(label, sizeof label, "%s%s##hk%d", capturing ? "..." : (t[0] ? t : "-"), conflict ? "!" : "", k);
            if (conflict) ImGui::PushStyleColor(ImGuiCol_Text, kWarn);
            if (ImGui::Button(label, ImVec2(w, 0)) && !U.cap.active) start_capture(capid, PCB_COL_KEY1);
            if (conflict) ImGui::PopStyleColor();
            if (b == 0 && k == 0) mark("hk:1:1");
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && !U.cap.active) {
                h.key[b][k] = 0; say(pc_hotbar_set_config(&h) ? "Hotbar key cleared. Saved." : "Could not save hotbars.ini");
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("Bar %d, slot %d. Click, then press the key (hold Shift / Ctrl / Alt first for a combination).\nRight-click: clear.%s",
                                  b + 1, k + 1, conflict ? "\n! This key is also used elsewhere." : "");
        }
        ImGui::PopID();
    }
    if (more) ImGui::TreePop();
}

/* WKC local (hotbar P5): the Cross Hotbar's own buttons (hotbars.ini): which controller button shows the left / right
 * side and changes the set while a side is shown, plus an optional keyboard key for each (keyboard players). Click a box,
 * press the button / key; right-click: no key (or, for the set buttons, no button). Capture ids 3000 + b * 2 (+1 = pad). */
void cross_key_rows(float s)
{
    PchConfig h; pc_hotbar_get_config(&h);
    ImGui::Spacing();
    ImGui::TextColored(kGold, "Cross Hotbar"); ImGui::SameLine(0, 14 * s);
    ImGui::TextColored(kDim, "Controller buttons for the sides and sets; a key as well if you like (hold it like L2 / R2).");
    ImGui::SameLine();
    if (ImGui::Button("Reset Cross Hotbar buttons")) {
        PcxConfig d; pcx_config_defaults(&d);
        std::memcpy(h.x.pad, d.pad, sizeof h.x.pad); std::memcpy(h.x.key, d.key, sizeof h.x.key);
        say(pc_hotbar_set_config(&h) ? "Cross Hotbar buttons reset. Saved." : "Could not save hotbars.ini");
    }
    if (ImGui::BeginTable("##xbinds", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch, 2.6f);
        ImGui::TableSetupColumn("Controller", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("Key", ImGuiTableColumnFlags_WidthStretch, 1.15f);
        for (int b = 0; b < PCX_BINDS; b++) {
            ImGui::PushID(3000 + b);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0); ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted(pcx_bind_label(b));
            /* controller */
            ImGui::TableSetColumnIndex(1);
            const int capp = 3000 + b * 2 + 1, capk = 3000 + b * 2;
            const bool cp = U.cap.active && U.cap.action == capp, ck = U.cap.active && U.cap.action == capk;
            const int pb = h.x.pad[b] < PCI_PAD_BUTTONS ? h.x.pad[b] : -1;
            char lab[64]; std::snprintf(lab, sizeof lab, "%s%s##xp", cp ? "press a button..." : (pb >= 0 ? "     " : ""), cp ? "" : (pb >= 0 ? pci_pad_name(pb) : "None"));
            if (ImGui::Button(lab, ImVec2(-FLT_MIN, 0)) && !U.cap.active) start_capture(capp, PCB_COL_PAD);
            { char nm[24]; std::snprintf(nm, sizeof nm, "xk:pad:%d", b); mark(nm); }
            if (pb >= 0 && !cp) { const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax(); const float hh = mx.y - mn.y;
                pad_glyph(ImGui::GetWindowDrawList(), ImVec2(mn.x + hh * 0.6f, (mn.y + mx.y) * 0.5f), hh * 0.28f, pb); }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && !U.cap.active && b >= PCX_B_NEXT) {
                h.x.pad[b] = PCI_PAD_NONE; say(pc_hotbar_set_config(&h) ? "No controller button for it now. Saved." : "Could not save hotbars.ini");
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("Click (or Cross), then press the controller button.%s", b >= PCX_B_NEXT ? "\nRight-click: no button." : "");
            /* key */
            ImGui::TableSetColumnIndex(2);
            char kt[40] = ""; pci_code_name(h.x.key[b], kt, sizeof kt);
            char kl[64]; std::snprintf(kl, sizeof kl, "%s##xk", ck ? "press a key..." : (kt[0] ? kt : "-"));
            if (ImGui::Button(kl, ImVec2(-FLT_MIN, 0)) && !U.cap.active) start_capture(capk, PCB_COL_KEY1);
            { char nm[24]; std::snprintf(nm, sizeof nm, "xk:key:%d", b); mark(nm); }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && !U.cap.active) {
                h.x.key[b] = 0; say(pc_hotbar_set_config(&h) ? "Key cleared. Saved." : "Could not save hotbars.ini");
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("Click, then press the key (hold Shift / Ctrl / Alt first for a combination).\nRight-click: clear. "
                                  "The key is not also given to the game.");
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}

/* The Key Bind & Controls window. Returns false when it closes. */
bool bindings_screen(const RsxOverlayFrame* f)
{
    const float s = f->scale;
    if (f->just_opened) {
        pc_input_get_config(&U.cfg);
        pcb_capture_cancel(&U.cap);
        U.note.clear();
        if (!U.cfg.hint_seen) { U.cfg.hint_seen = 1; save(nullptr); }   /* found: the start-up hint stops */
        U.tab = 0; U.tab_request = 0; U.focus_first = true;
        ImGui::SetNextWindowFocus();
    }
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    const ImVec2 size(std::fmin(ds.x * 0.94f, 1300.0f * s), ds.y * 0.90f);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    bool open = true;
    char close_key[40] = "";
    pci_code_name(U.cfg.bind[PCI_UI_BINDINGS][0], close_key, sizeof close_key);
    ImGui::Begin("Key Bind & Controls###wkc_controls", nullptr,
                 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    char close_label[64]; std::snprintf(close_label, sizeof close_label, "Close (%s)", close_key[0] ? close_key : "Circle");
    ImGui::TextColored(kDim, "Saved at once. Opens anywhere with %s or by holding Select + Start.", close_key[0] ? close_key : "its key");
    const float right = ImGui::GetContentRegionMax().x;
    const float wclose = ImGui::CalcTextSize(close_label).x + ImGui::GetStyle().FramePadding.x * 2;
    const float wreset = ImGui::CalcTextSize("Reset Controls").x + ImGui::GetStyle().FramePadding.x * 2;
    {   /* WKC local (exit game): the way out from anywhere this window opens (F1, Select + Start, System > Key Bind & Controls,
           the title screen too) -- the System list is full (8 rows: binary FUN_00679DDC builds at most 8) */
        const float wexit = ImGui::CalcTextSize("Exit Game...").x + ImGui::GetStyle().FramePadding.x * 2;
        ImGui::SameLine(right - wclose - wreset - wexit - 2 * ImGui::GetStyle().ItemSpacing.x - 18 * s);
        if (ImGui::Button("Exit Game...")) pc_input_exit_ask();
        mark("controls:exit");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Quit to desktop (asks first). Alt+F4 does the same.");
    }
    ImGui::SameLine(right - wclose - wreset - ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::Button("Reset Controls")) {
        const uint8_t seen = U.cfg.hint_seen;
        pci_defaults(&U.cfg); U.cfg.hint_seen = seen;
        save("Default PC keys, controller buttons, mouse settings and control type restored. Saved.");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Everything in this window back to its default.");
    ImGui::SameLine(right - wclose);
    if (ImGui::Button(close_label)) open = false;
    mark(f->open == RSX_OVL_SCREEN_HUD ? "hud:close" : "controls:close");
    tab_keys(3);
    const float footer = ImGui::GetTextLineHeightWithSpacing() * 3.4f;
    if (ImGui::BeginTabBar("##ctl_tabs")) {
    const bool t_Key_Binds = ImGui::BeginTabItem("Key Binds", nullptr, tab_flags(0)); mark("tab:Key Binds"); if (t_Key_Binds) {
    U.tab = 0;
    keys_preset_row(s);
    const int conflicts = pcb_any_conflict(&U.cfg);
    if (conflicts) ImGui::TextColored(kWarn, "%d boxes share a key or button with another action (marked !). The game gets both.", conflicts);
    else ImGui::TextColored(kDim, "No key or button is used twice.");
    /* ---- the rows (the mouse wheel scrolls them) ---- */
    ImGui::BeginChild("##rows", ImVec2(0, -footer), ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened);
    const ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##binds", 5, tf)) {
        ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch, 2.6f);
        ImGui::TableSetupColumn("Key 1", ImGuiTableColumnFlags_WidthStretch, 1.15f);
        ImGui::TableSetupColumn("Key 2", ImGuiTableColumnFlags_WidthStretch, 1.15f);
        ImGui::TableSetupColumn("Controller", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("##reset", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Reset").x + 24 * s);
        ImGui::TableHeadersRow();
        int group = -1;
        for (int i = 0; i < pcb_row_count(); i++) {
            const PcbRow* row = pcb_row(i);
            const int a = row->action;
            if (row->group != group) {
                group = row->group;
                ImGui::TableNextRow(ImGuiTableRowFlags_None, ImGui::GetFrameHeight());
                ImGui::TableSetColumnIndex(0);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(kGold, "%s", pcb_group_label(group));
            }
            ImGui::PushID(a);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(pci_action_label(a));
            ImGui::SameLine(0, 12 * s);
            ImGui::TextColored(kDim, "%s", row->what);
            bool any_conflict = false;
            for (int col = 0; col < PCB_COLS; col++) {
                ImGui::TableSetColumnIndex(1 + col);
                if (col == PCB_COL_PAD && !pcb_has_pad(a)) {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextColored(kDim, (a >= PCI_LS_UP && a <= PCI_RS_RIGHT) ? "  the stick" : "  keys only");
                    continue;
                }
                if (col == PCB_COL_KEY2 && !U.cfg.bind[a][0] && !(U.cap.active && U.cap.action == a && U.cap.col == col)) {
                    /* Key 2 only once Key 1 is set */
                    ImGui::BeginDisabled(); ImGui::Button("-##k2", ImVec2(-FLT_MIN, 0)); ImGui::EndDisabled(); continue;
                }
                const bool capturing = U.cap.active && U.cap.action == a && U.cap.col == col;
                const bool conflict = pcb_conflicts(&U.cfg, a, col, nullptr, 0) > 0;
                any_conflict |= conflict;
                bool clear = false;
                if (cell(a, col, capturing, conflict, &clear) && !U.cap.active) start_capture(a, col);
                if (clear && !U.cap.active) {
                    pcb_clear(&U.cfg, a, col);
                    save((std::string(pci_action_label(a)) + " (" + col_name(col) + ") cleared. Saved.").c_str());
                }
            }
            ImGui::TableSetColumnIndex(4);
            const bool is_default = pcb_row_is_default(&U.cfg, a);
            ImGui::BeginDisabled(is_default);
            if (ImGui::Button("Reset")) { pcb_reset_row(&U.cfg, a); save((std::string(pci_action_label(a)) + " reset. Saved.").c_str()); }
            ImGui::EndDisabled();
            if (any_conflict) {   /* what it collides with, and the one-click fix */
                for (int col = 0; col < PCB_COLS; col++) {
                    PcbCell o[6];
                    const int n = pcb_conflicts(&U.cfg, a, col, o, 6);
                    if (!n) continue;
                    char t[64]; pcb_cell_text(&U.cfg, a, col, t, sizeof t);
                    std::string msg = std::string(t) + " is also used by ";
                    for (int k = 0; k < n && k < 3; k++) msg += std::string(k ? ", " : "") + pci_action_label(o[k].action) + " (" + col_name(o[k].col) + ")";
                    if (n > 3) msg += ", ...";
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextColored(kWarn, "   ! %s", msg.c_str());
                    ImGui::TableSetColumnIndex(1 + col);
                    ImGui::PushID(100 + col);
                    if (ImGui::Button("Remove it there", ImVec2(-FLT_MIN, 0))) {
                        pcb_unbind_others(&U.cfg, a, col);
                        save((std::string(t) + " now only does " + pci_action_label(a) + ". Saved.").c_str());
                    }
                    ImGui::PopID();
                }
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    cross_key_rows(s);    /* WKC local (hotbar P5) */
    hotbar_key_rows(s);   /* WKC local (hotbar P4) */
    ImGui::EndChild();
    ImGui::EndTabItem();
    }
    const bool t_Mouse = ImGui::BeginTabItem("Mouse", nullptr, tab_flags(1)); mark("tab:Mouse"); if (t_Mouse) { U.tab = 1; mouse_tab(s); ImGui::EndTabItem(); }
    const bool t_Control_Type = ImGui::BeginTabItem("Control Type", nullptr, tab_flags(2)); mark("tab:Control Type"); if (t_Control_Type) { U.tab = 2; control_type_tab(s); ImGui::EndTabItem(); }
    ImGui::EndTabBar();
    }
    /* ---- help + last message (at the bottom of every tab) ---- */
    ImGui::SetCursorPosY(ImGui::GetWindowHeight() - footer - ImGui::GetStyle().WindowPadding.y + ImGui::GetStyle().ItemSpacing.y);
    ImGui::TextColored(kDim, "Mouse: click a box, then press the new key or mouse button. Right-click a box to clear it. Wheel: scroll.");
    ImGui::TextColored(kDim, "Controller: D-pad to move, Cross to choose, Square to clear, L1 / R1 tabs, Circle to close.");
    if (!U.note.empty() && now_ms() < U.note_until) ImGui::TextColored(kGold, "%s", U.note.c_str());
    else ImGui::TextUnformatted(" ");
    /* ---- the capture box ---- */
    if (U.open_capture_popup) { ImGui::OpenPopup("Change binding"); U.open_capture_popup = false; }
    U.capture_ui_hover = false;
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Change binding", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
        if (!U.cap.active) ImGui::CloseCurrentPopup();
        else {
            const bool pad_col = U.cap.col == PCB_COL_PAD;
            ImGui::TextColored(kGold, "%s", U.cap.action >= 3000 && U.cap.action < 3100 ? pcx_bind_label((U.cap.action - 3000) / 2) : pci_action_label(U.cap.action));   /* WKC local (hotbar P5) */
            ImGui::SameLine(); ImGui::TextColored(kDim, "(%s)", col_name(U.cap.col));
            ImGui::Spacing();
            ImGui::TextUnformatted(pad_col ? "Press the controller button for this." : "Press the new key or mouse button.");
            if (!pad_col) ImGui::TextColored(kDim, "Hold Shift / Ctrl / Alt first for a combination. Controller Circle: cancel.");
            else ImGui::TextColored(kDim, "Escape or a mouse click: cancel.");
            const double left = (PCB_CAPTURE_TIMEOUT_MS - (now_ms() - U.cap.t0)) / 1000.0;
            ImGui::TextColored(kDim, "Cancels by itself in %.0f s.", left < 0 ? 0.0 : std::ceil(left));
            ImGui::Spacing();
            if (ImGui::Button("Clear this box")) {
                pcb_capture_cancel(&U.cap);
                pcb_clear(&U.cfg, U.cap.action, U.cap.col);
                save((std::string(pci_action_label(U.cap.action)) + " (" + col_name(U.cap.col) + ") cleared. Saved.").c_str());
            }
            U.capture_ui_hover |= ImGui::IsItemHovered();
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) { pcb_capture_cancel(&U.cap); say("Not changed."); }
            U.capture_ui_hover |= ImGui::IsItemHovered();
            if (!U.cap.active) ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    feed_capture();
    /* ---- closing: Close button, Escape or controller Circle (no capture / popup open) ---- */
    const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    if (!U.cap.active && !popup && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
        open = false;
    ImGui::End();
    if (!open) pcb_capture_cancel(&U.cap);
    return open;
}

/* WKC local (exit game): "Quit to desktop?" in the game's style (dark panel, gold edge), default No. Controller: D-pad / stick
 * Left-Right or Up-Down, Cross = choose, Circle = No; keyboard: arrows, Enter / Space, Escape = No, Y / N; mouse: click. Yes while
 * a save is being written: "Saving..." until it is done, then the game closes (the window backend waits for it too). */
void exit_box(const RsxOverlayFrame* f)
{
    static int sel = 1; static double yes_t = 0;
    const float s = f->scale;
    const int st = pc_input_exit_state();
    if (f->just_opened) sel = 1;
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), ds, IM_COL32(0, 0, 0, 120));
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::fmin(ds.x * 0.9f, 620.0f * s), 0), ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.086f, 0.067f, 0.04f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.925f, 0.784f, 0.47f, 0.9f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2.0f * s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(28 * s, 20 * s));
    ImGui::SetNextWindowFocus();
    ImGui::Begin("##wkc_exit", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoNav);
    ImGui::SetWindowFontScale(1.3f); ImGui::TextColored(kGold, "Quit to desktop?"); ImGui::SetWindowFontScale(1.0f);
    ImGui::Spacing();
    ImGui::TextUnformatted("Unsaved progress will be lost.");
    { const char* g = std::getenv("WKC2_GEONET");
      if (g && *g == '1') ImGui::TextColored(kDim, "You are signed in to GeoNet: quitting signs you out (as turning off a PS3 would)."); }
    ImGui::Spacing(); ImGui::Spacing();
    if (st == PCI_EXIT_YES) {
        ImGui::TextColored(kGold, "%s", pc_input_saving() ? "Saving... the game closes as soon as the save is done." : "Closing...");
        if (yes_t == 0) yes_t = now_ms();
    } else {
        yes_t = 0;
        const float bw = 150 * s;
        ImGui::SetCursorPosX((ImGui::GetWindowWidth() - 2 * bw - ImGui::GetStyle().ItemSpacing.x * 3) * 0.5f);
        int click = -1;
        for (int i = 0; i < 2; i++) {
            if (i) ImGui::SameLine(0, ImGui::GetStyle().ItemSpacing.x * 3);
            const bool on = sel == i;
            ImGui::PushStyleColor(ImGuiCol_Button, on ? ImVec4(0.55f, 0.42f, 0.16f, 1.0f) : ImVec4(0.22f, 0.20f, 0.18f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Border, on ? ImVec4(1.0f, 0.86f, 0.5f, 1.0f) : ImVec4(0.4f, 0.36f, 0.3f, 1.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, on ? 2.0f * s : 1.0f);
            if (ImGui::Button(i == 0 ? "Yes" : "No", ImVec2(bw, 0))) click = i;
            ImGui::PopStyleVar(); ImGui::PopStyleColor(2);
            if (ImGui::IsItemHovered() && ImGui::GetIO().MouseDelta.x * ImGui::GetIO().MouseDelta.x + ImGui::GetIO().MouseDelta.y * ImGui::GetIO().MouseDelta.y > 0) sel = i;
            mark(i == 0 ? "exit:yes" : "exit:no");
        }
        ImGui::Spacing();
        ImGui::TextColored(kDim, "Cross / Enter: choose     Circle / Esc: No");
        auto pressed = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };
        if (pressed(ImGuiKey_GamepadDpadLeft) || pressed(ImGuiKey_GamepadDpadRight) || pressed(ImGuiKey_GamepadDpadUp) || pressed(ImGuiKey_GamepadDpadDown) ||
            pressed(ImGuiKey_GamepadLStickLeft) || pressed(ImGuiKey_GamepadLStickRight) || pressed(ImGuiKey_LeftArrow) || pressed(ImGuiKey_RightArrow) ||
            pressed(ImGuiKey_UpArrow) || pressed(ImGuiKey_DownArrow) || pressed(ImGuiKey_Tab)) sel = 1 - sel;
        if (pressed(ImGuiKey_GamepadFaceDown) || pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter) || pressed(ImGuiKey_Space)) click = sel;
        if (pressed(ImGuiKey_GamepadFaceRight) || pressed(ImGuiKey_Escape) || pressed(ImGuiKey_N)) click = 1;
        if (pressed(ImGuiKey_Y)) click = 0;
        if (click >= 0) {
            std::fprintf(stderr, "[exit] Quit to desktop? -> %s\n", click == 0 ? "Yes" : "No");
            pc_input_exit_answer(click == 0);
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2); ImGui::PopStyleColor(2);
}

/* The HUD window. Returns false when it closes. */
bool hud_window(const RsxOverlayFrame* f)
{
    const float s = f->scale;
    if (f->just_opened) { U.tab = 0; U.tab_request = 0; ImGui::SetNextWindowFocus(); }
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize(ImVec2(std::fmin(ds.x * 0.9f, 1000.0f * s), std::fmin(ds.y * 0.8f, 640.0f * s)), ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    bool open = true;
    PciConfig c; pc_input_get_config(&c);
    char key[40] = ""; pci_code_name(c.bind[PCI_UI_HUD][0], key, sizeof key);
    ImGui::Begin("HUD###wkc_hud", nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    char close_label[64]; std::snprintf(close_label, sizeof close_label, "Close (%s)", key[0] ? key : "Circle");
    ImGui::TextColored(kDim, "What the screen shows. Saved at once. Opens anywhere with %s.", key[0] ? key : "its key");
    ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(close_label).x - ImGui::GetStyle().FramePadding.x * 2);
    if (ImGui::Button(close_label)) open = false;
    mark(f->open == RSX_OVL_SCREEN_HUD ? "hud:close" : "controls:close");
    tab_keys(4);
    if (ImGui::BeginTabBar("##hud_tabs")) {
        const bool t_Layout = ImGui::BeginTabItem("Layout", nullptr, tab_flags(0)); mark("tab:Layout"); if (t_Layout) {
            U.tab = 0;
            wkc_hud_ui_layout_tab(s, hb_saved);   /* WKC local (hotbar P6): the HUD layout editor */
            ImGui::EndTabItem();
        }
        const bool t_Elements = ImGui::BeginTabItem("Elements", nullptr, tab_flags(1)); mark("tab:Elements"); if (t_Elements) {
            U.tab = 1;
            ImGui::BeginChild("##hudelements", ImVec2(0, -ImGui::GetTextLineHeightWithSpacing() * 2.4f));
            wkc_hud_ui_elements_tab(s, hb_saved);   /* WKC local (hotbar P6): show / hide + the game's own display options */
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        const bool t_Hotbar_Display = ImGui::BeginTabItem("Hotbar Display", nullptr, tab_flags(2)); mark("tab:Hotbar Display"); if (t_Hotbar_Display) {
            U.tab = 2;
            wkc_hotbar_ui_display_tab(s, hb_saved);   /* WKC local (hotbar P4) */
            ImGui::EndTabItem();
        }
        const bool t_Overlay = ImGui::BeginTabItem("Overlay", nullptr, tab_flags(3)); mark("tab:Overlay"); if (t_Overlay) {
            U.tab = 3; ImGui::Spacing();
            ImGui::TextColored(kGold, "Frame rate readout"); ImGui::SameLine(0, 18 * s);
            ImGui::TextColored(kDim, "(top left: frames per second, frame time; Detailed adds the slowest frame and a graph)");
            static const char* modes[3] = {"Off", "On", "Detailed"};
            for (unsigned m = 0; m < 3; m++) {
                if (m) ImGui::SameLine();
                const bool picked = ImGui::RadioButton(modes[m], H.fps_readout == m);
                { char nm[32]; std::snprintf(nm, sizeof nm, "fps:%s", modes[m]); mark(nm); }
                if (picked) {
                    H.fps_readout = m; rsx_overlay_set_fps_mode((int)m);
                    say(hud_save() ? "Frame rate readout changed. Saved." : "Could not save hud-settings.ini.");
                }
            }
            ImGui::TextColored(kDim, "The old counter is still in Graphics Settings > FPS Counter.");
            ImGui::Spacing();
            {   /* WKC local (hotbar P6): the full-screen menus' UI scale is real now */
                int sc = (int)H.ui_scale;
                if (wkc_hud_ui_scale_row(s, &sc)) { H.ui_scale = (unsigned)sc; say(hud_save() ? "UI scale changed. Saved." : "Could not save hud-settings.ini."); }
                else H.ui_scale = (unsigned)sc;
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::SetCursorPosY(ImGui::GetWindowHeight() - ImGui::GetTextLineHeightWithSpacing() * 2.2f - ImGui::GetStyle().WindowPadding.y);
    ImGui::TextColored(kDim, "Mouse: click. Controller: D-pad, Cross, L1 / R1 tabs, Circle to close.");
    if (!U.note.empty() && now_ms() < U.note_until) ImGui::TextColored(kGold, "%s", U.note.c_str());
    else ImGui::TextUnformatted(" ");
    const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    if (!popup && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
        open = false;
    ImGui::End();
    return open;
}

/* "F1: Key Bind & Controls" at the bottom of the screen for the first 10 s of every start, until the screen has
 * been opened once (controls.ini hint_seen). Fades out over its last second. */
void startup_hint(const RsxOverlayFrame* f)
{
    if (f->hint_left_ms <= 0) return;
    const float s = f->scale;
    const float a = f->hint_left_ms < 1000.0 ? (float)(f->hint_left_ms / 1000.0) : 1.0f;
    PciConfig c; pc_input_get_config(&c);
    char key[40] = ""; pci_code_name(c.bind[PCI_UI_BINDINGS][0], key, sizeof key);
    char text[160];
    std::snprintf(text, sizeof text, "%s: Key Bind & Controls      Controller: hold Select + Start", key[0] ? key : "F1");
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y - 28 * s), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.70f * a);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, a);
    const ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;
    if (ImGui::Begin("##wkc_hint", nullptr, fl)) ImGui::TextColored(kGold, "%s", text);
    ImGui::End();
    ImGui::PopStyleVar();
}

/* WKC local (hotbar P3): the hovered target's outline (gold corners; green when it is already the target) and the
 * optional game-styled cursor, drawn on the foreground list (no window, so no input is taken). */
void mouse_marks(const RsxOverlayFrame* f)
{
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    const float kx = ds.x / 1280.0f, ky = ds.y / 720.0f;
    float b[4]; int kind = 0, cur = 0;
    if (!f->open && pc_input_target_hover_get(b, &kind, &cur)) {
        const ImVec2 a(b[0] * kx, b[1] * ky), z(b[2] * kx, b[3] * ky);
        const float L = (z.x - a.x) * 0.25f, t = 2.0f * f->scale;
        /* green = already the target, gold = a click targets it, grey = out of the game's reach (range / not listed) */
        const ImU32 col = cur == 2 ? IM_COL32(140, 230, 140, 230) : cur == 1 ? IM_COL32(236, 200, 120, 230) : IM_COL32(170, 170, 170, 170);
        dl->AddLine(a, ImVec2(a.x + L, a.y), col, t); dl->AddLine(a, ImVec2(a.x, a.y + L), col, t);
        dl->AddLine(ImVec2(z.x, a.y), ImVec2(z.x - L, a.y), col, t); dl->AddLine(ImVec2(z.x, a.y), ImVec2(z.x, a.y + L), col, t);
        dl->AddLine(ImVec2(a.x, z.y), ImVec2(a.x + L, z.y), col, t); dl->AddLine(ImVec2(a.x, z.y), ImVec2(a.x, z.y - L), col, t);
        dl->AddLine(z, ImVec2(z.x - L, z.y), col, t); dl->AddLine(z, ImVec2(z.x, z.y - L), col, t);
    }
    float mx, my, mw, mh;
    if (!f->open && pc_input_overlay_cursor_wanted() && pc_input_mouse_window(&mx, &my, &mw, &mh) && mw > 0 && mh > 0) {
        const ImVec2 p(mx * ds.x / mw, my * ds.y / mh);
        const float s = 22.0f * f->scale;
        const ImVec2 q1(p.x, p.y + s), q2(p.x + s * 0.30f, p.y + s * 0.72f), q3(p.x + s * 0.72f, p.y + s * 0.72f);
        dl->AddTriangleFilled(p, q1, q2, IM_COL32(236, 200, 120, 255));
        dl->AddTriangleFilled(p, q2, q3, IM_COL32(200, 160, 90, 255));
        dl->AddTriangle(p, q1, q3, IM_COL32(40, 28, 16, 255), 1.5f * f->scale);
    }
}

}   // namespace
/* WKC local (save fix): savedata_ui.cpp */
extern "C" int wkc_savedata_ui_frame(const RsxOverlayFrame* f);
extern "C" void wkc_savedata_ui_notice(const RsxOverlayFrame* f);
namespace {
int ui_frame(const RsxOverlayFrame* f, void*)
{
    int flags = 0;
    startup_hint(f);
    if (f->open == RSX_OVL_SCREEN_SAVEDATA) {   /* WKC local (save fix): the system's save screens, nothing else takes input */
        if (f->fps_mode) fps_readout(f);
        if (wkc_savedata_ui_frame(f)) flags |= RSX_OVL_KEEP_OPEN;
        return flags;
    }
    wkc_savedata_ui_notice(f);   /* WKC local (save fix): "Game saved" */
    if (f->open == RSX_OVL_SCREEN_EXIT) {   /* WKC local (exit game): "Quit to desktop?" -- nothing else takes input */
        if (f->fps_mode) fps_readout(f);
        exit_box(f);
        return flags | RSX_OVL_KEEP_OPEN;   /* closed by the pump when the answer is No */
    }
    flags |= wkc_slot_labels_frame(f);    /* WKC local (slot labels): Edit Commands badges; WKC local (assign buttons): + the prompt's input */
    if (f->open == RSX_OVL_SCREEN_CONTROLS) {
        if (bindings_screen(f)) flags |= RSX_OVL_KEEP_OPEN;
        if (U.cap.active) flags |= RSX_OVL_NO_PAD_NAV | RSX_OVL_NO_KEYS;
    } else if (f->open == RSX_OVL_SCREEN_HUD) {
        if (hud_window(f)) flags |= RSX_OVL_KEEP_OPEN;
    }
    if (f->fps_mode) fps_readout(f);
    if (wkc_hud_ui_editing()) {   /* WKC local (hotbar P6): the bars are drawn under the HUD editor but take no clicks */
        ImGuiIO& io = ImGui::GetIO();
        const ImVec2 mp = io.MousePos; bool down[5], clk[5], rel[5];
        for (int b = 0; b < 5; b++) { down[b] = io.MouseDown[b]; clk[b] = io.MouseClicked[b]; rel[b] = io.MouseReleased[b]; io.MouseDown[b] = io.MouseClicked[b] = io.MouseReleased[b] = false; }
        io.MousePos = ImVec2(-FLT_MAX, -FLT_MAX);
        wkc_hotbar_ui_frame(f);
        io.MousePos = mp;
        for (int b = 0; b < 5; b++) { io.MouseDown[b] = down[b]; io.MouseClicked[b] = clk[b]; io.MouseReleased[b] = rel[b]; }
    } else
    flags |= wkc_hotbar_ui_frame(f) & ~RSX_OVL_KEEP_OPEN;   /* WKC local (hotbar P4): the keyboard hotbar */
    flags |= wkc_hud_ui_frame(f);   /* WKC local (hotbar P6): the HUD layout editor (F3 / HUD > Layout) */
    if (U.close_for_edit || (f->open && (wkc_hotbar_ui_editing() || wkc_hud_ui_editing()))) { U.close_for_edit = false; flags &= ~RSX_OVL_KEEP_OPEN; }   /* "Edit hotbars" / "Edit HUD Layout" */
    mouse_marks(f);   /* WKC local (hotbar P3) */
    return flags;
}
}   // namespace

/* WKC local (hotbar P6): the overlay is wanted for the hotbars or the HUD editor (both checked every present: F3) */
static int overlay_wanted(void) { const int a = wkc_hotbar_ui_wanted(), b = wkc_hud_ui_wanted(); return a | b | wkc_slot_labels_wanted(); }   /* WKC local (slot labels): + the Edit Commands badges */
/* main.cpp registers the screens once at start-up. */
extern "C" void wkc_overlay_ui_register(const char* hud_ini)
{
    s_hud_path = hud_ini ? hud_ini : "";
    if (!s_hud_path.empty()) {
        std::ifstream f(s_hud_path, std::ios::binary);
        if (f) { std::string t((std::istreambuf_iterator<char>(f)), {}); HudSettings h; if (hud_parse(t, h)) H = h; }
        else hud_save();   /* first start: the defaults, so the file exists */
    }
    rsx_overlay_set_fps_mode((int)H.fps_readout);
    phd_set_menu_scale((int)H.ui_scale);   /* WKC local (hotbar P6): the full-screen menus' UI scale */
    rsx_overlay_set_ui(ui_frame, nullptr);
    rsx_overlay_set_wanted_fn(overlay_wanted);   /* WKC local (hotbar P4); P6: + the HUD editor */
}
/* host test: hud-settings.ini text round trip */
extern "C" int wkc_overlay_ui_test_hud_ini(const char* text, unsigned* fps, unsigned* scale)
{
    HudSettings h; if (!hud_parse(text ? text : "", h)) return 0;
    HudSettings back; if (!hud_parse(hud_serialize(h), back) || back.fps_readout != h.fps_readout || back.ui_scale != h.ui_scale) return 0;
    *fps = h.fps_readout; *scale = h.ui_scale; return 1;
}
/* host test (tests/overlay_render_gpu_test.cpp): the last drawn rectangle of a binding box; 0 = not drawn */
extern "C" int wkc_overlay_ui_test_cell(int action, int col, float out[4])
{
    if (action < 0 || action >= PCI_ACTION_COUNT || col < 0 || col >= PCB_COLS) return 0;
    std::memcpy(out, s_cell_rect[action][col], 4 * sizeof(float));
    return out[2] > out[0];
}
