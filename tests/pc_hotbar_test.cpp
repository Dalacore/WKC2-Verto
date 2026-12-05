// WKC local (hotbar P4): host-only tests for the hotbar engine (libs/input/pc_hotbar.c): the slot model, hotbars.ini
// round trip and rejects, key mapping (rows, modifiers, exact chords), system-action chords, the view (gauge /
// AC / MP / the game's codes), the bar editor's drag state, the one-frame staging state machine, and the runtime
// exchange (requests, keys -> slot, system actions -> pad poll, save slot profiles).
#include "pc_hotbar.h"
#include "pc_input.h"
#include <cmath>   // WKC local (hotbar HB2): nanf
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static PchAction P(int l, int s) { PchAction a{}; a.kind = PCH_PALETTE; a.line = (uint8_t)l; a.slot = (uint8_t)s; return a; }
static PchAction SK(uint32_t id) { PchAction a{}; a.kind = PCH_SKILL; a.id = id; return a; }
static PchAction CB(uint32_t id) { PchAction a{}; a.kind = PCH_COMBO; a.id = id; return a; }
static PchAction SY(int s) { PchAction a{}; a.kind = PCH_SYSTEM; a.id = (uint32_t)s; return a; }

static void test_model() {
    PchLayout l; pch_layout_defaults(&l);
    // first use = the character's own command lines
    for (int s = 0; s < 7; s++) { CHECK(pch_action_equal(&l.a[0][0][s], &(const PchAction&)P(0, s))); CHECK(l.a[0][1][s].kind == PCH_PALETTE && l.a[0][1][s].line == 1); }
    CHECK(l.a[0][0][7].kind == PCH_PALETTE && l.a[0][0][7].line == 3 && l.a[0][0][7].slot == 0);   // S line slot 1
    CHECK(l.a[0][2][6].kind == PCH_PALETTE && l.a[0][2][6].line == 2 && l.a[0][2][6].slot == 6);
    CHECK(l.a[0][1][11].kind == PCH_SYSTEM && l.a[0][1][11].id == PCH_SYS_DEFEND);
    CHECK(l.a[1][0][0].kind == PCH_PALETTE && l.a[1][0][7].line == 1);   // Incorruptus: its 2 lines
    for (int b = 4; b < PCH_BARS; b++) for (int s = 0; s < PCH_SLOTS; s++) CHECK(l.a[0][b][s].kind == PCH_NONE);
    // action tokens
    const PchAction acts[] = {P(0, 0), P(3, 6), SK(0x85321EA4u), CB(7), SY(PCH_SYS_HANDS_OFF), PchAction{}};
    for (const PchAction& a : acts) {
        char t[32]; CHECK(pch_action_format(&a, t, sizeof t) > 0);
        PchAction b; CHECK(pch_action_parse(t, (unsigned)std::strlen(t), &b) == 1); CHECK(pch_action_equal(&a, &b));
    }
    PchAction x;
    CHECK(!pch_action_parse("P4.0", 4, &x)); CHECK(!pch_action_parse("P0.7", 4, &x)); CHECK(!pch_action_parse("S0", 2, &x));
    CHECK(!pch_action_parse("C256", 4, &x)); CHECK(!pch_action_parse("Ynope", 5, &x)); CHECK(!pch_action_parse("", 0, &x));
    CHECK(pch_cols_valid(12) && pch_cols_valid(6) && pch_cols_valid(1) && !pch_cols_valid(5) && !pch_cols_valid(0));
    // system labels / chords
    for (int s = 1; s < PCH_SYS_COUNT; s++) {
        CHECK(pch_sys_parse(pch_sys_key(s), (unsigned)std::strlen(pch_sys_key(s))) == s);
        PchStep st[PCH_MACRO_STEPS]; const int n = pch_sys_macro(s, st);
        CHECK(n >= 1 && n <= PCH_MACRO_STEPS);
        for (int i = 0; i < n; i++) CHECK(st[i].buttons != 0 && st[i].ms >= 50);
    }
    PchStep st[PCH_MACRO_STEPS];
    CHECK(pch_sys_macro(PCH_SYS_DEFEND, st) == 3);
    CHECK(st[0].buttons == (1u << PCI_R1) && st[1].buttons == ((1u << PCI_R1) | (1u << PCI_CROSS)) && st[2].buttons == (1u << PCI_R1));
    CHECK(pch_sys_macro(PCH_SYS_DIR_LEFT, st) == 3 && st[1].buttons == ((1u << PCI_R1) | (1u << PCI_LEFT)));   // Gang Up
    CHECK(pch_sys_macro(PCH_SYS_HANDS_OFF, st) == 1 && st[0].buttons == (1u << PCI_CIRCLE) && st[0].ms >= 1000);
    CHECK(std::strcmp(pch_sys_label(PCH_SYS_TARGET_NEXT, 1), pch_sys_label(PCH_SYS_TARGET_NEXT, 0)) != 0);   // battle vs field meaning
    CHECK(pch_sys_macro(0, st) == 0);
}

static void test_keys() {
    PchConfig c; pch_config_defaults(&c);
    char b[32];
    CHECK(std::string(pch_key_label(c.key[0][0], 0, b, sizeof b)) == "1");
    CHECK(std::string(pch_key_label(c.key[0][10], 0, b, sizeof b)) == "Minus");
    CHECK(std::string(pch_key_label(c.key[0][11], 1, b, sizeof b)) == "=");
    CHECK(std::string(pch_key_label(c.key[1][0], 0, b, sizeof b)) == "Shift+1");
    CHECK(std::string(pch_key_label(c.key[1][0], 1, b, sizeof b)) == "S1");
    CHECK(std::string(pch_key_label(c.key[2][9], 1, b, sizeof b)) == "C0");
    CHECK(std::string(pch_key_label(c.key[3][11], 1, b, sizeof b)) == "A=");
    for (int bar = 4; bar < PCH_BARS; bar++) for (int s = 0; s < PCH_SLOTS; s++) CHECK(c.key[bar][s] == 0);
    PchKeys k; std::memset(&k, 0, sizeof k);
    uint8_t ob[8], os[8];
    CHECK(pch_keys_down(&c, &k, ob, os, 8) == 0);
    k.down['1'] = 1;
    CHECK(pch_keys_down(&c, &k, ob, os, 8) == 1 && ob[0] == 0 && os[0] == 0);
    k.down[0xA0] = 1;   // LShift held: bar 2 slot 1, not bar 1
    CHECK(pch_keys_down(&c, &k, ob, os, 8) == 1 && ob[0] == 1 && os[0] == 0);
    k.down[0xA2] = 1;   // Shift + Ctrl + 1: no bar has that chord
    CHECK(pch_keys_down(&c, &k, ob, os, 8) == 0);
    std::memset(&k, 0, sizeof k); k.down[0x12] = 1; k.down[0xBB] = 1;   // Alt + =
    CHECK(pch_keys_down(&c, &k, ob, os, 8) == 1 && ob[0] == 3 && os[0] == 11);
    std::memset(&k, 0, sizeof k); k.down['2'] = 1; k.down['3'] = 1;
    CHECK(pch_keys_down(&c, &k, ob, os, 8) == 2);
    // a modifier key bound on its own is not "Shift held"
    PchConfig c2 = c; c2.key[5][0] = 0xA0;   // LShift alone
    std::memset(&k, 0, sizeof k); k.down[0xA0] = 1;
    CHECK(pch_keys_down(&c2, &k, ob, os, 8) == 1 && ob[0] == 5);
}

static void test_ini() {
    static PchFile f; std::memset(&f, 0, sizeof f);
    pch_config_defaults(&f.cfg);
    f.cfg.show_names = 1; f.cfg.scale = 130; f.cfg.staging = 0; f.cfg.staging_combos = 1; f.cfg.bar[2].cols = 6; f.cfg.bar[2].x = 1234; f.cfg.bar[2].y = 8000;
    f.cfg.bar[9].shown = 1; f.cfg.key[9][3] = (uint16_t)(PCI_MOD_CTRL | 'Q');
    PchProfile* p = pch_profile_find(&f, "BLUS30784_00001|00000003", 1);
    CHECK(p != nullptr && f.profiles == 1);
    p->layout.a[0][0][0] = SK(0x4FD05A87u); p->layout.a[1][5][2] = CB(4); p->layout.a[0][7][11] = SY(PCH_SYS_CHAT);
    CHECK(pch_profile_find(&f, "BLUS30784_00001|00000003", 1) == p);   // found, not added again
    CHECK(pch_profile_find(&f, "bad.name", 1) == nullptr);           // '.' would break the key
    static char buf[1 << 20];
    const int n = pch_serialize(&f, buf, sizeof buf);
    CHECK(n > 0);
    static PchFile g;
    CHECK(pch_parse(buf, (unsigned)n, &g) == 1);
    CHECK(!std::memcmp(&g.cfg, &f.cfg, sizeof g.cfg));
    CHECK(g.profiles == 1 && !std::strcmp(g.prof[0].name, p->name));
    for (int set = 0; set < PCH_SETS; set++) for (int b = 0; b < PCH_BARS; b++) for (int s = 0; s < PCH_SLOTS; s++)
        CHECK(pch_action_equal(&g.prof[0].layout.a[set][b][s], &p->layout.a[set][b][s]));
    // a second round trip is byte-identical
    static char buf2[1 << 20];
    const int n2 = pch_serialize(&g, buf2, sizeof buf2);
    CHECK(n2 == n && !std::memcmp(buf, buf2, (size_t)n));
    // rejects
    const char* bad[] = {"", "version=2\n", "version=1\nscale=20\n", "version=1\nbar1=1,5,100,100,0,-1,-1\n",
                         "version=1\nbar11=1,12,100,100,0,-1,-1\n", "version=1\nkeys1=1,2,3\n", "version=1\nkeys1=1,2,3,4,5,6,7,8,9,0,Minus,Bogus\n",
                         "version=1\nlayout.x.0.1=-,-\n", "version=1\nlayout.x.2.1=-,-,-,-,-,-,-,-,-,-,-,-\n", "version=1\nfoo=1\n",
                         "version=1\nlayout.x.0.1=P9.9,-,-,-,-,-,-,-,-,-,-,-\n", "nonsense\n"};
    static PchFile h;
    for (const char* t : bad) CHECK(pch_parse(t, (unsigned)std::strlen(t), &h) == 0);
    // minimal valid file = defaults
    CHECK(pch_parse("version=1\n", 10, &h) == 1);
    PchConfig d; pch_config_defaults(&d);
    CHECK(!std::memcmp(&h.cfg, &d, sizeof d) && h.profiles == 0);
    CHECK(d.staging == PCH_STAGING_ON && d.staging_combos == 0 && d.pause_edit == 1 && d.engage == 1);   // D3 (skills proven, combos not), D8, D9
    // a profile with only bar 1 written keeps bars 2-4 from the defaults and 5-10 empty
    const char* one = "version=1\nlayout.A|1.0.1=S00000010,-,-,-,-,-,-,-,-,-,-,-\n";
    CHECK(pch_parse(one, (unsigned)std::strlen(one), &h) == 1 && h.profiles == 1);
    CHECK(h.prof[0].layout.a[0][0][0].kind == PCH_SKILL && h.prof[0].layout.a[0][0][1].kind == PCH_NONE);
    CHECK(h.prof[0].layout.a[0][1][0].kind == PCH_PALETTE && h.prof[0].layout.a[0][4][0].kind == PCH_NONE);
    // profiles: names, the oldest is dropped when full
    static PchFile many; std::memset(&many, 0, sizeof many); pch_config_defaults(&many.cfg);
    for (int i = 0; i < PCH_MAX_PROFILES + 3; i++) { char nm[32]; std::snprintf(nm, sizeof nm, "S%d|%08X", i, i); CHECK(pch_profile_find(&many, nm, 1) != nullptr); }
    CHECK(many.profiles == PCH_MAX_PROFILES && pch_profile_find(&many, "S0|00000000", 0) == nullptr && pch_profile_find(&many, "S66|00000042", 0) != nullptr);
    char pn[64]; CHECK(std::string(pc_hotbar_profile_name(pn, sizeof pn, "BLUS30784_00002", 0x1Au)) == "BLUS30784_00002|0000001A");
    CHECK(std::string(pc_hotbar_profile_name(pn, sizeof pn, "", 3)) == "nosave|00000003");
}

static PchState state_with_palette() {
    PchState s; std::memset(&s, 0, sizeof s);
    s.valid = 1; s.battle = 1; s.bar_ready = 1; s.lines = 4; s.gauge = 1.0f; s.ac = 5; s.mp = 30;
    PchSlotInfo& a = s.pal[0][0]; a.filled = 1; a.id = 0x100; a.ac_out = 0; a.ac_in = 1; a.known = 1; a.icon = 0;
    PchSlotInfo& b = s.pal[0][1]; b.filled = 1; b.id = 0x200; b.ac_out = 7; b.ac_in = 3; b.known = 1; b.code2 = -6; b.icon = 4;   // AC short
    PchSlotInfo& c = s.pal[1][0]; c.filled = 1; c.id = 0x300; c.mp = 40; c.known = 1; c.code2 = -5; c.icon = 300;                  // MP short
    PchSlotInfo& d = s.pal[2][3]; d.filled = 1; d.combo = 1; d.id = 2; d.ac_in = 4; d.known = 1; d.icon = 291;
    PchSlotInfo& e = s.pal[1][1]; e.filled = 1; e.id = 0x400; e.known = 1; e.code2 = -3; e.icon = 9;                                // status refusal
    return s;
}

static void test_view() {
    PchState s = state_with_palette();
    static PchCatalog cat; std::memset(&cat, 0, sizeof cat);
    cat.learned_n = 2; cat.learned[0].id = 0x500; cat.learned[0].filled = 1; cat.learned[0].ac_out = 2; cat.learned[0].icon = 11;
    cat.learned[1].id = 0x100; cat.learned[1].filled = 1;
    cat.combos_n = 1; cat.combos[0].id = 9; cat.combos[0].combo = 1; cat.combos[0].ac_in = 9; cat.combos[0].filled = 1;
    PchView v;
    const PchAction a00 = P(0, 0); pch_view(&s, &cat, &a00, &v); CHECK(v.info == &s.pal[0][0] && v.usable && v.affordable && v.gauge_ready && !v.needs_staging);
    const PchAction a01 = P(0, 1); pch_view(&s, &cat, &a01, &v); CHECK(!v.affordable && !v.usable);
    const PchAction a10 = P(1, 0); pch_view(&s, &cat, &a10, &v); CHECK(!v.affordable && !v.usable);
    const PchAction a11 = P(1, 1); pch_view(&s, &cat, &a11, &v); CHECK(v.affordable && !v.usable);   // grey, not red
    const PchAction a36 = P(3, 6); pch_view(&s, &cat, &a36, &v); CHECK(v.info == nullptr);           // empty slot
    // the shared gauge: nothing is usable until it is full again (one gauge per character)
    s.gauge = 0.4f; pch_view(&s, &cat, &a00, &v); CHECK(!v.usable && v.affordable && !v.gauge_ready);
    s.gauge = 1.0f;
    // a learned skill already on the lines fires that slot; one that is not needs staging
    const PchAction on = SK(0x100); pch_view(&s, &cat, &on, &v); CHECK(v.info == &s.pal[0][0] && !v.needs_staging);
    int l = -1, k = -1; CHECK(pch_find_on_palette(&s, &on, &l, &k) == 1 && l == 0 && k == 0);
    const PchAction off = SK(0x500); pch_view(&s, &cat, &off, &v); CHECK(v.info == &cat.learned[0] && v.needs_staging);
    CHECK(pch_find_on_palette(&s, &off, &l, &k) == -1);
    const PchAction comboOn = CB(2); CHECK(pch_find_on_palette(&s, &comboOn, &l, &k) == 1 && l == 2 && k == 3);
    const PchAction comboOff = CB(9); pch_view(&s, &cat, &comboOff, &v); CHECK(v.needs_staging && v.info && v.info->combo);
    const PchAction unknown = SK(0x999); pch_view(&s, &cat, &unknown, &v); CHECK(v.info == nullptr && !v.usable);
    // combo glow: a combo runs and the cursor is on it
    s.combo_active = 1; s.cur_line = 2; s.cur_slot = 3;
    const PchAction a23 = P(2, 3); pch_view(&s, &cat, &a23, &v); CHECK(v.combo_glow);
    pch_view(&s, &cat, &a00, &v); CHECK(!v.combo_glow);
    // outside battle: shown, not usable (the game's "You are not in battle.")
    s.combo_active = 0; s.battle = 0; pch_view(&s, &cat, &a00, &v); CHECK(!v.usable);
    // system actions are always offered (the game decides what its buttons do)
    const PchAction sys = SY(PCH_SYS_CHAT); pch_view(&s, &cat, &sys, &v); CHECK(v.usable && v.info == nullptr);
    // codes unknown (field): affordability from the costs
    PchState f = state_with_palette(); f.battle = 0; f.pal[0][1].known = 0; f.ac = 7;
    pch_view(&f, &cat, &a01, &v); CHECK(v.affordable);
    f.ac = 6; pch_view(&f, &cat, &a01, &v); CHECK(!v.affordable);
}

static void test_drag() {
    PchConfig c; pch_config_defaults(&c);
    PchLayout l; pch_layout_defaults(&l);
    const PchLayout orig = l;
    PchDrag d;
    // a press that never moves is a click: nothing changes
    pch_drag_begin_slot(&d, 0, 0, &l.a[0][0][0], 100, 100);
    pch_drag_move(&d, 102, 101);
    CHECK(pch_drag_end(&d, &l, 0, &c, 0, 3) == PCH_DROP_NONE && !std::memcmp(&l, &orig, sizeof l) && !d.active);
    // slot -> slot = swap
    pch_drag_begin_slot(&d, 0, 0, &l.a[0][0][0], 100, 100);
    pch_drag_move(&d, 180, 100);
    CHECK(pch_drag_end(&d, &l, 0, &c, 1, 2) == PCH_DROP_SWAP);
    CHECK(pch_action_equal(&l.a[0][1][2], &orig.a[0][0][0]) && pch_action_equal(&l.a[0][0][0], &orig.a[0][1][2]));
    // drop on itself: nothing
    PchLayout before = l;
    pch_drag_begin_slot(&d, 0, 5, &l.a[0][0][5], 0, 0); pch_drag_move(&d, 50, 0);
    CHECK(pch_drag_end(&d, &l, 0, &c, 0, 5) == PCH_DROP_NONE && !std::memcmp(&l, &before, sizeof l));
    // slot -> outside = clear
    pch_drag_begin_slot(&d, 0, 5, &l.a[0][0][5], 0, 0); pch_drag_move(&d, 0, 300);
    CHECK(pch_drag_end(&d, &l, 0, &c, -1, -1) == PCH_DROP_CLEAR && l.a[0][0][5].kind == PCH_NONE);
    // panel -> slot = assign (into the Incorruptus set too)
    const PchAction sk = SK(0x1234);
    pch_drag_begin_panel(&d, &sk, 10, 10); pch_drag_move(&d, 400, 400);
    CHECK(pch_drag_end(&d, &l, 1, &c, 6, 11) == PCH_DROP_ASSIGN && pch_action_equal(&l.a[1][6][11], &sk));
    // panel -> outside = nothing
    before = l;
    pch_drag_begin_panel(&d, &sk, 10, 10); pch_drag_move(&d, 400, 400);
    CHECK(pch_drag_end(&d, &l, 0, &c, -1, -1) == PCH_DROP_NONE && !std::memcmp(&l, &before, sizeof l));
    // locked bars: no drag from them, no drop onto them
    c.bar[2].locked = 1;
    pch_drag_begin_slot(&d, 2, 0, &l.a[0][2][0], 0, 0); pch_drag_move(&d, 90, 0);
    CHECK(pch_drag_end(&d, &l, 0, &c, 0, 0) == PCH_DROP_NONE && !std::memcmp(&l, &before, sizeof l));
    pch_drag_begin_panel(&d, &sk, 0, 0); pch_drag_move(&d, 90, 0);
    CHECK(pch_drag_end(&d, &l, 0, &c, 2, 4) == PCH_DROP_NONE && !std::memcmp(&l, &before, sizeof l));
    pch_drag_begin_slot(&d, 0, 1, &l.a[0][0][1], 0, 0); pch_drag_move(&d, 90, 0);
    CHECK(pch_drag_end(&d, &l, 0, &c, 2, 4) == PCH_DROP_NONE && !std::memcmp(&l, &before, sizeof l));
    // inactive drag ends with nothing
    PchDrag z; std::memset(&z, 0, sizeof z);
    CHECK(pch_drag_end(&z, &l, 0, &c, 0, 0) == PCH_DROP_NONE);
}

static void test_staging() {
    PchStage s; std::memset(&s, 0, sizeof s);
    const uint8_t cur[8] = {0x4F, 0xD0, 0x5A, 0x87, 0x00, 0x01, 0x00, 0x00};
    uint8_t e[8];
    pch_stage_entry(&(const PchAction&)SK(0x11223344u), e);
    CHECK(e[0] == 0x11 && e[1] == 0x22 && e[2] == 0x33 && e[3] == 0x44 && e[4] == 0 && e[5] == 1 && e[6] == 0 && e[7] == 0);
    pch_stage_entry(&(const PchAction&)CB(5), e);
    CHECK(e[0] == 0 && e[3] == 5 && e[5] == 1 && e[6] == 1);
    // palette / system actions are never staged
    CHECK(!pch_stage_arm(&s, &(const PchAction&)P(0, 0), 1, 2, 0, 6, cur, 0));
    CHECK(!pch_stage_arm(&s, &(const PchAction&)SY(1), 1, 2, 0, 6, cur, 0));
    // a skill: armed before the call, restored right after it (one call)
    const PchAction a = SK(0xAABBCCDDu);
    CHECK(pch_stage_arm(&s, &a, 0x1000, 0x1170, 0, 6, cur, 100.0) && s.st == PCH_ST_ARMED);
    CHECK(!std::memcmp(s.saved, cur, 8) && s.staged[0] == 0xAA);
    CHECK(!pch_stage_arm(&s, &(const PchAction&)SK(1), 0x1000, 0x1170, 0, 6, cur, 101.0));   // busy
    CHECK(pch_stage_after_call(&s, 0, 101.0) == 1);
    pch_stage_restored(&s); CHECK(s.st == PCH_ST_IDLE);
    CHECK(pch_stage_arm(&s, &a, 0x1000, 0x1170, 0, 6, cur, 200.0));   // a refused skill: restored too
    CHECK(pch_stage_after_call(&s, 1, 200.0) == 1); pch_stage_restored(&s);
    // a combo the game refused: restored at once
    const PchAction c = CB(3);
    CHECK(pch_stage_arm(&s, &c, 0x1000, 0x1170, 0, 6, cur, 250.0));
    CHECK(pch_stage_after_call(&s, 1, 250.0) == 1); pch_stage_restored(&s);
    // a combo the game took: held through its hit-zone list (nothing running yet, gauge full), then while it runs
    CHECK(pch_stage_arm(&s, &c, 0x1000, 0x1170, 0, 6, cur, 300.0));
    CHECK(pch_stage_after_call(&s, 0, 300.0) == 0 && s.st == PCH_ST_HELD);
    CHECK(pch_stage_tick(&s, 0, 1, 0x1000, 1.0f, 2500.0) == 0);   // the zone list may stay open: not started -> keep
    CHECK(pch_stage_tick(&s, 1, 1, 0x1000, 0.2f, 2600.0) == 0 && s.started);   // it began
    CHECK(!pch_stage_arm(&s, &(const PchAction&)CB(4), 0x1000, 0x1170, 0, 6, cur, 2700.0));
    CHECK(!pch_stage_arm(&s, &a, 0x1000, 0x1170, 0, 6, cur, 2700.0));
    CHECK(pch_stage_same(&s, &c) && !pch_stage_same(&s, &a));
    uint8_t now[8]; std::memcpy(now, s.staged, 8);   // what memory holds while held
    CHECK(pch_stage_arm(&s, &c, 0x1000, 0x1170, 0, 6, now, 2800.0) && s.st == PCH_ST_ARMED);   // next step
    CHECK(!std::memcmp(s.saved, cur, 8));             // the ORIGINAL entry is still what comes back
    CHECK(pch_stage_after_call(&s, 0, 2800.0) == 0);
    CHECK(pch_stage_tick(&s, 1, 1, 0x1000, 0.5f, 3000.0) == 0);
    CHECK(pch_stage_tick(&s, 0, 1, 0x1000, 1.0f, 3100.0) == 0);   // idle for less than PCH_STAGE_IDLE_MS
    CHECK(pch_stage_tick(&s, 0, 1, 0x1000, 1.0f, 3000.0 + PCH_STAGE_IDLE_MS) == 1);   // over -> restore
    pch_stage_restored(&s);
    // fight over / character changed / timeout / a call that never returned through the hook -> restore
    CHECK(pch_stage_arm(&s, &c, 0x1000, 0x1170, 0, 6, cur, 0)); pch_stage_after_call(&s, 0, 0);
    CHECK(pch_stage_tick(&s, 1, 0, 0x1000, 1.0f, 1.0) == 1); pch_stage_restored(&s);
    CHECK(pch_stage_arm(&s, &c, 0x1000, 0x1170, 0, 6, cur, 0)); pch_stage_after_call(&s, 0, 0);
    CHECK(pch_stage_tick(&s, 1, 1, 0x2000, 1.0f, 1.0) == 1); pch_stage_restored(&s);
    CHECK(pch_stage_arm(&s, &c, 0x1000, 0x1170, 0, 6, cur, 0)); pch_stage_after_call(&s, 0, 0);
    CHECK(pch_stage_tick(&s, 1, 1, 0x1000, 0.5f, PCH_STAGE_MAX_MS - 1) == 0 && pch_stage_tick(&s, 1, 1, 0x1000, 0.5f, PCH_STAGE_MAX_MS) == 1); pch_stage_restored(&s);
    CHECK(pch_stage_arm(&s, &a, 0x1000, 0x1170, 0, 6, cur, 0));
    CHECK(pch_stage_tick(&s, 0, 1, 0x1000, 1.0f, 1.0) == 1); pch_stage_restored(&s);
    CHECK(pch_stage_tick(&s, 0, 0, 0, 1.0f, 0) == 0);   // idle: nothing to do
    CHECK(pch_stage_arm(&s, &c, 0x1000, 0x1170, 0, 6, cur, 0));   // past the cap at the call: released
    CHECK(pch_stage_after_call(&s, 0, PCH_STAGE_MAX_MS + 1) == 1); pch_stage_restored(&s);
}

/* WKC local (hotbar HB2): Request: "hide the Combat UI when not engaging in combat" -- who is drawn, the ini, the fade */
static PchVisIn VI(int fresh, int menu, int battle, int editing, int hud, int active, int held) {
    PchVisIn v{}; v.fresh = (uint8_t)fresh; v.menu = (uint8_t)menu; v.battle = (uint8_t)battle; v.editing = (uint8_t)editing;
    v.hud_editing = (uint8_t)hud; v.xhb_active = (uint8_t)active; v.held = (uint8_t)held; return v;
}
static void test_visibility() {
    PchConfig c; pch_config_defaults(&c);
    CHECK(c.show == PCH_SHOW_COMBAT && c.x.show_held == 1 && c.x.always == 1);   // defaults: combat only, held-in-field on
    // ---- Keyboard Hotbar
    PchVisIn v = VI(1, 0, 0, 0, 0, 0, 0);
    CHECK(pch_kb_visible(&c, &v) == PCH_VIS_HIDDEN);                 // field: no bars
    v.battle = 1; CHECK(pch_kb_visible(&c, &v) == PCH_VIS_SHOWN);    // fight starts: bars
    v.battle = 0; CHECK(pch_kb_visible(&c, &v) == PCH_VIS_HIDDEN);   // fight ends: gone
    v.editing = 1; CHECK(pch_kb_visible(&c, &v) == PCH_VIS_SHOWN);   // the hotbar editor, field
    v.menu = 1; v.fresh = 0; CHECK(pch_kb_visible(&c, &v) == PCH_VIS_SHOWN);   // the editor wins over everything (it pauses)
    v = VI(1, 0, 0, 0, 1, 0, 0); CHECK(pch_kb_visible(&c, &v) == PCH_VIS_SHOWN);   // F3 HUD editor in the field
    v.menu = 1; CHECK(pch_kb_visible(&c, &v) == PCH_VIS_HIDDEN);                    // ... but not over a menu
    v = VI(1, 1, 1, 0, 0, 0, 0); CHECK(pch_kb_visible(&c, &v) == PCH_VIS_HIDDEN);   // a menu in a fight: hidden (P6)
    v = VI(0, 0, 1, 0, 0, 0, 0); CHECK(pch_kb_visible(&c, &v) == PCH_VIS_HIDDEN);   // no fresh state (title, loading)
    c.show = PCH_SHOW_ALWAYS;
    v = VI(1, 0, 0, 0, 0, 0, 0); CHECK(pch_kb_visible(&c, &v) == PCH_VIS_SHOWN);    // Always: the field too
    v.menu = 1; CHECK(pch_kb_visible(&c, &v) == PCH_VIS_HIDDEN);
    // ---- Cross Hotbar (every combination of the inputs against the written rule)
    for (int show = 0; show < 2; show++)
        for (int always = 0; always < 2; always++)
            for (int sh = 0; sh < 2; sh++)
                for (int bits = 0; bits < 128; bits++) {
                    PchConfig k; pch_config_defaults(&k); k.show = (uint8_t)show; k.x.always = (uint8_t)always; k.x.show_held = (uint8_t)sh;
                    const PchVisIn w = VI(bits & 1, (bits >> 1) & 1, (bits >> 2) & 1, (bits >> 3) & 1, (bits >> 4) & 1, (bits >> 5) & 1, (bits >> 6) & 1);
                    int want;
                    if (w.editing) want = PCH_VIS_SHOWN;
                    else if (!w.fresh || w.menu) want = PCH_VIS_HIDDEN;
                    else if (w.hud_editing) want = PCH_VIS_SHOWN;   // WKC local (hotbar HB4): always there to arrange (HB2-HB3F: = always)
                    else if (!w.xhb_active) want = PCH_VIS_HIDDEN;
                    else if (w.battle || show == PCH_SHOW_ALWAYS) want = (always || w.held) ? PCH_VIS_SHOWN : PCH_VIS_HIDDEN;
                    else want = (sh && w.held) ? PCH_VIS_HELD : PCH_VIS_HIDDEN;
                    const int got = pcx_visible(&k, &w);
                    CHECK(got == want);
                    if (got != want) std::printf("  show %d always %d held-opt %d bits %02X: got %d want %d\n", show, always, sh, bits, got, want);
                    // the keyboard rule ignores the cross inputs
                    PchVisIn w2 = w; w2.xhb_active = 0; w2.held = 0; CHECK(pch_kb_visible(&k, &w) == pch_kb_visible(&k, &w2));
                }
    // the named cases of the request (defaults)
    pch_config_defaults(&c);
    v = VI(1, 0, 0, 0, 0, 1, 0); CHECK(pcx_visible(&c, &v) == PCH_VIS_HIDDEN);   // field, nothing held: no bar
    v.held = 1; CHECK(pcx_visible(&c, &v) == PCH_VIS_HELD);                      // field, L2 held: the left side (held only)
    v.battle = 1; v.held = 0; CHECK(pcx_visible(&c, &v) == PCH_VIS_SHOWN);       // fight: shown
    v.battle = 0; CHECK(pcx_visible(&c, &v) == PCH_VIS_HIDDEN);                  // fight over: gone
    v = VI(1, 0, 0, 0, 1, 0, 0); CHECK(pcx_visible(&c, &v) == PCH_VIS_SHOWN);    // F3 in the field (the overlay holds the pad: not active)
    v = VI(1, 0, 0, 0, 0, 1, 1); c.x.show_held = 0; CHECK(pcx_visible(&c, &v) == PCH_VIS_HIDDEN);   // option off: hidden while held
    c.x.show_held = 1; c.show = PCH_SHOW_ALWAYS; v.held = 0; CHECK(pcx_visible(&c, &v) == PCH_VIS_SHOWN);   // Always: in the field
    // ---- ini: show_hotbars / x_show_held round trip; the P4-HB keys show_field / x_show_field read and ignored
    static PchFile f; std::memset(&f, 0, sizeof f); pch_config_defaults(&f.cfg);
    static char buf[1 << 16]; static PchFile g;
    int n = pch_serialize(&f, buf, sizeof buf);
    CHECK(n > 0 && std::strstr(buf, "\nshow_hotbars=combat\n") && std::strstr(buf, "\nx_show_held=1\n") && !std::strstr(buf, "show_field"));
    f.cfg.show = PCH_SHOW_ALWAYS; f.cfg.x.show_held = 0;
    n = pch_serialize(&f, buf, sizeof buf);
    CHECK(n > 0 && std::strstr(buf, "\nshow_hotbars=always\n") && std::strstr(buf, "\nx_show_held=0\n"));
    CHECK(pch_parse(buf, (unsigned)n, &g) == 1 && g.cfg.show == PCH_SHOW_ALWAYS && g.cfg.x.show_held == 0 && !std::memcmp(&g.cfg, &f.cfg, sizeof g.cfg));
    const char* hb = "version=1\nshow_field=1\nx_show_field=1\nx_always=1\n";   // an HB file (copied by the HB2 launcher)
    CHECK(pch_parse(hb, (unsigned)std::strlen(hb), &g) == 1 && g.cfg.show == PCH_SHOW_COMBAT && g.cfg.x.show_held == 1);
    const char* hb0 = "version=1\nshow_field=0\nx_show_field=0\n";
    CHECK(pch_parse(hb0, (unsigned)std::strlen(hb0), &g) == 1 && g.cfg.show == PCH_SHOW_COMBAT);
    const char* up = "version=1\nSHOW_HOTBARS=always\n";   // keys are case-insensitive like the others
    CHECK(pch_parse(up, (unsigned)std::strlen(up), &g) == 1 && g.cfg.show == PCH_SHOW_ALWAYS);
    const char* bad[] = {"version=1\nshow_hotbars=1\n", "version=1\nshow_hotbars=never\n", "version=1\nshow_hotbars=\n", "version=1\nshow_hotbars=Always\n",
                         "version=1\nshow_field=2\n", "version=1\nx_show_field=x\n", "version=1\nx_show_held=2\n"};
    for (const char* b : bad) { const bool ok = pch_parse(b, (unsigned)std::strlen(b), &g) == 0; CHECK(ok); if (!ok) std::printf("  accepted: %s", b); }
    CHECK(std::string(pch_show_label(PCH_SHOW_COMBAT)) == "In combat only" && std::string(pch_show_label(PCH_SHOW_ALWAYS)) == "Always");
    // ---- the fade: PCH_FADE_MS (200) both ways, clamped, instant, robust
    float a = 0;
    for (int i = 0; i < 10; i++) a = pch_fade_step(a, 1, 0, 16.0);
    CHECK(a > 0.79f && a < 0.81f);                         // 160 ms of 200
    a = pch_fade_step(a, 1, 0, 16.0); a = pch_fade_step(a, 1, 0, 16.0); a = pch_fade_step(a, 1, 0, 16.0);
    CHECK(a == 1.0f);                                      // reached, never past
    a = pch_fade_step(a, 0, 0, 100.0); CHECK(a > 0.49f && a < 0.51f);
    a = pch_fade_step(a, 0, 0, 100.0); CHECK(a == 0.0f);
    a = pch_fade_step(a, 0, 0, 500.0); CHECK(a == 0.0f);
    CHECK(pch_fade_step(0.0f, 1, 1, 0.0) == 1.0f && pch_fade_step(1.0f, 0, 1, 0.0) == 0.0f && pch_fade_step(0.3f, 1, 1, 5.0) == 1.0f);   // instant
    CHECK(pch_fade_step(0.4f, 1, 0, 0.0) == 0.4f && pch_fade_step(0.4f, 1, 0, -5.0) == 0.4f);   // no time passed
    CHECK(pch_fade_step(2.0f, 1, 0, 16.0) == 1.0f && pch_fade_step(-1.0f, 0, 0, 16.0) == 0.0f);   // out of range
    { const float nan = std::nanf(""); CHECK(pch_fade_step(nan, 1, 0, 16.0) == 1.0f); }
    // frames: a 60 fps fade-in takes ~12 frames, a 30 fps one ~6
    { float q = 0; int k = 0; while (q < 1.0f && k < 100) { q = pch_fade_step(q, 1, 0, 1000.0 / 60.0); k++; } CHECK(k == 12 || k == 13); }
    { float q = 0; int k = 0; while (q < 1.0f && k < 100) { q = pch_fade_step(q, 1, 0, 1000.0 / 30.0); k++; } CHECK(k == 6 || k == 7); }
}

static void test_runtime() {
    const char* path = "pc_hotbar_test_hotbars.ini";
    std::remove(path);
    CHECK(pc_hotbar_initialize(path) == 0);   // missing: defaults written
    FILE* f = std::fopen(path, "rb"); CHECK(f != nullptr); if (f) std::fclose(f);
    CHECK(pc_hotbar_initialize(path) == 1);   // now valid
    PchConfig c; pc_hotbar_get_config(&c);
    c.show_names = 1; c.key[0][0] = 'Q';
    CHECK(pc_hotbar_set_config(&c) == 1);
    CHECK(pc_hotbar_initialize(path) == 1);
    PchConfig d; pc_hotbar_get_config(&d);
    CHECK(d.show_names == 1 && d.key[0][0] == 'Q');
    // the profile follows the save slot + character from the snapshot
    PchState s = state_with_palette(); s.char_id = 0x42;
    pc_hotbar_save_dir("BLUS30784SYSTEM", 0);   // the system data is not a slot
    pc_hotbar_save_dir("BLUS30784_00003", 0);
    pc_hotbar_publish(&s);
    PchLayout l; char prof[64];
    pc_hotbar_get_layout(&l, prof, sizeof prof);
    CHECK(std::string(prof) == "BLUS30784_00003|00000042");
    l.a[0][0][0] = SK(0x77);
    CHECK(pc_hotbar_set_layout(&l) == 1);
    // saving the game into another slot takes the bars along
    pc_hotbar_save_dir("BLUS30784_00004", 1);
    PchLayout m; pc_hotbar_get_layout(&m, prof, sizeof prof);
    CHECK(std::string(prof) == "BLUS30784_00004|00000042" && m.a[0][0][0].kind == PCH_SKILL && m.a[0][0][0].id == 0x77);
    // another character on that slot starts from its command lines
    s.char_id = 0x43; pc_hotbar_publish(&s);
    pc_hotbar_get_layout(&m, prof, sizeof prof);
    CHECK(m.a[0][0][0].kind == PCH_PALETTE);
    s.char_id = 0x42; pc_hotbar_publish(&s);
    // requests: newest wins, the guest answers
    const uint32_t r1 = pc_hotbar_request_slot(0, 0, PCH_SRCQ_CLICK);
    const uint32_t r2 = pc_hotbar_request_slot(0, 1, PCH_SRCQ_KEY);
    CHECK(r1 && r2 && r2 != r1);
    PchRequest q; CHECK(pc_hotbar_peek(&q) == 1 && q.seq == r2 && q.bar == 0 && q.slot == 1 && q.act.kind == PCH_PALETTE);
    pc_hotbar_done(r1, 1, 0, 0, 0);   // an old answer does not drop the new request
    CHECK(pc_hotbar_peek(&q) == 1 && q.seq == r2);
    pc_hotbar_done(r2, 0, -1, -6, 0);
    CHECK(pc_hotbar_peek(&q) == 0);
    PchState t; pc_hotbar_state(&t); CHECK(t.last_seq == r2 && t.last_fired == 0 && t.last_code2 == -6);
    // the transformed snapshot picks the Incorruptus set
    s.transformed = 1; s.lines = 2; pc_hotbar_publish(&s);
    const uint32_t r3 = pc_hotbar_request_slot(1, 4, PCH_SRCQ_KEY);
    CHECK(pc_hotbar_peek(&q) == 1 && q.seq == r3 && q.act.kind == PCH_SYSTEM && q.act.id == PCH_SYS_DEFEND);
    // system actions go to the pad poll, not the game's slot handler
    int sys = 0; CHECK(pc_hotbar_take_system(&sys) == 1 && sys == PCH_SYS_DEFEND && pc_hotbar_peek(&q) == 0);
    CHECK(pc_hotbar_take_system(&sys) == 0);
    s.transformed = 0; s.lines = 4; pc_hotbar_publish(&s);
    // keys: a press fires once (edge), held does not repeat; menus pass the key to the game; edit mode fires nothing
    uint8_t keys[256]; std::memset(keys, 0, sizeof keys);
    keys['Q'] = 1;   // bar 1 slot 1 was rebound to Q
    pc_hotbar_keys(keys, 0, 0);
    CHECK(keys['Q'] == 0);   // the game does not also get it
    CHECK(pc_hotbar_peek(&q) == 1 && q.bar == 0 && q.slot == 0 && q.source == PCH_SRCQ_KEY);
    pc_hotbar_done(q.seq, 1, 0, 0, 0);
    keys['Q'] = 1; pc_hotbar_keys(keys, 0, 0); CHECK(pc_hotbar_peek(&q) == 0);   // still held: no repeat
    std::memset(keys, 0, sizeof keys); pc_hotbar_keys(keys, 0, 0);
    keys['2'] = 1; pc_hotbar_keys(keys, 1, 0); CHECK(keys['2'] == 1 && pc_hotbar_peek(&q) == 0);   // a menu owns the pad
    std::memset(keys, 0, sizeof keys); pc_hotbar_keys(keys, 0, 0);
    pc_hotbar_set_editing(1); keys['3'] = 1; pc_hotbar_keys(keys, 0, 0); CHECK(pc_hotbar_peek(&q) == 0); pc_hotbar_set_editing(0);
    std::memset(keys, 0, sizeof keys); pc_hotbar_keys(keys, 0, 0);
    // empty slots ask nothing
    PchLayout e; pc_hotbar_get_layout(&e, nullptr, 0); std::memset(&e.a[0][9][0], 0, sizeof(PchAction));
    pc_hotbar_set_layout(&e);
    CHECK(pc_hotbar_request_slot(9, 0, PCH_SRCQ_CLICK) == 0);
    CHECK(pc_hotbar_request_slot(-1, 0, PCH_SRCQ_CLICK) == 0 && pc_hotbar_request_slot(0, 12, PCH_SRCQ_CLICK) == 0);
    // reset = the command lines again
    CHECK(pc_hotbar_reset_layout() == 1);
    pc_hotbar_get_layout(&e, nullptr, 0); CHECK(e.a[0][0][0].kind == PCH_PALETTE);
    // the file written is a valid hotbars.ini that keeps both slot profiles
    CHECK(pc_hotbar_initialize(path) == 1);
    std::remove(path);
}

// WKC local (hotbar HB3): the cooldown on the slots (countdown maths, owner, ready flash, measured rate) and the
// Command Circle rule. Request: "get rid of the Circle action that says sting ... just give the action on the Bar or the
// Crossbar a cool down of how ever long the cool down is."
static bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }
static std::string fmt(double ms) { char b[16]; pch_cd_format(ms, b, sizeof b); return b; }
// one refill at a constant rate (gauge per ms), sampled every dt ms from t, until full; returns the time it was full
static double refill(PchCd* c, uint32_t ch, double t, double rate, double dt, float g = 0.0f, int ub = -1, int us = -1, double ut = -1e9) {
    for (int i = 0; i < 2000 && g < 0.999f; i++) {   /* until the sample the tracker calls full */ t += dt; g = (float)std::fmin(1.0, g + rate * dt); pch_cd_sample(c, ch, 1, g, t, ub, us, ut); }
    return t;
}
static void test_cooldown() {
    // ---- the number
    CHECK(fmt(1600) == "1.6"); CHECK(fmt(1550) == "1.6"); CHECK(fmt(1501) == "1.6"); CHECK(fmt(1500) == "1.5");
    CHECK(fmt(100) == "0.1"); CHECK(fmt(1) == "0.1"); CHECK(fmt(0.001) == "0.1");
    CHECK(fmt(2900) == "2.9"); CHECK(fmt(2950) == "3"); CHECK(fmt(2999) == "3"); CHECK(fmt(3000) == "3");
    CHECK(fmt(3001) == "4"); CHECK(fmt(4000) == "4"); CHECK(fmt(12345) == "13");
    CHECK(fmt(0) == ""); CHECK(fmt(-5) == ""); CHECK(fmt(std::nan("")) == "");
    { char b[4]; CHECK(std::string(pch_cd_format(1234, b, sizeof b)) == "1.3"); }
    CHECK(std::string(pch_cdn_label(PCH_CDN_USED)) == "Used slot" && std::string(pch_cdn_label(PCH_CDN_ALL)) == "All slots" &&
          std::string(pch_cdn_label(PCH_CDN_OFF)) == "Off");

    // ---- a used slot's refill: the hero's measured ~1.8 s (rate 1/1800 per ms), 30 fps samples
    const uint32_t ch = 0x70; const double R = 1.0 / 1800.0, dt = 33.3;
    PchCd c; pch_cd_reset(&c);
    CHECK(pch_cd_remaining_ms(&c, 0) < 0 && !pch_cd_owner(&c, nullptr, nullptr));
    double t = 1000;
    for (int i = 0; i < 5; i++) { t += dt; pch_cd_sample(&c, ch, 1, 1.0f, t, -1, -1, 0); }
    CHECK(pch_cd_remaining_ms(&c, t) < 0);                        // full: no cooldown
    const double used = t + 5;                                    // the game took key 4 of bar 1 ...
    t += 30; pch_cd_sample(&c, ch, 1, 0.0f, t, 0, 3, used);       // ... and the gauge dropped 25 ms later
    int ob = -1, os = -1;
    CHECK(pch_cd_owner(&c, &ob, &os) == 1 && ob == 0 && os == 3); // the slot that was used owns it
    CHECK(pch_cd_remaining_ms(&c, t) < 0);                        // nothing measured yet for this character: no number
    t += dt; pch_cd_sample(&c, ch, 1, (float)(R * dt), t, 0, 3, used);
    CHECK(pch_cd_remaining_ms(&c, t) < 0);                        // under PCH_CD_MIN_RISE_MS of rising: still not trusted
    float g = (float)(R * dt);
    for (int i = 0; i < 3; i++) { t += dt; g += (float)(R * dt); pch_cd_sample(&c, ch, 1, g, t, 0, 3, used); }
    CHECK(near(pch_cd_rate(&c), R, R * 0.01));                    // measured from the game's gauge
    CHECK(near(pch_cd_remaining_ms(&c, t), (1.0 - g) / R, 3.0));  // (1 - gauge) / rate
    CHECK(near(pch_cd_remaining_ms(&c, t + 20), (1.0 - g) / R - 20, 3.0));    // counts down between samples
    CHECK(near(pch_cd_remaining_ms(&c, t + 500), (1.0 - g) / R - 100, 3.0));  // at most 100 ms past the last sample
    CHECK(fmt(pch_cd_remaining_ms(&c, t)) == "1.7");              // 0.074 charged: 1667 ms -> "1.7"
    CHECK(pch_cd_flash(&c, 0, 3, t) == 0.0f);
    const double full = refill(&c, ch, t, R, dt, g, 0, 3, used);
    CHECK(!pch_cd_owner(&c, nullptr, nullptr) && pch_cd_remaining_ms(&c, full) < 0);   // ready
    CHECK(near(pch_cd_flash(&c, 0, 3, full), 1.0, 1e-6));         // the ready flash on the used slot
    CHECK(pch_cd_flash(&c, 0, 3, full + PCH_CD_FLASH_MS * 0.5) > 0.4f && pch_cd_flash(&c, 0, 3, full + PCH_CD_FLASH_MS * 0.5) < 0.6f);
    CHECK(pch_cd_flash(&c, 0, 3, full + PCH_CD_FLASH_MS) == 0.0f);
    CHECK(pch_cd_flash(&c, 0, 4, full) == 0.0f && pch_cd_flash(&c, 1, 3, full) == 0.0f);   // only that slot
    CHECK(near(pch_cd_rate(&c), R, R * 0.02));                    // the finished refill is kept for this character

    // ---- the next command: the kept rate gives the number at once; a hold at 0 (the attack) does not count down
    t = full + 600; pch_cd_sample(&c, ch, 1, 1.0f, t, 0, 3, used);
    const double used2 = t + 10;
    t += 40; pch_cd_sample(&c, ch, 1, 0.0f, t, PCX_REQ_BAR(0, 1), 6, used2);   // a Cross Hotbar slot (set 1 right, Cross)
    CHECK(pch_cd_owner(&c, &ob, &os) && ob == PCX_REQ_BAR(0, 1) && os == 6);
    CHECK(near(pch_cd_remaining_ms(&c, t), 1800, 40));            // the kept rate: ~1.8 s
    for (int i = 0; i < 9; i++) { t += dt; pch_cd_sample(&c, ch, 1, 0.0f, t, PCX_REQ_BAR(0, 1), 6, used2); }   // 300 ms held at 0
    CHECK(near(pch_cd_remaining_ms(&c, t), 1800, 40) && near(pch_cd_remaining_ms(&c, t + 90), 1800, 40));   // not counting
    // ... then a SLOWER refill (e.g. a status): the live rate wins, the hold did not dilute it
    const double R2 = 1.0 / 2400.0; g = 0;
    for (int i = 0; i < 6; i++) { t += dt; g += (float)(R2 * dt); pch_cd_sample(&c, ch, 1, g, t, PCX_REQ_BAR(0, 1), 6, used2); }
    CHECK(near(pch_cd_rate(&c), R2, R2 * 0.01) && near(pch_cd_remaining_ms(&c, t), (1.0 - g) / R2, 3.0));
    const double full2 = refill(&c, ch, t, R2, dt, g, PCX_REQ_BAR(0, 1), 6, used2);
    CHECK(pch_cd_flash(&c, PCX_REQ_BAR(0, 1), 6, full2) > 0.99f && pch_cd_flash(&c, 0, 3, full2) == 0.0f);

    // ---- who owns it: a request taken long before the drop, or one already used, owns nothing
    t = full2 + 3000; pch_cd_sample(&c, ch, 1, 1.0f, t, 2, 0, full2 + 100);
    t += 40; pch_cd_sample(&c, ch, 1, 0.0f, t, 2, 0, t - 40 - PCH_CD_OWNER_MS - 100);   // too old
    CHECK(!pch_cd_owner(&c, nullptr, nullptr) && pch_cd_remaining_ms(&c, t) > 0);          // shared sweep, still timed
    t = refill(&c, ch, t, R, dt);
    CHECK(pch_cd_flash(&c, 2, 0, t) == 0.0f);                     // nobody owned it: no flash
    const double u3 = t + 5; t += 30; pch_cd_sample(&c, ch, 1, 0.0f, t, 1, 1, u3);
    CHECK(pch_cd_owner(&c, &ob, &os) && ob == 1 && os == 1);
    t += 100; pch_cd_sample(&c, ch, 1, 1.0f, t, 1, 1, u3);        // full again (ends it: the flash)
    CHECK(pch_cd_flash(&c, 1, 1, t) > 0.99f);
    t += 100; pch_cd_sample(&c, ch, 1, 0.0f, t, 1, 1, u3);        // a drop the hotbar did not ask for, 235 ms after u3:
    CHECK(!pch_cd_owner(&c, nullptr, nullptr));                   // one request owns one cooldown
    CHECK(pch_cd_flash(&c, 1, 1, t) == 0.0f);                     // a new cooldown ends the old flash

    // ---- the fight ends mid-refill: no cooldown, no flash; the field never runs one
    pch_cd_sample(&c, ch, 0, 0.3f, t + 50, 1, 1, u3);
    CHECK(pch_cd_remaining_ms(&c, t + 50) < 0 && pch_cd_flash(&c, 1, 1, t + 50) == 0.0f);
    pch_cd_sample(&c, ch, 0, 0.0f, t + 100, 1, 1, u3); pch_cd_sample(&c, ch, 0, 0.5f, t + 150, 1, 1, u3);
    CHECK(pch_cd_remaining_ms(&c, t + 150) < 0);
    // ---- a fight starts with the gauge not full: a shared cooldown (no owner), timed by the kept rate
    t += 1000; pch_cd_sample(&c, ch, 1, 0.5f, t, 1, 1, u3);
    CHECK(!pch_cd_owner(&c, nullptr, nullptr) && near(pch_cd_remaining_ms(&c, t), 0.5 / pch_cd_rate(&c), 1.0));
    // ---- another character (Incorruptus / a party switch): its own gauge, its own rate (none measured yet)
    pch_cd_sample(&c, 0x71, 1, 0.2f, t + 40, 1, 1, u3);
    CHECK(pch_cd_remaining_ms(&c, t + 40) < 0 && !pch_cd_owner(&c, nullptr, nullptr));
    t = refill(&c, 0x71, t + 40, 1.0 / 1500.0, dt, 0.2f);
    t += 300; pch_cd_sample(&c, 0x71, 1, 1.0f, t, -1, -1, 0); t += 30; pch_cd_sample(&c, 0x71, 1, 0.0f, t, -1, -1, 0);
    CHECK(near(pch_cd_rate(&c), 1.0 / 1500.0, 1.0 / 1500.0 * 0.03));   // its own rate, not the hero's
    pch_cd_sample(&c, ch, 1, 0.0f, t + 30, -1, -1, 0);
    CHECK(near(pch_cd_rate(&c), R, R * 0.2));                     // back to the first character: its kept rate
    // ---- odd input: the same time again is ignored, NaN / >1 clamped
    PchCd z; pch_cd_reset(&z);
    pch_cd_sample(&z, ch, 1, 1.0f, 10, -1, -1, 0); pch_cd_sample(&z, ch, 1, 0.0f, 10, -1, -1, 0);
    CHECK(z.run == 0);
    pch_cd_sample(&z, ch, 1, std::nanf(""), 20, -1, -1, 0); CHECK(z.run == 1 && z.g == 0.0f);
    pch_cd_sample(&z, ch, 1, 7.0f, 30, -1, -1, 0); CHECK(z.run == 0 && z.g == 1.0f);

    // ---- the Command Circle: hidden only while a hotbar is the control type and the option is on (default on)
    PchConfig k; pch_config_defaults(&k);
    CHECK(k.hide_circle == 1 && k.cd_numbers == PCH_CDN_USED);
    CHECK(pch_hide_circle(0, &k) == 0);   // Original: the game's own circle
    CHECK(pch_hide_circle(1, &k) == 1);   // Cross Hotbar
    CHECK(pch_hide_circle(2, &k) == 1);   // Keyboard Hotbar
    k.hide_circle = 0;
    CHECK(pch_hide_circle(0, &k) == 0 && pch_hide_circle(1, &k) == 0 && pch_hide_circle(2, &k) == 0);
    CHECK(pch_hide_circle(1, nullptr) == 0);

    // ---- hotbars.ini: cooldown_numbers / hide_circle round trip, rejects, an HB2 file gets the defaults
    for (int m = 0; m < PCH_CDN_COUNT; m++)
        for (int h = 0; h <= 1; h++) {
            static PchFile f; std::memset(&f, 0, sizeof f); pch_config_defaults(&f.cfg);
            f.cfg.cd_numbers = (uint8_t)m; f.cfg.hide_circle = (uint8_t)h;
            static char buf[1 << 16]; const int n = pch_serialize(&f, buf, sizeof buf);
            CHECK(n > 0);
            static PchFile r; CHECK(pch_parse(buf, (unsigned)n, &r) == 1);
            CHECK(r.cfg.cd_numbers == m && r.cfg.hide_circle == h);
        }
    {
        static PchFile r;
        const char* hb2 = "version=1\nshow_hotbars=combat\n";
        CHECK(pch_parse(hb2, (unsigned)std::strlen(hb2), &r) == 1 && r.cfg.cd_numbers == PCH_CDN_USED && r.cfg.hide_circle == 1);
        const char* bad[] = {"version=1\ncooldown_numbers=some\n", "version=1\ncooldown_numbers=\n", "version=1\nhide_circle=2\n",
                             "version=1\nhide_circle=on\n", "version=1\ncooldown_numbers=USED\n"};
        for (const char* b : bad) CHECK(pch_parse(b, (unsigned)std::strlen(b), &r) == 0);
        const char* ok = "version=1\ncooldown_numbers=off\nhide_circle=0\n";
        CHECK(pch_parse(ok, (unsigned)std::strlen(ok), &r) == 1 && r.cfg.cd_numbers == PCH_CDN_OFF && r.cfg.hide_circle == 0);
    }

    // ---- runtime: the slot of a request the game TOOK is published (used_*); a refused one changes nothing
    PchAction a{}; a.kind = PCH_PALETTE; a.line = 0; a.slot = 2;
    const uint32_t q1 = pc_hotbar_request(&a, 4, 7, PCH_SRCQ_KEY);
    PchState s0; pc_hotbar_state(&s0);
    pc_hotbar_done(q1, 1, 0, 0, 0);
    PchState s1; pc_hotbar_state(&s1);
    CHECK(s1.used_bar == 4 && s1.used_slot == 7 && s1.used_t > 0 && s1.used_t <= pc_hotbar_now_ms());
    const uint32_t q2 = pc_hotbar_request(&a, PCX_REQ_BAR(2, 1), 5, PCH_SRCQ_PAD);
    pc_hotbar_done(q2, 0, -5, 0, 1);   // refused (gauge not full)
    PchState s2; pc_hotbar_state(&s2);
    CHECK(s2.used_bar == 4 && s2.used_slot == 7 && s2.used_t == s1.used_t);
    PchState pub = s2; pub.used_bar = 9; pub.used_slot = 9; pub.used_t = 1;   // the game thread's snapshot does not overwrite it
    pc_hotbar_publish(&pub);
    PchState s3; pc_hotbar_state(&s3);
    CHECK(s3.used_bar == 4 && s3.used_slot == 7 && s3.used_t == s1.used_t && s3.t_ms > 0 && s3.t_ms <= pc_hotbar_now_ms());
    const uint32_t q3 = pc_hotbar_request(&a, PCX_REQ_BAR(2, 1), 5, PCH_SRCQ_PAD);
    pc_hotbar_done(q3 + 1, 1, 0, 0, 0);   // an answer for another request: not this slot
    PchState s4; pc_hotbar_state(&s4);
    CHECK(s4.used_bar == 4);
    pc_hotbar_done(q3, 1, 0, 0, 0);
    PchState s5; pc_hotbar_state(&s5);
    CHECK(s5.used_bar == PCX_REQ_BAR(2, 1) && s5.used_slot == 5);
    (void)s0;
}

int main() {
    test_model();
    test_keys();
    test_ini();
    test_view();
    test_drag();
    test_staging();
    test_runtime();
    test_visibility();   // WKC local (hotbar HB2)
    test_cooldown();     // WKC local (hotbar HB3)
    std::printf("pc_hotbar_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
