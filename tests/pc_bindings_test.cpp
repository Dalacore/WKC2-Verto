/* WKC local (hotbar P2): the Key Bindings screen's logic -- host only, no game, window or devices.
 * Rows / groups, cell text, capture (keys, chords, a modifier alone, mouse buttons, controller buttons, held keys
 * at the start, cancel, timeout), conflicts (and the Classic preset's arrows not being one), "Remove it there",
 * set / clear / compaction, Reset row / Reset all / presets, the controller remap, and the controls.ini round trip
 * (including files written by Phase 1). */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "pc_bindings.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

struct In { uint8_t k[256]{}; uint16_t pad = 0; int ui = 0;
            PcbInput get() const { return PcbInput{k, pad, ui}; } };
static int feed(PcbCapture& c, const In& in, double t, uint16_t* v) { const PcbInput p = in.get(); return pcb_capture_feed(&c, &p, t, v); }
static std::string text(const PciConfig& c, int a, int col) { char b[64]; return pcb_cell_text(&c, a, col, b, sizeof b); }
static bool round_trip(const PciConfig& c)
{
    char t[8192]; const int n = pci_serialize(&c, t, sizeof t); assert(n > 0);
    PciConfig back; if (!pci_parse(t, (unsigned)n, &back)) return false;
    return !memcmp(&back, &c, sizeof c);
}

int main()
{
    PciConfig c; pci_defaults(&c);
    // ---- rows ----
    {
        bool seen[PCI_ACTION_COUNT] = {};
        int last_group = -1;
        for (int i = 0; i < pcb_row_count(); i++) {
            const PcbRow* r = pcb_row(i); assert(r && r->what && r->what[0]);
            assert(r->group >= last_group && r->group < PCB_GROUP_COUNT); last_group = r->group;   // grouped, in order
            assert(!seen[r->action]); seen[r->action] = true;
            assert(pcb_group_label(r->group)[0]);
        }
        for (int a = 0; a < PCI_ACTION_COUNT; a++) assert(seen[a]);   // every action has exactly one row
        assert(!pcb_row(-1) && !pcb_row(pcb_row_count()));
        assert(pcb_has_pad(PCI_CROSS) && pcb_has_pad(PCI_SELECT) && !pcb_has_pad(PCI_LS_UP) && !pcb_has_pad(PCI_UI_BINDINGS));
    }
    // ---- cell text, defaults ----
    assert(text(c, PCI_CROSS, PCB_COL_KEY1) == "Space" && text(c, PCI_CROSS, PCB_COL_KEY2) == "-");
    assert(text(c, PCI_CIRCLE, PCB_COL_KEY2) == "Backspace" && text(c, PCI_L2, PCB_COL_KEY1) == "Shift+Tab");
    assert(text(c, PCI_CROSS, PCB_COL_PAD) == "Cross" && text(c, PCI_R1, PCB_COL_PAD) == "R1");
    assert(text(c, PCI_UI_BINDINGS, PCB_COL_KEY1) == "F1" && text(c, PCI_UI_HUD, PCB_COL_KEY1) == "F2" && text(c, PCI_R3, PCB_COL_KEY2) == "MouseMiddle");
    assert(pci_pad_identity(&c) && pcb_any_conflict(&c) == 0);
    for (int i = 0; i < pcb_row_count(); i++) assert(pcb_row_is_default(&c, pcb_row(i)->action));
    // ---- capture: a plain key, with the press that opened it still held ----
    {
        PcbCapture cap; In in; uint16_t v = 0;
        in.k[0x0D] = 1;                                                  // Enter opened the capture
        pcb_capture_begin(&cap, PCI_CROSS, PCB_COL_KEY1, nullptr, 0); assert(cap.active);
        PcbInput p0 = in.get(); pcb_capture_begin(&cap, PCI_CROSS, PCB_COL_KEY1, &p0, 0);
        assert(feed(cap, in, 10, &v) == PCB_CAP_NONE);                   // still held: not a new key
        in.k[0x0D] = 0; assert(feed(cap, in, 20, &v) == PCB_CAP_NONE);
        in.k['J'] = 1; assert(feed(cap, in, 30, &v) == PCB_CAP_BOUND && v == 'J' && !cap.active);
        assert(feed(cap, in, 40, &v) == PCB_CAP_NONE);                   // inactive afterwards
        in.k['J'] = 0; in.k[0x0D] = 1; p0 = in.get(); pcb_capture_begin(&cap, PCI_CROSS, PCB_COL_KEY1, &p0, 0);
        in.k[0x0D] = 0; feed(cap, in, 1, &v); in.k[0x0D] = 1;
        assert(feed(cap, in, 2, &v) == PCB_CAP_BOUND && v == 0x0D);       // Enter again after a release: binds Enter
    }
    // ---- capture: chords, a modifier alone, generic modifier codes ignored ----
    {
        PcbCapture cap; In in; uint16_t v = 0; PcbInput p0 = in.get();
        pcb_capture_begin(&cap, PCI_SQUARE, PCB_COL_KEY2, &p0, 0);
        in.k[0x10] = in.k[0xA0] = 1; assert(feed(cap, in, 5, &v) == PCB_CAP_NONE);   // Shift down: waiting
        in.k['1'] = 1; assert(feed(cap, in, 6, &v) == PCB_CAP_BOUND && v == (PCI_MOD_SHIFT | '1'));
        In e; p0 = e.get(); pcb_capture_begin(&cap, PCI_WALK, PCB_COL_KEY1, &p0, 0);
        e.k[0x11] = e.k[0xA3] = 1; assert(feed(cap, e, 5, &v) == PCB_CAP_NONE);      // RCtrl down
        e.k[0x11] = e.k[0xA3] = 0; assert(feed(cap, e, 6, &v) == PCB_CAP_BOUND && v == 0xA3);   // ... and up alone
        In f; p0 = f.get(); pcb_capture_begin(&cap, PCI_L1, PCB_COL_KEY1, &p0, 0);
        f.k[0x11] = f.k[0xA2] = f.k[0x12] = f.k[0xA4] = 1; feed(cap, f, 1, &v);
        f.k[0x74] = 1; assert(feed(cap, f, 2, &v) == PCB_CAP_BOUND && v == (PCI_MOD_CTRL | PCI_MOD_ALT | 0x74));   // Ctrl+Alt+F5
        In g; p0 = g.get(); pcb_capture_begin(&cap, PCI_L1, PCB_COL_KEY1, &p0, 0);
        g.k[0x5B] = 1; assert(feed(cap, g, 1, &v) == PCB_CAP_NONE);      // the Windows key is never bound
        g.k[0x1B] = 1; assert(feed(cap, g, 2, &v) == PCB_CAP_BOUND && v == 0x1B);    // Escape IS bindable in key boxes
    }
    // ---- capture: mouse buttons; a click on the box's own buttons does not bind ----
    {
        PcbCapture cap; In in; uint16_t v = 0; PcbInput p0 = in.get();
        pcb_capture_begin(&cap, PCI_R3, PCB_COL_KEY1, &p0, 0);
        in.k[PCI_VK_LBUTTON] = 1; in.ui = 1; assert(feed(cap, in, 1, &v) == PCB_CAP_NONE);   // over Cancel
        in.ui = 0; assert(feed(cap, in, 2, &v) == PCB_CAP_NONE);          // still the same press
        in.k[PCI_VK_LBUTTON] = 0; feed(cap, in, 3, &v);
        in.k[PCI_VK_XBUTTON1] = 1; assert(feed(cap, in, 4, &v) == PCB_CAP_BOUND && v == PCI_VK_XBUTTON1);
    }
    // ---- capture: controller buttons; cancels; timeout ----
    {
        PcbCapture cap; In in; uint16_t v = 0;
        in.pad = 1u << PCI_CROSS; PcbInput p0 = in.get();                 // Cross opened it
        pcb_capture_begin(&cap, PCI_CROSS, PCB_COL_PAD, &p0, 0);
        assert(feed(cap, in, 1, &v) == PCB_CAP_NONE);
        in.pad = 0; feed(cap, in, 2, &v);
        in.k['Q'] = 1; assert(feed(cap, in, 3, &v) == PCB_CAP_NONE && cap.active);   // keys do nothing in a controller box
        in.pad = 1u << PCI_SQUARE; assert(feed(cap, in, 4, &v) == PCB_CAP_BOUND && v == PCI_SQUARE);
        In e; p0 = e.get(); pcb_capture_begin(&cap, PCI_CROSS, PCB_COL_PAD, &p0, 0);
        e.k[0x1B] = 1; assert(feed(cap, e, 1, &v) == PCB_CAP_CANCEL);    // Escape cancels a controller box
        In m; p0 = m.get(); pcb_capture_begin(&cap, PCI_CROSS, PCB_COL_PAD, &p0, 0);
        m.k[PCI_VK_RBUTTON] = 1; assert(feed(cap, m, 1, &v) == PCB_CAP_CANCEL);
        In k; p0 = k.get(); pcb_capture_begin(&cap, PCI_CROSS, PCB_COL_KEY1, &p0, 0);
        k.pad = 1u << PCI_CROSS; assert(feed(cap, k, 1, &v) == PCB_CAP_NONE);       // a controller button in a key box: nothing
        k.pad |= 1u << PCI_CIRCLE; assert(feed(cap, k, 2, &v) == PCB_CAP_CANCEL);   // ... except Circle = cancel
        In t; p0 = t.get(); pcb_capture_begin(&cap, PCI_CROSS, PCB_COL_KEY1, &p0, 100);
        assert(feed(cap, t, 100 + PCB_CAPTURE_TIMEOUT_MS - 1, &v) == PCB_CAP_NONE);
        assert(feed(cap, t, 100 + PCB_CAPTURE_TIMEOUT_MS, &v) == PCB_CAP_TIMEOUT && !cap.active);
        p0 = t.get(); pcb_capture_begin(&cap, PCI_CROSS, PCB_COL_KEY1, &p0, 0); pcb_capture_cancel(&cap);
        t.k['Z'] = 1; assert(feed(cap, t, 1, &v) == PCB_CAP_NONE);
    }
    // ---- set / clear / compaction ----
    {
        PciConfig d = c;
        pcb_set(&d, PCI_CROSS, PCB_COL_KEY2, 'J'); assert(d.bind[PCI_CROSS][0] == 0x20 && d.bind[PCI_CROSS][1] == 'J');
        pcb_set(&d, PCI_CROSS, PCB_COL_KEY2, 0x20); assert(d.bind[PCI_CROSS][1] == 0);    // the same key twice: once
        pcb_set(&d, PCI_CROSS, PCB_COL_KEY2, 'J'); pcb_clear(&d, PCI_CROSS, PCB_COL_KEY1);
        assert(d.bind[PCI_CROSS][0] == 'J' && d.bind[PCI_CROSS][1] == 0);                 // Key 2 moves up
        pcb_clear(&d, PCI_CROSS, PCB_COL_PAD); assert(d.pad[PCI_CROSS] == PCI_PAD_NONE && text(d, PCI_CROSS, PCB_COL_PAD) == "None");
        pcb_clear(&d, PCI_LS_UP, PCB_COL_PAD); pcb_set(&d, PCI_LS_UP, PCB_COL_PAD, 3);   // no controller cell: ignored
        pcb_set(&d, PCI_SQUARE, PCB_COL_PAD, 99); assert(d.pad[PCI_SQUARE] == PCI_SQUARE); // out of range: ignored
        pcb_set(&d, -1, 0, 'A'); pcb_set(&d, PCI_ACTION_COUNT, 0, 'A'); pcb_clear(&d, 999, 0);
    }
    // ---- conflicts and the fix ----
    {
        PciConfig d = c;
        pcb_set(&d, PCI_TRIANGLE, PCB_COL_KEY2, 'W');                     // W is also Left stick up
        PcbCell o[8]; int n = pcb_conflicts(&d, PCI_TRIANGLE, PCB_COL_KEY2, o, 8);
        assert(n == 1 && o[0].action == PCI_LS_UP && o[0].col == PCB_COL_KEY1);
        n = pcb_conflicts(&d, PCI_LS_UP, PCB_COL_KEY1, o, 8); assert(n == 1 && o[0].action == PCI_TRIANGLE);
        assert(pcb_any_conflict(&d) == 2);
        assert(pcb_conflicts(&d, PCI_TRIANGLE, PCB_COL_KEY1, o, 8) == 0);      // E alone is fine
        assert(pcb_unbind_others(&d, PCI_TRIANGLE, PCB_COL_KEY2) == 1);
        assert(d.bind[PCI_LS_UP][0] == 0 && d.bind[PCI_TRIANGLE][1] == 'W' && pcb_any_conflict(&d) == 0);
        PciConfig e = c;                                                   // modifiers are part of the key
        pcb_set(&e, PCI_SELECT, PCB_COL_KEY2, (uint16_t)(PCI_MOD_SHIFT | 0x09)); assert(pcb_conflicts(&e, PCI_SELECT, PCB_COL_KEY2, o, 8) == 1);
        pcb_set(&e, PCI_SELECT, PCB_COL_KEY2, (uint16_t)(PCI_MOD_CTRL | 0x09)); assert(pcb_conflicts(&e, PCI_SELECT, PCB_COL_KEY2, o, 8) == 0);
        PciConfig k = c; pcb_apply_preset(&k, PCI_PRESET_CLASSIC);         // arrows = d-pad AND left stick: not a conflict
        assert(pci_preset_of(&k) == PCI_PRESET_CLASSIC && pcb_any_conflict(&k) == 0);
        pcb_set(&k, PCI_SQUARE, PCB_COL_KEY2, 0x26);                       // ... but Up on a third action is
        assert(pcb_conflicts(&k, PCI_SQUARE, PCB_COL_KEY2, o, 8) == 2);
        PciConfig p = c;                                                   // two game buttons on one controller button
        pcb_set(&p, PCI_SQUARE, PCB_COL_PAD, PCI_CROSS);
        n = pcb_conflicts(&p, PCI_SQUARE, PCB_COL_PAD, o, 8); assert(n == 1 && o[0].action == PCI_CROSS && o[0].col == PCB_COL_PAD);
        assert(pcb_unbind_others(&p, PCI_SQUARE, PCB_COL_PAD) == 1 && p.pad[PCI_CROSS] == PCI_PAD_NONE && p.pad[PCI_SQUARE] == PCI_CROSS);
        p.pad[PCI_L1] = PCI_PAD_NONE; p.pad[PCI_R1] = PCI_PAD_NONE; assert(pcb_conflicts(&p, PCI_L1, PCB_COL_PAD, o, 8) == 0);   // None is not a clash
    }
    // ---- the controller remap ----
    {
        PciConfig d = c;
        assert(pci_pad_remap(&d, (1u << PCI_CROSS) | (1u << PCI_L2)) == ((1u << PCI_CROSS) | (1u << PCI_L2)));
        d.pad[PCI_CROSS] = PCI_CIRCLE; d.pad[PCI_CIRCLE] = PCI_CROSS;      // swap Cross and Circle
        assert(!pci_pad_identity(&d));
        assert(pci_pad_remap(&d, 1u << PCI_CROSS) == (1u << PCI_CIRCLE) && pci_pad_remap(&d, 1u << PCI_CIRCLE) == (1u << PCI_CROSS));
        d.pad[PCI_SQUARE] = PCI_CROSS;                                     // one physical button, two game buttons
        assert(pci_pad_remap(&d, 1u << PCI_CROSS) == ((1u << PCI_CIRCLE) | (1u << PCI_SQUARE)));
        d.pad[PCI_START] = PCI_PAD_NONE; assert(pci_pad_remap(&d, 1u << PCI_START) == 0);
        for (int b = 0; b < PCI_PAD_BUTTONS; b++) assert(pci_pad_parse(pci_pad_name(b), (unsigned)strlen(pci_pad_name(b))) == b);
        assert(pci_pad_parse("none", 4) == (int)PCI_PAD_NONE && pci_pad_parse("Bogus", 5) == -1 && !strcmp(pci_pad_name(-1), "None"));
    }
    // ---- resets and presets ----
    {
        PciConfig d = c;
        pcb_set(&d, PCI_CROSS, PCB_COL_KEY1, 'J'); pcb_set(&d, PCI_CROSS, PCB_COL_PAD, PCI_SQUARE);
        d.look_mode = PCI_LOOK_OFF; d.sensitivity = 9;
        assert(!pcb_row_is_default(&d, PCI_CROSS) && pcb_row_is_default(&d, PCI_CIRCLE));
        pcb_reset_row(&d, PCI_CROSS);
        assert(d.bind[PCI_CROSS][0] == 0x20 && d.pad[PCI_CROSS] == PCI_CROSS && pcb_row_is_default(&d, PCI_CROSS));
        pcb_apply_preset(&d, PCI_PRESET_CLASSIC); pcb_set(&d, PCI_CROSS, PCB_COL_PAD, PCI_SQUARE);
        assert(d.base_preset == PCI_PRESET_CLASSIC && d.pad[PCI_CROSS] == PCI_SQUARE);   // presets keep the controller column
        pcb_set(&d, PCI_L1, PCB_COL_KEY1, 'K'); pcb_reset_row(&d, PCI_L1); assert(d.bind[PCI_L1][0] == 'Q');   // Classic's Q
        pcb_set(&d, PCI_CROSS, PCB_COL_KEY1, 'K'); pcb_reset_row(&d, PCI_CROSS); assert(d.bind[PCI_CROSS][0] == 'Z');
        pcb_set(&d, PCI_R1, PCB_COL_KEY1, 'K'); pcb_reset_all(&d);
        assert(pci_preset_of(&d) == PCI_PRESET_CLASSIC && pci_pad_identity(&d) && d.look_mode == PCI_LOOK_OFF && d.sensitivity == 9);   // mouse kept
        pcb_apply_preset(&d, PCI_PRESET_DEFAULT); assert(pci_preset_of(&d) == PCI_PRESET_DEFAULT && d.base_preset == PCI_PRESET_DEFAULT);
        assert(d.bind[PCI_UI_BINDINGS][0] == 0x70);                         // both presets keep F1 for this screen
    }
    // ---- controls.ini round trip ----
    {
        assert(round_trip(c));
        PciConfig d = c;
        pcb_set(&d, PCI_CROSS, PCB_COL_KEY2, PCI_VK_XBUTTON2); pcb_set(&d, PCI_UI_BINDINGS, PCB_COL_KEY1, (uint16_t)(PCI_MOD_CTRL | 'K'));
        d.pad[PCI_CROSS] = PCI_CIRCLE; d.pad[PCI_CIRCLE] = PCI_CROSS; d.pad[PCI_START] = PCI_PAD_NONE;
        assert(round_trip(d));
        char t[8192]; const int n = pci_serialize(&d, t, sizeof t); const std::string s(t, (size_t)n);
        assert(s.find("pad_cross=Circle\n") != std::string::npos && s.find("pad_circle=Cross\n") != std::string::npos);
        assert(s.find("pad_start=None\n") != std::string::npos && s.find("key_bindings=Ctrl+K\n") != std::string::npos);
        assert(s.find("pad_square") == std::string::npos && s.find("base_preset") == std::string::npos);   // defaults not written
        PciConfig k = c; pcb_apply_preset(&k, PCI_PRESET_CLASSIC); assert(round_trip(k));
        const int m = pci_serialize(&k, t, sizeof t); assert(std::string(t, (size_t)m).find("base_preset=2\n") != std::string::npos);
        PciConfig h = c; h.hint_seen = 1; assert(round_trip(h));               // the start-up hint, once seen, stays off
        { const int q = pci_serialize(&h, t, sizeof t); assert(std::string(t, (size_t)q).find("hint_seen=1\n") != std::string::npos); }
        // a Phase 1 file (no key_bindings / pad_* / base_preset / hint lines) still loads: F1, the identity map, hint on
        const char* p1 = "version=1\nlook_mode=0\nsensitivity=5\ninvert_y=0\nhotbar_style=0\ncross=Space\n";
        PciConfig back; assert(pci_parse(p1, (unsigned)strlen(p1), &back));
        assert(back.bind[PCI_UI_BINDINGS][0] == 0x70 && pci_pad_identity(&back) && back.base_preset == PCI_PRESET_DEFAULT && !back.hint_seen);
        { const char* b3 = "version=1\nhint_seen=2\n"; assert(!pci_parse(b3, (unsigned)strlen(b3), &back)); }
        { const char* b1 = "version=1\npad_cross=Bogus\n"; assert(!pci_parse(b1, (unsigned)strlen(b1), &back)); }
        { const char* b2 = "version=1\npad_bogus=Cross\n"; assert(!pci_parse(b2, (unsigned)strlen(b2), &back)); }
        assert(!pci_parse("version=1\nbase_preset=3\n", 24, &back) && !pci_parse("version=1\nbase_preset=0\n", 24, &back));
        assert(pci_parse("version=1\npad_l2=R2\n", 20, &back) && back.pad[PCI_L2] == PCI_R2);
    }
    std::puts("Key Bindings: rows, cells, capture (keys, chords, modifiers, mouse, controller, cancel, timeout), conflicts, "
              "fixes, remap, resets, presets, controls.ini round trip passed.");
    return 0;
}
