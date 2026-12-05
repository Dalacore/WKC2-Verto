/* WKC local (hotbar P3): mouse clicks on menu rows and targets -- host only, no game or window.
 * Game-space mapping, list cells from layout nodes (families, copies, grids, hints, explicit title rows), the
 * cursor chase, double click, projection + target boxes + picking, controls.ini click options, click queue. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "pc_mouse.h"
#include "pc_input.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

static PcmNode node(uint16_t id, uint16_t inst, bool vis, float x, float y, float w, float h) {
    PcmNode n; n.id = id; n.inst = inst; n.visible = vis ? 1 : 0; n.r = PcmRect{x, y, x + w, y + h}; return n;
}
static bool near(float a, float b, float e = 0.01f) { return std::fabs(a - b) <= e; }

int main() {
    // ---- window <-> game space (the picture is stretched over the window) ----
    float gx, gy;
    assert(pcm_window_to_game(1956, 1183, 3912, 2366, &gx, &gy) && near(gx, 640) && near(gy, 360));
    assert(pcm_window_to_game(0, 0, 1920, 1080, &gx, &gy) && gx == 0 && gy == 0);
    assert(!pcm_window_to_game(10, 10, 0, 0, &gx, &gy));
    float wx, wy; pcm_game_to_window(1280, 720, 2560, 1440, &wx, &wy); assert(near(wx, 2560) && near(wy, 1440));
    assert(pcm_rect_contains(PcmRect{10, 10, 20, 20}, 10, 19.9f) && !pcm_rect_contains(PcmRect{10, 10, 20, 20}, 20, 15));
    assert(pcm_rect_empty(PcmRect{5, 5, 5, 9}));

    // ---- a vertical list of 5 rows (instances 100..104), plus noise: a party family of 8 elsewhere ----
    std::vector<PcmNode> v;
    for (int i = 0; i < 5; i++) v.push_back(node(87, 100 + i, true, 100, 200 + 40 * i, 300, 32));
    for (int i = 0; i < 8; i++) v.push_back(node(94, 100 + i, true, 900 + 40 * (i % 2), 100 + 70 * (i / 2), 36, 60));   // 2 x 4 grid
    v.push_back(node(3, 0, true, 0, 0, 1280, 720));   // background (instance 0: never a cell)
    PcmList l;
    assert(pcm_find_list(v.data(), (int)v.size(), 1, 5, 5, nullptr, 0, &l));
    assert(l.count == 5 && l.cols == 1 && l.rows == 5 && l.ids[0] == 87 && l.inst0 == 100);
    for (int i = 0; i < 5; i++) assert(l.row[i] == i && l.col[i] == 0);
    assert(pcm_cell_at(&l, 150, 205) == 0 && pcm_cell_at(&l, 150, 365) == 4 && pcm_cell_at(&l, 150, 235) == -1);   // the gap
    assert(pcm_cell_at(&l, 50, 205) == -1);
    // the 2x4 grid fits a 2-column window only
    assert(pcm_find_list(v.data(), (int)v.size(), 2, 4, 8, nullptr, 0, &l) && l.count == 8 && l.cols == 2 && l.rows == 4 && l.ids[0] == 94);
    assert(l.col[pcm_cell_at(&l, 945, 175)] == 1 && l.row[pcm_cell_at(&l, 945, 175)] == 1);
    // a hint picks one family among several
    const uint16_t hint[1] = {94};
    assert(pcm_find_list(v.data(), (int)v.size(), 2, 5, 5, hint, 1, &l) && l.ids[0] == 94);
    // hidden rows are not cells; fewer cells than the window is fine (short list)
    v[3].visible = 0; v[4].visible = 0;
    assert(pcm_find_list(v.data(), (int)v.size(), 1, 5, 3, nullptr, 0, &l) && l.count == 3 && l.rows == 3);
    v[3].visible = 1; v[4].visible = 1;

    // ---- "highlighted" and "plain" copies (language screen: node 7 shown for the selected row, 12 for the others) ----
    std::vector<PcmNode> lang;
    for (int i = 0; i < 3; i++) {
        lang.push_back(node(7, 1000 + i, i == 1, 356, 200 + 120 * i, 512, 88));
        lang.push_back(node(12, 1000 + i, i != 1, 356, 200 + 120 * i, 512, 88));
    }
    assert(pcm_find_list(lang.data(), (int)lang.size(), 1, 3, 3, nullptr, 0, &l) && l.count == 3 && l.id_count == 2);
    assert(l.row[pcm_cell_at(&l, 600, 450)] == 2 && l.row[pcm_cell_at(&l, 600, 330)] == 1);
    // two rows in one slot (overlapping copies of different instance sets) are rejected
    std::vector<PcmNode> bad = { node(5, 1, true, 0, 0, 100, 30), node(5, 2, true, 0, 5, 100, 30) };
    assert(!pcm_find_list(bad.data(), 2, 1, 4, 2, nullptr, 0, &l));

    // ---- a Yes / No dialog: the title line is a clone of the same node (instance 100); Yes / No are 110 / 111 ----
    {
        std::vector<PcmNode> yn = { node(6, 100, true, 429, 288, 422, 32), node(6, 110, true, 619, 368, 80, 32), node(6, 111, true, 624, 400, 80, 32),
                                    node(6, 112, false, 0, 0, 10, 10), node(6, 113, false, 0, 0, 10, 10) };
        assert(pcm_find_list(yn.data(), (int)yn.size(), 1, 2, 2, nullptr, 0, &l) && l.count == 2 && l.inst0 == 110);
        assert(l.row[pcm_cell_at(&l, 660, 415)] == 1 && pcm_cell_at(&l, 500, 300) == -1);
    }
    // ---- title screen: explicit rows by node id (instance 0) ----
    const uint16_t title[4 * 2] = {19, 21, 20, 22, 29, 28, 70, 69};
    std::vector<PcmNode> t = { node(19, 0, true, 500, 450, 280, 30), node(21, 0, false, 480, 445, 320, 40),
                               node(20, 0, true, 500, 500, 280, 30), node(22, 0, true, 480, 495, 320, 40),
                               node(29, 0, true, 500, 550, 280, 30), node(70, 0, false, 500, 600, 280, 30) };
    assert(pcm_list_from_ids(t.data(), (int)t.size(), title, 4, 2, &l) && l.count == 3 && l.rows == 3);
    assert(l.row[pcm_cell_at(&l, 490, 510)] == 1 && pcm_cell_at(&l, 600, 610) == -1);

    // ---- the chase: rows first, then columns; closed loop with a budget ----
    assert(pcm_chase_step(0, 0, 0, 3) == PCM_PAD_DOWN && pcm_chase_step(0, 3, 0, 1) == PCM_PAD_UP);
    assert(pcm_chase_step(0, 1, 1, 1) == PCM_PAD_RIGHT && pcm_chase_step(1, 1, 0, 1) == PCM_PAD_LEFT && pcm_chase_step(1, 1, 1, 1) == 0);
    PcmChase c{}; int done = 0;
    pcm_chase_start(&c, 0, 0, 0, 2, 1);
    int cur = 0, frames = 0, presses = 0; uint32_t last = 0;
    while (c.active && frames < 60) {   // the game moves the cursor one row two frames after each press
        static int pending = -1;
        if (pending >= 0 && --pending == 0) { cur++; pending = -1; }
        const uint32_t m = pcm_chase_frame(&c, 0, cur, &done);
        if (m == PCM_PAD_DOWN) { presses++; pending = 2; }
        if (m) last = m;
        frames++;
    }
    assert(cur == 2 && presses == 2 && last == PCM_PAD_CROSS && done && !c.active);   // a click: Cross once there
    pcm_chase_start(&c, 0, 0, 0, 3, 0);    // an unreachable row (the cursor never moves): gives up
    frames = 0; presses = 0;
    while (c.active && frames < 200) { if (pcm_chase_frame(&c, 0, 0, &done)) presses++; frames++; }
    assert(!c.active && presses == 2 * 3 + 4);
    pcm_chase_start(&c, 0, 1, 0, 1, 0); assert(pcm_chase_frame(&c, 0, 1, &done) == 0 && done);   // hover on the cursor's row

    // ---- double click ----
    PcmClickHist h{};
    assert(!pcm_double_click(&h, 1000, 10, 10, 400, 8) && pcm_double_click(&h, 1300, 12, 11, 400, 8));
    assert(!pcm_double_click(&h, 1400, 12, 11, 400, 8));          // a third press starts again
    assert(!pcm_double_click(&h, 2000, 12, 11, 400, 8));          // too late
    assert(!pcm_double_click(&h, 2100, 40, 11, 400, 8));          // too far

    // ---- projection (row-vector, clip = [x y z 1] * M): a simple perspective looking down -z ----
    const float n_ = 1.0f, f_ = 1000.0f, a = 1.0f / std::tan(0.5f * 0.8f), asp = 16.0f / 9.0f;
    const float M[16] = { a / asp, 0, 0, 0,   0, a, 0, 0,   0, 0, (f_ + n_) / (n_ - f_), -1,   0, 0, 2 * f_ * n_ / (n_ - f_), 0 };
    float sx, sy, w;
    const float centre[3] = {0, 0, -10};
    assert(pcm_project(M, centre, &sx, &sy, &w) && near(sx, 640) && near(sy, 360) && near(w, 10));
    const float right[3] = {10 / (a / asp), 0, -10};   // ndc.x = 1
    assert(pcm_project(M, right, &sx, &sy, &w) && near(sx, 1280, 0.05f));
    const float up[3] = {0, 10 / a, -10};               // ndc.y = 1 -> top of the screen
    assert(pcm_project(M, up, &sx, &sy, &w) && near(sy, 0, 0.05f));
    const float behind[3] = {0, 0, 10};
    assert(!pcm_project(M, behind, &sx, &sy, &w));
    PcmRect box;
    const float feet[3] = {0, 0, -40};
    assert(pcm_target_box(M, feet, 18.0f, 1, 16, 360, &box));
    assert(near(box.y1, 360) && box.y0 < 360 - 100 && near(box.x1 - box.x0, 0.5f * (box.y1 - box.y0)));   // standing on the point
    const float far_[3] = {0, 0, -4000};
    assert(pcm_target_box(M, far_, 18.0f, 1, 16, 360, &box) && near(box.y1 - box.y0, 16));   // never smaller than 16 px
    assert(pcm_target_box(M, feet, 8.0f, 0, 16, 360, &box) && box.y0 < 360 && box.y1 > 360);   // a body part: centred
    // picking: the nearest box under the cursor wins
    PcmTarget tg[3] = { {PcmRect{100, 100, 200, 300}, 50.0f, 1}, {PcmRect{150, 150, 250, 350}, 20.0f, 2}, {PcmRect{600, 0, 700, 100}, 5.0f, 3} };
    assert(pcm_pick_target(tg, 3, 160, 200) == 1 && pcm_pick_target(tg, 3, 120, 120) == 0 && pcm_pick_target(tg, 3, 400, 400) == -1);

    // ---- controls.ini click options (only non-defaults are written, so P1/P2 files read the same) ----
    PciConfig cfg; pci_defaults(&cfg);
    assert(cfg.click_menus == 1 && cfg.click_target == 1 && cfg.dblclick_engage == 0 && cfg.game_cursor == 0);
    char text[4096]; int len = pci_serialize(&cfg, text, sizeof text);
    assert(len > 0 && !std::strstr(text, "click_") && !std::strstr(text, "game_cursor"));
    cfg.click_menus = 0; cfg.dblclick_engage = 1; cfg.game_cursor = 1;
    len = pci_serialize(&cfg, text, sizeof text);
    assert(std::strstr(text, "click_menus=0") && std::strstr(text, "dblclick_engage=1") && std::strstr(text, "game_cursor=1"));
    PciConfig back; assert(pci_parse(text, (unsigned)len, &back) && back.click_menus == 0 && back.click_target == 1 &&
                           back.dblclick_engage == 1 && back.game_cursor == 1);
    const char* badv = "version=1\nclick_target=2\n"; assert(!pci_parse(badv, (unsigned)std::strlen(badv), &back));

    // ---- runtime: cursor in game space and the click queue (no menu: a WORLD click) ----
    pc_input_mouse_position(960, 540, 1920, 1080);
    unsigned seq = 0;
    assert(pc_input_mouse_game(&gx, &gy, &seq) && near(gx, 640) && near(gy, 360));
    pc_input_mouse_button(PCI_VK_LBUTTON, 1); pc_input_mouse_button(PCI_VK_LBUTTON, 0);
    PciClick ck;
    assert(!pc_input_click_take(PCI_CLICK_MENU, &ck));
    assert(pc_input_click_take(PCI_CLICK_WORLD, &ck) && near(ck.gx, 640) && near(ck.gy, 360) && !ck.dbl);
    pc_input_mouse_position(300, 200, 1920, 1080);   // elsewhere: not a double click of the first one
    pc_input_mouse_button(PCI_VK_LBUTTON, 1); pc_input_mouse_button(PCI_VK_LBUTTON, 0);
    pc_input_mouse_button(PCI_VK_LBUTTON, 1); pc_input_mouse_button(PCI_VK_LBUTTON, 0);
    assert(pc_input_click_take(PCI_CLICK_WORLD, &ck) && !ck.dbl && pc_input_click_take(PCI_CLICK_WORLD, &ck) && ck.dbl);
    // a menu owns the pad and no rows are known: left click = Cross at once (P1), nothing queued
    pc_input_set_menu(1);
    pc_input_mouse_button(PCI_VK_LBUTTON, 1); pc_input_mouse_button(PCI_VK_LBUTTON, 0);
    assert(!pc_input_click_take(PCI_CLICK_MENU, &ck) && pc_input_synthetic_take() == 0x4000u);
    // ... with rows known the press is a MENU click for the hook
    pc_input_menu_rows(1);
    pc_input_mouse_button(PCI_VK_LBUTTON, 1); pc_input_mouse_button(PCI_VK_LBUTTON, 0);
    assert(pc_input_click_take(PCI_CLICK_MENU, &ck) && pc_input_synthetic_take() == 0);
    // the wheel over a settings row's value side = Left / Right (up = Right), elsewhere Up / Down
    pc_input_mouse_position(960, 540, 1920, 1080);   // game 640,360
    const float zone[4] = {600, 340, 800, 380};
    pc_input_menu_value_zone(zone);
    pc_input_mouse_wheel(1); assert(pc_input_synthetic_take() == 0x0020u);
    pc_input_mouse_wheel(-1); assert(pc_input_synthetic_take() == 0x0080u);
    pc_input_mouse_position(100, 540, 1920, 1080);
    pc_input_mouse_wheel(1); assert(pc_input_synthetic_take() == 0x0010u);
    pc_input_set_menu(0);
    // whole rows beat a narrow column (icons / numbers) with the same rows; a grid of the same cells in a
    // 2-column window counts its rows (Edit Commands: 10 skill rows, a 2 x 10 cursor block)
    {
        std::vector<PcmNode> e;
        for (int i = 0; i < 10; i++) {
            e.push_back(node(70, 500 + i, true, 122, 294 + 32 * i, 575, 32));              // whole row
            e.push_back(node(239, 500 + 2 * i, true, 516, 294 + 32 * i, 85, 32));         // attribute 1
            if (i >= 6) e.push_back(node(239, 501 + 2 * i, true, 604, 294 + 32 * i, 85, 32));   // attribute 2
        }
        assert(pcm_find_list(e.data(), (int)e.size(), 2, 10, 20, nullptr, 0, &l) && l.ids[0] == 70 && l.count == 10 && l.cols == 1);
    }
    float box4[4] = {1, 2, 3, 4}; int kind = 0, current = 0;
    pc_input_target_hover(box4, 2, 1);
    assert(pc_input_target_hover_get(box4, &kind, &current) && kind == 2 && current == 1 && box4[3] == 4);
    std::printf("pc_mouse_test: all passed\n");
    return 0;
}
