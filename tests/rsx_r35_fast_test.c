/* WKC local (r35): the draw engine's r35 fast paths (libs/video/rsx_r35_fast.h) against the reference code they
 * replace, copied here from rsx_draw_engine.c as it was before r35 (rsx_draw_engine.c.pre-r35):
 *
 * 1. r35_idx_decode == dc_fetch's index loop (dc_push_ref + rsx_restart_cut_push) followed by eng_raw_prepare's
 *    element loop: references, cuts, elements and their range, over random multi-batch draws (u16 / u32 indices,
 *    restart on / off with restart-heavy streams, base indices that wrap the 20-bit element).
 * 2. r35_tex_masks / r35_vtex_mask == eng_cube_mask, eng_shadow_mask (with and without depth compare),
 *    eng_unnorm_units (masks and sizes) and eng_vtex_mask built on rsx_dsp_get_texture / _vertex_texture, over
 *    random register files.
 * 3. r35_span_get == eng_texture_span on random argument streams with repeats and slot collisions.
 * 4. The pipeline-key tail memo (r35_pk_*) gives, for every draw of a random stream with repeats and single-field
 *    near-misses (every key input mutated in turn, plus the two render-state fields the key does not read), exactly
 *    the key the reference hashing gives. A missing input would show as a near-miss returning a stale key. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "rsx_r35_fast.h"
#include "rsx_texture_layout.h"
#include "rsx_vertex_formats.h"
#include "rsx_fp_decompiler.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned rs_ = 0x2545F491u;
static unsigned rnd(void) { rs_ ^= rs_ << 13; rs_ ^= rs_ >> 17; rs_ ^= rs_ << 5; return rs_; }

/* ---- 1. index decode -------------------------------------------------------------------------------- */
static rsx_vertex_ref* ref_refs; static u32 ref_n, ref_cap;
static u32* ref_cuts; static u32 ref_ncuts, ref_capcuts;
static int ref_push(u32 vertex_id, u32 base_index)   /* dc_push_ref */
{
    if (ref_n >= ref_cap) {
        const u32 next = ref_cap ? ref_cap * 2u : 4096u;
        rsx_vertex_ref* r = (rsx_vertex_ref*)realloc(ref_refs, (size_t)next * sizeof(*r));
        if (!r) return 0;
        ref_refs = r; ref_cap = next;
    }
    ref_refs[ref_n].vertex_id = vertex_id; ref_refs[ref_n].base_index = base_index; ref_n++;
    return 1;
}
static void test_idx(void)
{
    static u8 buf[8][4096 * 4];
    static rsx_vertex_ref frefs[8 * 4096]; static u32 frel[8 * 4096], rrel[8 * 4096];
    u32* fcuts = NULL; u32 fncuts = 0, fcapcuts = 0;
    unsigned long long refs_total = 0, cuts_total = 0;
    for (int it = 0; it < 20000; it++) {
        const int is_u32 = rnd() & 1, restart_en = (rnd() % 3) != 0;
        const u32 esz = is_u32 ? 4u : 2u;
        const u32 restart_val = (rnd() & 1) ? (is_u32 ? 0xFFFFFFFFu : 0xFFFFu) : (rnd() & 7u);
        const u32 base_index = (rnd() & 3) ? (rnd() & 0xFFu) : rnd();
        const u32 nb = 1 + rnd() % 8;
        u32 counts[8];
        for (u32 b = 0; b < nb; b++) {
            counts[b] = (rnd() & 7) ? rnd() % 1500u : rnd() % 4097u;
            const int mode = rnd() % 4;
            for (u32 i = 0; i < counts[b]; i++) {
                u32 v = mode == 0 ? rnd() : mode == 1 ? (rnd() & 15u) : mode == 2 ? (0xFFFF0u + (rnd() & 31u)) : (rnd() & 0xFFFu);
                if (restart_en && (rnd() % 13) == 0) v = restart_val;
                if (is_u32) { buf[b][i * 4] = (u8)(v >> 24); buf[b][i * 4 + 1] = (u8)(v >> 16); buf[b][i * 4 + 2] = (u8)(v >> 8); buf[b][i * 4 + 3] = (u8)v; }
                else { buf[b][i * 2] = (u8)(v >> 8); buf[b][i * 2 + 1] = (u8)v; }
            }
        }
        /* reference: dc_fetch's loop, then eng_raw_prepare's */
        ref_n = 0; ref_ncuts = 0;
        for (u32 b = 0; b < nb; b++)
            for (u32 i = 0; i < counts[b]; i++) {
                const u8* p = buf[b] + (size_t)i * esz;
                const u32 index = is_u32 ? (((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3])
                                         : (u32)((p[0] << 8) | p[1]);
                if (restart_en && index == restart_val) { assert(rsx_restart_cut_push(&ref_cuts, &ref_ncuts, &ref_capcuts, ref_n)); continue; }
                assert(ref_push(index, base_index));
            }
        u32 rfirst = 0xFFFFFFFFu, rlast = 0;
        for (u32 i = 0; i < ref_n; i++) {
            const u32 e = rsx_vertex_element_index(ref_refs[i].vertex_id, ref_refs[i].base_index, 0, 0);
            rrel[i] = e;
            if (e < rfirst) rfirst = e;
            if (e > rlast) rlast = e;
        }
        /* fast */
        r35_idx_out o;
        fncuts = 0;
        o.refs = frefs; o.rel = frel; o.n = 0; o.first = 0xFFFFFFFFu; o.last = 0;
        o.cuts = &fcuts; o.n_cuts = &fncuts; o.cap_cuts = &fcapcuts;
        for (u32 b = 0; b < nb; b++)
            if (counts[b]) assert(r35_idx_decode(&o, buf[b], counts[b], is_u32, restart_en, restart_val, base_index));
        assert(o.n == ref_n);
        assert(!memcmp(frefs, ref_refs, (size_t)ref_n * sizeof(*frefs)));
        assert(fncuts == ref_ncuts);
        assert(!memcmp(fcuts, ref_cuts, (size_t)fncuts * sizeof(u32)));
        assert(!memcmp(frel, rrel, (size_t)ref_n * sizeof(u32)));
        assert(o.first == rfirst && o.last == rlast);
        refs_total += ref_n; cuts_total += ref_ncuts;
    }
    printf("index decode: 20000 draws, %llu references, %llu cuts identical\n", refs_total, cuts_total);
    free(fcuts);
}

/* ---- 2. masks (reference = rsx_draw_engine.c.pre-r35) ------------------------------------------------ */
static rsx_dispatch R;
static u32 ref_vtex_mask(void)
{
    u32 mask = 0;
    for (u32 u = 0; u < RSX_DSP_NUM_VERTEX_TEXTURES; u++) {
        rsx_dsp_vertex_texture vt;
        rsx_dsp_get_vertex_texture(&R, u, &vt);
        if (vt.enabled && vt.width && vt.height) mask |= 1u << u;
    }
    return mask;
}
static u32 ref_unnorm_units(u32 dim[RSX_DSP_NUM_TEXTURES][2])
{
    u32 mask = 0;
    for (u32 u = 0; u < RSX_DSP_NUM_TEXTURES; u++) {
        rsx_dsp_texture t;
        rsx_dsp_get_texture(&R, u, &t);
        dim[u][0] = dim[u][1] = 0;
        if (!t.enabled || !(t.format & RSX_TEX_FMT_UNNORM) || !t.width || !t.height)
            continue;
        mask |= 1u << u;
        dim[u][0] = t.width;
        dim[u][1] = t.height;
    }
    return mask;
}
static u32 ref_shadow_mask(int depth_compare)
{
    if (!depth_compare) return 0;
    u32 mask = 0;
    for (u32 u = 0; u < RSX_DSP_NUM_TEXTURES; u++) {
        rsx_dsp_texture t;
        rsx_dsp_get_texture(&R, u, &t);
        const u32 fmt = t.format & RSX_TEX_FMT_BASE_MASK;
        const u32 cmp = (t.wrap >> 28) & 0xFu;
        if (t.enabled && t.dimension == 2u && !t.cubemap && t.mipmaps <= 1u &&
            (fmt == RSX_TEX_FMT_DEPTH24_D8 || fmt == 0x92u) &&
            !(t.control0 & 4u) && cmp >= 1u && cmp <= 6u)
            mask |= 1u << u;
    }
    return mask;
}
static u32 ref_cube_mask(void)
{
    u32 mask = 0;
    for (u32 u = 0; u < RSX_DSP_NUM_TEXTURES; u++) {
        rsx_dsp_texture t;
        rsx_dsp_get_texture(&R, u, &t);
        if (t.enabled && t.cubemap && t.width && t.width == t.height)
            mask |= 1u << u;
    }
    return mask;
}
static u32 rnd_field(void)
{
    switch (rnd() % 6) {
    case 0: return 0;
    case 1: return rnd();
    case 2: return rnd() & 0xFFu;
    default: return rnd() & 0x7u;
    }
}
static void test_masks(void)
{
    static const u8 fmts[] = { 0x85, 0x86, 0x88, 0x90, 0x92, 0x91, 0x9A, 0x81, 0xA5, 0xC5, 0xB0, 0xD0, 0xB2, 0xF2, 0x00 };
    unsigned long long on_units = 0, cubes = 0, shadows = 0, unnorms = 0, vtex = 0;
    for (int it = 0; it < 200000; it++) {
        for (u32 u = 0; u < 16; u++) {
            const u32 base = 0x1A00u + u * 0x20u;
            const u32 en = (rnd() % 3) ? 0x80000000u : 0;
            u32 c0 = en | (rnd() & 0x7FFFFFFBu) | ((rnd() & 1) ? 4u : 0u);
            if (rnd() & 1) c0 &= ~4u;
            const u32 dimension = (rnd() & 3) ? 2u : (rnd() & 0xFu);
            const u32 mips = (rnd() & 3) ? (rnd() & 1) : (rnd() & 0xFFFFu);
            const u32 fmtw = (mips << 16) | ((u32)fmts[rnd() % sizeof fmts] << 8) | (dimension << 4) |
                             ((rnd() & 3) == 0 ? 4u : 0u) | (rnd() & 3u);
            u32 w = (rnd() & 7) ? (1u + (rnd() & 1023u)) : 0u, h = (rnd() & 1) ? w : ((rnd() & 7) ? (1u + (rnd() & 1023u)) : 0u);
            R.regs[(base + 0x00u) >> 2] = rnd();
            R.regs[(base + 0x04u) >> 2] = fmtw;
            R.regs[(base + 0x08u) >> 2] = ((rnd() % 9u) << 28) | (rnd() & 0x0FFFFFFFu);
            R.regs[(base + 0x0Cu) >> 2] = c0;
            R.regs[(base + 0x10u) >> 2] = rnd();
            R.regs[(base + 0x14u) >> 2] = rnd();
            R.regs[(base + 0x18u) >> 2] = (w << 16) | h;
            R.regs[(base + 0x1Cu) >> 2] = rnd_field();
            R.regs[(0x1840u + u * 4u) >> 2] = rnd();
        }
        for (u32 u = 0; u < 4; u++) {
            const u32 base = 0x0900u + u * 0x20u;
            for (u32 k = 0; k < 8; k++) R.regs[(base + k * 4u) >> 2] = rnd_field();
            R.regs[(base + 0x0Cu) >> 2] = ((rnd() & 1) ? 0x80000000u : 0u) | (rnd() & 0x7FFFFFFFu);
            const u32 w = (rnd() & 3) ? (rnd() & 0x3FFu) : 0u, h = (rnd() & 3) ? (rnd() & 0x3FFu) : 0u;
            R.regs[(base + 0x18u) >> 2] = (w << 16) | h;
        }
        for (int dc = 0; dc < 2; dc++) {
            u32 c, s, un, d[16][2], rd[16][2];
            memset(d, 0xAB, sizeof d);
            r35_tex_masks(&R, dc, &c, &s, &un, d);
            assert(c == ref_cube_mask());
            assert(s == ref_shadow_mask(dc));
            assert(un == ref_unnorm_units(rd));
            assert(!memcmp(d, rd, sizeof d));
            if (dc) { cubes += __builtin_popcount(c); shadows += __builtin_popcount(s); unnorms += __builtin_popcount(un); }
        }
        const u32 vm = r35_vtex_mask(&R);
        assert(vm == ref_vtex_mask());
        vtex += __builtin_popcount(vm);
        for (u32 u = 0; u < 16; u++) on_units += R.regs[(0x1A0Cu + u * 0x20u) >> 2] >> 31;
    }
    printf("masks: 200000 register files (x2 depth compare), %llu enabled units: cube %llu shadow %llu unnorm %llu vtex %llu set -- identical\n",
           on_units, cubes, shadows, unnorms, vtex);
}

/* ---- 3. span memo ------------------------------------------------------------------------------------ */
static u32 ref_span(u32 fmt, u32 w, u32 h, u32 levels, u32 pitch, int cube)   /* eng_texture_span */
{
    if (cube) return rsx_texture_cube_face_stride(fmt, w, h, levels, pitch) * 6u;
    rsx_tex_level lv[RSX_MAX_TEXTURE_LEVELS];
    const u32 n = rsx_texture_mip_chain(fmt, w, h, levels, pitch, lv);
    if (!n) return 0;
    return lv[n - 1].offset + lv[n - 1].tl.face_bytes;
}
static void test_span(void)
{
    static r35_span_entry tab[R35_SPAN_SLOTS];
    static const u8 fmts[] = { 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x8B, 0x90, 0x92, 0x9A, 0x9B, 0x9C, 0x9F,
                               0xA1, 0xA5, 0xA6, 0xA8, 0xC5, 0xE5, 0x00, 0x7F };
    u32 pool[64][6];
    for (int i = 0; i < 64; i++) {
        pool[i][0] = fmts[rnd() % sizeof fmts]; pool[i][1] = 1u + (rnd() & 2047u); pool[i][2] = 1u + (rnd() & 2047u);
        pool[i][3] = rnd() % 14u; pool[i][4] = (rnd() & 1) ? 0u : (rnd() & 0x3FFFu); pool[i][5] = (rnd() & 7) == 0;
        if (pool[i][5]) pool[i][2] = pool[i][1];
    }
    unsigned long long n = 0, nz = 0;
    for (int it = 0; it < 400000; it++) {
        u32 a[6];
        if (rnd() & 3) memcpy(a, pool[rnd() % 64], sizeof a);
        else { a[0] = fmts[rnd() % sizeof fmts]; a[1] = 1u + (rnd() & 4095u); a[2] = 1u + (rnd() & 4095u);
               a[3] = rnd() % 16u; a[4] = (rnd() & 1) ? 0u : (rnd() & 0xFFFFFu); a[5] = rnd() & 1; }
        const u32 want = ref_span(a[0], a[1], a[2], a[3], a[4], (int)a[5]);
        const u32 got = r35_span_get(tab, ref_span, a[0], a[1], a[2], a[3], a[4], (int)a[5]);
        assert(got == want);
        n++; nz += want != 0;
    }
    printf("span memo: %llu lookups (%llu non-zero spans) identical\n", n, nz);
}

/* ---- 4. pipeline-key tail memo ------------------------------------------------------------------------ */
static unsigned long long fnv(const void* data, u32 n, unsigned long long hash)   /* eng_fnv1a */
{
    const u8* p = (const u8*)data;
    for (u32 i = 0; i < n; i++) { hash ^= p[i]; hash *= 1099511628211ull; }
    return hash;
}
static unsigned long long ref_hash_rs(const rsx_be_render_state* rs, unsigned long long hash)
{
#define F(name) hash = fnv(&rs->name, sizeof(rs->name), hash)
    F(alpha_test_enable); F(alpha_func); F(blend_enable); F(sf_rgb); F(df_rgb); F(sf_a); F(df_a); F(eq_rgb); F(eq_a);
    F(depth_test); F(depth_write); F(depth_func); F(cull_enable); F(cull_face); F(front_face); F(color_mask);
    F(rt_fp16); F(stencil_enable); F(stencil_two_sided); F(s_func); F(s_func_mask); F(s_write_mask); F(s_fail);
    F(s_zfail); F(s_zpass); F(bs_func); F(bs_fail); F(bs_zfail); F(bs_zpass);
#undef F
    return hash;
}
typedef struct {
    unsigned long long k1; int fixed;
    u32 fp_ctrl, cube, shadow, vtex, tc2d, unnorm, dim[16][2];
    u32 lmask, lstride, rt_fmt, rt_count;
    rsx_be_render_state rs;
    u32 raw; u8 raw_type[16], raw_size[16];
} key_in;
/* eng_pipeline_get's key after the program prefix (pre-r35 text) */
static unsigned long long ref_key(const key_in* x)
{
    unsigned long long key = x->k1;
    if (!x->fixed) {
        const u32 fp_ctrl_key = x->fp_ctrl & 0x40u;
        key = fnv(&fp_ctrl_key, 4, key);
        key = fnv(&x->cube, 4, key); key = fnv(&x->shadow, 4, key); key = fnv(&x->vtex, 4, key);
        key = fnv(&x->tc2d, 4, key); key = fnv(&x->unnorm, 4, key);
        if (x->unnorm) key = fnv(x->dim, sizeof x->dim, key);
    }
    key = fnv(&x->lmask, 4, key); key = fnv(&x->lstride, 4, key);
    key = fnv(&x->rt_fmt, 4, key); key = fnv(&x->rt_count, 4, key);
    key = ref_hash_rs(&x->rs, key);
    if (x->raw) {
        static const u32 raw_tag = 0x57415246u;
        key = fnv(&raw_tag, 4, key);
        key = fnv(&x->raw, 4, key);
        for (u32 a = 0; a < 16; a++)
            if (x->raw & (1u << a)) { const u8 f[2] = { x->raw_type[a], x->raw_size[a] }; key = fnv(f, 2, key); }
    }
    return key;
}
/* the production fill (rsx_draw_engine.c, WKC_PIPE_KEY) */
static void fill_pk(r35_pk* pk, const key_in* x)
{
    memset(pk, 0, sizeof *pk);
    pk->k1 = x->k1; pk->fixed = (u32)x->fixed;
    if (!x->fixed) {
        pk->fp_ctrl = x->fp_ctrl & 0x40u; pk->cube = x->cube; pk->shadow = x->shadow; pk->vtex = x->vtex;
        pk->tc2d = x->tc2d; pk->unnorm = x->unnorm;
        if (x->unnorm) memcpy(pk->dim, x->dim, sizeof pk->dim);
    }
    pk->lmask = x->lmask; pk->lstride = x->lstride; pk->rt_fmt = x->rt_fmt; pk->rt_count = x->rt_count;
    pk->rs = x->rs; pk->rs.alpha_ref_raw = 0; pk->rs.alpha_ref_format = 0;
    pk->raw = x->raw;
    for (u32 a = 0; a < 16; a++)
        if (x->raw & (1u << a)) { pk->rawts[a][0] = x->raw_type[a]; pk->rawts[a][1] = x->raw_size[a]; }
}
static void rnd_key_in(key_in* x)
{
    memset(x, 0, sizeof *x);
    x->k1 = ((unsigned long long)rnd() << 32) | rnd(); x->fixed = (rnd() & 7) == 0;
    x->fp_ctrl = rnd(); x->cube = rnd() & 0xFFFF; x->shadow = rnd() & 3; x->vtex = rnd() & 1; x->tc2d = rnd() & 0xFF;
    x->unnorm = (rnd() & 3) ? 0 : rnd() & 0xFFFF;
    for (u32 u = 0; u < 16; u++) { x->dim[u][0] = rnd() & 2047; x->dim[u][1] = rnd() & 2047; }
    x->lmask = rnd() & 0xFFFF; x->lstride = (rnd() % 17) * 16; x->rt_fmt = rnd() % 4; x->rt_count = 1 + rnd() % 4;
    u32* f = (u32*)&x->rs;
    for (u32 i = 0; i < sizeof x->rs / 4; i++) f[i] = (rnd() & 1) ? (rnd() & 0xFF) : (rnd() & 1);
    x->raw = (rnd() & 3) ? (rnd() & 0xFFFF) : 0;
    for (u32 a = 0; a < 16; a++) { x->raw_type[a] = (u8)(1 + rnd() % 7); x->raw_size[a] = (u8)(1 + rnd() % 4); }
}
/* change one input the key may read (or one it does not: k == 31 / 32 = alpha_ref_raw / alpha_ref_format) */
static void mutate(key_in* x, int k)
{
    switch (k) {
    case 0: x->k1 ^= 1ull << (rnd() & 63); break;
    case 1: x->fixed = !x->fixed; break;
    case 2: x->fp_ctrl ^= (rnd() & 1) ? 0x40u : (1u << (rnd() & 31)); break;
    case 3: x->cube ^= 1u << (rnd() & 15); break;
    case 4: x->shadow ^= 1u << (rnd() & 15); break;
    case 5: x->vtex ^= 1u << (rnd() & 3); break;
    case 6: x->tc2d ^= 1u << (rnd() & 7); break;
    case 7: x->unnorm ^= 1u << (rnd() & 15); break;
    case 8: x->dim[rnd() & 15][rnd() & 1] ^= 1u << (rnd() & 11); break;
    case 9: x->lmask ^= 1u << (rnd() & 15); break;
    case 10: x->lstride += 16; break;
    case 11: x->rt_fmt ^= 1; break;
    case 12: x->rt_count = 1 + (x->rt_count % 4); break;
    case 13: x->raw ^= 1u << (rnd() & 15); break;
    case 14: { const u32 a = rnd() & 15; x->raw_type[a] = (u8)(1 + (x->raw_type[a] % 7)); } break;
    case 15: { const u32 a = rnd() & 15; x->raw_size[a] = (u8)(1 + (x->raw_size[a] % 4)); } break;
    case 31: x->rs.alpha_ref_raw ^= 1u << (rnd() & 31); break;
    case 32: x->rs.alpha_ref_format ^= 1u << (rnd() & 7); break;
    default: {   /* 16..30, 33..: one render-state field */
        u32* f = (u32*)&x->rs;
        u32 i = rnd() % (sizeof x->rs / 4);
        f[i] ^= 1u << (rnd() & 7);
    } }
}
static void test_key(void)
{
    static r35_pk_entry tab[R35_PK_SLOTS];
    key_in pool[48];
    for (int i = 0; i < 48; i++) rnd_key_in(&pool[i]);
    unsigned long long hits = 0, n = 0;
    for (int it = 0; it < 600000; it++) {
        key_in x;
        const int p = rnd() % 48;
        x = pool[p];
        if (rnd() & 1) mutate(&x, (int)(rnd() % 40));
        if ((rnd() & 15) == 0) pool[p] = x;   /* the stream drifts */
        const unsigned long long want = ref_key(&x);
        r35_pk pk; fill_pk(&pk, &x);
        const u32 slot = r35_pk_slot(&pk);
        unsigned long long got;
        if (r35_pk_find(tab, &pk, slot, &got)) { hits++; assert(got == want); }
        else { got = want; r35_pk_store(tab, &pk, slot, got); }
        n++;
    }
    assert(hits > n / 4);
    printf("key memo: %llu draws, %llu memo hits, every key identical to the reference hash\n", n, hits);
}

/* ---- 5. fragment constants without the clear (WKC_FP_COLLECT) ------------------------------------------ */
static void test_fp_collect(void)
{
    static rsx_fp_constant_block a, b;
    static u8 prog[8192];
    unsigned long long progs = 0, consts = 0, fails = 0;
    for (int it = 0; it < 100000; it++) {
        const u32 ninstr = 1 + rnd() % 96;
        u32 len = 0;
        for (u32 i = 0; i < ninstr && len + 32 <= sizeof prog; i++) {
            for (u32 k = 0; k < 16; k++) prog[len + k] = (u8)rnd();
            /* END is bit 0 of the half-swapped word 0 = bit 0 of byte 1 */
            if (i + 1 == ninstr || (rnd() % 64) == 0) prog[len + 1] |= 1u; else prog[len + 1] &= (u8)~1u;
            len += 16;
            for (u32 k = 0; k < 16; k++) prog[len + k] = (u8)rnd();   /* a constant slot if the sources ask for one */
            if (rnd() & 3) for (u32 k = 0; k < 16; k += 4) { const float f = (float)(int)(rnd() % 2000) / 7.0f; u32 w; memcpy(&w, &f, 4);
                prog[len + k] = (u8)(w >> 8); prog[len + k + 1] = (u8)w; prog[len + k + 2] = (u8)(w >> 24); prog[len + k + 3] = (u8)(w >> 16); }
        }
        len += 16;
        const u32 max = (rnd() & 7) ? len : (rnd() % (len + 1));
        memset(&b, 0x5A, sizeof b);   /* stale contents the head variant must not depend on */
        const int ra = rsx_fp_collect_constants(prog, max, &a);
        const int rb = rsx_fp_collect_constants_head(prog, max, &b);
        assert(ra == rb);
        if (ra >= 0) {
            assert(a.count == b.count && (int)a.count == ra);
            assert(!memcmp(a.values, b.values, (size_t)ra * 16u));
            consts += (unsigned)ra;
        } else fails++;
        progs++;
    }
    printf("fp constants: %llu programs (%llu rejected), %llu constant slots identical\n", progs, fails, consts);
}

/* ---- 6. structural-hash memo premise (WKC_FP_SHASH) ------------------------------------------------------
 * rsx_fp_instruction_image returns 0 exactly where rsx_fp_structural_hash returns 0, and two programs with the same
 * (seed, size, image) have the same structural hash: here every program gets a twin with every constant slot
 * rewritten, and a memo keyed like the engine's must answer every lookup with the function's own hash. */
static void test_fp_shash(void)
{
    static u8 prog[8192], twin[8192], img[8192], img2[8192];
    typedef struct { unsigned long long seed, hash; u32 size, len; u8 im[4096]; int valid; } ent;
    static ent memo[64];
    unsigned long long n = 0, zero = 0, hits = 0;
    for (int it = 0; it < 100000; it++) {
        /* instruction words from one of 40 structures (their own generator), constant slots from the global one */
        unsigned st = 0x1234567u + (rnd() % 40u) * 0x9E3779B1u;
#define SRND() (st ^= st << 13, st ^= st >> 17, st ^= st << 5, st)
        const u32 ninstr = 1 + SRND() % 60;
        u32 len = 0;
        for (u32 i = 0; i < ninstr && len + 32 <= 4000; i++) {
            for (u32 k = 0; k < 16; k++) prog[len + k] = (u8)((SRND() & 1) ? SRND() : (k * 3u + i));
            if (i + 1 == ninstr || (SRND() % 48) == 0) prog[len + 1] |= 1u; else prog[len + 1] &= (u8)~1u;
            len += 16;
            for (u32 k = 0; k < 16; k++) prog[len + k] = (u8)rnd();
        }
#undef SRND
        len += 16;
        const u32 size = (rnd() & 7) ? rsx_fp_program_size(prog, len) : (rnd() % (len + 1));
        static const unsigned long long seeds[4] = { 1469598103934665603ull, 0x1234ull, 0xDEADBEEFCAFEull, 7ull };
        const unsigned long long seed = seeds[rnd() & 3];
        const unsigned long long h = rsx_fp_structural_hash(prog, size, seed);
        const u32 il = rsx_fp_instruction_image(prog, size, img, sizeof img);
        assert((il == 0) == (h == 0));
        n++;
        if (!il) { zero++; continue; }
        /* the twin: the same instruction words, every constant slot rewritten */
        memcpy(twin, prog, sizeof twin);
        {
            u32 off = 0, k = 0;
            while (k < il) {
                assert(!memcmp(twin + off, img + k, 16));
                off += 16; k += 16;
                /* a constant slot follows when the image's next word is not at off: compare forward */
                if (k < il && memcmp(twin + off, img + k, 16)) { for (u32 b = 0; b < 16; b++) twin[off + b] ^= (u8)(1u + rnd()); off += 16; }
                else if (k == il && off + 16 <= size) { /* a trailing constant slot */ for (u32 b = 0; b < 16; b++) twin[off + b] ^= (u8)(1u + rnd()); }
            }
        }
        const u32 il2 = rsx_fp_instruction_image(twin, size, img2, sizeof img2);
        if (il2 == il && !memcmp(img, img2, il)) assert(rsx_fp_structural_hash(twin, size, seed) == h);
        /* the memo */
        if (il <= 4096) {
            ent* e = &memo[(h ^ il) & 63];
            ent* f = &memo[rnd() & 63];
            (void)f;
            int found = 0;
            for (int s2 = 0; s2 < 64 && !found; s2++) {
                const ent* c = &memo[s2];
                if (c->valid && c->seed == seed && c->size == size && c->len == il && !memcmp(c->im, img, il)) {
                    assert(c->hash == h); found = 1; hits++;
                }
            }
            if (!found) { e->valid = 1; e->seed = seed; e->size = size; e->len = il; e->hash = h; memcpy(e->im, img, il); }
        }
    }
    assert(hits > 0);
    printf("fp structural image: %llu programs (%llu malformed), %llu memo hits, every hash identical\n", n, zero, hits);
}

int main(void)
{
    test_idx();
    test_masks();
    test_span();
    test_key();
    test_fp_collect();
    test_fp_shash();
    printf("rsx_r35_fast: all checks passed\n");
    return 0;
}
