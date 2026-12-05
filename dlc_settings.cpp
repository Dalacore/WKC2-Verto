/* dlc_settings.cpp -- WKC local (dlc extras): the DLC & Extras table, switches and decisions.
 * Pure (no guest memory): unit tested by tests/dlc_extras_test.cpp and linked into the menu test.
 * The runtime side (HLE + file redirects) is dlc_extras.cpp. */
#include "dlc_extras.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>

namespace wkc::dlc {
#include "dlc_table.inc"

namespace {
struct Info { const char* key; const char* label; const char* help; };
// Category headings are UI words; item names come from the game's own text (dlc_table.inc).
const Info k_info[DLC_CATEGORY_COUNT] = {
    {"cosmetic", "Cosmetic",
     "Left/Right: Knight Tickets, DLC hairstyles and color sets (29 items). Applies at the next game start."},
    {"job_tickets", "Job Tickets",
     "Left/Right: The 12 guild concierge Job Tickets (update 1.01). Applies at the next game start."},
    {"artifact_plans", "Artifact Plans",
     "Left/Right: The 32 Art. Plans and the armor they build (update 1.01). Next game start."},
    {"georama_parts", "GeoRama Parts",
     "Left/Right: 74 paid GeoRama parts, made at the Papitaur Workshop (patch 1.02). Next game start."},
    {"wkc1_recipes", "WKC1 Recipes",
     "Left/Right: Iberis Recipe and Verdure Recipe (White Knight Chronicles DLC). Next game start."},
    {"licences", "Licences",
     "Left/Right: Geonet Licence and Guild License. Signed in, the server decides the Geonet Licence."},
    {"recustomise_tickets", "Re-customize Tickets",
     "Left/Right: Avatar Makeover, Full Makeover, Skill-Reset and Prism Tickets (Online Items)."},
    {"token_storage", "Token Storage Ticket",
     "Left/Right: Hold 7 days' worth of guild tokens (update 1.01). Online Items."},
    {"boost_tickets", "Boost Tickets",
     "Left/Right: Experience, Guilder, GR, Dahlia, Item and Results Tickets. They change game balance."},
    {"untranslated_voucher", "Untranslated Voucher",
     "Left/Right: cmc_i020101, a DLC voucher with Japanese-only text. Nothing uses it. Default Off."},
};

std::mutex g_mutex;
Settings g_current, g_active;
bool g_loaded = false;
bool g_georama_layer = false;
std::filesystem::path g_path;

bool save_locked() {
    if (g_path.empty()) return true;
    std::ofstream f(g_path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f << format(g_current);
    return bool(f);
}
void ensure_loaded_locked() {
    if (!g_loaded) { g_current = g_active = defaults(); g_loaded = true; }
}
std::string upper(std::string s) { for (auto& c : s) if (c >= 'a' && c <= 'z') c = char(c - 32); return s; }
std::string code_of(const std::string& id) {
    const size_t dash = id.rfind('-');
    return upper(dash == std::string::npos ? id : id.substr(dash + 1));
}
}  // namespace

bool Settings::operator==(const Settings& o) const {
    for (int i = 0; i < DLC_CATEGORY_COUNT; ++i) if (on[i] != o.on[i]) return false;
    return true;
}

Settings defaults() {
    Settings s{};
    for (int i = 0; i < DLC_CATEGORY_COUNT; ++i) s.on[i] = true;   // every category on, boosts too
    s.on[DLC_VOUCHER] = false;                                        // ... except the Japanese-only voucher
    return s;
}

const char* key(int c) { return c >= 0 && c < DLC_CATEGORY_COUNT ? k_info[c].key : ""; }
const char* label(int c) { return c >= 0 && c < DLC_CATEGORY_COUNT ? k_info[c].label : ""; }
const char* help(int c) { return c >= 0 && c < DLC_CATEGORY_COUNT ? k_info[c].help : ""; }

int item_count(int c) {
    if (c == DLC_GEORAMA) return 74;
    int n = 0;
    for (const auto& e : k_dlc_edat) n += e.category == c;
    for (const auto& e : k_dlc_ent) n += e.category == c;
    return n;
}

const DlcEdatItem* edat_items(unsigned* count) { if (count) *count = unsigned(std::size(k_dlc_edat)); return k_dlc_edat; }
const DlcEntitlement* entitlements(unsigned* count) { if (count) *count = unsigned(std::size(k_dlc_ent)); return k_dlc_ent; }
const DlcEdatItem* find_edat(uint32_t hash) {
    for (const auto& e : k_dlc_edat) if (e.hash == hash) return &e;
    return nullptr;
}

bool parse(const std::string& text, Settings& out) {
    out = defaults();
    bool any = false;
    size_t p = 0;
    while (p < text.size()) {
        size_t q = text.find('\n', p); if (q == std::string::npos) q = text.size();
        std::string line = text.substr(p, q - p); p = q + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        while (!k.empty() && k.back() == ' ') k.pop_back();
        while (!v.empty() && v.front() == ' ') v.erase(v.begin());
        for (int c = 0; c < DLC_CATEGORY_COUNT; ++c)
            if (k == k_info[c].key && (v == "0" || v == "1")) { out.on[c] = v == "1"; any = true; }
    }
    return any;
}

std::string format(const Settings& s) {
    std::string t = "; DLC & Extras (System menu) -- 1 = on, 0 = off. Licence-file categories and GeoRama\n"
                    "; take effect at the next game start; the ticket / licence categories at the next query.\n";
    for (int c = 0; c < DLC_CATEGORY_COUNT; ++c) { t += k_info[c].key; t += s.on[c] ? "=1\n" : "=0\n"; }
    return t;
}

bool initialize(const std::filesystem::path& ini) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_path = ini; g_loaded = true;
    std::ifstream f(ini, std::ios::binary);
    if (f) {
        const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        parse(text, g_current);
        g_active = g_current;
        return true;
    }
    g_current = g_active = defaults();
    save_locked();   // the switches exist as a file from the first start
    return false;
}
Settings current() { std::lock_guard<std::mutex> lock(g_mutex); ensure_loaded_locked(); return g_current; }
Settings active() { std::lock_guard<std::mutex> lock(g_mutex); ensure_loaded_locked(); return g_active; }
bool set(int c, bool on) {
    if (c < 0 || c >= DLC_CATEGORY_COUNT) return false;
    std::lock_guard<std::mutex> lock(g_mutex); ensure_loaded_locked();
    g_current.on[c] = on;
    return save_locked();
}
bool reset() { std::lock_guard<std::mutex> lock(g_mutex); ensure_loaded_locked(); g_current = defaults(); return save_locked(); }
bool georama_layer_present() { std::lock_guard<std::mutex> lock(g_mutex); return g_georama_layer; }
void set_georama_layer_present(bool present) { std::lock_guard<std::mutex> lock(g_mutex); g_georama_layer = present; }

DrmAnswer drm_answer(const Settings& s, const char* path, const DlcEdatItem** item) {
    if (item) *item = nullptr;
    if (!path) return DRM_NO_FILE;
    const char* cm = std::strstr(path, "/USRDIR/cm/");
    if (!cm) return DRM_NO_FILE;
    const bool wkc1 = std::strstr(path, "/BCUS98146/") != nullptr;
    const char* name = cm + 11;
    if (std::strlen(name) != 13 || std::strcmp(name + 8, ".edat") != 0) return DRM_NO_FILE;
    uint32_t h = 0;
    for (int i = 0; i < 8; ++i) {
        const char ch = name[i]; uint32_t d;
        if (ch >= '0' && ch <= '9') d = uint32_t(ch - '0');
        else if (ch >= 'a' && ch <= 'f') d = uint32_t(ch - 'a' + 10);
        else if (ch >= 'A' && ch <= 'F') d = uint32_t(ch - 'A' + 10);
        else return DRM_NO_FILE;
        h = h << 4 | d;
    }
    const DlcEdatItem* e = find_edat(h);
    if (!e || e->wkc1 != wkc1) return DRM_NO_FILE;   // unknown hash / wrong title directory: no such file (as RPCS3)
    if (item) *item = e;
    return s.on[e->category] ? DRM_OWNED : DRM_NOT_OWNED;
}

std::vector<std::string> cm_files(const Settings& s, bool wkc1_dir) {
    std::vector<std::string> out;
    char buf[32];
    for (const auto& e : k_dlc_edat)
        if (e.wkc1 == wkc1_dir && s.on[e.category]) { std::snprintf(buf, sizeof buf, "%08x.edat", e.hash); out.push_back(buf); }
    return out;
}

int entitlement_category(const std::string& id) {
    if (id.find("BLUS30784") == std::string::npos && id.find('-') != std::string::npos) return -1;
    const std::string code = code_of(id);
    for (const auto& e : k_dlc_ent) if (code == e.code) return e.category;
    return -1;
}

bool entitlement_owned(const Settings& s, const std::string& id, bool geonet, const char* list) {
    const std::string code = code_of(id);
    const int c = entitlement_category(id);
    if (c < 0) return false;                          // an id this build has never seen: never invent a grant
    bool in_list = false;
    if (list && *list) {
        const std::string all = list;
        for (size_t p = 0; p <= all.size();) {
            size_t q = all.find(',', p); if (q == std::string::npos) q = all.size();
            if (code_of(all.substr(p, q - p)) == code) { in_list = true; break; }
            p = q + 1;
        }
    } else in_list = code == "CR0002";               // no list (research probes): the Geonet Licence only
    if (geonet && code == "CR0002") return in_list;   // the server is the licence store for GeoNet itself
    if (!s.on[c]) return false;
    return geonet ? in_list : true;
}

}  // namespace wkc::dlc
