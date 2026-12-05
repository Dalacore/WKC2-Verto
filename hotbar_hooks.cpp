/* WKC local (hotbar P4): the hotbar engine's guest side (game thread). Installed into the v1.01 lifted code by
 * tools/apply_v101_input_hooks.py (P4 section). The host side (model, requests, ini) is
 * libs/input/pc_hotbar.c; the overlay draws from the snapshot published here.
 *
 *  STATE READER  StepBattleMenu FUN_0068E6E4 (r30 = the battle menu controller "ctrl", every battle frame) and
 *                StepInputMan (every frame, outside battle): the controlled character's status object
 *                (ctrl+0x10CC, or FUN_003FE000(party)), its Action Gauge (gauge record +0x14, ctrl+0x10D0 or
 *                fn_291cf4(owner, id)), AC (vptr+0x208(st, 3)) and max AC (vptr+0x2A8(st, 0, 3)) as the bar shows
 *                them, MP (st+0x20), transformed (st+0xEC8 bit 31), the live palette (st+0x170, 4 lines x 7; st+0xE28,
 *                2 lines while transformed), per slot the game's OWN predicates FUN_003B8288(st,l,s,0,0,3) and
 *                fn_3AF2F8(st,l,s,&o,3) (read-only; the bar refresh FUN_00693F7C calls them the same way), names /
 *                icons / costs from the game's tables (player_skill DB+0x954, sections 200/600).
 *  EXECUTOR      the slot widget's input handler fn_69DCC8 (CMenu_WKB_Slot vf19; r3 widget, r7 the input event):
 *                for a waiting request the cursor (widget +0xA6 line / +0xA4 slot = the cursor block, mirrored in
 *                the event +0x12/+0x10) is set to the slot and the event's OK bit (2) is set for this ONE call -- the
 *                game's own handler then runs every rule (gauge, AC, MP, range, status, combo timing, refusal text,
 *                sounds, the bar's animation). Nothing else is written.
 *  STAGING       a learned skill / combo not on the command lines: its 8-byte entry is written into one palette
 *                slot right before that call and the saved bytes are written back right after it returns (a combo:
 *                when its window closes). Off unless "Any learned skill" is on (proven by a save-diff test first).
 *  HIDE          the original command bar (CMenu_WKB_Slot only) is not drawn while the Keyboard Hotbar (P5: or the
 *                Cross Hotbar, D6) is the
 *                control type: fn_45F74 (layout draw) asks the widget's vf20 whether to skip its draw -- the hook
 *                answers "skip" for that widget (mode bit 1); fn_43934 (vf22 pass) skips it too (mode bit 2).
 *                The AC gauge, the directive ring and every other part stay.
 *  CIRCLE        WKC local (hotbar HB3): the Command Circle (battle14 node 63 = CMenu_WKB_Gauge's group: the 204 px ring,
 *                the gauge sweep drawn in it, the selected command's name, its pop-up numbers) is drawn as not shown in
 *                the same node draw while a hotbar control type is on and "Hide Command Circle with hotbars" is on
 *                (pc_hotbar_hide_circle_now). Only bit 0 of node +0x78, only around the draw: its Step runs as always.
 *                Refusals are the game's live-log messages ("Not enough AC!", a separate binding) and stay. */
#include "ppu_recomp.h"
#include "pc_input.h"
#include "pc_hotbar.h"
#include "ps3emu/wkc_frame_trace.h"   /* WKC local (hotbar P5): WT_HOTBAR spans in the WKC_TRACE timeline (the fps dip check) */
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#ifdef _WIN32
#include <windows.h>
#endif

extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
extern "C" void ps3_indirect_call(ppu_context* ctx);
extern void func_003B8288(ppu_context*);
extern void func_003AF2F8(ppu_context*);
extern void func_003FE000(ppu_context*);
extern void func_003FE030(ppu_context*);
extern void func_00291CF4(ppu_context*);
extern void func_0042EBBC(ppu_context*);
extern void func_004259A8(ppu_context*);
extern void func_003AE2B0(ppu_context*);
extern void func_003B8424(ppu_context*);
extern void func_003FDEDC(ppu_context*);   /* WKC local (slot labels): fn_3fdedc(party, character id) = its status object */
extern void func_003FC080(ppu_context*);   /* WKC local (slot labels): the character's saved command sets */
extern void func_003FB4F8(ppu_context*);   /* WKC local (slot labels): one saved set entry (sets, set, line, slot) */
extern "C" int wkc2_fc_focus(uint32_t* widget, uint32_t* vt, uint32_t* layout, double* age_ms);   /* WKC local (slot labels): mouse_hooks.cpp */
extern "C" int wkc2_any_focus(uint32_t* layout, double* age_ms);

namespace {
constexpr uint32_t kTOC = 0x013F9858u;
constexpr uint32_t kSlotVt = 0x0135F1C0u;   /* CMenu_WKB_Slot (rtti vtable; the object vptr is +8) */
constexpr uint32_t kTargetRoot = 0x014FB0FCu;
bool ok_ptr(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u; }
uint32_t r32(uint32_t a) { return ok_ptr(a) ? (uint32_t)vm_read32(a) : 0; }
uint16_t r16(uint32_t a) { return ok_ptr(a) ? (uint16_t)vm_read16(a) : 0; }
uint8_t r8(uint32_t a) { return ok_ptr(a) ? (uint8_t)vm_read8(a) : 0; }
float rf(uint32_t a) { const uint32_t v = r32(a); float f; std::memcpy(&f, &v, 4); return f; }
double now_ms() {
#ifdef _WIN32
    static LARGE_INTEGER f = {}; if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER c; QueryPerformanceCounter(&c); return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
#else
    return 0;
#endif
}
bool log_on() { return pc_hotbar_log() != 0; }
#define HLOG(...) do { if (log_on()) { std::printf("[hotbar] " __VA_ARGS__); std::fflush(stdout); } } while (0)

/* nested call of a lifted function (game thread), as mouse_hooks.cpp does */
uint32_t call(ppu_context* src, void (*fn)(ppu_context*), uint32_t a, uint32_t b = 0, uint32_t c = 0, uint32_t d = 0,
              uint32_t e = 0, uint32_t f = 0) {
    ppu_context n = *src;
    n.gpr[2] = kTOC;
    n.gpr[3] = a; n.gpr[4] = b; n.gpr[5] = c; n.gpr[6] = d; n.gpr[7] = e; n.gpr[8] = f;
    n.gpr[1] = src->gpr[1] - 0x400;
    const auto outer = g_trampoline_fn; g_trampoline_fn = nullptr;
    fn(&n);
    while (g_trampoline_fn) { const auto next = g_trampoline_fn; g_trampoline_fn = nullptr; next(&n); }
    g_trampoline_fn = outer;
    return (uint32_t)n.gpr[3];
}
/* virtual call through the object's vtable (vptr + off -> OPD {function, toc}) */
uint32_t vcall(ppu_context* src, uint32_t obj, uint32_t off, uint32_t a = 0, uint32_t b = 0) {
    const uint32_t opd = r32(r32(obj) + off);
    const uint32_t fn = r32(opd), toc = r32(opd + 4);
    if (!fn || !toc) return 0;
    ppu_context n = *src;
    n.gpr[2] = toc; n.gpr[3] = obj; n.gpr[4] = a; n.gpr[5] = b;
    n.gpr[1] = src->gpr[1] - 0x400;
    n.ctr = fn;
    const auto outer = g_trampoline_fn; g_trampoline_fn = nullptr;
    ps3_indirect_call(&n);
    while (g_trampoline_fn) { const auto next = g_trampoline_fn; g_trampoline_fn = nullptr; next(&n); }
    g_trampoline_fn = outer;
    return (uint32_t)n.gpr[3];
}
uint32_t scratch(ppu_context* ctx) { return (uint32_t)ctx->gpr[1] - 0x100; }   /* free stack bytes below the frame */

/* ---------------------------------------------------------------- the game's tables */
uint32_t game_db() {
    uint32_t p = r32(kTOC - 0x149C); p = r32(p); p = r32(p + 0x6C); p = r32(p + 8);
    return r32(p + 0x54);
}
uint32_t skill_record(uint32_t db, uint32_t id) {   /* player_skill: sorted by id, stride 0x18 */
    const uint32_t base = r32(db + 0x954); int lo = 0, hi = (int)r16(db + 0x95A) - 1;
    if (!base) return 0;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2; const uint32_t rec = base + (uint32_t)mid * 0x18, v = r32(rec);
        if (v == id) return rec;
        if (v < id) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}
struct Info { bool have = false; uint32_t name = 0, desc = 0; int16_t icon = 0; uint8_t cat = 0, ac_out = 0, ac_in = 0; uint16_t mp = 0;
              char text[48] = ""; };   /* WKC local (hotbar P5): the name as the running game holds it */
/* WKC local (hotbar P5): player_skill +4 is, at run time, a pointer to the skill's name in the game's loaded text (in the
 * language the game runs in), not a text id -- read it (UTF-8, checked; nothing kept if it does not look like text) */
void guest_text(uint32_t p, char* out, unsigned size) {
    out[0] = 0;
    if (!ok_ptr(p) || size < 2) return;
    unsigned n = 0; int cont = 0;
    for (; n + 1 < size; n++) {
        const uint8_t c = r8(p + n);
        if (!c) break;
        if (cont) { if ((c & 0xC0) != 0x80) { out[0] = 0; return; } cont--; }
        else if (c >= 0xF0 && c < 0xF5) cont = 3;
        else if (c >= 0xE0 && c < 0xF0) cont = 2;
        else if (c >= 0xC2 && c < 0xE0) cont = 1;
        else if (c < 0x20 || c == 0x7F || c >= 0x80) { out[0] = 0; return; }
        out[n] = (char)c;
    }
    out[n] = 0;
    if (cont) {   /* cut inside a multi-byte character: drop it */
        while (n > 0 && ((uint8_t)out[n - 1] & 0xC0) == 0x80) out[--n] = 0;
        if (n > 0) out[--n] = 0;
    }
    if (n < 2) out[0] = 0;
}
std::unordered_map<uint32_t, Info> g_info;
const Info& skill_info(ppu_context* ctx, uint32_t db, uint32_t id) {
    Info& i = g_info[id];
    if (i.have) return i;
    i.have = true;
    const uint32_t rec = skill_record(db, id);
    if (rec) {
        i.name = r32(rec + 4); i.desc = r32(rec + 8);
        guest_text(i.name, i.text, sizeof i.text);   /* WKC local (hotbar P5) */
        const int16_t ic = (int16_t)r16(rec + 0x14); i.icon = ic < 0 ? 0 : ic;
        i.cat = r8(rec + 0x11) & 0xF;
    }
    /* section 200 -> 600 (AC cost nibbles, base MP): the game's own lookups fn_42EBBC / fn_4259A8 */
    const uint32_t sc = scratch(ctx);
    vm_write32(sc, 0);
    call(ctx, func_0042EBBC, sc, db, id, 0);
    if (r32(sc)) {
        const uint32_t s6 = call(ctx, func_004259A8, sc);
        if (ok_ptr(s6)) { const uint32_t w = r32(s6 + 0x14); i.ac_out = (w >> 4) & 0xF; i.ac_in = w & 0xF; i.mp = r8(s6 + 0x19); }
    }
    return i;
}
void fill_combo(ppu_context* ctx, uint32_t db, uint32_t st, uint32_t combo_id, PchSlotInfo* o) {
    for (int k = 0; k < 30; k++) {
        const uint32_t rec = st + 0x250 + (uint32_t)k * 0x54;
        if (r8(rec) != combo_id || !(r32(rec) & 0x00FE0000u)) continue;
        o->steps = (uint8_t)((r32(rec) >> 17) & 0x7F);
        for (int c = 0; c < 46 && c < (int)sizeof o->cname - 1; c++) { const uint8_t ch = r8(rec + 2 + (uint32_t)c); o->cname[c] = (char)ch; if (!ch) break; }
        o->cname[sizeof o->cname - 1] = 0;
        const uint32_t step0 = r32(rec + 0x34);
        const uint32_t sr = skill_record(db, step0);
        const uint8_t b = sr ? r8(sr + 0x11) : 0xFF;
        const int lo = b & 0xF, hi = b >> 4;
        o->icon = (int16_t)(!sr || hi > 7 || lo > 6 ? 290 : 290 + lo);
        o->cat = sr ? (uint8_t)lo : 0;
        o->ac_in = (uint8_t)(call(ctx, func_003AE2B0, st, combo_id, 3) & 0xFFFF);
        o->ac_out = o->ac_in;
        return;
    }
    o->icon = 0;
}
void fill_entry(ppu_context* ctx, uint32_t db, uint32_t st, uint32_t entry, PchSlotInfo* o) {
    std::memset(o, 0, sizeof *o);
    o->icon = -1;
    if (!ok_ptr(entry) || !r16(entry + 4)) return;
    o->filled = 1;
    o->combo = r8(entry + 6) != 0;
    if (o->combo) { o->id = r8(entry + 3); fill_combo(ctx, db, st, o->id, o); return; }
    o->id = r32(entry);
    const Info& i = skill_info(ctx, db, o->id);
    o->name_tid = i.name; o->desc_tid = i.desc; o->icon = i.icon; o->cat = i.cat; o->ac_out = i.ac_out; o->ac_in = i.ac_in; o->mp = i.mp;
    std::memcpy(o->cname, i.text, sizeof o->cname);   /* WKC local (hotbar P5): the game's own name (skills: cname = name) */
}

/* ---------------------------------------------------------------- the character and the battle bar */
struct Ctx {
    uint32_t ctrl = 0, st = 0, grec = 0, widget = 0, db = 0, char_id = 0;
    bool battle = false, ready = false, transformed = false;
};
uint32_t bar_menu_state() {   /* *(*(*(TOC+0x3E0C))+0x64)+0x228: 4 = the bar takes input */
    uint32_t p = r32(kTOC + 0x3E0C); p = r32(p); const uint32_t bm = r32(p + 0x64);
    return bm ? r8(bm + 0x228) : 0;
}
uint32_t party_object() { uint32_t p = r32(kTOC + 0x3C38); p = r32(p); p = r32(p + 0x6C); p = r32(p + 8); return r32(p + 0x110); }
uint32_t gauge_owner() { uint32_t p = r32(kTOC + 0x3C64); p = r32(p); return r32(p + 0xA0); }

PchStage g_stage;
double g_battle_seen = -1e9;
uint32_t g_ctrl = 0;
int g_line_rr = 0;
int16_t g_codes[PCH_LINES][PCH_LINE_SLOTS][2];
bool g_codes_known[PCH_LINES][PCH_LINE_SLOTS];
PchState g_last;   /* what was published last (for the executor's checks) */
double g_cost_ms = 0; unsigned g_cost_n = 0; double g_cost_t = 0;

void restore_stage(const char* why) {
    if (g_stage.st == PCH_ST_IDLE) return;
    const uint32_t a = g_stage.addr;
    if (ok_ptr(a)) for (int i = 0; i < 8; i++) vm_write8(a + (uint32_t)i, g_stage.saved[i]);
    HLOG("staging restored at 0x%08X (line %d slot %d) %s: %02X%02X%02X%02X %02X%02X%02X%02X\n", a, g_stage.line + 1, g_stage.slot + 1, why,
         g_stage.saved[0], g_stage.saved[1], g_stage.saved[2], g_stage.saved[3], g_stage.saved[4], g_stage.saved[5], g_stage.saved[6], g_stage.saved[7]);
    pch_stage_restored(&g_stage);
}

void read_state(ppu_context* ctx, const Ctx& c, bool predicates) {
    const double t0 = now_ms();
    const uint64_t wt0 = wt_begin();   /* WKC local (hotbar P5) */
    struct WtEnd { uint64_t t; unsigned a; ~WtEnd() { wt_end(WT_HOTBAR, a, 0, t); } } wt_guard{wt0, c.battle ? 1u : 2u};
    PchState s; std::memset(&s, 0, sizeof s);
    if (!ok_ptr(c.st)) { pc_hotbar_publish(&s); return; }
    s.valid = 1; s.battle = c.battle; s.bar_ready = c.ready; s.transformed = c.transformed; s.menu = (uint8_t)pc_input_menu_mode();
    s.char_id = c.char_id;
    s.lines = c.transformed ? 2 : 4;
    s.gauge = ok_ptr(c.grec) ? rf(c.grec + 0x14) : 1.0f;
    if (!(s.gauge >= 0.0f) || s.gauge > 1.5f) s.gauge = 0.0f;
    s.ac = (int16_t)(vcall(ctx, c.st, 0x208, 3) & 0xFFFF);
    s.ac_max = (int16_t)(vcall(ctx, c.st, 0x2A8, 0, 3) & 0xFFFF);
    s.mp = r16(c.st + (c.transformed ? 0xD3C : 0x20));
    const uint32_t sub = (r32(c.st + 0xEC8) >> 24) & 0x7F;
    s.sub_set = sub ? (int)sub - 1 : -1;
    s.staged = g_stage.st != PCH_ST_IDLE;
    if (ok_ptr(c.widget)) {
        s.cur_line = (int16_t)r16(c.widget + 0xA6); s.cur_slot = (int16_t)r16(c.widget + 0xA4);
        s.combo_active = (r32(c.widget + 0x28) >> 29) & 1;
    }
    const uint32_t base = c.st + (c.transformed ? 0xE28 : 0x170);
    for (int l = 0; l < s.lines; l++)
        for (int k = 0; k < PCH_LINE_SLOTS; k++) {
            uint32_t e = base + (uint32_t)(l * 7 + k) * 8;
            uint8_t save_back[8]; bool staged_here = false;
            if (g_stage.st != PCH_ST_IDLE && g_stage.addr == e) { std::memcpy(save_back, g_stage.saved, 8); staged_here = true; }
            if (staged_here) {   /* show what the slot really holds (the saved entry), never the staging */
                PchSlotInfo& o = s.pal[l][k];
                std::memset(&o, 0, sizeof o); o.icon = -1;
                if ((save_back[4] << 8 | save_back[5]) != 0) {
                    o.filled = 1; o.combo = save_back[6] != 0;
                    o.id = o.combo ? save_back[3] : ((uint32_t)save_back[0] << 24 | (uint32_t)save_back[1] << 16 | (uint32_t)save_back[2] << 8 | save_back[3]);
                    if (o.combo) fill_combo(ctx, c.db, c.st, o.id, &o);
                    else { const Info& i = skill_info(ctx, c.db, o.id); o.name_tid = i.name; o.desc_tid = i.desc; o.icon = i.icon; o.cat = i.cat; o.ac_out = i.ac_out; o.ac_in = i.ac_in; o.mp = i.mp;
                           std::memcpy(o.cname, i.text, sizeof o.cname); }   /* WKC local (hotbar P5) */
                }
                continue;
            }
            fill_entry(ctx, c.db, c.st, e, &s.pal[l][k]);
        }
    /* the game's own predicates: 3 filled slots per frame, round robin (each slot about every 10 frames; run 2
     * measured 0.19 ms a frame for a whole line, so the work is spread thinner), battle only */
    if (predicates && c.battle && g_stage.st == PCH_ST_IDLE) {
        int done = 0;
        for (int step = 0; step < s.lines * PCH_LINE_SLOTS && done < 3; step++) {
            const int i = (g_line_rr++) % (s.lines * PCH_LINE_SLOTS), l = i / PCH_LINE_SLOTS, k = i % PCH_LINE_SLOTS;
            if (!s.pal[l][k].filled) { g_codes_known[l][k] = false; continue; }
            done++;
            const uint32_t sc = scratch(ctx); vm_write32(sc, 0);
            g_codes[l][k][0] = (int16_t)(call(ctx, func_003B8288, c.st, (uint32_t)l, (uint32_t)k, 0, 0, 3) & 0xFFFF);
            g_codes[l][k][1] = (int16_t)(call(ctx, func_003AF2F8, c.st, (uint32_t)l, (uint32_t)k, sc, 3) & 0xFFFF);
            g_codes_known[l][k] = true;
        }
    }
    if (!c.battle) std::memset(g_codes_known, 0, sizeof g_codes_known);
    for (int l = 0; l < s.lines; l++)
        for (int k = 0; k < PCH_LINE_SLOTS; k++)
            if (g_codes_known[l][k]) { s.pal[l][k].known = 1; s.pal[l][k].code1 = g_codes[l][k][0]; s.pal[l][k].code2 = g_codes[l][k][1]; }
    pc_hotbar_publish(&s);
    g_last = s;
    /* cost (HOTBAR_LOG): mean per call, once a second */
    const double t1 = now_ms();
    g_cost_ms += t1 - t0; g_cost_n++;
    if (t1 - g_cost_t > 1000.0) {
        if (g_cost_t > 0 && g_cost_n) HLOG("state reader %.3f ms per frame (%u frames, battle %d)\n", g_cost_ms / g_cost_n, g_cost_n, (int)c.battle);
        g_cost_ms = 0; g_cost_n = 0; g_cost_t = t1;
    }
}

void publish_catalog(ppu_context* ctx, const Ctx& c) {
    struct WtEnd { uint64_t t; ~WtEnd() { wt_end(WT_HOTBAR, 3, 0, t); } } wt_guard{wt_begin()};   /* WKC local (hotbar P5) */
    static PchCatalog cat; std::memset(&cat, 0, sizeof cat);
    if (!ok_ptr(c.st) || !ok_ptr(c.db)) return;
    const uint32_t base = r32(c.db + 0x954); const int n = r16(c.db + 0x95A);
    for (int i = 0; i < n && cat.learned_n < PCH_MAX_LEARNED; i++) {
        const uint32_t rec = base + (uint32_t)i * 0x18, id = r32(rec);
        if (r8(rec + 0x10) & 8) continue;                       /* hidden from the Edit Commands lists */
        const uint8_t category = r8(rec + 0x11) & 0xF;
        if (!category || category > 9) continue;
        if ((call(ctx, func_003B8424, c.st, id, 0) & 0xFF) != 2) continue;   /* the game's learned test */
        PchSlotInfo& o = cat.learned[cat.learned_n++];
        std::memset(&o, 0, sizeof o);
        const Info& inf = skill_info(ctx, c.db, id);
        o.id = id; o.filled = 1; o.name_tid = inf.name; o.desc_tid = inf.desc; o.icon = inf.icon; o.cat = inf.cat;
        std::memcpy(o.cname, inf.text, sizeof o.cname);   /* WKC local (hotbar P5) */
        o.ac_out = inf.ac_out; o.ac_in = inf.ac_in; o.mp = inf.mp;
    }
    for (int k = 0; k < 30 && cat.combos_n < PCH_MAX_COMBOS; k++) {
        const uint32_t rec = c.st + 0x250 + (uint32_t)k * 0x54;
        if (!(r32(rec) & 0x00FE0000u)) continue;
        PchSlotInfo& o = cat.combos[cat.combos_n++];
        std::memset(&o, 0, sizeof o);
        o.filled = 1; o.combo = 1; o.id = r8(rec);
        fill_combo(ctx, c.db, c.st, o.id, &o);
    }
    pc_hotbar_publish_catalog(&cat);
    HLOG("catalog: %d learned skills, %d combos (status 0x%08X)\n", cat.learned_n, cat.combos_n, c.st);
    if (log_on()) {
        for (int i = 0; i < cat.learned_n; i++) {
            int l = -1, k = -1; PchAction a{}; a.kind = PCH_SKILL; a.id = cat.learned[i].id;
            const bool on = pch_find_on_palette(&g_last, &a, &l, &k) > 0;
            HLOG("  learned 0x%08X cat %u icon %d AC %u/%u MP %u%s\n", cat.learned[i].id, cat.learned[i].cat, cat.learned[i].icon, cat.learned[i].ac_out,
                 cat.learned[i].ac_in, cat.learned[i].mp, on ? " (on the lines)" : "");
        }
        for (int i = 0; i < cat.combos_n; i++) HLOG("  combo %u '%s' steps %u AC %u icon %d\n", cat.combos[i].id, cat.combos[i].cname, cat.combos[i].steps, cat.combos[i].ac_in, cat.combos[i].icon);
    }
}

/* ---------------------------------------------------------------- after-request watch (HOTBAR_LOG) */
struct Watch { uint32_t seq = 0; double t0 = 0; float gauge = 0; int ac = 0, mp = 0; bool dropped = false; } g_watch;
void watch_tick(const PchState& s) {
    if (!g_watch.seq || !log_on()) return;
    const double t = now_ms() - g_watch.t0;
    if (s.gauge < g_watch.gauge - 0.05f && !g_watch.dropped) { g_watch.dropped = true; HLOG("  #%u +%.0f ms: gauge %.2f -> %.2f (the command ran)\n", g_watch.seq, t, g_watch.gauge, s.gauge); }
    if (s.ac != g_watch.ac) HLOG("  #%u +%.0f ms: AC %d -> %d\n", g_watch.seq, t, g_watch.ac, s.ac);
    if (s.mp != g_watch.mp) HLOG("  #%u +%.0f ms: MP %d -> %d\n", g_watch.seq, t, g_watch.mp, s.mp);
    g_watch.gauge = s.gauge; g_watch.ac = s.ac; g_watch.mp = s.mp;
    if (t > 4000.0) { HLOG("  #%u watch end (gauge %.2f AC %d MP %d)\n", g_watch.seq, s.gauge, s.ac, s.mp); g_watch.seq = 0; }
}
/* 0.1: gauge refill time per command */
struct Refill { bool low = false; double t0 = 0; uint32_t cmd = 0; } g_refill;
void refill_tick(const Ctx& c, float gauge) {
    if (!log_on() || !c.battle) { g_refill.low = false; return; }
    if (!g_refill.low && gauge < 0.98f) {
        g_refill.low = true; g_refill.t0 = now_ms();
        const uint32_t rec = r32(c.grec + 0x20); g_refill.cmd = ok_ptr(rec) ? r32(rec) : 0;
    } else if (g_refill.low && gauge >= 1.0f) {
        HLOG("refill: command 0x%08X -> gauge full again after %.0f ms\n", g_refill.cmd, now_ms() - g_refill.t0);
        g_refill.low = false;
    }
}

/* ---------------------------------------------------------------- the executor (fn_69DCC8) */
struct InFlight {
    bool on = false; uint32_t seq = 0; int line = 0, slot = 0; bool staged = false;
    uint32_t widget = 0, ctrl = 0, grec = 0, pending = 0, flash = 0; float gauge = 0; int16_t c1 = 0, c2 = 0; int ac = 0, mp = 0;
    bool pad = false;   /* a press of OK by the player (pad / keys), logged for the comparison */
    bool cont = false;  /* a combo was running when this call began (a continuation press) */
} g_fly;
uint32_t gauge_widget_flags(uint32_t ctrl) { const uint32_t gw = r32(ctrl + 0x10C4); return gw ? r32(gw + 0x28) : 0; }

bool is_slot_widget(uint32_t w) { const uint32_t v = r32(w); return v == kSlotVt || v == kSlotVt + 8; }

/* targeted enemy (field): current target point is in the enemy list (kind 2) */
bool target_is_enemy() {
    const uint32_t tm = r32(r32(kTargetRoot) + 0x64);
    if (!ok_ptr(tm)) return false;
    const uint32_t cur = r32(tm + 0x21C);
    if (!ok_ptr(cur)) return false;
    uint32_t p = r32(tm + 0x194 + 0xC * 2); int guard = 0;
    while (ok_ptr(p) && guard++ < 256) { if (p == cur) return true; p = r32(p + 8); }
    return false;
}
uint32_t g_engaged_seq = 0;
/* D9: the first frames of a fight the game still refuses (the core gate, code -5); an engage request is tried again,
 * like a player pressing again, every 300 ms up to 8 times before it gives up */
uint32_t g_retry_seq = 0; double g_retry_at = 0; int g_retries = 0;
bool g_cursor_touched = false;
int g_relayout_up = 0;

void style_from_harness(int v) {
    PciConfig c; pc_input_get_config(&c);
    c.hotbar_style = (uint8_t)v; pc_input_set_config(&c);
    HLOG("control type -> %d\n", v);
}
void dump_layout(uint32_t layout) {
    if (!ok_ptr(layout)) { HLOG("dump: no battle layout\n"); return; }
    for (int i = 0; i < 72; i++) {
        const uint32_t ch = layout + 0x220 + (uint32_t)i * 0x28, w = r32(ch + 4);
        if (!w) continue;
        HLOG("dump: channel %d widget 0x%08X vptr 0x%08X state %u skip %u mode %u alpha %.2f%s\n", i, w, r32(w), r32(ch + 8), r8(ch + 0x14),
             r32(ch + 0x24), rf(ch + 0x10), is_slot_widget(w) ? "  <- CMenu_WKB_Slot" : "");
    }
}
void harness_line(ppu_context* ctx, const char* line) {
    HLOG("HOTBAR_FILE: %s\n", line);
    char cmd[32] = ""; char arg[96] = ""; int a = 0, b = 0;
    std::sscanf(line, "%31s %95s", cmd, arg);
    if (!std::strcmp(cmd, "slot") && std::sscanf(line, "%*s %d %d", &a, &b) == 2) pc_hotbar_request_slot(a - 1, b - 1, PCH_SRCQ_HARNESS);
    else if (!std::strcmp(cmd, "fire")) {
        PchAction act;
        if (pch_action_parse(arg, (unsigned)std::strlen(arg), &act)) pc_hotbar_request(&act, -1, -1, PCH_SRCQ_HARNESS);
        else HLOG("HOTBAR_FILE: bad action '%s'\n", arg);
    } else if (!std::strcmp(cmd, "style")) style_from_harness(std::atoi(arg));
    else if (!std::strcmp(cmd, "staging")) { PchConfig c; pc_hotbar_get_config(&c); c.staging = (uint8_t)(std::atoi(arg) != 0); pc_hotbar_set_config(&c); HLOG("staging -> %d\n", c.staging); }
    else if (!std::strcmp(cmd, "hide")) { pc_hotbar_set_hide_mode(std::atoi(arg)); HLOG("hide mode -> %d\n", std::atoi(arg)); }
    else if (!std::strcmp(cmd, "edit")) pc_hotbar_set_editing(std::atoi(arg));
    else if (!std::strcmp(cmd, "catalog")) pc_hotbar_want_catalog();
    /* WKC local (hotbar P5): the Cross Hotbar -- "cross <set 1-8> <L|R> <slot 1-8>" fires a cross slot as the pad would,
     * "xset <1-8>" picks the current set, "xmode <0 hold|1 toggle|2 mixed>", "xopt <wxhb|r1|expanded|pass> <0|1>" */
    else if (!std::strcmp(cmd, "cross")) {
        int set = 0, slot = 0; char side[8] = "";
        if (std::sscanf(line, "%*s %d %7s %d", &set, side, &slot) == 3)
            pc_hotbar_request_cross(g_last.transformed ? 1 : 0, set - 1, (side[0] == 'R' || side[0] == 'r') ? 1 : 0, slot - 1);
    } else if (!std::strcmp(cmd, "xset")) { pc_input_xhb_set(g_last.transformed ? 1 : 0, std::atoi(arg) - 1); HLOG("cross set -> %d\n", std::atoi(arg)); }
    else if (!std::strcmp(cmd, "xmode") || !std::strcmp(cmd, "xopt")) {
        PchConfig c; pc_hotbar_get_config(&c);
        char what[32] = ""; int v = 0;
        if (!std::strcmp(cmd, "xmode")) c.x.mode = (uint8_t)(std::atoi(arg) % PCX_MODE_COUNT);
        else if (std::sscanf(line, "%*s %31s %d", what, &v) == 2) {
            if (!std::strcmp(what, "wxhb")) c.x.wxhb = (uint8_t)(v != 0);
            else if (!std::strcmp(what, "r1")) c.x.r1_cycle = (uint8_t)(v != 0);
            else if (!std::strcmp(what, "expanded")) c.x.expanded = (uint8_t)(v != 0);
            else if (!std::strcmp(what, "pass")) c.x.passthrough = (uint8_t)(v != 0);
            else if (!std::strcmp(what, "always")) c.x.always = (uint8_t)(v != 0);
            else if (!std::strcmp(what, "held")) c.x.show_held = (uint8_t)(v != 0);   /* WKC local (hotbar HB2) */
        }
        pc_hotbar_set_config(&c);
        HLOG("cross options: mode %s wxhb %u r1 %u expanded %u pass %u always %u\n", pcx_mode_label(c.x.mode), c.x.wxhb, c.x.r1_cycle, c.x.expanded, c.x.passthrough, c.x.always);
    }
    /* WKC local (hotbar HB3): "cd <used|all|off>" = Cooldown numbers, "circle <0|1>" = Hide Command Circle with hotbars */
    else if (!std::strcmp(cmd, "cd") || !std::strcmp(cmd, "circle")) {
        PchConfig c; pc_hotbar_get_config(&c);
        if (!std::strcmp(cmd, "cd")) c.cd_numbers = (uint8_t)(!std::strcmp(arg, "all") ? PCH_CDN_ALL : !std::strcmp(arg, "off") ? PCH_CDN_OFF : PCH_CDN_USED);
        else c.hide_circle = (uint8_t)(std::atoi(arg) != 0);
        pc_hotbar_set_config(&c);
        HLOG("cooldown numbers -> %s, hide command circle -> %u (now %s)\n", pch_cdn_label(c.cd_numbers), c.hide_circle,
             pc_hotbar_hide_circle_now() ? "hidden" : "drawn");
    }
    /* WKC local (hotbar HB2): "show <combat|always>" = HUD > Hotbar Display > Show hotbars */
    else if (!std::strcmp(cmd, "show")) {
        PchConfig c; pc_hotbar_get_config(&c);
        c.show = !std::strcmp(arg, "always") ? PCH_SHOW_ALWAYS : PCH_SHOW_COMBAT;
        pc_hotbar_set_config(&c);
        HLOG("show hotbars -> %s\n", pch_show_label(c.show));
    }
    else if (!std::strcmp(cmd, "dump")) {
        HLOG("dump: battle %d ready %d transformed %d gauge %.2f AC %d/%d MP %d cursor %d,%d combo %d staged %d sub-set %d char 0x%08X\n",
             g_last.battle, g_last.bar_ready, g_last.transformed, g_last.gauge, g_last.ac, g_last.ac_max, g_last.mp, g_last.cur_line + 1,
             g_last.cur_slot + 1, g_last.combo_active, g_last.staged, g_last.sub_set, g_last.char_id);
        for (int l = 0; l < g_last.lines; l++)
            for (int k = 0; k < PCH_LINE_SLOTS; k++) {
                const PchSlotInfo& i = g_last.pal[l][k];
                if (!i.filled) continue;
                HLOG("dump: line %d slot %d %s 0x%08X icon %d cat %u AC %u/%u MP %u name 0x%08X codes %d/%d%s %s\n", l + 1, k + 1, i.combo ? "combo" : "skill",
                     i.id, i.icon, i.cat, i.ac_out, i.ac_in, i.mp, i.name_tid, i.code1, i.code2, i.known ? "" : "(?)", i.cname);
            }
        dump_layout(g_ctrl ? g_ctrl + 0x110 : 0);
    } else if (!std::strcmp(cmd, "log")) { /* printed above */ }
    /* WKC local (slot labels): test runs put an action on a bar slot of the current profile (as the bar editor would):
     * "put <bar 1-10> <slot 1-12> <action>", "xput <set 1-8> <L|R> <slot 1-8> <action>" (action tokens as hotbars.ini) */
    else if (!std::strcmp(cmd, "put") || !std::strcmp(cmd, "xput")) {
        int set = 0, slot = 0; char side[8] = "", tok[40] = ""; PchAction act;
        if (!std::strcmp(cmd, "put") && std::sscanf(line, "%*s %d %d %39s", &a, &b, tok) == 3 && a >= 1 && a <= PCH_BARS && b >= 1 && b <= PCH_SLOTS &&
            pch_action_parse(tok, (unsigned)std::strlen(tok), &act)) {
            PchLayout l; char prof[64]; pc_hotbar_get_layout(&l, prof, sizeof prof);
            l.a[0][a - 1][b - 1] = act; HLOG("put: bar %d slot %d = %s (profile %s): %s\n", a, b, tok, prof, pc_hotbar_set_layout(&l) ? "saved" : "NOT saved");
        } else if (!std::strcmp(cmd, "xput") && std::sscanf(line, "%*s %d %7s %d %39s", &set, side, &slot, tok) == 4 && set >= 1 && set <= PCX_SETS &&
                   slot >= 1 && slot <= PCX_SLOTS && pch_action_parse(tok, (unsigned)std::strlen(tok), &act)) {
            PcxLayout l; pc_hotbar_get_cross(&l);
            l.a[0][set - 1][(side[0] == 'R' || side[0] == 'r') ? 1 : 0][slot - 1] = act;
            HLOG("xput: set %d %s slot %d = %s: %s\n", set, side, slot, tok, pc_hotbar_set_cross(&l) ? "saved" : "NOT saved");
        } else HLOG("HOTBAR_FILE: bad %s line\n", cmd);
    }
    (void)ctx;
}
}   // namespace

/* ===================================================================== WKC local (slot labels): THE EDIT COMMANDS SCREEN
 * Read every frame while Combat Setup > Edit Commands has the focus and a hotbar control type is on (Original: nothing is
 * read, nothing is drawn), published for the overlay's badges (hotbar_ui.cpp). Nothing in the game is written. What the
 * game does (CMenu_MainMenu_FcPallet "FcPallet", RTTI vtable 0x0135DF80; read from the binary, see PROGRESS "slot labels"):
 *   - the command lines are edited IN PLACE: FUN_00397690(status, line, slot) = status +0x170 + (line * 7 + slot) * 8, the
 *     very entries the battle bar (and so the hotbars) fire; status = fn_3fdedc(party, the character id at FcPallet+0x70C)
 *   - FUN_0061f628 draws one row; the screen's row r shows line (FcPallet+0x4B2 cursor line + r) % 3 (fn_6203b8). Slot s of
 *     a row is the layout's node 36 (the plate) / 45 (the icon) at instance B + s, B per row from the table at
 *     *(TOC+0x2AAC)+0x108: 200 = row 0 (the top, bright), 220 = row 1, 230 = row 2, and two copies that only show while the
 *     rows scroll (FcPallet+0x734 bit 25): 240 = row 0 below, 210 = row 2 above. The rows' contents are redrawn when the
 *     scroll ENDS, so while it runs the old cursor line still names them.
 *   - Access command sets (FcPallet_SaveLoad, embedded at FcPallet+0x28): the chosen set (SaveLoad+0x34A) is previewed with
 *     nodes 996 (plate) / 1000 (icon) at instance 600 + line * 7 + slot; its entries FUN_003fb4f8(FUN_003fc080(party,
 *     status vf+0x2C), set, line, slot) (the set is copied into the lines when it is loaded: fn_4030c0).
 *   - the focused widget (mouse_hooks.cpp) leads to FcPallet: FcPallet itself, SaveLoad - 0x28, the skill list's
 *     *(List+0xF8) - 0x584 (written when the screen opens, FcPallet vf09), else *(*(game+0x60)+0x1014). */
namespace {
constexpr uint32_t kFcVt = 0x0135DF80u, kFcListVt = 0x0135DFE8u, kFcSlVt = 0x0135E050u;
bool is_fc(uint32_t o) { if (!ok_ptr(o)) return false; const uint32_t v = r32(o); return v == kFcVt || v == kFcVt + 8; }
struct CsNodes {
    uint32_t layout = 0; double t = 0; uint16_t base[5] = {};
    uint32_t plate[5][PCH_LINE_SLOTS] = {}, icon[5][PCH_LINE_SLOTS] = {};
    uint32_t pv_plate[3][PCH_LINE_SLOTS] = {}, pv_icon[3][PCH_LINE_SLOTS] = {};
    int n_plate = 0, n_icon = 0, n_pv = 0;
} g_csn;
const uint8_t kCsRow[5] = {0, 0, 1, 2, 2};
bool cs_node_pos(uint32_t node, float* x, float* y, float* alpha, int depth = 0) {   /* as mouse_hooks.cpp node_pos */
    if (!ok_ptr(node) || depth > 24) { *x = *y = 0; *alpha = 0; return false; }
    const uint32_t parent = r32(node + 0x38);
    const bool vis = (r32(node + 0x78) & 1) != 0;
    const float a = rf(node + 0x74);
    if (parent && (int32_t)r32(parent + 0x30) != -1) {
        float px, py, pa; const bool pv = cs_node_pos(parent, &px, &py, &pa, depth + 1);
        *x = px + rf(node + 0x04); *y = py + rf(node + 0x08); *alpha = pa * a;
        return pv && vis;
    }
    *x = rf(node + 0x04); *y = rf(node + 0x08); *alpha = a;
    return vis;
}
void cs_union(float u[4], float x0, float y0, float x1, float y1) {
    if (u[2] <= u[0]) { u[0] = x0; u[1] = y0; u[2] = x1; u[3] = y1; return; }
    u[0] = std::fmin(u[0], x0); u[1] = std::fmin(u[1], y0); u[2] = std::fmax(u[2], x1); u[3] = std::fmax(u[3], y1);
}
void cs_node_rect(uint32_t node, float x, float y, int depth, int* budget, float u[4]) {   /* as mouse_hooks.cpp node_rect */
    if (!ok_ptr(node) || depth > 4 || --*budget < 0) return;
    const unsigned count = r16(node + 0x10);
    const uint32_t base = r32(r32(node + 0x1C));
    unsigned e = count, guard = 0;
    while (e && base && guard++ <= count + 1 && guard < 64) {
        const uint32_t ref = base + (e - 1) * 12, piece = r32(ref);
        if (piece) {
            const float rx = rf(piece + 0x08), ry = rf(piece + 0x0C);
            const float w = (float)r16(piece + 0x10) * (rx > 0 && rx < 64 ? rx : 0.0f), h = (float)r16(piece + 0x12) * (ry > 0 && ry < 64 ? ry : 0.0f);
            if (w > 0 && h > 0 && w < 2600 && h < 1500) {
                const float px = x + (float)(int16_t)r16(piece + 0x04), py = y + (float)(int16_t)r16(piece + 0x06);
                cs_union(u, px, py, px + w, py + h);
            }
        }
        e = r16(ref + 8);
    }
    unsigned kids = 0;
    for (uint32_t c = r32(node + 0x3C); c && kids < 32; c = r32(c + 0x44), kids++) {
        if (!(r32(c + 0x78) & 1)) continue;
        cs_node_rect(c, x + rf(c + 0x04), y + rf(c + 0x08), depth + 1, budget, u);
    }
}
/* the node's box on screen (game space) when it is shown; false when hidden / faded out */
bool cs_box(uint32_t node, float out[4], float* alpha) {
    float x, y, a;
    if (!node || !cs_node_pos(node, &x, &y, &a) || a < 0.02f) return false;
    float u[4] = {0, 0, 0, 0}; int budget = 48;
    cs_node_rect(node, x, y, 0, &budget, u);
    if (u[2] - u[0] < 4.0f || u[3] - u[1] < 4.0f) return false;
    std::memcpy(out, u, sizeof u); *alpha = a;
    return true;
}
/* one walk of the layout's node map: the plates / icons of the 5 row places and of the preview */
void cs_collect(uint32_t layout) {
    g_csn = CsNodes{}; g_csn.layout = layout; g_csn.t = now_ms();
    static const uint16_t kOff[5] = {0x108, 0x110, 0x10C, 0x10E, 0x10A}, kDef[5] = {200, 240, 220, 230, 210};
    const uint32_t T = r32(kTOC + 0x2AAC);
    for (int i = 0; i < 5; i++) { const uint16_t b = r16(T + kOff[i]); g_csn.base[i] = (b >= 100 && b < 2000) ? b : kDef[i]; }
    const uint32_t lm = layout + 0x24;
    const unsigned subs = r16(lm + 4);
    const uint32_t lbase = r32(r32(lm + 0x0C)), lidx = lbase + r32(lm + 0x10);
    for (unsigned i = 0; i < subs && i < 64 && lbase; i++) {
        const unsigned e = r16(lidx + 2 * i);
        if (!e) continue;
        const uint32_t S = r32(lbase + (e - 1) * 12);
        if (!ok_ptr(S)) continue;
        const uint32_t m = S + 0x0C;
        const unsigned cnt = r16(m + 4);
        const uint32_t base = r32(r32(m + 0x0C)), idx = base + r32(m + 0x10);
        for (unsigned k = 0; k < cnt && k < 6000 && base; k++) {
            const unsigned q = r16(idx + 2 * k);
            if (!q) continue;
            const uint32_t ent = base + (q - 1) * 12, node = r32(ent), key = r32(ent + 4);
            if (!ok_ptr(node) || key < 10000u) continue;
            const uint32_t fam = key / 10000u, inst = key % 10000u;
            if (fam == 36 || fam == 45) {
                for (int b = 0; b < 5; b++)
                    if (inst >= g_csn.base[b] && inst < g_csn.base[b] + (uint32_t)PCH_LINE_SLOTS) {
                        if (fam == 36) { g_csn.plate[b][inst - g_csn.base[b]] = node; g_csn.n_plate++; }
                        else { g_csn.icon[b][inst - g_csn.base[b]] = node; g_csn.n_icon++; }
                    }
            } else if ((fam == 996 || fam == 1000) && inst >= 600 && inst < 621) {
                const int r = (int)(inst - 600) / 7, s = (int)(inst - 600) % 7;
                if (fam == 996) g_csn.pv_plate[r][s] = node; else g_csn.pv_icon[r][s] = node;
                g_csn.n_pv++;
            }
        }
    }
    static int said = -1; const int sig = g_csn.n_plate * 10000 + g_csn.n_icon * 100 + g_csn.n_pv;
    if (sig != said) { said = sig;
        HLOG("edit commands: layout 0x%08X nodes: %d plates + %d icons in row places %u %u %u %u %u, %d preview nodes\n", layout,
             g_csn.n_plate, g_csn.n_icon, g_csn.base[0], g_csn.base[1], g_csn.base[2], g_csn.base[3], g_csn.base[4], g_csn.n_pv); }
}
void cs_entry(uint32_t e, PchCmdEntry* o) {
    std::memset(o, 0, sizeof *o);
    if (!ok_ptr(e) || !r16(e + 4)) return;
    o->filled = 1; o->combo = r8(e + 6) != 0 ? 1 : 0;
    o->id = o->combo ? r8(e + 3) : r32(e);
}
uint32_t g_cs_fc = 0, g_cs_said = 0; int g_cs_line = 0;
int g_cs_set = -1; unsigned g_cs_set_frame = 0, g_cs_frame = 0; PchCmdEntry g_cs_setl[PCH_LINES][PCH_LINE_SLOTS];
bool g_cs_pv_said = false;

void cmd_screen_tick(ppu_context* ctx) {
    uint32_t w = 0, vt = 0, layout = 0; double age = 1e9;
    uint32_t fc = 0; const char* how = "?";
    if (!wkc2_fc_focus(&w, &vt, &layout, &age) || age > 400.0 || !ok_ptr(layout)) {
        /* the screen's own pop-ups ("Save or load a command set?") have a class of their own: while one of the SAME layout
           has the focus, the FcPallet seen last stays (the plates' visibility below still decides what is on screen) */
        uint32_t al = 0; double aa = 1e9;
        if (!g_cs_fc || !wkc2_any_focus(&al, &aa) || aa > 400.0 || al != g_csn.layout || !is_fc(g_cs_fc)) return;
        layout = al; fc = g_cs_fc; how = "pop-up of the screen";
    }
    if (!pc_hotbar_active()) return;                                                         /* Original: nothing */
    g_cs_frame++;
    if (fc) { /* kept from before */ }
    else if (vt == kFcVt) { fc = w; how = "focused"; }
    else if (vt == kFcSlVt) { fc = w - 0x28; how = "command sets - 0x28"; }
    else if (vt == kFcListVt) { fc = r32(w + 0xF8) - 0x584; how = "skill list +0xF8"; }
    if (!is_fc(fc)) { const uint32_t mm = r32(r32(kTargetRoot) + 0x60); fc = ok_ptr(mm) ? r32(mm + 0x1014) : 0; how = "menu +0x1014"; }
    if (!is_fc(fc)) { if (g_cs_said != 1) { g_cs_said = 1; HLOG("edit commands: focused widget 0x%08X (class vtable 0x%08X) but no FcPallet found\n", w, vt); } return; }
    uint32_t p = r32(kTOC + 0x2A78); p = r32(p); p = r32(p + 0x6C); p = r32(p + 8);
    const uint32_t party = r32(p + 0x110), id = r32(fc + 0x70C);
    const uint32_t st = ok_ptr(party) ? call(ctx, func_003FDEDC, party, id) : 0;
    if (!ok_ptr(st) || (r32(st + 0xEC8) >> 31)) return;   /* no character / transformed (the Incorruptus lines are not edited here) */
    static PchCmdScreen cs; std::memset(&cs, 0, sizeof cs);
    cs.char_id = vcall(ctx, st, 0x1C, 3);
    cs.set = -1;
    if (fc != g_cs_said) {
        g_cs_said = fc; g_cs_pv_said = false;
        HLOG("edit commands: FcPallet 0x%08X (%s, widget 0x%08X) layout 0x%08X status 0x%08X character +0x70C 0x%08X, profile id 0x%08X\n",
             fc, how, w, layout, st, id, cs.char_id);
    }
    for (int l = 0; l < PCH_LINES; l++)
        for (int s = 0; s < PCH_LINE_SLOTS; s++) cs_entry(st + 0x170 + (uint32_t)(l * 7 + s) * 8, &cs.live[l][s]);
    {   /* WKC local (assign buttons): the highlighted command slot (FcPallet+0x4B2 line, +0x4B0 slot; vf21 reads them so) and the
           live entries' names (only when they change: skill_info is cached, combos are read from the status record) */
        static PchCmdEntry named[PCH_LINES][PCH_LINE_SLOTS]; static char names[PCH_LINES][PCH_LINE_SLOTS][48]; static uint32_t named_st = 0;
        if (named_st != st || std::memcmp(named, cs.live, sizeof named)) {
            named_st = st; std::memcpy(named, cs.live, sizeof named);
            const uint32_t db = game_db();
            for (int l = 0; l < PCH_LINES; l++)
                for (int s = 0; s < PCH_LINE_SLOTS; s++) {
                    names[l][s][0] = 0;
                    if (!cs.live[l][s].filled || !ok_ptr(db)) continue;
                    PchSlotInfo in; fill_entry(ctx, db, st, st + 0x170 + (uint32_t)(l * 7 + s) * 8, &in);
                    std::snprintf(names[l][s], sizeof names[l][s], "%s", in.cname);
                }
        }
        std::memcpy(cs.name, names, sizeof cs.name);
        cs.focus = (int8_t)(vt == kFcVt && std::strcmp(how, "focused") == 0 ? 1 : 0);
        const int cl = (int16_t)r16(fc + 0x4B2), cc = (int16_t)r16(fc + 0x4B0);
        cs.cur_line = (int8_t)(cl >= 0 && cl < 3 ? cl : 0); cs.cur_slot = (int8_t)(cc >= 0 && cc < PCH_LINE_SLOTS ? cc : 0);
        cs.moving = (uint8_t)((r32(fc + 0x734) >> 22) & 1);
    }
    if (layout != g_csn.layout || now_ms() - g_csn.t > 2000.0) cs_collect(layout);
    /* the line the rows were drawn for: the cursor line, but the one before while the rows scroll */
    int cur = (int16_t)r16(fc + 0x4B2); if (cur < 0 || cur > 2) cur = 0;
    const bool scrolling = ((r32(fc + 0x734) >> 25) & 1) != 0;
    if (!scrolling || fc != g_cs_fc) g_cs_line = cur;
    g_cs_fc = fc;
    for (int i = 0; i < 5 && cs.rows < PCH_CS_ROWS; i++) {
        PchCmdRow& R = cs.row[cs.rows];
        const int line = (g_cs_line + kCsRow[i]) % 3;
        bool any = false;
        for (int s = 0; s < PCH_LINE_SLOTS; s++) {
            float b[4], a;
            if (!cs_box(g_csn.plate[i][s], b, &a)) continue;
            float ib[4], ia;
            if (cs_box(g_csn.icon[i][s], ib, &ia) && ib[2] - ib[0] < 60.0f) std::memcpy(R.icon[s], ib, sizeof ib);
            else { R.icon[s][0] = b[0] + 4; R.icon[s][1] = b[1] + 3; R.icon[s][2] = b[0] + 34; R.icon[s][3] = b[1] + 33; }   /* empty slot: where its icon goes */
            R.shown[s] = 1; if (a > R.alpha) R.alpha = a; any = true;
        }
        if (!any) continue;
        R.used = 1; R.preview = 0; R.line = (uint8_t)line; R.top = kCsRow[i] == 0;
        std::memcpy(R.e, cs.live[line], sizeof R.e);
        cs.rows++;
    }
    /* Access command sets: the preview of the chosen set */
    bool pv_any = false; float pv_box[3][PCH_LINE_SLOTS][4] = {}, pv_a[3] = {}; uint8_t pv_shown[3][PCH_LINE_SLOTS] = {};
    for (int r = 0; r < 3; r++)
        for (int s = 0; s < PCH_LINE_SLOTS; s++) {
            float b[4], a;
            if (!cs_box(g_csn.pv_icon[r][s], b, &a) || b[2] - b[0] > 60.0f) continue;
            std::memcpy(pv_box[r][s], b, sizeof b); pv_shown[r][s] = 1; if (a > pv_a[r]) pv_a[r] = a; pv_any = true;
        }
    if (pv_any) {
        const int set = (int16_t)r16(fc + 0x28 + 0x34A);
        if (set >= 0 && set < 5) {
            if (set != g_cs_set || g_cs_frame - g_cs_set_frame >= 15) {   /* the set's entries (saving into it changes them) */
                g_cs_set = set; g_cs_set_frame = g_cs_frame;
                std::memset(g_cs_setl, 0, sizeof g_cs_setl);
                const uint32_t sets = call(ctx, func_003FC080, party, vcall(ctx, st, 0x2C));
                if (ok_ptr(sets))
                    for (int l = 0; l < 3; l++)
                        for (int s = 0; s < PCH_LINE_SLOTS; s++)
                            cs_entry(call(ctx, func_003FB4F8, sets, (uint32_t)set, (uint32_t)l, (uint32_t)s), &g_cs_setl[l][s]);
                std::memcpy(g_cs_setl[3], cs.live[3], sizeof g_cs_setl[3]);
            }
            cs.set = set;
            std::memcpy(cs.setl, g_cs_setl, sizeof cs.setl);
            for (int r = 0; r < 3 && cs.rows < PCH_CS_ROWS; r++) {
                PchCmdRow& R = cs.row[cs.rows];
                bool any = false;
                for (int s = 0; s < PCH_LINE_SLOTS; s++) if (pv_shown[r][s]) { std::memcpy(R.icon[s], pv_box[r][s], sizeof pv_box[r][s]); R.shown[s] = 1; any = true; }
                if (!any) continue;
                R.used = 1; R.preview = 1; R.line = (uint8_t)r; R.top = 1; R.alpha = pv_a[r];
                std::memcpy(R.e, g_cs_setl[r], sizeof R.e);
                cs.rows++;
            }
            if (!g_cs_pv_said && log_on()) {
                g_cs_pv_said = true;
                for (int r = 0; r < 3; r++) for (int s = 0; s < PCH_LINE_SLOTS; s++) if (pv_shown[r][s])
                    HLOG("edit commands: set %d preview line %d slot %d icon %.0f,%.0f-%.0f,%.0f\n", set + 1, r + 1, s + 1, pv_box[r][s][0], pv_box[r][s][1], pv_box[r][s][2], pv_box[r][s][3]);
            }
        }
    }
    pc_hotbar_publish_cmdscreen(&cs);
}
}   // namespace

/* StepBattleMenu FUN_0068E6E4, after FUN_000C0690: r30 = the battle menu controller. Every battle frame. */
extern "C" void wkc2_hotbar_battle_step(ppu_context* ctx) {
    const uint32_t ctrl = (uint32_t)ctx->gpr[30];
    if (!ok_ptr(ctrl)) return;
    g_ctrl = ctrl;
    if (r32(ctrl + 0x110C) != 2) return;   /* not up: the field reader runs */
    Ctx c;
    c.ctrl = ctrl; c.st = r32(ctrl + 0x10CC); c.grec = r32(ctrl + 0x10D0); c.widget = r32(ctrl + 0x10C0);
    c.battle = r32(ctrl + 0x10DC) != 0; c.ready = bar_menu_state() == 4; c.db = game_db();
    c.transformed = ok_ptr(c.st) && (r32(c.st + 0xEC8) >> 31);
    c.char_id = call(ctx, func_003FE030, party_object(), 3);
    if (!c.battle) return;
    g_battle_seen = now_ms();
    { static uint32_t said_st = 0; if (said_st != c.st && log_on()) { said_st = c.st;
        HLOG("character (battle): status 0x%08X id(FUN_003FE030) 0x%08X vf+0x1C 0x%08X vf+0x2C 0x%08X rec+0 %08X %08X %08X %08X\n", c.st, c.char_id,
             vcall(ctx, c.st, 0x1C, 3), vcall(ctx, c.st, 0x2C), r32(c.st + 4), r32(c.st + 8), r32(c.st + 0xC), r32(c.st + 0x10)); } }
    static unsigned said = 0;
    if (said < 2) { said++; HLOG("battle step: ctrl 0x%08X status 0x%08X gauge rec 0x%08X slot widget 0x%08X db 0x%08X thread %lu\n", ctrl, c.st, c.grec, c.widget, c.db,
#ifdef _WIN32
        (unsigned long)GetCurrentThreadId()
#else
        0ul
#endif
    ); }
    /* staging safety: restore as soon as the combo is over / anything changed */
    if (g_stage.st != PCH_ST_IDLE) {
        const bool combo = ok_ptr(c.widget) && ((r32(c.widget + 0x28) >> 29) & 1);
        const float g = ok_ptr(c.grec) ? rf(c.grec + 0x14) : 1.0f;
        if (pch_stage_tick(&g_stage, combo, 1, c.st, g, now_ms())) restore_stage("(combo over)");
    }
    const bool active = pc_hotbar_active() != 0;
    static bool was_active = false;
    if (was_active && !active && g_cursor_touched && c.ready) {
        /* back to the original bar after the hotbar moved its cursor: Down + Up makes the game lay the plates out again */
        pc_input_synthetic_queue(0x0040u); g_relayout_up = 8;   /* Down now, Up 8 frames later (back to back, the bar takes one) */
        g_cursor_touched = false;
        HLOG("original command bar shown again: Down + Up so the game redraws its plates\n");
    }
    was_active = active;
    if (g_relayout_up > 0 && --g_relayout_up == 0) pc_input_synthetic_queue(0x0010u);
    read_state(ctx, c, active);
    refill_tick(c, g_last.gauge);
    watch_tick(g_last);
    if (pc_hotbar_catalog_wanted()) publish_catalog(ctx, c);
}

/* Every frame (StepInputMan, from pc_input_hooks.cpp): the harness, the field reader, staging safety, engage. */
extern "C" void wkc2_hotbar_frame(ppu_context* ctx) {
    char line[160];
    if (pc_hotbar_file_next(line, sizeof line)) harness_line(ctx, line);
    const double t = now_ms();
    const bool in_battle = t - g_battle_seen < 200.0;
    if (g_stage.st != PCH_ST_IDLE && !in_battle) restore_stage("(fight over)");
    if (in_battle) return;
    cmd_screen_tick(ctx);   /* WKC local (slot labels): Combat Setup > Edit Commands (nothing unless it has the focus) */
    static unsigned frame = 0;
    const bool want_catalog = pc_hotbar_catalog_wanted() != 0;
    if ((++frame & 3) && !want_catalog) {   /* outside battle: every 4th frame is plenty */
        PchRequest r; if (!pc_hotbar_peek(&r)) return;
    }
    Ctx c;
    const uint32_t party = party_object();
    if (!ok_ptr(party)) return;
    c.st = call(ctx, func_003FE000, party);
    if (!ok_ptr(c.st)) return;
    c.char_id = call(ctx, func_003FE030, party, 3);
    c.db = game_db();
    const uint32_t owner = gauge_owner();
    c.grec = ok_ptr(owner) ? call(ctx, func_00291CF4, owner, c.char_id) : 0;
    c.transformed = (r32(c.st + 0xEC8) >> 31) != 0;
    { static uint32_t said_st = 0; if (said_st != c.st && log_on()) { said_st = c.st;
        HLOG("character (field): status 0x%08X id(FUN_003FE030) 0x%08X vf+0x1C 0x%08X vf+0x2C 0x%08X rec+0 %08X %08X %08X %08X\n", c.st, c.char_id,
             vcall(ctx, c.st, 0x1C, 3), vcall(ctx, c.st, 0x2C), r32(c.st + 4), r32(c.st + 8), r32(c.st + 0xC), r32(c.st + 0x10)); } }
    read_state(ctx, c, false);
    if (want_catalog) publish_catalog(ctx, c);
    /* D9: outside battle, a combat slot on a targeted enemy engages (Cross) and fires once the bar is up */
    PchRequest r;
    if (pc_hotbar_peek(&r) && r.act.kind != PCH_SYSTEM) {
        PchConfig cfg; pc_hotbar_get_config(&cfg);
        if (r.seq != g_engaged_seq) {
            g_engaged_seq = r.seq;
            if (cfg.engage && target_is_enemy() && !pc_input_menu()) {
                pc_input_synthetic_queue(0x4000u);   /* Cross: the game's own engage */
                pc_hotbar_extend(r.seq, PCH_REQ_ENGAGE_MS);
                HLOG("request #%u outside battle: target is an enemy -> Cross (engage), fires when the command bar is up\n", r.seq);
            } else {
                pc_hotbar_done(r.seq, 0, 0, 0, 0);
                HLOG("request #%u outside battle: no enemy targeted -> not used (the game's rule: \"You are not in battle.\")\n", r.seq);
            }
        }
    }
}

/* fn_69DCC8 (CMenu_WKB_Slot input handler) entry: r3 widget, r5 layout, r7 the input event. */
extern "C" void wkc2_hotbar_slot_pre(ppu_context* ctx) {
    g_fly.on = false; g_fly.pad = false;
    const uint32_t w = (uint32_t)ctx->gpr[3], ev = (uint32_t)ctx->gpr[7];
    if (!ok_ptr(w) || !ok_ptr(ev)) return;
    const uint32_t ctrl = r32(w + 0xA0), st = r32(ctrl + 0x10CC), grec = r32(ctrl + 0x10D0);
    if (!ok_ptr(st)) return;
    const uint32_t evf = r32(ev + 4), flags = r32(w + 0x28);
    const bool ready = bar_menu_state() == 4;
    auto snapshot = [&](InFlight& f, int line, int slot) {
        f.widget = w; f.ctrl = ctrl; f.grec = grec; f.pending = r32(grec + 0x20); f.flash = gauge_widget_flags(ctrl);
        f.gauge = ok_ptr(grec) ? rf(grec + 0x14) : 0; f.line = line; f.slot = slot;
        f.ac = (int16_t)(vcall(ctx, st, 0x208, 3) & 0xFFFF); f.mp = r16(st + 0x20);
        const uint32_t sc = scratch(ctx); vm_write32(sc, 0);
        f.c1 = (int16_t)(call(ctx, func_003B8288, st, (uint32_t)line, (uint32_t)slot, 0, 1, 3) & 0xFFFF);
        f.c2 = (int16_t)(call(ctx, func_003AF2F8, st, (uint32_t)line, (uint32_t)slot, sc, 3) & 0xFFFF);
    };
    if ((evf & 2) && g_stage.st == PCH_ST_HELD) {
        /* the player's own OK while a staged combo is held: the hold ends first, so whatever the player chooses acts on
         * the character's true command lines (e.g. Command Set can never copy a staging entry into a saved set) */
        const uint32_t cur = st + ((r32(st + 0xEC8) >> 31) ? 0xE28u : 0x170u) + (uint32_t)(((int16_t)r16(w + 0xA6)) * 7 + (int16_t)r16(w + 0xA4)) * 8;
        if (cur != g_stage.addr) restore_stage("(the player chose another command)");
    }
    if ((evf & 2) && log_on()) {   /* the player's own OK (pad / keys / synthetic Cross): logged for the comparison */
        snapshot(g_fly, (int16_t)r16(w + 0xA6), (int16_t)r16(w + 0xA4));
        g_fly.pad = true;
        HLOG("pad OK: line %d slot %d gauge %.2f AC %d MP %d codes %d/%d ready %d combo %u\n", g_fly.line + 1, g_fly.slot + 1, g_fly.gauge, g_fly.ac, g_fly.mp,
             g_fly.c1, g_fly.c2, (int)ready, (flags >> 29) & 1);
        return;
    }
    if (!pc_hotbar_active()) return;
    PchRequest r;
    if (!pc_hotbar_peek(&r) || r.act.kind == PCH_SYSTEM) return;
    if (!ready) return;                                              /* not taking input: keep it waiting */
    if (r.seq == g_retry_seq && now_ms() < g_retry_at) return;       /* D9: next try of an engage request */
    if (((flags >> 22) & 1) || ((flags >> 21) & 1) || (int8_t)r8(w + 0x11E) > 0) return;   /* busy (a list / transform) */
    if (r32(ev + 0xC) & 0x20000000u) return;                         /* R1 held: the chord is the player's */
    const bool transformed = (r32(st + 0xEC8) >> 31) != 0;
    const int lines = transformed ? 2 : 4;
    const uint32_t pal = st + (transformed ? 0xE28 : 0x170);
    int line = -1, slot = -1; bool stage = false;
    PchConfig cfg; pc_hotbar_get_config(&cfg);
    if (r.act.kind == PCH_PALETTE) {
        line = r.act.line; slot = r.act.slot;
        if (line >= lines || slot >= PCH_LINE_SLOTS || !r16(pal + (uint32_t)(line * 7 + slot) * 8 + 4)) {
            pc_hotbar_done(r.seq, 0, 0, 0, 0); HLOG("request #%u: P%d.%d is empty -> nothing to use\n", r.seq, line, slot); return;
        }
    } else {
        PchState s = g_last;
        if (pch_find_on_palette(&s, &r.act, &line, &slot) < 0) {
            if (!cfg.staging || transformed || (r.act.kind == PCH_COMBO && !cfg.staging_combos)) {
                pc_hotbar_done(r.seq, 0, 0, 0, 0);
                HLOG("request #%u: not on the command lines and %s -> not used\n", r.seq, transformed ? "Incorruptus has no learned list" : r.act.kind == PCH_COMBO ? "\"Combos too\" is off" : "\"Any learned skill\" is off");
                return;
            }
            stage = true; line = 0; slot = 6;   /* the staging slot: line 1, slot 7 */
        }
    }
    const bool combo_running = (flags >> 29) & 1;
    const int cl = (int16_t)r16(w + 0xA6), cs = (int16_t)r16(w + 0xA4);
    if (combo_running) {
        const bool same = stage ? (g_stage.st == PCH_ST_HELD && pch_stage_same(&g_stage, &r.act)) : (line == cl && slot == cs);
        if (!same) { pc_hotbar_done(r.seq, 0, 0, 0, 0); HLOG("request #%u: a combo is running -> only that combo continues\n", r.seq); return; }
    }
    const uint32_t entry = pal + (uint32_t)(line * 7 + slot) * 8;
    if (stage) {
        uint8_t cur[8]; for (int i = 0; i < 8; i++) cur[i] = r8(entry + (uint32_t)i);
        if (!pch_stage_arm(&g_stage, &r.act, st, entry, line, slot, cur, now_ms())) {
            pc_hotbar_done(r.seq, 0, 0, 0, 0); HLOG("request #%u: staging busy -> not used\n", r.seq); return;
        }
        for (int i = 0; i < 8; i++) vm_write8(entry + (uint32_t)i, g_stage.staged[i]);
    }
    /* the cursor block (widget +0xA4 slot / +0xA6 line, absolute +0xAC / +0xAE) and the event's copies */
    vm_write16(w + 0xA4, (uint16_t)slot); vm_write16(w + 0xA6, (uint16_t)line);
    vm_write16(w + 0xAC, (uint16_t)slot); vm_write16(w + 0xAE, (uint16_t)line);
    vm_write16(ev + 0x10, (uint16_t)slot); vm_write16(ev + 0x12, (uint16_t)line);
    vm_write16(ev + 0x18, (uint16_t)slot); vm_write16(ev + 0x1A, (uint16_t)line);
    if (line != cl) g_cursor_touched = true;
    snapshot(g_fly, line, slot);
    vm_write32(ev + 4, (evf & ~1u) | 2u);   /* OK, for this one call */
    g_fly.on = true; g_fly.seq = r.seq; g_fly.staged = stage; g_fly.cont = combo_running;
    HLOG("request #%u -> slot handler: line %d slot %d%s (cursor was %d,%d) gauge %.2f AC %d MP %d codes %d/%d pending 0x%08X\n", r.seq, line + 1, slot + 1,
         stage ? " [STAGED]" : "", cl + 1, cs + 1, g_fly.gauge, g_fly.ac, g_fly.mp, g_fly.c1, g_fly.c2, g_fly.pending);
}

/* fn_69DCC8 return. */
extern "C" void wkc2_hotbar_slot_post(ppu_context*) {
    if (!g_fly.on && !g_fly.pad) return;
    const uint32_t pending = r32(g_fly.grec + 0x20), flash = gauge_widget_flags(g_fly.ctrl);
    const bool flashed = ((flash & ~g_fly.flash) & 0x8000000u) != 0 || (g_fly.gauge < 1.0f && (flash & 0x8000000u));
    const bool issued = pending != g_fly.pending && pending != 0;
    const bool combo = ok_ptr(g_fly.widget) && ((r32(g_fly.widget + 0x28) >> 29) & 1);
    if (g_fly.pad) {
        HLOG("pad OK result: pending 0x%08X -> 0x%08X%s, gauge %.2f codes %d/%d -> %s\n", g_fly.pending, pending, issued ? " (new)" : "", g_fly.gauge, g_fly.c1, g_fly.c2,
             g_fly.gauge < 1.0f ? "REFUSED (gauge not full)" : (g_fly.c1 || g_fly.c2) ? "REFUSED by the game's check" : "taken (watch: gauge drop = it ran)");
        g_fly.pad = false;
        g_watch = Watch{}; g_watch.seq = 0xFFFFFFFFu; g_watch.t0 = now_ms(); g_watch.gauge = g_fly.gauge; g_watch.ac = g_fly.ac; g_watch.mp = g_fly.mp;
        return;
    }
    g_fly.on = false;
    if (g_fly.staged && g_fly.cont) { g_stage.st = PCH_ST_HELD; HLOG("staging still held (a combo step)\n"); }   /* continuation: the tick ends it */
    else if (g_fly.staged && pch_stage_after_call(&g_stage, g_fly.gauge < 1.0f || g_fly.c1 || g_fly.c2, now_ms())) restore_stage("(after the call)");
    else if (g_fly.staged) HLOG("staging held while the combo runs\n");
    const bool gauge_low = g_fly.gauge < 1.0f;
    if (g_fly.seq == g_engaged_seq && !gauge_low && g_fly.c1 == -5) {
        if (g_retry_seq != g_fly.seq) { g_retry_seq = g_fly.seq; g_retries = 0; }
        if (++g_retries <= 8) {
            g_retry_at = now_ms() + 300.0;
            pc_hotbar_extend(g_fly.seq, 1000.0);
            HLOG("request #%u (engage) refused at the start of the fight (code -5): trying again (%d/8)\n", g_fly.seq, g_retries);
            return;
        }
    }
    pc_hotbar_done(g_fly.seq, issued || (!gauge_low && !g_fly.c1 && !g_fly.c2), g_fly.c1, g_fly.c2, gauge_low);
    HLOG("request #%u answered: pending 0x%08X -> 0x%08X%s, gauge %.2f codes %d/%d -> %s, combo %d\n", g_fly.seq, g_fly.pending, pending, issued ? " (new)" : "",
         g_fly.gauge, g_fly.c1, g_fly.c2, gauge_low ? "REFUSED (gauge not full)" : (g_fly.c1 || g_fly.c2) ? "REFUSED by the game's check" : "taken (watch: gauge drop = it ran)", (int)combo);
    (void)flashed;
    g_watch = Watch{}; g_watch.seq = g_fly.seq; g_watch.t0 = now_ms(); g_watch.gauge = g_fly.gauge; g_watch.ac = g_fly.ac; g_watch.mp = g_fly.mp;
}

/* fn_45F74 (layout draw), after the channel widget's vf20 (pre-draw) returned: r29 = channel, r1+0x70 = its skip flag. */
extern "C" void wkc2_hotbar_draw20(ppu_context* ctx) {
    if (!(pc_hotbar_hide_mode() & 1)) return;
    const uint32_t w = r32((uint32_t)ctx->gpr[29] + 4);
    if (!is_slot_widget(w) || !pc_hotbar_active()) return;
    vm_write8((uint32_t)ctx->gpr[1] + 0x70, 1);
}
/* fn_43934 (vf22 pass over the channels): 1 = skip this widget (r3 / r9 = widget). */
extern "C" int wkc2_hotbar_skip_draw22(ppu_context* ctx) {
    if (!(pc_hotbar_hide_mode() & 2)) return 0;
    const uint32_t w = (uint32_t)ctx->gpr[9];
    return is_slot_widget(w) && pc_hotbar_active();
}

/* Hide mode 4 (default): the battle layout's node 35 (battle14_en.lia: the command bar group -- slot plates 114/87,
 * icons 49/95, names 109/102, the line badge 143/116 and the line marks 144; the AC gauge 64 and the directive ring
 * 120 are its siblings) is drawn as not shown, only for the duration of the layout's node draw func_0005E0E4 in
 * fn_45F74 (bit 0 of node +0x78 cleared before, put back right after). */
namespace {
uint32_t g_hide_layout = 0, g_hide_node = 0, g_hide_saved = 0; bool g_hide_on = false;
uint32_t g_circle_layout = 0, g_circle_node = 0, g_circle_saved = 0; bool g_circle_on = false;   /* WKC local (hotbar HB3) */
uint32_t find_node(uint32_t layout, uint32_t key_want) {
    const uint32_t lm = layout + 0x24;
    const unsigned subs = r16(lm + 4);
    const uint32_t lbase = r32(r32(lm + 0x0C)), lidx = lbase + r32(lm + 0x10);
    for (unsigned i = 0; i < subs && i < 64 && lbase; i++) {
        const unsigned e = r16(lidx + 2 * i);
        if (!e) continue;
        const uint32_t S = r32(lbase + (e - 1) * 12);
        if (!ok_ptr(S)) continue;
        const uint32_t m = S + 0x0C;
        const unsigned cnt = r16(m + 4);
        const uint32_t base = r32(r32(m + 0x0C)), idx = base + r32(m + 0x10);
        for (unsigned k = 0; k < cnt && k < 6000 && base; k++) {
            const unsigned q = r16(idx + 2 * k);
            if (!q) continue;
            const uint32_t ent = base + (q - 1) * 12;
            if (r32(ent + 4) == key_want && ok_ptr(r32(ent))) return r32(ent);
        }
    }
    return 0;
}
}
extern "C" void wkc2_hotbar_nodes_pre(ppu_context* ctx) {
    g_hide_on = false;
    g_circle_on = false;   /* WKC local (hotbar HB3) */
    if (!g_ctrl) return;
    const uint32_t layout = (uint32_t)ctx->gpr[28];
    /* WKC local (hotbar HB3): the Command Circle (node 63), its own switch */
    if (layout == g_ctrl + 0x110 && pc_hotbar_hide_circle_now()) {
        if (layout != g_circle_layout || !ok_ptr(g_circle_node)) {
            g_circle_layout = layout; g_circle_node = find_node(layout, 63);
            HLOG("command circle group node 63 = 0x%08X (layout 0x%08X): not drawn while a hotbar is the control type\n", g_circle_node, layout);
        }
        if (ok_ptr(g_circle_node)) {
            g_circle_saved = r32(g_circle_node + 0x78);
            vm_write32(g_circle_node + 0x78, g_circle_saved & ~1u);
            g_circle_on = true;
        }
    }
    if (!(pc_hotbar_hide_mode() & 4)) return;
    if (layout != g_ctrl + 0x110 || !pc_hotbar_active()) return;
    if (layout != g_hide_layout || !ok_ptr(g_hide_node)) {
        g_hide_layout = layout; g_hide_node = find_node(layout, 35);
        HLOG("command bar group node 35 = 0x%08X (layout 0x%08X)\n", g_hide_node, layout);
    }
    if (!ok_ptr(g_hide_node)) return;
    g_hide_saved = r32(g_hide_node + 0x78);
    vm_write32(g_hide_node + 0x78, g_hide_saved & ~1u);
    g_hide_on = true;
}
extern "C" void wkc2_hotbar_nodes_post(ppu_context*) {
    if (g_circle_on) {   /* WKC local (hotbar HB3): only bit 0 goes back */
        g_circle_on = false;
        vm_write32(g_circle_node + 0x78, (r32(g_circle_node + 0x78) & ~1u) | (g_circle_saved & 1u));
    }
    if (!g_hide_on) return;
    g_hide_on = false;
    vm_write32(g_hide_node + 0x78, (r32(g_hide_node + 0x78) & ~1u) | (g_hide_saved & 1u));   /* only bit 0 goes back */
}
