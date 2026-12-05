/* Production menu hooks with synthetic guest objects; no copyrighted data. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "ppu_recomp.h"
#include "graphics_settings.h"
#include "pc_input.h"   // WKC local (hotbar P2): the Key Bind & Controls / HUD entries
#include "dlc_extras.h"  // WKC local (dlc extras): the DLC & Extras entry
#include <cassert>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <iostream>
extern "C" uint8_t* vm_base;
uint8_t* vm_base=nullptr;
extern "C" void wkc2_graphics_menu_rows(ppu_context*,uint32_t);
extern "C" void wkc2_graphics_menu_labels(ppu_context*,uint32_t,uint32_t);
extern "C" int wkc2_graphics_menu_finish(ppu_context*);
extern "C" void wkc2_graphics_panel_begin(uint32_t);
extern "C" void wkc2_graphics_panel_end(uint32_t);
extern "C" void wkc2_graphics_panel_selection(uint32_t);
extern "C" int wkc2_graphics_panel_owns(uint32_t);
extern "C" void wkc2_graphics_panel_labels(ppu_context*,uint32_t,uint32_t);
extern "C" int wkc2_graphics_panel_input(ppu_context*);
extern "C" uint16_t vm_read16(uint64_t a) { assert(a+2<=0x100000);return uint16_t(vm_base[a]<<8|vm_base[a+1]); }
extern "C" uint32_t vm_read32(uint64_t a) { return uint32_t(vm_read16(a))<<16|vm_read16(a+2); }
extern "C" void vm_write16(uint64_t a,uint16_t v) { assert(a+2<=0x100000);vm_base[a]=uint8_t(v>>8);vm_base[a+1]=uint8_t(v); }
extern "C" void vm_write32(uint64_t a,uint32_t v) { vm_write16(a,uint16_t(v>>16));vm_write16(a+2,uint16_t(v)); }
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*)=nullptr;
extern "C" int64_t sys_memory_allocate(ppu_context* c) { vm_write32(uint32_t(c->gpr[5]),0x50000); return 0; }
void func_00048E54(ppu_context* c) {
    c->gpr[3]=c->gpr[4]==0xd1?100:c->gpr[4]==0x236?200:c->gpr[4]==0x238?300:400;
}
static void widget_tail(void* raw) { auto* c=static_cast<ppu_context*>(raw);c->gpr[3]=0x70000+uint32_t(c->gpr[5])*32; }
void func_0004EB10(ppu_context*) { g_trampoline_fn=widget_tail; }
static void outer_tail(void*) { assert(false && "Outer tail call must stay on its own context"); }
int main() {
    auto memory=std::make_unique<uint8_t[]>(0x100000);vm_base=memory.get();
    ppu_context ctx{};ctx.gpr[1]=0x90000;
    const uint32_t obj=0x10000,panel=0x18000,render=0x30000,input=0x40000;
    const auto path=std::filesystem::temp_directory_path()/"wkc2-menu-test.ini";
    std::filesystem::remove(path);std::filesystem::remove(path.parent_path()/"hd-settings.ini");
    wkc::graphics_initialize(path);
    // WKC local (hotbar P2): the Key Bind & Controls panel saves controls.ini through pc_input.
    const auto controls=path.parent_path()/"wkc2-menu-test-controls.ini";
    std::filesystem::remove(controls);
    assert(!pc_input_initialize(controls.string().c_str()) && std::filesystem::exists(controls)); // defaults written
    vm_write32(render+0x194,1);vm_write32(obj+0x1cc,3);vm_write32(obj+0x1d0,4);
    vm_write32(obj+0x208,0x123);vm_write32(obj+0x208+12,0x456);vm_write32(obj+0x208+16,0x789);
    wkc2_graphics_menu_rows(&ctx,obj);
    const auto row=obj+0x208+4*24;
    // WKC local (hotbar P2): Graphics Settings, then Key Bind & Controls, then HUD -- each with the real panel action.
    assert(vm_read32(obj+0x1d0)==8 && vm_read32(row+4)==0x574b4700);   // WKC local (dlc extras): 7 -> 8
    assert(vm_read32(row+24+4)==0x574b4701 && vm_read32(row+48+4)==0x574b4702);
    assert(vm_read32(row+72+4)==0x574b4703);   // WKC local (dlc extras): DLC & Extras in the eighth slot
    for (unsigned k=0;k<4;k++) assert(vm_read32(row+k*24+12)==0x456 && vm_read32(row+k*24+16)==0x789); // Real panel action retained.
    g_trampoline_fn=outer_tail;wkc2_graphics_menu_labels(&ctx,obj,render);
    assert(g_trampoline_fn==outer_tail);g_trampoline_fn=nullptr;
    auto label=[&](unsigned widget){return reinterpret_cast<char*>(vm_base+vm_read32(0x70000+widget*32+8));};
    assert(std::strcmp(label(104),"Graphics Settings")==0);
    assert(std::strcmp(label(105),"Key Bind & Controls")==0 && std::strcmp(label(106),"HUD")==0);   // WKC local (hotbar P2)
    assert(std::strcmp(label(107),"DLC & Extras")==0);   // WKC local (dlc extras)
    vm_write16(obj+0x102,7);wkc2_graphics_menu_labels(&ctx,obj,render);
    assert(std::strstr(label(0x7e),"update 1.01 items"));
    vm_write16(obj+0x102,5);wkc2_graphics_menu_labels(&ctx,obj,render);
    assert(std::strcmp(label(0x7e),"Change key bindings and how you control the game.")==0);
    vm_write16(obj+0x102,6);wkc2_graphics_menu_labels(&ctx,obj,render);
    assert(std::strstr(label(0x7e),"HUD layout"));
    vm_write16(obj+0x102,4);wkc2_graphics_menu_labels(&ctx,obj,render);
    assert(std::strcmp(label(0x7e),"Change graphics settings for this PC.")==0);
    auto dispatch=[&](int selected) {
        ctx.gpr[3]=obj;vm_write16(obj+0x200,uint16_t(selected));
        assert(wkc2_graphics_menu_finish(&ctx)==0); // Native dispatcher always opens the actual panel.
        wkc2_graphics_panel_begin(panel);
    };
    dispatch(0);assert(!wkc2_graphics_panel_owns(panel)); // Original Game Settings unaffected.
    dispatch(4);assert(wkc2_graphics_panel_owns(panel));
    wkc2_graphics_panel_selection(panel);assert(vm_read16(panel+0x66)==12);
    wkc2_graphics_panel_labels(&ctx,panel,render);
    assert(std::strcmp(label(200),"Page")==0 && std::strcmp(label(300),"Display")==0);
    assert(std::strcmp(label(201),"Preset")==0 && std::strcmp(label(301),"Custom")==0); // defaults: aniso 16x, 720p
    assert(std::strcmp(label(202),"Graphics API")==0 && std::strcmp(label(302),"Vulkan")==0);
    assert(std::strcmp(label(0x90),"Graphics Settings")==0);
    assert(std::strcmp(label(211),"Back")==0 && std::strcmp(label(311),"")==0);
    auto press=[&](unsigned selected,uint32_t buttons,uint32_t directions) {
        vm_write16(panel+0x32,uint16_t(selected));vm_write32(input+4,buttons);vm_write32(input+0xc,directions);
        ctx.gpr[3]=panel;ctx.gpr[5]=render;ctx.gpr[7]=input;
        return wkc2_graphics_panel_input(&ctx);
    };
    auto relabel=[&]{ wkc2_graphics_panel_labels(&ctx,panel,render); };
    // Presets: Right from Custom -> Original -> Balanced; Left from Original wraps to Ultra.
    assert(press(1,0,0x8000)==1);relabel();assert(std::strcmp(label(301),"Original")==0);
    { const auto s=wkc::graphics_snapshot();assert(s.internal_resolution==0 && s.anisotropy==0 && s.anti_aliasing==0); }
    assert(press(1,2,0)==1);relabel();assert(std::strcmp(label(301),"Balanced")==0);
    { const auto s=wkc::graphics_snapshot();assert(s.internal_resolution==1 && s.anti_aliasing==2 && s.anisotropy==4); }
    assert(press(1,0,0x4000)==1 && press(1,0,0x4000)==1);relabel();assert(std::strcmp(label(301),"Ultra")==0);
    { const auto s=wkc::graphics_snapshot();assert(s.internal_resolution==4 && s.shadow_quality==1); }
    assert(press(1,0,0x4000)==1 && press(1,0,0x4000)==1 && press(1,0,0x4000)==1);relabel();
    assert(std::strcmp(label(301),"Original")==0);
    // Page row: Right/X/Left all switch page.
    assert(press(0,2,0)==1);relabel();assert(std::strcmp(label(300),"Image Quality")==0);
    assert(std::strcmp(label(202),"Anti-Aliasing")==0 && std::strcmp(label(203),"Multisampling")==0 && std::strcmp(label(206),"HD Textures")==0);
    assert(std::strcmp(label(207),"")==0 && std::strcmp(label(210),"Reset to Defaults")==0 && std::strcmp(label(211),"Back")==0);
    assert(press(2,2,0)==1 && wkc::graphics_snapshot().anti_aliasing==1); // X advances.
    assert(press(2,0,0x4000)==1 && wkc::graphics_snapshot().anti_aliasing==0); // Left reverses.
    assert(press(2,0,0x8000)==1 && wkc::graphics_snapshot().anti_aliasing==1);
    relabel();assert(std::strcmp(label(302),"FXAA")==0);
    assert(press(3,2,0)==1 && wkc::graphics_snapshot().multisampling==1 && wkc::graphics_active_multisampling()==0);
    assert(press(3,2,0)==1 && wkc::graphics_snapshot().multisampling==2);   // Multisampling: restart required.
    relabel();assert(std::strstr(label(303),"4x") && std::strstr(label(303)," *"));
    assert(wkc::graphics_msaa_samples(2)==4 && wkc::graphics_msaa_samples(0)==1 && wkc::graphics_msaa_samples(3)==8);
    assert(press(4,2,0)==1 && wkc::graphics_snapshot().sharpening==1);
    assert(press(5,2,0)==1 && wkc::graphics_snapshot().shadow_quality==1 && wkc::graphics_active_shadow_quality()==0);
    relabel();assert(std::strstr(label(305),"High") && std::strstr(label(305)," *"));
    assert(std::strcmp(label(304),"Low")==0);
    assert(std::strcmp(label(306),"Not installed")==0);   // no hd-settings.ini in the test directory
    { const auto before=wkc::graphics_snapshot();assert(press(6,2,0)==1 && wkc::graphics_snapshot()==before); }
    { const auto before=wkc::graphics_snapshot();assert(press(8,2,0)==1 && wkc::graphics_snapshot()==before); } // blank row
    // Third page: view (live) and the post effects.
    assert(press(0,2,0)==1);relabel();assert(std::strcmp(label(300),"View & Effects")==0);
    assert(std::strcmp(label(201),"Field of View")==0 && std::strcmp(label(202),"World Distance")==0);
    assert(std::strcmp(label(301),"45 (Original)")==0 && std::strcmp(label(302),"Original")==0);
    assert(std::strcmp(label(203),"NPC Distance")==0 && std::strcmp(label(303),"Original")==0);
    assert(std::strcmp(label(204),"Background Blur")==0 && std::strcmp(label(205),"Bloom")==0 && std::strcmp(label(206),"Effects Resolution")==0);
    assert(std::strcmp(label(210),"Reset to Defaults")==0 && std::strcmp(label(211),"Back")==0);
    assert(press(1,2,0)==1 && wkc::graphics_snapshot().field_of_view==1);relabel();assert(std::strcmp(label(301),"50")==0 && !std::strstr(label(301),"*"));
    assert(press(1,0,0x4000)==1 && wkc::graphics_snapshot().field_of_view==0);
    assert(press(2,0,0x4000)==1 && wkc::graphics_snapshot().world_distance==3);relabel();assert(std::strcmp(label(302),"3x")==0 && !std::strstr(label(302),"*"));
    assert(press(2,2,0)==1 && wkc::graphics_snapshot().world_distance==0);
    assert(press(3,2,0)==1 && wkc::graphics_snapshot().npc_distance==1);relabel();assert(std::strcmp(label(303),"1.5x")==0 && !std::strstr(label(303),"*"));
    assert(press(3,0,0x4000)==1 && wkc::graphics_snapshot().npc_distance==0);
    assert(press(4,2,0)==1 && wkc::graphics_snapshot().background_blur==1);relabel();assert(std::strcmp(label(304),"Off")==0);
    assert(press(7,2,0)==1 && wkc::graphics_snapshot().hdr==1);relabel();assert(std::strcmp(label(207),"HDR Output")==0 && std::strcmp(label(307),"On")==0);
    assert(press(6,2,0)==1 && wkc::graphics_snapshot().effects_resolution==1);
    relabel();assert(std::strstr(label(306),"Native") && std::strstr(label(306)," *"));
    assert(press(5,2,0)==1 && wkc::graphics_snapshot().bloom==1);relabel();assert(std::strcmp(label(305),"Reduced")==0);
    assert(press(0,2,0)==1);relabel();assert(std::strcmp(label(300),"Display")==0);   // Right wraps to the first page.
    assert(press(0,0,0x4000)==1);relabel();assert(std::strcmp(label(300),"View & Effects")==0); // Left goes back.
    assert(press(0,0,0x8000)==1);relabel();assert(std::strcmp(label(300),"Display")==0);
    assert(press(5,2,0)==1 && wkc::graphics_snapshot().internal_resolution==1 &&
           wkc::graphics_active_internal_resolution()==0); // Internal resolution: restart required.
    relabel();
    assert(std::strcmp(label(205),"Internal Resolution")==0 && std::strstr(label(305),"1440p") && std::strstr(label(305)," *"));
    assert(press(5,0,0x4000)==1 && wkc::graphics_snapshot().internal_resolution==0);
    assert(press(2,2,0)==1 && wkc::graphics_snapshot().renderer==1 && wkc::graphics_active_renderer()==0);
    relabel();assert(std::strstr(label(302)," *"));
    assert(press(6,2,0)==1 && wkc::graphics_snapshot().vsync==2);relabel();assert(std::strcmp(label(306),"On (Strict)")==0);
    assert(press(8,2,0)==1 && wkc::graphics_snapshot().fps_counter==1);
    assert(press(8,2,0)==1 && wkc::graphics_snapshot().fps_counter==2);relabel();assert(std::strcmp(label(308),"Detailed")==0);
    assert(std::strcmp((relabel(),label(210)),"Reset to Defaults")==0 && std::strcmp(label(309),"0")==0);
    assert(press(9,2,0)==1 && wkc::graphics_snapshot().brightness==5);relabel();assert(std::strcmp(label(309),"+1")==0);
    assert(press(0,0,0x1000)==0 && press(0,0,0x2000)==0); // Up/Down remain native.
    assert(press(0,4,0)==0); // Circle remains native.
    assert(press(11,2,0)==0 && vm_read32(input+4)==4); // Back uses the same exit animation.
    wkc::GraphicsSettings saved;assert(wkc::graphics_load(path,saved) && saved.fps_counter==2 && saved.sharpening==1 && saved.vsync==2);
    assert(press(99,2,0)==1 && wkc::graphics_snapshot()==saved); // No out-of-range dispatch.
    wkc2_graphics_panel_end(panel);assert(!wkc2_graphics_panel_owns(panel));
    dispatch(0);assert(!wkc2_graphics_panel_owns(panel));
    // ---- WKC local (hotbar P2): System > Key Bind & Controls ----
    assert(!pc_input_ui_panel_active());
    dispatch(5);assert(wkc2_graphics_panel_owns(panel) && pc_input_ui_panel_active());
    assert(pc_input_ui_take_request()==PCI_UI_REQ_NONE);              // no overlay (DirectX 12 / this test): nothing opens
    wkc2_graphics_panel_selection(panel);assert(vm_read16(panel+0x66)==12);
    relabel();
    assert(std::strcmp(label(0x90),"Key Bind & Controls")==0);
    assert(std::strcmp(label(200),"Key Bind & Controls window")==0 && std::strcmp(label(300),"Vulkan only")==0);
    assert(std::strcmp(label(201),"Control Type")==0 && std::strcmp(label(301),"Original")==0);
    assert(std::strcmp(label(202),"Key Preset")==0 && std::strcmp(label(302),"Default PC")==0);
    assert(std::strcmp(label(203),"Mouse Look")==0 && std::strcmp(label(303),"Hold Right Mouse")==0);
    assert(std::strcmp(label(204),"Mouse Sensitivity")==0 && std::strcmp(label(304),"5")==0);
    assert(std::strcmp(label(205),"Invert Mouse Y")==0 && std::strcmp(label(305),"Off")==0);
    // WKC local (hotbar P3): the three mouse click rows
    assert(std::strcmp(label(206),"Click Menus")==0 && std::strcmp(label(306),"On")==0);
    assert(std::strcmp(label(207),"Click to Target")==0 && std::strcmp(label(307),"On")==0);
    assert(std::strcmp(label(208),"Double-click to Engage")==0 && std::strcmp(label(308),"Off")==0);
    assert(std::strcmp(label(209),"")==0 && std::strcmp(label(210),"Reset Controls")==0 && std::strcmp(label(211),"Back")==0);
    assert(press(8,0,0x8000)==1);relabel();assert(std::strcmp(label(308),"On")==0);   // WKC local (hotbar P3)
    assert(press(0,2,0)==1 && pc_input_ui_take_request()==PCI_UI_REQ_NONE);   // no overlay: nothing requested
    assert(press(2,0,0x8000)==1);relabel();assert(std::strcmp(label(302),"Classic keys")==0);
    assert(press(3,2,0)==1);relabel();assert(std::strcmp(label(303),"Always (Alt: cursor)")==0);
    assert(press(4,0,0x8000)==1 && press(4,0,0x8000)==1);relabel();assert(std::strcmp(label(304),"7")==0);
    assert(press(5,2,0)==1);relabel();assert(std::strcmp(label(305),"On")==0);
    assert(press(1,2,0)==1);relabel();assert(std::strcmp(label(301),"Cross Hotbar")==0);   // WKC local (hotbar P5): Original -> Cross -> Keyboard
    assert(press(1,2,0)==1);relabel();assert(std::strcmp(label(301),"Keyboard Hotbar")==0);
    assert(press(1,2,0)==1);relabel();assert(std::strcmp(label(301),"Original")==0);
    { std::ifstream f(controls,std::ios::binary);std::string text((std::istreambuf_iterator<char>(f)),{});
      PciConfig c;assert(pci_parse(text.data(),unsigned(text.size()),&c));
      assert(pci_preset_of(&c)==PCI_PRESET_CLASSIC && c.look_mode==PCI_LOOK_ALWAYS && c.sensitivity==7 && c.invert_y==1); }
    { const auto before=wkc::graphics_snapshot();assert(press(9,2,0)==1 && wkc::graphics_snapshot()==before); } // blank row (P3: 9)
    assert(press(10,2,0)==1);relabel();   // Reset Controls
    assert(std::strcmp(label(308),"Off")==0);   // WKC local (hotbar P3): engage back to its default
    assert(std::strcmp(label(302),"Default PC")==0 && std::strcmp(label(303),"Hold Right Mouse")==0 &&
           std::strcmp(label(304),"5")==0 && std::strcmp(label(305),"Off")==0);
    assert(press(0,2,0x8000)==1);relabel();assert(std::strcmp(label(0x90),"Key Bind & Controls")==0);   // no page switching here
    assert(press(11,2,0)==0 && vm_read32(input+4)==4);                // Back: the native exit
    wkc2_graphics_panel_end(panel);assert(!wkc2_graphics_panel_owns(panel) && !pc_input_ui_panel_active());
    pc_input_set_overlay_available(1);                                // Vulkan: the window opens at once ...
    dispatch(5);assert(pc_input_ui_take_request()==PCI_UI_REQ_PANEL && pc_input_ui_panel_active());
    relabel();assert(std::strcmp(label(300),"Press X (or F1)")==0);
    assert(press(0,2,0)==1 && pc_input_ui_take_request()==PCI_UI_REQ_PANEL);   // ... and again with X
    wkc2_graphics_panel_end(panel);assert(!pc_input_ui_panel_active());
    // ---- WKC local (hotbar P2): System > HUD ----
    dispatch(6);assert(wkc2_graphics_panel_owns(panel) && pc_input_ui_take_request()==PCI_UI_REQ_HUD_PANEL && pc_input_ui_panel_active());
    relabel();
    assert(std::strcmp(label(0x90),"HUD")==0 && std::strcmp(label(200),"HUD window")==0 && std::strcmp(label(300),"Press X (or F2)")==0);
    assert(std::strcmp(label(201),"")==0 && std::strcmp(label(210),"")==0 && std::strcmp(label(211),"Back")==0);
    { const auto before=wkc::graphics_snapshot();assert(press(0,2,0)==1 && pc_input_ui_take_request()==PCI_UI_REQ_HUD_PANEL && wkc::graphics_snapshot()==before); }
    wkc2_graphics_panel_end(panel);assert(!pc_input_ui_panel_active());
    pc_input_set_overlay_available(0);
    // ---- WKC local (dlc extras): System > DLC & Extras -- one row per category, Left/Right/X flip, Reset ----
    dispatch(7);assert(wkc2_graphics_panel_owns(panel) && !pc_input_ui_panel_active());
    wkc2_graphics_panel_selection(panel);assert(vm_read16(panel+0x66)==12);
    relabel();
    assert(std::strcmp(label(0x90),"DLC & Extras")==0);
    assert(std::strcmp(label(200),"Cosmetic")==0 && std::strcmp(label(300),"On")==0);
    assert(std::strcmp(label(201),"Job Tickets")==0 && std::strcmp(label(202),"Artifact Plans")==0);
    assert(std::strcmp(label(203),"GeoRama Parts")==0 && std::strcmp(label(303),"Not installed")==0);   // no layer beside the test
    assert(std::strcmp(label(208),"Boost Tickets")==0 && std::strcmp(label(308),"On")==0);              // boosts on
    assert(std::strcmp(label(209),"Untranslated Voucher")==0 && std::strcmp(label(309),"Off")==0);
    assert(std::strcmp(label(210),"Reset to Defaults")==0 && std::strcmp(label(211),"Back")==0);
    assert(std::strstr(label(0x7e),"Knight Tickets"));   // footer of row 0 (selection 0 set by the last press)
    { const auto g=wkc::graphics_snapshot();
      assert(press(1,0,0x8000)==1 && !wkc::dlc::current().on[wkc::dlc::DLC_JOB_TICKETS]);relabel();
      assert(std::strcmp(label(301),"Off *")==0);                                  // changed: next start
      assert(press(1,2,0)==1 && wkc::dlc::current().on[wkc::dlc::DLC_JOB_TICKETS]);relabel();assert(std::strcmp(label(301),"On")==0);
      assert(press(9,0,0x4000)==1 && wkc::dlc::current().on[wkc::dlc::DLC_VOUCHER]);relabel();assert(std::strcmp(label(309),"On *")==0);
      assert(press(8,2,0)==1 && !wkc::dlc::current().on[wkc::dlc::DLC_BOOSTS]);
      assert(press(10,0,0x8000)==1 && !wkc::dlc::current().on[wkc::dlc::DLC_BOOSTS]);   // Reset: only X
      assert(press(10,2,0)==1 && wkc::dlc::current()==wkc::dlc::defaults());relabel();assert(std::strcmp(label(309),"Off")==0);
      assert(wkc::graphics_snapshot()==g); }                                       // nothing graphical changed
    assert(press(11,2,0)==0 && vm_read32(input+4)==4);                             // Back: the native exit
    wkc2_graphics_panel_end(panel);assert(!wkc2_graphics_panel_owns(panel));
    dispatch(4);relabel();assert(std::strcmp(label(0x90),"Graphics Settings")==0 && std::strcmp(label(300),"Display")==0);   // back to graphics
    assert(pc_input_ui_take_request()==PCI_UI_REQ_NONE);
    wkc2_graphics_panel_end(panel);
    dispatch(0);assert(!wkc2_graphics_panel_owns(panel));
    // the System list has eight slots: with 6 rows only Graphics Settings + Key Bind & Controls fit, with 7 only one
    { const uint32_t o2=0x14000;vm_write32(o2+0x1cc,3);vm_write32(o2+0x1d0,6);wkc2_graphics_menu_rows(&ctx,o2);
      assert(vm_read32(o2+0x1d0)==8 && vm_read32(o2+0x208+7*24+4)==0x574b4701);
      vm_write32(o2+0x1d0,7);wkc2_graphics_menu_rows(&ctx,o2);assert(vm_read32(o2+0x1d0)==8 && vm_read32(o2+0x208+7*24+4)==0x574b4700); }
    { const uint32_t o3=0x15000;vm_write32(o3+0x1cc,3);vm_write32(o3+0x1d0,5);wkc2_graphics_menu_rows(&ctx,o3);   // WKC local (dlc extras)
      assert(vm_read32(o3+0x1d0)==8 && vm_read32(o3+0x208+7*24+4)==0x574b4702); }   // five game rows: no room for DLC & Extras
    vm_write32(obj+0x1d0,4);wkc2_graphics_menu_rows(&ctx,obj);assert(vm_read32(obj+0x1d0)==8);   // the System menu again (dlc extras: 8)
    std::filesystem::remove(controls);
    // Restart with DirectX selected. Display and filtering controls must be usable.
    assert(wkc::graphics_initialize(path));assert(wkc::graphics_active_renderer()==1 && wkc::graphics_active_shadow_quality()==1);
    dispatch(4);assert(wkc2_graphics_panel_owns(panel));
    relabel();assert(std::strcmp(label(300),"Display")==0); // Each opening starts on the first page.
    const auto dx_before=wkc::graphics_snapshot();
    assert(press(3,2,0)==1 && wkc::graphics_snapshot().window_mode!=dx_before.window_mode);
    assert(press(4,2,0)==1 && wkc::graphics_snapshot().output_resolution!=dx_before.output_resolution);
    assert(press(6,2,0)==1 && wkc::graphics_snapshot().vsync!=dx_before.vsync);
    assert(press(0,2,0)==1);
    assert(press(1,2,0)==1 && wkc::graphics_snapshot().anisotropy!=dx_before.anisotropy);
    assert(press(2,2,0)==1 && wkc::graphics_snapshot().anti_aliasing!=dx_before.anti_aliasing);
    // Reset to Defaults (on this page too): Left/Right do nothing, X resets and saves.
    { const auto before=wkc::graphics_snapshot();assert(press(10,0,0x8000)==1 && wkc::graphics_snapshot()==before); }
    assert(press(10,2,0)==1 && wkc::graphics_snapshot()==wkc::GraphicsSettings{});
    assert(wkc::graphics_load(path,saved) && saved==wkc::GraphicsSettings{});
    // HD textures: the menu flips textures= in hd-settings.ini and keeps the other lines.
    const auto hd=path.parent_path()/"hd-settings.ini";
    { std::ofstream f(hd,std::ios::binary); f<<"textures=0\ntexture_pack=X:\\pack\ntrilinear=1\n"; }
    relabel();assert(std::strcmp(label(306),"Off *")==0); // the pack appeared after start
    assert(press(6,0,0x8000)==1 && wkc::hd_textures_setting()==1);
    relabel();assert(std::strcmp(label(306),"On *")==0);
    { std::ifstream f(hd,std::ios::binary);std::string all((std::istreambuf_iterator<char>(f)),std::istreambuf_iterator<char>());
      assert(all=="textures=1\ntexture_pack=X:\\pack\ntrilinear=1\n"); }
    std::filesystem::remove(hd);
    // First start: no ini -> borderless, chosen output size and preset, saved.
    std::filesystem::remove(path);assert(!wkc::graphics_initialize(path));
    assert(wkc::graphics_first_run(3,3));
    { const auto s=wkc::graphics_snapshot();assert(s.window_mode==1 && s.output_resolution==3 && s.internal_resolution==2 &&
        s.multisampling==2 && s.shadow_quality==1 && wkc::graphics_preset_of(s)==3 &&
        wkc::graphics_active_internal_resolution()==2 && wkc::graphics_active_multisampling()==2); }
    assert(wkc::graphics_load(path,saved) && saved.internal_resolution==2);
    wkc2_graphics_panel_end(panel);
    std::filesystem::remove(path);
    std::cout<<"Native full-panel routing, labels, input, persistence and original-panel isolation pass.\n";
}
