/* WKC local (hotbar P1): guest hooks for the PC controls (libs/input/pc_input.c holds the state).
 * Installed into the v1.01 lifted code by tools/apply_v101_input_hooks.py.
 *
 *  0x016A3C StepInputMan (func_00016A3C), right after the step zeroes inputMgr+0x28: OR in this
 *           step's synthetic mask (one frame; the game's own demo/tutorial injection field, read
 *           at loc_00017454 into pad 0's DOWN mask, so it goes through the normal edge detection).
 *           Also reads pad record 0's active input-context slot (rec+0x4C; 2 = a menu owns the pad).
 *  0x53A5AC CChaseCamera step (func_0053A5AC, called per 1/30 s sub-step by Update 0x53B760),
 *           right after its stick query fn_166F8(profile, 0xDA8, ..., sp+0xF0) returns: sp+0xF8 /
 *           sp+0xFC = right stick x / y before the game's quartic, r28 = the camera, f24 = this
 *           sub-step's dt, r3 = the query's button mask (0x200 = the zoom modifier). The mouse
 *           turn is added in the curve's own space, so yaw/pitch change by exactly the wanted
 *           radians (yaw += dt * -c * sign * +0x150, pitch likewise with +0x154; pitch clamp and
 *           the Camera Control invert options stay the game's). The wheel writes the distance
 *           +0x124 inside the camera's own clamp [+0x15C, +0x160].
 *  0x532494 CBattleCamera input read, after its fn_166F8 query (sp+0x98 / sp+0x9C = right stick):
 *           the mouse is added as a stick deflection through the inverse quartic, clamped to the
 *           stick range (the battle camera's own response is not decoded). */
#include "ppu_recomp.h"
#include "pc_input.h"
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {
float rf(uint32_t a) { const uint32_t v = vm_read32(a); float f; std::memcpy(&f, &v, 4); return f; }
void wf(uint32_t a, float f) { uint32_t v; std::memcpy(&v, &f, 4); vm_write32(a, v); }
struct LookStats { double t0 = 0; float cmd_x = 0, cmd_y = 0, yaw0 = 0, pitch0 = 0; unsigned steps = 0, active = 0; };
LookStats chase, battle;
unsigned step_count = 0;
}

extern "C" void wkc2_hotbar_frame(ppu_context* ctx);   /* WKC local (hotbar P4) */
extern "C" void wkc2_hud_frame(ppu_context* ctx, int slot);   /* WKC local (hotbar P6): hud_hooks.cpp */
extern "C" void wkc2_input_step(ppu_context* ctx) {
    const uint32_t mgr = (uint32_t)ctx->gpr[20];
    static uint32_t said_mgr = 0;
    static int last_slot = -2;
    const uint32_t records = vm_read32(mgr + 0x20);
    const unsigned pads = vm_read8(mgr + 0x0E);
    int slot = -1;
    uint32_t record = 0;
    if (records && pads) {
        unsigned pick = 0;
        for (unsigned i = 0; i < pads && i < 8; i++)
            if (vm_read32(records + i * 0x378) == 1) { pick = i; break; }   /* pad id 1 = the player's pad */
        record = records + pick * 0x378;
        slot = vm_read8(record + 0x4C);
    }
    ++step_count;
    static uint32_t injected = 0;
    if (pc_input_log()) {
        pc_input_count(0);
        if (injected && record)   /* what the previous step made of the synthetic press (state block rec+0x54) */
            std::printf("[pc-input] synthetic 0x%04X landed: DOWN 0x%08X TRIGGER 0x%08X (step %u)\n", injected,
                        vm_read32(record + 0x54 + 0x0C), vm_read32(record + 0x54 + 0x10), step_count), std::fflush(stdout);
    }
    if (pc_input_log() && slot != last_slot)
        std::printf("[pc-input] input context slot %d (step %u)\n", slot, step_count), std::fflush(stdout);
    last_slot = slot;
    /* Input context slots (fn_1561C pushes, EBOOT_SOURCE): 0 field + battle, 1 main menu (and the Logic
     * Stone menu, seen), 2 easy menus (target commands, item lists, seen), 3 chat (0x7FC200), 4 world map
     * (0x810594), 5 GeoNet (0x6B420C), 6 a battle script state (0x3461C0). 1..5 = a menu owns the pad. */
    pc_input_set_menu(slot >= 1 && slot <= 5);
    const uint32_t m = pc_input_synthetic_take();
    if (m) vm_write32(mgr + 0x28, vm_read32(mgr + 0x28) | m);
    injected = m;
    wkc2_hotbar_frame(ctx);   /* WKC local (hotbar P4): hotbar engine, every frame (hotbar_hooks.cpp) */
    wkc2_hud_frame(ctx, slot);   /* WKC local (hotbar P6): HUD layout -- measured boxes, layout copy, options, state file */
    if (pc_input_log() && said_mgr != mgr) {
        said_mgr = mgr;
        std::printf("[pc-input] StepInputMan: input manager 0x%08X, pads %u, records 0x%08X, synthetic mask +0x28 = 0x%08X\n",
                    mgr, pads, records, vm_read32(mgr + 0x28));
        std::fflush(stdout);
    }
}

static void report(LookStats& s, const char* name, uint32_t cam, bool exact) {
    /* PC_INPUT_LOG: once per second while the mouse turns the camera, the wanted turn against what
     * the camera's own yaw/pitch did (+0x128 / +0x12C; chase camera only). */
    const double now = (double)step_count;
    if (s.t0 == 0) { s.t0 = now; s.yaw0 = exact ? rf(cam + 0x128) : 0; s.pitch0 = exact ? rf(cam + 0x12C) : 0; }
    if (now - s.t0 < 30) return;
    if (s.active) {
        if (exact)
            std::printf("[pc-input] %s look: wanted x %.4f y %.4f rad over %u steps; camera yaw %+.4f pitch %+.4f rad\n", name,
                        s.cmd_x, s.cmd_y, s.active, rf(cam + 0x128) - s.yaw0, rf(cam + 0x12C) - s.pitch0);
        else
            std::printf("[pc-input] %s look: wanted x %.4f y %.4f rad over %u reads\n", name, s.cmd_x, s.cmd_y, s.active);
        std::fflush(stdout);
    }
    s = LookStats{};
}

extern "C" void wkc2_input_chase_camera(ppu_context* ctx) {
    const uint32_t cam = (uint32_t)ctx->gpr[28], sp = (uint32_t)ctx->gpr[1], mask = (uint32_t)ctx->gpr[3];
    const double dt = ctx->fpr[24];
    static uint32_t last_mask = 0;
    if (pc_input_log() && ((mask ^ last_mask) & 0x200))
        std::printf("[pc-input] chase camera zoom modifier 0x200 %s (query mask 0x%08X)\n", (mask & 0x200) ? "held" : "released", mask),
            std::fflush(stdout);
    last_mask = mask;
    if (pc_input_log()) pc_input_count(1);
    const int notches = pc_input_wheel_take();
    if (notches && vm_read32(cam + 0x190) != 3) {
        const float lo = rf(cam + 0x15C), hi = rf(cam + 0x160), before = rf(cam + 0x124);
        if (hi > lo) {
            float r = before - (float)notches * (hi - lo) / 6.0f;   /* six notches cover the zoom range */
            if (r < lo) r = lo;
            if (r > hi) r = hi;
            wf(cam + 0x124, r);
            if (pc_input_log()) std::printf("[pc-input] wheel %+d: camera distance %.2f -> %.2f (range %.0f..%.0f)\n", notches, before, r, lo, hi),
                std::fflush(stdout);
        }
    }
    static unsigned first = 0;
    if (pc_input_log() && first < 3)
        first++, std::printf("[pc-input] chase camera step: camera 0x%08X dt %.4f mask 0x%08X yaw rate %.4f\n", cam, dt, mask, rf(cam + 0x150)),
            std::fflush(stdout);
    if ((mask & 0x200) || !(dt > 1e-4)) { pc_input_camera_take(0, nullptr, nullptr); return; }   /* seen; look waits */
    float x = 0, y = 0;
    const int any = pc_input_camera_take(0, &x, &y);
    if (pc_input_log()) report(chase, "chase", cam, true);
    if (!any) return;
    const float yaw_rate = rf(cam + 0x150), pitch_rate = rf(cam + 0x154);
    if (!(yaw_rate > 0) || !(pitch_rate > 0)) return;
    const float rx = rf(sp + 0xF8), ry = rf(sp + 0xFC);
    wf(sp + 0xF8, pci_curve_inverse(pci_curve(rx) + x / (float)(dt * yaw_rate)));
    wf(sp + 0xFC, pci_curve_inverse(pci_curve(ry) + y / (float)(dt * pitch_rate)));
    static unsigned said = 0;
    if (pc_input_log() && said < 12) {
        said++;
        std::printf("[pc-input] chase take: dt %.4f x %.5f y %.5f rad, rates %.3f/%.3f, stick %.3f,%.3f -> %.3f,%.3f, yaw %.4f pitch %.4f\n",
                    dt, x, y, yaw_rate, pitch_rate, rx, ry, rf(sp + 0xF8), rf(sp + 0xFC), rf(cam + 0x128), rf(cam + 0x12C));
        std::fflush(stdout);
    }
    chase.cmd_x += x; chase.cmd_y += y; chase.active++;
}

extern "C" void wkc2_input_battle_camera(ppu_context* ctx) {
    const uint32_t sp = (uint32_t)ctx->gpr[1], out = (uint32_t)ctx->gpr[31];
    const float dt = rf(out + 0x0);   /* the read stores its dt argument at out+0 first */
    if (pc_input_log()) pc_input_count(2);
    if (!(dt > 1e-4f) || dt > 1.0f) { pc_input_camera_take(1, nullptr, nullptr); return; }
    float x = 0, y = 0;
    const int any = pc_input_camera_take(1, &x, &y);
    if (pc_input_log()) report(battle, "battle", 0, false);
    if (!any) return;
    auto add = [&](uint32_t a, float rad, float rate) {
        float v = pci_curve_inverse(pci_curve(rf(a)) + rad / (dt * rate));
        if (v > 1.0f) v = 1.0f;
        if (v < -1.0f) v = -1.0f;
        wf(a, v);
    };
    add(sp + 0x98, x, 2.18166f);   /* rates assumed equal to the chase camera's 125 / 80 deg/s */
    add(sp + 0x9C, y, 1.39626f);
    battle.cmd_x += x; battle.cmd_y += y; battle.active++;
}
