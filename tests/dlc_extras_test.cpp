/* WKC local (dlc extras): the DLC & Extras table, switches and decisions (dlc_settings.cpp). */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "dlc_extras.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <string>

using namespace wkc::dlc;
static unsigned checks = 0;
#define CHECK(x) do { assert(x); ++checks; } while (0)

static uint32_t crc32(const char* s) {
    uint32_t c = 0xFFFFFFFFu;
    for (; *s; ++s) { c ^= uint8_t(*s); for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); }
    return ~c;
}

int main() {
    // ---- the table: 76 licence-file items, 13 entitlements, every hash = crc32(id) ^ 0x1F108B8D ----
    unsigned ne = 0, nn = 0;
    const DlcEdatItem* e = edat_items(&ne);
    const DlcEntitlement* n = entitlements(&nn);
    CHECK(ne == 76 && nn == 13);
    std::set<uint32_t> hashes;
    for (unsigned i = 0; i < ne; ++i) {
        CHECK((crc32(e[i].id) ^ 0x1F108B8Du) == e[i].hash);
        CHECK(hashes.insert(e[i].hash).second);
        CHECK(e[i].wkc1 == (e[i].group <= 4));                 // op1403 1-4 = the WKC1 folder
        CHECK(find_edat(e[i].hash) == &e[i]);
    }
    // the 21 licence files of "All DLC Pack Fix.pkg" (White Knight\installed_extras\cm) all resolve
    const char* installed[] = {"09f0ec8c", "21f39678", "22ddbf4f", "248680e5", "2f281e4a", "3bf5dfe2", "4bac7a81",
                               "4cf2ef74", "552e1e5d", "55da8fd9", "a5a21bad", "ab4ac273", "b262a2de", "b6214ff0",
                               "bb207f71", "bcb92aec", "c5659248", "ccd3de63", "d2a52b3b", "dc4df2e5", "ee48c18b"};
    for (const char* h : installed) CHECK(find_edat(uint32_t(std::strtoul(h, nullptr, 16))) != nullptr);
    CHECK(std::strcmp(find_edat(0xee48c18bu)->name, "Art. Plans (Cornutus \xE2\x85\xA1)") == 0);   // the game's U+2161
    CHECK(std::strcmp(find_edat(0x248680e5u)->name, "White Knight Ticket") == 0);
    CHECK(std::strcmp(find_edat(0x5243da44u)->name, "Leonard Job Ticket") == 0);
    // categories: what was agreed (doc 39 + 48)
    CHECK(item_count(DLC_COSMETIC) == 29 && item_count(DLC_JOB_TICKETS) == 12 && item_count(DLC_ARTIFACT_PLANS) == 32);
    CHECK(item_count(DLC_WKC1_RECIPES) == 2 && item_count(DLC_VOUCHER) == 1 && item_count(DLC_GEORAMA) == 74);
    CHECK(item_count(DLC_LICENCES) == 2 && item_count(DLC_RECUSTOMISE) == 4 && item_count(DLC_TOKEN_STORAGE) == 1 && item_count(DLC_BOOSTS) == 6);
    for (int c = 0; c < DLC_CATEGORY_COUNT; ++c) CHECK(*key(c) && *label(c) && std::strlen(help(c)) <= 104);   // fits the footer at 1080p

    // ---- defaults: every category on (2026-12-01), the untranslated voucher off ----
    const Settings d = defaults();
    for (int c = 0; c < DLC_CATEGORY_COUNT; ++c) CHECK(d.on[c] == (c != DLC_VOUCHER));
    Settings p;
    CHECK(parse(format(d), p) && p == d);
    CHECK(parse("boost_tickets=0\r\n; comment\r\nuntranslated_voucher=1\r\nnonsense=1\r\ncosmetic = 0\r\n", p));
    CHECK(!p.on[DLC_BOOSTS] && p.on[DLC_VOUCHER] && !p.on[DLC_COSMETIC] && p.on[DLC_ARTIFACT_PLANS]);
    CHECK(!parse("", p) && p == d);

    // ---- licence files (sceNpDrmIsAvailable2) ----
    const DlcEdatItem* it = nullptr;
    CHECK(drm_answer(d, "/dev_hdd0/game/BLUS30784/USRDIR/cm/ee48c18b.edat", &it) == DRM_OWNED && it && it->category == DLC_ARTIFACT_PLANS);
    CHECK(drm_answer(d, "/dev_hdd0/game/BLUS30784/USRDIR/cm/EE48C18B.edat") == DRM_OWNED);
    CHECK(drm_answer(d, "/dev_hdd0/game/BCUS98146/USRDIR/cm/025e7223.edat") == DRM_OWNED);        // Iberis Recipe, WKC1 folder
    CHECK(drm_answer(d, "/dev_hdd0/game/BLUS30784/USRDIR/cm/025e7223.edat") == DRM_NO_FILE);      // ... not in the WKC2 one
    CHECK(drm_answer(d, "/dev_hdd0/game/BLUS30784/USRDIR/cm/eaffbd21.edat") == DRM_NOT_OWNED);    // the voucher, off
    CHECK(drm_answer(d, "/dev_hdd0/game/BLUS30784/USRDIR/cm/14fd1b90.edat") == DRM_NO_FILE);      // unexplained hash (RPCS3.log)
    CHECK(drm_answer(d, "/dev_hdd0/game/BCUS98146/USRDIR/cm/dbaeedac.edat") == DRM_NO_FILE);
    CHECK(drm_answer(d, "/dev_hdd0/game/BLUS30784/USRDIR/cm/ee48c18b.edat.bak") == DRM_NO_FILE);
    CHECK(drm_answer(d, nullptr) == DRM_NO_FILE && drm_answer(d, "/dev_hdd0/game/BLUS30784/USRDIR/data/x.edat") == DRM_NO_FILE);
    Settings off = d; off.on[DLC_ARTIFACT_PLANS] = false;
    CHECK(drm_answer(off, "/dev_hdd0/game/BLUS30784/USRDIR/cm/ee48c18b.edat") == DRM_NOT_OWNED);
    CHECK(drm_answer(off, "/dev_hdd0/game/BLUS30784/USRDIR/cm/248680e5.edat") == DRM_OWNED);
    // the cm/ folders hold exactly the items that are on
    CHECK(cm_files(d, false).size() == 74 - 1 && cm_files(d, true).size() == 2);   // 74 WKC2 items minus the voucher
    CHECK(cm_files(off, false).size() == 73 - 32);
    Settings none{}; CHECK(cm_files(none, false).empty() && cm_files(none, true).empty());

    // ---- entitlements (sceNpManagerGetEntitlementById) ----
    const std::string id = "UP0367-BLUS30784_00-";
    const char* server13 = "UP0367-BLUS30784_00-CR0001,UP0367-BLUS30784_00-CR0002,UP0367-BLUS30784_00-CR0003,"
                           "UP0367-BLUS30784_00-CR0004,UP0367-BLUS30784_00-CR0005,UP0367-BLUS30784_00-CR0006,"
                           "UP0367-BLUS30784_00-CR0007,UP0367-BLUS30784_00-CR0008,UP0367-BLUS30784_00-CR0009,"
                           "UP0367-BLUS30784_00-CR0010,UP0367-BLUS30784_00-CR0012,UP0367-BLUS30784_00-CR0013,"
                           "UP0367-BLUS30784_00-CR0014";
    const char* codes[] = {"CR0001", "CR0002", "CR0003", "CR0004", "CR0005", "CR0006", "CR0007", "CR0008", "CR0009",
                           "CR0010", "CR0012", "CR0013", "CR0014"};
    for (const char* c : codes) {
        CHECK(entitlement_category(id + c) >= 0);
        CHECK(entitlement_owned(d, id + c, false, nullptr));       // offline: the switch decides, all on
        CHECK(entitlement_owned(d, id + c, true, server13));       // signed in, the server grants all 13
    }
    CHECK(entitlement_category(id + "CR0011") < 0 && !entitlement_owned(d, id + "CR0011", false, nullptr));   // no CR0011
    CHECK(entitlement_category("UP9000-BCUS98146_00-CR0001") < 0);
    Settings nob = d; nob.on[DLC_BOOSTS] = false;
    CHECK(!entitlement_owned(nob, id + "CR0005", false, nullptr) && !entitlement_owned(nob, id + "CR0009", true, server13));
    CHECK(entitlement_owned(nob, id + "CR0014", true, server13) && entitlement_owned(nob, id + "CR0001", false, nullptr));
    // signed in without a server list (research probes): the Geonet Licence only
    CHECK(entitlement_owned(d, id + "CR0002", true, nullptr) && !entitlement_owned(d, id + "CR0001", true, nullptr));
    // the Geonet Licence follows the server alone when signed in
    Settings nol = d; nol.on[DLC_LICENCES] = false;
    CHECK(entitlement_owned(nol, id + "CR0002", true, server13) && !entitlement_owned(nol, id + "CR0002", false, nullptr));
    CHECK(!entitlement_owned(nol, id + "CR0012", true, server13));
    CHECK(!entitlement_owned(d, id + "CR0002", true, "UP0367-BLUS30784_00-CR0001"));

    // ---- the ini: written on first start, switches saved at once, boot snapshot kept ----
    const auto ini = std::filesystem::temp_directory_path() / "wkc2-dlc-extras-test.ini";
    std::filesystem::remove(ini);
    CHECK(!initialize(ini) && std::filesystem::exists(ini));
    CHECK(current() == d && active() == d);
    CHECK(set(DLC_BOOSTS, false) && !current().on[DLC_BOOSTS] && active().on[DLC_BOOSTS]);
    { std::ifstream f(ini, std::ios::binary); std::string t((std::istreambuf_iterator<char>(f)), {});
      CHECK(t.find("boost_tickets=0\n") != std::string::npos && t.find("untranslated_voucher=0\n") != std::string::npos); }
    CHECK(initialize(ini) && !active().on[DLC_BOOSTS]);              // the next start takes it
    CHECK(reset() && current() == d && !active().on[DLC_BOOSTS]);
    CHECK(!set(DLC_CATEGORY_COUNT, true) && !set(-1, true));
    std::filesystem::remove(ini);
    std::cout << "DLC & Extras table, defaults, licence files, entitlements and ini pass (" << checks << " checks).\n";
}
