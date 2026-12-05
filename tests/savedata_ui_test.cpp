// WKC local (save fix): the PS3 system's save screens -- dialog model, focus, sort, dates, the guest / overlay hand-off
// (SDK libs/system/savedata_ui.c).
#include "savedata_ui.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

static int g_checks = 0, g_fail = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fail++; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static SdUiItem item(const char* dir, const char* sub, long long mt, int is_new = 0)
{
    SdUiItem it; std::memset(&it, 0, sizeof it);
    std::snprintf(it.dir, sizeof it.dir, "%s", dir);
    std::snprintf(it.subtitle, sizeof it.subtitle, "%s", sub);
    std::snprintf(it.title, sizeof it.title, "%s", is_new ? SDUI_TXT_NEW_DATA : "White Knight Chronicles II");
    std::snprintf(it.detail, sizeof it.detail, "Hero Lv. 15\nPlay Time: 17:17");
    it.mtime = mt; it.is_new = is_new;
    return it;
}

static SdDialog D;   /* big: not on the stack */

static void test_save_list()
{
    SdUiItem its[3] = {item("BLUS30784_00002", "", 0, 1), item("BLUS30784_00001", "01 Balandor", 200), item("BLUS30784_00003", "02 Greydall", 100)};
    sdd_open(&D, SDUI_OP_SAVE, its, 3, 0, 1);
    CHECK(D.screen == SDUI_SCR_LIST); CHECK(D.cursor == 0); CHECK(D.n == 3); CHECK(D.result == SDUI_R_NONE);
    /* the new row: Save this data? */
    sdd_input(&D, SDUI_IN_OK);
    CHECK(D.screen == SDUI_SCR_CONFIRM); CHECK(D.confirm == SDUI_CONFIRM_SAVE_NEW); CHECK(D.yes == 1);
    sdd_input(&D, SDUI_IN_BACK);
    CHECK(D.screen == SDUI_SCR_LIST); CHECK(D.result == SDUI_R_NONE);
    /* an existing row: overwrite? No -> back to the list */
    sdd_input(&D, SDUI_IN_DOWN); CHECK(D.cursor == 1);
    sdd_input(&D, SDUI_IN_OK);
    CHECK(D.screen == SDUI_SCR_CONFIRM); CHECK(D.confirm == SDUI_CONFIRM_OVERWRITE); CHECK(D.yes == 1);
    sdd_input(&D, SDUI_IN_RIGHT); CHECK(D.yes == 0);
    sdd_input(&D, SDUI_IN_LEFT); CHECK(D.yes == 1);
    sdd_input(&D, SDUI_IN_DOWN); CHECK(D.yes == 0);
    sdd_input(&D, SDUI_IN_OK);
    CHECK(D.screen == SDUI_SCR_LIST); CHECK(D.result == SDUI_R_NONE); CHECK(D.cursor == 1);
    /* Yes -> picked */
    sdd_input(&D, SDUI_IN_OK); sdd_input(&D, SDUI_IN_OK);
    CHECK(D.result == SDUI_R_PICK); CHECK(D.result_index == 1);
    /* nothing more until the guest took it */
    sdd_input(&D, SDUI_IN_BACK); CHECK(D.result == SDUI_R_PICK);
    D.result = SDUI_R_NONE;
    /* bottom / top limits (no wrap) */
    sdd_open(&D, SDUI_OP_SAVE, its, 3, 2, 1);
    CHECK(D.cursor == 2); sdd_input(&D, SDUI_IN_DOWN); CHECK(D.cursor == 2);
    sdd_input(&D, SDUI_IN_HOME); CHECK(D.cursor == 0); sdd_input(&D, SDUI_IN_UP); CHECK(D.cursor == 0);
    sdd_input(&D, SDUI_IN_END); CHECK(D.cursor == 2);
    /* Back = cancel */
    sdd_input(&D, SDUI_IN_BACK); CHECK(D.result == SDUI_R_CANCEL);
}

static void test_delete_and_mouse()
{
    SdUiItem its[3] = {item("BLUS30784_00002", "", 0, 1), item("BLUS30784_00001", "a", 200), item("BLUS30784_00003", "b", 100)};
    sdd_open(&D, SDUI_OP_SAVE, its, 3, 0, 1);
    sdd_input(&D, SDUI_IN_OPTION); CHECK(D.screen == SDUI_SCR_LIST);   /* not on the new row */
    sdd_input(&D, SDUI_IN_DOWN); sdd_input(&D, SDUI_IN_OPTION);
    CHECK(D.screen == SDUI_SCR_CONFIRM); CHECK(D.confirm == SDUI_CONFIRM_DELETE);
    sdd_input(&D, SDUI_IN_OK); CHECK(D.result == SDUI_R_DELETE); CHECK(D.result_index == 1);
    D.result = SDUI_R_NONE;
    sdd_remove(&D, 1);
    CHECK(D.n == 2); CHECK(D.screen == SDUI_SCR_LIST); CHECK(!std::strcmp(D.items[1].dir, "BLUS30784_00003")); CHECK(D.cursor == 1);
    /* no delete without allow_delete */
    sdd_open(&D, SDUI_OP_SAVE, its, 3, 1, 0);
    sdd_input(&D, SDUI_IN_OPTION); CHECK(D.screen == SDUI_SCR_LIST);
    /* mouse: hover moves, click chooses */
    sdd_open(&D, SDUI_OP_SAVE, its, 3, 0, 1);
    sdd_hover(&D, 2); CHECK(D.cursor == 2); CHECK(D.screen == SDUI_SCR_LIST);
    sdd_click(&D, 1); CHECK(D.cursor == 1); CHECK(D.screen == SDUI_SCR_CONFIRM); CHECK(D.confirm == SDUI_CONFIRM_OVERWRITE);
    sdd_hover(&D, 0); CHECK(D.cursor == 1);   /* no hover under a question */
    sdd_choose(&D, 0); CHECK(D.screen == SDUI_SCR_LIST); CHECK(D.result == SDUI_R_NONE);
    sdd_click(&D, 1); sdd_choose(&D, 1); CHECK(D.result == SDUI_R_PICK); CHECK(D.result_index == 1);
    sdd_click(&D, 99); CHECK(D.result == SDUI_R_PICK);
}

static void test_load_and_messages()
{
    SdUiItem its[2] = {item("BLUS30784_00001", "a", 200), item("BLUS30784_00002", "b", 300)};
    sdd_open(&D, SDUI_OP_LOAD, its, 2, 1, 1);
    CHECK(D.cursor == 1);
    sdd_input(&D, SDUI_IN_OK); CHECK(D.result == SDUI_R_PICK); CHECK(D.result_index == 1); CHECK(D.screen == SDUI_SCR_LIST);
    D.result = SDUI_R_NONE;
    /* delete both: "There is no saved data." */
    sdd_input(&D, SDUI_IN_OPTION); sdd_input(&D, SDUI_IN_OK); CHECK(D.result == SDUI_R_DELETE); D.result = SDUI_R_NONE; sdd_remove(&D, 1);
    CHECK(D.n == 1); CHECK(D.cursor == 0); CHECK(D.screen == SDUI_SCR_LIST);
    sdd_input(&D, SDUI_IN_OPTION); sdd_input(&D, SDUI_IN_OK); D.result = SDUI_R_NONE; sdd_remove(&D, 0);
    CHECK(D.n == 0); CHECK(D.screen == SDUI_SCR_MESSAGE); CHECK(!std::strcmp(D.message, SDUI_TXT_NO_DATA));
    sdd_input(&D, SDUI_IN_DOWN); CHECK(D.result == SDUI_R_NONE);
    sdd_input(&D, SDUI_IN_OK); CHECK(D.result == SDUI_R_ACK);
    /* an empty load list opens on the message */
    sdd_open(&D, SDUI_OP_LOAD, its, 0, 0, 1);
    CHECK(D.screen == SDUI_SCR_MESSAGE);
    /* the delete list: OK asks */
    sdd_open(&D, SDUI_OP_DELETE, its, 2, 0, 1);
    sdd_input(&D, SDUI_IN_OK); CHECK(D.screen == SDUI_SCR_CONFIRM); CHECK(D.confirm == SDUI_CONFIRM_DELETE);
    sdd_input(&D, SDUI_IN_BACK); CHECK(D.screen == SDUI_SCR_LIST);
    /* progress ignores input; message + OK */
    sdd_progress(&D, SDUI_TXT_SAVING); CHECK(D.screen == SDUI_SCR_PROGRESS);
    sdd_input(&D, SDUI_IN_OK); sdd_input(&D, SDUI_IN_BACK); CHECK(D.result == SDUI_R_NONE);
    sdd_message(&D, SDUI_TXT_ERR_FAILURE); sdd_choose(&D, 1); CHECK(D.result == SDUI_R_ACK);
}

static void test_paging()
{
    static SdUiItem its[10];
    for (int i = 0; i < 10; i++) { char d[32]; std::snprintf(d, sizeof d, "BLUS30784_%05d", i + 1); its[i] = item(d, "x", 100 + i); }
    sdd_open(&D, SDUI_OP_LOAD, its, 10, 0, 1);
    const int R = sdd_visible_rows();
    CHECK(R == 4); CHECK(D.top == 0);
    for (int i = 0; i < 5; i++) sdd_input(&D, SDUI_IN_DOWN);
    CHECK(D.cursor == 5); CHECK(D.top == 2);
    sdd_input(&D, SDUI_IN_END); CHECK(D.cursor == 9); CHECK(D.top == 6);
    sdd_input(&D, SDUI_IN_PAGE_UP); CHECK(D.cursor == 5); CHECK(D.top == 5);
    sdd_input(&D, SDUI_IN_PAGE_UP); sdd_input(&D, SDUI_IN_PAGE_UP); CHECK(D.cursor == 0); CHECK(D.top == 0);
    sdd_input(&D, SDUI_IN_PAGE_DOWN); CHECK(D.cursor == 4); CHECK(D.top == 1);
    sdd_open(&D, SDUI_OP_LOAD, its, 10, 8, 1); CHECK(D.top == 5); CHECK(D.cursor == 8);
    sdd_open(&D, SDUI_OP_LOAD, its, 10, 99, 1); CHECK(D.cursor == 9);
    /* more than the list can hold */
    static SdUiItem many[SDUI_MAX_ITEMS + 5];
    for (int i = 0; i < SDUI_MAX_ITEMS + 5; i++) many[i] = its[i % 10];
    sdd_open(&D, SDUI_OP_LOAD, many, SDUI_MAX_ITEMS + 5, 0, 1); CHECK(D.n == SDUI_MAX_ITEMS);
    /* serial bumps on every visible change, not on a no-op */
    sdd_open(&D, SDUI_OP_LOAD, its, 10, 0, 1);
    unsigned s0 = D.serial; sdd_input(&D, SDUI_IN_UP); CHECK(D.serial == s0);
    sdd_input(&D, SDUI_IN_DOWN); CHECK(D.serial != s0);
}

static void test_helpers()
{
    SdUiItem its[4] = {item("BLUS30784_00009", "", 0, 1), item("BLUS30784_00001", "a", 200), item("BLUS30784_00003", "b", 500), item("BLUS30784_00002", "c", 100)};
    CHECK(sdui_focus_index(its, 4, 0, "BLUS30784_00003") == 2);
    CHECK(sdui_focus_index(its, 4, 0, "NOPE") == 0);
    CHECK(sdui_focus_index(its, 4, 1, "") == 0);
    CHECK(sdui_focus_index(its, 4, 2, "") == 3);
    CHECK(sdui_focus_index(its, 4, 3, "") == 2);   /* latest */
    CHECK(sdui_focus_index(its, 4, 4, "") == 3);   /* oldest */
    CHECK(sdui_focus_index(its, 4, 5, "") == 0);   /* new data */
    CHECK(sdui_focus_index(its + 1, 3, 5, "") == 0);
    CHECK(sdui_focus_index(its, 0, 3, "") == 0);
    CHECK(sdui_focus_index(its, 4, 77, "") == 0);
    const int64_t mt[5] = {300, 100, 300, 500, 200};
    const char* sub[5] = {"d", "b", "a", "e", "c"};
    int o[5];
    sdui_sort(mt, sub, 5, 0, 0, o);   /* newest first, ties in order */
    CHECK(o[0] == 3 && o[1] == 0 && o[2] == 2 && o[3] == 4 && o[4] == 1);
    sdui_sort(mt, sub, 5, 0, 1, o);   /* oldest first */
    CHECK(o[0] == 1 && o[1] == 4 && o[2] == 0 && o[3] == 2 && o[4] == 3);
    sdui_sort(mt, sub, 5, 1, 1, o);   /* subtitle A-Z */
    CHECK(o[0] == 2 && o[1] == 1 && o[2] == 4 && o[3] == 0 && o[4] == 3);
    sdui_sort(mt, sub, 5, 1, 0, o);   /* subtitle Z-A */
    CHECK(o[0] == 3 && o[1] == 0 && o[2] == 4 && o[3] == 1 && o[4] == 2);
    sdui_sort(mt, sub, 0, 0, 0, o);
    CHECK(sdui_slot_number("BLUS30784_00002") == 2);
    CHECK(sdui_slot_number("BLUS30784_00001") == 1);
    CHECK(sdui_slot_number("BLUS30784SYSTEM") == 0);
    CHECK(sdui_slot_number("BLUS30784_") == 0);
    CHECK(sdui_slot_number("X_12a") == 0);
    CHECK(sdui_slot_number(nullptr) == 0);
    char b[40];
    sdui_format_date(0, b, sizeof b); CHECK(b[0] == 0);
    sdui_format_date(1764599379, b, sizeof b); CHECK(std::strlen(b) == 17); CHECK(b[4] == '/' && b[7] == '/' && b[14] == ':');
    CHECK(!std::strcmp(sdui_error_text(-1), SDUI_TXT_ERR_NOSPACE));
    CHECK(!std::strcmp(sdui_error_text(-3), SDUI_TXT_ERR_BROKEN));
    CHECK(!std::strcmp(sdui_error_text(-4), SDUI_TXT_ERR_NODATA));
    CHECK(!std::strcmp(sdui_error_text(-2), SDUI_TXT_ERR_FAILURE));
    CHECK(!std::strcmp(sdui_error_text(-5), SDUI_TXT_ERR_FAILURE));
}

static bool wait_for(bool (*pred)(), int ms)
{
    for (int i = 0; i < ms / 5; i++) { if (pred()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    return pred();
}
static SdDialog snap;
static int screen_now() { unsigned s = ~0u; return sdui_snapshot(&snap, &s) ? snap.screen : 0; }

static void test_runtime()
{
    static SdUiItem its[3] = {item("BLUS30784_00002", "", 0, 1), item("BLUS30784_00001", "01 Balandor", 200), item("BLUS30784_00003", "x", 100)};
    CHECK(!sdui_active()); CHECK(!sdui_screen_wanted());
    std::atomic<int> got{-1}, idx{-1}, began{99};
    /* the guest save thread: list -> overwrite -> "Saving..." -> end with the notice */
    std::thread guest([&] {
        began = sdui_begin(SDUI_OP_SAVE, its, 3, 0, 1);
        if (began != SDUI_OK) return;
        int i = -1; got = sdui_wait(&i); idx = i;
        sdui_show_progress(SDUI_TXT_SAVING);
        sdui_end(&its[1]);
    });
    /* the overlay: draws (acknowledges), then the player's presses */
    CHECK(wait_for([] { return sdui_screen_wanted() != 0; }, 2000));
    sdui_ui_frame_drawn();
    char st[1024]; sdui_state_text(st, sizeof st);
    CHECK(std::strstr(st, "sd_active=1") != nullptr); CHECK(std::strstr(st, "sd_screen=1") != nullptr); CHECK(std::strstr(st, "sd_new=1") != nullptr);
    sdui_ui_input(SDUI_IN_DOWN); sdui_ui_input(SDUI_IN_OK);
    CHECK(screen_now() == SDUI_SCR_CONFIRM);
    sdui_state_text(st, sizeof st); CHECK(std::strstr(st, "sd_dir=BLUS30784_00001") != nullptr); CHECK(std::strstr(st, "sd_confirm=2") != nullptr);
    sdui_ui_input(SDUI_IN_OK);
    CHECK(wait_for([] { return screen_now() == SDUI_SCR_PROGRESS; }, 2000));
    const auto t0 = std::chrono::steady_clock::now();
    guest.join();
    const double held = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK(began == SDUI_OK); CHECK(got == SDUI_R_PICK); CHECK(idx == 1);
    CHECK(held >= SDUI_PROGRESS_MIN_MS - 150.0);   /* "Saving..." stayed up */
    CHECK(!sdui_active()); CHECK(!sdui_screen_wanted());
    char t[64], b[512]; double left = 0;
    CHECK(sdui_notice(t, sizeof t, b, sizeof b, &left) == 1);
    CHECK(!std::strcmp(t, SDUI_TXT_GAME_SAVED)); CHECK(std::strstr(b, "01 Balandor") != nullptr);
    CHECK(std::strstr(b, "Play Time: 17:17") != nullptr); CHECK(std::strstr(b, "Slot 1") != nullptr);
    CHECK(left > 0 && left <= SDUI_NOTICE_MS); CHECK(sdui_notice_active());
    /* cancel + an error message */
    std::thread g2([&] {
        began = sdui_begin(SDUI_OP_LOAD, its + 1, 2, 0, 1);
        int i; got = sdui_wait(&i);
        sdui_show_message(SDUI_TXT_ERR_BROKEN);
        sdui_end(nullptr);
    });
    CHECK(wait_for([] { return sdui_screen_wanted() != 0; }, 2000));
    sdui_ui_frame_drawn();
    sdui_ui_input(SDUI_IN_BACK);
    CHECK(wait_for([] { return screen_now() == SDUI_SCR_MESSAGE; }, 2000));
    CHECK(!std::strcmp(snap.message, SDUI_TXT_ERR_BROKEN));
    sdui_ui_choose(1);
    g2.join();
    CHECK(got == SDUI_R_CANCEL); CHECK(!sdui_active());
    /* nobody draws the dialog (no overlay): the old automatic path after SDUI_ACK_MS */
    const auto t1 = std::chrono::steady_clock::now();
    const int r = sdui_begin(SDUI_OP_SAVE, its, 3, 0, 1);
    const double waited = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
    CHECK(r == SDUI_UNAVAILABLE); CHECK(waited >= SDUI_ACK_MS - 50.0); CHECK(!sdui_active()); CHECK(!sdui_screen_wanted());
    /* the overlay's input does nothing without a dialog */
    sdui_ui_input(SDUI_IN_OK); sdui_ui_click(0); sdui_ui_choose(1); CHECK(!sdui_active());
}

int main()
{
    test_save_list();
    test_delete_and_mouse();
    test_load_and_messages();
    test_paging();
    test_helpers();
    test_runtime();
    std::printf("savedata_ui: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
