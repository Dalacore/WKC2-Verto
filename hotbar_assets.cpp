// WKC local (hotbar P4): reads the battle icon atlas and game text from the user's
// installed WKC2 files (PSARC -> HPK -> p3img/p3igg, cfg.bin). See hotbar_assets.h.
//
// Formats (all big-endian) follow the engine readers in wkc_engine/engine/src/fmt
// (discarc.cpp Psarc, inflate.cpp, hpk.cpp, cfgbin.cpp, tex.cpp decode_atlas), adapted
// here to read only the TOC plus the blocks that cover the wanted bytes, so a 2 GB
// archive costs a few hundred KB of I/O.
#include "hotbar_assets.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

using Bytes = std::vector<uint8_t>;

uint32_t be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
uint16_t be16(const uint8_t* p) { return uint16_t((p[0] << 8) | p[1]); }
uint64_t be40(const uint8_t* p) { return (uint64_t(p[0]) << 32) | be32(p + 1); }

// ---------------------------------------------------------------------------
// DEFLATE (RFC 1951) + zlib wrapper (RFC 1950), adapted from wkc_engine inflate.cpp.
// The Adler-32 is verified: a wrong inflate of the right length must not pass.
// ---------------------------------------------------------------------------
struct Huff {
    int count[16] = {0};
    std::vector<uint16_t> sym;
    bool build(const uint8_t* len, int n) {
        std::fill(count, count + 16, 0);
        for (int i = 0; i < n; i++) count[len[i]]++;
        if (count[0] == n) { sym.clear(); return true; }
        int left = 1;
        for (int l = 1; l < 16; l++) { left = (left << 1) - count[l]; if (left < 0) return false; }
        int offs[16] = {0};
        for (int l = 1; l < 15; l++) offs[l + 1] = offs[l] + count[l];
        sym.assign(size_t(n), 0);
        for (int i = 0; i < n; i++)
            if (len[i]) sym[size_t(offs[len[i]]++)] = uint16_t(i);
        return true;
    }
};

struct Bits {
    const uint8_t* p; size_t n; size_t pos = 0;
    uint32_t buf = 0; int cnt = 0; bool bad = false;
    int bit() {
        if (!cnt) { if (pos >= n) { bad = true; return 0; } buf = p[pos++]; cnt = 8; }
        int b = int(buf & 1); buf >>= 1; cnt--; return b;
    }
    int bits(int k) { int v = 0; for (int i = 0; i < k; i++) v |= bit() << i; return v; }
    int decode(const Huff& h) {
        int code = 0, first = 0, index = 0;
        for (int l = 1; l < 16; l++) {
            code |= bit();
            int c = h.count[l];
            if (code - first < c) {
                size_t s = size_t(index + code - first);
                if (s >= h.sym.size()) break;
                return h.sym[s];
            }
            index += c; first = (first + c) << 1; code <<= 1;
        }
        bad = true;
        return -1;
    }
};

const uint16_t kLenBase[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,
                               67,83,99,115,131,163,195,227,258};
const uint8_t kLenExtra[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
const uint16_t kDistBase[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,
                                769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
const uint8_t kDistExtra[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,
                                12,12,13,13};

bool inflate_codes(Bits& b, const Huff& lit, const Huff& dist, Bytes& out, size_t cap) {
    for (;;) {
        int s = b.decode(lit);
        if (b.bad) return false;
        if (s < 256) { out.push_back(uint8_t(s)); }
        else if (s == 256) { return true; }
        else {
            int i = s - 257;
            if (i >= 29) return false;
            int len = kLenBase[i] + b.bits(kLenExtra[i]);
            int d = b.decode(dist);
            if (b.bad || d < 0 || d >= 30) return false;
            size_t back = size_t(kDistBase[d] + b.bits(kDistExtra[d]));
            if (back > out.size()) return false;
            size_t from = out.size() - back;           // may overlap: byte at a time
            for (int k = 0; k < len; k++) out.push_back(out[from++]);
        }
        if (out.size() > cap) return false;
    }
}

bool inflate_tables(Bits& b, Huff& lit, Huff& dist) {
    int hlit = b.bits(5) + 257, hdist = b.bits(5) + 1, hclen = b.bits(4) + 4;
    if (b.bad || hlit > 286 || hdist > 30) return false;
    static const uint8_t ord[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    uint8_t cl[19] = {0};
    for (int i = 0; i < hclen; i++) cl[ord[i]] = uint8_t(b.bits(3));
    Huff clh;
    if (b.bad || !clh.build(cl, 19)) return false;
    uint8_t lens[320] = {0};
    int i = 0;
    while (i < hlit + hdist) {
        int s = b.decode(clh);
        if (b.bad || s < 0) return false;
        if (s < 16) { lens[i++] = uint8_t(s); continue; }
        uint8_t v = 0; int rep;
        if (s == 16) { if (!i) return false; v = lens[i - 1]; rep = 3 + b.bits(2); }
        else if (s == 17) rep = 3 + b.bits(3);
        else rep = 11 + b.bits(7);
        while (rep-- && i < 320) lens[i++] = v;
        if (b.bad) return false;
    }
    if (i != hlit + hdist) return false;
    return lit.build(lens, hlit) && dist.build(lens + hlit, hdist);
}

bool inflate_zlib(const uint8_t* in, size_t len, Bytes& out, size_t cap) {
    out.clear();
    if (len < 6 || (in[0] & 0x0F) != 8 || ((in[0] << 8) | in[1]) % 31 || (in[1] & 0x20)) return false;
    Bits b{in + 2, len - 2};
    for (;;) {
        int fin = b.bit(), type = b.bits(2);
        if (b.bad) return false;
        if (type == 0) {
            b.cnt = 0; b.buf = 0;
            if (b.pos + 4 > b.n) return false;
            uint16_t l = uint16_t(b.p[b.pos] | (b.p[b.pos + 1] << 8));
            uint16_t nl = uint16_t(b.p[b.pos + 2] | (b.p[b.pos + 3] << 8));
            b.pos += 4;
            if (uint16_t(~l) != nl || b.pos + l > b.n) return false;
            out.insert(out.end(), b.p + b.pos, b.p + b.pos + l);
            b.pos += l;
            if (out.size() > cap) return false;
        } else if (type == 1) {
            uint8_t l[288], d[30];
            std::fill(l, l + 144, uint8_t(8)); std::fill(l + 144, l + 256, uint8_t(9));
            std::fill(l + 256, l + 280, uint8_t(7)); std::fill(l + 280, l + 288, uint8_t(8));
            std::fill(d, d + 30, uint8_t(5));
            Huff lit, dist;
            if (!lit.build(l, 288) || !dist.build(d, 30) || !inflate_codes(b, lit, dist, out, cap)) return false;
        } else if (type == 2) {
            Huff lit, dist;
            if (!inflate_tables(b, lit, dist) || !inflate_codes(b, lit, dist, out, cap)) return false;
        } else {
            return false;
        }
        if (fin) break;
    }
    uint32_t a = 1, s2 = 0;
    for (uint8_t c : out) { a = (a + c) % 65521; s2 = (s2 + a) % 65521; }
    return ((s2 << 16) | a) == be32(in + len - 4);
}

// ---------------------------------------------------------------------------
// File I/O (UTF-8 paths, 64-bit seeks)
// ---------------------------------------------------------------------------
std::FILE* open_file(const std::string& path) {
#ifdef _WIN32
    int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (n <= 0) return nullptr;
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, &w[0], n);
    std::FILE* f = nullptr;
    return _wfopen_s(&f, w.c_str(), L"rb") == 0 ? f : nullptr;
#else
    return std::fopen(path.c_str(), "rb");
#endif
}

bool read_at(std::FILE* f, uint64_t off, void* dst, size_t n) {
#ifdef _WIN32
    if (_fseeki64(f, int64_t(off), SEEK_SET) != 0) return false;
#else
    if (fseeko(f, off_t(off), SEEK_SET) != 0) return false;
#endif
    return std::fread(dst, 1, n, f) == n;
}

char lower_c(char c) { return (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c; }

// Case-insensitive: `name` ends with `suffix` at a path-component boundary.
bool path_suffix(const std::string& name, const std::string& suffix) {
    if (suffix.empty() || name.size() < suffix.size()) return false;
    size_t at = name.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); i++)
        if (lower_c(name[at + i]) != lower_c(suffix[i])) return false;
    return at == 0 || name[at - 1] == '/' || name[at - 1] == '\\';
}

// ---------------------------------------------------------------------------
// PSARC: TOC + manifest in memory, entry bytes read block by block on demand.
// ---------------------------------------------------------------------------
struct PsEntry { std::string name; uint64_t off = 0, size = 0; uint32_t block = 0; };

class Psarc {
public:
    ~Psarc() { if (f_) std::fclose(f_); }

    bool open(const std::string& path, std::string& why) {
        uint8_t h[32];
        bool exists = false;
        for (const std::string& p : {path, path + ".dec"}) {   // .dec = plain decrypted cache
            f_ = open_file(p);
            if (!f_) continue;
            exists = true;
            if (read_at(f_, 0, h, 32) && std::memcmp(h, "PSAR", 4) == 0) break;
            std::fclose(f_);
            f_ = nullptr;
        }
        if (!f_) {
            why = path + (exists ? ": not a plain PSARC (SDAT is not decrypted here)" : ": not found");
            return false;
        }
        uint32_t toc = be32(h + 12), esz = be32(h + 16), n = be32(h + 20);
        bs_ = be32(h + 24);
        if (std::memcmp(h + 8, "zlib", 4) != 0 || esz != 30 || !n || bs_ < 1024 ||
            toc < 32 + uint64_t(n) * 30 || toc > (64u << 20) || (be32(h + 28) & 4)) {
            why = path + ": unsupported PSARC header";
            return false;
        }
        Bytes t(toc - 32);
        if (!read_at(f_, 32, t.data(), t.size())) { why = path + ": short TOC"; return false; }
        std::vector<PsEntry> all(n);
        for (uint32_t i = 0; i < n; i++) {
            const uint8_t* e = &t[size_t(i) * 30];
            all[i].block = be32(e + 16);
            all[i].size = be40(e + 20);
            all[i].off = be40(e + 25);
        }
        uint32_t w = 1;
        while (w < 4 && (1ull << (8 * w)) < bs_) w++;
        for (size_t o = size_t(n) * 30; o + w <= t.size(); o += w) {
            uint32_t v = 0;
            for (uint32_t k = 0; k < w; k++) v = (v << 8) | t[o + k];
            blocks_.push_back(v);
        }
        Bytes man;
        if (all[0].size > (16u << 20) || !read(all[0], 0, all[0].size, man)) {
            why = path + ": cannot read the manifest";
            return false;
        }
        size_t i = 0;
        for (uint32_t line = 1; line < n && i < man.size(); line++) {
            size_t j = i;
            while (j < man.size() && man[j] != '\n') j++;
            std::string s(reinterpret_cast<const char*>(man.data() + i), j - i);
            while (!s.empty() && (s.back() == '\r' || s.back() == ' ')) s.pop_back();
            all[line].name = std::move(s);
            i = j + 1;
        }
        files_.assign(all.begin() + 1, all.end());
        return true;
    }

    const PsEntry* find(const std::string& suffix) const {
        for (const auto& e : files_) if (path_suffix(e.name, suffix)) return &e;
        return nullptr;
    }

    // Bytes [pos, pos+len) of entry `e`; inflates only the blocks that cover them.
    bool read(const PsEntry& e, uint64_t pos, uint64_t len, Bytes& out) {
        out.clear();
        if (pos > e.size || len > e.size - pos) return false;
        if (!len) return true;
        const uint64_t first = pos / bs_, last = (pos + len - 1) / bs_;
        uint64_t coff = e.off;
        for (uint64_t k = 0; k < first; k++) {
            if (e.block + k >= blocks_.size()) return false;
            uint32_t z = blocks_[size_t(e.block + k)];
            coff += z ? z : bs_;
        }
        out.reserve(size_t(len));
        Bytes raw, inf;
        for (uint64_t k = first; k <= last; k++) {
            if (e.block + k >= blocks_.size()) return false;
            const uint32_t z = blocks_[size_t(e.block + k)], csz = z ? z : bs_;
            const uint64_t ulen = std::min<uint64_t>(bs_, e.size - k * bs_);
            raw.resize(csz);
            if (!read_at(f_, coff, raw.data(), csz)) return false;
            coff += csz;
            const uint8_t* src = raw.data();
            size_t have = csz;
            // Zero = a full stored block; otherwise 0x78 marks zlib, but a stored block
            // may start with 0x78 too, so a failed inflate means "stored".
            if (z && csz > 2 && raw[0] == 0x78 && inflate_zlib(raw.data(), csz, inf, bs_)) {
                src = inf.data();
                have = inf.size();
            }
            const uint64_t b0 = k * bs_;
            const uint64_t a = std::max(pos, b0) - b0;
            const uint64_t b = std::min(pos + len, b0 + ulen) - b0;
            if (b > have) return false;
            out.insert(out.end(), src + a, src + b);
        }
        return out.size() == len;
    }

private:
    std::FILE* f_ = nullptr;
    uint32_t bs_ = 0;
    std::vector<uint32_t> blocks_;
    std::vector<PsEntry> files_;
};

// ---------------------------------------------------------------------------
// HPK "01PH" member lookup inside a PSARC entry (reads the header region only).
// ---------------------------------------------------------------------------
struct Member { uint64_t off = 0; uint32_t size = 0; };

bool hpk_find(Psarc& a, const PsEntry& e, const std::vector<std::string>& names,
              std::vector<Member>& found) {
    Bytes h;
    if (!a.read(e, 0, std::min<uint64_t>(0x20, e.size), h) || h.size() < 0x20 ||
        std::memcmp(h.data(), "01PH", 4) != 0)
        return false;
    const uint32_t count = be32(&h[4]), name_off = be32(&h[0x10]), data_off = be32(&h[0x14]);
    const uint32_t rec = be16(&h[0x18]) ? be16(&h[0x18]) : 0x20;
    const uint64_t recs_end = 0x20 + uint64_t(count) * rec;
    if (!count || count > 100000 || rec < 0x1C || recs_end > e.size) return false;
    uint64_t need = (data_off > name_off && data_off <= e.size) ? data_off : e.size;
    need = std::max(need, recs_end);
    if (need > (32u << 20) || !a.read(e, 0, need, h)) return false;
    found.assign(names.size(), Member{});
    size_t hits = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* r = &h[0x20 + size_t(i) * rec];
        const uint64_t off = uint64_t(data_off) + be32(r + 0x10);
        const uint32_t size = be32(r + 0x14);
        const uint64_t ns = uint64_t(name_off) + be32(r + 0x18);
        if (ns >= h.size() || off + size > e.size) continue;
        size_t ne = size_t(ns);
        while (ne < h.size() && h[ne]) ne++;
        const std::string nm(reinterpret_cast<const char*>(&h[size_t(ns)]), ne - size_t(ns));
        for (size_t k = 0; k < names.size(); k++)
            if (!found[k].size && path_suffix(nm, names[k])) { found[k] = {off, size}; hits++; }
    }
    return hits == names.size();
}

// ---------------------------------------------------------------------------
// cfg.bin walker (see wkc_engine cfgbin.h: the type array is ceil(n/4) bytes).
// ---------------------------------------------------------------------------
struct Cfg {
    const Bytes& b;
    uint32_t pool = 0, psize = 0;
    std::string str(uint32_t off) const {
        if (off == 0xFFFFFFFFu || off >= psize || uint64_t(pool) + off >= b.size()) return std::string();
        const char* s = reinterpret_cast<const char*>(b.data() + pool + off);
        return std::string(s, strnlen(s, b.size() - pool - off));
    }
    // f(key, n, types[], words[]) for every record. False when the walk is not exact.
    template <class F> bool walk(F&& f) {
        if (b.size() < 16) return false;
        const uint32_t count = be32(&b[0]);
        pool = be32(&b[4]); psize = be32(&b[8]);
        if (pool > b.size() || pool < 16) return false;
        uint8_t t[64]; uint32_t w[64];
        size_t p = 0x10;
        uint32_t got = 0;
        while (got < count && p + 4 <= pool) {
            const uint16_t key = be16(&b[p]);
            const uint8_t n = b[p + 2];
            if (n > 64) return false;
            const size_t hdr = (3 + (n + 3) / 4 + 3) & ~size_t(3);
            if (p + hdr + size_t(n) * 4 > pool) return false;
            for (uint8_t i = 0; i < n; i++) {
                t[i] = uint8_t((b[p + 3 + (i >> 2)] >> (2 * (i & 3))) & 3);
                w[i] = be32(&b[p + hdr + size_t(i) * 4]);
            }
            f(key, n, t, w);
            p += hdr + size_t(n) * 4;
            got++;
        }
        return got == count;
    }
};

using TextMap = std::unordered_map<uint32_t, std::string>;

// Records `key` with [u32 id, ..., string at field `si`] -> map[id] = string.
bool load_text(const Bytes& b, uint16_t want, uint8_t si, TextMap& m) {
    Cfg c{b};
    return c.walk([&](uint16_t key, uint8_t n, const uint8_t* t, const uint32_t* w) {
        if (key == want && n > si && t[0] == 1 && t[si] == 0 && w[si] != 0xFFFFFFFFu)
            m.emplace(w[0], c.str(w[si]));
    }) && !m.empty();
}

// ---------------------------------------------------------------------------
// Loader
// ---------------------------------------------------------------------------
struct Assets {
    Bytes atlas;
    int w = 0, h = 0;
    TextMap name, desc, log, menu;
};

struct Archives {
    struct Slot { std::string path; bool tried = false; std::unique_ptr<Psarc> p; };
    std::vector<Slot> slots;
    std::string open_errors;

    Psarc* get(size_t i) {
        Slot& s = slots[i];
        if (!s.tried) {
            s.tried = true;
            std::string why;
            std::unique_ptr<Psarc> p(new Psarc);
            if (p->open(s.path, why)) s.p = std::move(p);
            else open_errors += (open_errors.empty() ? "" : "; ") + why;
        }
        return s.p.get();
    }
    // First archive (patch first) whose `pack` HPK holds every one of `members`.
    Psarc* locate(const std::string& pack, const std::vector<std::string>& members,
                  const PsEntry*& entry, std::vector<Member>& found) {
        for (size_t i = 0; i < slots.size(); i++) {
            Psarc* a = get(i);
            const PsEntry* e = a ? a->find(pack) : nullptr;
            if (e && hpk_find(*a, *e, members, found)) { entry = e; return a; }
        }
        return nullptr;
    }
    bool fetch(const std::string& pack, const std::vector<std::string>& members,
               std::vector<Bytes>& out) {
        const PsEntry* e = nullptr;
        std::vector<Member> m;
        Psarc* a = locate(pack, members, e, m);
        if (!a) return false;
        out.assign(members.size(), Bytes());
        for (size_t k = 0; k < members.size(); k++)
            if (!a->read(*e, m[k].off, m[k].size, out[k])) return false;
        return true;
    }
};

// battle14_<L>.p3img names btico01 + btico01_plt; pixels live in battle14_<L>.p3igg.
bool load_atlas(Archives& ar, const std::string& L, Assets& A) {
    const std::vector<std::string> names = {"battle14_" + L + ".p3img", "battle14_" + L + ".p3igg"};
    const PsEntry* e = nullptr;
    std::vector<Member> m;
    Psarc* a = ar.locate("data/menu/pack/battle_menu_03_" + L + ".hpk", names, e, m);
    Bytes img;
    if (!a || m[0].size < 0x40 || !a->read(*e, m[0].off, m[0].size, img) || std::memcmp(img.data(), "img", 4) != 0)
        return false;
    const uint32_t count = be32(&img[0x28]), name_base = be32(&img[0x10]);
    const uint64_t recs = uint64_t(name_base) + be32(&img[0x30]);
    struct Rec { uint32_t off = 0, size = 0, pitch = 0; uint8_t fmt = 0; uint16_t w = 0, h = 0; bool ok = false; };
    Rec idx, plt;
    for (uint32_t i = 0; i < count && recs + (i + 1) * 0x30ull <= img.size(); i++) {
        const uint8_t* r = &img[size_t(recs + i * 0x30ull)];
        const uint64_t no = uint64_t(name_base) + be32(r);
        if (no >= img.size()) continue;
        const char* s = reinterpret_cast<const char*>(&img[size_t(no)]);
        const std::string nm(s, strnlen(s, img.size() - size_t(no)));
        Rec* dst = nm == "btico01" ? &idx : nm == "btico01_plt" ? &plt : nullptr;
        if (!dst) continue;
        *dst = {be32(r + 4), be32(r + 8), be32(r + 0x20), r[0x10], be16(r + 0x18), be16(r + 0x1A), true};
    }
    // 0xA1 = B8 (8-bit index) linear; 0xA5 = A8R8G8B8 linear, stored A,R,G,B.
    if (!idx.ok || !plt.ok || idx.fmt != 0xA1 || plt.fmt != 0xA5 || plt.w < 256 ||
        idx.w != 768 || idx.h != 512 || idx.pitch < idx.w)
        return false;
    Bytes pix, pal;
    const uint64_t span = uint64_t(idx.pitch) * (idx.h - 1) + idx.w;
    if (uint64_t(idx.off) + span > m[1].size || uint64_t(plt.off) + 1024 > m[1].size ||
        !a->read(*e, m[1].off + idx.off, span, pix) || !a->read(*e, m[1].off + plt.off, 1024, pal))
        return false;
    A.w = idx.w; A.h = idx.h;
    A.atlas.resize(size_t(A.w) * A.h * 4);
    for (int y = 0; y < A.h; y++)
        for (int x = 0; x < A.w; x++) {
            const uint8_t* c = &pal[size_t(pix[size_t(y) * idx.pitch + x]) * 4];
            uint8_t* o = &A.atlas[(size_t(y) * A.w + x) * 4];
            o[0] = c[1]; o[1] = c[2]; o[2] = c[3]; o[3] = c[0];
        }
    return true;
}

bool load_battle_text(Archives& ar, const std::string& L, Assets& A, TextMap& logtext) {
    std::vector<Bytes> b;
    if (!ar.fetch("data/rc/pack/text/battle/gd_battle_text_" + L + "_0_21b.hpk",
                  {"battle_text_" + L + ".cfg.bin", "battle_log_text_" + L + ".cfg.bin"}, b))
        return false;
    // 201 = [id, u32, article, singular, plural]; 101 = [id, string] (descriptions:
    // every player_skill key-150 description id resolves here).
    bool ok = load_text(b[0], 201, 3, A.name);
    ok = load_text(b[0], 101, 1, A.desc) && ok;
    return load_text(b[1], 101, 1, logtext) && ok;
}

bool load_menu_text(Archives& ar, const std::string& L, Assets& A) {
    std::vector<Bytes> b;
    return ar.fetch("data/menu/pack/main_menu_06_" + L + ".hpk", {"main_menu_text_" + L + ".cfg.bin"}, b) &&
           load_text(b[0], 101, 1, A.menu);
}

// battle_log key 110 = [logKey, textId, 9]; textId -> battle_log_text 101.
bool load_log(Archives& ar, const TextMap& logtext, Assets& A) {
    std::vector<Bytes> b;
    if (logtext.empty() || !ar.fetch("data/rc/pack/battle/gd_battle_param_0_21b.hpk", {"battle_log.cfg.bin"}, b))
        return false;
    Cfg c{b[0]};
    bool ok = c.walk([&](uint16_t key, uint8_t n, const uint8_t* t, const uint32_t* w) {
        if (key != 110 || n < 2 || t[0] != 1 || t[1] != 1) return;
        auto it = logtext.find(w[1]);
        if (it != logtext.end()) A.log.emplace(w[0], it->second);
    });
    return ok && !A.log.empty();
}

// Returns 1 (all or some pieces loaded; `err` lists missing ones) or -1.
int load_all(const std::string& root_in, const std::string& lang_in, Assets& A, std::string& err) {
    std::string root = root_in;
    if (root.empty()) {
#ifdef _WIN32
        char* env = nullptr;
        size_t n = 0;
        if (_dupenv_s(&env, &n, "PS3_VFS_ROOT") == 0 && env) { root = env; std::free(env); }
#else
        if (const char* env = std::getenv("PS3_VFS_ROOT")) root = env;
#endif
    }
    if (root.empty()) { err = "no VFS root (pass one or set PS3_VFS_ROOT)"; return -1; }
    while (!root.empty() && (root.back() == '/' || root.back() == '\\')) root.pop_back();
    std::string lang;
    for (char ch : lang_in) {
        const char c = lower_c(ch);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') lang += c;
    }
    if (lang.empty()) lang = "en";

    Archives ar;
    for (const char* rel : {"/game/BLUS30784/USRDIR/p0101h.psarc.sdat",
                            "/game/BLUS30784/USRDIR/d01h.psarc.sdat",
                            "/PS3_GAME/USRDIR/d01h.psarc.sdat.dec"})
        ar.slots.push_back({root + rel, false, nullptr});

    std::vector<std::string> langs = {lang};
    if (lang != "en") langs.push_back("en");
    bool atlas = false, text = false, menu = false;
    TextMap logtext;
    for (const std::string& L : langs) {
        if (!atlas) atlas = load_atlas(ar, L, A);
        if (!text) {
            Assets t;
            TextMap lt;
            if (load_battle_text(ar, L, t, lt)) {
                A.name.swap(t.name); A.desc.swap(t.desc); logtext.swap(lt);
                text = true;
            }
        }
        if (!menu) { A.menu.clear(); menu = load_menu_text(ar, L, A); }
    }
    const bool log = load_log(ar, logtext, A);

    bool any_archive = false;
    for (const auto& s : ar.slots) any_archive |= s.p != nullptr;   // nothing found => all tried
    if (!any_archive) { err = "no plain PSARC archive under " + root + " (" + ar.open_errors + ")"; return -1; }
    std::string missing;
    auto miss = [&](bool ok, const char* what) { if (!ok) missing += (missing.empty() ? "" : ", ") + std::string(what); };
    miss(atlas, "icon atlas (battle_menu_03 btico01)");
    miss(text, "battle_text/battle_log_text");
    miss(log, "battle_log");
    miss(menu, "main_menu_text");
    if (!atlas && !text && !menu) { err = "nothing found: " + missing; return -1; }
    if (!missing.empty()) err = "missing: " + missing;
    return 1;
}

std::mutex g_mu;                    // serialises loads
std::atomic<bool> g_started{false};
std::atomic<int> g_ready{0};
Assets* g_assets = nullptr;         // published before g_ready (release); never freed
std::string g_error;                // written before g_ready is set, then immutable

int run_load(const std::string& root, const std::string& lang) {
    std::lock_guard<std::mutex> lock(g_mu);
    int r = g_ready.load(std::memory_order_acquire);
    if (r != 0) return r;                              // the first completed load is final
    {   /* WKC local (hotbar P4): the exe builds without exceptions (no try/catch) */
        std::unique_ptr<Assets> a(new Assets);
        std::string err;
        r = load_all(root, lang, *a, err);
        g_error = err;
        if (r == 1) g_assets = a.release();
    }
    g_ready.store(r, std::memory_order_release);
    return r;
}

const char* lookup(const TextMap Assets::*which, uint32_t id) {
    if (g_ready.load(std::memory_order_acquire) != 1) return nullptr;
    const TextMap& m = g_assets->*which;
    auto it = m.find(id);
    return it == m.end() ? nullptr : it->second.c_str();
}

} // namespace

extern "C" {

void hb_assets_start(const char* vfs_root, const char* lang) {
    if (g_started.exchange(true)) return;
    std::string root = vfs_root ? vfs_root : "", l = lang ? lang : "";
    std::thread([root, l] { run_load(root, l); }).detach();
}

int hb_assets_ready(void) { return g_ready.load(std::memory_order_acquire); }

const char* hb_assets_error(void) {
    if (g_ready.load(std::memory_order_acquire) != 0) return g_error.c_str();
    return g_started.load() ? "loading" : "not started";
}

const uint8_t* hb_assets_atlas(int* w, int* h) {
    const bool ok = g_ready.load(std::memory_order_acquire) == 1 && !g_assets->atlas.empty();
    if (w) *w = ok ? g_assets->w : 0;
    if (h) *h = ok ? g_assets->h : 0;
    return ok ? g_assets->atlas.data() : nullptr;
}

const char* hb_assets_skill_name(uint32_t id) { return lookup(&Assets::name, id); }
const char* hb_assets_skill_desc(uint32_t id) { return lookup(&Assets::desc, id); }
const char* hb_assets_log_text(uint32_t key) { return lookup(&Assets::log, key); }
const char* hb_assets_menu_text(uint32_t id) { return lookup(&Assets::menu, id); }

int hb_assets_load_now(const char* vfs_root, const char* lang) {
    g_started.store(true);
    return run_load(vfs_root ? vfs_root : "", lang ? lang : "") == 1 ? 1 : 0;
}

} // extern "C"
