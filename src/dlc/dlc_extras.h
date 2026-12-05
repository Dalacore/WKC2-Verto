/* dlc_extras.h -- WKC local (dlc extras): System > "DLC & Extras".
 *
 * WKC2 checks its downloadable content in three ways, and the store behind all of them is gone:
 *   - 76 items behind a licence file cm/<hash>.edat (hash = crc32(item id) ^ 0x1F108B8D), checked with
 *     sceNpDrmIsAvailable2 for every file the game finds in /dev_hdd0/game/<title>/USRDIR/cm/;
 *   - 13 items behind a PSN entitlement UP0367-BLUS30784_00-CR00xx (sceNpManagerGetEntitlementById);
 *   - 74 paid GeoRama parts with no licence at all, made obtainable by the community patch 1.02's
 *     Papitaur Workshop recipes (here: a GeoRama-only layer, no quest).
 * Each category is its own switch (dlc-extras.ini beside the exe). The licence-file categories and
 * GeoRama take effect at the next game start (the game scans cm/ and its patch list at boot); the
 * entitlement categories are read on every query, like the RPCS3 fork used with GeoNet.
 * Research: wkc_server docs/geonet_deep 38, 39, 48 s.12. */
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace wkc::dlc {

enum Category : int {
    DLC_COSMETIC, DLC_JOB_TICKETS, DLC_ARTIFACT_PLANS, DLC_GEORAMA, DLC_WKC1_RECIPES,
    DLC_LICENCES, DLC_RECUSTOMISE, DLC_TOKEN_STORAGE, DLC_BOOSTS, DLC_VOUCHER, DLC_CATEGORY_COUNT
};

struct DlcEdatItem { uint32_t hash; bool wkc1; const char* id; int group; int category; const char* name; };
struct DlcEntitlement { const char* code; const char* id; int category; const char* name; };

struct Settings {
    bool on[DLC_CATEGORY_COUNT];
    bool operator==(const Settings& o) const;
};

Settings defaults();                                   // every category on except the untranslated voucher
bool parse(const std::string& text, Settings& out);    // missing / unknown keys keep the defaults
std::string format(const Settings& s);
const char* key(int category);
const char* label(int category);
const char* help(int category);
int item_count(int category);

const DlcEdatItem* edat_items(unsigned* count);
const DlcEntitlement* entitlements(unsigned* count);
const DlcEdatItem* find_edat(uint32_t hash);

// Settings file. initialize() loads the ini (writes the defaults when it is missing) and takes the
// boot snapshot active() that the licence-file and GeoRama answers use for the whole run.
bool initialize(const std::filesystem::path& ini);
Settings current();
Settings active();
bool set(int category, bool on);    // saves at once
bool reset();                        // defaults, saved
bool georama_layer_present();        // dlc/p0102h.psarc.sdat beside the exe
void set_georama_layer_present(bool present);

// Decisions (pure).
enum DrmAnswer { DRM_OWNED, DRM_NOT_OWNED, DRM_NO_FILE };
// drm_path = the guest path the game passes, /dev_hdd0/game/<title>/USRDIR/cm/<8 hex>.edat.
DrmAnswer drm_answer(const Settings& s, const char* drm_path, const DlcEdatItem** item = nullptr);
// The cm/ files that exist for this run: "<hash>.edat" of every item whose category is on.
std::vector<std::string> cm_files(const Settings& s, bool wkc1_dir);
// Entitlement: offline = the switch; signed in to GeoNet = the switch AND the server's list
// (WKC2_ENTITLEMENTS, comma separated; empty = the Geonet Licence only), except the Geonet Licence,
// which follows the server alone.
bool entitlement_owned(const Settings& s, const std::string& entitlement_id, bool geonet, const char* server_list);
int entitlement_category(const std::string& entitlement_id);   // -1 = not a WKC2 id we know

}  // namespace wkc::dlc
