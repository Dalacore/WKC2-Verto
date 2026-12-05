/* WKC local (r36): the production FIFO walker (cellGcmSys.c, fast walk) with WKC_FIFO_NOP / WKC_FIFO_DIRECT on
 * must do exactly what it does with both off, on random synthetic FIFOs (no game data):
 *   - runs of no-op headers (zero words and every other count-0 subchannel-0 encoding: type 0/2, any method, low bits
 *     0/1/3), mixed with RET-shaped and subchannel-1 count-0 words (NOT no-ops), method headers (subchannel 0 and 1,
 *     incrementing and non-incrementing, counts 1..40, the constant / program / reference / report / semaphore
 *     methods among them), forward JUMPs over garbage, CALL/RET into out-of-line lists, headers and runs that cross
 *     IO pages mapped to adjacent and to non-adjacent guest pages;
 *   - drained in random steps (put at random header boundaries, inside no-op runs too), and one FIFO longer than
 *     the walker's per-pass budget (1,048,576 headers) so a pass stops on the budget.
 * Compared after every drain: every engine / legacy-state call (method, value, order: an FNV-1a hash + count, and
 * the burst calls with their words), get, the call return offset, the last ring offset and the whole trace ring.
 * All four switch combinations against off/off. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "cellGcmSys.c"
#include <assert.h>
#include <stdlib.h>
uint8_t* vm_base;
uint32_t ppu_vm_size;
int g_resv_store_active;
uint32_t g_ww_lo, g_ww_hi;
void ppu_resv_break_store(uint64_t ea) { (void)ea; }
void ps3_ww_report_inline(uint32_t a, uint64_t v, int w) { (void)a; (void)v; (void)w; }
int spu_coh_is_reserved(uint32_t a) { (void)a; return 0; }
void spu_coh_notify_write(uint32_t a) { (void)a; }
void spu_lockline_lock(void) {}
void spu_lockline_unlock(void) {}
ps3_guest_caller_fn g_ps3_guest_caller;

static unsigned long long h_ev = 1469598103934665603ull, n_ev;
static void ev(u32 k, u32 a, u32 b) {
    const u32 x[3] = { k, a, b };
    const u8* p = (const u8*)x;
    for (int i = 0; i < 12; i++) { h_ev ^= p[i]; h_ev *= 1099511628211ull; }
    n_ev++;
}
int rsx_draw_engine_enabled(void) { return 1; }
int rsx_draw_engine_guest_buffer_read(u32 l, u32 o, u32 b) { (void)l; (void)o; (void)b; return 1; }
void rsx_draw_engine_guest_buffer_wrote(u32 l, u32 o, u32 b) { (void)l; (void)o; (void)b; }
void rsx_draw_engine_guest_read(u32 l, u32 o, u32 p, u32 w, u32 h) { (void)l; (void)o; (void)p; (void)w; (void)h; }
void rsx_draw_engine_guest_wrote(u32 l, u32 o, u32 p, u32 w, u32 h) { (void)l; (void)o; (void)p; (void)w; (void)h; }
void rsx_draw_engine_guest_access(u32 l, u32 o, u32 b) { (void)l; (void)o; (void)b; }
int rsx_draw_engine_resolve_read(u32 sl, u32 so, u32 sp, u32 ds, u32 dt, u32 dl, u32 d, u32 dp, u32 w, u32 h)
{ (void)sl; (void)so; (void)sp; (void)ds; (void)dt; (void)dl; (void)d; (void)dp; (void)w; (void)h; abort(); }
int rsx_live_draw_enabled(void) { return 0; }   /* the draw engine renders: the walker's fast walk is active */
int rsx_live_draw_blit(u32 sl, u32 sa, u32 sp, u32 dl, u32 da, u32 dp, u32 w, u32 h)
{ (void)sl; (void)sa; (void)sp; (void)dl; (void)da; (void)dp; (void)w; (void)h; abort(); }
void rsx_live_draw_note_resolve(u32 sl, u32 sa, u32 dl, u32 da) { (void)sl; (void)sa; (void)dl; (void)da; abort(); }
int rsx_live_draw_resolve_blit(u32 sl, u32 sa, u32 sp, u32 ds, u32 dt, u32 dl, u32 da, u32 dp,
                               u32 x, u32 y, u32 w, u32 h)
{ (void)sl; (void)sa; (void)sp; (void)ds; (void)dt; (void)dl; (void)da; (void)dp;
  (void)x; (void)y; (void)w; (void)h; abort(); }
PPU_THREAD_LOCAL ppu_context* g_active_ctx;
u32 g_rsx_last_reference;
void (*g_spu_put_hook)(u32 ea, u32 size);
int (*g_spu_put_copy_hook)(u32 ea, const void* src, u32 size);   /* WKC local (freeze fix) */
void ppu_dump_bctrl_ring(uint32_t n, const char* tag) { (void)n; (void)tag; abort(); }
void ppu_dump_guest_stack(ppu_context* ctx, const char* tag) { (void)ctx; (void)tag; abort(); }
void rsx_draw_engine_method(u32 method, u32 arg) { ev(1, method, arg); }
/* Bursts: accept or refuse by a fixed rule of their inputs (both paths see the same calls). */
int rsx_draw_engine_const_burst(u32 m, const u8* w, u32 n) {
    if ((m ^ n) & 1u) return 0;
    for (u32 i = 0; i < n; i++) { u32 v; memcpy(&v, w + 4 * i, 4); ev(2, m + 4 * i, v); }
    return 1;
}
int rsx_draw_engine_vp_burst(u32 m, const u8* w, u32 n) {
    if ((m >> 2 ^ n) & 1u) return 0;
    for (u32 i = 0; i < n; i++) { u32 v; memcpy(&v, w + 4 * i, 4); ev(3, m + 4 * i, v); }
    return 1;
}
void rsx_draw_engine_note_flip(u32 buffer_id) { (void)buffer_id; abort(); }
void rsx_draw_engine_set_display_buffer(u32 b, u32 l, u32 o, u32 p, u32 w, u32 h)
{ (void)b; (void)l; (void)o; (void)p; (void)w; (void)h; abort(); }
void rsx_live_draw_method(u32 method, u32 arg) { (void)method; (void)arg; abort(); }
void rsx_live_draw_set_display_buffer(u32 b, u32 l, u32 o, u32 p, u32 w, u32 h)
{ (void)b; (void)l; (void)o; (void)p; (void)w; (void)h; abort(); }
int rsx_process_method(rsx_state* state, u32 method, u32 data) { (void)state; ev(4, method, data); return 0; }
void rsx_raise_user_cmd(u32 arg) { (void)arg; abort(); }
void rsx_state_init(rsx_state* state) { memset(state, 0, sizeof(*state)); }

/* ---- random FIFO -------------------------------------------------------------------------------------------- */
static unsigned long long rs;
static u32 rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (u32)(rs >> 11); }
static u32 rn(u32 n) { return n ? rnd() % n : 0; }

enum { NPAGES = 5 };
static const u16 k_map[NPAGES] = { 4, 5, 7, 10, 11 };   /* IO page -> EA page: 0-1 adjacent, 1-2 / 2-3 not, 3-4 adjacent */
static u32 io_ea(u32 io) { return ((u32)k_map[io >> 20] << 20) | (io & 0xFFFFFu); }
static void wr(u32 io, u32 v) { vm_write32(io_ea(io), v); }

static u32 img_end, sub_at, sub_end;   /* main line [0x1000, img_end); out-of-line lists from sub_at */
static u32 bounds[1 << 21]; static u32 nb;   /* header boundaries on the main line where put may stop */

static u32 nop_word(void) {
    switch (rn(4)) {
    case 0: case 1: return 0u;
    case 2: return (rn(2) ? 0x40000000u : 0u) | (rnd() & 0x1FFCu) | (rn(2) ? 1u : 3u) * (rn(2));
    default: return (rnd() & 0x1FFCu) | (rn(2) ? 0x40000000u : 0u);
    }
}
static u32 rand_method(void) {
    static const u32 hot[] = { 0x1EFC, 0x1F00, 0x1F40, 0x0B80, 0x0BC0, 0x0050, 0x1800, 0x0064, 0x006C, 0x1808, 0x1D94,
                               0x0208, 0x0A20, 0x1E9C, 0x0280, 0x01B4 };
    return rn(3) ? hot[rn(sizeof hot / sizeof hot[0])] : (rnd() & 0x1FFCu);
}
/* one method header + data at io; returns the words used */
static u32 put_method(u32 io, u32 subch, u32 max_words) {
    u32 count = 1 + rn(rn(4) ? 8 : 40);
    if (count + 1 > max_words) count = max_words - 1;
    u32 m = rand_method();
    if (m == 0x0068u) m = 0x006Cu;
    if (m >= 0x1F00u && m < 0x1F80u && m + count * 4 > 0x1F80u && rn(2)) m = 0x1F00u;
    const u32 ni = rn(5) == 0 ? 0x40000000u : 0u;
    wr(io, ni | (count << 18) | (subch << 13) | m);
    for (u32 i = 0; i < count; i++) wr(io + 4 + 4 * i, rnd());
    return count + 1;
}
/* an out-of-line list (methods + no-op runs + RET) at sub_at; returns its IO offset */
static u32 put_list(void) {
    const u32 at = sub_at; u32 io = at;
    const u32 items = 1 + rn(6);
    for (u32 k = 0; k < items && io + 64 < sub_end; k++) {
        if (rn(2)) { u32 r = 1 + rn(40); while (r-- && io + 8 < sub_end) { wr(io, nop_word()); io += 4; } }
        else io += 4 * put_method(io, 0, 20);
    }
    wr(io, 0x00020000u); io += 4;
    sub_at = io;
    return at;
}
static void build(u32 main_bytes, int budget_case) {
    memset(vm_base + (4u << 20), 0xCD, 2u << 20); memset(vm_base + (7u << 20), 0xCD, 1u << 20);
    memset(vm_base + (10u << 20), 0xCD, 2u << 20);
    nb = 0;
    u32 io = 0x1000; const u32 end = 0x1000 + main_bytes;
    sub_at = 0x4C0000; sub_end = 0x4FF000;   /* lists in IO page 4 tail */
    bounds[nb++] = io;
    while (io + 0x400 < end) {
        const u32 r = rn(100);
        if (budget_case && r < 90) {   /* long no-op runs, method headers in between */
            u32 len = 1000 + rn(60000); if (io + 4 * len + 0x400 > end) len = (end - 0x400 - io) / 4;
            for (u32 i = 0; i < len; i++) { wr(io, rn(50) ? 0u : nop_word()); io += 4; if (!rn(9000)) bounds[nb++] = io; }
        } else if (r < 35) {           /* a no-op run; put may stop inside it */
            u32 len = 1 + rn(rn(10) ? 300 : 6000);
            for (u32 i = 0; i < len && io + 0x400 < end; i++) { wr(io, nop_word()); io += 4; if (!rn(64)) bounds[nb < (1u << 21) ? nb++ : nb] = io; }
        } else if (r < 39) {           /* count-0 words that are NOT no-ops for the skip: RET shape is excluded (no call
                                        * context -> it is not emitted on the main line), subchannel 1/7 count 0 */
            wr(io, ((rn(2) ? 1u : 3u) << 13) | (rnd() & 0x1FFCu)); io += 4;
        } else if (r < 80) {
            io += 4 * put_method(io, 0, 41);
        } else if (r < 86) {
            io += 4 * put_method(io, 1, 9);
        } else if (r < 92) {           /* forward JUMP over garbage */
            const u32 gap = rn(4) * 4 + (rn(8) == 0 ? 0x40 : 0);
            wr(io, 0x20000000u | (io + 4 + gap));
            for (u32 g = 0; g < gap; g += 4) wr(io + 4 + g, rn(2) ? 0u : 0x7FFFFFFFu);
            io += 4 + gap;
        } else if (r < 97) {           /* CALL an out-of-line list */
            if (sub_at + 0x400 < sub_end) { wr(io, put_list() | 2u); io += 4; }
        } else {                       /* a header right before a page end (crosses into the next page) */
            const u32 pe = (io | 0xFFFFFu) + 1u;
            if (pe - io < 0x200 && pe + 0x400 < end) { while (pe - io > 8) { wr(io, 0); io += 4; } io += 4 * put_method(io, 0, 41); }
        }
        if (nb < (1u << 21)) bounds[nb++] = io;
    }
    img_end = io;
    bounds[nb++] = io;
}

typedef struct { u32 get, call, last, tri; u32 tro[GCM_TRACE_N], trw[GCM_TRACE_N]; unsigned long long h, n; } snap;
static void reset_walker(int nop, int direct) {
    s_fifo_getoff = 0x1000; s_fifo_calloff = 0; s_last_ring_off = 0; s_tr_i = 0;
    memset(s_tr_off, 0, sizeof s_tr_off); memset(s_tr_w, 0, sizeof s_tr_w);
    s_sema_offset = 0;
    s_r36_nop = nop; s_r36_direct = direct;
    h_ev = 1469598103934665603ull; n_ev = 0;
}
static void take(snap* s) {
    s->get = s_fifo_getoff; s->call = s_fifo_calloff; s->last = s_last_ring_off; s->tri = s_tr_i;
    memcpy(s->tro, s_tr_off, sizeof s->tro); memcpy(s->trw, s_tr_w, sizeof s->trw); s->h = h_ev; s->n = n_ev;
}
static int same(const snap* a, const snap* b) {
    return a->get == b->get && a->call == b->call && a->last == b->last && a->tri == b->tri && a->h == b->h &&
           a->n == b->n && !memcmp(a->tro, b->tro, sizeof a->tro) && !memcmp(a->trw, b->trw, sizeof a->trw);
}
static u32 stops[4096]; static u32 nstops;
static snap* ref; static u32 nref;
static unsigned long long total_events, total_drains, budget_stops;
static unsigned long long skipped_total, direct_hdrs;
static void run(int nop, int direct, int record) {
    u32 at = 0;
    reset_walker(nop, direct);
    s_r36_nop_skipped = 0;
    for (u32 k = 0; k < nstops; k++) {
        vm_write32(GCM_CONTROL_GUEST_ADDR, stops[k]);
        u32 passes = 0;
        do {
            const u32 before = s_fifo_getoff;
            cellGcm_rsx_process_fifo();
            if (s_fifo_getoff != stops[k]) { budget_stops += record; assert(s_fifo_getoff != before); }
            snap s; take(&s);
            if (record) { assert(nref < 65536); ref[nref++] = s; }
            else {
                if (at >= nref || !same(&s, &ref[at])) {
                    fprintf(stderr, "MISMATCH nop=%d direct=%d stop %u pass %u: get %08X/%08X last %08X/%08X tri %u/%u ev %llu/%llu\n",
                            nop, direct, k, passes, s.get, ref[at].get, s.last, ref[at].last, s.tri, ref[at].tri, s.n, ref[at].n);
                    exit(1);
                }
                at++;
            }
            passes++;
        } while (s_fifo_getoff != stops[k] && passes < 8);
        assert(s_fifo_getoff == stops[k]);
        if (record) total_drains++;
    }
    if (record) total_events += n_ev;
    else assert(at == nref);
    if (nop) skipped_total += s_r36_nop_skipped; else assert(s_r36_nop_skipped == 0);
}
int main(int argc, char** argv) {
    const u32 cases = argc > 1 ? (u32)atoi(argv[1]) : 160;
    /* RSX_ENGINE_PHASES makes the skip count what it skipped (s_r36_nop_skipped): proof the new path ran. */
    _putenv("RSX_ENGINE_PHASES=1");
    ppu_vm_size = 16u << 20; vm_base = calloc(1, ppu_vm_size); assert(vm_base);
    ref = calloc(65536, sizeof(snap)); assert(ref);
    s_config.localAddress = 12u << 20; s_config.localSize = 2u << 20;
    memset(s_ea_address_table, 0xff, sizeof s_ea_address_table);
    for (u32 p = 0; p < NPAGES; p++) s_ea_address_table[p] = k_map[p];
    ppu_hle_inject_base = 15u << 20; s_gcm_syscall_mode = 1;
    unsigned long long words = 0, nopw = 0;
    for (u32 c = 0; c < cases; c++) {
        rs = 0x9E3779B97F4A7C15ull * (c + 1) ^ 0x5DEECE66Dull;
        const int budget_case = c == 0 || c == cases - 1;
        const u32 bytes = budget_case ? 0x4A0000u : (0x2000u + rn(c % 4 == 3 ? 0x380000u : 0x60000u)) & ~3u;
        build(bytes, budget_case);
        for (u32 io = 0x1000; io < img_end; io += 4) { const u32 w = vm_read32(io_ea(io)); words++; nopw += w == 0; }
        /* drain stops: random increasing boundaries, the last one the end */
        nstops = 0;
        u32 i = 0;
        while (!budget_case && i < nb - 1 && nstops < 4000) {
            i += 1 + rn(budget_case ? 2 : (rn(4) ? 40 : 400));
            if (i >= nb - 1) break;
            if (!nstops || bounds[i] > stops[nstops - 1]) stops[nstops++] = bounds[i];
        }
        if (!nstops || stops[nstops - 1] != bounds[nb - 1]) stops[nstops++] = bounds[nb - 1];
        nref = 0;
        run(0, 0, 1);
        run(1, 0, 0); run(0, 1, 0); run(1, 1, 0);
    }
    printf("FIFO no-op skip + direct words == old walker: %u FIFOs, %llu words (%llu zero), %llu drains (%llu budget stops), "
           "%llu engine/state calls, all 3 switch combinations identical after every drain\n",
           cases, words, nopw, total_drains, budget_stops, total_events);
    printf("no-op headers taken by the skip (after the first of a run), summed over the two skip-on combinations: %llu\n", skipped_total);
    assert(budget_stops >= 2 && skipped_total > 0);
    free(ref); free(vm_base);
    return 0;
}
