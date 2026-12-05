"""Field of view + world distance hooks for the BLUS30784 v1.01 generated PPU code (local, idempotent).

Addresses are v1.01 (read from the EBOOT; see wkc_engine docs RUNTIME-CAMERA.md sec 6 and
RUNTIME-LOD-BANDS.md sec 1):
  0x538548  CCamera projection builder: reads the vertical FOV at this+0x114 -> wrapped, the field is
            widened for the call only (gameplay/battle cameras; the host decides) and restored.
  0x2CD994  per-instance distance cull + LOD band selection: copies the instance's render record
            {near, far, e0, e1, e2} to a stack buffer (r11) and compares against that copy -> the copy
            is scaled by the world-distance factor right after it is made.
  0x2D7FC0  band clip window (view distance lo/hi in f5/f6 -> window z): same factor, so a mesh's
            clip slab moves with its band edge.
Implementation: graphics_view.cpp (wkc2_view_*).
"""
import sys
from pathlib import Path

ppu = Path(sys.argv[1])
files = sorted(ppu.glob('ppu_recomp_*.cpp'))


def patch(signature, marker, edit, what):
    for path in files:
        text = path.read_text(encoding='latin-1')
        if signature not in text:
            continue
        if marker not in text:
            text = edit(text)
            assert marker in text, what
            path.write_text(text, encoding='latin-1')
        print(f'View hook ready: {what} ({path.name})')
        return
    raise SystemExit(f'Expected v1.01 function not found: {what}')


def wrap(address, body):
    sig = f'void func_{address}(ppu_context* ctx) {{'
    wrapper = body + f'\nstatic void func_{address}_original(ppu_context* ctx) {{'
    patch(sig, f'func_{address}_original', lambda t: t.replace(sig, wrapper, 1), address)


wrap('00538548', '''extern "C" int wkc2_view_projection_begin(uint32_t camera, uint32_t* saved);
extern "C" void wkc2_view_projection_end(uint32_t camera, uint32_t saved);
static void func_00538548_original(ppu_context*);
void func_00538548(ppu_context* ctx) {
    const uint32_t camera=(uint32_t)ctx->gpr[3]; uint32_t saved=0;
    const int widened=wkc2_view_projection_begin(camera,&saved);
    func_00538548_original(ctx);
    if(widened) wkc2_view_projection_end(camera,saved);
}''')

wrap('002D7FC0', '''extern "C" void wkc2_view_band_window(double* lo, double* hi, uint32_t caller);
static void func_002D7FC0_original(ppu_context*);
void func_002D7FC0(ppu_context* ctx) {
    wkc2_view_band_window(&ctx->fpr[5],&ctx->fpr[6],(uint32_t)ctx->lr);
    func_002D7FC0_original(ctx);
}''')

# 0x21FF98 = the NPC manager step (StepNPCManager -> fn_21ff98(mgr, dt)): NPC distance (graphics_view.cpp).
wrap('0021FF98', '''extern "C" void wkc2_npc_step(uint32_t manager);
static void func_0021FF98_original(ppu_context*);
void func_0021FF98(ppu_context* ctx) {
    const uint32_t manager=(uint32_t)ctx->gpr[3];
    wkc2_npc_step(manager);
    func_0021FF98_original(ctx);
}''')

# The record copy inside 0x2CD994: four words, then word +0x10 -- the last store before the
# main/shadow branch. Only inside that function's body.
sig = 'void func_002CD994(ppu_context* ctx) {'
store = '        vm_write32(ctx->gpr[11] + 0x10, ctx->gpr[0]);\n'
decl = 'extern "C" void wkc2_view_scale_record(ppu_context* ctx);\n'


def record_edit(text):
    start = text.index(sig)
    end = text.index('\nvoid func_', start + len(sig))
    body = text[start:end]
    assert body.count(store) == 1, 'record copy store not unique in func_002CD994'
    body = body.replace(store, store + '        wkc2_view_scale_record(ctx);\n', 1)
    return text[:start] + decl + body + text[end:]


patch(sig, 'wkc2_view_scale_record(ctx);', record_edit, '002CD994 record scale')

# 0x1AF270 = the character part walk that builds a model's draw list, for every pass (wkc_engine
# RUNTIME-MESH-DRAWSTATE.md 4.2). Characters have two ways into reduced drawing: the detail level in
# model+0x2C0 bits 38-41 (from the camera distance, 0x1AAFA0 via 0x1B0228, or copied from another
# model at 0x1B5C60) and the alternate-part mask model+0x2E8 (0x47E, set by the camera check
# 0x160C4C when the camera is close behind and above). In this port a character drawn either way
# loses parts -- cloak and hair vanish, the torso turns flat grey or disappears -- and in Balandor's
# streets a walking character is in that state most of the time: the "clothes vanish in town" bug.
# Measured 2026-11-23: zeroing the level at 0x1AAFA0, or the mask after 0x160C4C, or both only for the
# duration of this walk, all leave parts missing; zeroing both here before each walk (and leaving them
# zero until the game recomputes them) keeps every character whole. graphics_view.cpp:
# wkc2_character_full_detail.
wrap('001AF270', '''extern "C" void wkc2_character_full_detail(uint32_t model);
static void func_001AF270_original(ppu_context*);
void func_001AF270(ppu_context* ctx) {
    wkc2_character_full_detail((uint32_t)ctx->gpr[3]);
    func_001AF270_original(ctx);
}''')

# 0xB7863C = meRenderEngine screenshot surface copy (Crystal Camera photos): read the GPU surface back
# into RSX local memory first, or the memcpy copies black (graphics_readback.cpp wkc2_screenshot_readback).
wrap('00B7863C', '''extern "C" void wkc2_screenshot_readback(uint32_t source, uint32_t width, uint32_t height);
static void func_00B7863C_original(ppu_context*);
void func_00B7863C(ppu_context* ctx) {
    const uint32_t s=(uint32_t)ctx->gpr[3];
    if(s) { const uint32_t i=vm_read32(s+0x1C); if(i<4) wkc2_screenshot_readback(vm_read32(s+i*4),vm_read32(s+0x14),vm_read32(s+0x18)); }
    func_00B7863C_original(ctx);
}''')
