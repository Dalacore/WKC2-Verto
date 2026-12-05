/* WKC local (hotbar P1): PC keyboard + mouse controls -- host only, no game, window or devices.
 * Action table, modifier rules, merge with the controller, presets, controls.ini round trip, the
 * camera curve and its inverse, the one-frame synthetic queue, menu mouse and KEY_FILE input. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "pc_input.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <chrono>

static PciKeys keys(std::initializer_list<int> down) { PciKeys k{}; for (int v : down) k.down[v] = 1; return k; }
static bool has(uint32_t m, int a) { return (m >> a) & 1; }
static void wait_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

int main() {
    PciConfig c; pci_defaults(&c);
    // ---- action table (Default PC, DESIGN 1A) ----
    assert(pci_preset_of(&c) == PCI_PRESET_DEFAULT && c.look_mode == PCI_LOOK_HOLD_RMB && c.sensitivity == 5 && !c.invert_y);
    assert(c.bind[PCI_LS_UP][0] == 'W' && c.bind[PCI_LS_LEFT][0] == 'A' && c.bind[PCI_LS_DOWN][0] == 'S' && c.bind[PCI_LS_RIGHT][0] == 'D');
    assert(c.bind[PCI_CROSS][0] == 0x20 && c.bind[PCI_CIRCLE][0] == 0x1B && c.bind[PCI_CIRCLE][1] == 0x08);
    assert(c.bind[PCI_TRIANGLE][0] == 'E' && c.bind[PCI_SQUARE][0] == 0x0D && c.bind[PCI_L1][0] == 'Q' && c.bind[PCI_R1][0] == 'R');
    assert(c.bind[PCI_R2][0] == 0x09 && c.bind[PCI_L2][0] == (PCI_MOD_SHIFT | 0x09));
    assert(c.bind[PCI_R3][0] == 'X' && c.bind[PCI_R3][1] == PCI_VK_MBUTTON && c.bind[PCI_L3][0] == 'Z');
    assert(c.bind[PCI_SELECT][0] == 'C' && c.bind[PCI_START][0] == 'P' && c.bind[PCI_WALK][0] == 0xA0);
    assert(c.bind[PCI_UP][0] == 0x26 && !c.bind[PCI_LS_UP][1]);   // arrows are the d-pad only
    for (int a = 0; a < PCI_ACTION_COUNT; a++) assert(pci_action_key(a)[0] && pci_action_label(a)[0]);
    {   // every pad input has a binding slot, and a binding fires its pad bit
        PciKeys k = keys({0x20}); assert(pci_actions_down(&c, &k) == (1u << PCI_CROSS));
        k = keys({0x08}); assert(pci_actions_down(&c, &k) == (1u << PCI_CIRCLE));
        k = keys({0x1B, 'E', 'Q'}); const uint32_t m = pci_actions_down(&c, &k);
        assert(has(m, PCI_CIRCLE) && has(m, PCI_TRIANGLE) && has(m, PCI_L1) && !has(m, PCI_CROSS));
        k = keys({PCI_VK_MBUTTON}); assert(pci_actions_down(&c, &k) == (1u << PCI_R3));
    }
    {   // modifier rules
        PciKeys k = keys({0x09}); assert(pci_actions_down(&c, &k) == (1u << PCI_R2));                       // Tab
        k = keys({0x09, 0x10, 0xA0}); uint32_t m = pci_actions_down(&c, &k);                                // Shift+Tab
        assert(has(m, PCI_L2) && !has(m, PCI_R2) && has(m, PCI_WALK));
        k = keys({0x09, 0x12, 0xA4}); assert(pci_actions_down(&c, &k) == 0);                                 // Alt+Tab
        k = keys({'W', 0x10, 0xA0}); m = pci_actions_down(&c, &k); assert(has(m, PCI_LS_UP) && has(m, PCI_WALK)); // Shift+W walks
        k = keys({0x09, 0x11, 0xA2}); assert(pci_actions_down(&c, &k) == (1u << PCI_R2));                     // Ctrl+Tab: plain Tab
        PciConfig d = c; d.bind[PCI_SQUARE][1] = (uint16_t)(PCI_MOD_CTRL | PCI_MOD_SHIFT | '1');
        k = keys({'1', 0x11, 0x10}); assert(pci_actions_down(&d, &k) == (1u << PCI_SQUARE));
        k = keys({'1', 0x11}); assert(pci_actions_down(&d, &k) == 0);                                       // exact set only
        assert(pci_binding_active(&c, &k, 0) == 0);
    }
    // ---- merge with the controller ----
    {
        const PciPadState rest{0, 128, 128, 128, 128}, pad{(uint16_t)(1u << PCI_SQUARE), 200, 60, 10, 250};
        PciPadState out; PciKeys k = keys({});
        pci_merge(&c, &k, &pad, &out); assert(out.buttons == pad.buttons && out.lx == 200 && out.ly == 60 && out.rx == 10 && out.ry == 250);
        k = keys({0x20, 'W'}); pci_merge(&c, &k, &pad, &out);                         // both at once
        assert(out.buttons == ((1u << PCI_SQUARE) | (1u << PCI_CROSS)) && out.lx == 128 && out.ly == 0 && out.rx == 10 && out.ry == 250);
        k = keys({'W', 'D'}); pci_merge(&c, &k, &rest, &out);                          // diagonal, controller shape
        assert(out.lx == pci_stick_encode(0.8838835f) && out.ly == pci_stick_encode(-0.8838835f) && out.lx > 230);
        k = keys({'A', 'D'}); pci_merge(&c, &k, &pad, &out); assert(out.lx == 200 && out.ly == 60);   // cancelled keys: pad stick
        k = keys({'S', 0xA0}); pci_merge(&c, &k, &rest, &out);                         // walk: 45 %
        assert(out.lx == 128 && out.ly == pci_stick_encode(PCI_WALK_SCALE) && out.ly < 190 && out.ly > 180);
        const PciPadState full{0, 255, 0, 128, 128};
        k = keys({0xA0}); pci_merge(&c, &k, &full, &out);                              // walk scales the controller's stick too
        assert(out.lx == pci_stick_encode(PCI_WALK_SCALE) && out.ly == pci_stick_encode(-PCI_WALK_SCALE));
        PciConfig d = c; d.bind[PCI_RS_LEFT][0] = 'J';
        k = keys({'J'}); pci_merge(&d, &k, &pad, &out); assert(out.rx == 0 && out.ry == 128 && out.lx == 200);
        k = keys({0x26}); pci_merge(&c, &k, &rest, &out); assert(out.buttons == (1u << PCI_UP) && out.ly == 128);
    }
    // ---- presets ----
    {
        PciConfig k = c; k.look_mode = PCI_LOOK_OFF; k.sensitivity = 9;
        pci_preset(&k, PCI_PRESET_CLASSIC);
        assert(pci_preset_of(&k) == PCI_PRESET_CLASSIC && k.look_mode == PCI_LOOK_OFF && k.sensitivity == 9);  // options kept
        PciKeys s = keys({0x26}); uint32_t m = pci_actions_down(&k, &s); assert(has(m, PCI_UP) && has(m, PCI_LS_UP));
        s = keys({'Z', 'X', 'A', 'S', 'Q', 'W', '1', '2', 0x0D, 0x09}); m = pci_actions_down(&k, &s);
        assert(m == ((1u << PCI_CROSS) | (1u << PCI_CIRCLE) | (1u << PCI_SQUARE) | (1u << PCI_TRIANGLE) | (1u << PCI_L1) | (1u << PCI_R1) |
                     (1u << PCI_L2) | (1u << PCI_R2) | (1u << PCI_START) | (1u << PCI_SELECT)));
        s = keys({0x1B}); assert(pci_actions_down(&k, &s) == 0);   // Escape: nothing (and it no longer quits)
        k.bind[PCI_CROSS][1] = 'K'; assert(pci_preset_of(&k) == PCI_PRESET_CUSTOM);
        assert(!strcmp(pci_preset_label(PCI_PRESET_DEFAULT), "Default PC") && !strcmp(pci_preset_label(PCI_PRESET_CLASSIC), "Classic keys"));
    }
    // ---- names and controls.ini round trip ----
    {
        char b[40];
        assert(!strcmp(pci_code_name(PCI_MOD_SHIFT | 0x09, b, sizeof b), "Shift+Tab"));
        assert(!strcmp(pci_code_name(PCI_VK_XBUTTON1, b, sizeof b), "Mouse4") && !strcmp(pci_code_name('Q', b, sizeof b), "Q"));
        assert(!strcmp(pci_code_name(PCI_MOD_CTRL | PCI_MOD_ALT | PCI_MOD_SHIFT | '7', b, sizeof b), "Ctrl+Alt+Shift+7"));
        assert(!strcmp(pci_code_name(0xE2, b, sizeof b), "VKE2") && pci_code_parse("VKE2", 4) == 0xE2);
        for (unsigned code = 1; code < 255; code++)
            for (unsigned mods : {0u, PCI_MOD_SHIFT, PCI_MOD_CTRL | PCI_MOD_ALT}) {
                pci_code_name((uint16_t)(code | mods), b, sizeof b);
                assert(pci_code_parse(b, (unsigned)strlen(b)) == (code | mods));
            }
        assert(pci_code_parse("space", 5) == 0x20 && pci_code_parse("Bogus", 5) == 0 && pci_code_parse("Shift+", 6) == 0);
        PciConfig k = c; k.look_mode = PCI_LOOK_ALWAYS; k.sensitivity = 2; k.invert_y = 1;
        k.bind[PCI_CROSS][1] = PCI_VK_LBUTTON; k.bind[PCI_TRIANGLE][0] = 0; k.bind[PCI_RS_UP][0] = (uint16_t)(PCI_MOD_CTRL | 0x26);
        char text[4096]; const int n = pci_serialize(&k, text, sizeof text); assert(n > 100);
        assert(strstr(text, "cross=Space,MouseLeft\n") && strstr(text, "triangle=\n") && strstr(text, "l2=Shift+Tab\n"));
        assert(strstr(text, "right_stick_up=Ctrl+Up\n") && strstr(text, "look_mode=1\n"));
        PciConfig back; assert(pci_parse(text, (unsigned)n, &back) && !memcmp(&back, &k, sizeof k));
        std::string crlf; for (int i = 0; i < n; i++) { if (text[i] == '\n') crlf += '\r'; crlf += text[i]; }
        assert(pci_parse(crlf.data(), (unsigned)crlf.size(), &back) && !memcmp(&back, &k, sizeof k));
        assert(pci_serialize(&k, text, 64) == -1);
        assert(pci_parse("version=1\ncross=Z\n", 18, &back) && back.bind[PCI_CROSS][0] == 'Z' && back.bind[PCI_L1][0] == 'Q'); // missing keys: defaults
        assert(!pci_parse("cross=Z\n", 8, &back));                       // no version
        assert(!pci_parse("version=2\n", 10, &back));
        assert(!pci_parse("version=1\nbogus=Z\n", 18, &back));
        assert(!pci_parse("version=1\ncross=Nope\n", 21, &back));
        assert(!pci_parse("version=1\ncross=A,B,C\n", 22, &back));
        assert(!pci_parse("version=1\nsensitivity=11\n", 25, &back) && !pci_parse("version=1\nlook_mode=3\n", 22, &back));
    }
    // ---- the camera curve and its inverse (mouse look) ----
    for (float v = -1.0f; v <= 1.0f; v += 0.001f) assert(std::fabs(pci_curve_inverse(pci_curve(v)) - v) < 1e-5f);
    for (float x : {1e-6f, 0.0003f, 0.01f, 0.5f, 1.0f, 3.0f, 40.0f}) {
        assert(std::fabs(pci_curve(pci_curve_inverse(x)) - x) <= x * 1e-5f);
        assert(std::fabs(pci_curve(pci_curve_inverse(-x)) + x) <= x * 1e-5f);
    }
    assert(pci_curve_inverse(0) == 0 && pci_curve(0.5f) == 0.0625f && pci_curve(-0.5f) == -0.0625f);
    {   // exact yaw: a sub-step of dt at rate R turns by dt * curve(inverse(x / (dt R))) * R = x
        const float dt = 1.0f / 30, rate = 2.18166f, want = 0.0217f;
        assert(std::fabs(dt * pci_curve(pci_curve_inverse(want / (dt * rate))) * rate - want) < 1e-6f);
    }
    assert(std::fabs(pci_sens_rad(5) - 0.125f * 3.14159265f / 180) < 1e-7f && pci_sens_rad(0) == pci_sens_rad(1) && pci_sens_rad(99) == pci_sens_rad(10));
    assert(pci_stick_encode(-1) == 0 && pci_stick_encode(1) == 255 && pci_stick_encode(0) == 128);

    // ---- runtime: controls.ini, the settings rows, synthetic presses, mouse, KEY_FILE ----
    const auto dir = std::filesystem::temp_directory_path() / "wkc2-pc-input-test";
    std::filesystem::remove_all(dir); std::filesystem::create_directories(dir);
    const auto ini = (dir / "controls.ini").string(), kf = (dir / "keys.txt").string();
#ifdef _WIN32
    _putenv_s("KEY_FILE", kf.c_str());
#else
    setenv("KEY_FILE", kf.c_str(), 1);
#endif
    assert(!pc_input_initialize(ini.c_str()) && std::filesystem::exists(ini));   // first start writes defaults
    assert(pc_input_change(PCI_OPT_PRESET, 1) && pc_input_change(PCI_OPT_SENS, 1) && pc_input_change(PCI_OPT_LOOK, -1));
    assert(pc_input_change(PCI_OPT_HOTBAR, 1) && !pc_input_change(PCI_OPT_SENS, 0));
    { char v[32]; assert(!strcmp(pc_input_value_label(PCI_OPT_PRESET, v, sizeof v), "Classic keys"));
      assert(!strcmp(pc_input_value_label(PCI_OPT_SENS, v, sizeof v), "6") && !strcmp(pc_input_value_label(PCI_OPT_LOOK, v, sizeof v), "Off"));
      assert(!strcmp(pc_input_value_label(PCI_OPT_HOTBAR, v, sizeof v), "Cross Hotbar"));   /* WKC local (hotbar P5): Original -> Cross -> Keyboard */
      assert(pc_input_change(PCI_OPT_HOTBAR, 1) && !strcmp(pc_input_value_label(PCI_OPT_HOTBAR, v, sizeof v), "Keyboard Hotbar"));
      assert(pc_input_change(PCI_OPT_HOTBAR, -1) && !strcmp(pc_input_value_label(PCI_OPT_HOTBAR, v, sizeof v), "Cross Hotbar"));
      assert(pc_input_change(PCI_OPT_HOTBAR, 1) && pc_input_change(PCI_OPT_HOTBAR, 1) && !strcmp(pc_input_value_label(PCI_OPT_HOTBAR, v, sizeof v), "Original"));
      PciConfig h; pci_defaults(&h); h.hotbar_style = 2; char t[8192]; const int n = pci_serialize(&h, t, sizeof t);
      PciConfig back; assert(n > 0 && pci_parse(t, (unsigned)n, &back) && back.hotbar_style == 2);
      const char* cross = "version=1\nhotbar_style=1\n"; assert(pci_parse(cross, (unsigned)strlen(cross), &back) && back.hotbar_style == 1);   /* WKC local (hotbar P5) */
      const char* three = "version=1\nhotbar_style=3\n"; assert(!pci_parse(three, (unsigned)strlen(three), &back)); }
    for (int i = 0; i < 12; i++) pc_input_change(PCI_OPT_SENS, 1);
    { PciConfig k; pc_input_get_config(&k); assert(k.sensitivity == PCI_SENS_MAX); }   // clamps, no wrap
    assert(pc_input_initialize(ini.c_str()));                                        // reload from the file
    { PciConfig k; pc_input_get_config(&k); assert(pci_preset_of(&k) == PCI_PRESET_CLASSIC && k.look_mode == PCI_LOOK_OFF && k.sensitivity == 10); }
    { PciConfig d; pci_defaults(&d); assert(pc_input_set_config(&d)); }
    assert(!std::filesystem::exists(ini + ".tmp"));
    // one-frame synthetic presses: one per step, a release step between two presses of one button
    pc_input_synthetic_queue(0x4000); pc_input_synthetic_queue(0x4000); pc_input_synthetic_queue(0x1000);
    assert(pc_input_synthetic_take() == 0x4000 && pc_input_synthetic_take() == 0 && pc_input_synthetic_take() == 0x4000);
    assert(pc_input_synthetic_take() == 0x1000 && pc_input_synthetic_take() == 0);
    // menu mouse: wheel = d-pad, left = Cross, right = Circle, side buttons = L1 / R1
    pc_input_set_menu(1); assert(pc_input_menu());
    pc_input_mouse_wheel(2); pc_input_mouse_button(PCI_VK_LBUTTON, 1); pc_input_mouse_button(PCI_VK_LBUTTON, 0);
    pc_input_mouse_button(PCI_VK_RBUTTON, 1); pc_input_mouse_button(PCI_VK_RBUTTON, 0); pc_input_mouse_wheel(-1);
    pc_input_mouse_button(PCI_VK_XBUTTON2, 1); pc_input_mouse_button(PCI_VK_XBUTTON2, 0);
    { const uint32_t want[] = {0x10, 0, 0x10, 0x4000, 0x2000, 0x40, 0x800, 0}; for (uint32_t w : want) assert(pc_input_synthetic_take() == w); }
    assert(!pc_input_capture_wanted());
    float x = 1, y = 1; pc_input_mouse_motion(50, 50); assert(!pc_input_camera_take(0, &x, &y) && x == 0 && y == 0);   // no look in menus
    // field: hold right mouse = look; the wheel waits for the chase camera
    pc_input_set_menu(0);
    pc_input_mouse_wheel(3); assert(pc_input_wheel_take() == 3 && pc_input_wheel_take() == 0);
    pc_input_mouse_motion(100, -40); assert(!pc_input_camera_take(0, &x, &y));          // not looking yet
    pc_input_mouse_button(PCI_VK_RBUTTON, 1); assert(pc_input_capture_wanted());
    pc_input_mouse_motion(100, -40); pc_input_mouse_motion(20, 0);
    assert(pc_input_camera_take(0, &x, &y) && std::fabs(x - 120 * pci_sens_rad(5)) < 1e-6f && std::fabs(y + 40 * pci_sens_rad(5)) < 1e-6f);
    assert(!pc_input_camera_take(0, &x, &y) && !pc_input_camera_take(1, nullptr, nullptr));
    pc_input_mouse_button(PCI_VK_RBUTTON, 0); assert(!pc_input_capture_wanted());
    { PciConfig d; pc_input_get_config(&d); d.invert_y = 1; assert(pc_input_set_config(&d)); }
    pc_input_mouse_button(PCI_VK_RBUTTON, 1); pc_input_mouse_motion(0, 10);
    assert(pc_input_camera_take(0, &x, &y) && x == 0 && std::fabs(y + 10 * pci_sens_rad(5)) < 1e-6f);
    pc_input_set_menu(1); assert(!pc_input_capture_wanted());   // a menu opening ends the look
    pc_input_set_menu(0); pc_input_mouse_button(PCI_VK_RBUTTON, 0);
    // poll: the user's devices are ignored while the harness blocks them; KEY_FILE input still works
    PciPadState io{0, 128, 128, 128, 128};
    pc_input_poll(&io, 1);
    pc_input_mouse_button(PCI_VK_RBUTTON, 1); assert(!pc_input_capture_wanted());       // blocked: ignored
    { std::ofstream f(kf, std::ios::binary); f << "key Space+W 300\nsynth 0x0008\n"; }
    wait_ms(30); io = {0, 128, 128, 128, 128}; pc_input_poll(&io, 1);
    assert(io.buttons == (1u << PCI_CROSS) && io.ly == 0 && std::filesystem::file_size(kf) == 0);
    assert(pc_input_synthetic_take() == 0x0008);
    { std::ofstream f(kf, std::ios::binary); f << "button MouseMiddle 200\n"; }
    wait_ms(30); io = {(uint16_t)(1u << PCI_SQUARE), 128, 128, 128, 128}; pc_input_poll(&io, 1);
    assert(io.buttons == ((1u << PCI_SQUARE) | (1u << PCI_CROSS) | (1u << PCI_R3)));   // controller + keys + mouse together
    wait_ms(320); io = {0, 128, 128, 128, 128}; pc_input_poll(&io, 1);
    assert(io.buttons == 0 && io.ly == 128);                                            // holds expired
    { std::ofstream f(kf, std::ios::binary); f << "button MouseRight 400\nmouse 300 0 0\n"; }
    wait_ms(30); pc_input_camera_take(0, nullptr, nullptr);   // a camera hook is running
    io = {0, 128, 128, 128, 128}; pc_input_poll(&io, 1);
    assert(pc_input_camera_take(0, &x, &y) && std::fabs(x - 300 * pci_sens_rad(5)) < 1e-6f);
    // no camera hook for a while: mouse look falls back to the right stick (inverse quartic)
    wait_ms(200);
    { std::ofstream f(kf, std::ios::binary); f << "mouse 400 0 0\n"; }
    bool turned = false;
    for (int i = 0; i < 20 && !turned; i++) { wait_ms(5); io = {0, 128, 128, 128, 128}; pc_input_poll(&io, 1); turned = io.rx > 128; }
    assert(turned && io.ry >= 127 && io.ry <= 129);
    { std::ofstream f(kf, std::ios::binary); f << "wheel 1\n"; }
    wait_ms(30); pc_input_poll(&io, 1); assert(pc_input_wheel_take() == 1);
    std::filesystem::remove_all(dir);
    std::puts("PC input: action table, modifiers, merge, presets, controls.ini, camera curve, synthetic presses, menu mouse, KEY_FILE passed.");
    return 0;
}
