// WKC local (assign buttons): host-only tests for choosing a command slot's Cross Hotbar button / keyboard key on Edit Commands
// (libs/input/pc_hotbar.c pcx_assign, pch_assign_key, pcx_reset_line, pch_reset_line, pcx_capture_*) and the quit question's
// state (WKC local (exit game): libs/input/pc_input.c pc_input_exit_*).
#include "pc_hotbar.h"
#include "pc_input.h"
#include <cstdio>
#include <cstring>

static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static PchAction P(int l, int s) { PchAction a{}; a.kind = PCH_PALETTE; a.line = (uint8_t)l; a.slot = (uint8_t)s; return a; }
static PchAction SK(uint32_t id) { PchAction a{}; a.kind = PCH_SKILL; a.id = id; return a; }
static PchAction SY(int s) { PchAction a{}; a.kind = PCH_SYSTEM; a.id = (uint32_t)s; return a; }
static PchCmdEntry E(uint32_t id, int combo = 0) { PchCmdEntry e{}; e.filled = 1; e.combo = (uint8_t)combo; e.id = id; return e; }
static bool eq(const PchAction& a, const PchAction& b) { return pch_action_equal(&a, &b) != 0; }
static void lines_of(PchCmdEntry lines[PCH_LINES][PCH_LINE_SLOTS]) {
    std::memset(lines, 0, sizeof(PchCmdEntry) * PCH_LINES * PCH_LINE_SLOTS);
    for (int l = 0; l < 4; l++) for (int s = 0; s < 7; s++) lines[l][s] = E(0x1000u + (uint32_t)(l * 16 + s));
}
static uint16_t key(char c, uint16_t mods = 0) { return (uint16_t)(mods | (uint8_t)c); }

static void test_cross() {
    PchConfig c; pch_config_defaults(&c);
    PcxLayout x; pcx_layout_defaults(&x);
    PchCmdEntry L[PCH_LINES][PCH_LINE_SLOTS]; lines_of(L);
    // Example: line 1 slot 7 (on L2 Cross) to L2 Square -> Defend (the 8th button) moves to L2 Cross
    PchAssign r;
    CHECK(pcx_assign(&x, 0, L, 0, 6, 0, 0, 7, &r) == PCH_AS_SWAPPED);
    CHECK(eq(x.a[0][0][0][7], P(0, 6)) && eq(x.a[0][0][0][6], SY(PCH_SYS_DEFEND)));
    CHECK(r.other.kind == PCH_SYSTEM && r.other.id == PCH_SYS_DEFEND && r.other_moved && r.oset == 0 && r.oside == 0 && r.oxslot == 6);
    CHECK(r.set == 0 && r.side == 0 && r.xslot == 7);
    PchSlotLabel lb; CHECK(pch_slot_label(1, &c, nullptr, &x, 0, L, 0, 6, &lb) && lb.xslot == 7 && lb.count == 1);
    // the same button again: nothing changes
    PcxLayout before = x;
    CHECK(pcx_assign(&x, 0, L, 0, 6, 0, 0, 7, &r) == PCH_AS_SAME && !std::memcmp(&before, &x, sizeof x));
    // to the right side (another command slot): a plain swap across sides
    CHECK(pcx_assign(&x, 0, L, 0, 0, 0, 1, 2, &r) == PCH_AS_SWAPPED);
    CHECK(eq(x.a[0][0][1][2], P(0, 0)) && eq(x.a[0][0][0][0], P(1, 2)) && eq(r.other, P(1, 2)));
    CHECK(pch_slot_label(1, &c, nullptr, &x, 0, L, 1, 2, &lb) && lb.side == 0 && lb.xslot == 0);
    // to an empty set: the old place is empty after it
    CHECK(pcx_assign(&x, 0, L, 2, 3, 4, 1, 5, &r) == PCH_AS_SWAPPED && r.other.kind == PCH_NONE);
    CHECK(eq(x.a[0][4][1][5], P(2, 3)) && x.a[0][1][0][3].kind == PCH_NONE);
    CHECK(pcx_nonempty(&x, 0) & (1u << 4));
    // not on any bar: placed; what was there is no longer on the bars
    x.a[0][0][1][4] = PchAction{};   // line 2 slot 5 removed from the bars
    for (int t = 0; t < PCX_SETS; t++) for (int d = 0; d < 2; d++) for (int k = 0; k < 8; k++) if (eq(x.a[0][t][d][k], P(1, 4))) x.a[0][t][d][k] = PchAction{};
    CHECK(!pch_slot_label(1, &c, nullptr, &x, 0, L, 1, 4, &lb));
    CHECK(pcx_assign(&x, 0, L, 1, 4, 0, 0, 1, &r) == PCH_AS_PLACED && eq(r.other, P(0, 1)) && !r.other_moved && eq(x.a[0][0][0][1], P(1, 4)));
    // a skill picked from the list (by id) at its first place on the lines counts as that command slot's place
    PcxLayout y; pcx_layout_defaults(&y);
    y.a[0][2][0][0] = SK(L[0][2].id);
    CHECK(pcx_assign(&y, 0, L, 0, 2, 3, 0, 0, &r) == PCH_AS_SWAPPED);   // the first place is still set 1 L2 Down (P1.3)
    CHECK(eq(y.a[0][3][0][0], P(0, 2)) && y.a[0][0][0][2].kind == PCH_NONE);
    // bad input
    CHECK(pcx_assign(&y, 0, L, 0, 7, 0, 0, 0, &r) == PCH_AS_FAIL && pcx_assign(&y, 0, L, 0, 0, 8, 0, 0, &r) == PCH_AS_FAIL);
    CHECK(pcx_assign(&y, 0, L, 0, 0, 0, 2, 0, &r) == PCH_AS_FAIL && pcx_assign(&y, 0, L, 0, 0, 0, 0, 8, &r) == PCH_AS_FAIL);
    CHECK(pcx_assign(nullptr, 0, L, 0, 0, 0, 0, 0, &r) == PCH_AS_FAIL);
    // Incorruptus is never touched by the normal form
    PcxLayout d; pcx_layout_defaults(&d);
    CHECK(!std::memcmp(x.a[1], d.a[1], sizeof x.a[1]));
    // reset a line: its default side, all 8 buttons
    pcx_reset_line(&x, 0, 0);
    CHECK(!std::memcmp(x.a[0][0][0], d.a[0][0][0], sizeof x.a[0][0][0]));
    pcx_reset_line(&x, 0, 2); CHECK(!std::memcmp(x.a[0][1][0], d.a[0][1][0], sizeof x.a[0][1][0]));
    int s = -1, sd = -1;
    CHECK(pcx_default_side(0, &s, &sd) && s == 0 && sd == 0); CHECK(pcx_default_side(1, &s, &sd) && s == 0 && sd == 1);
    CHECK(pcx_default_side(2, &s, &sd) && s == 1 && sd == 0); CHECK(!pcx_default_side(4, &s, &sd));
}

static void test_keys() {
    PchConfig c; pch_config_defaults(&c);
    PchLayout kb; pch_layout_defaults(&kb);
    PchCmdEntry L[PCH_LINES][PCH_LINE_SLOTS]; lines_of(L);
    PchAssign r;
    // a key another bar slot has (Shift+3 = bar 2 slot 3 = line 2 slot 3): the CONTENTS swap, the keys stay
    const PchConfig c0 = c;
    CHECK(pch_assign_key(&c, &kb, 0, L, 0, 0, key('3', PCI_MOD_SHIFT), &r) == PCH_AS_SWAPPED);
    CHECK(!std::memcmp(c.key, c0.key, sizeof c.key));
    CHECK(eq(kb.a[0][1][2], P(0, 0)) && eq(kb.a[0][0][0], P(1, 2)) && eq(r.other, P(1, 2)) && r.obar == 0 && r.oslot == 0 && r.okey == key('1'));
    PchSlotLabel lb;
    CHECK(pch_slot_label(2, &c, &kb, nullptr, 0, L, 0, 0, &lb) && lb.key == key('3', PCI_MOD_SHIFT));
    CHECK(pch_slot_label(2, &c, &kb, nullptr, 0, L, 1, 2, &lb) && lb.key == key('1'));
    // the same key again
    CHECK(pch_assign_key(&c, &kb, 0, L, 0, 0, key('3', PCI_MOD_SHIFT), &r) == PCH_AS_SAME);
    // a key no bar slot has (Q): the command slot's bar slot gets it; its old key fires nothing
    CHECK(pch_assign_key(&c, &kb, 0, L, 0, 2, key('Q'), &r) == PCH_AS_KEY_SET && r.freed_key == key('3') && r.bar == 0 && r.slot == 2);
    CHECK(c.key[0][2] == key('Q') && eq(kb.a[0][0][2], P(0, 2)));
    CHECK(pch_slot_label(2, &c, &kb, nullptr, 0, L, 0, 2, &lb) && lb.key == key('Q'));
    // a bar slot whose action is empty, holding a key: the command slot moves there, its old bar slot becomes empty
    kb.a[0][3][11] = PchAction{};   // bar 4 slot 12 (Alt+=) empty
    CHECK(pch_assign_key(&c, &kb, 0, L, 0, 3, c.key[3][11], &r) == PCH_AS_SWAPPED && r.other.kind == PCH_NONE);
    CHECK(eq(kb.a[0][3][11], P(0, 3)) && kb.a[0][0][3].kind == PCH_NONE);
    // a mouse button (and nothing at all) is refused, as in Key Bind & Controls
    CHECK(pch_assign_key(&c, &kb, 0, L, 0, 4, PCI_VK_XBUTTON1, &r) == PCH_AS_FAIL && pch_assign_key(&c, &kb, 0, L, 0, 4, 0, &r) == PCH_AS_FAIL);
    // not on any bar, a key some slot has: placed there
    for (int b = 0; b < PCH_BARS; b++) for (int s = 0; s < PCH_SLOTS; s++) if (eq(kb.a[0][b][s], P(2, 5))) kb.a[0][b][s] = PchAction{};
    CHECK(!pch_slot_label(2, &c, &kb, nullptr, 0, L, 2, 5, &lb));
    CHECK(pch_assign_key(&c, &kb, 0, L, 2, 5, key('9'), &r) == PCH_AS_PLACED && eq(kb.a[0][0][8], P(2, 5)) && eq(r.other, P(3, 1)));
    // not on any bar, a key nobody has: the first empty bar slot WITHOUT a key (bar 5 slot 1) gets both
    for (int b = 0; b < PCH_BARS; b++) for (int s = 0; s < PCH_SLOTS; s++) if (eq(kb.a[0][b][s], P(2, 6))) kb.a[0][b][s] = PchAction{};
    CHECK(pch_assign_key(&c, &kb, 0, L, 2, 6, key('E', PCI_MOD_CTRL), &r) == PCH_AS_NEW_SLOT && r.bar == 4 && r.slot == 0 && r.replaced_key == 0);
    CHECK(eq(kb.a[0][4][0], P(2, 6)) && c.key[4][0] == key('E', PCI_MOD_CTRL));
    // no empty bar slot at all: refused, nothing changed
    PchLayout full = kb; for (int b = 0; b < PCH_BARS; b++) for (int s = 0; s < PCH_SLOTS; s++) if (full.a[0][b][s].kind == PCH_NONE) full.a[0][b][s] = SY(PCH_SYS_CHAT);
    for (int b = 0; b < PCH_BARS; b++) for (int s = 0; s < PCH_SLOTS; s++) if (eq(full.a[0][b][s], P(1, 6))) full.a[0][b][s] = SY(PCH_SYS_CHAT);
    PchConfig cf = c; const PchLayout fb = full;
    CHECK(pch_assign_key(&cf, &full, 0, L, 1, 6, key('Z'), &r) == PCH_AS_NO_ROOM && !std::memcmp(&fb, &full, sizeof full) && !std::memcmp(cf.key, c.key, sizeof c.key));
    // reset line 1: bar 1 slots 1-7 + keys 1-7 back; the default keys are taken back from other slots
    c.key[6][3] = key('2');   // someone else got "2"
    pch_reset_line(&c, &kb, 0, 0);
    PchLayout d; pch_layout_defaults(&d);
    for (int s = 0; s < 7; s++) { CHECK(eq(kb.a[0][0][s], d.a[0][0][s])); CHECK(c.key[0][s] == key((char)('1' + s))); }
    CHECK(c.key[6][3] == 0);
    CHECK(pch_slot_label(2, &c, &kb, nullptr, 0, L, 0, 2, &lb) && lb.key == key('3'));
    // the Incorruptus set is never touched
    CHECK(!std::memcmp(kb.a[1], d.a[1], sizeof kb.a[1]));
}

static void test_capture() {
    PcxConfig xc; pcx_config_defaults(&xc);
    const uint16_t L2 = 1u << PCI_L2, R2 = 1u << PCI_R2, L1 = 1u << PCI_L1, R1 = 1u << PCI_R1, L3 = 1u << PCI_L3;
    const uint16_t SQ = 1u << PCI_SQUARE, TRI = 1u << PCI_TRIANGLE, CIR = 1u << PCI_CIRCLE, UP = 1u << PCI_UP;
    PcxCapture c; int side = -1, k = -1;
    // the L3 that opened it is still held: nothing until released; a face button without a side does nothing
    pcx_capture_begin(&c, 0, L3, 0);
    CHECK(pcx_capture_feed(&c, &xc, L3, 0, &side, &k) == PCX_CAP_NONE);
    CHECK(pcx_capture_feed(&c, &xc, SQ, 0, &side, &k) == PCX_CAP_NONE && c.active);
    // hold L2, press Square: left side, slot 7
    CHECK(pcx_capture_feed(&c, &xc, L2, 0, &side, &k) == PCX_CAP_NONE);
    CHECK(pcx_capture_feed(&c, &xc, L2 | SQ, 0, &side, &k) == PCX_CAP_PICK && side == 0 && k == 7 && !c.active);
    // R1 / L1: the set (wraps), with or without a side held; then R2 + Up
    pcx_capture_begin(&c, 0, 0, 0);
    CHECK(pcx_capture_feed(&c, &xc, R1, 0, &side, &k) == PCX_CAP_SET && c.set == 1);
    CHECK(pcx_capture_feed(&c, &xc, 0, 0, &side, &k) == PCX_CAP_NONE);
    CHECK(pcx_capture_feed(&c, &xc, L1, 0, &side, &k) == PCX_CAP_SET && c.set == 0);
    CHECK(pcx_capture_feed(&c, &xc, 0, 0, &side, &k) == PCX_CAP_NONE);
    CHECK(pcx_capture_feed(&c, &xc, L1, 0, &side, &k) == PCX_CAP_SET && c.set == 7);
    CHECK(pcx_capture_feed(&c, &xc, R2, 0, &side, &k) == PCX_CAP_NONE);
    CHECK(pcx_capture_feed(&c, &xc, R2 | R1, 0, &side, &k) == PCX_CAP_SET && c.set == 0);
    CHECK(pcx_capture_feed(&c, &xc, R2 | UP, 0, &side, &k) == PCX_CAP_PICK && side == 1 && k == 0);
    // no side held: Circle cancels, Triangle resets; with a side held they are picks
    pcx_capture_begin(&c, 2, 0, 0);
    CHECK(pcx_capture_feed(&c, &xc, TRI, 0, &side, &k) == PCX_CAP_RESET);
    pcx_capture_begin(&c, 2, 0, 0);
    CHECK(pcx_capture_feed(&c, &xc, CIR, 0, &side, &k) == PCX_CAP_CANCEL);
    pcx_capture_begin(&c, 2, 0, 0);
    CHECK(pcx_capture_feed(&c, &xc, R2 | CIR, 0, &side, &k) == PCX_CAP_PICK && side == 1 && k == 5 && c.set == 2);
    // the keyboard's arm key (Cross Hotbar keys) arms a side too
    pcx_capture_begin(&c, 0, 0, 0);
    CHECK(pcx_capture_feed(&c, &xc, SQ, PCX_IN_KEY(PCX_B_ARM_L), &side, &k) == PCX_CAP_PICK && side == 0 && k == 7);
    // rebound sides (L1 / R1 arm, set buttons none): L1 + Triangle
    PcxConfig rb = xc; rb.pad[PCX_B_ARM_L] = PCI_L1; rb.pad[PCX_B_ARM_R] = PCI_R1; rb.pad[PCX_B_NEXT] = PCI_PAD_NONE; rb.pad[PCX_B_PREV] = PCI_PAD_NONE;
    pcx_capture_begin(&c, 0, 0, 0);
    CHECK(pcx_capture_feed(&c, &rb, L1 | TRI, 0, &side, &k) == PCX_CAP_PICK && side == 0 && k == 4);
    PcxCapture off{}; CHECK(pcx_capture_feed(&off, &xc, L2 | SQ, 0, &side, &k) == PCX_CAP_NONE);
}

static void test_exit_state() {
    CHECK(pc_input_exit_state() == PCI_EXIT_NONE);
    pc_input_exit_answer(1); CHECK(pc_input_exit_state() == PCI_EXIT_NONE);   // no answer without a question
    pc_input_exit_ask(); CHECK(pc_input_exit_state() == PCI_EXIT_ASK);
    pc_input_exit_ask(); CHECK(pc_input_exit_state() == PCI_EXIT_ASK);
    pc_input_exit_answer(0); CHECK(pc_input_exit_state() == PCI_EXIT_NONE);   // No
    pc_input_exit_ask(); pc_input_exit_answer(1); CHECK(pc_input_exit_state() == PCI_EXIT_YES);
    pc_input_exit_ask(); CHECK(pc_input_exit_state() == PCI_EXIT_YES);        // asking again cannot undo a Yes
    pc_input_exit_answer(0); CHECK(pc_input_exit_state() == PCI_EXIT_YES);
}

static void test_runtime() {
    // the character's own profile is written (created from the first-use layout), the state text round-trips
    pc_hotbar_initialize("");
    PcxLayout x; pcx_layout_defaults(&x); x.a[0][5][1][3] = P(2, 2);
    PchLayout kb; pch_layout_defaults(&kb); kb.a[0][9][11] = P(1, 1);
    CHECK(pc_hotbar_set_profile(0x1234u, &kb, nullptr));
    CHECK(pc_hotbar_set_profile(0x1234u, nullptr, &x));
    PchLayout kb2; PcxLayout x2; pc_hotbar_get_profile(0x1234u, &kb2, &x2);
    CHECK(eq(kb2.a[0][9][11], P(1, 1)) && eq(x2.a[0][5][1][3], P(2, 2)));
    pc_hotbar_get_profile(0x9999u, &kb2, &x2);
    PchLayout d; pch_layout_defaults(&d); CHECK(!std::memcmp(&kb2, &d, sizeof d));
    pc_hotbar_assign_state_set("as_open=1\n"); char t[64]; CHECK(pc_hotbar_assign_state_text(t, sizeof t) == 10 && !std::strcmp(t, "as_open=1\n"));
}

int main() {
    test_cross(); test_keys(); test_capture(); test_exit_state(); test_runtime();
    std::printf("assign buttons: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
