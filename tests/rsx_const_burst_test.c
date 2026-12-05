/* WKC local (r34): WKC_CONST_BURST and the WKC_VPC_DELTA written range, against the production dispatcher.
 *
 * 1. rsx_dispatch_const_words must leave EXACTLY the state rsx_dispatch_method leaves when the same burst is sent
 *    word by word: two dispatchers get the same random stream (upload-id changes, bursts at every start word and
 *    length -- slots past 511 included --, renderer range resets, seeds), one word by word, one by burst; the
 *    whole struct is compared regularly and the touched parts after every step, and touch calls are counted.
 * 2. Out-of-window bursts are refused (0) and change nothing.
 * 3. The vpd range: an engine-side copy refreshed only over vpd_lo..vpd_hi (then reset) always equals the
 *    constant file -- through init, seeds and every write.
 * 4. (r34d) rsx_dispatch_vp_words (transform-PROGRAM upload bursts) the same way: random load slots (past the
 *    end too), start lanes, re-uploads of the stored words and new words; touch calls = changed words + words
 *    past the end, and vp_changes (the WKC_VP_SERIAL key) moves only when a stored word changes. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "rsx_dispatch.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static rsx_dispatch A, B;
static unsigned touches[2], cur;
static void on_touch(void* user, const rsx_dispatch* r, u32 method) { (void)user; (void)r; (void)method; touches[cur]++; }
static unsigned rs = 0x9e3779b9u;
static unsigned rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static u32 eng[RSX_DSP_NUM_CONSTANTS][4];   /* the engine's copy (vp_cb), refreshed over vpd only */

static void both(u32 method, u32 arg)
{
    cur = 0; rsx_dispatch_method(&A, method, arg);
    cur = 1; rsx_dispatch_method(&B, method, arg);
}
static void sync_engine(rsx_dispatch* r)
{
    if (r->vpd_lo <= r->vpd_hi) {
        assert(r->vpd_hi < RSX_DSP_NUM_CONSTANTS);
        memcpy(eng[r->vpd_lo], r->constants[r->vpd_lo], (size_t)(r->vpd_hi - r->vpd_lo + 1u) * 16u);
    }
    r->vpd_lo = 0xFFFFFFFFu; r->vpd_hi = 0;
    assert(!memcmp(eng, r->constants, sizeof eng));
}

int main(void)
{
    rsx_dispatch_sink sink;
    memset(&sink, 0, sizeof sink);
    sink.touch = on_touch;
    rsx_dispatch_init(&A, &sink);
    rsx_dispatch_init(&B, &sink);
    assert(A.vpd_lo == 0 && A.vpd_hi == RSX_DSP_NUM_CONSTANTS - 1);
    A.cw_lo = B.cw_lo = 0xFFFFFFFFu; A.cw_hi = B.cw_hi = 0;
    memset(eng, 0xAB, sizeof eng);
    sync_engine(&B);   /* init marked everything */
    A.vpd_lo = 0xFFFFFFFFu; A.vpd_hi = 0;
    unsigned bursts = 0, words = 0, edge = 0, vbursts = 0, vwords = 0, vchanged = 0;
    for (unsigned it = 0; it < 400000u; it++) {
        const unsigned r = rnd() % 64u;
        if (r < 6) {
            const u32 id = (r == 0) ? 480u + rnd() % 40u : rnd() % 520u;   /* near and past slot 511 too */
            both(0x1EFC, id);
        } else if (r == 6) {
            A.cw_lo = B.cw_lo = 0xFFFFFFFFu; A.cw_hi = B.cw_hi = 0;      /* the renderer's per-draw reset */
        } else if (r == 7) {
            sync_engine(&B);
            A.vpd_lo = 0xFFFFFFFFu; A.vpd_hi = 0;
        } else if (r == 8 && !(rnd() % 50u)) {
            static u32 seed[RSX_DSP_NUM_CONSTANTS * 4];
            const u32 n = rnd() % (RSX_DSP_NUM_CONSTANTS * 4 + 1);
            for (u32 i = 0; i < n; i++) seed[i] = rnd();
            rsx_dispatch_seed_transform_constants(&A, seed, n);
            rsx_dispatch_seed_transform_constants(&B, seed, n);
            assert(B.vpd_lo == 0 && B.vpd_hi == RSX_DSP_NUM_CONSTANTS - 1);
        } else if (r >= 9 && r < 30) {
            /* (r34d) a transform-PROGRAM upload burst: a new load slot now and then (past the end too), a start
             * lane anywhere, words either the ones already stored (a re-upload: no touch, no change) or new */
            if (r == 9) both(0x1E9C, (rnd() % 8u) ? rnd() % 512u : 500u + rnd() % 20u);
            const u32 w0 = rnd() % 32u, count = 1u + rnd() % (32u - w0);
            const int same = (rnd() % 3u) != 0;
            u32 val[32]; u8 be[32 * 4];
            u32 ld = A.regs[0x1E9C >> 2], oor = 0;
            for (u32 i = 0; i < count; i++) {
                const u32 lane = (w0 + i) & 3u, pos = ld * 4u + lane;
                if (pos >= RSX_DSP_VP_WORDS) oor++;
                val[i] = (same && pos < RSX_DSP_VP_WORDS && (rnd() % 16u)) ? A.vp[pos] : rnd();
                if (lane == 3u) ld++;
                be[4 * i] = (u8)(val[i] >> 24); be[4 * i + 1] = (u8)(val[i] >> 16);
                be[4 * i + 2] = (u8)(val[i] >> 8); be[4 * i + 3] = (u8)val[i];
            }
            const u32 ch0 = A.vp_changes;
            const unsigned t0 = touches[0];
            cur = 0;
            for (u32 i = 0; i < count; i++) rsx_dispatch_method(&A, 0x0B80u + (w0 + i) * 4u, val[i]);
            cur = 1;
            assert(rsx_dispatch_vp_words(&B, 0x0B80u + w0 * 4u, be, count) == 1);
            assert(!memcmp(A.vp, B.vp, sizeof A.vp));
            assert(A.vp_changes == B.vp_changes && A.regs[0x1E9C >> 2] == B.regs[0x1E9C >> 2]);
            assert(A.vp_changes - ch0 + oor == touches[0] - t0);   /* touches = changed words + words past the end */
            vbursts++; vwords += count; vchanged += A.vp_changes - ch0;
        } else {
            const u32 w0 = rnd() % 32u, count = 1u + rnd() % (32u - w0);
            u32 val[32]; u8 be[32 * 4];
            for (u32 i = 0; i < count; i++) {
                val[i] = rnd();
                be[4 * i] = (u8)(val[i] >> 24); be[4 * i + 1] = (u8)(val[i] >> 16);
                be[4 * i + 2] = (u8)(val[i] >> 8); be[4 * i + 3] = (u8)val[i];
            }
            cur = 0;
            for (u32 i = 0; i < count; i++) rsx_dispatch_method(&A, 0x1F00u + (w0 + i) * 4u, val[i]);
            cur = 1;
            assert(rsx_dispatch_const_words(&B, 0x1F00u + w0 * 4u, be, count) == 1);
            bursts++; words += count;
            if (A.regs[0x1EFC >> 2] + ((w0 + count - 1u) >> 2) >= RSX_DSP_NUM_CONSTANTS) edge++;
        }
        assert(!memcmp(A.constants, B.constants, sizeof A.constants));
        assert(A.constants_serial == B.constants_serial);
        if (!(A.cw_lo == B.cw_lo && A.cw_hi == B.cw_hi && A.vpd_lo == B.vpd_lo && A.vpd_hi == B.vpd_hi))
            fprintf(stderr, "it %u r %u: cw %u..%u vs %u..%u, vpd %u..%u vs %u..%u\n", it, r, A.cw_lo, A.cw_hi, B.cw_lo, B.cw_hi, A.vpd_lo, A.vpd_hi, B.vpd_lo, B.vpd_hi);
        assert(A.cw_lo == B.cw_lo && A.cw_hi == B.cw_hi && A.vpd_lo == B.vpd_lo && A.vpd_hi == B.vpd_hi);
        assert(!memcmp(&A.regs[0x1F00 >> 2], &B.regs[0x1F00 >> 2], 32 * 4));
        assert(!memcmp(&A.seen[0x1F00 >> 2], &B.seen[0x1F00 >> 2], 32 * 4));
        assert(touches[0] == touches[1]);
        if (!(it % 4099u)) assert(!memcmp(&A, &B, sizeof A));
    }
    assert(!memcmp(&A, &B, sizeof A));
    sync_engine(&B);
    /* refused: past the window, empty, below it -- nothing changes */
    {
        static rsx_dispatch C;
        memcpy(&C, &B, sizeof C);
        const u8 w[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
        assert(rsx_dispatch_const_words(&B, 0x1F00u + 30u * 4u, w, 3) == 0);
        assert(rsx_dispatch_const_words(&B, 0x1F00u, w, 0) == 0);
        assert(rsx_dispatch_const_words(&B, 0x1EFC, w, 1) == 0);
        assert(rsx_dispatch_const_words(&B, 0x1F80, w, 1) == 0);
        assert(rsx_dispatch_vp_words(&B, 0x0B80u + 31u * 4u, w, 2) == 0);
        assert(rsx_dispatch_vp_words(&B, 0x0B7C, w, 1) == 0);
        assert(rsx_dispatch_vp_words(&B, 0x0B80, w, 0) == 0);
        assert(!memcmp(&C, &B, sizeof C));
    }
    printf("const burst: %u bursts, %u words (%u reaching past slot 511) identical to the word path; vpd copy exact\n",
           bursts, words, edge);
    printf("program burst: %u bursts, %u words (%u changed a stored word) identical to the word path\n",
           vbursts, vwords, vchanged);
    return 0;
}
