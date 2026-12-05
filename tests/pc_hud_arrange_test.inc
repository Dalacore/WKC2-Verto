// WKC local (hotbar HB4): host-only tests for the ARRANGE maths (libs/input/pc_hud.c): handle hit test (corners, edges,
// inside, the nearest corner on a small box), the pinned point of every handle, move snapping (other parts' edges, the
// screen's centre line, the threshold, the grid, none = Alt), resizing by every kind of handle (corner keeps the aspect,
// free, edges keep the aspect about the other axis' middle, free edges, limits, a pointer past the pin), the dragged side
// snapping (the closer axis wins with the aspect kept, per axis when free, dropped past a limit), whole-percent sizes
// with the snapped side kept exact and the opposite corner pinned over a whole drag, the size steps, keep-on-screen,
// fitting an element's transform exactly, and undo / redo.
static bool nr(const float* a, float x0, float y0, float x1, float y1, float eps = 0.02f) {
    const bool ok = near(a[0], x0, eps) && near(a[1], y0, eps) && near(a[2], x1, eps) && near(a[3], y1, eps);
    if (!ok) std::printf("  got %.3f %.3f %.3f %.3f want %.3f %.3f %.3f %.3f\n", a[0], a[1], a[2], a[3], x0, y0, x1, y1);
    return ok;
}
static void test_arrange() {
    // ---- handles
    const float r[4] = {100, 100, 300, 200};
    CHECK(phd_hit_handles(r, 100, 100, 12, 9) == PHD_H_TL);
    CHECK(phd_hit_handles(r, 300, 100, 12, 9) == PHD_H_TR);
    CHECK(phd_hit_handles(r, 300, 200, 12, 9) == PHD_H_BR);
    CHECK(phd_hit_handles(r, 100, 200, 12, 9) == PHD_H_BL);
    CHECK(phd_hit_handles(r, 90, 91, 12, 9) == PHD_H_TL);          // just outside the box: still the corner
    CHECK(phd_hit_handles(r, 200, 100, 12, 9) == PHD_H_T);
    CHECK(phd_hit_handles(r, 200, 207, 12, 9) == PHD_H_B);
    CHECK(phd_hit_handles(r, 95, 150, 12, 9) == PHD_H_L);
    CHECK(phd_hit_handles(r, 305, 150, 12, 9) == PHD_H_R);
    CHECK(phd_hit_handles(r, 200, 150, 12, 9) == PHD_H_MOVE);      // anywhere inside = move
    CHECK(phd_hit_handles(r, 200, 120, 12, 9) == PHD_H_MOVE);
    CHECK(phd_hit_handles(r, 50, 50, 12, 9) == PHD_H_NONE);
    CHECK(phd_hit_handles(r, 200, 215, 12, 9) == PHD_H_NONE);      // below the bottom edge's zone
    const float sm[4] = {0, 0, 20, 20};
    CHECK(phd_hit_handles(sm, 18, 18, 12, 9) == PHD_H_BR);         // small box: the nearest corner
    CHECK(phd_hit_handles(sm, 2, 17, 12, 9) == PHD_H_BL);
    float px, py;
    phd_resize_pin(r, PHD_H_TL, &px, &py); CHECK(px == 300 && py == 200);
    phd_resize_pin(r, PHD_H_BR, &px, &py); CHECK(px == 100 && py == 100);
    phd_resize_pin(r, PHD_H_TR, &px, &py); CHECK(px == 100 && py == 200);
    phd_resize_pin(r, PHD_H_BL, &px, &py); CHECK(px == 300 && py == 100);
    phd_resize_pin(r, PHD_H_T, &px, &py); CHECK(px == 200 && py == 200);
    phd_resize_pin(r, PHD_H_B, &px, &py); CHECK(px == 200 && py == 100);
    phd_resize_pin(r, PHD_H_L, &px, &py); CHECK(px == 300 && py == 150);
    phd_resize_pin(r, PHD_H_R, &px, &py); CHECK(px == 100 && py == 150);

    // ---- move snapping
    static PhdLines L; phd_lines_screen(&L, PHD_W, PHD_H);
    CHECK(L.nx == 3 && L.ny == 3 && L.x[1] == 640 && L.y[1] == 360);
    const float other[4] = {600, 300, 700, 400};
    phd_lines_add_rect(&L, other);
    CHECK(L.nx == 6 && L.x[3] == 600 && L.x[4] == 650 && L.x[5] == 700 && L.y[4] == 350);
    const float b0[4] = {100, 100, 200, 150};
    float ox, oy; PhdGuide g;
    phd_snap_move(b0, 395, 0, &L, PHD_SNAP_PX, 0, &ox, &oy, &g);   // right edge 595 -> the other part's left 600
    CHECK(near(ox, 400) && oy == 0 && g.vx && g.x == 600 && !g.hy);
    phd_snap_move(b0, 380, 0, &L, PHD_SNAP_PX, 0, &ox, &oy, &g);   // 20 px away: no snap
    CHECK(ox == 380 && !g.vx);
    const float c0[4] = {0, 0, 100, 50};
    phd_snap_move(c0, 587, 0, &L, PHD_SNAP_PX, 0, &ox, &oy, &g);   // centre 637 -> the screen's middle 640
    CHECK(near(ox, 590) && g.vx && g.x == 640);
    phd_snap_move(c0, 1176, 666, &L, PHD_SNAP_PX, 0, &ox, &oy, &g); // right 1276 -> 1280, bottom 716 -> 720
    CHECK(near(ox, 1180) && near(oy, 670) && g.vx && g.hy && g.x == 1280 && g.y == 720);
    phd_snap_move(c0, 13, 3, nullptr, 0, 8, &ox, &oy, &g);         // grid only
    CHECK(near(ox, 16) && near(oy, 0) && !g.vx && !g.hy);
    phd_snap_move(c0, 13.4f, 3.2f, nullptr, 0, 0, &ox, &oy, &g);   // Alt: exactly where the pointer is
    CHECK(ox == 13.4f && oy == 3.2f && !g.vx && !g.hy);
    phd_snap_move(b0, 395, 3, &L, PHD_SNAP_PX, 8, &ox, &oy, &g);   // a line wins on x, the grid still on y
    CHECK(near(ox, 400) && near(oy, 4) && g.vx && !g.hy);

    // ---- resize
    float out[4], kx, ky;
    phd_resize_rect(r, PHD_H_BR, 500, 300, 0, 0.25f, 4.0f, nullptr, 0, out, &kx, &ky, &g);
    CHECK(nr(out, 100, 100, 500, 300) && near(kx, 2) && near(ky, 2));
    phd_resize_rect(r, PHD_H_BR, 500, 150, 0, 0.25f, 4.0f, nullptr, 0, out, &kx, &ky, &g);   // projected on the diagonal
    CHECK(nr(out, 100, 100, 440, 270) && near(kx, 1.7f) && kx == ky);
    phd_resize_rect(r, PHD_H_TL, 0, 50, 0, 0.25f, 4.0f, nullptr, 0, out, &kx, &ky, &g);      // the opposite corner stays
    CHECK(nr(out, 0, 50, 300, 200));
    phd_resize_rect(r, PHD_H_TR, 400, 50, 0, 0.25f, 4.0f, nullptr, 0, out, &kx, &ky, &g);
    CHECK(nr(out, 100, 50, 400, 200));
    phd_resize_rect(r, PHD_H_BR, 400, 400, 1, 0.25f, 4.0f, nullptr, 0, out, &kx, &ky, &g);   // free
    CHECK(nr(out, 100, 100, 400, 400) && near(kx, 1.5f) && near(ky, 3.0f));
    phd_resize_rect(r, PHD_H_R, 500, 999, 0, 0.25f, 4.0f, nullptr, 0, out, &kx, &ky, &g);    // edge, aspect kept about the middle
    CHECK(nr(out, 100, 50, 500, 250));
    phd_resize_rect(r, PHD_H_R, 500, 999, 1, 0.25f, 4.0f, nullptr, 0, out, &kx, &ky, &g);    // edge, free: one axis
    CHECK(nr(out, 100, 100, 500, 200) && near(ky, 1));
    phd_resize_rect(r, PHD_H_T, -5, 0, 0, 0.25f, 4.0f, nullptr, 0, out, &kx, &ky, &g);
    CHECK(nr(out, 0, 0, 400, 200));
    phd_resize_rect(r, PHD_H_L, 250, 0, 1, 0.25f, 4.0f, nullptr, 0, out, &kx, &ky, &g);
    CHECK(nr(out, 250, 100, 300, 200));
    phd_resize_rect(r, PHD_H_B, 0, 150, 1, 0.25f, 4.0f, nullptr, 0, out, &kx, &ky, &g);
    CHECK(nr(out, 100, 100, 300, 150));
    phd_resize_rect(r, PHD_H_BR, 900, 500, 0, 0.5f, 1.5f, nullptr, 0, out, &kx, &ky, &g);    // limit
    CHECK(nr(out, 100, 100, 400, 250) && near(kx, 1.5f));
    phd_resize_rect(r, PHD_H_BR, 0, 0, 0, 0.25f, 4.0f, nullptr, 0, out, &kx, &ky, &g);       // past the pin: the smallest
    CHECK(nr(out, 100, 100, 150, 125) && near(kx, 0.25f));
    phd_resize_rect(r, PHD_H_BR, 0, 0, 0, 1.5f, 0.5f, nullptr, 0, out, &kx, &ky, &g);        // limits given the wrong way round
    CHECK(near(kx, 0.5f));
    // snapping the dragged side
    phd_lines_screen(&L, PHD_W, PHD_H);
    phd_resize_rect(r, PHD_H_BR, 1276, 688, 0, 0.25f, 10.0f, &L, PHD_SNAP_PX, out, &kx, &ky, &g);   // x1 1276 -> 1280
    CHECK(nr(out, 100, 100, 1280, 690) && g.vx && g.x == 1280 && !g.hy && near(kx, 5.9f));
    static PhdLines M; M.nx = 1; M.ny = 1; M.x[0] = 705; M.y[0] = 400;
    phd_resize_rect(r, PHD_H_BR, 698, 399, 0, 0.25f, 10.0f, &M, PHD_SNAP_PX, out, &kx, &ky, &g);    // y is closer: it wins
    CHECK(nr(out, 100, 100, 700, 400) && g.hy && !g.vx && near(kx, 3));
    phd_resize_rect(r, PHD_H_BR, 698, 399, 0, 0.25f, 2.9f, &M, PHD_SNAP_PX, out, &kx, &ky, &g);     // past the limit: no snap
    CHECK(near(kx, 2.9f) && !g.hy && !g.vx);
    phd_resize_rect(r, PHD_H_BR, 699, 398, 1, 0.25f, 10.0f, &M, PHD_SNAP_PX, out, &kx, &ky, &g);    // free: each axis
    CHECK(nr(out, 100, 100, 705, 400) && g.vx && g.hy);
    phd_resize_rect(r, PHD_H_BR, 698, 399, 0, 0.25f, 10.0f, nullptr, PHD_SNAP_PX, out, &kx, &ky, &g); // Alt: no lines
    CHECK(near(kx, 2.99f, 1e-3f) && !g.hy && !g.vx);

    // ---- whole percents
    phd_resize_rect(r, PHD_H_BR, 346.8f, 223.4f, 0, 0.5f, 2.0f, nullptr, 0, out, &kx, &ky, &g);
    int pct = phd_resize_pct(r, PHD_H_BR, 100, kx, 50, 200, &g, out);
    CHECK(pct == 123 && nr(out, 100, 100, 346, 223));
    CHECK(phd_resize_pct(r, PHD_H_BR, 100, 3.0f, 50, 200, nullptr, out) == 200 && nr(out, 100, 100, 500, 300));
    CHECK(phd_resize_pct(r, PHD_H_BR, 100, 0.1f, 50, 200, nullptr, out) == 50 && nr(out, 100, 100, 200, 150));
    CHECK(phd_resize_pct(r, PHD_H_BR, 0, 1.2f, 50, 200, nullptr, out) == 120);   // a zero start size counts as 100
    { PhdGuide gx{}; gx.vx = 1; gx.x = 350;   // the snapped right side stays exactly on its line
      CHECK(phd_resize_pct(r, PHD_H_BR, 100, 1.234f, 50, 200, &gx, out) == 123 && nr(out, 104, 100, 350, 223)); }
    { PhdGuide gx{}; gx.vx = 1; gx.x = -18;   // top-left handle: the left side on its line
      CHECK(phd_resize_pct(r, PHD_H_TL, 100, 1.6f, 50, 200, &gx, out) == 160 && nr(out, -18, 40, 302, 200)); }
    { PhdGuide gy{}; gy.hy = 1; gy.y = 230;   // a guide on an axis the handle does not move is ignored
      CHECK(phd_resize_pct(r, PHD_H_R, 100, 1.5f, 50, 200, &gy, out) == 150 && nr(out, 100, 75, 400, 225)); }
    // a whole drag of the bottom-right corner (60 pointer positions): the top-left never moves, sizes are whole percents
    { const float b1[4] = {320, 500, 960, 554};   // a 12x1 bar at 100 %
      bool pinned = true, whole = true; int last = 0;
      for (int i = 0; i <= 60; i++) {
          const float mx = 960 + (i - 30) * 9.7f, my = 554 + (i - 30) * 1.3f;
          float o[4], ax, ay; PhdGuide gg;
          phd_resize_rect(b1, PHD_H_BR, mx, my, 0, 0.5f, 2.0f, nullptr, 0, o, &ax, &ay, &gg);
          float q[4]; last = phd_resize_pct(b1, PHD_H_BR, 100, ax, 50, 200, &gg, q);
          if (q[0] != 320 || q[1] != 500) pinned = false;
          if (!near((q[2] - q[0]) / 640.0f * 100.0f, (float)last, 0.01f)) whole = false;
      }
      CHECK(pinned && whole && last > 100 && last <= 200); }
    CHECK(phd_step_pct(100, 1.05f, 50, 200) == 105);
    CHECK(phd_step_pct(100, 1.01f, 50, 200) == 101);
    CHECK(phd_step_pct(100, 1.001f, 50, 200) == 101);        // at least one percent
    CHECK(phd_step_pct(100, 1.0f / 1.001f, 50, 200) == 99);
    CHECK(phd_step_pct(198, 1.05f, 50, 200) == 200);         // limits
    CHECK(phd_step_pct(50, 0.5f, 50, 200) == 50);
    CHECK(phd_step_pct(150, 1.0f, 50, 200) == 150);

    // ---- never lost
    float dx, dy;
    { const float a[4] = {-50, 10, 50, 60}; phd_keep_on_screen(a, PHD_W, PHD_H, &dx, &dy); CHECK(dx == 50 && dy == 0); }
    { const float a[4] = {1250, 700, 1350, 760}; phd_keep_on_screen(a, PHD_W, PHD_H, &dx, &dy); CHECK(dx == -70 && dy == -40); }
    { const float a[4] = {-10, -10, 1300, 800}; phd_keep_on_screen(a, PHD_W, PHD_H, &dx, &dy); CHECK(dx == 10 && dy == 10); }   // bigger: top-left at 0
    { const float a[4] = {0, 0, 1280, 720}; phd_keep_on_screen(a, PHD_W, PHD_H, &dx, &dy); CHECK(dx == 0 && dy == 0); }
    { const float a[4] = {5000, -9000, 5100, -8950}; phd_keep_on_screen(a, PHD_W, PHD_H, &dx, &dy);   // far away (a bad file)
      CHECK(a[0] + dx >= 0 && a[2] + dx <= PHD_W && a[1] + dy >= 0 && a[3] + dy <= PHD_H); }
    // a move far past the edge, then kept on screen: fully inside, touching the edge
    { phd_lines_screen(&L, PHD_W, PHD_H);
      phd_snap_move(b0, 5000, 0, &L, PHD_SNAP_PX, 0, &ox, &oy, &g);
      float a[4] = {b0[0] + ox, b0[1] + oy, b0[2] + ox, b0[3] + oy}; phd_keep_on_screen(a, PHD_W, PHD_H, &dx, &dy);
      CHECK(near(a[2] + dx, PHD_W) && near(a[0] + dx, PHD_W - 100)); }

    // ---- an element's transform fitted exactly
    const float nat[4] = {100, 100, 200, 150};
    PhdXform x; phd_xf_identity(&x);
    { const float want[4] = {300, 300, 500, 400}; phd_xf_fit(&x, nat, want, 0); float sh[4]; phd_apply_rect(&x, nat, sh); CHECK(nr(sh, 300, 300, 500, 400) && near(x.sx, 2) && x.sx == x.sy); }
    { const float want[4] = {300, 300, 400, 500}; phd_xf_fit(&x, nat, want, 1); float sh[4]; phd_apply_rect(&x, nat, sh); CHECK(nr(sh, 300, 300, 400, 500) && near(x.sx, 1) && near(x.sy, 4)); }
    { const float want[4] = {10, 10, 11, 11}; phd_xf_fit(&x, nat, want, 0); CHECK(near(x.sx, PHD_SCALE_MIN)); float sh[4]; phd_apply_rect(&x, nat, sh); CHECK(near(sh[0], 10) && near(sh[1], 10)); }
    { PhdXform y; phd_xf_identity(&y); y.sx = y.sy = 1.5f; y.dx = 40; y.dy = -20;   // an edited element (default anchor): still exact
      const float want[4] = {500, 200, 650, 275}; phd_xf_fit(&y, nat, want, 0); float sh[4]; phd_apply_rect(&y, nat, sh); CHECK(nr(sh, 500, 200, 650, 275)); }

    // ---- undo / redo
    static PhdHistory h; phd_hist_clear(&h);
    static PhdSnap s1, s2, cur, o;
    phd_defaults(&s1.lay); s1.lay.e[0].dx = 1; phd_defaults(&s2.lay); s2.lay.e[0].dx = 2; phd_defaults(&cur.lay); cur.lay.e[0].dx = 3;
    CHECK(!phd_hist_undo(&h, &cur, &o) && !phd_hist_redo(&h, &cur, &o));
    phd_hist_push(&h, &s1); phd_hist_push(&h, &s2);
    CHECK(phd_hist_undo(&h, &cur, &o) && o.lay.e[0].dx == 2 && h.redo.n == 1);
    cur = o; CHECK(phd_hist_undo(&h, &cur, &o) && o.lay.e[0].dx == 1 && h.redo.n == 2 && h.undo.n == 0);
    cur = o; CHECK(!phd_hist_undo(&h, &cur, &o));
    CHECK(phd_hist_redo(&h, &cur, &o) && o.lay.e[0].dx == 2);
    cur = o; CHECK(phd_hist_redo(&h, &cur, &o) && o.lay.e[0].dx == 3);   // back to the newest
    cur = o; CHECK(!phd_hist_redo(&h, &cur, &o) && h.undo.n == 2);
    CHECK(phd_hist_undo(&h, &cur, &o) && o.lay.e[0].dx == 2);
    phd_hist_push(&h, &o);                                          // a new change after an undo clears the redo list
    CHECK(h.redo.n == 0 && h.undo.n == 2);
    CHECK(phd_hist_drop_last(&h) && h.undo.n == 1);
    phd_hist_clear(&h); CHECK(!phd_hist_drop_last(&h));
}
