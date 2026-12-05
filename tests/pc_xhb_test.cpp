// WKC local (hotbar P5): host-only tests for the CROSS HOTBAR (libs/input/pc_hotbar.c pcx_*): the state machine with
// exhaustive timing tables -- Hold / Toggle / Mixed, the L2 / R2 tap pass-through (250 ms), the WXHB double-tap timer,
// expanded hold (L2 -> R2 / R2 -> L2), the D4 set change (L2 / R2 held + R1 / L1), R1 tap vs chord, masking of the d-pad /
// face buttons and the swallow-until-released rules, keyboard arm keys, rebinding -- plus the first-use layout,
// hotbars.ini round trip (options + xlayout, P4 files), the cross drag-and-drop and the pad-only editor.
// The machine is stepped like the pad poll: every 4 ms, with the time in ms.
#include "pc_hotbar.h"
#include "pc_input.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

#define BT(b) ((uint32_t)(1u << (b)))
static const uint32_t L2 = BT(PCI_L2), R2 = BT(PCI_R2), L1 = BT(PCI_L1), R1 = BT(PCI_R1);
static const uint32_t UP = BT(PCI_UP), RIGHT = BT(PCI_RIGHT), DOWN = BT(PCI_DOWN), LEFT = BT(PCI_LEFT);
static const uint32_t TRI = BT(PCI_TRIANGLE), CIR = BT(PCI_CIRCLE), CRO = BT(PCI_CROSS), SQU = BT(PCI_SQUARE);
static const uint32_t START = BT(PCI_START);

/* a run: the input changes at given times; the machine is stepped every 4 ms; everything it did is recorded */
struct Ev { double t; PcxEvent e; };
struct Out { double t; uint16_t game; int view; };
struct Run {
    PcxState s; PcxConfig c; double t = 0; uint32_t in = 0; int active = 1; int form = 0; uint8_t nonempty = 0x03;
    std::vector<Ev> ev; std::vector<Out> out;
    Run() { pcx_reset(&s); pcx_config_defaults(&c); }
    /* the poll has been running before the test (the first step only learns what is held) */
    void start() { if (out.empty()) step(); }
    void step() {
        PcxEvent e[PCX_MAX_EVENTS]; int n = 0;
        const uint16_t g = pcx_step(&s, &c, in, active, form, nonempty, t, e, &n);
        for (int i = 0; i < n; i++) ev.push_back(Ev{t, e[i]});
        out.push_back(Out{t, g, s.view});
    }
    void until(double t1) { start(); while (t + 4.0 <= t1 + 1e-9) { t += 4.0; step(); } }
    void set(uint32_t v) { start(); in = v; step(); }
    void press(uint32_t b) { set(in | b); }
    void release(uint32_t b) { set(in & ~b); }
    void wait(double ms) { until(t + ms); }
    int count(int kind) const { int n = 0; for (auto& e : ev) if (e.e.kind == kind) n++; return n; }
    const PcxEvent* last(int kind) const { for (size_t i = ev.size(); i-- > 0;) if (ev[i].e.kind == kind) return &ev[i].e; return nullptr; }
    double first_t(int kind) const { for (auto& e : ev) if (e.e.kind == kind) return e.t; return -1; }
    uint16_t game() const { return out.empty() ? 0 : out.back().game; }
    bool game_had(uint16_t bit, double from, double to) const { for (auto& o : out) if (o.t >= from && o.t <= to && (o.game & bit)) return true; return false; }
    double game_first(uint16_t bit, double from) const { for (auto& o : out) if (o.t >= from && (o.game & bit)) return o.t; return -1; }
    double game_ms(uint16_t bit) const { double ms = 0; for (auto& o : out) if (o.game & bit) ms += 4.0; return ms; }
    int presses_seen(uint16_t bit) const {   /* rising edges of bit in what the game got */
        int n = 0; bool was = false; for (auto& o : out) { const bool on = (o.game & bit) != 0; if (on && !was) n++; was = on; } return n;
    }
};

static void test_defaults() {
    PcxConfig c; pcx_config_defaults(&c);
    CHECK(c.mode == PCX_HOLD && c.passthrough == 1 && c.wxhb == 0 && c.expanded == 1 && c.r1_cycle == 0 && c.skip_empty == 1);
    CHECK(c.tap_ms == 250 && c.wxhb_ms == 300);
    CHECK(c.pad[PCX_B_ARM_L] == PCI_L2 && c.pad[PCX_B_ARM_R] == PCI_R2 && c.pad[PCX_B_NEXT] == PCI_R1 && c.pad[PCX_B_PREV] == PCI_L1);
    CHECK(c.key[0] == 0 && c.key[1] == 0 && c.key[2] == 0 && c.key[3] == 0);
    CHECK(c.always == 1 && c.guide == 1 && c.scale == 100 && c.x == -1 && c.ry == -1);
    // slot order and names
    const int want[PCX_SLOTS] = {PCI_UP, PCI_RIGHT, PCI_DOWN, PCI_LEFT, PCI_TRIANGLE, PCI_CIRCLE, PCI_CROSS, PCI_SQUARE};
    for (int k = 0; k < PCX_SLOTS; k++) CHECK(pcx_slot_button(k) == want[k]);
    CHECK(!std::strcmp(pcx_slot_name(6), "Cross") && pcx_slot_button(8) == -1);
    CHECK(!std::strcmp(pcx_mode_label(PCX_TOGGLE), "Toggle"));
    // first use: set 1 left = line 1 + Defend, right = line 2 + Transform, set 2 = line 3 + S line, sets 3-8 empty
    PcxLayout l; pcx_layout_defaults(&l);
    for (int k = 0; k < 7; k++) {
        CHECK(l.a[0][0][0][k].kind == PCH_PALETTE && l.a[0][0][0][k].line == 0 && l.a[0][0][0][k].slot == k);
        CHECK(l.a[0][0][1][k].kind == PCH_PALETTE && l.a[0][0][1][k].line == 1 && l.a[0][0][1][k].slot == k);
        CHECK(l.a[0][1][0][k].kind == PCH_PALETTE && l.a[0][1][0][k].line == 2 && l.a[0][1][0][k].slot == k);
        CHECK(l.a[0][1][1][k].kind == PCH_PALETTE && l.a[0][1][1][k].line == 3 && l.a[0][1][1][k].slot == k);
    }
    CHECK(l.a[0][0][0][7].kind == PCH_SYSTEM && l.a[0][0][0][7].id == PCH_SYS_DEFEND);
    CHECK(l.a[0][0][1][7].kind == PCH_PALETTE && l.a[0][0][1][7].line == 3 && l.a[0][0][1][7].slot == 5);   // Transform (S line slot 6)
    CHECK(l.a[0][1][0][7].kind == PCH_NONE && l.a[0][1][1][7].kind == PCH_NONE);
    for (int s = 2; s < PCX_SETS; s++) for (int d = 0; d < 2; d++) for (int k = 0; k < 8; k++) CHECK(l.a[0][s][d][k].kind == PCH_NONE);
    CHECK(pcx_nonempty(&l, 0) == 0x03 && pcx_nonempty(&l, 1) == 0x01);
    CHECK(l.a[1][0][0][0].kind == PCH_PALETTE && l.a[1][0][1][6].line == 1 && l.a[1][0][0][7].id == PCH_SYS_DEFEND);
    // set cycling
    CHECK(pcx_next_set(0, 1, 0x03, 1) == 1 && pcx_next_set(1, 1, 0x03, 1) == 0 && pcx_next_set(0, -1, 0x03, 1) == 1);
    CHECK(pcx_next_set(0, 1, 0x03, 0) == 1 && pcx_next_set(1, 1, 0x03, 0) == 2 && pcx_next_set(0, -1, 0x03, 0) == 7);
    CHECK(pcx_next_set(0, 1, 0x01, 1) == 1);    // only the current set has slots: plain cycling
    CHECK(pcx_next_set(2, 1, 0x85, 1) == 7 && pcx_next_set(7, 1, 0x85, 1) == 0);
}

static void test_inactive() {
    Run r; r.active = 0;
    r.set(L2); r.wait(50); r.press(CRO); r.wait(50); r.set(0); r.wait(50);
    CHECK(r.ev.empty());
    CHECK(r.game_had((uint16_t)L2, 0, 1000) && r.game_had((uint16_t)CRO, 0, 1000));   // 100 % the original controls
    // no trigger held = everything passes, also when active
    Run a;
    a.set(CRO | UP | R1 | L1 | START); a.wait(40);
    CHECK(a.game() == (uint16_t)(CRO | UP | R1 | L1 | START) && a.ev.empty() && a.s.view == PCX_V_NONE);
}

static void test_hold_basic() {
    Run r;
    r.press(L2);
    CHECK(r.s.view == PCX_V_LEFT && !(r.game() & L2));
    r.wait(300);
    r.press(CRO);
    const PcxEvent* f = r.last(PCX_EV_FIRE);
    CHECK(f && f->set == 0 && f->side == 0 && f->slot == 6);
    CHECK(!(r.game() & CRO));   // masked from the game
    r.wait(50); r.release(CRO); r.press(UP);
    f = r.last(PCX_EV_FIRE); CHECK(f && f->slot == 0 && !(r.game() & UP));
    r.release(UP); r.wait(20);
    r.release(L2);
    CHECK(r.s.view == PCX_V_NONE && r.count(PCX_EV_PASS) == 0);   // a slot was used: no pass-through
    CHECK(!r.game_had((uint16_t)L2, 0, 10000));
    // right side, every slot
    Run q; q.press(R2);
    const uint32_t btn[8] = {UP, RIGHT, DOWN, LEFT, TRI, CIR, CRO, SQU};
    for (int k = 0; k < 8; k++) { q.press(btn[k]); q.wait(20); q.release(btn[k]); q.wait(20); }
    CHECK(q.count(PCX_EV_FIRE) == 8);
    int k = 0; for (auto& e : q.ev) if (e.e.kind == PCX_EV_FIRE) { CHECK(e.e.side == 1 && e.e.set == 0 && e.e.slot == k); k++; }
    CHECK(!q.game_had((uint16_t)(UP | RIGHT | DOWN | LEFT | TRI | CIR | CRO | SQU | R2), 0, 10000));
    // L1 / R1 are kept from the game while a side is shown; the sticks and Start / Select are not ours
    q.press(START); CHECK(q.game() & START);
    // two presses of one button = two fires
    Run d; d.press(L2); for (int i = 0; i < 2; i++) { d.press(CIR); d.wait(30); d.release(CIR); d.wait(30); }
    CHECK(d.count(PCX_EV_FIRE) == 2);
}

static void test_tap_table() {
    // press / release of L2 (R2) for d ms with nothing else: the game's own press iff d < 250, given on release, 100 ms long
    const double ds[] = {8, 40, 100, 160, 200, 240, 246, 252, 260, 300, 400, 800, 1500};
    for (int side = 0; side < 2; side++)
        for (double d : ds) {
            Run r; const uint32_t trig = side ? R2 : L2;
            r.wait(20); r.press(trig); const double t0 = r.t; r.until(t0 + d); r.release(trig); const double t1 = r.t;
            r.wait(400);
            const bool want = (t1 - t0) < 250.0;
            CHECK((r.count(PCX_EV_PASS) == 1) == want);
            CHECK(r.game_had((uint16_t)trig, t1, t1 + 200) == want);
            CHECK(!r.game_had((uint16_t)trig, 0, t1 - 1));   // never while it was held
            if (want) {
                CHECK(r.last(PCX_EV_PASS)->side == side);
                CHECK(r.game_first((uint16_t)trig, 0) == t1);   // on the release itself
                const double ms = r.game_ms((uint16_t)trig);
                CHECK(ms >= PCX_INJECT_MS - 4 && ms <= PCX_INJECT_MS + 4);
                CHECK(r.presses_seen((uint16_t)trig) == 1);
            }
        }
    // pass-through off: never
    Run n; n.c.passthrough = 0; n.press(L2); n.wait(80); n.release(L2); n.wait(300);
    CHECK(n.count(PCX_EV_PASS) == 0 && !n.game_had((uint16_t)L2, 0, 10000));
    // tap time is the option's (150 ms)
    Run o; o.c.tap_ms = 150; o.press(L2); o.wait(180); o.release(L2); o.wait(200); CHECK(o.count(PCX_EV_PASS) == 0);
    Run o2; o2.c.tap_ms = 150; o2.press(L2); o2.wait(120); o2.release(L2); o2.wait(200); CHECK(o2.count(PCX_EV_PASS) == 1);
    // used = no tap: a slot, a set change
    Run u; u.press(L2); u.press(SQU); u.release(SQU); u.release(L2); u.wait(200); CHECK(u.count(PCX_EV_PASS) == 0);
    Run u2; u2.press(L2); u2.press(R1); u2.release(R1); u2.release(L2); u2.wait(200); CHECK(u2.count(PCX_EV_PASS) == 0 && u2.count(PCX_EV_SET) == 1);
    // a slot button held before the trigger and released during it: not "used" (no fire), the tap still counts
    Run h; h.press(CRO); h.wait(40); h.press(L2); h.release(CRO); h.wait(40); h.release(L2); h.wait(200);
    CHECK(h.count(PCX_EV_FIRE) == 0 && h.count(PCX_EV_PASS) == 1);
}

static void test_set_change() {
    Run r;   // D4: while L2 / R2 held, R1 = next, L1 = previous (sets 1-2 have slots, 3-8 empty: skipped)
    r.press(L2); r.press(R1);
    CHECK(r.s.set[0] == 1 && r.last(PCX_EV_SET) && r.last(PCX_EV_SET)->set == 1 && r.s.set_t == r.t);
    CHECK(!(r.game() & R1));   // kept from the game
    r.release(R1); r.press(CRO);
    CHECK(r.last(PCX_EV_FIRE)->set == 1 && r.last(PCX_EV_FIRE)->side == 0);   // the new set's slot
    r.release(CRO); r.press(R1); CHECK(r.s.set[0] == 0); r.release(R1);
    r.press(L1); CHECK(r.s.set[0] == 1 && !(r.game() & L1)); r.release(L1);
    r.release(L2);
    // R2 side shares the set
    r.press(R2); r.press(L1); CHECK(r.s.set[0] == 0); r.release(L1); r.press(TRI);
    CHECK(r.last(PCX_EV_FIRE)->set == 0 && r.last(PCX_EV_FIRE)->side == 1 && r.last(PCX_EV_FIRE)->slot == 4); r.release(TRI); r.release(R2);
    // skip empty off: 8 sets in a row
    Run a; a.c.skip_empty = 0; a.press(R2);
    for (int i = 1; i <= 8; i++) { a.press(R1); CHECK(a.s.set[0] == i % 8); a.release(R1); }
    for (int i = 7; i >= 0; i--) { a.press(L1); CHECK(a.s.set[0] == i); a.release(L1); }
    // R1 held when the side was shown, then let go and pressed again
    Run b; b.press(R1); b.wait(20); b.press(L2); CHECK(b.s.set[0] == 0 && !(b.game() & R1)); b.release(R1); b.press(R1); CHECK(b.s.set[0] == 1);
    // R1 still held when L2 is let go: swallowed until released (never a stray R1 press for the game)
    Run c; c.press(L2); c.press(R1); c.release(L2); c.wait(50); CHECK(!(c.game() & R1)); c.release(R1); c.wait(8); c.press(R1); CHECK(c.game() & R1);
    // Incorruptus keeps its own set
    Run f; f.form = 1; f.nonempty = 0xFF; f.press(L2); f.press(R1); CHECK(f.s.set[1] == 1 && f.s.set[0] == 0); f.release(R1); f.release(L2);
    f.form = 0; f.press(L2); f.press(CRO); CHECK(f.last(PCX_EV_FIRE)->set == 0);
    // both R1 and L1 in the same poll: nothing
    Run g; g.press(L2); g.press(R1 | L1); CHECK(g.s.set[0] == 0 && g.count(PCX_EV_SET) == 0);
}

static void test_r1_tap() {
    // R1 alone keeps its original function: it reaches the game, no set change (option off)
    Run r; r.press(R1); r.wait(60); r.release(R1); r.wait(50);
    CHECK(r.game_had((uint16_t)R1, 0, 1000) && r.count(PCX_EV_SET) == 0);
    // option on: a tap of R1 alone cycles; R1 still reaches the game (alone it does nothing there)
    const double ds[] = {20, 100, 200, 244, 256, 400};
    for (double d : ds) {
        Run o; o.c.r1_cycle = 1; o.press(R1); const double t0 = o.t; o.until(t0 + d); o.release(R1); const double held = o.t - t0; o.wait(20);
        CHECK((o.count(PCX_EV_SET) == 1) == (held < 250.0));
        CHECK(o.game_had((uint16_t)R1, 0, 10000));
    }
    // R1 + d-pad (the directives chord) is not a tap
    Run ch; ch.c.r1_cycle = 1; ch.press(R1); ch.wait(40); ch.press(UP); ch.wait(40); ch.release(UP); ch.release(R1); ch.wait(20);
    CHECK(ch.count(PCX_EV_SET) == 0 && ch.game_had((uint16_t)(R1 | UP), 0, 10000));
    // R1 + Cross (Defend), R1 pressed while Cross already held
    Run c2; c2.c.r1_cycle = 1; c2.press(CRO); c2.press(R1); c2.wait(40); c2.release(R1); CHECK(c2.count(PCX_EV_SET) == 0);
    // with a side shown, R1 is the D4 chord, not the tap
    Run c3; c3.c.r1_cycle = 1; c3.press(L2); c3.press(R1); c3.release(R1); c3.release(L2); c3.wait(20); CHECK(c3.count(PCX_EV_SET) == 1);
}

static void test_expanded() {
    Run r;   // L2 then R2 = set 2 left (line 3) by default, R2 then L2 = set 2 right (S line)
    r.press(L2); r.wait(40); r.press(R2);
    CHECK(r.s.view == PCX_V_EXP_LR);
    r.press(CRO); CHECK(r.last(PCX_EV_FIRE)->set == 1 && r.last(PCX_EV_FIRE)->side == 0 && r.last(PCX_EV_FIRE)->slot == 6); r.release(CRO);
    r.release(R2); CHECK(r.s.view == PCX_V_LEFT);   // back to the side still held
    r.press(CRO); CHECK(r.last(PCX_EV_FIRE)->set == 0 && r.last(PCX_EV_FIRE)->side == 0); r.release(CRO);
    r.release(L2); r.wait(300);
    CHECK(r.s.view == PCX_V_NONE && r.count(PCX_EV_PASS) == 0 && !r.game_had((uint16_t)(L2 | R2), 0, 100000));
    Run q; q.press(R2); q.wait(40); q.press(L2); CHECK(q.s.view == PCX_V_EXP_RL);
    q.press(UP); CHECK(q.last(PCX_EV_FIRE)->set == 1 && q.last(PCX_EV_FIRE)->side == 1); q.release(UP);
    q.release(R2); CHECK(q.s.view == PCX_V_LEFT); q.release(L2); CHECK(q.s.view == PCX_V_NONE);
    // both in the same poll: L2 first
    Run b; b.press(L2 | R2); CHECK(b.s.view == PCX_V_EXP_LR);
    // configured sets
    Run c; c.c.exp_set[0] = 5; c.c.exp_side[0] = 1; c.press(L2); c.press(R2); c.press(SQU);
    CHECK(c.last(PCX_EV_FIRE)->set == 5 && c.last(PCX_EV_FIRE)->side == 1 && c.last(PCX_EV_FIRE)->slot == 7);
    // off: the newest side
    Run o; o.c.expanded = 0; o.press(L2); o.press(R2); CHECK(o.s.view == PCX_V_RIGHT); o.release(R2); CHECK(o.s.view == PCX_V_LEFT);
    o.release(L2); o.wait(300); CHECK(o.count(PCX_EV_PASS) == 0);
    // quick L2 + R2 taps together: no pass-through for either
    Run t; t.press(L2); t.press(R2); t.release(R2); t.release(L2); t.wait(400); CHECK(t.count(PCX_EV_PASS) == 0);
}

static void test_wxhb() {
    // double-tap window table: second press within 300 ms of the first release = WXHB
    const double gaps[] = {20, 100, 200, 296, 304, 400, 700};
    for (double gap : gaps) {
        Run r; r.c.wxhb = 1;
        r.press(L2); r.wait(60); r.release(L2); const double t1 = r.t; r.until(t1 + gap); r.press(L2); const double real_gap = r.t - t1;
        const bool wx = real_gap <= 300.0;
        CHECK((r.s.view == PCX_V_WX_L) == wx);
        CHECK((r.s.view == PCX_V_LEFT) == !wx);
        r.press(CRO); const PcxEvent* f = r.last(PCX_EV_FIRE);
        CHECK(f && (wx ? (f->set == 2 && f->side == 0) : (f->set == 0 && f->side == 0)));   // WXHB left = set 3 left by default
        r.release(CRO); r.release(L2); r.wait(500);
        // the first tap's own press: only when it was not a double tap, and only after the window closed
        CHECK((r.count(PCX_EV_PASS) == 1) == !wx);
        if (!wx) CHECK(r.first_t(PCX_EV_PASS) > t1 + 300.0 - 0.001 && r.first_t(PCX_EV_PASS) <= t1 + 304.0 + 0.001);
    }
    // single tap with WXHB on: the pass-through waits out the window
    Run s; s.c.wxhb = 1; s.press(R2); s.wait(80); s.release(R2); const double t1 = s.t;
    s.wait(200); CHECK(s.count(PCX_EV_PASS) == 0 && !s.game_had((uint16_t)R2, 0, 100000));
    s.wait(200); CHECK(s.count(PCX_EV_PASS) == 1 && s.game_had((uint16_t)R2, t1 + 300, t1 + 420));
    // WXHB right = set 3 right; configured
    Run w; w.c.wxhb = 1; w.c.wx_set[1] = 6; w.c.wx_side[1] = 0;
    w.press(R2); w.wait(40); w.release(R2); w.wait(100); w.press(R2); CHECK(w.s.view == PCX_V_WX_R);
    w.press(TRI); CHECK(w.last(PCX_EV_FIRE)->set == 6 && w.last(PCX_EV_FIRE)->side == 0 && w.last(PCX_EV_FIRE)->slot == 4);
    w.release(TRI); w.release(R2); CHECK(w.s.view == PCX_V_NONE);
    // a hold (not a tap) before: no WXHB
    Run h; h.c.wxhb = 1; h.press(L2); h.wait(400); h.release(L2); h.wait(100); h.press(L2); CHECK(h.s.view == PCX_V_LEFT);
    // WXHB off: a double tap = two pass-throughs, at once each
    Run o; o.press(L2); o.wait(40); o.release(L2); o.wait(150); o.press(L2); o.wait(40); o.release(L2); o.wait(200);
    CHECK(o.count(PCX_EV_PASS) == 2 && o.presses_seen((uint16_t)L2) == 2);
    // a tap of L2 then a hold of R2 inside the window: L2's own press still comes after the window
    Run m; m.c.wxhb = 1; m.press(L2); m.wait(40); m.release(L2); m.wait(60); m.press(R2); CHECK(m.s.view == PCX_V_RIGHT); m.wait(400);
    CHECK(m.count(PCX_EV_PASS) == 1 && m.last(PCX_EV_PASS)->side == 0);
    // pass-through off + WXHB on: the double tap still works, a single tap does nothing
    Run p; p.c.wxhb = 1; p.c.passthrough = 0; p.press(L2); p.wait(40); p.release(L2); p.wait(400); CHECK(p.count(PCX_EV_PASS) == 0);
    p.press(L2); p.wait(40); p.release(L2); p.wait(100); p.press(L2); CHECK(p.s.view == PCX_V_WX_L);
}

static void test_toggle() {
    Run r; r.c.mode = PCX_TOGGLE;
    r.press(L2); r.wait(60); r.release(L2); r.wait(500);
    CHECK(r.s.view == PCX_V_LEFT && r.s.latched == 1 && !r.game_had((uint16_t)L2, 0, 100000));
    r.press(CRO); CHECK(r.last(PCX_EV_FIRE)->side == 0 && !(r.game() & CRO)); r.release(CRO); r.wait(500);
    r.press(CRO); CHECK(r.count(PCX_EV_FIRE) == 2); r.release(CRO);
    r.press(R1); CHECK(r.s.set[0] == 1); r.release(R1);
    r.press(L2); CHECK(r.s.view == PCX_V_NONE && r.s.latched == 0); r.release(L2); r.wait(400);
    CHECK(r.count(PCX_EV_PASS) == 0);
    r.press(CRO); CHECK(r.game() & CRO); r.release(CRO);   // off = the original controls
    // the other trigger turns it off (FFXIV)
    Run o; o.c.mode = PCX_TOGGLE; o.press(R2); o.release(R2); o.wait(100); o.press(L2); CHECK(o.s.view == PCX_V_NONE); o.release(L2);
    o.press(L2); CHECK(o.s.view == PCX_V_LEFT);
    // a long press latches too (Toggle ignores the time)
    Run l; l.c.mode = PCX_TOGGLE; l.press(R2); l.wait(900); l.release(R2); CHECK(l.s.view == PCX_V_RIGHT);
    // double tap, nothing used = the trigger's own press (table)
    const double gaps[] = {40, 150, 290, 310, 600};
    for (double g : gaps) {
        Run d; d.c.mode = PCX_TOGGLE; d.press(L2); const double t0 = d.t; d.wait(40); d.release(L2); d.until(t0 + g); d.press(L2); const double t2 = d.t;
        d.wait(40); d.release(L2); d.wait(200);
        CHECK(d.s.view == PCX_V_NONE);
        CHECK((d.count(PCX_EV_PASS) == 1) == (t2 - t0 <= 300.0));
    }
    // used in between: no pass-through
    Run u; u.c.mode = PCX_TOGGLE; u.press(L2); u.release(L2); u.press(UP); u.release(UP); u.press(L2); u.release(L2); u.wait(200);
    CHECK(u.count(PCX_EV_PASS) == 0 && u.count(PCX_EV_FIRE) == 1);
}

static void test_mixed() {
    // a tap latches, a hold is momentary (table over the hold time)
    const double ds[] = {40, 120, 244, 256, 400, 900};
    for (double d : ds) {
        Run r; r.c.mode = PCX_MIXED;
        r.press(R2); const double t0 = r.t; r.until(t0 + d); r.release(R2); const double held = r.t - t0; r.wait(300);
        const bool tap = held < 250.0;
        CHECK((r.s.view == PCX_V_RIGHT) == tap);
        CHECK((r.s.latched == 2) == tap);
        CHECK(!r.game_had((uint16_t)R2, 0, 100000));
    }
    // momentary: slots while held, off on release
    Run m; m.c.mode = PCX_MIXED; m.press(L2); m.wait(400); m.press(DOWN); CHECK(m.last(PCX_EV_FIRE)->slot == 2); m.release(DOWN); m.release(L2);
    CHECK(m.s.view == PCX_V_NONE);
    // latched: a press of the same trigger shows it while held and ends the latch on release
    Run l; l.c.mode = PCX_MIXED; l.press(L2); l.wait(50); l.release(L2); CHECK(l.s.latched == 1);
    l.press(CRO); l.release(CRO); l.wait(500);
    l.press(L2); CHECK(l.s.view == PCX_V_LEFT); l.wait(500); l.release(L2); CHECK(l.s.view == PCX_V_NONE && l.s.latched == 0);
    // latched left + a tap of R2: the latch moves to the right
    Run x; x.c.mode = PCX_MIXED; x.press(L2); x.release(L2); x.wait(400); x.press(R2); x.wait(50); x.release(R2); CHECK(x.s.latched == 2 && x.s.view == PCX_V_RIGHT);
    // expanded works in Mixed while both are physically held
    Run e; e.c.mode = PCX_MIXED; e.press(L2); e.wait(300); e.press(R2); CHECK(e.s.view == PCX_V_EXP_LR); e.release(R2); CHECK(e.s.view == PCX_V_LEFT);
    e.release(L2); CHECK(e.s.view == PCX_V_NONE);
    // double tap, nothing used = the trigger's own press
    Run d; d.c.mode = PCX_MIXED; d.press(L2); d.wait(40); d.release(L2); d.wait(100); d.press(L2); d.wait(40); d.release(L2); d.wait(200);
    CHECK(d.count(PCX_EV_PASS) == 1 && d.s.view == PCX_V_NONE && d.presses_seen((uint16_t)L2) == 1);
    Run d2; d2.c.mode = PCX_MIXED; d2.press(L2); d2.wait(40); d2.release(L2); d2.wait(500); d2.press(L2); d2.wait(40); d2.release(L2); d2.wait(200);
    CHECK(d2.count(PCX_EV_PASS) == 0 && d2.s.view == PCX_V_NONE);   // too slow: just the latch ended
}

static void test_masking() {
    // a face button held before the trigger: the game sees it released while the side is shown, and it is not a new
    // press for the hotbar; after the trigger is let go it stays kept from the game until released
    Run r; r.press(CRO); r.wait(40); CHECK(r.game() & CRO);
    r.press(L2); CHECK(!(r.game() & CRO) && r.count(PCX_EV_FIRE) == 0);
    r.wait(100); r.release(L2); r.wait(40); CHECK(!(r.game() & CRO));
    r.release(CRO); r.wait(8); r.press(CRO); CHECK(r.game() & CRO);
    CHECK(r.presses_seen((uint16_t)CRO) == 2);   // the first press and the one after release; nothing in between
    // pressed during the side, held after: never reaches the game as a press
    Run h; h.press(L2); h.press(SQU); h.release(L2); h.wait(200); CHECK(!h.game_had((uint16_t)SQU, 0, 100000)); h.release(SQU); h.wait(8);
    h.press(SQU); CHECK(h.game() & SQU);
    // sticks are not ours: only bits 0-15 are touched, L3 / R3 / Select / Start pass through while a side is shown
    Run s; s.press(R2); s.press(BT(PCI_L3) | BT(PCI_R3) | BT(PCI_SELECT) | START); CHECK((s.game() & (BT(PCI_L3) | BT(PCI_R3) | BT(PCI_SELECT) | START)) == (BT(PCI_L3) | BT(PCI_R3) | BT(PCI_SELECT) | START));
    // leaving the field / battle while a side is shown (a menu opens): everything held is kept until released
    Run m; m.press(L2); m.press(UP); m.active = 0; m.step(); CHECK(m.s.view == PCX_V_NONE && !(m.game() & (L2 | UP)));
    m.release(UP); m.press(UP); CHECK(m.game() & UP);   // the menu gets a fresh press
    m.wait(40); CHECK(!(m.game() & L2)); m.release(L2); m.press(L2); CHECK(m.game() & L2);   // inactive: L2 is the game's
    // back in the field with L2 held: not a press (no side, no tap), L2 kept from the game
    Run b; b.active = 0; b.press(L2); b.wait(40); b.active = 1; b.step(); CHECK(b.s.view == PCX_V_NONE && !(b.game() & L2));
    b.release(L2); b.wait(200); CHECK(b.count(PCX_EV_PASS) == 0);
    b.press(L2); CHECK(b.s.view == PCX_V_LEFT);
    // the pass-through press keeps running even if a menu opens because of it
    Run p; p.press(R2); p.release(R2); p.wait(20); p.active = 0; p.wait(40); CHECK(p.game() & R2); p.wait(100); CHECK(!(p.game() & R2));
}

static void test_keys_and_rebind() {
    // keyboard keys for the sides / sets (virtual inputs)
    Run k; k.set(PCX_IN_KEY(PCX_B_ARM_L)); CHECK(k.s.view == PCX_V_LEFT);
    k.press(PCX_IN_KEY(PCX_B_NEXT)); CHECK(k.s.set[0] == 1); k.release(PCX_IN_KEY(PCX_B_NEXT));
    k.press(CRO); CHECK(k.last(PCX_EV_FIRE)->set == 1); k.release(CRO);
    k.release(PCX_IN_KEY(PCX_B_ARM_L)); CHECK(k.s.view == PCX_V_NONE);
    k.set(PCX_IN_KEY(PCX_B_ARM_R)); k.wait(40); k.set(0); k.wait(150); CHECK(k.count(PCX_EV_PASS) == 1 && k.game_had((uint16_t)R2, 0, 100000));   // the key's tap = R2
    // rebinding: arm left on L1, next set on R3 -> L2 is the game's again
    Run r; r.c.pad[PCX_B_ARM_L] = PCI_L1; r.c.pad[PCX_B_NEXT] = PCI_R3; r.c.pad[PCX_B_PREV] = 0xFF;
    r.press(L2); CHECK(r.game() & L2); r.release(L2);
    r.press(L1); CHECK(r.s.view == PCX_V_LEFT && !(r.game() & L1));
    r.press(BT(PCI_R3)); CHECK(r.s.set[0] == 1 && !(r.game() & BT(PCI_R3))); r.release(BT(PCI_R3));
    r.press(R1); CHECK(r.game() & R1); r.release(R1);   // R1 is no longer a set button
    r.release(L1); r.wait(400); CHECK(r.count(PCX_EV_PASS) == 0);
    Run t; t.c.pad[PCX_B_ARM_L] = PCI_L1; t.c.pad[PCX_B_PREV] = 0xFF; t.press(L1); t.wait(50); t.release(L1); t.wait(50); CHECK(t.game_had((uint16_t)L1, 0, 100000));   // its tap = L1
    // no pad button for a side: the key only, a tap gives nothing to the game
    Run n; n.c.pad[PCX_B_ARM_R] = 0xFF; n.press(R2); CHECK(n.s.view == PCX_V_NONE && (n.game() & R2)); n.release(R2);
    n.set(PCX_IN_KEY(PCX_B_ARM_R)); CHECK(n.s.view == PCX_V_RIGHT); n.set(0); n.wait(150); CHECK(n.count(PCX_EV_PASS) == 1 && !n.game_had((uint16_t)R2, 30, 100000));
}

static void test_ini() {
    static PchFile f; std::memset(&f, 0, sizeof f); pch_config_defaults(&f.cfg);
    PcxConfig& x = f.cfg.x;
    x.mode = PCX_MIXED; x.passthrough = 0; x.wxhb = 1; x.expanded = 0; x.r1_cycle = 1; x.skip_empty = 0; x.tap_ms = 300; x.wxhb_ms = 450;
    x.wx_set[0] = 4; x.wx_side[0] = 1; x.wx_set[1] = 7; x.wx_side[1] = 0; x.exp_set[0] = 3; x.exp_side[0] = 1; x.exp_set[1] = 6; x.exp_side[1] = 0;
    x.pad[PCX_B_ARM_L] = PCI_L1; x.pad[PCX_B_PREV] = 0xFF; x.key[PCX_B_ARM_L] = 'Q'; x.key[PCX_B_NEXT] = (uint16_t)(PCI_MOD_SHIFT | 'E');
    x.always = 0; x.names = 1; x.guide = 0; x.separate = 1; x.scale = 140; x.op_active = 90; x.op_inactive = 0; x.show_held = 0;   // WKC local (hotbar HB2): was show_field
    x.x = 5000; x.y = 8200; x.lx = 2000; x.ly = 8000; x.rx = 8000; x.ry = 8100;
    PchProfile* p = pch_profile_find(&f, "BLUS30784-AUTO-00|00000070", 1);
    CHECK(p && p->x.a[0][0][0][0].kind == PCH_PALETTE);   // a new profile starts with the first-use cross layout
    p->x.a[0][4][1][3].kind = PCH_SKILL; p->x.a[0][4][1][3].id = 0xBCFF5269u;
    std::memset(&p->x.a[1][0][0][7], 0, sizeof(PchAction));
    { PchAction cb{}; cb.kind = PCH_COMBO; cb.id = 3; p->x.a[0][0][1][2] = cb; }
    std::memset(p->x.a[0][1], 0, sizeof p->x.a[0][1]);   // set 2 emptied: still written (sets 1-2 always)
    static char buf[1 << 20];
    const int n = pch_serialize(&f, buf, sizeof buf);
    CHECK(n > 0);
    CHECK(std::strstr(buf, "x_mode=2\n") && std::strstr(buf, "x_pad=L1,R2,R1,None\n") && std::strstr(buf, "x_keys=Q,,Shift+E,\n"));
    CHECK(std::strstr(buf, "xlayout.BLUS30784-AUTO-00|00000070.0.5=") && std::strstr(buf, "xlayout.BLUS30784-AUTO-00|00000070.0.2=-,-"));
    CHECK(!std::strstr(buf, "xlayout.BLUS30784-AUTO-00|00000070.0.3="));   // empty sets 3-8 are not written
    static PchFile g;
    CHECK(pch_parse(buf, (unsigned)n, &g) == 1);
    CHECK(!std::memcmp(&g.cfg.x, &f.cfg.x, sizeof(PcxConfig)));
    CHECK(g.profiles == 1 && !std::memcmp(&g.prof[0].x, &p->x, sizeof(PcxLayout)));
    CHECK(!std::memcmp(&g.prof[0].layout, &p->layout, sizeof(PchLayout)));
    // a P4 file (no x lines) = cross defaults, its keyboard layout kept
    const char* p4 = "version=1\nshow_names=1\nlayout.SLOT|00000070.0.1=P0.0,-,-,-,-,-,-,-,-,-,-,-\n";
    CHECK(pch_parse(p4, (unsigned)std::strlen(p4), &g) == 1);
    PcxConfig dc; pcx_config_defaults(&dc); PcxLayout dl; pcx_layout_defaults(&dl);
    CHECK(!std::memcmp(&g.cfg.x, &dc, sizeof dc) && g.profiles == 1 && !std::memcmp(&g.prof[0].x, &dl, sizeof dl) && g.cfg.show_names == 1);
    // an xlayout line alone creates the profile with keyboard defaults
    const char* xo = "version=1\nxlayout.A|1.1.1=YDEFEND,-,-,-,-,-,-,-,-,-,-,-,-,-,-,P1.6\n";
    CHECK(pch_parse(xo, (unsigned)std::strlen(xo), &g) == 1 && g.profiles == 1 && g.prof[0].x.a[1][0][0][0].id == PCH_SYS_DEFEND &&
          g.prof[0].x.a[1][0][1][7].line == 1 && g.prof[0].x.a[0][0][0][0].kind == PCH_PALETTE);
    // rejects
    const char* bad[] = {"version=1\nx_mode=3\n", "version=1\nx_tap_ms=50\n", "version=1\nx_tap_ms=700\n", "version=1\nx_wxhb_ms=900\n",
                         "version=1\nx_pad=L2,R2,R1\n", "version=1\nx_pad=L2,R2,R1,Nope\n", "version=1\nx_keys=Q,,,,\n", "version=1\nx_keys=Bogus,,,\n",
                         "version=1\nx_exp_lr=9,L\n", "version=1\nx_exp_lr=1,X\n", "version=1\nx_wxhb_left=1L\n", "version=1\nx_pos=1,2,3\n",
                         "version=1\nx_scale=20\n", "version=1\nx_unknown=1\n", "version=1\nxlayout.A|1.2.1=-\n", "version=1\nxlayout.A|1.0.9=-,-,-,-,-,-,-,-,-,-,-,-,-,-,-,-\n",
                         "version=1\nxlayout.A|1.0.1=-,-,-,-,-,-,-,-,-,-,-,-,-,-,-\n", "version=1\nxlayout.A|1.0.1=-,-,-,-,-,-,-,-,-,-,-,-,-,-,-,-,-\n",
                         "version=1\nxlayout.A|1.0.1=-,-,-,-,-,-,-,-,-,-,-,-,-,-,-,P9.9\n"};
    for (const char* b : bad) { const bool ok = pch_parse(b, (unsigned)std::strlen(b), &g) == 0; CHECK(ok); if (!ok) std::printf("  accepted: %s", b); }
}

// WKC local (hotbar HB4): each split side's own size (x_side_scale): round trip, an HB3F file without it, rejects
static void test_side_scale() {
    static PchFile f, g; std::memset(&f, 0, sizeof f); pch_config_defaults(&f.cfg);
    CHECK(f.cfg.x.lscale == 0 && f.cfg.x.rscale == 0);
    static char buf[1 << 16];
    int n = pch_serialize(&f, buf, sizeof buf);
    CHECK(n > 0 && std::strstr(buf, "\nx_side_scale=0,0\n"));
    f.cfg.x.separate = 1; f.cfg.x.lscale = 120; f.cfg.x.rscale = 80; f.cfg.x.lx = 2000; f.cfg.x.ly = 7000; f.cfg.x.rx = 8000; f.cfg.x.ry = 6500;
    n = pch_serialize(&f, buf, sizeof buf);
    CHECK(n > 0 && std::strstr(buf, "\nx_side_scale=120,80\n") && std::strstr(buf, "\nx_pos=-1,-1,2000,7000,8000,6500\n"));
    CHECK(pch_parse(buf, (unsigned)n, &g) == 1 && g.cfg.x.lscale == 120 && g.cfg.x.rscale == 80 && !std::memcmp(&g.cfg.x, &f.cfg.x, sizeof(PcxConfig)));
    const char* hb3f = "version=1\nx_separate=1\nx_scale=130\nx_pos=-1,-1,2000,7000,8000,6500\n";   // HB3F wrote no side sizes
    CHECK(pch_parse(hb3f, (unsigned)std::strlen(hb3f), &g) == 1 && g.cfg.x.lscale == 0 && g.cfg.x.rscale == 0 && g.cfg.x.scale == 130);
    const char* ok2 = "version=1\nx_side_scale=50,200\n";
    CHECK(pch_parse(ok2, (unsigned)std::strlen(ok2), &g) == 1 && g.cfg.x.lscale == 50 && g.cfg.x.rscale == 200);
    const char* bad[] = {"version=1\nx_side_scale=40,100\n", "version=1\nx_side_scale=100\n", "version=1\nx_side_scale=100,201\n",
                         "version=1\nx_side_scale=a,b\n", "version=1\nx_side_scale=100,100,100\n", "version=1\nx_side_scale=-1,100\n"};
    for (const char* b : bad) { const bool ok = pch_parse(b, (unsigned)std::strlen(b), &g) == 0; CHECK(ok); if (!ok) std::printf("  accepted: %s", b); }
}

static void test_edit() {
    // mouse drag-and-drop on the cross layout
    PcxLayout l; pcx_layout_defaults(&l); const PcxLayout orig = l;
    PchDrag d; pch_drag_begin_slot(&d, 0, 6, &l.a[0][0][0][6], 10, 10);
    CHECK(pcx_drag_end(&d, &l, 0, 0, 1, 0) == PCH_DROP_NONE && !std::memcmp(&l, &orig, sizeof l));   // never moved = a click
    pch_drag_begin_slot(&d, 0, 6, &l.a[0][0][0][6], 10, 10); pch_drag_move(&d, 60, 10);
    CHECK(pcx_drag_end(&d, &l, 0, 0, 1, 0) == PCH_DROP_SWAP);
    CHECK(l.a[0][0][1][0].line == 0 && l.a[0][0][1][0].slot == 6 && l.a[0][0][0][6].line == 1 && l.a[0][0][0][6].slot == 0);
    pch_drag_begin_slot(&d, 1, 0, &l.a[0][0][1][0], 10, 10); pch_drag_move(&d, 60, 60);
    CHECK(pcx_drag_end(&d, &l, 0, 0, -1, -1) == PCH_DROP_CLEAR && l.a[0][0][1][0].kind == PCH_NONE);
    PchAction sk{}; sk.kind = PCH_SKILL; sk.id = 0x3A429CBCu;
    pch_drag_begin_panel(&d, &sk, 0, 0); pch_drag_move(&d, 100, 0);
    CHECK(pcx_drag_end(&d, &l, 1, 5, 0, 7) == PCH_DROP_ASSIGN && l.a[1][5][0][7].id == 0x3A429CBCu);
    pch_drag_begin_panel(&d, &sk, 0, 0); pch_drag_move(&d, 100, 0);
    CHECK(pcx_drag_end(&d, &l, 0, 0, -1, -1) == PCH_DROP_NONE && !d.active);
    // pad-only editing
    PcxLayout e; pcx_layout_defaults(&e); PcxPadEdit pe; pcx_pad_edit_begin(&pe); int set = 0;
    CHECK(pe.sel == 6 && pe.mark == -1 && !pe.in_panel);
    CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)RIGHT) == PCX_PE_MOVED && pe.sel == 7);
    CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)RIGHT) == PCX_PE_MOVED && pe.sel == 8);   // on to the right side
    CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)UP) == PCX_PE_MOVED && pe.sel == 4);
    pe.sel = 0; CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)LEFT) == PCX_PE_MOVED && pe.sel == 15);   // wraps
    pe.sel = 14; CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)DOWN) == PCX_PE_MOVED && pe.sel == 2);
    CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)R1) == PCX_PE_MOVED && set == 1);
    CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)L1) == PCX_PE_MOVED && set == 0);
    CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)L1) == PCX_PE_MOVED && set == 7);
    set = 0; pe.sel = 0;
    // Triangle = mark, Triangle again elsewhere = swap
    CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)TRI) == PCX_PE_MOVED && pe.mark == 0);
    pe.sel = 8; CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)TRI) == PCX_PE_CHANGED && pe.mark == -1);
    CHECK(e.a[0][0][0][0].line == 1 && e.a[0][0][1][0].line == 0);
    CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)TRI) == PCX_PE_MOVED && pe.mark == 8);
    CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)CIR) == PCX_PE_MOVED && pe.mark == -1);   // Circle drops the mark
    // Square = clear
    CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)SQU) == PCX_PE_CHANGED && e.a[0][0][1][0].kind == PCH_NONE);
    // Cross = the panel; Cross there = assign; Circle = back
    CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)CRO) == PCX_PE_OPEN_PANEL && pe.in_panel);
    CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)LEFT) == PCX_PE_NONE && pe.sel == 8);   // the overlay moves the panel cursor
    CHECK(pcx_pad_edit_assign(&pe, &e, 0, set, &sk) == PCX_PE_CHANGED && !pe.in_panel && e.a[0][0][1][0].id == 0x3A429CBCu);
    CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)CRO) == PCX_PE_OPEN_PANEL);
    CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)CIR) == PCX_PE_MOVED && !pe.in_panel);
    // done: Circle with nothing marked, or Start
    CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)CIR) == PCX_PE_DONE);
    CHECK(pcx_pad_edit_bar(&pe, &e, 0, &set, (uint16_t)START) == PCX_PE_DONE);
    // Incorruptus form edits its own sets
    pe.sel = 1; pcx_pad_edit_bar(&pe, &e, 1, &set, (uint16_t)SQU); CHECK(e.a[1][0][0][1].kind == PCH_NONE && e.a[0][0][0][1].kind == PCH_PALETTE);
}

static void test_runtime() {
    // the profile's cross layout, the sync for the pad filter, requests from a cross slot
    char path[] = "pc_xhb_test_hotbars.ini";
    std::remove(path);
    CHECK(pc_hotbar_initialize(path) == 0);   // missing -> defaults written
    PcxConfig c; uint8_t ne[PCX_FORMS] = {0, 0}; uint32_t ver = 0; int form = -1;
    CHECK(pc_hotbar_cross_sync(&c, ne, &ver, &form) == 1 && ne[0] == 0x03 && ne[1] == 0x01 && form == 0 && c.tap_ms == 250);
    CHECK(pc_hotbar_cross_sync(&c, ne, &ver, &form) == 0);   // nothing changed
    PcxLayout l; pc_hotbar_get_cross(&l); l.a[0][6][0][0].kind = PCH_SYSTEM; l.a[0][6][0][0].id = PCH_SYS_CHAT;
    CHECK(pc_hotbar_set_cross(&l) == 1);
    CHECK(pc_hotbar_cross_sync(&c, ne, &ver, &form) == 1 && ne[0] == 0x43);
    PchConfig h; pc_hotbar_get_config(&h); h.x.mode = PCX_TOGGLE; CHECK(pc_hotbar_set_config(&h) == 1);
    CHECK(pc_hotbar_cross_sync(&c, ne, &ver, &form) == 1 && c.mode == PCX_TOGGLE);
    // a cross slot -> a request for its action (the executor takes it like a key's); an empty slot -> none
    CHECK(pc_hotbar_request_cross(0, 6, 0, 0) != 0);
    PchRequest r; CHECK(pc_hotbar_peek(&r) == 1 && r.act.kind == PCH_SYSTEM && r.act.id == PCH_SYS_CHAT && r.source == PCH_SRCQ_PAD && r.bar == PCX_REQ_BAR(6, 0));
    int sys = 0; CHECK(pc_hotbar_take_system(&sys) == 1 && sys == PCH_SYS_CHAT);
    CHECK(pc_hotbar_request_cross(0, 0, 0, 6) != 0 && pc_hotbar_peek(&r) == 1 && r.act.kind == PCH_PALETTE && r.act.line == 0 && r.act.slot == 6);
    pc_hotbar_done(r.seq, 1, 0, 0, 0);
    CHECK(pc_hotbar_request_cross(0, 3, 1, 2) == 0);
    CHECK(pc_hotbar_request_cross(0, 8, 0, 0) == 0 && pc_hotbar_request_cross(2, 0, 0, 0) == 0);
    // saved and read back
    CHECK(pc_hotbar_initialize(path) == 1);
    PcxLayout back; pc_hotbar_get_cross(&back); CHECK(back.a[0][6][0][0].id == PCH_SYS_CHAT);
    CHECK(pc_hotbar_reset_cross() == 1); pc_hotbar_get_cross(&back); PcxLayout dl; pcx_layout_defaults(&dl); CHECK(!std::memcmp(&back, &dl, sizeof dl));
    // the Control Type: Original -> Cross Hotbar -> Keyboard Hotbar; the engine runs for both new styles
    PciConfig pc; pci_defaults(&pc); pc.hotbar_style = 1; char t[8192]; const int n = pci_serialize(&pc, t, sizeof t);
    PciConfig pb; CHECK(n > 0 && pci_parse(t, (unsigned)n, &pb) && pb.hotbar_style == 1);
    std::remove(path);
}

int main() {
    test_defaults();
    test_inactive();
    test_hold_basic();
    test_tap_table();
    test_set_change();
    test_r1_tap();
    test_expanded();
    test_wxhb();
    test_toggle();
    test_mixed();
    test_masking();
    test_keys_and_rebind();
    test_ini();
    test_side_scale();   // WKC local (hotbar HB4)
    test_edit();
    test_runtime();
    std::printf("pc_xhb_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
