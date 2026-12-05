/* WKC local (r34): the production WKC_VPC_DELTA (vk_eng_bind_vs_constants_delta) and WKC_VPC_SPARSE
 * (vk_vpc_scan, vk_vpc_sparse_prepare) helpers on top of the production constant reuse, against synthetic
 * upload arenas.
 *
 * The property a draw needs: the uniform block vk_eng_constant_take returns for stage 0 holds the CURRENT
 * constant file in every slot the pipeline's vertex program reads (all 512 when it is not a sparse one) and
 * the viewport epilogue. Random streams of constant changes (slots and epilogue), delta and full binds, binds
 * of another block (the instancing fallback), pipelines with random read ranges or none, interleaved
 * fragment-constant takes and arena switches, in all four switch combinations. Plus the HLSL scanner on the
 * shapes the decompiler and the engine's rewrites emit. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "rsx_constant_reuse.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint64_t VkDeviceSize;
typedef uint64_t VkBuffer;
#define VK_NULL_HANDLE 0
typedef struct { uint64_t buf, size; void* ptr; } vk_buffer;
typedef struct { u32 vs_clo, vs_chi; int vs_crange; } vk_eng_pipe;
static struct { int on; VkDeviceSize ps_off; vk_buffer ubo; } s_g;
static struct { u32 vs_bytes, ps_bytes, warned; } s_e2;
static struct {
    vk_buffer ubo;
    VkDeviceSize vpos, ipos, upos, spos, ubo_align;
    uint64_t pool, split_pool;
    u32 nsets, nsplit;
    u8 *vsc, *psc;
} s_eb;
static struct { uint64_t device; } s_vk;
static rsx_constant_reuse s_constant_reuse;
static int s_constant_reuse_on = 1;
static void pvkResetDescriptorPool(uint64_t device, uint64_t pool, unsigned flags) { (void)device; (void)pool; (void)flags; }
#define VK_LOG(...) ((void)0)
static struct { int valid; } s_desc_last;
static unsigned s_dc_gen;
unsigned long long wkc_rsx_beph[16];
int wkc_rsx_ph_on = 1;
#include "vk-vpc-fixture.inc"

#define CB VK_VPC_BYTES
static u8 arena[2][1u << 17];
static unsigned slot;
static unsigned rs = 0x51ab1e5u;
static unsigned rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static void activate(unsigned t)
{
    slot = t;
    s_eb.ubo.buf = t + 1u; s_eb.ubo.ptr = arena[t]; s_eb.ubo.size = sizeof arena[t];
    memset(arena[t], 0xEE, sizeof arena[t]);   /* stale bytes a sparse block leaves unwritten */
    vk_eng_batch_reset();
}

static void scan_case(const char* hlsl, int crange, u32 lo, u32 hi)
{
    vk_eng_pipe q;
    vk_vpc_scan(hlsl, &q);
    assert(q.vs_crange == crange);
    if (crange) assert(q.vs_clo == lo && q.vs_chi == hi);
}

int main(void)
{
    /* the scanner */
    scan_case("cbuffer VPConst : register(b0) {\n    float4 vp_c[512];\n    float4 vp_posscale;\n    float4 vp_posoffset;\n};\n"
              "    r[0] = (vp_c[3]).xyzw * (vp_c[17]).x + vp_posoffset.x;\n", 1, 3, 17);
    scan_case("    float4 vp_c[512];\n    r[1] = (vp_c[(5u + a0.x) & 511u]).xyzw;\n", 0, 0, 0);
    scan_case("    float4 vp_c[512];\nfloat4 rsx_c(uint i) {\n    return vp_c[i];\n}\n", 0, 0, 0);
    scan_case("    float4 vp_c[512];\n    z = myvp_c[3] + vp_cx[2] + (vp_c[9]).x;\n", 1, 9, 9);
    scan_case("    float4 vp_c[512];\n    w = vp_c [3];\n", 0, 0, 0);
    scan_case("    float4 vp_c[512];\n", 1, 0, 0);
    scan_case("    q = vp_c[512];\n", 0, 0, 0);
    scan_case("    q = vp_c[600];\n", 0, 0, 0);
    scan_case("    q = vp_c[];\n", 0, 0, 0);
    scan_case("(vp_c[0]) + (vp_c[511])", 1, 0, 511);
    scan_case(NULL, 0, 0, 0);

    s_g.on = 1; s_g.ps_off = CB; s_vk.device = 1; s_eb.ubo_align = 256;
    vk_eng_pipe pipes[16];
    for (unsigned i = 0; i < 16; i++) {
        const u32 a = rnd() % 512u, b = rnd() % 512u;
        pipes[i].vs_crange = (i % 4u) != 3u;
        pipes[i].vs_clo = a < b ? a : b; pipes[i].vs_chi = a < b ? b : a;
        if (i == 0) { pipes[i].vs_clo = 0; pipes[i].vs_chi = 3; }        /* the built-in pair */
        if (i == 1) { pipes[i].vs_clo = 100; pipes[i].vs_chi = 100; }
    }
    static u8 cb[CB], other[CB];
    unsigned long long checked = 0, reused = 0, sparse_blocks = 0;
    for (unsigned mode = 0; mode < 4; mode++) {
        const int delta = mode & 1, sparse = (mode >> 1) & 1;
        s_e2.vs_bytes = 0; s_constant_reuse.stage[0].valid = 0;
        for (unsigned i = 0; i < CB; i++) cb[i] = (u8)rnd();
        activate(0);
        int ok = 0;
        u32 lo = 0, hi = CB;   /* changed bytes since the last bind of cb */
        uint64_t last_off = ~0ull;
        const unsigned long long sb0 = wkc_rsx_beph[13];
        for (unsigned it = 0; it < 150000u; it++) {
            const unsigned k = rnd() % 4u;
            for (unsigned j = 0; j < k; j++) {
                const u32 s = (rnd() % 8u) ? rnd() % 514u : 512u + rnd() % 2u;
                for (unsigned b = 0; b < 16; b++) cb[s * 16u + b] = (u8)rnd();
                if (s * 16u < lo) lo = s * 16u;
                if (s * 16u + 16u > hi) hi = s * 16u + 16u;
            }
            if (!(rnd() % 40u)) {   /* the instancing fallback binds another block */
                for (unsigned i = 0; i < CB; i++) other[i] = (u8)rnd();
                vk_eng_bind_vs_constants(NULL, other, CB);
                assert(!memcmp(s_eb.vsc, other, CB));
                ok = 0;
            }
            if (k || !ok || !(rnd() % 3u)) {   /* the engine binds when something changed */
                if (delta && ok) vk_eng_bind_vs_constants_delta(NULL, cb, CB, lo, hi, (rnd() % 8u) == 0);
                else vk_eng_bind_vs_constants(NULL, cb, CB);
                ok = 1; lo = CB; hi = 0;
            }
            assert(!memcmp(s_eb.vsc, cb, CB));
            if (!vk_eb_fits(&s_eb.ubo, s_eb.upos, CB + 2u * 256u + 512u, 256)) activate(slot ^ 1u);
            if (!(rnd() % 5u)) (void)vk_eb_take(&s_eb.ubo, &s_eb.upos, other, 1u + rnd() % 512u, 256);   /* a PS take */
            const vk_eng_pipe* P = &pipes[rnd() % 16u];
            if (sparse) vk_vpc_sparse_prepare(P, CB);
            const uint64_t off = vk_eng_constant_take(0, s_e2.vs_bytes ? s_eb.vsc : NULL, CB);
            assert(off % 256u == 0 && off + CB <= s_eb.upos && s_eb.upos <= s_eb.ubo.size);
            if (off == last_off) reused++;
            last_off = off;
            const u8* blk = arena[slot] + off;
            const u32 a = (sparse && P->vs_crange) ? P->vs_clo : 0u, b = (sparse && P->vs_crange) ? P->vs_chi : 511u;
            assert(!memcmp(blk + a * 16u, cb + a * 16u, (size_t)(b - a + 1u) * 16u));
            assert(!memcmp(blk + 512u * 16u, cb + 512u * 16u, 32u));
            if (!sparse || !P->vs_crange) assert(!memcmp(blk, cb, CB));
            checked++;
        }
        if (sparse) { assert(wkc_rsx_beph[13] > sb0); sparse_blocks += wkc_rsx_beph[13] - sb0; }
        else assert(wkc_rsx_beph[13] == sb0);
    }
    assert(reused > 1000);
    printf("vpc: %llu draws checked (%llu reused a block, %llu sparse blocks) in 4 switch combinations\n",
           checked, reused, sparse_blocks);
    return 0;
}
