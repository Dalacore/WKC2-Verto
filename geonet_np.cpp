// geonet_np.cpp -- the PSN pieces WKC2's GeoNet sign-in needs, for the native port.
//
// On a PS3 the game signs in to GeoNet with a PSN ticket: sceNpManagerRequestTicket, then the
// GOT_TICKET manager event, then sceNpManagerGetTicket, and the raw ticket goes to the Medius
// server inside MediusTicketLoginRequest. The server (Horizon MAS) reads the account name out of
// that ticket (online id at ticket+84, service id at ticket+136 -- the NP ticket 2.1 layout, the
// same one RPCN issues to RPCS3). The SDK has none of the ticket calls, and it reports the NP
// manager OFFLINE unless WK2D's own matching server is configured.
//
// Active only when WKC2_GEONET=1. Then:
//   - the NP manager reports ONLINE, and a registered manager callback gets the ONLINE event;
//   - sceNpManagerRequestTicket builds an unsigned 2.1 ticket for the online id
//     (PS3_NP_ONLINE_ID) and service id, then posts GOT_TICKET; GetTicket / GetTicketParam
//     read it back;
//   - sceNpManagerGetEntitlementById reports owned what the server's sign-in reply lists
//     (WKC2_ENTITLEMENTS; the test server grants the same 13 items as the RPCS3 fork used with GeoNet), with the
//     fork's record (ms since 1970 local, rolling 30-day expiry, consumable, stock 9). Without this
//     file the NID is unresolved, which answers CELL_OK and makes EVERY entitlement look owned
//     with an all-zero record;
//   - cellHttpUtilBase64Encoder (the SDK misspells it, so it never resolved: empty b_auth_code);
//   - sceNpManagerGetNetworkTime and sceNpManagerGetAccountRegion answer (unresolved, they
//     returned CELL_OK and left the game's buffers unwritten).
// With WKC2_GEONET unset nothing here is registered and the game stays offline as before -- except
// (WKC local, dlc extras) sceNpManagerGetEntitlementById, now always answered through System > DLC & Extras,
// and the session consumption of Online Items counted from sceNpManagerRequestTicket's consumedCount.
#include "ppu_recomp.h"
#include "ps3emu/nid.h"
#include "dlc_extras.h"   // WKC local (dlc extras)
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <map>   // WKC local (dlc extras)
#include <string>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")
#endif

extern "C" {
extern uint8_t* vm_base;
void ps3_hle_register_ctx(uint32_t, const char*, void (*)(ppu_context*));
int32_t cellSysutilQueueGuestCallbackArgs(uint32_t opd, const uint64_t args[8]);
const char* np_psnr_online_id(void);
const char* net_hostmap_apply(const char* host, char* buf, size_t buflen);
}

namespace {
constexpr uint32_t np_invalid_argument = 0x8002aa03, np_id_not_found = 0x8002aa06,
                   np_invalid_state = 0x8002aa0a;
constexpr int32_t status_online = 3;
constexpr int32_t event_got_ticket = 255;   // SCE_NP_MANAGER_EVENT_GOT_TICKET

std::mutex mutex;
uint32_t manager_cb = 0, manager_cb_arg = 0;
std::vector<uint8_t> ticket;

uint32_t arg(ppu_context* c, unsigned i) { return uint32_t(c->gpr[3 + i]); }
void result(ppu_context* c, uint32_t v) { c->gpr[3] = uint64_t(int64_t(int32_t(v))); }
void w32(uint32_t a, uint32_t v) { for (unsigned i = 0; i < 4; ++i) vm_base[a + i] = uint8_t(v >> (24 - 8 * i)); }
void w64(uint32_t a, uint64_t v) { w32(a, uint32_t(v >> 32)); w32(a + 4, uint32_t(v)); }
std::string guest_str(uint32_t a, size_t max) {
    std::string s;
    if (!a) return s;
    for (size_t i = 0; i < max && vm_base[a + i]; ++i) s.push_back(char(vm_base[a + i]));
    return s;
}
uint64_t unix_ms() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}
const char* online_id() { const char* id = np_psnr_online_id(); return id && *id ? id : "PS3Player"; }
uint64_t account_id(const char* id) {   // stable per name (FNV-1a), never 0
    uint64_t h = 1469598103934665603ull;
    for (; *id; ++id) h = (h ^ uint8_t(*id)) * 1099511628211ull;
    return h ? h : 1;
}

// ---- the ticket: NP ticket 2.1, the layout RPCN issues. Big-endian; each item is
// [type u16][length u16][data]. Offsets (from the ticket start) the server relies on:
// online id data at 84, service id data at 136.
struct Writer {
    std::vector<uint8_t> b;
    void u16(uint16_t v) { b.push_back(uint8_t(v >> 8)); b.push_back(uint8_t(v)); }
    void u32(uint32_t v) { u16(uint16_t(v >> 16)); u16(uint16_t(v)); }
    void u64(uint64_t v) { u32(uint32_t(v >> 32)); u32(uint32_t(v)); }
    void item(uint16_t type, const void* data, uint16_t len) {
        u16(type); u16(len);
        const uint8_t* p = static_cast<const uint8_t*>(data);
        b.insert(b.end(), p, p + len);
    }
    void fixed(uint16_t type, const std::string& s, uint16_t len) {
        std::vector<uint8_t> v(len, 0);
        memcpy(v.data(), s.data(), s.size() < len ? s.size() : len - 1u);
        item(type, v.data(), len);
    }
};
enum : uint16_t { t_u32 = 1, t_u64 = 2, t_string = 4, t_time = 7, t_binary = 8 };

std::vector<uint8_t> build_ticket(const std::string& service_id) {
    const char* id = online_id();
    const uint64_t now = unix_ms();
    Writer body;
    uint8_t serial[20] = {};
    const uint64_t s = account_id(id) ^ now;
    for (int i = 0; i < 8; ++i) serial[i] = uint8_t(s >> (56 - 8 * i));
    body.item(t_binary, serial, sizeof serial);                    // serial id
    { uint8_t v[4] = {0, 0, 1, 0}; body.item(t_u32, v, 4); }       // issuer id 0x100
    { Writer t; t.u64(now); body.item(t_time, t.b.data(), 8); }    // issued
    { Writer t; t.u64(now + 10ull * 60 * 1000); body.item(t_time, t.b.data(), 8); }   // expires (+10 min)
    { Writer t; t.u64(account_id(id)); body.item(t_u64, t.b.data(), 8); }             // account id
    body.fixed(t_string, id, 0x20);                                // online id      (data @ 84)
    body.fixed(t_binary, "us", 4);                                 // region
    body.fixed(t_string, "un", 4);                                 // domain
    body.fixed(t_binary, service_id, 0x18);                        // service id     (data @ 136)
    { uint8_t v[4] = {}; body.item(t_u32, v, 4); }                 // status
    Writer footer;                                                  // unsigned: the server does not check
    footer.fixed(t_binary, "WKCN", 4);                             // cipher id
    { uint8_t sig[56] = {}; footer.item(t_binary, sig, sizeof sig); }

    Writer out;
    out.u32(0x21010000);                                           // version 2.1
    const uint32_t size = uint32_t(4 + body.b.size() + 4 + footer.b.size());
    out.u32(size);
    out.u16(0x3000); out.u16(uint16_t(body.b.size()));   out.b.insert(out.b.end(), body.b.begin(), body.b.end());
    out.u16(0x3002); out.u16(uint16_t(footer.b.size())); out.b.insert(out.b.end(), footer.b.begin(), footer.b.end());
    return out.b;
}

// ---- handlers
void get_status(ppu_context* c) {
    if (arg(c, 0)) w32(arg(c, 0), uint32_t(status_online));
    result(c, 0);
}
void register_callback(ppu_context* c) {
    {
        std::lock_guard lock(mutex);
        manager_cb = arg(c, 0); manager_cb_arg = arg(c, 1);
    }
    if (arg(c, 0)) {
        const uint64_t a[8] = { uint64_t(uint32_t(status_online)), 0, arg(c, 1), 0, 0, 0, 0, 0 };
        cellSysutilQueueGuestCallbackArgs(arg(c, 0), a);
    }
    printf("[geonet] NP manager callback registered (ONLINE as \"%s\")\n", online_id());
    result(c, 0);
}
void unregister_callback(ppu_context* c) {
    std::lock_guard lock(mutex);
    manager_cb = 0; manager_cb_arg = 0;
    result(c, 0);
}
// sceNpManagerRequestTicket(const SceNpId*, const char* serviceId, const void* cookie,
//                           size_t cookieSize, const char* entitlementId, u32 consumedCount)
// WKC local (dlc extras): consumption. Using an Online Item (Makeover / Prism / Skill-Reset ticket) requests a
// ticket WITH entitlementId + consumedCount (func_00129104 at 0x00129220), then the consume tick (func_0012A258)
// re-reads the entitlement and waits until remaining_count FALLS (0x0012A3D0). With a constant stock it never
// falls and the menu waits forever. So count what this session consumed and report stock - consumed. Nothing is
// written anywhere: every start begins at the full stock again (the RPCS3 fork's unlimited tickets, minus the hang).
std::string ent_code(const std::string& id);   // (below)
std::map<std::string, uint32_t> consumed;   // entitlement code -> consumed this session (under `mutex`)
void request_ticket(ppu_context* c) {
    const std::string service = guest_str(arg(c, 1), 0x18);
    if (service.empty()) { result(c, np_invalid_argument); return; }
    if (const uint32_t ent_ea = arg(c, 4), count = arg(c, 5); ent_ea && count) {
        const std::string ent = guest_str(ent_ea, 32);
        std::lock_guard lock(mutex);
        consumed[ent_code(ent)] += count;
        printf("[geonet] consume %u of %s (this session: %u)\n", count, ent.c_str(), consumed[ent_code(ent)]);
    }
    uint32_t cb, cb_arg; size_t size;
    {
        std::lock_guard lock(mutex);
        ticket = build_ticket(service);
        cb = manager_cb; cb_arg = manager_cb_arg; size = ticket.size();
    }
    printf("[geonet] ticket for \"%s\" / %s (%zu bytes)\n", online_id(), service.c_str(), size);
    if (cb) {
        const uint64_t a[8] = { uint64_t(uint32_t(event_got_ticket)), uint64_t(size), cb_arg, 0, 0, 0, 0, 0 };
        cellSysutilQueueGuestCallbackArgs(cb, a);
    }
    result(c, 0);
}
// sceNpManagerGetTicket(void* buffer, u32* bufferSize)
void get_ticket(ppu_context* c) {
    const uint32_t buf = arg(c, 0), size_ptr = arg(c, 1);
    if (!size_ptr) { result(c, np_invalid_argument); return; }
    std::lock_guard lock(mutex);
    if (ticket.empty()) { result(c, np_invalid_state); return; }
    const uint32_t have = uint32_t(vm_base[size_ptr]) << 24 | uint32_t(vm_base[size_ptr + 1]) << 16 |
                          uint32_t(vm_base[size_ptr + 2]) << 8 | vm_base[size_ptr + 3];
    w32(size_ptr, uint32_t(ticket.size()));
    if (!buf) { result(c, 0); return; }
    if (have < ticket.size()) { result(c, np_invalid_argument); return; }
    memcpy(vm_base + buf, ticket.data(), ticket.size());
    result(c, 0);
}
// sceNpManagerGetTicketParam(s32 paramId, SceNpTicketParam* param) -- param is a 256-byte union
void get_ticket_param(ppu_context* c) {
    const int32_t id = int32_t(arg(c, 0));
    const uint32_t p = arg(c, 1);
    if (!p || id < 0 || id > 11) { result(c, np_invalid_argument); return; }
    std::lock_guard lock(mutex);
    if (ticket.size() < 168) { result(c, np_invalid_state); return; }
    memset(vm_base + p, 0, 256);
    // data offsets of the body items in build_ticket's layout
    static const uint32_t at[] = { 16, 40, 48, 60, 72, 84, 120, 128, 136, 164 };
    static const uint32_t len[] = { 20, 4, 8, 8, 8, 32, 4, 4, 24, 4 };
    if (id <= 9) {
        uint32_t n = len[id];
        if (id == 5) n = 16;   // SceNpOnlineId: 16 chars + terminator (already zeroed)
        memcpy(vm_base + p, ticket.data() + at[id], n);
    }
    printf("[geonet] ticket param %d\n", id);
    result(c, 0);
}
// sceNpManagerGetEntitlementById(const char* entId, SceNpEntitlement* ent)
// SceNpEntitlement: id[32] | created u64 | expire u64 | type u32 | remaining s32 | consumed u32 | pad[4]
// Same record as the RPCS3 fork used with GeoNet (rpcs3 Emu/Cell/Modules/sceNp.cpp, entitlement_config.h):
// SceNpTime is MILLISECONDS since 1970 (the title renders it with cellRtcTickAddSeconds(1970, t/1000)
// and computes days left as (expire - created) / 86400000), shifted into local time; a rolling
// 30-day window (expire = now + 30 days, so "Good Until" tracks the calendar); type consumable;
// stock 9; consumed 0. Matching is on the code after the last '-' (CR0002), like the fork.
int64_t local_now_ms() {
    const time_t t = time(nullptr);
    struct tm lt {};
#ifdef _WIN32
    localtime_s(&lt, &t);
    const int64_t offset_s = int64_t(_mkgmtime(&lt)) - int64_t(t);
#else
    localtime_r(&t, &lt);
    const int64_t offset_s = int64_t(timegm(&lt)) - int64_t(t);
#endif
    return int64_t(unix_ms()) + offset_s * 1000;
}
std::string ent_code(const std::string& id) {
    const size_t dash = id.rfind('-');
    return dash == std::string::npos ? id : id.substr(dash + 1);
}
void get_entitlement(ppu_context* c) {
    const std::string ent = guest_str(arg(c, 0), 32);
    if (!arg(c, 0)) { result(c, np_invalid_argument); return; }
    if (ent.empty() || !arg(c, 1)) { result(c, np_id_not_found); return; }
    // The server is the store: the sign-in screen puts the account's entitlements in
    // WKC2_ENTITLEMENTS (comma separated full ids). Without it (research probes) only the GeoNet Licence.
    // WKC local (dlc extras): and the player's own switches (System > DLC & Extras, dlc-extras.ini) --
    // offline the switch alone decides; signed in, the switch AND the server's list (the Geonet Licence:
    // the server alone). Re-read on every query, like the RPCS3 fork's entitlements.yml.
    const char* geonet_on = std::getenv("WKC2_GEONET");
    const bool geonet = geonet_on && *geonet_on == '1';
    const bool owned = wkc::dlc::entitlement_owned(wkc::dlc::current(), ent, geonet, std::getenv("WKC2_ENTITLEMENTS"));
    printf("[geonet] entitlement %s -> %s\n", ent.c_str(), owned ? "OWNED" : "not owned");
    if (!owned) { result(c, np_id_not_found); return; }
    const uint32_t e = arg(c, 1);
    const int64_t now = local_now_ms();
    memset(vm_base + e, 0, 64);
    memcpy(vm_base + e, ent.data(), ent.size() < 32 ? ent.size() : 32);
    w64(e + 32, uint64_t(now));                                   // created_date
    w64(e + 40, uint64_t(now + 30ll * 24 * 60 * 60 * 1000));      // expire_date (rolling 30 days)
    w32(e + 48, 1);                                               // SCE_NP_ENTITLEMENT_TYPE_CONSUMABLE
    uint32_t used = 0;                                            // WKC local (dlc extras): this session's consumption
    { std::lock_guard lock(mutex); if (auto it = consumed.find(ent_code(ent)); it != consumed.end()) used = it->second; }
    w32(e + 52, used >= 9 ? 0u : 9u - used);                      // remaining_count (fork's stock 9, minus consumed)
    w32(e + 56, used);                                            // consumed_count
    result(c, 0);
}
// sceNpUtilCmpNpId(SceNpId*, SceNpId*): RPCS3 (np_helpers.cpp is_same_npid) compares only the 16-char
// handle; the SDK compared all 36 bytes, so an NpId the game built from a name (zero opt/reserved)
// never matched the one from the ticket. 0 = same, SCE_NP_UTIL_ERROR_NOT_MATCH otherwise.
void np_util_cmp_npid(ppu_context* c) {
    const uint32_t a = arg(c, 0), b = arg(c, 1);
    if (!a || !b) { result(c, 0x8002ab01u); return; }
    result(c, strncmp(reinterpret_cast<const char*>(vm_base + a), reinterpret_cast<const char*>(vm_base + b), 16) == 0
                  ? 0u : 0x8002ab0fu);
}
// sceNpLookupNpIdAsync(transId, const SceNpOnlineId*, SceNpId* out, prio, option): unresolved before (the
// out NpId was never written). RPCS3: the NpId is the online id as its handle, the rest zero.
void np_lookup_npid_async(ppu_context* c) {
    const uint32_t online = arg(c, 1), out = arg(c, 2), option = arg(c, 4);
    if (!online || !out) { result(c, 0x8002a1a1u); return; }   // SCE_NP_COMMUNITY_ERROR_INSUFFICIENT_ARGUMENT
    if (option) { result(c, 0x8002a104u); return; }            // SCE_NP_COMMUNITY_ERROR_INVALID_ARGUMENT
    memset(vm_base + out, 0, 36);
    memcpy(vm_base + out, vm_base + online, 16);
    result(c, 0);
}
// cellHttpUtilBase64Encoder(char* out, const void* in, u32 len). The SDK spells it
// "cellHttpUtilBase64Encode", so the game's import (NID 0x83FAA354) never resolved, answered CELL_OK
// and wrote nothing: every GeoNet request went out with an EMPTY b_auth_code (func_00133210 encodes
// a 32-byte session hash and then swaps '='->'_', '+'->'-', '/'->'*'). Standard base64, '=' padded,
// NUL terminated, like the firmware's libhttp that RPCS3 runs.
void http_base64_encoder(ppu_context* c) {
    const uint32_t out = arg(c, 0), in = arg(c, 1), len = arg(c, 2);
    if (!in || !len) { result(c, 0x80711003u); return; }   // CELL_HTTP_UTIL_ERROR_NO_STRING
    if (!out) { result(c, 0x80711002u); return; }           // CELL_HTTP_UTIL_ERROR_NO_BUFFER
    static const char tab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::vector<uint8_t> src(vm_base + in, vm_base + in + len);
    uint32_t pos = 0;
    for (uint32_t i = 0; i < len; i += 3) {
        uint32_t n = uint32_t(src[i]) << 16;
        if (i + 1 < len) n |= uint32_t(src[i + 1]) << 8;
        if (i + 2 < len) n |= src[i + 2];
        vm_base[out + pos++] = uint8_t(tab[(n >> 18) & 63]);
        vm_base[out + pos++] = uint8_t(tab[(n >> 12) & 63]);
        vm_base[out + pos++] = uint8_t(i + 1 < len ? tab[(n >> 6) & 63] : '=');
        vm_base[out + pos++] = uint8_t(i + 2 < len ? tab[n & 63] : '=');
    }
    vm_base[out + pos] = 0;
    result(c, 0);
}
// sceNpManagerGetNetworkTime(CellRtcTick*)
void get_network_time(ppu_context* c) {
    if (!arg(c, 0)) { result(c, np_invalid_argument); return; }
    w64(arg(c, 0), unix_ms() * 1000ull + 62135596800000000ull);
    result(c, 0);
}
// sceNpManagerGetAccountRegion(SceNpCountryCode*, s32* language)
void get_account_region(ppu_context* c) {
    if (const uint32_t cc = arg(c, 0)) { vm_base[cc] = 'u'; vm_base[cc + 1] = 's'; vm_base[cc + 2] = 0; vm_base[cc + 3] = 0; }
    if (const uint32_t lang = arg(c, 1)) w32(lang, 1);   // CELL_SYSUTIL_LANG_ENGLISH
    result(c, 0);
}
// sceNpLookupTitleSmallStorageAsync(transId, data, maxSize, u32* contentLength, prio, option)
// Title Small Storage: the ~103 content bits behind online quests, recipes, the diorama shop and the
// geoforge rotation (wkc_server docs/geonet_deep/49, 50). Fetched from the GeoNet server's /np/tss.bin
// (what the RPCS3 fork used with GeoNet does); handed over only when the server says it is the encrypted blob the
// game expects and it fits. Anything else = RPCS3's default: nothing (contentLength 0). Unresolved,
// this call left contentLength unwritten and the online session gave up ("Connection to GeoNet failed").
void title_small_storage(ppu_context* c) {
    const uint32_t data = arg(c, 1), max = arg(c, 2), len_ptr = arg(c, 3);
    if (data && max) memset(vm_base + data, 0, max);
    uint32_t got = 0;
#ifdef _WIN32
    char mapped[256];
    const char* host = net_hostmap_apply("shirokishius.ps3.online.scea.com", mapped, sizeof mapped);
    std::wstring whost(host, host + strlen(host));
    HINTERNET se = WinHttpOpen(L"WKC2-PC/1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    HINTERNET co = se ? WinHttpConnect(se, whost.c_str(), 10095, 0) : nullptr;
    HINTERNET rq = co ? WinHttpOpenRequest(co, L"GET", L"/np/tss.bin", nullptr, nullptr, nullptr, 0) : nullptr;
    if (se) WinHttpSetTimeouts(se, 3000, 3000, 5000, 5000);
    if (rq && WinHttpSendRequest(rq, nullptr, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(rq, nullptr)) {
        wchar_t enc[8] = L""; DWORD el = sizeof enc;
        const bool encrypted = WinHttpQueryHeaders(rq, WINHTTP_QUERY_CUSTOM, L"X-WKC-TSS-Encrypted", enc, &el,
                                                   WINHTTP_NO_HEADER_INDEX) && enc[0] == L'1';
        std::vector<uint8_t> body; DWORD n = 0;
        while (WinHttpQueryDataAvailable(rq, &n) && n) {
            std::vector<uint8_t> chunk(n); DWORD r = 0;
            if (!WinHttpReadData(rq, chunk.data(), n, &r)) break;
            body.insert(body.end(), chunk.begin(), chunk.begin() + r);
        }
        if (encrypted && !body.empty() && body.size() <= max && data) {
            memcpy(vm_base + data, body.data(), body.size()); got = uint32_t(body.size());
        }
        printf("[geonet] TSS from %s: %zu bytes, %s -> giving the game %u\n", host, body.size(),
               encrypted ? "encrypted" : "not encrypted", got);
    } else printf("[geonet] TSS: server not reached -> giving the game nothing\n");
    if (rq) WinHttpCloseHandle(rq); if (co) WinHttpCloseHandle(co); if (se) WinHttpCloseHandle(se);
#endif
    if (len_ptr) w32(len_ptr, got);
    result(c, 0);
}
}  // namespace

extern "C" void cellHttp_register_real_names(void);
extern "C" void wkc2_register_geonet_tus(void);       // geonet_tus.cpp: TUS slots (GeoNet token)   // SDK cellHttp.c (apply_local_sdk_fixes.py fix 18)

extern "C" void wkc2_register_geonet_np(void) {
    // The real libhttp names (request headers, status code, content length, user agent) are always
    // bound: unresolved, they answered CELL_OK and wrote nothing.
    cellHttp_register_real_names();
    ps3_hle_register_ctx(ps3_compute_nid("cellHttpUtilBase64Encoder"), "cellHttpUtilBase64Encoder", http_base64_encoder);
    ps3_hle_register_ctx(ps3_compute_nid("sceNpUtilCmpNpId"), "sceNpUtilCmpNpId", np_util_cmp_npid);
    ps3_hle_register_ctx(ps3_compute_nid("sceNpLookupNpIdAsync"), "sceNpLookupNpIdAsync", np_lookup_npid_async);
    // WKC local (dlc extras): entitlements are answered offline too (System > DLC & Extras). Unresolved,
    // the NID faked CELL_OK with an unwritten record.
    ps3_hle_register_ctx(ps3_compute_nid("sceNpManagerGetEntitlementById"), "sceNpManagerGetEntitlementById", get_entitlement);
    const char* on = std::getenv("WKC2_GEONET");
    if (!on || *on != '1') return;
    struct Binding { const char* name; void (*fn)(ppu_context*); };
    const Binding bindings[] = {
        {"sceNpManagerGetStatus", get_status},
        {"sceNpManagerRegisterCallback", register_callback},
        {"sceNpManagerUnregisterCallback", unregister_callback},
        {"sceNpManagerRequestTicket", request_ticket},
        {"sceNpManagerGetTicket", get_ticket},
        {"sceNpManagerGetTicketParam", get_ticket_param},
        {"sceNpManagerGetNetworkTime", get_network_time},
        {"sceNpManagerGetAccountRegion", get_account_region},
        {"sceNpLookupTitleSmallStorageAsync", title_small_storage},
    };
    for (const auto& b : bindings) ps3_hle_register_ctx(ps3_compute_nid(b.name), b.name, b.fn);
    wkc2_register_geonet_tus();
    printf("[geonet] PSN sign-in for GeoNet ON as \"%s\"\n", online_id());
}
