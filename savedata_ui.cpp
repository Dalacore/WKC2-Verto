// WKC local (save fix): the PS3 system's save-data screens, drawn by the overlay while the game's save thread waits in
// cellSaveDataListSave2 / ListLoad2 / Delete2 (SDK libs/system/savedata_ui.h has the model and the hand-off).
//
// Screens: the list (header "Save" / "Load" / "Delete"; rows = icon, title, subtitle, details, date; "New Saved Data"
// where the game asked for it), the Yes / No question (save new / overwrite / delete), "Saving..." and the messages
// (errors, "There is no saved data.") with OK. Afterwards the "Game saved" notice for a few seconds.
//
// Input, every frame: the controller (pc_input_raw_pad, remapped like the game's buttons), the keyboard through the
// player's own bindings (Cross / Circle / Triangle / directions from controls.ini) plus Enter / Escape / Backspace /
// Delete / arrows / Page Up / Page Down / Home / End, and the mouse (hover = cursor, click = choose). Buttons held when a
// screen opens do nothing until released. The game gets a neutral pad meanwhile (the overlay screen holds PCI_OVL_ALL).
#include "imgui.h"
#include "imgui_internal.h"   /* RegisterUserTexture */
#include "rsx_vk_overlay.h"
#include "pc_input.h"
#include "savedata_ui.h"   /* SDK libs/system */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <chrono>
#include <map>
#include <string>
#include <vector>

/* PNG decoding for the save icons: a private (static) stb_image, PNG only -- the SDK's copy lives in cellPngDec.c, which
 * drags the guest runtime into the overlay test executables */
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb_image.h"   /* SDK libs/codec */

namespace {
const ImVec4 kGold(1.00f, 0.82f, 0.40f, 1.0f), kDim(0.66f, 0.68f, 0.74f, 1.0f), kText(0.93f, 0.93f, 0.95f, 1.0f);

/* the game's save texts use the ideographic space (U+3000, "Hero　Lv. 15"), which the overlay font lacks */
std::string disp(const char* t)
{
    std::string r(t ? t : "");
    static const char kIdeo[] = {(char)0xE3, (char)0x80, (char)0x80, 0};   /* U+3000 in UTF-8 */
    for (size_t p; (p = r.find(kIdeo)) != std::string::npos;) r.replace(p, 3, "  ");
    return r;
}

double now_ms()
{
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

struct Ui {
    SdDialog d{};
    unsigned serial = ~0u;
    bool session = false;
    uint32_t prev = 0;          /* logical buttons held last frame */
    double held_t[16] = {};     /* when a direction started being held (repeat) */
    double rep_t[16] = {};
    int last_screen = -1;
    std::map<std::string, ImTextureData*> tex;
    bool marks = false;
};
Ui* g_ui = nullptr;
Ui& U() { if (!g_ui) { g_ui = new Ui(); const char* e = std::getenv("WKC_OVERLAY_LOG"); const char* f = std::getenv("SAVEDATA_UI_LOG"); g_ui->marks = (e && *e == '1') || (f && *f == '1'); } return *g_ui; }

/* "[overlay-ui] <name> x0 y0 x1 y1" for the test routes (real mouse clicks), when a rectangle first shows or moves */
void mark(const char* name, ImVec2 a, ImVec2 b)
{
    if (!U().marks) return;
    static std::map<std::string, std::vector<int>> seen;
    std::vector<int> r = {(int)a.x, (int)a.y, (int)b.x, (int)b.y};
    auto it = seen.find(name);
    if (it != seen.end() && it->second == r) return;
    seen[name] = r;
    std::fprintf(stderr, "[overlay-ui] %s %d %d %d %d\n", name, r[0], r[1], r[2], r[3]);
}

/* ---------------------------------------------------------------- icons (ICON0.PNG 320 x 176) */
ImTextureData* icon_from_png(const unsigned char* png, size_t size)
{
    int w = 0, h = 0, c = 0;
    unsigned char* px = stbi_load_from_memory(png, (int)size, &w, &h, &c, 4);
    if (!px || w <= 0 || h <= 0 || w > 2048 || h > 2048) { if (px) stbi_image_free(px); return nullptr; }
    ImTextureData* t = IM_NEW(ImTextureData)();
    t->Create(ImTextureFormat_RGBA32, w, h);
    std::memcpy(t->GetPixels(), px, (size_t)w * h * 4);
    t->UsedRect.w = (unsigned short)w; t->UsedRect.h = (unsigned short)h;
    stbi_image_free(px);
    ImGui::RegisterUserTexture(t);
    return t;
}
ImTextureData* icon_for(const SdUiItem& it)
{
    std::string key;
    if (it.icon_png && it.icon_png_size) key = "new:" + std::to_string(it.icon_png_size) + ":" + std::to_string(it.icon_png[it.icon_png_size / 2]);
    else if (it.icon_path[0]) key = std::string(it.icon_path) + "@" + std::to_string((long long)it.mtime);
    else return nullptr;
    auto f = U().tex.find(key);
    if (f != U().tex.end()) return f->second;
    ImTextureData* t = nullptr;
    if (U().tex.size() < 40) {   /* a handful of saves; textures are kept for the session (no per-frame churn) */
        if (it.icon_png && it.icon_png_size) t = icon_from_png(it.icon_png, it.icon_png_size);
        else if (FILE* fp = std::fopen(it.icon_path, "rb")) {
            std::vector<unsigned char> b;
            unsigned char chunk[65536]; size_t n;
            while ((n = std::fread(chunk, 1, sizeof chunk, fp)) > 0 && b.size() < 8u * 1024 * 1024) b.insert(b.end(), chunk, chunk + n);
            std::fclose(fp);
            if (!b.empty()) t = icon_from_png(b.data(), b.size());
        }
    }
    U().tex[key] = t;   /* nullptr too: not retried every frame */
    return t;
}
void draw_icon(ImDrawList* dl, const SdUiItem& it, ImVec2 a, ImVec2 b)
{
    dl->AddRectFilled(a, b, IM_COL32(18, 20, 26, 255));
    if (ImTextureData* t = icon_for(it)) {
        ImTextureRef ref; ref._TexData = t;
        dl->AddImage(ref, a, b);
    } else if (it.is_new) {   /* no icon from the game: a plain "+" */
        const ImVec2 c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f); const float k = (b.y - a.y) * 0.25f;
        dl->AddLine(ImVec2(c.x - k, c.y), ImVec2(c.x + k, c.y), IM_COL32(200, 200, 200, 255), k * 0.25f);
        dl->AddLine(ImVec2(c.x, c.y - k), ImVec2(c.x, c.y + k), IM_COL32(200, 200, 200, 255), k * 0.25f);
    }
    dl->AddRect(a, b, IM_COL32(90, 90, 100, 255));
}

void glyph(ImDrawList* dl, ImVec2 c, float r, int button)
{
    switch (button) {
    case PCI_CROSS: { const ImU32 col = IM_COL32(120, 170, 255, 255); const float k = r * 0.7f;
        dl->AddLine(ImVec2(c.x - k, c.y - k), ImVec2(c.x + k, c.y + k), col, r * 0.35f);
        dl->AddLine(ImVec2(c.x - k, c.y + k), ImVec2(c.x + k, c.y - k), col, r * 0.35f); break; }
    case PCI_CIRCLE: dl->AddCircle(c, r * 0.75f, IM_COL32(255, 105, 105, 255), 20, r * 0.3f); break;
    case PCI_TRIANGLE: dl->AddTriangle(ImVec2(c.x, c.y - r * 0.8f), ImVec2(c.x - r * 0.8f, c.y + r * 0.6f),
                                       ImVec2(c.x + r * 0.8f, c.y + r * 0.6f), IM_COL32(90, 220, 170, 255), r * 0.3f); break;
    default: break;
    }
}
/* a footer hint: glyph + label (+ the keyboard key in brackets) */
void hint(int button, const char* label, const char* key, float s)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float r = 10.0f * s;
    glyph(dl, ImVec2(p.x + r, p.y + ImGui::GetTextLineHeight() * 0.5f), r, button);
    ImGui::Dummy(ImVec2(r * 2.4f, ImGui::GetTextLineHeight()));
    ImGui::SameLine(0, 4 * s);
    ImGui::TextColored(kText, "%s", label);
    if (key && *key) { ImGui::SameLine(0, 4 * s); ImGui::TextColored(kDim, "(%s)", key); }
    ImGui::SameLine(0, 26 * s);
}
std::string key_name(int action)
{
    PciConfig c; pc_input_get_config(&c);
    char b[40] = "";
    if (c.bind[action][0]) pci_code_name(c.bind[action][0], b, sizeof b);
    return b;
}

/* ---------------------------------------------------------------- input */
enum { B_UP, B_DOWN, B_LEFT, B_RIGHT, B_OK, B_BACK, B_OPT, B_PGUP, B_PGDN, B_HOME, B_END, B_COUNT };
uint32_t buttons_now()
{
    PciConfig cfg; pc_input_get_config(&cfg);
    PciKeys k; pc_input_keys_now(&k);
    const uint32_t act = pci_actions_down(&cfg, &k);
    PciPadState raw; pc_input_raw_pad(&raw);
    const uint16_t pad = pci_pad_remap(&cfg, raw.buttons);
    auto P = [&](int b) { return ((pad >> b) & 1u) != 0; };
    auto A = [&](int a) { return ((act >> a) & 1u) != 0; };
    auto K = [&](int vk) { return k.down[vk] != 0; };
    uint32_t m = 0;
    if (P(PCI_UP) || A(PCI_UP) || A(PCI_LS_UP) || raw.ly < 50 || K(0x26)) m |= 1u << B_UP;
    if (P(PCI_DOWN) || A(PCI_DOWN) || A(PCI_LS_DOWN) || raw.ly > 205 || K(0x28)) m |= 1u << B_DOWN;
    if (P(PCI_LEFT) || A(PCI_LEFT) || A(PCI_LS_LEFT) || raw.lx < 50 || K(0x25)) m |= 1u << B_LEFT;
    if (P(PCI_RIGHT) || A(PCI_RIGHT) || A(PCI_LS_RIGHT) || raw.lx > 205 || K(0x27)) m |= 1u << B_RIGHT;
    if (P(PCI_CROSS) || A(PCI_CROSS) || K(0x0D)) m |= 1u << B_OK;                  /* Enter */
    if (P(PCI_CIRCLE) || A(PCI_CIRCLE) || K(0x1B) || K(0x08)) m |= 1u << B_BACK;   /* Escape, Backspace */
    if (P(PCI_TRIANGLE) || A(PCI_TRIANGLE) || K(0x2E)) m |= 1u << B_OPT;           /* Delete */
    if (P(PCI_L1) || K(0x21)) m |= 1u << B_PGUP;
    if (P(PCI_R1) || K(0x22)) m |= 1u << B_PGDN;
    if (K(0x24)) m |= 1u << B_HOME;
    if (K(0x23)) m |= 1u << B_END;
    return m;
}
void feed_input(bool gate)
{
    Ui& u = U();
    const uint32_t m = buttons_now();
    const double t = now_ms();
    if (gate) { u.prev = m; return; }   /* held when the screen opened: released first */
    static const int map[B_COUNT] = {SDUI_IN_UP, SDUI_IN_DOWN, SDUI_IN_LEFT, SDUI_IN_RIGHT, SDUI_IN_OK, SDUI_IN_BACK,
                                     SDUI_IN_OPTION, SDUI_IN_PAGE_UP, SDUI_IN_PAGE_DOWN, SDUI_IN_HOME, SDUI_IN_END};
    for (int b = 0; b < B_COUNT; b++) {
        const bool now = (m >> b) & 1u, was = (u.prev >> b) & 1u;
        if (now && !was) { u.held_t[b] = t; u.rep_t[b] = t; sdui_ui_input(map[b]); }
        else if (now && b <= B_RIGHT && t - u.held_t[b] > 400.0 && t - u.rep_t[b] > 110.0) { u.rep_t[b] = t; sdui_ui_input(map[b]); }
    }
    u.prev = m;
}

/* ---------------------------------------------------------------- drawing */
const char* op_label(int op) { return op == SDUI_OP_SAVE ? "Save" : op == SDUI_OP_LOAD ? "Load" : "Delete"; }
const ImGuiWindowFlags kBox = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                              ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoScrollWithMouse;

void detail_text(const char* detail, float wrap_x)
{
    ImGui::PushStyleColor(ImGuiCol_Text, kDim);
    ImGui::PushFont(nullptr, 18.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0));
    ImGui::PushTextWrapPos(wrap_x);
    ImGui::TextUnformatted(disp(detail).c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleVar();
    ImGui::PopFont();
    ImGui::PopStyleColor();
}

void list_window(const SdDialog& d, float s, bool interactive)
{
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    const float W = std::fmin(ds.x - 40 * s, 1280 * s), rowh = 150 * s, iw = 184 * s, ih = iw * 176.0f / 320.0f;
    const int rows = sdd_visible_rows();
    const float H = 70 * s + rowh * rows + 64 * s;
    ImGui::SetNextWindowPos(ImVec2((ds.x - W) * 0.5f, (ds.y - H) * 0.5f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(W, H), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.94f);
    ImGui::SetNextWindowFocus();   /* over anything else the overlay shows (the box comes after it, on top) */
    if (!ImGui::Begin("##sd_list", nullptr, kBox)) { ImGui::End(); return; }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::PushFont(nullptr, 30.0f);
    ImGui::TextColored(kGold, "%s", op_label(d.op));
    ImGui::PopFont();
    ImGui::Separator();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float x0 = o.x, x1 = o.x + ImGui::GetContentRegionAvail().x;
    for (int r = 0; r < rows; r++) {
        const int i = d.top + r;
        if (i >= d.n) break;
        const SdUiItem& it = d.items[i];
        const ImVec2 a(x0, o.y + r * rowh), b(x1, o.y + (r + 1) * rowh - 6 * s);
        ImGui::SetCursorScreenPos(a);
        char id[32]; std::snprintf(id, sizeof id, "##row%d", i);
        ImGui::InvisibleButton(id, ImVec2(b.x - a.x, b.y - a.y));
        if (interactive && ImGui::IsItemHovered() && ImGui::GetIO().MouseDelta.x * ImGui::GetIO().MouseDelta.x + ImGui::GetIO().MouseDelta.y * ImGui::GetIO().MouseDelta.y > 0.0f)
            sdui_ui_hover(i);
        if (interactive && ImGui::IsItemClicked(ImGuiMouseButton_Left)) sdui_ui_click(i);
        char mk[24]; std::snprintf(mk, sizeof mk, "sd_row%d", r); mark(mk, a, b);
        const bool cur = i == d.cursor;
        dl->AddRectFilled(a, b, cur ? IM_COL32(70, 58, 30, 235) : IM_COL32(28, 31, 40, 200), 6 * s);
        if (cur) dl->AddRect(a, b, IM_COL32(245, 205, 110, 255), 6 * s, 0, 2.5f * s);
        const ImVec2 ia(a.x + 10 * s, a.y + (b.y - a.y - ih) * 0.5f), ib(ia.x + iw, ia.y + ih);
        draw_icon(dl, it, ia, ib);
        const float tx = ib.x + 18 * s;
        ImGui::SetCursorScreenPos(ImVec2(tx, a.y + 8 * s));
        ImGui::BeginGroup();
        if (it.is_new) {
            ImGui::PushFont(nullptr, 28.0f);
            ImGui::SetCursorScreenPos(ImVec2(tx, (a.y + b.y) * 0.5f - ImGui::GetTextLineHeight() * 0.5f));
            ImGui::TextColored(kText, "%s", disp(it.title).c_str());
            ImGui::PopFont();
        } else {
            char date[40]; sdui_format_date(it.mtime, date, sizeof date);
            ImGui::PushFont(nullptr, 18.0f); ImGui::TextColored(kDim, "%s", disp(it.title).c_str()); ImGui::PopFont();
            ImGui::PushFont(nullptr, 25.0f); ImGui::TextColored(kText, "%s", disp(it.subtitle).c_str()); ImGui::PopFont();
            detail_text(it.detail, b.x - 230 * s);
            if (date[0]) {
                const ImVec2 sz = ImGui::CalcTextSize(date);
                dl->AddText(ImVec2(b.x - sz.x - 14 * s, a.y + 10 * s), ImGui::GetColorU32(kDim), date);
            }
        }
        ImGui::EndGroup();
    }
    /* more above / below */
    const float ax = x1 - 18 * s;
    if (d.top > 0) dl->AddTriangleFilled(ImVec2(ax, o.y - 2 * s), ImVec2(ax - 9 * s, o.y + 10 * s), ImVec2(ax + 9 * s, o.y + 10 * s), IM_COL32(245, 205, 110, 255));
    if (d.top + rows < d.n) { const float y = o.y + rows * rowh - 4 * s;
        dl->AddTriangleFilled(ImVec2(ax, y + 8 * s), ImVec2(ax - 9 * s, y - 4 * s), ImVec2(ax + 9 * s, y - 4 * s), IM_COL32(245, 205, 110, 255)); }
    /* footer */
    ImGui::SetCursorScreenPos(ImVec2(x0, o.y + rows * rowh + 14 * s));
    hint(PCI_CROSS, "Enter", key_name(PCI_CROSS).c_str(), s);
    hint(PCI_CIRCLE, "Back", key_name(PCI_CIRCLE).c_str(), s);
    const bool can_delete = d.allow_delete && d.cursor >= 0 && d.cursor < d.n && !d.items[d.cursor].is_new && d.op != SDUI_OP_DELETE;
    if (can_delete) hint(PCI_TRIANGLE, "Delete", key_name(PCI_TRIANGLE).c_str(), s);
    ImGui::NewLine();
    ImGui::End();
}

/* a centred box over the list: the question / progress / message */
void box(const SdDialog& d, float s, bool interactive)
{
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    const float W = std::fmin(ds.x - 80 * s, 760 * s);
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(W, 0), ImVec2(W, ds.y - 40 * s));
    ImGui::SetNextWindowBgAlpha(0.97f);
    ImGui::SetNextWindowFocus();
    if (!ImGui::Begin("##sd_box", nullptr, kBox | ImGuiWindowFlags_AlwaysAutoResize)) { ImGui::End(); return; }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float cw = ImGui::GetContentRegionAvail().x;
    const SdUiItem* it = (d.cursor >= 0 && d.cursor < d.n) ? &d.items[d.cursor] : nullptr;
    ImGui::Dummy(ImVec2(0, 8 * s));
    if (d.screen == SDUI_SCR_CONFIRM) {
        const char* q = d.confirm == SDUI_CONFIRM_SAVE_NEW ? SDUI_TXT_SAVE_NEW : d.confirm == SDUI_CONFIRM_OVERWRITE ? SDUI_TXT_OVERWRITE : SDUI_TXT_DELETE;
        ImGui::PushFont(nullptr, 25.0f);
        ImGui::SetCursorPosX((cw - ImGui::CalcTextSize(q).x) * 0.5f + ImGui::GetStyle().WindowPadding.x);
        ImGui::TextColored(kText, "%s", q);
        ImGui::PopFont();
        if (it && !it->is_new) {   /* the save it is about */
            ImGui::Dummy(ImVec2(0, 6 * s));
            const float iw = 150 * s, ih = iw * 176.0f / 320.0f;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            draw_icon(dl, *it, p, ImVec2(p.x + iw, p.y + ih));
            ImGui::SetCursorScreenPos(ImVec2(p.x + iw + 14 * s, p.y));
            ImGui::BeginGroup();
            ImGui::TextColored(kText, "%s", disp(it->subtitle).c_str());
            detail_text(it->detail, p.x + cw);
            ImGui::EndGroup();
            ImGui::SetCursorScreenPos(ImVec2(p.x, std::fmax(ImGui::GetCursorScreenPos().y, p.y + ih) + 4 * s));
        }
        ImGui::Dummy(ImVec2(0, 10 * s));
        const float bw = 150 * s, bh = 44 * s, gap = 30 * s;
        const float bx = ImGui::GetCursorScreenPos().x + (cw - (bw * 2 + gap)) * 0.5f, by = ImGui::GetCursorScreenPos().y;
        for (int k = 0; k < 2; k++) {
            const bool yes = k == 0, sel = (d.yes != 0) == yes;
            const ImVec2 a(bx + k * (bw + gap), by), b(a.x + bw, a.y + bh);
            ImGui::SetCursorScreenPos(a);
            ImGui::InvisibleButton(yes ? "##yes" : "##no", ImVec2(bw, bh));
            const bool hov = interactive && ImGui::IsItemHovered();
            if (interactive && ImGui::IsItemClicked(ImGuiMouseButton_Left)) sdui_ui_choose(yes ? 1 : 0);
            mark(yes ? "sd_yes" : "sd_no", a, b);
            dl->AddRectFilled(a, b, sel ? IM_COL32(110, 88, 40, 255) : hov ? IM_COL32(60, 64, 80, 255) : IM_COL32(40, 44, 56, 255), 6 * s);
            if (sel) dl->AddRect(a, b, IM_COL32(245, 205, 110, 255), 6 * s, 0, 2.5f * s);
            const char* t = yes ? "Yes" : "No";
            const ImVec2 ts = ImGui::CalcTextSize(t);
            dl->AddText(ImVec2((a.x + b.x - ts.x) * 0.5f, (a.y + b.y - ts.y) * 0.5f), ImGui::GetColorU32(kText), t);
        }
        ImGui::SetCursorScreenPos(ImVec2(bx, by + bh));
        ImGui::Dummy(ImVec2(0, 10 * s));
    } else if (d.screen == SDUI_SCR_PROGRESS) {
        ImGui::PushFont(nullptr, 26.0f);
        ImGui::SetCursorPosX((cw - ImGui::CalcTextSize(d.message).x) * 0.5f + ImGui::GetStyle().WindowPadding.x);
        ImGui::TextColored(kText, "%s", d.message);
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, 10 * s));
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float bw = cw * 0.7f, bx = p.x + (cw - bw) * 0.5f, bh = 10 * s;
        dl->AddRectFilled(ImVec2(bx, p.y), ImVec2(bx + bw, p.y + bh), IM_COL32(40, 44, 56, 255), 4 * s);
        const float ph = (float)std::fmod(now_ms() / 1100.0, 1.0), seg = bw * 0.28f, sx = bx + (bw + seg) * ph - seg;
        dl->AddRectFilled(ImVec2(std::fmax(bx, sx), p.y), ImVec2(std::fmin(bx + bw, sx + seg), p.y + bh), IM_COL32(245, 205, 110, 255), 4 * s);
        ImGui::Dummy(ImVec2(0, bh + 14 * s));
    } else if (d.screen == SDUI_SCR_MESSAGE) {
        ImGui::PushFont(nullptr, 25.0f);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + cw);
        ImGui::TextColored(kText, "%s", d.message);
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, 12 * s));
        const float bw = 150 * s, bh = 44 * s;
        const ImVec2 a(ImGui::GetCursorScreenPos().x + (cw - bw) * 0.5f, ImGui::GetCursorScreenPos().y), b(a.x + bw, a.y + bh);
        ImGui::SetCursorScreenPos(a);
        ImGui::InvisibleButton("##ok", ImVec2(bw, bh));
        if (interactive && ImGui::IsItemClicked(ImGuiMouseButton_Left)) sdui_ui_choose(1);
        mark("sd_ok", a, b);
        dl->AddRectFilled(a, b, IM_COL32(110, 88, 40, 255), 6 * s);
        dl->AddRect(a, b, IM_COL32(245, 205, 110, 255), 6 * s, 0, 2.5f * s);
        const ImVec2 ts = ImGui::CalcTextSize("OK");
        dl->AddText(ImVec2((a.x + b.x - ts.x) * 0.5f, (a.y + b.y - ts.y) * 0.5f), ImGui::GetColorU32(kText), "OK");
        ImGui::Dummy(ImVec2(0, 8 * s));
    }
    ImGui::End();
}
}   // namespace

/* The save screens, while the game's save thread waits on them (RSX_OVL_SCREEN_SAVEDATA). 1 = keep the screen open. */
extern "C" int wkc_savedata_ui_frame(const RsxOverlayFrame* f)
{
    Ui& u = U();
    if (!sdui_screen_wanted()) { u.session = false; u.serial = ~0u; return 0; }
    const bool fresh = !u.session;
    if (fresh) { u.session = true; u.serial = ~0u; u.last_screen = -1; }
    sdui_snapshot(&u.d, &u.serial);
    /* input: a new screen gates what is held (the press that answered the last one does not answer this one) */
    const bool gate = fresh || u.d.screen != u.last_screen;
    u.last_screen = u.d.screen;
    feed_input(gate);
    sdui_snapshot(&u.d, &u.serial);
    const float s = f->scale;
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), ds, IM_COL32(0, 0, 0, 140));   /* the game dimmed, as the XMB does */
    const bool over_list = u.d.screen == SDUI_SCR_LIST;
    if (u.d.n > 0) list_window(u.d, s, over_list);
    if (!over_list) box(u.d, s, true);
    sdui_ui_frame_drawn();
    return 1;
}

/* "Game saved" for a few seconds after a save (no input taken). */
extern "C" void wkc_savedata_ui_notice(const RsxOverlayFrame* f)
{
    char title[64], body[512]; double left = 0;
    if (!sdui_notice(title, sizeof title, body, sizeof body, &left)) return;
    const float s = f->scale, a = left < 600.0 ? (float)(left / 600.0) : 1.0f;
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y - 90 * s), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.88f * a);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, a);
    const ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;
    if (ImGui::Begin("##sd_notice", nullptr, fl)) {
        ImGui::PushFont(nullptr, 27.0f); ImGui::TextColored(kGold, "%s", title); ImGui::PopFont();
        ImGui::TextColored(kText, "%s", disp(body).c_str());
    }
    ImGui::End();
    ImGui::PopStyleVar();
    (void)s;
}
