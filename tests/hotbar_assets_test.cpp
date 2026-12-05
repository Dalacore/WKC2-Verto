// WKC local (hotbar P4): test for hotbar_assets (icon atlas + game text from the real files).
// Plain main(); prints PASS/FAIL lines; non-zero exit on failure; SKIP without game files.
#include "../src/pc/hotbar_assets.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>

static int g_fail = 0;

static void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_fail++;
}

static void check_str(const char* got, const char* want, bool exact, const char* what) {
    bool ok = got && (exact ? std::strcmp(got, want) == 0 : std::strstr(got, want) != nullptr);
    std::printf("%s %s -> %s%s%s\n", ok ? "PASS" : "FAIL", what, got ? "\"" : "", got ? got : "NULL",
                got ? "\"" : "");
    if (!ok) g_fail++;
}

int main() {
    const char* root = std::getenv("WKC2_DISC_ROOT");   // a game folder's disc\ (the layout Setup makes)
    struct stat st;
    if (!root || stat(root, &st) != 0) { std::printf("SKIP (no game files)\n"); return 0; }

    check(hb_assets_ready() == 0, "not ready before load");
    check(hb_assets_atlas(nullptr, nullptr) == nullptr, "atlas NULL before load");

    auto t0 = std::chrono::steady_clock::now();
    int ok = hb_assets_load_now(root, "en");
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("load: %.1f ms, ready=%d, error=\"%s\"\n", ms, hb_assets_ready(), hb_assets_error());
    check(ok == 1 && hb_assets_ready() == 1, "hb_assets_load_now");
    check(hb_assets_error()[0] == 0, "no missing pieces");
    check(ms < 1000.0, "load well under 1 s");

    int w = 0, h = 0;
    const uint8_t* px = hb_assets_atlas(&w, &h);
    check(px && w == 768 && h == 512, "atlas 768x512");
    if (px && w == 768 && h == 512) {
        // RGBA measured from the decoded btico01 atlas.
        struct { int x, y; uint8_t r, g, b, a; } s[] = {
            {15, 15, 99, 81, 70, 255},    {45, 15, 186, 163, 148, 255}, {100, 37, 215, 71, 70, 255},
            {375, 200, 175, 103, 60, 255}, {612, 95, 55, 38, 28, 255},  {9, 1, 206, 187, 174, 132},
            {0, 0, 203, 184, 171, 0},      {767, 511, 203, 184, 171, 0},
        };
        for (const auto& p : s) {
            const uint8_t* c = px + (size_t(p.y) * w + p.x) * 4;
            char what[96];
            std::snprintf(what, sizeof what, "pixel (%d,%d) = %d,%d,%d,%d (got %d,%d,%d,%d)", p.x, p.y, p.r,
                          p.g, p.b, p.a, c[0], c[1], c[2], c[3]);
            check(c[0] == p.r && c[1] == p.g && c[2] == p.b && c[3] == p.a, what);
        }
        // Whole-image FNV-1a 64 of the reference PNG's RGBA bytes: pixel-exact match.
        uint64_t f = 0xcbf29ce484222325ull;
        for (size_t i = 0; i < size_t(w) * h * 4; i++) f = (f ^ px[i]) * 0x100000001b3ull;
        std::printf("atlas fnv1a64 = %016llx\n", (unsigned long long)f);
        check(f == 0xc8a72f83c5348e03ull, "atlas pixel-exact vs btico01.png");
        int opaque = 0;
        for (int y = 0; y < 30; y++)
            for (int x = 0; x < 30; x++) opaque += px[(size_t(y) * w + x) * 4 + 3] != 0;
        check(opaque > 0, "cell 0 non-empty");
    }

    // Slash: player_skill 0x4FD05A87, key 150 = [name 0x6301AF49, desc 0xC8096A5F].
    check_str(hb_assets_skill_name(0x6301AF49u), "Slash", true, "skill_name 0x6301AF49");
    check_str(hb_assets_skill_name(0x8D595B1Au), "Defend", true, "skill_name 0x8D595B1A (Defend)");
    check_str(hb_assets_skill_desc(0xC8096A5Fu), "[ico_attr_s]+1\\nA basic downward slash.", true,
              "skill_desc 0xC8096A5F");
    check_str(hb_assets_log_text(0x6EFFD630u), "not enough AC!", false, "log_text 0x6EFFD630");
    check_str(hb_assets_log_text(0x104EAA8Du), "target is out of range!", false, "log_text 0x104EAA8D");
    check_str(hb_assets_menu_text(0x41DE7707u), "Gauge not full.", true, "menu_text 0x41DE7707");
    check_str(hb_assets_menu_text(0x1FD2AEC3u), "You are not in battle.", true, "menu_text 0x1FD2AEC3");
    check(hb_assets_skill_name(0x12345678u) == nullptr, "unknown id -> NULL");

    // Background start after a completed load is a no-op and keeps the same data.
    hb_assets_start(root, "en");
    check(hb_assets_ready() == 1 && hb_assets_atlas(nullptr, nullptr) == px, "start after load is a no-op");

    std::printf("%s (%d failure%s)\n", g_fail ? "FAILED" : "ALL PASS", g_fail, g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
