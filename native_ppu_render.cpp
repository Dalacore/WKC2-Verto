/* Native C++ for the hottest lifted PPU functions of the render worker (meRenderMngr2 Thread).
 *
 * The town frame build on that thread is ~16 ms, and its leaves are small mxlib render-list
 * emitters: every draw call becomes a chain of packets reserved from a per-list chunk and written
 * there (the SPU render-command builder, image 20, reads them later). The three functions here are
 * the list's packet reserve (0xC5F984), its scratch allocator (0xB2F754) and the 16-byte state
 * packet emitter (0xAFF8C4), ~3.8 ms/frame of self time in a Release town profile. Most of that is
 * per-access overhead in the lifted code: every guest load/store re-checks the inline-memory
 * conditions (ppu_recomp.h), and every store forces the context fields to be reloaded. Here the
 * conditions are checked once per call for the exact bytes the call touches, then plain big-endian
 * accesses do the work.
 *
 * Contract: on the fast path the result is identical to the lifted code -- the same guest memory
 * writes in the same order, and the same final ppu_context (every GPR, CR field, LR, VR0), with one
 * exception that no caller can observe: the lifted prologues save non-volatile registers and the
 * back chain into the callee's stack frame below r1; those dead bytes are not written. Anything off
 * the fast path (a full chunk, the scratch area exhausted, memory that is not plain -- the HLE
 * window, an armed store hook/watch/null sweep, an SPU reservation line, accessor diagnostics) runs
 * the lifted function itself, unchanged.
 *
 * Install: tools/native_ppu_pins.py checks the three lifted bodies against pins at configure time;
 * only then CMake renames their definitions to <name>_lifted and compiles this file. Runtime:
 *   WKC_NATIVE_PPU=0          use the lifted functions (default 1)
 *   WKC_NATIVE_PPU_VERIFY=1   run the lifted function first, record its writes and final context,
 *                             undo, run the native one and compare byte for byte; the lifted result
 *                             is kept. Mismatches and a periodic summary go to WKC_NATIVE_PPU_LOG
 *                             (a file) or stderr.
 */
#define PPU_RECOMP_INLINE_MEMORY 1
#include "ppu_recomp.h"
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

void func_00C5F984_lifted(ppu_context* ctx);
void func_00B2F754_lifted(ppu_context* ctx);
void func_00AFF8C4_lifted(ppu_context* ctx);
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);

namespace {

// ---- switches, counters, log -------------------------------------------------------------------
bool env_on(const char* name, bool dflt) {
    const char* e = std::getenv(name);
    return e && *e ? *e != '0' : dflt;
}
const bool g_native = env_on("WKC_NATIVE_PPU", true);
const bool g_verify = env_on("WKC_NATIVE_PPU_VERIFY", false);

enum Fn { F_C5F984, F_B2F754, F_AFF8C4, F_COUNT };
const char* const kName[F_COUNT] = {"C5F984 packet reserve", "B2F754 scratch alloc", "AFF8C4 state packet"};

}  // namespace

// Always-on counters (read live with a peek tool: magic "WKCPPU01").
extern "C" struct WkcPpuLive {
    char magic[8];
    std::atomic<std::uint64_t> native[F_COUNT], fallback[F_COUNT], verified[F_COUNT], mismatched[F_COUNT];
} wkc_ppu_live{{'W', 'K', 'C', 'P', 'P', 'U', '0', '1'}};

namespace {

FILE* log_out() {
    static FILE* f = [] {
        const char* p = std::getenv("WKC_NATIVE_PPU_LOG");
        FILE* o = p && *p ? std::fopen(p, "a") : nullptr;
        if (o) std::setvbuf(o, nullptr, _IONBF, 0);
        return o ? o : stderr;
    }();
    return f;
}

// ---- plain-memory test, once per call --------------------------------------------------------
// The lifted accessors (ppu_mem_plain / ppu_store_plain) decide per access; the native fast path
// requires the same conditions for every byte it touches. Ranges are tested as a whole and a
// little more strictly (a range must stay clear of [hle-8, hle+64K) entirely), so any doubt sends
// the call to the lifted code.
struct Plain {
    bool load_ok, store_ok;
    uint32_t hle, vm_size;
    bool coh;
    Plain() {
        load_ok = g_vm_inline != 0;
        store_ok = load_ok && !g_ppu_store_trace_hook && !g_barrier_sync_watch && !g_null_sweep_hi;
        hle = ppu_hle_inject_base; vm_size = ppu_vm_size; coh = g_spu_coh_armed != 0;
    }
    bool range(uint32_t ea, uint32_t n) const {
        if (ea < 0x10000u || ea > 0xE0000000u - n) return false;
        const uint64_t lo = (uint64_t)hle - 8u, hi = (uint64_t)hle + 0x10000u;   // the HLE window
        if ((uint64_t)ea < hi && (uint64_t)ea + n > lo) return false;
        if (vm_size && (uint64_t)ea + n > vm_size) return false;
        return true;
    }
    bool load(uint32_t ea, uint32_t n) const { return load_ok && range(ea, n); }
    bool store(uint32_t ea, uint32_t n) const {
        if (!store_ok || !range(ea, n)) return false;
        if (coh)   // an SPU reservation on any 128-byte line written
            for (uint32_t line = ea >> 7; line <= (ea + n - 1) >> 7; ++line)
                if ((g_spu_coh_bitmap[line >> 3] >> (line & 7u)) & 1u) return false;
        return true;
    }
};

inline uint32_t ld32(uint32_t ea) { uint32_t v; std::memcpy(&v, vm_base + ea, 4); return __builtin_bswap32(v); }
inline void st32(uint32_t ea, uint32_t v) { v = __builtin_bswap32(v); std::memcpy(vm_base + ea, &v, 4); }
inline void st16(uint32_t ea, uint16_t v) { v = __builtin_bswap16(v); std::memcpy(vm_base + ea, &v, 2); }
inline void st8(uint32_t ea, uint8_t v) { vm_base[ea] = v; }

// The lifter's CR layout: field n at bits 4n..4n+3 of ctx->cr (8 = LT, 4 = GT, 2 = EQ).
inline void set_cr(ppu_context* ctx, int field, uint32_t v) {
    ctx->cr = (ctx->cr & ~(0xFu << (4 * field))) | (v << (4 * field));
}
inline uint32_t cmpu(uint32_t a, uint32_t b) { return a < b ? 8u : a > b ? 4u : 2u; }
inline uint32_t cmps(int32_t a, int32_t b) { return a < b ? 8u : a > b ? 4u : 2u; }

// ---- 0x00C5F984: reserve n bytes in the list's current chunk -----------------------------------
// r3 = list, r4 = n. Chunk A = [list+0]: +4 base, +0xC used, +0x10 scratch top (allocated down),
// +0x14 last packet, +0x18 open flag. Fast path: used + 0x100 + n < top (unsigned 32-bit).
bool native_C5F984(ppu_context* ctx) {
    const Plain pm;
    const uint32_t list = (uint32_t)ctx->gpr[3];
    if (!pm.load(list, 4)) return false;
    const uint32_t A = ld32(list);
    if (!pm.store(A, 0x1C)) return false;
    const uint32_t cur = ld32(A + 0xC), top = ld32(A + 0x10);
    const uint64_t n = ctx->gpr[4];
    if (!((uint32_t)(n + (uint64_t)cur + 0x100u) < top)) return false;   // chunk full: lifted path
    const uint32_t base = ld32(A + 0x4);
    st8(A + 0x18, 1);
    st32(A + 0xC, (uint32_t)(n + cur));
    st32(A + 0x14, cur);
    ctx->gpr[0] = ctx->lr;
    ctx->gpr[3] = (uint32_t)((uint64_t)base + cur);
    ctx->gpr[7] = A;
    ctx->gpr[9] = cur;
    ctx->gpr[11] = A;
    set_cr(ctx, 0, 8u);
    return true;
}

// ---- 0x00B2F754: scratch allocation from the top of the chunk ----------------------------------
// r3 = chunk A, r4 = n. Takes ((n + 15) & ~15) + 16 bytes below the 16-aligned top; r3 = the new
// top's address, or 0 when it does not fit above +0xC.
bool native_B2F754(ppu_context* ctx) {
    const Plain pm;
    const uint32_t A = (uint32_t)ctx->gpr[3];
    if (!pm.store(A + 0x4, 0x10)) return false;
    const uint64_t need = (uint64_t)(((uint32_t)(ctx->gpr[4] + 0xF)) & 0xFFFFFFF0u) + 0x10u;
    const uint32_t top = ld32(A + 0x10), cur = ld32(A + 0xC);
    const uint64_t room = (uint64_t)top - cur;
    const uint32_t mis = top & 0xFu;
    ctx->gpr[4] = need;
    set_cr(ctx, 0, cmpu((uint32_t)room, (uint32_t)need));
    set_cr(ctx, 1, cmps((int32_t)mis, 0));
    if ((uint32_t)room < (uint32_t)need) {
        ctx->gpr[0] = room; ctx->gpr[9] = mis; ctx->gpr[10] = 0; ctx->gpr[11] = top; ctx->gpr[3] = 0;
        return true;
    }
    uint32_t t = top;
    if (mis) { t = top & 0xFFFFFFF0u; st32(A + 0x10, t); }
    const uint64_t nt = (uint64_t)t - need;
    const uint32_t base = ld32(A + 0x4);
    const uint64_t r10 = nt + base;
    st32(A + 0x10, (uint32_t)nt);
    ctx->gpr[0] = nt; ctx->gpr[9] = base; ctx->gpr[10] = r10; ctx->gpr[11] = t; ctx->gpr[3] = (uint32_t)r10;
    return true;
}

// ---- 0x00AFF8C4: emit a 16-byte state packet ---------------------------------------------------
// r3 = list, r4 = state id, r5 = 16 bytes. Copies the bytes to a scratch slot (B2F754, 0x10),
// reserves a 0x20-byte packet (C5F984) and writes {u16 0x19, u16 0x10, u16 0, u16 0, u32 id+9,
// pad, 16 bytes at (packet+0x10)&~15 from the slot}, then closes the packet (+0xC = last + 0x20,
// open flag 0). r3 = packet.
bool native_AFF8C4(ppu_context* ctx) {
    const Plain pm;
    const uint32_t list = (uint32_t)ctx->gpr[3];
    const uint32_t src = (uint32_t)ctx->gpr[5];
    if (!pm.load(list, 4) || !pm.load(src, 16)) return false;
    const uint32_t A = ld32(list);
    if (!pm.store(A, 0x1C)) return false;
    // B2F754(A, 0x10): 0x20 bytes from the top.
    const uint32_t top = ld32(A + 0x10), cur = ld32(A + 0xC), base = ld32(A + 0x4);
    const uint64_t room = (uint64_t)top - cur;
    if ((uint32_t)room < 0x20u) return false;            // lifted code would write through 0
    const uint32_t mis = top & 0xFu, t = top & 0xFFFFFFF0u;
    const uint64_t nt = (uint64_t)t - 0x20u;
    const uint32_t p = (uint32_t)(nt + base);
    // C5F984(list, 0x20) after the scratch top moved to (u32)nt.
    if (!((uint32_t)(0x20u + (uint64_t)cur + 0x100u) < (uint32_t)nt)) return false;
    const uint32_t q = (uint32_t)((uint64_t)base + cur);
    const uint32_t pv = p & ~0xFu, qv = (q + 0x10u) & ~0xFu;
    if (!pm.store(p, 16) || !pm.load(pv, 16) || !pm.store(q, 12) || !pm.store(qv, 16)) return false;
    // The lifted code re-reads list+0 and the chunk header after filling the scratch slot; keep
    // the fast path to slots that cannot alias them (always so in practice: the slot is chunk data).
    auto overlaps = [](uint32_t a, uint32_t an, uint32_t b, uint32_t bn) { return (uint64_t)a < (uint64_t)b + bn && (uint64_t)b < (uint64_t)a + an; };
    if (overlaps(p, 16, list, 4) || overlaps(p, 16, A, 0x1C)) return false;
    // Writes, in the lifted order.
    if (mis) st32(A + 0x10, t);
    st32(A + 0x10, (uint32_t)nt);
    for (uint32_t i = 0; i < 16; i += 4) st32(p + i, ld32(src + i));   // word by word, as lifted
    st8(A + 0x18, 1);
    st32(A + 0xC, 0x20u + cur);
    st32(A + 0x14, cur);
    std::memcpy(&ctx->vr[0], vm_base + pv, 16);
    st16(q + 0x2, 0x10);
    std::memcpy(vm_base + qv, &ctx->vr[0], 16);
    st32(q + 0x8, (uint32_t)(ctx->gpr[4] + 9));
    st16(q + 0x4, 0);
    st16(q + 0x6, 0);
    // The lifted code re-reads the chunk pointer; it is A unless the writes above hit list+0.
    const uint32_t A2 = ld32(list);
    uint64_t last;
    if (A2 == A) {
        last = ld32(A + 0x14);
        st16(q + 0x0, 0x19);
        st8(A + 0x18, 0);
        st32(A + 0xC, (uint32_t)(last + 0x20u));
    } else {   // exact, through the checked accessors
        last = vm_read32((uint64_t)A2 + 0x14);
        vm_write16((uint64_t)q, (uint16_t)0x19);
        vm_write8((uint64_t)A2 + 0x18, (uint8_t)0);
        vm_write32((uint64_t)A2 + 0xC, (uint32_t)(last + 0x20u));
    }
    const uint64_t lr = ctx->lr;
    ctx->gpr[0] = lr;
    ctx->gpr[3] = q;
    ctx->gpr[4] = 0x20;
    ctx->gpr[7] = A;
    ctx->gpr[8] = 0;
    ctx->gpr[9] = last + 0x20u;
    ctx->gpr[10] = A2;
    ctx->gpr[11] = 0x19;
    set_cr(ctx, 0, 8u);                      // C5F984's compare
    set_cr(ctx, 1, mis ? 4u : 2u);           // B2F754's alignment compare
    return true;
}

// ---- verification ------------------------------------------------------------------------------
// The exact bytes a fast-path call writes, from the inputs before anything runs. Empty when the
// call will not take the fast path (the lifted slow path can replace the chunk, which a restore of
// these bytes would not undo); then nothing is compared and the lifted result stands. Only written
// bytes are saved and restored, so a concurrent writer to a neighbouring field is never undone.
struct Ranges { int n = 0; uint32_t ea[8]; uint32_t len[8]; void add(uint32_t a, uint32_t l) { ea[n] = a; len[n] = l; ++n; } };

Ranges ranges_for(Fn f, const ppu_context* ctx) {
    Ranges r;
    const Plain pm;
    const uint32_t r3 = (uint32_t)ctx->gpr[3];
    if (f == F_B2F754) { if (pm.store(r3 + 0x4, 0x10)) r.add(r3 + 0x10, 4); return r; }
    if (!pm.load(r3, 4)) return r;
    const uint32_t A = ld32(r3);
    if (!pm.store(A, 0x1C)) return r;
    const uint32_t top = ld32(A + 0x10), cur = ld32(A + 0xC), base = ld32(A + 0x4);
    if (f == F_C5F984) {
        if (!((uint32_t)(ctx->gpr[4] + (uint64_t)cur + 0x100u) < top)) return r;
        r.add(A + 0xC, 4); r.add(A + 0x14, 5);
        return r;
    }
    // F_AFF8C4
    if ((uint32_t)((uint64_t)top - cur) < 0x20u) return r;
    const uint64_t nt = (uint64_t)(top & 0xFFFFFFF0u) - 0x20u;
    if (!((uint32_t)(0x20u + (uint64_t)cur + 0x100u) < (uint32_t)nt)) return r;
    const uint32_t p = (uint32_t)(nt + base), q = (uint32_t)((uint64_t)base + cur), qv = (q + 0x10u) & ~0xFu;
    if (!pm.store(p, 16) || !pm.store(q, 12) || !pm.store(qv, 16)) return r;
    r.add(A + 0xC, 4); r.add(A + 0x10, 4); r.add(A + 0x14, 5); r.add(p, 16); r.add(q, 12); r.add(qv, 16);
    return r;
}

struct Snapshot {
    uint8_t bytes[0x20 + 0x30 + 0x1C + 16] = {};
    size_t used = 0;
    void take(const Ranges& r) { size_t o = 0; for (int i = 0; i < r.n; ++i) { std::memcpy(bytes + o, vm_base + r.ea[i], r.len[i]); o += r.len[i]; } used = o; }
    void put(const Ranges& r) const { size_t o = 0; for (int i = 0; i < r.n; ++i) { std::memcpy(vm_base + r.ea[i], bytes + o, r.len[i]); o += r.len[i]; } }
};

void report_mismatch(Fn f, const ppu_context& in, const ppu_context& ref, const ppu_context& nat,
                     const Ranges& r, const Snapshot& mref, const Snapshot& mnat) {
    static std::atomic<int> shown{0};
    if (shown.fetch_add(1) >= 20) return;
    FILE* o = log_out();
    std::fprintf(o, "[native-ppu] MISMATCH %s: r3=%08X r4=%llX r5=%08X lr=%08X\n", kName[f], (uint32_t)in.gpr[3],
                 (unsigned long long)in.gpr[4], (uint32_t)in.gpr[5], (uint32_t)in.lr);
    for (int i = 0; i < 32; ++i)
        if (ref.gpr[i] != nat.gpr[i])
            std::fprintf(o, "  r%d lifted %016llX native %016llX\n", i, (unsigned long long)ref.gpr[i], (unsigned long long)nat.gpr[i]);
    if (ref.cr != nat.cr) std::fprintf(o, "  cr lifted %08X native %08X\n", ref.cr, nat.cr);
    if (ref.lr != nat.lr) std::fprintf(o, "  lr lifted %llX native %llX\n", (unsigned long long)ref.lr, (unsigned long long)nat.lr);
    if (std::memcmp(&ref.vr, &nat.vr, sizeof ref.vr)) std::fprintf(o, "  vector registers differ\n");
    size_t off = 0;
    for (int i = 0; i < r.n; ++i) {
        for (uint32_t b = 0; b < r.len[i]; ++b)
            if (mref.bytes[off + b] != mnat.bytes[off + b])
                std::fprintf(o, "  mem %08X lifted %02X native %02X\n", r.ea[i] + b, mref.bytes[off + b], mnat.bytes[off + b]);
        off += r.len[i];
    }
}

void summary_maybe(Fn f) {
    const uint64_t v = wkc_ppu_live.verified[f].load(std::memory_order_relaxed);
    if (v && !(v & (v - 1)) && v >= 1024)   // at powers of two
        std::fprintf(log_out(), "[native-ppu] %s: %llu verified, %llu mismatched, %llu native, %llu fallback\n",
                     kName[f], (unsigned long long)v,
                     (unsigned long long)wkc_ppu_live.mismatched[f].load(),
                     (unsigned long long)wkc_ppu_live.native[f].load(),
                     (unsigned long long)wkc_ppu_live.fallback[f].load());
}

template <bool (*Native)(ppu_context*), void (*Lifted)(ppu_context*)>
void dispatch(Fn f, ppu_context* ctx) {
    if (!g_native) { Lifted(ctx); return; }
    if (!g_verify) {
        if (Native(ctx)) { wkc_ppu_live.native[f].fetch_add(1, std::memory_order_relaxed); return; }
        wkc_ppu_live.fallback[f].fetch_add(1, std::memory_order_relaxed);
        Lifted(ctx);
        return;
    }
    // Verify: lifted first (the result that is kept), then native on the same input.
    const Ranges r = ranges_for(f, ctx);
    static thread_local ppu_context in, ref;
    std::memcpy(&in, ctx, sizeof in);
    Snapshot pre, mref, mnat;
    pre.take(r);
    Lifted(ctx);
    if (g_trampoline_fn || r.n == 0) { wkc_ppu_live.fallback[f].fetch_add(1, std::memory_order_relaxed); return; }
    std::memcpy(&ref, ctx, sizeof ref);
    mref.take(r);
    pre.put(r);
    std::memcpy(ctx, &in, sizeof in);
    const bool took = Native(ctx);
    mnat.take(r);
    if (!took) {   // the native code declined a call the lifted code ran: keep the lifted result
        wkc_ppu_live.fallback[f].fetch_add(1, std::memory_order_relaxed);
    } else {
        wkc_ppu_live.verified[f].fetch_add(1, std::memory_order_relaxed);
        if (std::memcmp(ctx, &ref, sizeof ref) || std::memcmp(mref.bytes, mnat.bytes, mref.used)) {
            wkc_ppu_live.mismatched[f].fetch_add(1, std::memory_order_relaxed);
            report_mismatch(f, in, ref, *ctx, r, mref, mnat);
        }
        summary_maybe(f);
    }
    mref.put(r);
    std::memcpy(ctx, &ref, sizeof ref);
}

}  // namespace

void func_00C5F984(ppu_context* ctx) { dispatch<native_C5F984, func_00C5F984_lifted>(F_C5F984, ctx); }
void func_00B2F754(ppu_context* ctx) { dispatch<native_B2F754, func_00B2F754_lifted>(F_B2F754, ctx); }
void func_00AFF8C4(ppu_context* ctx) { dispatch<native_AFF8C4, func_00AFF8C4_lifted>(F_AFF8C4, ctx); }
