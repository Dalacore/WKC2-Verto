// WKC local (hotbar P4): battle command icon atlas + game text for the hotbar overlay.
//
// Everything is read at run time from the player's own installed game files under
// the VFS root (PS3_VFS_ROOT); nothing is shipped. Sources, patch first:
//   <root>/game/BLUS30784/USRDIR/p0101h.psarc.sdat   (v1.01 patch)
//   <root>/game/BLUS30784/USRDIR/d01h.psarc.sdat
//   <root>/PS3_GAME/USRDIR/d01h.psarc.sdat.dec
// An archive that does not start with "PSAR" is retried as "<path>.dec"; SDAT is
// never decrypted here. Only the TOC and the blocks of the wanted entries are read.
//
// Readiness: 1 = loaded (hb_assets_error() is "" when every piece was found, or
// names the pieces that were missing -- the rest is still usable); 0 = loading or
// not started; -1 = nothing usable could be loaded (hb_assets_error() says why).
// All returned pointers stay valid for the process lifetime. Thread-safe.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Starts loading once on a background thread; later calls do nothing.
// vfs_root NULL/"" -> getenv("PS3_VFS_ROOT"). lang e.g. "en" (NULL/"" -> "en");
// falls back to "en" per file when that language's files are missing.
void hb_assets_start(const char* vfs_root, const char* lang);
int hb_assets_ready(void);
const char* hb_assets_error(void);

// btico01: 768x512 RGBA8, straight alpha, bytes R,G,B,A. 30x30 cells, 25 columns x
// 17 rows; cell i at x = (i % 25) * 30, y = (i / 25) * 30. NULL until ready.
const uint8_t* hb_assets_atlas(int* w, int* h);

// UTF-8, raw (markup such as [ico_attr_s], {CHARA_NAME}, literal "\n" kept).
// NULL when unknown or not ready.
const char* hb_assets_skill_name(uint32_t text_id);  // battle_text key 201, singular
const char* hb_assets_skill_desc(uint32_t text_id);  // battle_text key 101
const char* hb_assets_log_text(uint32_t log_key);    // battle_log 110 -> battle_log_text 101
const char* hb_assets_menu_text(uint32_t id);        // main_menu_text key 101

// Test helper: synchronous load (same code path as the thread) from an explicit
// root. Returns 1 on success (ready == 1). If already loaded, returns 1 at once.
int hb_assets_load_now(const char* vfs_root, const char* lang);

#ifdef __cplusplus
}
#endif
