"""PC controls hooks (hotbar P1) for the BLUS30784 v1.01 generated PPU code (local, idempotent).

WKC local (hotbar P1). Addresses are v1.01 (read from the lifted code; wkc_engine docs RUNTIME-UI.md
sec 9, RUNTIME-CAMERA.md sec 4):
  0x016A3C  StepInputMan: the step zeroes inputMgr+0x28 (the synthetic button mask it ORs into pad 0 at
            loc_00017454) -> right after that store the host ORs in this step's one-frame presses
            and reads the active input-context slot (menus own the pad in slot 2).
  0x53A5AC  CChaseCamera step: after its right-stick query fn_166F8(profile, 0xDA8, ..., sp+0xF0)
            (return address 0x53A678) -> mouse look added in the stick's curve space, wheel zoom.
  0x532494  CBattleCamera input read: after its fn_166F8 query (return address 0x532528) -> mouse
            look as a stick deflection.
Implementation: pc_input_hooks.cpp (wkc2_input_*).
"""
import sys
from pathlib import Path

ppu = Path(sys.argv[1])
files = sorted(ppu.glob('ppu_recomp_*.cpp'))


def insert_after(address, anchor, call, what):
    sig = f'void func_{address}(ppu_context* ctx) {{'
    decl = f'extern "C" void {call}(ppu_context* ctx);\n'
    marker = f'        {call}(ctx);\n'
    for path in files:
        text = path.read_text(encoding='latin-1')
        if sig not in text:
            continue
        start = text.index(sig)
        end = text.index('\nvoid func_', start + len(sig))
        body = text[start:end]
        if marker not in body:
            assert body.count(anchor) == 1, f'{what}: anchor not unique in func_{address}'
            body = body.replace(anchor, anchor + marker, 1)
            text = text[:start] + decl + body + text[end:]
            path.write_text(text, encoding='latin-1')
        print(f'Input hook ready: {what} ({path.name})')
        return
    raise SystemExit(f'Expected v1.01 function not found: {what}')


insert_after('00016A3C', '        vm_write32(ctx->gpr[20] + 0x28, ctx->gpr[8]);\n',
             'wkc2_input_step', '00016A3C StepInputMan synthetic mask')
insert_after('0053A5AC', '        ctx->lr = 0x0053A678; func_000166F8(ctx); DRAIN_TRAMPOLINE(ctx);\n',
             'wkc2_input_chase_camera', '0053A5AC CChaseCamera stick read')
insert_after('00532494', '        ctx->lr = 0x00532528; func_000166F8(ctx); DRAIN_TRAMPOLINE(ctx);\n',
             'wkc2_input_battle_camera', '00532494 CBattleCamera stick read')

# WKC local (hotbar P3): mouse clicks on the game's menu rows and on targets (src/mouse_hooks.cpp).
#   0x045CC0  the shared list-cursor step (CLiaLayout::Step pass 1 -> widget vf15 = cursor block P ->
#             func_00045320(layout, dt, P, ev)): enter (r3 layout, r5 channel), pre (r5 P, r6 ev), post.
#   0x4C688C  PreDrawTargetManager, after the target points are refreshed (call returning to 0x4C69BC):
#             r29 = target manager, r1+0x70 = View x Projection.
insert_after('00045CC0', '        ctx->gpr[30] = ctx->gpr[3] | ctx->gpr[3];\n',
             'wkc2_menu_cursor_enter', '00045CC0 list cursor step: enter')
insert_after('00045CC0', '        ctx->gpr[5] = ppc_rldicl(ctx->gpr[0], 0, 32);\n',
             'wkc2_menu_cursor_pre', '00045CC0 list cursor step: before func_00045320')
insert_after('00045CC0', '        ctx->lr = 0x00045D48; func_00045320(ctx); DRAIN_TRAMPOLINE(ctx);\n',
             'wkc2_menu_cursor_post', '00045CC0 list cursor step: after func_00045320')
insert_after('004C688C', '        ctx->lr = 0x004C69BC; func_00311738(ctx); DRAIN_TRAMPOLINE(ctx);\n        /* nop */;\n',
             'wkc2_mouse_targets', '004C688C PreDrawTargetManager: points refreshed')

# WKC local (hotbar P4): the hotbar engine (src/hotbar_hooks.cpp).
#   0x68E6E4  StepBattleMenu, after FUN_000C0690: r30 = the battle menu controller -> state reader (gauge, AC, MP,
#             palette, the game's own per-slot predicates), staging safety.
#   0x69DCC8  CMenu_WKB_Slot input handler (vf19): entry (r3 widget, r7 input event) -> executor (cursor + OK for one
#             call; staging write); its single return -> answer + staging restore.
#   0x45F74   layout draw: after the channel widget's vf20 (skip flag at r1+0x70) -> skip the original command bar.
#   0x43934   vf22 pass over the channels -> skip the original command bar (hide mode bit 2).


def insert_before(address, anchor, code, what, decl):
    sig = f'void func_{address}(ppu_context* ctx) {{'
    for path in files:
        text = path.read_text(encoding='latin-1')
        if sig not in text:
            continue
        start = text.index(sig)
        end = text.index('\nvoid func_', start + len(sig))
        body = text[start:end]
        if code not in body:
            assert body.count(anchor) == 1, f'{what}: anchor not unique in func_{address}'
            body = body.replace(anchor, code + anchor, 1)
            text = text[:start] + decl + body + text[end:]
            path.write_text(text, encoding='latin-1')
        print(f'Input hook ready: {what} ({path.name})')
        return
    raise SystemExit(f'Expected v1.01 function not found: {what}')


insert_after('0068E6E4', '        ctx->lr = 0x0068E750; func_000C0690(ctx); DRAIN_TRAMPOLINE(ctx);\n',
             'wkc2_hotbar_battle_step', '0068E6E4 StepBattleMenu: hotbar state reader')
insert_after('0069DCC8', '        ctx->gpr[30] = ctx->gpr[7] | ctx->gpr[7];\n',
             'wkc2_hotbar_slot_pre', '0069DCC8 command bar input: hotbar executor')
insert_before('0069DCC8', '        ctx->gpr[1] = ctx->gpr[1] + (int64_t)(0x110);\n        return;\n',
              '        wkc2_hotbar_slot_post(ctx);\n', '0069DCC8 command bar input: answer / staging restore',
              'extern "C" void wkc2_hotbar_slot_post(ppu_context* ctx);\n')
insert_after('00045F74', '        ps3_indirect_call(ctx); DRAIN_TRAMPOLINE(ctx);\n        ctx->gpr[2] = vm_read64(ctx->gpr[1] + 0x28);\n',
             'wkc2_hotbar_draw20', '00045F74 layout draw: hide the original command bar')
insert_before('00043934', '        ctx->gpr[9] = vm_read32(ctx->gpr[9] + 0x0);\n        ctx->gpr[11] = vm_read32(ctx->gpr[9] + 0x58);\n',
              '        if (wkc2_hotbar_skip_draw22(ctx)) goto loc_000439BC;\n', '00043934 vf22 pass: hide the original command bar',
              'extern "C" int wkc2_hotbar_skip_draw22(ppu_context* ctx);\n')
#   0x45F74   around the layout's node draw func_0005E0E4: the command bar group node 35 drawn as not shown (mode 4).
insert_after('00045F74', '        ctx->gpr[4] = ctx->gpr[28] | ctx->gpr[28];\n        ctx->lr = 0x0004608C; func_0005E0E4(ctx); DRAIN_TRAMPOLINE(ctx);\n',
             'wkc2_hotbar_nodes_post', '00045F74 layout draw: command bar nodes back after the node draw')
insert_before('00045F74', '        ctx->gpr[4] = ctx->gpr[28] | ctx->gpr[28];\n        ctx->lr = 0x0004608C; func_0005E0E4(ctx); DRAIN_TRAMPOLINE(ctx);\n',
              '        wkc2_hotbar_nodes_pre(ctx);\n', '00045F74 layout draw: command bar nodes hidden for the node draw',
              'extern "C" void wkc2_hotbar_nodes_pre(ppu_context* ctx);\n')

# WKC local (hotbar P6): the HUD editor (src/hud_hooks.cpp).
#   0x9BA15C  RunFrame: around the ONE indirect call of a frame binding (r31 = the binding record, u16 id at +0) ->
#             the element scope of that binding (minimap, quest info, target window, message window, battle bar, menus ...).
#   wrapped functions (renamed func_X__p6; a wrapper with the old name pushes the scope, calls it, drains its tail calls,
#   pops): 0x7FBD8C chat window, 0x8069E8 Live Log, 0x8D3A4C quest info, 0x8A76F8 target-menu overheads (identity),
#   0x8A689C a name above a character, 0x8A2FB0 the cursor over the target, 0x8A4E1C the party list, 0x68FFB8 one damage
#   popup, 0x518354 the area caption, 0x5204C one layout node (battle14 groups), and the 2D flush 0xD19D4 (transform).
insert_before('009BA15C', '        ps3_indirect_call(ctx); DRAIN_TRAMPOLINE(ctx);\n        ctx->gpr[2] = vm_read64(ctx->gpr[1] + 0x28);\n'
              '        ctx->gpr[0] = vm_read16(ctx->gpr[31] + 0x0);\n',
              '        wkc2_hud_bind_enter(ctx);\n', '009BA15C RunFrame: binding scope enter',
              'extern "C" void wkc2_hud_bind_enter(ppu_context* ctx);\n')
insert_after('009BA15C', '        ps3_indirect_call(ctx); DRAIN_TRAMPOLINE(ctx);\n        ctx->gpr[2] = vm_read64(ctx->gpr[1] + 0x28);\n'
             '        ctx->gpr[0] = vm_read16(ctx->gpr[31] + 0x0);\n',
             'wkc2_hud_bind_leave', '009BA15C RunFrame: binding scope leave')


def wrap_function(address, enter, leave, decl, what):
    sig = f'void func_{address}(ppu_context* ctx) {{'
    orig = f'void func_{address}__p6(ppu_context* ctx) {{'
    for path in files:
        text = path.read_text(encoding='latin-1')
        if sig not in text:
            continue
        if orig not in text:
            assert text.count(sig) == 1, f'{what}: more than one definition'
            wrapper = (f'static void func_{address}__p6(ppu_context* ctx);\n' + decl +
                       f'void func_{address}(ppu_context* ctx) {{   /* WKC local (hotbar P6) */\n'
                       f'        {enter}\n'
                       f'        func_{address}__p6(ctx); DRAIN_TRAMPOLINE(ctx);\n'
                       f'        {leave}\n'
                       f'}}\n')
            text = text.replace(sig, wrapper + orig, 1)
            path.write_text(text, encoding='latin-1')
        print(f'Input hook ready: {what} ({path.name})')
        return
    raise SystemExit(f'Expected v1.01 function not found: {what}')


FN_DECL = 'extern "C" int wkc2_hud_fn_enter(ppu_context* ctx, int id);\nextern "C" void wkc2_hud_fn_leave(ppu_context* ctx, int id, int tok);\n'
for addr, fid, what in [('007FBD8C', 1, 'chat window'), ('008069E8', 2, 'Live Log'), ('008D3A4C', 3, 'quest info'),
                        ('008A76F8', 4, 'target-menu overheads'), ('008A689C', 5, 'name above a character'),
                        ('008A2FB0', 6, 'cursor over the target'), ('008A4E1C', 7, 'party list'), ('0068FFB8', 8, 'damage popup'),
                        ('00518354', 9, 'area caption'), ('0005204C', 10, 'layout node (battle14 groups)')]:
    wrap_function(addr, f'const int _hud = wkc2_hud_fn_enter(ctx, {fid});', f'wkc2_hud_fn_leave(ctx, {fid}, _hud);', FN_DECL,
                  f'{addr} HUD scope: {what}')
wrap_function('000D19D4', 'const int _hud = wkc2_hud_flush_enter(ctx);', 'wkc2_hud_flush_leave(ctx, _hud);',
              'extern "C" int wkc2_hud_flush_enter(ppu_context* ctx);\nextern "C" void wkc2_hud_flush_leave(ppu_context* ctx, int tok);\n',
              '000D19D4 2D flush: HUD transform')

# WKC local (hotbar P6): DrawEasyMenu's popup sub-menu (0x8B78E0 called at 0x8AD39C from the easy menu draw 0x8AD318) is not
# part of the party status: an identity scope around that call.
insert_before('008AD318', '        ctx->lr = 0x008AD39C; func_008B78E0(ctx); DRAIN_TRAMPOLINE(ctx);\n',
              '        wkc2_hud_popup_enter(ctx);\n', '008AD318 easy menu: popup sub-menu scope enter',
              'extern "C" void wkc2_hud_popup_enter(ppu_context* ctx);\n')
insert_after('008AD318', '        ctx->lr = 0x008AD39C; func_008B78E0(ctx); DRAIN_TRAMPOLINE(ctx);\n',
             'wkc2_hud_popup_leave', '008AD318 easy menu: popup sub-menu scope leave')
