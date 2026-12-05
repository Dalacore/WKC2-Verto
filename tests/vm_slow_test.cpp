// g_vm_slow (ps3recomp runtime/memory/vm_slow.h): every way the runtime arms a
// slow-path condition must flip the combined word, and the inline accessors in
// ppu_recomp.h must then refuse the plain path exactly where the per-flag test
// did. Drives the real setters (ppu_vm_inline_set, ppu_set_store_trace_hook,
// spu_coh_reserve, vm_slow_set for the two env-armed diagnostics) and checks
// ppu_mem_plain / ppu_store_plain against the source variables after each step.
#define PPU_RECOMP_INLINE_MEMORY 1
#include "ppu_recomp.h"
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

extern "C" {
extern uint32_t g_vm_slow;
void vm_slow_set(uint32_t bit, int on);
void ppu_vm_inline_set(int on);
void ppu_set_store_trace_hook(void (*)(uint32_t, uint32_t, int, void*));
struct spu_context;
void spu_coh_reserve(spu_context* ctx, uint32_t ea);
}

#define REQUIRE(c) do {if(!(c)){std::fprintf(stderr,"[vm-slow-test] failed: %s (line %d)\n",#c,__LINE__);std::exit(1);}} while(0)

namespace {
void hook(uint32_t, uint32_t, int, void*) {}

// The per-flag test the header used before g_vm_slow (PPU_VM_LEGACY_CHECK).
bool legacy_load(uint32_t ea, uint32_t n) { return g_vm_inline && ppu_mem_range(ea, n); }
bool legacy_store(uint32_t ea, uint32_t n) {
    return legacy_load(ea, n) && !g_ppu_store_trace_hook && !g_barrier_sync_watch && !g_null_sweep_hi &&
           !(g_spu_coh_armed && ((g_spu_coh_bitmap[ea >> 10] >> ((ea >> 7) & 7u)) & 1u));
}
// Both forms agree on a spread of addresses (inside, edges of the HLE window, the 64 KB floor, the
// raw SPU window, the reserved line and its neighbours).
void agree(const char* step, uint32_t line_ea) {
    const uint32_t hle = ppu_hle_inject_base;
    const uint32_t eas[] = {0x10000u, 0x00FFF0u, 0x01000000u, hle - 16u, hle - 8u, hle - 4u, hle, hle + 0xFFF0u,
                            hle + 0x10000u, 0xDFFFFFF0u, 0xE0000000u, line_ea, line_ea + 0x7Cu, line_ea + 0x80u, line_ea - 4u};
    for (uint32_t ea : eas)
        for (uint32_t n : {1u, 2u, 4u, 8u}) {
            if ((bool)ppu_mem_plain(ea, n) != legacy_load(ea, n) || (bool)ppu_store_plain(ea, n) != legacy_store(ea, n)) {
                std::fprintf(stderr, "[vm-slow-test] %s: ea %08X n %u: word %02X load %d/%d store %d/%d\n", step, ea, n,
                             g_vm_slow, ppu_mem_plain(ea, n), legacy_load(ea, n), ppu_store_plain(ea, n), legacy_store(ea, n));
                std::exit(1);
            }
        }
}
}  // namespace

extern "C" int wkc2_test_vm_slow() {
    const uint32_t line = 0x30000080u;       // a line no other test reserves
    const uint32_t far = 0x30010000u;        // never reserved
    // Start: inline accessors decided at startup, nothing armed (this process runs no game).
    REQUIRE(((g_vm_slow & 0x01u) != 0) == (g_vm_inline == 0));
    REQUIRE((g_vm_slow & 0x0Eu) == 0);
    agree("start", line);

    ppu_vm_inline_set(0);                      // WKC_AB_GATE path
    REQUIRE(g_vm_slow & 0x01u);
    REQUIRE(!ppu_mem_plain(far, 4) && !ppu_store_plain(far, 4));
    agree("inline off", line);
    ppu_vm_inline_set(1);
    REQUIRE(((g_vm_slow & 0x01u) != 0) == (g_vm_inline == 0));
    agree("inline on", line);
    const bool inline_on = g_vm_inline != 0;

    ppu_set_store_trace_hook(hook);            // graphics_diagnostics.cpp path
    REQUIRE(g_vm_slow & 0x02u);
    REQUIRE(!ppu_store_plain(far, 4));
    REQUIRE(ppu_mem_plain(far, 4) == inline_on);
    agree("store hook", line);
    ppu_set_store_trace_hook(nullptr);
    REQUIRE(!(g_vm_slow & 0x02u));
    agree("store hook off", line);

    // The two env-armed diagnostics set their source and bit together (ppu_loader.cpp null sweep,
    // spu_channels.c SPU_ATOM_EA); here both halves, as their call sites do.
    g_barrier_sync_watch = 0x30000000u; vm_slow_set(0x04u, 1);
    REQUIRE(!ppu_store_plain(far, 4));
    agree("barrier watch", line);
    g_barrier_sync_watch = 0; vm_slow_set(0x04u, 0);
    g_null_sweep_hi = 1; vm_slow_set(0x08u, 1);
    REQUIRE(!ppu_store_plain(far, 4));
    agree("null sweep", line);
    g_null_sweep_hi = 0; vm_slow_set(0x08u, 0);
    agree("diagnostics off", line);

    spu_coh_reserve(nullptr, line);            // first SPU reservation: arms coherence
    REQUIRE(g_vm_slow & 0x10u);
    REQUIRE(g_spu_coh_armed);
    REQUIRE(!ppu_store_plain(line, 4) && !ppu_store_plain(line + 0x7Cu, 4));
    REQUIRE(ppu_store_plain(far, 4) == inline_on);
    REQUIRE(ppu_mem_plain(line, 4) == inline_on);   // loads never look at reservations
    agree("reservation", line);

    std::printf("[vm-slow-test] ok: word %02X\n", g_vm_slow);
    return 0;
}
