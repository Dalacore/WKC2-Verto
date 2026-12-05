/* WKC local (r33): WKC_TEX_POOL free-range list (libs/video/rsx_tex_pool_ranges.h) against a byte map.
 * Random takes (sizes 1 B .. 6 MB, alignments 1 .. 64 KB powers of two) and gives in random order on a 128 MB block:
 * every placement is aligned, inside the block and on free bytes only; the free list stays sorted, non-empty and
 * never has two touching ranges; used == bytes in use; after giving everything back the list is one range [0, size).
 * Also: an exact fit removes the range, a head-split keeps the head, first fit is lowest offset. */
#include "rsx_tex_pool_ranges.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)
#define UNIT 512u   /* byte map granularity: all test sizes/alignments are multiples of it */

static unsigned long long s_rng = 0x9E3779B97F4A7C15ull;
static unsigned long long rnd(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17; return s_rng; }

static int list_ok(const rsx_tp_list* L, const unsigned char* map, uint64_t size)
{
    uint64_t free_bytes = 0;
    for (uint32_t i = 0; i < L->nfr; i++) {
        if (!L->fr[i].size || L->fr[i].off + L->fr[i].size > size) return 0;
        if (i && L->fr[i - 1].off + L->fr[i - 1].size >= L->fr[i].off) return 0;   /* sorted, not touching */
        for (uint64_t u = L->fr[i].off / UNIT; u < (L->fr[i].off + L->fr[i].size) / UNIT; u++) if (map[u]) return 0;
        free_bytes += L->fr[i].size;
    }
    return free_bytes + L->used == size;
}

int main(void)
{
    const uint64_t size = 128ull << 20;
    rsx_tp_list L;
    CHECK(rsx_tp_init(&L, size) == 0 && L.nfr == 1 && L.fr[0].off == 0 && L.fr[0].size == size);
    /* shapes */
    uint64_t a, b, c;
    CHECK(rsx_tp_take(&L, 4096, 1, &a) == 1 && a == 0 && L.nfr == 1 && L.fr[0].off == 4096);
    CHECK(rsx_tp_take(&L, 100, 65536, &b) == 1 && b == 65536 && L.nfr == 2);       /* head [4096,65536) kept */
    CHECK(rsx_tp_take(&L, 65536 - 4096, 1, &c) == 1 && c == 4096 && L.nfr == 1);  /* exact fit removes it */
    CHECK(rsx_tp_take(&L, size, 1, &c) == 0);                                       /* no room */
    CHECK(rsx_tp_give(&L, 4096, 65536 - 4096) == 0 && rsx_tp_give(&L, 0, 4096) == 0 && rsx_tp_give(&L, 65536, 100) == 0);
    CHECK(L.nfr == 1 && L.fr[0].off == 0 && L.fr[0].size == size && L.used == 0);
    /* random against a byte map */
    unsigned char* map = (unsigned char*)calloc(size / UNIT, 1);
    struct { uint64_t off, size; } live[4096];
    unsigned nlive = 0, takes = 0, gives = 0, fails = 0;
    CHECK(map != NULL);
    for (int step = 0; step < 200000; step++) {
        const int do_take = nlive == 0 || (nlive < 4096 && (rnd() % 100) < 55);
        if (do_take) {
            const uint64_t sz = ((rnd() % (6u << 20)) / UNIT + 1u) * UNIT;
            const uint64_t al = (uint64_t)UNIT << (rnd() % 8u);
            uint64_t o;
            const int r = rsx_tp_take(&L, sz, al, &o);
            CHECK(r == 0 || r == 1);
            if (r == 1) {
                CHECK(o % al == 0 && o + sz <= size);
                for (uint64_t u = o / UNIT; u < (o + sz) / UNIT; u++) { CHECK(!map[u]); map[u] = 1; }
                live[nlive].off = o; live[nlive].size = sz; nlive++; takes++;
            } else fails++;
        } else {
            const unsigned k = (unsigned)(rnd() % nlive);
            for (uint64_t u = live[k].off / UNIT; u < (live[k].off + live[k].size) / UNIT; u++) map[u] = 0;
            CHECK(rsx_tp_give(&L, live[k].off, live[k].size) == 0);
            live[k] = live[--nlive]; gives++;
        }
        if (!(step & 255)) CHECK(list_ok(&L, map, size));
    }
    CHECK(list_ok(&L, map, size));
    while (nlive) {
        nlive--;
        for (uint64_t u = live[nlive].off / UNIT; u < (live[nlive].off + live[nlive].size) / UNIT; u++) map[u] = 0;
        CHECK(rsx_tp_give(&L, live[nlive].off, live[nlive].size) == 0);
    }
    CHECK(L.nfr == 1 && L.fr[0].off == 0 && L.fr[0].size == size && L.used == 0);
    free(map);
    rsx_tp_release(&L);
    printf("tex pool ranges: %u takes, %u gives, %u no-room, all consistent\n", takes, gives, fails);
    return 0;
}
