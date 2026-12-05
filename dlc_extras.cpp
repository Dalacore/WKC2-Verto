/* dlc_extras.cpp -- WKC local (dlc extras): the runtime half of System > "DLC & Extras".
 *
 * 1. sceNpDrmIsAvailable / sceNpDrmIsAvailable2 (HLE, always registered). Before, both NIDs were
 *    unresolved (faked CELL_OK). The game's InG_LST thread (func_0014D028) lists
 *    /dev_hdd0/game/{BCUS98146,BLUS30784}/USRDIR/cm/ and its CmChk workers ask this call about every
 *    <hash>.edat found (0x0014F7A4); 0 = owned. Answer from the table (dlc_table.inc) and the
 *    switches: owned / 0x80029521 LICENSE_NOT_FOUND / 0x80010006 ENOENT for a hash we do not know
 *    (the 12 unexplained hashes RPCS3.log shows the game asking about). No DRM, no .rap.
 * 2. The two cm/ folders. The port has none, so the game found nothing and checked nothing. ppu_fs
 *    now asks us to rewrite host paths (ppu_fs_set_redirect): both folders map to
 *    <exe dir>\dlc\run\cm\<title>\, rebuilt at every start with an empty 320-byte placeholder per
 *    item whose category is on. Off = not listed = never checked = a PS3 without that DLC.
 * 3. GeoRama: when on and <exe dir>\dlc\p0102h.psarc.sdat (the GeoRama-only 1.02 layer) exists, the
 *    game's patch list (.../USRDIR/data/game_patch_setting.cfg.sdat) is served with the line
 *    TAGPATCH "/HDD_GAMEDATA/p0102h.psarc.sdat" added, and that guest path maps to the layer. The real
 *    patch list in the disc tree is never written.
 * The entitlement half (sceNpManagerGetEntitlementById) is in geonet_np.cpp, deciding through
 * wkc::dlc::entitlement_owned. */
#include "ppu_recomp.h"
#include "ps3emu/nid.h"
#include "dlc_extras.h"
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <set>
#include <string>

extern "C" {
extern uint8_t* vm_base;
void ps3_hle_register_ctx(uint32_t, const char*, void (*)(ppu_context*));
void ppu_fs_set_redirect(int (*fn)(const char* guest, char* host, size_t cap));   // runtime/ppu/ppu_fs.cpp (WKC local)
}

namespace {
namespace fs = std::filesystem;
constexpr uint32_t drm_license_not_found = 0x80029521u, cell_enoent = 0x80010006u, drm_invalid_param = 0x80029501u;

std::mutex g_mutex;
fs::path g_dir;                 // <exe dir>\dlc
fs::path g_run;                 // <exe dir>\dlc\run
bool g_ready = false;
std::string g_patch_list;       // the served patch list (host path), once built
std::set<uint32_t> g_logged;    // one log line per hash
std::set<std::string> g_file_logged;

std::string guest_str(uint32_t a, size_t max) {
    std::string s;
    if (!a) return s;
    for (size_t i = 0; i < max; ++i) { const char c = char(vm_base[a + i]); if (!c) break; s += c; }
    return s;
}
void result(ppu_context* c, uint32_t v) { c->gpr[3] = uint64_t(int64_t(int32_t(v))); }

void drm_is_available(ppu_context* c) {
    const uint32_t path_ea = uint32_t(c->gpr[4]);
    if (!path_ea) { result(c, drm_invalid_param); return; }
    const std::string path = guest_str(path_ea, 0x100);
    const wkc::dlc::DlcEdatItem* item = nullptr;
    const auto answer = wkc::dlc::drm_answer(wkc::dlc::active(), path.c_str(), &item);
    const uint32_t rc = answer == wkc::dlc::DRM_OWNED ? 0u : answer == wkc::dlc::DRM_NOT_OWNED ? drm_license_not_found : cell_enoent;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        const uint32_t key = item ? item->hash : uint32_t(std::hash<std::string>{}(path));
        if (g_logged.insert(key).second)
            std::printf("[dlc] licence %s (%s) -> %s\n", path.c_str(), item ? item->name : "unknown",
                        rc == 0 ? "owned" : rc == drm_license_not_found ? "not owned (switched off)" : "no such file");
    }
    result(c, rc);
}

bool ends_with(const char* s, const char* tail) {
    const size_t a = std::strlen(s), b = std::strlen(tail);
    return a >= b && std::strcmp(s + a - b, tail) == 0;
}
void copy_out(char* host, size_t cap, const fs::path& p) {
    const std::string s = p.generic_string();
    std::snprintf(host, cap, "%s", s.c_str());
}

// The patch list with the GeoRama layer added (patch102.register's rules: same line ending as the
// shipped file, TAGPATCH<TAB>"path", never the word TAGPATCH in a comment).
bool build_patch_list(const char* original) {
    std::ifstream in(original, std::ios::binary);
    if (!in) return false;
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::string want = "/HDD_GAMEDATA/p0102h.psarc.sdat";
    if (text.find(want) == std::string::npos) {
        const std::string nl = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
        if (!text.empty() && text.back() != '\n' && text.back() != '\r') text += nl;
        text += "TAGPATCH\t\"" + want + "\"" + nl;
    }
    const fs::path out = g_run / "game_patch_setting.cfg.sdat";
    std::ofstream f(out, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f << text;
    if (!f) return false;
    g_patch_list = out.generic_string();
    std::printf("[dlc] GeoRama: patch list served with p0102h (GeoRama-only layer) -> %s\n", g_patch_list.c_str());
    return true;
}

int redirect(const char* guest, char* host, size_t cap) {
    if (!g_ready || std::strncmp(guest, "/dev_hdd0/game/", 15) != 0) return 0;
    const char* title = guest + 15;
    const bool wkc2 = std::strncmp(title, "BLUS30784/USRDIR/", 17) == 0;
    const bool wkc1 = std::strncmp(title, "BCUS98146/USRDIR/", 17) == 0;
    if (!wkc2 && !wkc1) return 0;
    const char* rest = title + 17;
    if (std::strncmp(rest, "cm", 2) == 0 && (rest[2] == 0 || rest[2] == '/')) {
        fs::path p = g_run / "cm" / (wkc1 ? "BCUS98146" : "BLUS30784");
        std::string tail = rest + 2;
        while (!tail.empty() && tail[0] == '/') tail.erase(0, 1);
        if (!tail.empty()) {
            p /= tail;
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g_file_logged.insert(tail).second)   // the 8-byte second-stage read (never seen on RPCS3) would land here
                std::printf("[dlc] file access %s\n", guest);
        }
        copy_out(host, cap, p);
        return 1;
    }
    if (!wkc2 || !wkc::dlc::active().on[wkc::dlc::DLC_GEORAMA] || !wkc::dlc::georama_layer_present()) return 0;
    if (std::strcmp(rest, "data/game_patch_setting.cfg.sdat") == 0) {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_patch_list.empty() && !build_patch_list(host)) return 0;   // host = the real list (read only)
        std::snprintf(host, cap, "%s", g_patch_list.c_str());
        return 1;
    }
    if (std::strcmp(rest, "p0102h.psarc.sdat") == 0) {
        copy_out(host, cap, g_dir / "p0102h.psarc.sdat");
        return 1;
    }
    return 0;
}

// Rebuild <exe dir>\dlc\run\cm\<title>\ from the switches: an empty 320-byte placeholder per item that
// is on (the size of a real licence file; nothing reads its content -- RPCS3 never saw the 8-byte read).
void build_cm(const fs::path& dir, bool wkc1, const wkc::dlc::Settings& s) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    for (const auto& e : fs::directory_iterator(dir, ec))
        if (e.path().extension() == ".edat") fs::remove(e.path(), ec);
    static const char zeros[320] = {};
    unsigned n = 0;
    for (const auto& name : wkc::dlc::cm_files(s, wkc1)) {
        std::ofstream f(dir / name, std::ios::binary | std::ios::trunc);
        f.write(zeros, sizeof zeros); n += bool(f);
    }
    std::printf("[dlc] cm/ for %s: %u licence files\n", wkc1 ? "BCUS98146 (WKC1)" : "BLUS30784", n);
}
}  // namespace

extern "C" void wkc2_dlc_extras_start(const char* exe_dir) {
    g_dir = fs::path(exe_dir) / "dlc";
    g_run = g_dir / "run";
    const bool had = wkc::dlc::initialize(fs::path(exe_dir) / "dlc-extras.ini");
    std::error_code ec;
    wkc::dlc::set_georama_layer_present(fs::is_regular_file(g_dir / "p0102h.psarc.sdat", ec));
    const auto s = wkc::dlc::active();
    fs::create_directories(g_run, ec);
    fs::remove(g_run / "game_patch_setting.cfg.sdat", ec);
    build_cm(g_run / "cm" / "BLUS30784", false, s);
    build_cm(g_run / "cm" / "BCUS98146", true, s);
    std::string on;
    for (int c = 0; c < wkc::dlc::DLC_CATEGORY_COUNT; ++c) { on += wkc::dlc::key(c); on += s.on[c] ? "=1 " : "=0 "; }
    std::printf("[dlc] DLC & Extras %s: %s| GeoRama layer %s\n", had ? "loaded" : "defaults written", on.c_str(),
                wkc::dlc::georama_layer_present() ? "present" : "MISSING (dlc\\p0102h.psarc.sdat)");
    g_ready = true;
    ppu_fs_set_redirect(redirect);
}

extern "C" void wkc2_register_dlc_extras(void) {
    ps3_hle_register_ctx(ps3_compute_nid("sceNpDrmIsAvailable"), "sceNpDrmIsAvailable", drm_is_available);
    ps3_hle_register_ctx(ps3_compute_nid("sceNpDrmIsAvailable2"), "sceNpDrmIsAvailable2", drm_is_available);
}
