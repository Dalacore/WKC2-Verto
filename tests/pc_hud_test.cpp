// WKC local (hotbar P6): host-only tests for the HUD LAYOUT (libs/input/pc_hud.c): the element table, the transform and
// its inverse, world-anchored scaling, the anchor fix on the first edit (nothing jumps), moving with / without the grid,
// corner resizing (uniform + free aspect, the opposite corner stays put, clamps), scaling about the centre, the hit
// test, hud-layout.ini round trip + rejects, undo (order, overflow), the controller editor (selection with repeat,
// stick dead zone and speed, triggers, buttons), the game-option tables and the runtime exchange (publish / take /
// measured / requests / menu scale / save + reload of the file).
#include "pc_hud.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
static bool near(float a, float b, float eps = 0.01f) { return std::fabs(a - b) <= eps; }

static void test_table() {
    for (int e = 0; e < PHD_COUNT; e++) {
        const PhdInfo* i = phd_info(e);
        CHECK(i && i->key && i->label && *i->key && *i->label);
        CHECK(phd_find(i->key) == e);
        CHECK(i->place[2] > i->place[0] && i->place[3] > i->place[1]);
        for (int k = 0; k < e; k++) CHECK(std::strcmp(phd_info(k)->key, i->key) != 0);
    }
    CHECK(phd_info(-1) == nullptr && phd_info(PHD_COUNT) == nullptr);
    CHECK(phd_find("nope") == -1 && phd_find(nullptr) == -1);
    CHECK(phd_info(PHD_NAMES)->flags & PHD_F_WORLD);
    CHECK(phd_info(PHD_DAMAGE)->flags & PHD_F_WORLD);
    CHECK(phd_info(PHD_TARROW)->flags & PHD_F_WORLD);
    CHECK(phd_info(PHD_TMARKER)->flags & PHD_F_WORLD);
    CHECK(PHD_COUNT <= 32);   /* one bit each in the drawn mask */
    CHECK(!(phd_info(PHD_MINIMAP)->flags & PHD_F_WORLD));
    CHECK(phd_info(PHD_CMDBAR)->flags & PHD_F_BATTLE);
}

static void test_transform() {
    PhdXform x; phd_xf_identity(&x);
    CHECK(phd_xf_is_identity(&x));
    float a, b;
    for (float px = -100; px <= 1400; px += 137) for (float py = -50; py <= 800; py += 91) {
        phd_apply(&x, px, py, &a, &b); CHECK(a == px && b == py);   /* identity: exact (menus share the path) */
    }
    x.dx = 30; x.dy = -12; x.sx = 1.5f; x.sy = 0.75f; x.ax = 100; x.ay = 200;
    CHECK(!phd_xf_is_identity(&x));
    phd_apply(&x, 100, 200, &a, &b); CHECK(near(a, 130) && near(b, 188));   /* the anchor only moves by d */
    phd_apply(&x, 200, 300, &a, &b); CHECK(near(a, 100 + 150 + 30) && near(b, 200 + 75 - 12));
    for (float px = 0; px <= 1280; px += 160) for (float py = 0; py <= 720; py += 90) {
        float u, v; phd_apply(&x, px, py, &a, &b); phd_inverse(&x, a, b, &u, &v);
        CHECK(near(u, px, 0.02f) && near(v, py, 0.02f));
    }
    const float r[4] = {100, 200, 300, 260};
    float o[4]; phd_apply_rect(&x, r, o);
    CHECK(near(o[0], 130) && near(o[1], 188) && near(o[2], 430) && near(o[3], 233));
    /* a mirrored-looking rect still comes out ordered */
    PhdXform y; phd_xf_identity(&y); y.sx = y.sy = 1;
    const float rr[4] = {300, 260, 100, 200}; phd_apply_rect(&y, rr, o); CHECK(o[0] == 100 && o[2] == 300 && o[1] == 200 && o[3] == 260);
    /* world: scale about the item's own anchor, never moved */
    PhdXform w; phd_xf_identity(&w); w.sx = w.sy = 2.0f; w.dx = 99;   /* dx is ignored by the world form */
    phd_apply_world(&w, 640, 360, 650, 370, &a, &b); CHECK(near(a, 660) && near(b, 380));
    phd_apply_world(&w, 640, 360, 640, 360, &a, &b); CHECK(a == 640 && b == 360);
    /* the native rect: placeholder until seen, then measured; never zero sized */
    PhdLayout l; phd_defaults(&l);
    float n[4]; phd_native(&l, PHD_MINIMAP, n);
    CHECK(std::memcmp(n, phd_info(PHD_MINIMAP)->place, sizeof n) == 0);
    l.has_seen[PHD_MINIMAP] = 1; l.seen[PHD_MINIMAP][0] = 10; l.seen[PHD_MINIMAP][1] = 20; l.seen[PHD_MINIMAP][2] = 10; l.seen[PHD_MINIMAP][3] = 21;
    phd_native(&l, PHD_MINIMAP, n); CHECK(n[0] == 10 && n[2] >= 14 && n[3] >= 24);
}

static void test_editor_math() {
    const float nat[4] = {1000, 50, 1200, 250};   /* a 200 x 200 element */
    PhdXform x; phd_xf_identity(&x);
    float r[4];
    /* the first edit fixes the anchor at the element's centre without a jump */
    phd_fix_anchor(&x, nat);
    CHECK(near(x.ax, 1100) && near(x.ay, 150));
    phd_apply_rect(&x, nat, r); CHECK(near(r[0], 1000) && near(r[1], 50) && near(r[2], 1200) && near(r[3], 250));
    /* fixing again with a scaled transform keeps the picture */
    PhdXform s; phd_xf_identity(&s); s.sx = s.sy = 1.5f; s.dx = 7; s.dy = -3;
    float before[4], after[4]; phd_apply_rect(&s, nat, before); phd_fix_anchor(&s, nat); phd_apply_rect(&s, nat, after);
    for (int i = 0; i < 4; i++) CHECK(near(before[i], after[i], 0.02f));
    /* move without grid */
    phd_move(&x, nat, -300.5f, 400.25f, 0);
    phd_apply_rect(&x, nat, r); CHECK(near(r[0], 699.5f) && near(r[1], 450.25f) && near(r[2] - r[0], 200));
    /* move with grid 8: the top-left lands on the grid */
    phd_move(&x, nat, 3, 3, 8);
    phd_apply_rect(&x, nat, r);
    CHECK(near(std::fmod(r[0], 8.0f), 0) && near(std::fmod(r[1], 8.0f), 0));
    CHECK(near(r[0], 704) && near(r[1], 456));
    /* resize: drag the bottom-right corner to double the size; the top-left stays */
    PhdXform z; phd_xf_identity(&z);
    phd_resize(&z, nat, 2, 1400, 450, 0);
    phd_apply_rect(&z, nat, r);
    CHECK(near(z.sx, 2.0f) && near(z.sy, 2.0f));
    CHECK(near(r[0], 1000) && near(r[1], 50) && near(r[2], 1400) && near(r[3], 450));
    /* uniform: a pointer off the diagonal is projected onto it */
    PhdXform u; phd_xf_identity(&u);
    phd_resize(&u, nat, 2, 1300, 250, 0);   /* projection of (+300,+200) on (1,1)*200 -> k = 1.25 */
    CHECK(near(u.sx, 1.25f) && near(u.sy, 1.25f));
    /* drag the top-left corner: the bottom-right stays */
    PhdXform t; phd_xf_identity(&t);
    phd_resize(&t, nat, 0, 1100, 150, 0);
    phd_apply_rect(&t, nat, r); CHECK(near(t.sx, 0.5f) && near(r[2], 1200) && near(r[3], 250) && near(r[0], 1100) && near(r[1], 150));
    /* top-right and bottom-left */
    PhdXform tr; phd_xf_identity(&tr); phd_resize(&tr, nat, 1, 1300, -50, 0);
    phd_apply_rect(&tr, nat, r); CHECK(near(tr.sx, 1.5f) && near(r[0], 1000) && near(r[3], 250));
    PhdXform bl; phd_xf_identity(&bl); phd_resize(&bl, nat, 3, 900, 350, 0);
    phd_apply_rect(&bl, nat, r); CHECK(near(bl.sx, 1.5f) && near(r[2], 1200) && near(r[1], 50));
    /* free aspect */
    PhdXform f; phd_xf_identity(&f); phd_resize(&f, nat, 2, 1600, 150, 1);
    phd_apply_rect(&f, nat, r); CHECK(near(f.sx, 3.0f) && near(f.sy, 0.5f) && near(r[0], 1000) && near(r[1], 50) && near(r[2], 1600) && near(r[3], 150));
    /* clamps */
    PhdXform c; phd_xf_identity(&c); phd_resize(&c, nat, 2, 1001, 51, 0); CHECK(near(c.sx, PHD_SCALE_MIN));
    phd_resize(&c, nat, 2, 99999, 99999, 0); CHECK(near(c.sx, PHD_SCALE_MAX));
    phd_apply_rect(&c, nat, r); CHECK(near(r[0], 1000) && near(r[1], 50));   /* still pinned */
    /* repeated resizes accumulate from the current size */
    PhdXform q; phd_xf_identity(&q); phd_resize(&q, nat, 2, 1400, 450, 0); phd_resize(&q, nat, 2, 1200, 250, 0);
    CHECK(near(q.sx, 1.0f)); phd_apply_rect(&q, nat, r); CHECK(near(r[2], 1200));
    /* scale about the centre */
    PhdXform m; phd_xf_identity(&m); phd_move(&m, nat, -100, 100, 0);
    float c0[2]; phd_apply_rect(&m, nat, r); c0[0] = (r[0] + r[2]) / 2; c0[1] = (r[1] + r[3]) / 2;
    phd_scale_by(&m, nat, 1.5f); phd_apply_rect(&m, nat, r);
    CHECK(near((r[0] + r[2]) / 2, c0[0]) && near((r[1] + r[3]) / 2, c0[1]) && near(r[2] - r[0], 300));
    phd_scale_by(&m, nat, 1000.0f); CHECK(near(m.sx, PHD_SCALE_MAX));
    /* reset */
    PhdLayout l; phd_defaults(&l); l.e[PHD_QUEST] = m; l.e[PHD_QUEST].hidden = 1; phd_reset(&l, PHD_QUEST); CHECK(phd_xf_is_identity(&l.e[PHD_QUEST]));
    phd_reset(&l, -1); phd_reset(&l, PHD_COUNT);   /* ignored */
    /* hit test */
    const float sh[4] = {100, 100, 300, 200};
    CHECK(phd_hit(sh, 100, 100, 8) == 0 && phd_hit(sh, 305, 96, 8) == 1 && phd_hit(sh, 299, 205, 8) == 2 && phd_hit(sh, 92, 200, 8) == 3);
    CHECK(phd_hit(sh, 200, 150, 8) == 4 && phd_hit(sh, 50, 50, 8) == -1 && phd_hit(sh, 310, 150, 8) == -1);
}

static void test_ini() {
    PhdLayout l; phd_defaults(&l);
    l.grid = 16; l.snap = 0;
    l.e[PHD_MINIMAP].dx = -812.5f; l.e[PHD_MINIMAP].dy = 33.25f; l.e[PHD_MINIMAP].sx = l.e[PHD_MINIMAP].sy = 0.8f;
    l.e[PHD_MINIMAP].ax = 1135; l.e[PHD_MINIMAP].ay = 165; l.e[PHD_MINIMAP].opacity = 70;
    l.e[PHD_QUEST].hidden = 1;
    l.e[PHD_PARTY].sx = 1.25f; l.e[PHD_PARTY].sy = 0.9f;   /* free aspect element */
    l.e[PHD_NAMES].sx = l.e[PHD_NAMES].sy = 1.5f;
    l.has_seen[PHD_LIVELOG] = 1; l.seen[PHD_LIVELOG][0] = 32; l.seen[PHD_LIVELOG][1] = 400; l.seen[PHD_LIVELOG][2] = 520.5f; l.seen[PHD_LIVELOG][3] = 560;
    static char buf[1 << 16];
    const int n = phd_serialize(&l, buf, sizeof buf);
    CHECK(n > 0);
    PhdLayout back; CHECK(phd_parse(buf, &back));
    CHECK(back.grid == 16 && back.snap == 0);
    for (int e = 0; e < PHD_COUNT; e++) {
        CHECK(near(back.e[e].dx, l.e[e].dx) && near(back.e[e].dy, l.e[e].dy) && near(back.e[e].sx, l.e[e].sx, 1e-4f) && near(back.e[e].sy, l.e[e].sy, 1e-4f));
        CHECK(near(back.e[e].ax, l.e[e].ax) && near(back.e[e].ay, l.e[e].ay) && back.e[e].opacity == l.e[e].opacity && back.e[e].hidden == l.e[e].hidden);
        CHECK(back.has_seen[e] == l.has_seen[e]);
    }
    CHECK(near(back.seen[PHD_LIVELOG][2], 520.5f));
    /* a second round trip is byte-identical */
    static char buf2[1 << 16]; const int n2 = phd_serialize(&back, buf2, sizeof buf2);
    CHECK(n2 == n && std::memcmp(buf, buf2, (size_t)n) == 0);
    /* too small a buffer */
    char tiny[64]; CHECK(phd_serialize(&l, tiny, sizeof tiny) < 0);
    /* minimal files */
    PhdLayout m; CHECK(phd_parse("version=1\n", &m)); CHECK(phd_xf_is_identity(&m.e[PHD_MINIMAP]) && m.grid == 8 && m.snap == 1);
    CHECK(phd_parse("# hi\r\nversion=1\r\n\r\nminimap=10,20,1,1,640,360,100,0\r\n", &m) && near(m.e[PHD_MINIMAP].dx, 10));
    /* rejects (the caller keeps its own copy) */
    const char* bad[] = {
        "", "minimap=0,0,1,1,640,360,100,0\n", "version=2\n", "version=1\nfoo=1\n", "version=1\nminimap=0,0,1,1,640,360,100\n",
        "version=1\nminimap=0,0,1,1,640,360,100,0,5\n", "version=1\nminimap=0,0,9,9,640,360,100,0\n", "version=1\nminimap=0,0,0.1,0.1,640,360,100,0\n",
        "version=1\nminimap=0,0,1,1,640,360,101,0\n", "version=1\nminimap=0,0,1,1,640,360,50.5,0\n", "version=1\nminimap=0,0,1,1,640,360,100,2\n",
        "version=1\nminimap=x,0,1,1,640,360,100,0\n", "version=1\nminimap=nan,0,1,1,640,360,100,0\n", "version=1\nminimap=99999,0,1,1,640,360,100,0\n",
        "version=1\ngrid=65\n", "version=1\ngrid=-1\n", "version=1\nsnap=2\n", "version=1\nseen.minimap=10,10,5,5\n", "version=1\nseen.nope=0,0,1,1\n",
        "version=1\nminimap\n", "version=1\nminimap=0,0,1,1,640,360,100,0 \n",
    };
    for (const char* t : bad) { PhdLayout k; k.grid = 99; CHECK(!phd_parse(t, &k)); CHECK(k.grid == 99); }
    /* world elements never keep an offset; non-free elements keep a uniform scale */
    CHECK(phd_parse("version=1\nnames=50,60,2,2,640,360,100,0\ncircle=0,0,2,1,640,360,100,0\n", &m));
    CHECK(m.e[PHD_NAMES].dx == 0 && m.e[PHD_NAMES].dy == 0 && near(m.e[PHD_NAMES].sx, 2));
    CHECK(near(m.e[PHD_CIRCLE].sx, 2) && near(m.e[PHD_CIRCLE].sy, 2));
}

static void test_undo() {
    static PhdUndo u; phd_undo_clear(&u);
    static PhdSnap s, out;
    CHECK(!phd_undo_pop(&u, &out));
    for (int i = 0; i < PHD_UNDO_MAX + 5; i++) {
        phd_defaults(&s.lay); s.lay.e[0].dx = (float)i; s.extra_len = 2; s.extra[0] = (uint8_t)i; s.extra[1] = 0xAB; s.game[0] = (uint8_t)(i * 3);
        phd_undo_push(&u, &s);
    }
    CHECK(u.n == PHD_UNDO_MAX);
    int expect = PHD_UNDO_MAX + 4, pops = 0;
    while (phd_undo_pop(&u, &out)) {
        CHECK(out.lay.e[0].dx == (float)expect && out.extra[0] == (uint8_t)expect && out.extra[1] == 0xAB && out.game[0] == (uint8_t)(expect * 3));
        expect--; pops++;
    }
    CHECK(pops == PHD_UNDO_MAX && expect == 4);   /* the five oldest fell off */
    CHECK(sizeof(((PhdSnap*)0)->extra) == PHD_EXTRA_MAX);
}

static void test_pad() {
    PhdPad p{}; PhdPadIn in{}; float mx, my, k;
    double t = 0;
    auto step = [&](uint16_t b, float lx, float ly, double dt = 16.0) { in.buttons = b; in.lx = lx; in.ly = ly; t += dt; return phd_pad_step(&p, &in, t, dt, 10, &mx, &my, &k); };
    const uint16_t UP = 0x10, DOWN = 0x40, L1 = 0x400, R1 = 0x800, L2 = 0x100, R2 = 0x200, SQ = 0x8000, TRI = 0x1000, SEL = 0x1, START = 0x8, CIR = 0x2000;
    CHECK(step(0, 0, 0) == 0 && p.sel == 0 && mx == 0 && my == 0 && k == 1.0f);
    CHECK(step(DOWN, 0, 0) & PHD_PAD_SEL); CHECK(p.sel == 1);
    CHECK(!(step(DOWN, 0, 0) & PHD_PAD_SEL));   /* held: no repeat yet */
    for (int i = 0; i < 23; i++) step(DOWN, 0, 0);   /* +368 ms */
    CHECK(p.sel == 1);
    step(DOWN, 0, 0, 40); CHECK(p.sel == 2);   /* repeat after 400 ms */
    step(DOWN, 0, 0, 150); CHECK(p.sel == 3);  /* then every 150 ms */
    step(0, 0, 0); step(UP, 0, 0); CHECK(p.sel == 2);
    step(0, 0, 0); step(L1, 0, 0); CHECK(p.sel == 1); step(0, 0, 0); step(L1, 0, 0); CHECK(p.sel == 0);
    step(0, 0, 0); step(L1, 0, 0); CHECK(p.sel == 9);   /* wraps */
    step(0, 0, 0); step(R1, 0, 0); CHECK(p.sel == 0);
    /* stick: dead zone, then speed grows with the deflection; 1 s at full right = PHD_PAD_SPEED */
    step(0, 0.2f, 0); CHECK(mx == 0 && my == 0);
    float sum = 0; for (int i = 0; i < 100; i++) { step(0, 1.0f, 0, 10.0); sum += mx; }
    CHECK(near(sum, PHD_PAD_SPEED, 1.0f) && my == 0);
    step(0, 0, -1.0f, 100.0); CHECK(near(my, -PHD_PAD_SPEED * 0.1f, 0.5f) && near(mx, 0));
    step(0, 0.5f, 0, 1000.0); CHECK(mx > 0 && mx < PHD_PAD_SPEED * 0.25f);   /* half deflection: much slower (fine moves) */
    /* triggers */
    CHECK(step(R2, 0, 0, 1000.0) & PHD_PAD_SCALE); CHECK(near(k, std::exp(PHD_PAD_SCALE_RATE), 1e-3f));
    step(L2, 0, 0, 1000.0); CHECK(near(k, std::exp(-PHD_PAD_SCALE_RATE), 1e-3f));
    step(L2 | R2, 0, 0); CHECK(k == 1.0f);
    /* buttons fire once per press */
    step(0, 0, 0);
    CHECK(step(SQ, 0, 0) & PHD_PAD_RESET); CHECK(!(step(SQ, 0, 0) & PHD_PAD_RESET));   // WKC local (hotbar HB4): Square = reset
    step(0, 0, 0); CHECK(step(TRI, 0, 0) & PHD_PAD_HIDE);                               // Triangle = hide
    step(0, 0, 0); CHECK(!(step(SQ, 0, 0) & PHD_PAD_HIDE)); step(0, 0, 0); CHECK(!(step(TRI, 0, 0) & PHD_PAD_RESET));
    // WKC local (hotbar HB4): D-pad Left / Right choose too (Left = previous, Right = next)
    { PhdPad q2{}; q2.sel = 3; PhdPadIn z2{}; float a1, a2, a3;
      z2.buttons = 0x80; phd_pad_step(&q2, &z2, 1000, 16, 10, &a1, &a2, &a3); CHECK(q2.sel == 2);
      z2.buttons = 0; phd_pad_step(&q2, &z2, 1016, 16, 10, &a1, &a2, &a3);
      z2.buttons = 0x20; CHECK(phd_pad_step(&q2, &z2, 1032, 16, 10, &a1, &a2, &a3) & PHD_PAD_SEL); CHECK(q2.sel == 3); }
    step(0, 0, 0); CHECK(step(SEL, 0, 0) & PHD_PAD_UNDO);
    step(0, 0, 0); CHECK(step(START, 0, 0) & PHD_PAD_SAVE);
    step(0, 0, 0); CHECK(step(CIR, 0, 0) & PHD_PAD_CANCEL);
    /* nothing to select */
    PhdPad e{}; CHECK(phd_pad_step(&e, &in, 0, 16, 0, &mx, &my, &k) == 0);
    /* a selection past the end (the list got shorter) comes back in range */
    PhdPad q{}; q.sel = 42; PhdPadIn z{}; phd_pad_step(&q, &z, 0, 16, 5, &mx, &my, &k); CHECK(q.sel == 0);
}

static void test_options() {
    CHECK(phd_opt_valid(PHD_OPT_MINIMAP, 0) && phd_opt_valid(PHD_OPT_MINIMAP, 2) && !phd_opt_valid(PHD_OPT_MINIMAP, 3));
    CHECK(phd_opt_valid(PHD_OPT_LINES, 0) && phd_opt_valid(PHD_OPT_LINES, 1) && phd_opt_valid(PHD_OPT_LINES, 7) && !phd_opt_valid(PHD_OPT_LINES, 2) && !phd_opt_valid(PHD_OPT_LINES, 4));
    CHECK(phd_opt_valid(PHD_OPT_TRANSP, 10) && !phd_opt_valid(PHD_OPT_TRANSP, 11) && !phd_opt_valid(PHD_OPT_TRANSP, -1));
    CHECK(phd_opt_valid(PHD_OPT_FONT, 2) && !phd_opt_valid(PHD_OPT_FONT, 3) && !phd_opt_valid(PHD_OPT_HPMP, 2) && !phd_opt_valid(99, 0));
    CHECK(phd_opt_element(PHD_OPT_MINIMAP) == PHD_MINIMAP && phd_opt_element(PHD_OPT_NAMES) == PHD_NAMES && phd_opt_element(PHD_OPT_HPMP) == -1);
    for (int o = 0; o < PHD_OPT_COUNT; o++) CHECK(phd_opt_name_id(o) != 0);
    CHECK(phd_opt_name_id(PHD_OPT_MINIMAP) == 0x2AB6166Du);                         /* "Display: Minimap" */
    CHECK(phd_opt_value_id(PHD_OPT_MINIMAP, 1) == 0x0651BE56u && phd_opt_value_id(PHD_OPT_MINIMAP, 2) == 0xB1B19576u);
    CHECK(phd_opt_value_id(PHD_OPT_NAMES, 1) == 0x309D8C23u && phd_opt_value_id(PHD_OPT_NAMES, 0) == 0x1C5D4D16u);
    CHECK(phd_opt_value_id(PHD_OPT_LINES, 1) == 0x8EEC2AEDu && phd_opt_value_id(PHD_OPT_TRANSP, 5) == 0);
}

static void test_runtime() {
    char path[512]; std::snprintf(path, sizeof path, "%s", "pc_hud_test_layout.ini");
    std::remove(path);
    phd_init(path);   /* missing file: defaults */
    PhdLayout l; phd_get(&l); CHECK(phd_xf_is_identity(&l.e[PHD_MINIMAP]) && l.grid == 8);
    uint32_t ver = 0; PhdLayout g;
    CHECK(phd_take(&g, &ver)); CHECK(!phd_take(&g, &ver));   /* nothing newer */
    l.e[PHD_MINIMAP].dx = -500; phd_publish(&l);
    CHECK(phd_take(&g, &ver) && g.e[PHD_MINIMAP].dx == -500);
    /* measured rects: published per frame, remembered as "seen" */
    float rects[PHD_COUNT][4] = {};
    rects[PHD_QUEST][0] = 900; rects[PHD_QUEST][1] = 280; rects[PHD_QUEST][2] = 1200; rects[PHD_QUEST][3] = 330;
    phd_measured_publish(rects, 1u << PHD_QUEST, 77);
    float back[PHD_COUNT][4]; uint32_t fr = 0;
    CHECK(phd_measured(back, &fr) == (1u << PHD_QUEST) && fr == 77 && back[PHD_QUEST][2] == 1200);
    phd_get(&l); CHECK(l.has_seen[PHD_QUEST] && l.seen[PHD_QUEST][0] == 900);
    /* save writes the file; a fresh init reads the same */
    l.e[PHD_LIVELOG].hidden = 1;
    CHECK(phd_save(&l));
    PhdLayout file{}; {
        FILE* f = std::fopen(path, "rb"); CHECK(f != nullptr);
        static char buf[1 << 16]; size_t n = f ? std::fread(buf, 1, sizeof buf - 1, f) : 0; if (f) std::fclose(f); buf[n] = 0;
        CHECK(phd_parse(buf, &file)); CHECK(file.e[PHD_LIVELOG].hidden == 1 && file.e[PHD_MINIMAP].dx == -500 && file.has_seen[PHD_QUEST]);
    }
    phd_init(path); PhdLayout again; phd_get(&again);
    CHECK(again.e[PHD_LIVELOG].hidden == 1 && again.e[PHD_MINIMAP].dx == -500);
    /* a broken file keeps what was there */
    { FILE* f = std::fopen(path, "wb"); std::fputs("version=1\nminimap=garbage\n", f); std::fclose(f); }
    phd_init(path); phd_get(&again); CHECK(again.e[PHD_LIVELOG].hidden == 1);
    std::remove(path);
    /* menu scale clamps */
    phd_set_menu_scale(10); CHECK(phd_menu_scale() == PHD_MENU_SCALE_MIN);
    phd_set_menu_scale(999); CHECK(phd_menu_scale() == PHD_MENU_SCALE_MAX);
    phd_set_menu_scale(90); CHECK(phd_menu_scale() == 90);
    /* game option requests: FIFO, invalid ones dropped, shown at once when the game has published */
    PhdGame gm{}; gm.valid = 1; gm.v[PHD_OPT_MINIMAP] = 1; phd_game_publish(&gm);
    phd_game_request(PHD_OPT_MINIMAP, 0, 1); phd_game_request(PHD_OPT_LINES, 4, 0); phd_game_request(PHD_OPT_TRANSP, 6, 0);
    PhdGame now; CHECK(phd_game_get(&now) && now.v[PHD_OPT_MINIMAP] == 0);
    int o, v, s;
    CHECK(phd_game_take(&o, &v, &s) && o == PHD_OPT_MINIMAP && v == 0 && s == 1);
    CHECK(phd_game_take(&o, &v, &s) && o == PHD_OPT_TRANSP && v == 6 && s == 0);
    CHECK(!phd_game_take(&o, &v, &s));
    phd_set_editing(1); CHECK(phd_editing()); phd_set_editing(0); CHECK(!phd_editing());
    CHECK(phd_take_edit_request() == -1);
}

#include "pc_hud_arrange_test.inc"   // WKC local (hotbar HB4): the arrange maths

int main() {
    test_table();
    test_transform();
    test_editor_math();
    test_ini();
    test_undo();
    test_pad();
    test_options();
    test_runtime();
    test_arrange();   // WKC local (hotbar HB4)
    std::printf("pc_hud_test: %d checks passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
