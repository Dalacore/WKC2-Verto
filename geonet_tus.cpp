// geonet_tus.cpp -- Sony "Title User Storage" (sceNpTus) for the PC version's GeoNet.
//
// WKC2 keeps its GeoNet token in TUS data slot 1 and a GeoNet profile blob in slot 2
// (wkc_server docs/geonet_deep/15_auth_identity.md §2). On a PS3 / under RPCS3 that storage is
// Sony's / RPCN's; the native SDK had none of the calls the game imports, so every TUS request
// "succeeded" with nothing in it. Here the slots are files, one folder per account:
//     <working dir>\gamedata\tus\<online id>\<communication id>\slot<N>.bin
// and when slot 1 is empty but the GeoNet server says this account already has a GeoNet home
// (WKC2_GEONET_TOKEN, from the sign-in screen), slot 1 is rebuilt from that token -- the game's
// own container (SHA-1 header + Blowfish-ECB, key from the game's seed), so the game finds a
// token, takes the returning-player path and lands on its existing home instead of registering
// a new one. Empty slots answer 0x8002A44A, which the game's TUS pump (0x148D80) reads as "no data".
// Registered by geonet_np.cpp when WKC2_GEONET=1.
#include "ppu_recomp.h"
#include "ps3emu/nid.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

extern "C" {
extern uint8_t* vm_base;
void ps3_hle_register_ctx(uint32_t, const char*, void (*)(ppu_context*));
const char* np_psnr_online_id(void);
}

namespace {
constexpr uint32_t tus_data_not_found = 0x8002A44A;
constexpr uint32_t blowfish_table = 0x011AF3A0;   // P-array (18) + S-boxes (4x256), big-endian words
constexpr uint32_t seed_pool = 0x0141A670;        // where *(TOC-0x68EC) points (doc 15 §2.4)
constexpr uint32_t seed_slot = 0x013F2F6C;        // TOC-0x68EC: the pointer the game keys TUS blobs with

struct Trans { int32_t result = 0; bool done = false; int32_t title = 0; };
std::mutex mutex;
std::map<int32_t, Trans> transactions;
std::map<int32_t, std::string> titles;   // title ctx -> communication id ("NPWR01681_00")
int32_t next_title = 1, next_trans = 1;

uint32_t arg(ppu_context* c, unsigned i) { return uint32_t(c->gpr[3 + i]); }
void result(ppu_context* c, uint32_t v) { c->gpr[3] = uint64_t(int64_t(int32_t(v))); }
uint32_t r32(uint32_t a) { return uint32_t(vm_base[a]) << 24 | uint32_t(vm_base[a + 1]) << 16 | uint32_t(vm_base[a + 2]) << 8 | vm_base[a + 3]; }
void w32(uint32_t a, uint32_t v) { for (unsigned i = 0; i < 4; ++i) vm_base[a + i] = uint8_t(v >> (24 - 8 * i)); }
void w64(uint32_t a, uint64_t v) { w32(a, uint32_t(v >> 32)); w32(a + 4, uint32_t(v)); }
const char* online_id() { const char* id = np_psnr_online_id(); return id && *id ? id : "PS3Player"; }
uint64_t rtc_now() {
    return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count()) + 62135596800000000ull;
}
// TUS storage is per communication id: WKC2 keeps its GeoNet profile and its token both in slot 1,
// under two different title contexts (measured 2026-11-25).
std::string trans_comm(int32_t trans) {
    auto t = transactions.find(trans);
    if (t == transactions.end()) return "unknown";
    auto c = titles.find(t->second.title);
    return c != titles.end() ? c->second : "unknown";
}
std::filesystem::path slot_path(const std::string& comm, uint32_t slot) {
    return std::filesystem::current_path() / "gamedata" / "tus" / online_id() / comm / ("slot" + std::to_string(slot) + ".bin");
}
bool read_file(const std::filesystem::path& p, std::vector<uint8_t>& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}
void write_file(const std::filesystem::path& p, const uint8_t* d, size_t n) {
    std::error_code ec; std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc); f.write(reinterpret_cast<const char*>(d), std::streamsize(n));
}

// ---- SHA-1
struct Sha1 {
    uint32_t h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    static uint32_t rol(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
    void block(const uint8_t* p) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i) w[i] = uint32_t(p[4 * i]) << 24 | uint32_t(p[4 * i + 1]) << 16 | uint32_t(p[4 * i + 2]) << 8 | p[4 * i + 3];
        for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6; }
            uint32_t t = rol(a, 5) + f + e + k + w[i]; e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    static std::vector<uint8_t> digest(const uint8_t* d, size_t n) {
        Sha1 s; std::vector<uint8_t> m(d, d + n); m.push_back(0x80);
        while (m.size() % 64 != 56) m.push_back(0);
        const uint64_t bits = uint64_t(n) * 8;
        for (int i = 7; i >= 0; --i) m.push_back(uint8_t(bits >> (8 * i)));
        for (size_t i = 0; i < m.size(); i += 64) s.block(&m[i]);
        std::vector<uint8_t> out(20);
        for (int i = 0; i < 20; ++i) out[i] = uint8_t(s.h[i / 4] >> (24 - 8 * (i % 4)));
        return out;
    }
};

// ---- Blowfish (initial P/S from the game's own table in guest memory)
struct Blowfish {
    uint32_t P[18], S[4][256];
    uint32_t F(uint32_t x) const { return ((S[0][x >> 24] + S[1][(x >> 16) & 255]) ^ S[2][(x >> 8) & 255]) + S[3][x & 255]; }
    void enc(uint32_t& L, uint32_t& R) const {
        for (int i = 0; i < 16; ++i) { L ^= P[i]; R ^= F(L); std::swap(L, R); }
        std::swap(L, R); R ^= P[16]; L ^= P[17];
    }
    void dec(uint32_t& L, uint32_t& R) const {
        for (int i = 17; i > 1; --i) { L ^= P[i]; R ^= F(L); std::swap(L, R); }
        std::swap(L, R); R ^= P[1]; L ^= P[0];
    }
    bool init(const uint8_t* key, size_t len) {
        for (int i = 0; i < 18; ++i) P[i] = r32(blowfish_table + 4u * i);
        for (int b = 0; b < 4; ++b) for (int i = 0; i < 256; ++i) S[b][i] = r32(blowfish_table + 0x48u + 4u * (256u * b + i));
        if (P[0] != 0x243F6A88u || P[1] != 0x85A308D3u) return false;   // not the pi table: wrong address
        for (int i = 0, j = 0; i < 18; ++i) {
            uint32_t k = 0;
            for (int n = 0; n < 4; ++n, j = (j + 1) % int(len)) k = (k << 8) | key[j];
            P[i] ^= k;
        }
        uint32_t L = 0, R = 0;
        for (int i = 0; i < 18; i += 2) { enc(L, R); P[i] = L; P[i + 1] = R; }
        for (int b = 0; b < 4; ++b) for (int i = 0; i < 256; i += 2) { enc(L, R); S[b][i] = L; S[b][i + 1] = R; }
        return true;
    }
};

// slot 1 = encrypt(sha1(plain)[20] | len u32 LE | 0[8] | plain[0x90] | pad8), 0xB0 bytes, in a 0xC2 record
// whose last u16 (big-endian) is that length. plain = token[0x80] | issued_at[0x10] ("YYYYMMDDhhmmss").
bool mint_slot1(const std::string& token, std::vector<uint8_t>& rec) {
    // The game keys its TUS blobs from 16 bytes at *(TOC-0x68EC) (= 0x0141A670). The executable holds
    // "8oQvzb2Wkm14hL0f" there, but by the time GeoNet runs the bytes have been rewritten (measured
    // 2026-11-25: b85d2682 ea5c0781 ...), so use what the game itself will read.
    const uint32_t seed_at = r32(seed_slot);
    if (seed_at != seed_pool) printf("[geonet-tus] note: seed pointer is %08X, not %08X\n", seed_at, seed_pool);
    std::string seed(reinterpret_cast<const char*>(vm_base + seed_at), 16);
    const auto d = Sha1::digest(reinterpret_cast<const uint8_t*>(seed.data()), seed.size());
    uint8_t key[0x38];
    for (int i = 0; i < 0x38; ++i) key[i] = uint8_t(seed[i % 16] ^ d[(i + i / 16) % 20] ^ uint8_t(i));
    Blowfish bf;
    if (!bf.init(key, sizeof key)) { printf("[geonet-tus] Blowfish table not found at %08X\n", blowfish_table); return false; }
    // self-check: the game's decrypt is the textbook one, so enc -> dec must round-trip
    { uint32_t L = 0x01234567, R = 0x89ABCDEF; bf.enc(L, R); bf.dec(L, R); if (L != 0x01234567 || R != 0x89ABCDEF) return false; }

    std::vector<uint8_t> plain(0x90, 0);
    memcpy(plain.data(), token.data(), token.size() < 0x80 ? token.size() : 0x7F);
    std::time_t t = std::time(nullptr); std::tm tm{}; localtime_s(&tm, &t);
    char stamp[16]; snprintf(stamp, sizeof stamp, "%04d%02d%02d%02d%02d%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    memcpy(plain.data() + 0x80, stamp, 14);
    std::vector<uint8_t> blob(0xB0, 0);
    const auto h = Sha1::digest(plain.data(), plain.size());
    memcpy(blob.data(), h.data(), 20);
    blob[0x14] = 0x90; blob[0x15] = 0; blob[0x16] = 0; blob[0x17] = 0;   // payload length, little-endian
    memcpy(blob.data() + 0x20, plain.data(), plain.size());
    for (size_t i = 0; i < blob.size(); i += 8) {
        uint32_t L = uint32_t(blob[i]) << 24 | uint32_t(blob[i + 1]) << 16 | uint32_t(blob[i + 2]) << 8 | blob[i + 3];
        uint32_t R = uint32_t(blob[i + 4]) << 24 | uint32_t(blob[i + 5]) << 16 | uint32_t(blob[i + 6]) << 8 | blob[i + 7];
        bf.enc(L, R);
        for (int n = 0; n < 4; ++n) { blob[i + n] = uint8_t(L >> (24 - 8 * n)); blob[i + 4 + n] = uint8_t(R >> (24 - 8 * n)); }
    }
    rec.assign(0xC2, 0);
    memcpy(rec.data(), blob.data(), blob.size());
    rec[0xC0] = 0x00; rec[0xC1] = 0xB0;
    return true;
}

Trans& new_result(int32_t id, int32_t value) {
    Trans& t = transactions[id]; t.result = value; t.done = true; return t;   // keeps .title
}

// ---- handlers (signatures as in the PS3 SDK / RPCS3)
// sceNpTusCreateTitleCtx(const SceNpCommunicationId*, const SceNpCommunicationPassphrase*, const SceNpId* self)
// SceNpCommunicationId = { char data[9]; char term; u8 num; char dummy; }
void create_title_ctx(ppu_context* c) {
    std::string comm = "unknown";
    if (const uint32_t id = arg(c, 0)) {
        char buf[16];
        snprintf(buf, sizeof buf, "%.9s_%02u", reinterpret_cast<const char*>(vm_base + id), vm_base[id + 10]);
        comm = buf;
        for (char& ch : comm) if (!isalnum((unsigned char)ch) && ch != '_') ch = '_';
    }
    std::lock_guard l(mutex);
    const int32_t t = next_title++;
    titles[t] = comm;
    printf("[geonet-tus] title ctx %d = %s\n", t, comm.c_str());
    result(c, uint32_t(t));
}
void destroy_title_ctx(ppu_context* c) { result(c, 0); }
void create_transaction_ctx(ppu_context* c) {
    std::lock_guard l(mutex); const int32_t id = next_trans++;
    Trans t; t.title = int32_t(arg(c, 0)); transactions[id] = t; result(c, uint32_t(id));
}
void destroy_transaction_ctx(ppu_context* c) { std::lock_guard l(mutex); transactions.erase(int32_t(arg(c, 0))); result(c, 0); }
void abort_transaction(ppu_context* c) { result(c, 0); }
// sceNpTusPollAsync(transId, s32* result): 0 = finished (result written), 1 = still running
void poll_async(ppu_context* c) {
    std::lock_guard l(mutex);
    auto it = transactions.find(int32_t(arg(c, 0)));
    { static int n = 0; if (n++ < 40) printf("[geonet-tus] PollAsync(%d) -> result %d\n", int32_t(arg(c, 0)),
                                             it != transactions.end() ? it->second.result : -12345); }
    if (arg(c, 1)) w32(arg(c, 1), it != transactions.end() ? uint32_t(it->second.result) : 0u);
    result(c, 0);
}
// sceNpTusSetDataAsync(transId, targetNpId, slotId, totalSize, sendSize, data, info, infoStructSize, option)
void set_data_async(ppu_context* c) {
    printf("[geonet-tus] SetDataAsync args r3..r10: %08X %08X %08X %08X %08X %08X %08X %08X\n",
           arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3), arg(c, 4), arg(c, 5), arg(c, 6), arg(c, 7));
    const uint32_t slot = arg(c, 2), size = arg(c, 4), data = arg(c, 5);
    std::string comm; { std::lock_guard l(mutex); comm = trans_comm(int32_t(arg(c, 0))); }
    if (data && size) write_file(slot_path(comm, slot), vm_base + data, size);
    printf("[geonet-tus] SetData slot %u: %u of %u bytes, info %08X/%u (%s)\n", slot, size, arg(c, 3), arg(c, 6), arg(c, 7), online_id());
    std::lock_guard l(mutex); new_result(int32_t(arg(c, 0)), 0); result(c, 0);
}
// sceNpTusGetDataAsync(transId, targetNpId, slotId, dataStatus, dataStatusSize, data, recvSize, option)
void get_data_async(ppu_context* c) {
    printf("[geonet-tus] GetDataAsync args r3..r10: %08X %08X %08X %08X %08X %08X %08X %08X\n",
           arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3), arg(c, 4), arg(c, 5), arg(c, 6), arg(c, 7));
    const int32_t id = int32_t(arg(c, 0));
    const uint32_t slot = arg(c, 2), status = arg(c, 3), status_size = arg(c, 4), data = arg(c, 5), recv = arg(c, 6);
    std::vector<uint8_t> bytes;
    std::string comm; { std::lock_guard l(mutex); comm = trans_comm(id); }
    bool have = read_file(slot_path(comm, slot), bytes) && !bytes.empty();
    if (!have && slot == 1 && recv == 0xC2) {   // the token record (0xC2); the profile read asks for 0x7BE
        const char* token = std::getenv("WKC2_GEONET_TOKEN");
        if (token && *token && mint_slot1(token, bytes)) {
            write_file(slot_path(comm, 1), bytes.data(), bytes.size());
            have = true;
            printf("[geonet-tus] slot 1 rebuilt from the server's GeoNet token (%s)\n", online_id());
        }
    }
    if (status && status_size) memset(vm_base + status, 0, status_size);
    std::lock_guard l(mutex);
    if (!have) {
        printf("[geonet-tus] GetData slot %u (recv %u, status %u): no data (%s)\n", slot, recv, status_size, online_id());
        new_result(id, int32_t(tus_data_not_found)); result(c, 0); return;
    }
    const uint32_t n = uint32_t(bytes.size()) < recv ? uint32_t(bytes.size()) : recv;
    if (data && n) memcpy(vm_base + data, bytes.data(), n);
    if (status && status_size >= 0x5C) {
        // SceNpTusDataStatus: ownerId(SceNpId, 36) | hasData s32 @0x24 | lastChangedDate @0x28 |
        // lastChangedAuthorId(SceNpId) @0x30 | data ptr @0x54 | dataSize @0x58 | info...
        const char* who = online_id();
        memcpy(vm_base + status, who, strnlen(who, 16));
        w32(status + 0x24, 1);
        w64(status + 0x28, rtc_now());
        memcpy(vm_base + status + 0x30, who, strnlen(who, 16));
        w32(status + 0x54, data);
        w32(status + 0x58, uint32_t(bytes.size()));
    }
    printf("[geonet-tus] GetData slot %u (recv %u, status %u): %zu bytes (%s)\n", slot, recv, status_size, bytes.size(), online_id());
    new_result(id, int32_t(n)); result(c, 0);
}
// sceNpTusDeleteMultiSlotDataAsync(transId, targetNpId, slotIdArray, arrayNum, option)
void delete_multi_slot_data_async(ppu_context* c) {
    const uint32_t arr = arg(c, 2), num = arg(c, 3);
    for (uint32_t i = 0; arr && i < num && i < 64; ++i) {
        std::string comm; { std::lock_guard l(mutex); comm = trans_comm(int32_t(arg(c, 0))); }
        std::error_code ec; std::filesystem::remove(slot_path(comm, r32(arr + 4 * i)), ec);
        printf("[geonet-tus] DeleteData slot %u (%s)\n", r32(arr + 4 * i), online_id());
    }
    std::lock_guard l(mutex); new_result(int32_t(arg(c, 0)), 0); result(c, 0);
}
}  // namespace

extern "C" void wkc2_register_geonet_tus(void) {
    struct Binding { const char* name; void (*fn)(ppu_context*); };
    const Binding bindings[] = {
        {"sceNpTusCreateTitleCtx", create_title_ctx},
        {"sceNpTusDestroyTitleCtx", destroy_title_ctx},
        {"sceNpTusCreateTransactionCtx", create_transaction_ctx},
        {"sceNpTusDestroyTransactionCtx", destroy_transaction_ctx},
        {"sceNpTusAbortTransaction", abort_transaction},
        {"sceNpTusPollAsync", poll_async},
        {"sceNpTusSetDataAsync", set_data_async},
        {"sceNpTusGetDataAsync", get_data_async},
        {"sceNpTusDeleteMultiSlotDataAsync", delete_multi_slot_data_async},
    };
    for (const auto& b : bindings) ps3_hle_register_ctx(ps3_compute_nid(b.name), b.name, b.fn);
}
