// WKC local (slot labels): host-only tests for the Edit Commands labels (libs/input/pc_hotbar.c pch_slot_label,
// pch_slot_label_text, the screen snapshot exchange and the per-character profile read): which bar slot fires a command
// slot (P<line>.<slot> references, skills / combos by id at their first place on the lines), keyboard keys (a slot with a
// key before one without, "Bar n" without, short Minus / Equals), the Cross Hotbar's side / set / glyph (rebound arm
// buttons), "+n" counts, Original = nothing, Incorruptus form, the first-use layouts.
#include "pc_hotbar.h"
#include "pc_input.h"
#include <cstdio>
#include <cstring>
#include <string>

static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static PchAction P(int l, int s) { PchAction a{}; a.kind = PCH_PALETTE; a.line = (uint8_t)l; a.slot = (uint8_t)s; return a; }
static PchAction SK(uint32_t id) { PchAction a{}; a.kind = PCH_SKILL; a.id = id; return a; }
static PchAction CB(uint32_t id) { PchAction a{}; a.kind = PCH_COMBO; a.id = id; return a; }
static PchCmdEntry E(uint32_t id, int combo = 0) { PchCmdEntry e{}; e.filled = 1; e.combo = (uint8_t)combo; e.id = id; return e; }

static std::string text(const PchSlotLabel& l, const PchConfig& c, int* glyph = nullptr) {
    char b[48]; int g = -2; pch_slot_label_text(&l, &c, b, sizeof b, &g); if (glyph) *glyph = g; return b;
}
static std::string lbl(int style, const PchConfig& c, const PchLayout& kb, const PcxLayout& x, const PchCmdEntry lines[PCH_LINES][PCH_LINE_SLOTS],
                       int line, int slot, int* count = nullptr, int* glyph = nullptr, int form = 0) {
    PchSlotLabel l; const int r = pch_slot_label(style, &c, &kb, &x, form, lines, line, slot, &l);
    if (count) *count = l.count;
    if (!r) { if (glyph) *glyph = -2; return ""; }
    return text(l, c, glyph);
}

static void test_defaults() {
    PchConfig c; pch_config_defaults(&c);
    PchLayout kb; pch_layout_defaults(&kb);
    PcxLayout x; pcx_layout_defaults(&x);
    PchCmdEntry lines[PCH_LINES][PCH_LINE_SLOTS] = {};
    for (int l = 0; l < 3; l++) for (int s = 0; s < 6; s++) lines[l][s] = E(0x1000u + (uint32_t)(l * 16 + s));   // slot 7 of each line empty
    // Original: never anything
    for (int l = 0; l < PCH_LINES; l++) for (int s = 0; s < PCH_LINE_SLOTS; s++) { int n = -1; CHECK(lbl(0, c, kb, x, lines, l, s, &n).empty() && n == 0); }
    // Keyboard Hotbar, first use: line 1 = 1..7, line 2 = Shift+1..7, line 3 = Ctrl+1..7 (the default keys)
    int n = 0, g = 0;
    CHECK(lbl(2, c, kb, x, lines, 0, 0, &n, &g) == "1" && n == 1 && g == -1);
    CHECK(lbl(2, c, kb, x, lines, 0, 2) == "3");
    CHECK(lbl(2, c, kb, x, lines, 1, 4) == "Shift+5");
    CHECK(lbl(2, c, kb, x, lines, 2, 6) == "Ctrl+7");
    CHECK(lbl(2, c, kb, x, lines, 0, 6) == "7");   // an empty command slot: where a skill put there lands
    CHECK(lbl(2, c, kb, x, lines, 3, 0) == "8");   // the S line (bar 1 slots 8-12)
    CHECK(lbl(2, c, kb, x, lines, 3, 5) == "Shift+8");
    // Cross Hotbar, first use: set 1 left = line 1, set 1 right = line 2, set 2 left = line 3
    CHECK(lbl(1, c, kb, x, lines, 0, 0, &n, &g) == "L2" && g == PCI_UP && n == 1);
    CHECK(lbl(1, c, kb, x, lines, 0, 1, &n, &g) == "L2" && g == PCI_RIGHT);
    CHECK(lbl(1, c, kb, x, lines, 0, 4, &n, &g) == "L2" && g == PCI_TRIANGLE);
    CHECK(lbl(1, c, kb, x, lines, 0, 6, &n, &g) == "L2" && g == PCI_CROSS);
    CHECK(lbl(1, c, kb, x, lines, 1, 2, &n, &g) == "R2" && g == PCI_DOWN);
    CHECK(lbl(1, c, kb, x, lines, 1, 5, &n, &g) == "R2" && g == PCI_CIRCLE && n == 1);   // line 2 slot 6 = set 1 right Circle only
    CHECK(lbl(1, c, kb, x, lines, 2, 1, &n, &g) == "2 L2" && g == PCI_RIGHT && n == 1);
    CHECK(lbl(1, c, kb, x, lines, 2, 3, &n, &g) == "2 L2" && g == PCI_LEFT);
    CHECK(lbl(1, c, kb, x, lines, 3, 0, &n, &g) == "2 R2" && g == PCI_UP);
    // out of range
    PchSlotLabel l; CHECK(!pch_slot_label(2, &c, &kb, &x, 0, lines, 4, 0, &l)); CHECK(!pch_slot_label(2, &c, &kb, &x, 0, lines, 0, 7, &l));
    CHECK(!pch_slot_label(2, &c, &kb, &x, 0, lines, -1, 0, &l)); CHECK(!pch_slot_label(1, &c, nullptr, nullptr, 0, lines, 0, 0, &l));
    CHECK(!pch_slot_label(3, &c, &kb, &x, 0, lines, 0, 0, &l));
}

static void test_ids() {
    PchConfig c; pch_config_defaults(&c);
    PchLayout kb{}; PcxLayout x{};   // empty bars
    PchCmdEntry lines[PCH_LINES][PCH_LINE_SLOTS] = {};
    lines[0][1] = E(0xAAAA0001u); lines[2][5] = E(0xAAAA0001u);   // the same skill twice on the lines
    lines[1][2] = E(7, 1);                                         // combo 7
    lines[1][3] = E(7);                                            // a skill whose id is 7
    kb.a[0][5][0] = SK(0xAAAA0001u);
    int n = 0;
    CHECK(lbl(2, c, kb, x, lines, 0, 1, &n) == "Bar 6" && n == 1);   // bar 6 has no keys by default: "Bar 6"
    CHECK(lbl(2, c, kb, x, lines, 2, 5, &n).empty() && n == 0);      // the bar uses the FIRST place on the lines
    kb.a[0][5][1] = CB(7); kb.a[0][5][2] = SK(7);
    PchSlotLabel l;
    CHECK(pch_slot_label(2, &c, &kb, &x, 0, lines, 1, 2, &l) && l.bar == 5 && l.slot == 1 && l.count == 1);   // combo matches the combo only
    CHECK(pch_slot_label(2, &c, &kb, &x, 0, lines, 1, 3, &l) && l.bar == 5 && l.slot == 2 && l.count == 1);   // skill matches the skill only
    // a slot with a key wins over one without; the count says how many fire it
    kb.a[0][7][4] = P(0, 1);
    c.key[7][4] = c.key[1][0];   // Shift+1
    CHECK(lbl(2, c, kb, x, lines, 0, 1, &n) == "Shift+1" && n == 2);
    c.key[5][0] = c.key[0][9];   // bar 6 slot 1 gets "0": the first with a key is shown (bar order)
    CHECK(lbl(2, c, kb, x, lines, 0, 1, &n) == "0" && n == 2);
    // moving the skill: the label follows the content, the P reference stays with the place
    std::swap(lines[0][1], lines[0][4]);
    CHECK(lbl(2, c, kb, x, lines, 0, 4, &n) == "0" && n == 1);
    CHECK(lbl(2, c, kb, x, lines, 0, 1, &n) == "Shift+1" && n == 1);
    // the same on the Cross Hotbar: set 3 right Square holds the skill, set 1 left Up holds P1.5
    x.a[0][2][1][7] = SK(0xAAAA0001u); x.a[0][0][0][0] = P(0, 4);
    int g = 0;
    CHECK(lbl(1, c, kb, x, lines, 0, 4, &n, &g) == "L2" && g == PCI_UP && n == 2);   // set order: set 1 first
    x.a[0][0][0][0] = PchAction{};
    CHECK(lbl(1, c, kb, x, lines, 0, 4, &n, &g) == "3 R2" && g == PCI_SQUARE && n == 1);
    // Incorruptus form reads the other layout
    PchLayout kd; pch_layout_defaults(&kd); PchCmdEntry none[PCH_LINES][PCH_LINE_SLOTS] = {};
    CHECK(lbl(2, c, kd, x, none, 1, 0, nullptr, nullptr, 1) == "8");   // its S line slot 1 = bar 1 slot 8
    CHECK(lbl(2, c, kd, x, none, 1, 0, nullptr, nullptr, 0) == "Shift+1");
}

static void test_text() {
    PchConfig c; pch_config_defaults(&c);
    PchSlotLabel l{}; l.kind = PCH_LBL_KEY;
    l.key = c.key[2][10]; CHECK(text(l, c) == "Ctrl+-");
    l.key = c.key[0][11]; CHECK(text(l, c) == "=");
    l.key = c.key[3][0]; CHECK(text(l, c) == "Alt+1");
    l.key = 0; l.bar = 9; CHECK(text(l, c) == "Bar 10");
    l = PchSlotLabel{}; CHECK(text(l, c).empty());
    l.kind = PCH_LBL_CROSS; l.side = 1; l.set = 0; l.xslot = 6; int g = 0;
    CHECK(text(l, c, &g) == "R2" && g == PCI_CROSS);
    l.set = 7; CHECK(text(l, c, &g) == "8 R2");
    c.x.pad[PCX_B_ARM_R] = PCI_R1; CHECK(text(l, c) == "8 R1");                 // the arm button as bound
    c.x.pad[PCX_B_ARM_R] = (uint8_t)PCI_PAD_NONE; CHECK(text(l, c) == "8 R2");   // unbound: the default name
    char tiny[3]; l.set = 0; c.x.pad[PCX_B_ARM_R] = PCI_R2; pch_slot_label_text(&l, &c, tiny, sizeof tiny, &g); CHECK(std::string(tiny) == "R2");
    CHECK(std::string(pch_slot_label_text(&l, &c, nullptr, 0, &g)).empty());
}

static void test_runtime() {
    CHECK(!pc_hotbar_cmdscreen_up());
    PchCmdScreen in{}; in.char_id = 0x70; in.rows = 1; in.row[0].used = 1; in.row[0].line = 2; in.live[2][3] = E(0x55);
    pc_hotbar_publish_cmdscreen(&in);
    PchCmdScreen out{};
    CHECK(pc_hotbar_cmdscreen(&out) == 1 && pc_hotbar_cmdscreen_up());
    CHECK(out.char_id == 0x70 && out.rows == 1 && out.row[0].line == 2 && out.live[2][3].id == 0x55 && out.seq == 1 && out.t_ms > 0);
    PchLayout kb; PcxLayout x; std::memset(&kb, 0xCD, sizeof kb); std::memset(&x, 0xCD, sizeof x);
    pc_hotbar_get_profile(0x70, &kb, &x);   // no profile: the first-use layouts (nothing created)
    PchLayout dk; pch_layout_defaults(&dk); PcxLayout dx; pcx_layout_defaults(&dx);
    CHECK(!std::memcmp(&kb, &dk, sizeof kb) && !std::memcmp(&x, &dx, sizeof x));
    PchLayout cur; char prof[64]; pc_hotbar_get_layout(&cur, prof, sizeof prof);
    CHECK(!std::memcmp(&cur, &dk, sizeof cur));
}

int main() {
    test_defaults();
    test_ids();
    test_text();
    test_runtime();
    std::printf("slot_labels_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
