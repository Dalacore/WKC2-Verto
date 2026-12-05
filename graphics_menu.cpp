/* Graphics Settings uses the game's full settings panel and native input/layout. */
#include "ppu_recomp.h"
#include "graphics_settings.h"
#include "pc_input.h"   // WKC local (hotbar P1/P2): the Key Bind & Controls panel
#include "dlc_extras.h"  // WKC local (dlc extras): the DLC & Extras panel
#include <cstdio>
#include <cstring>
#include <string>
extern "C" int64_t sys_memory_allocate(ppu_context*);
extern "C" uint8_t* vm_base;
extern void func_00048E54(ppu_context*);
extern void func_0004EB10(ppu_context*);
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);

namespace {
constexpr uint32_t marker=0x574B4700;
// WKC local (hotbar P2): the System entry "Key Bind & Controls" (right under Graphics Settings) has its own marker.
constexpr uint32_t controls_marker=0x574B4701;
constexpr uint32_t hud_marker=0x574B4702;            // WKC local (hotbar P2): the System entry "HUD" under it
constexpr uint32_t dlc_marker=0x574B4703;            // WKC local (dlc extras): the System entry "DLC & Extras" under HUD
uint32_t owner=0, labels=0, system_count=0, panel=0;
bool requested=false;
bool controls_requested=false, controls_mode=false;   // WKC local (hotbar P2): the panel shows the controls rows
bool hud_requested=false, hud_mode=false;             // WKC local (hotbar P2): the panel stands under the HUD window
bool dlc_requested=false, dlc_mode=false;             // WKC local (dlc extras): the panel shows the DLC & Extras switches
// Three pages (the native panel shows twelve rows): row 0 switches page, the last row is Back.
// WKC local (hotbar P2): the controls rows (Row::control = a pc_input.h PCI_OPT_* row) are the Key Bind & Controls
// panel's single page now (controls_page), no longer a Graphics Settings page.
enum class Row : unsigned { page, option, hd, reset, preset, blank, control, control_reset, controls_window, dlc, dlc_reset };   // WKC local (dlc extras): + dlc, dlc_reset
struct Item { Row kind; wkc::GraphicsOption option; int control=-1; };
using O=wkc::GraphicsOption;
constexpr unsigned page_count=3;
constexpr Item pages[page_count][11]={
    {{Row::page,O::count},{Row::preset,O::count},{Row::option,O::renderer},{Row::option,O::window_mode},
     {Row::option,O::output_resolution},{Row::option,O::internal_resolution},{Row::option,O::vsync},
     {Row::option,O::frame_limit},{Row::option,O::fps_counter},{Row::option,O::brightness},{Row::reset,O::count}},
    {{Row::page,O::count},{Row::option,O::anisotropy},{Row::option,O::anti_aliasing},
     {Row::option,O::multisampling},{Row::option,O::sharpening},{Row::option,O::shadow_quality},
     {Row::hd,O::count},{Row::blank,O::count},{Row::blank,O::count},{Row::blank,O::count},{Row::reset,O::count}},
    {{Row::page,O::count},{Row::option,O::field_of_view},{Row::option,O::world_distance},
     {Row::option,O::npc_distance},{Row::option,O::background_blur},{Row::option,O::bloom},
     {Row::option,O::effects_resolution},{Row::option,O::hdr},{Row::blank,O::count},{Row::blank,O::count},
     {Row::reset,O::count}}};
constexpr const char* page_names[page_count]={"Display","Image Quality","View & Effects"};
constexpr Item controls_page[11]={
    {Row::controls_window,O::count},{Row::control,O::count,PCI_OPT_HOTBAR},{Row::control,O::count,PCI_OPT_PRESET},
    {Row::control,O::count,PCI_OPT_LOOK},{Row::control,O::count,PCI_OPT_SENS},{Row::control,O::count,PCI_OPT_INVERT},
    // WKC local (hotbar P3): the mouse click options (also on the window's Mouse tab)
    {Row::control,O::count,PCI_OPT_CLICK_MENUS},{Row::control,O::count,PCI_OPT_CLICK_TARGET},{Row::control,O::count,PCI_OPT_DBL_ENGAGE},
    {Row::blank,O::count},{Row::control_reset,O::count}};
constexpr Item hud_page[11]={
    {Row::controls_window,O::count},{Row::blank,O::count},{Row::blank,O::count},{Row::blank,O::count},{Row::blank,O::count},
    {Row::blank,O::count},{Row::blank,O::count},{Row::blank,O::count},{Row::blank,O::count},{Row::blank,O::count},{Row::blank,O::count}};
// WKC local (dlc extras): one row per category (Item::control = wkc::dlc::Category), then Reset.
constexpr Item dlc_page[11]={
    {Row::dlc,O::count,wkc::dlc::DLC_COSMETIC},{Row::dlc,O::count,wkc::dlc::DLC_JOB_TICKETS},
    {Row::dlc,O::count,wkc::dlc::DLC_ARTIFACT_PLANS},{Row::dlc,O::count,wkc::dlc::DLC_GEORAMA},
    {Row::dlc,O::count,wkc::dlc::DLC_WKC1_RECIPES},{Row::dlc,O::count,wkc::dlc::DLC_LICENCES},
    {Row::dlc,O::count,wkc::dlc::DLC_RECUSTOMISE},{Row::dlc,O::count,wkc::dlc::DLC_TOKEN_STORAGE},
    {Row::dlc,O::count,wkc::dlc::DLC_BOOSTS},{Row::dlc,O::count,wkc::dlc::DLC_VOUCHER},{Row::dlc_reset,O::count}};
static_assert(wkc::dlc::DLC_CATEGORY_COUNT==10,"DLC & Extras: one row per category plus Reset");
extern unsigned page;   // (defined below)
const Item& item_at(unsigned i) { return dlc_mode ? dlc_page[i] : hud_mode ? hud_page[i] : controls_mode ? controls_page[i] : pages[page][i]; }
constexpr unsigned option_count=11;  // rows before Back, on either page
constexpr unsigned item_count=option_count+1;
static_assert(item_count<=12,"The native panel has twelve visible rows");
unsigned page=0;
bool pending(wkc::GraphicsOption o) {
    return o==wkc::GraphicsOption::distance_fog;
}
bool available(wkc::GraphicsOption o) {
    return !pending(o);
}
uint32_t call(ppu_context* source,void (*function)(ppu_context*),uint32_t a,uint32_t b,uint32_t c,uint32_t d=0) {
    ppu_context nested=*source;
    nested.gpr[3]=a;nested.gpr[4]=b;nested.gpr[5]=c;nested.gpr[6]=d;
    const auto outer=g_trampoline_fn;g_trampoline_fn=nullptr;
    function(&nested);
    while(g_trampoline_fn) { const auto next=g_trampoline_fn;g_trampoline_fn=nullptr;next(&nested); }
    g_trampoline_fn=outer;
    return uint32_t(nested.gpr[3]);
}
bool pool(ppu_context* source) {
    if(labels) return true;
    ppu_context nested=*source;
    const uint32_t output=uint32_t(source->gpr[1])-32;
    nested.gpr[3]=65536;nested.gpr[4]=0x200;nested.gpr[5]=output;
    if(sys_memory_allocate(&nested)!=0) return false;
    labels=vm_read32(output);return labels!=0;
}
uint32_t text(ppu_context* ctx,unsigned slot,const std::string& value) {
    if(!pool(ctx) || slot>=32 || value.size()>=240) return 0;
    const auto address=labels+slot*256;
    std::memcpy(vm_base+address,value.c_str(),value.size()+1);return address;
}
void widget_text(ppu_context* ctx,uint32_t render,uint32_t widget,uint32_t string) {
    const auto block=call(ctx,func_0004EB10,render,vm_read32(render+0x194),widget);
    if(!block || !string) return;
    vm_write32(block+8,string);
    vm_write32(block+0x14,(vm_read32(block+0x14)&7)|0x80001000u);
    vm_write32(block+0xc,0xdcd7d2ffu);
}
void footer(ppu_context* ctx,uint32_t render,const char* help) {
    const auto pointer=text(ctx,31,help);
    widget_text(ctx,render,0x7e,pointer);
    widget_text(ctx,render,call(ctx,func_00048E54,render,0x7e,100),pointer);
}
bool restart_marked(const wkc::GraphicsSettings& s,wkc::GraphicsOption o) {
    return (o==wkc::GraphicsOption::renderer && s.renderer!=wkc::graphics_active_renderer()) ||
        (o==wkc::GraphicsOption::internal_resolution && s.internal_resolution!=wkc::graphics_active_internal_resolution()) ||
        (o==wkc::GraphicsOption::shadow_quality && s.shadow_quality!=wkc::graphics_active_shadow_quality()) ||
        (o==wkc::GraphicsOption::effects_resolution && s.effects_resolution!=wkc::graphics_active_effects_resolution()) ||
        (o==wkc::GraphicsOption::multisampling && s.multisampling!=wkc::graphics_active_multisampling());
}
const char* help(unsigned selected) {
    if(selected>=option_count) return "X: Return to System. Circle: Back.";
    const auto item=item_at(selected);
    if(item.kind==Row::page) return "Left/Right: Switch page (Display / Image Quality / View & Effects).";
    if(item.kind==Row::dlc) return wkc::dlc::help(item.control);   // WKC local (dlc extras)
    if(item.kind==Row::dlc_reset) return "X: Every category back to its default (all On; the Untranslated Voucher Off).";
    if(item.kind==Row::control_reset) return "X: Reset the keys (Default PC), controller buttons and mouse settings to their defaults.";
    if(item.kind==Row::controls_window && hud_mode) return pc_input_overlay_available()
        ? "X: Open the HUD window (layout, elements, hotbar display, frame rate readout). Anywhere: F2."
        : "The HUD window needs Vulkan (Graphics API).";
    if(item.kind==Row::controls_window) return pc_input_overlay_available()
        ? "X: Open the Key Bind & Controls window (every key, mouse and controller button). Anywhere: F1 or hold Select+Start."
        : "The Key Bind & Controls window needs Vulkan (Graphics API). The rows below work here too.";
    if(item.kind==Row::control) switch(item.control) {
        case PCI_OPT_PRESET: return "Left/Right: Default PC (WASD, Space, E, Esc...) or Classic keys (arrows, Z/X/A/S). Saved at once.";
        case PCI_OPT_LOOK: return "Left/Right: Hold Right Mouse to turn the camera / Always (hold Alt for the cursor) / Off.";
        case PCI_OPT_SENS: return "Left/Right: How far the camera turns per mouse movement (1 slow .. 10 fast).";
        case PCI_OPT_INVERT: return "Left/Right: Invert the mouse up/down for the camera (the game's own Camera Control still applies).";
        case PCI_OPT_HOTBAR: return "Original command bar. Cross Hotbar and Keyboard Hotbar: coming soon.";
        // WKC local (hotbar P3)
        case PCI_OPT_CLICK_MENUS: return "Left/Right: Point at a menu row to highlight it, left click to choose it (right click: back).";
        case PCI_OPT_CLICK_TARGET: return "Left/Right: Left click an enemy, person or object in the field or battle to target it.";
        case PCI_OPT_DBL_ENGAGE: return "Left/Right: Outside battle, double-click an enemy to target it and engage (Cross).";
    }
    if(item.kind==Row::blank) return "Up/Down: Select. Circle: Back.";
    if(controls_mode) return "Up/Down: Select. Left/Right: Change. Circle: Back.";
    if(hud_mode) return "Circle: Back.";
    if(item.kind==Row::preset) return "Left/Right: Original / Balanced / High / Ultra: resolution, anti-aliasing, MSAA, filtering, shadows.";
    if(item.kind==Row::reset) return "X: Reset every graphics setting to its default. HD textures are not changed.";
    if(item.kind==Row::hd) return wkc::hd_textures_setting()<0 ? "No HD texture pack is set up next to the game."
        : "Left/Right: HD texture pack on or off (Vulkan). Restart required.";
    const auto option=item.option;
    if(option==wkc::GraphicsOption::sharpening) return "Left/Right: AMD FSR sharpening when the picture is upscaled (720p/1440p). No effect at 2160p+.";
    if(option==wkc::GraphicsOption::effects_resolution) return "Left/Right: Glow and blur buffers at the original size (as tuned) or scaled. Restart required.";
    if(option==wkc::GraphicsOption::vsync) return "Left/Right: Off / On / On (Strict: standard, no tearing) / Adaptive (tears only when late).";
    if(option==wkc::GraphicsOption::fps_counter) return "Left/Right: Off / On / Detailed (also the slowest frame of each second).";
    if(option==wkc::GraphicsOption::hdr) return "Left/Right: HDR output (Windows HDR on): Off / On / Vivid brighter highlights (Vulkan).";
    if(option==wkc::GraphicsOption::bloom) return "Left/Right: The game's glow around bright areas: Original / Reduced / Off (Vulkan).";
    if(option==wkc::GraphicsOption::brightness) return "Left/Right: Picture brightness. 0 is the game's own. Applies immediately (Vulkan).";
    if(option==wkc::GraphicsOption::shadow_quality) return "Left/Right: Shadow resolution. High removes speckled self-shadows on faces at 4K (Vulkan). Restart.";
    if(option==wkc::GraphicsOption::multisampling) return "Left/Right: MSAA: smooth grass, leaf and hair edges and thin lines (Vulkan). Restart required.";
    if(option==wkc::GraphicsOption::field_of_view) return "Left/Right: Vertical field of view in the field and in battle. Cutscenes keep their own.";
    if(option==wkc::GraphicsOption::world_distance) return "Left/Right: How far scenery, trees and grass draw, and where they switch to low detail.";
    if(option==wkc::GraphicsOption::npc_distance) return "Left/Right: How far away townspeople appear (Original 50 m). The 48 nearest are shown.";
    if(option==wkc::GraphicsOption::background_blur) return "Left/Right: The game's depth-of-field blur. Off keeps distant scenery sharp (Vulkan).";
    if(pending(option)) return "Draw distance and fog controls are not active yet. Circle: Back.";
    if(option==wkc::GraphicsOption::renderer) return "Restart required. DirectX 12 is experimental and may render incorrectly.";
    if(!available(option)) return "This option currently applies to Vulkan. Switch API and restart.";
    if(option==wkc::GraphicsOption::frame_limit) return "Left/Right: Change game frame-rate limit. Higher rates need more performance.";
    if(option==wkc::GraphicsOption::output_resolution) return "Left/Right: Change output window size. Use Internal Resolution for a sharper picture.";
    if(option==wkc::GraphicsOption::internal_resolution) return "Left/Right: Render resolution. 2880p/4320p supersample (smoothest, heavy GPU). Restart required.";
    if(option==wkc::GraphicsOption::anti_aliasing) return "Left/Right: Off / FXAA / SMAA. SMAA (Vulkan) smooths edges with less blur.";
    return "Up/Down: Select. Left/Right or X: Change setting. Circle: Back.";
}
}
extern "C" void wkc2_graphics_menu_rows(ppu_context* ctx,uint32_t object) {
    if(vm_read32(object+0x1cc)!=3) return;
    owner=object;system_count=vm_read32(object+0x1d0);
    if(!system_count || system_count>=8 || !pool(ctx)) return;
    const auto row=object+0x208+system_count*24;
    // Preserve Game Settings' real action and this-pointer adjustment so the
    // normal state machine opens and closes the full settings panel.
    std::memcpy(vm_base+row,vm_base+object+0x208,24);
    vm_write32(row+4,marker);vm_write32(row+20,0);
    vm_write32(object+0x1d0,system_count+1);
    // WKC local (hotbar P2): "Key Bind & Controls" right under it, the same way (the list has eight slots).
    if(system_count+2<=8) {
        const auto row2=row+24;
        std::memcpy(vm_base+row2,vm_base+object+0x208,24);
        vm_write32(row2+4,controls_marker);vm_write32(row2+20,0);
        vm_write32(object+0x1d0,system_count+2);
    }
    if(system_count+3<=8) {   // WKC local (hotbar P2): "HUD" right under "Key Bind & Controls"
        const auto row3=row+48;
        std::memcpy(vm_base+row3,vm_base+object+0x208,24);
        vm_write32(row3+4,hud_marker);vm_write32(row3+20,0);
        vm_write32(object+0x1d0,system_count+3);
    }
    if(system_count+4<=8) {   // WKC local (dlc extras): "DLC & Extras" right under "HUD" (the eighth slot)
        const auto row4=row+72;
        std::memcpy(vm_base+row4,vm_base+object+0x208,24);
        vm_write32(row4+4,dlc_marker);vm_write32(row4+20,0);
        vm_write32(object+0x1d0,system_count+4);
    }
}
extern "C" void wkc2_graphics_menu_labels(ppu_context* ctx,uint32_t object,uint32_t render) {
    if(!render || object!=owner || vm_read32(object+0x1cc)!=3) return;
    const auto base=call(ctx,func_00048E54,render,0xd1,200);
    widget_text(ctx,render,base+system_count,text(ctx,0,"Graphics Settings"));
    if(vm_read16(object+0x102)==system_count) footer(ctx,render,"Change graphics settings for this PC.");
    if(vm_read32(object+0x1d0)>=system_count+2) {   // WKC local (hotbar P2)
        widget_text(ctx,render,base+system_count+1,text(ctx,29,"Key Bind & Controls"));
        if(vm_read16(object+0x102)==system_count+1) footer(ctx,render,"Change key bindings and how you control the game.");
    }
    if(vm_read32(object+0x1d0)>=system_count+3) {   // WKC local (hotbar P2)
        widget_text(ctx,render,base+system_count+2,text(ctx,28,"HUD"));
        if(vm_read16(object+0x102)==system_count+2) footer(ctx,render,"Change what the screen shows: HUD layout, hotbar display, frame rate readout.");
    }
    if(vm_read32(object+0x1d0)>=system_count+4) {   // WKC local (dlc extras)
        widget_text(ctx,render,base+system_count+3,text(ctx,27,"DLC & Extras"));
        if(vm_read16(object+0x102)==system_count+3) footer(ctx,render,"Turn the downloadable content and the update 1.01 items on or off.");
    }
}
extern "C" void wkc2_graphics_menu_scroll(ppu_context*,uint32_t) {} // Retired narrow-list hook.
extern "C" int wkc2_graphics_menu_finish(ppu_context* ctx) {
    const auto object=uint32_t(ctx->gpr[3]);
    if(object!=owner || vm_read32(object+0x1cc)!=3) return 0;
    const int selected=int16_t(vm_read16(object+0x200));
    requested=selected>=0 && unsigned(selected)<vm_read32(object+0x1d0) &&
        vm_read32(object+0x208+unsigned(selected)*24+4)==marker;
    controls_requested=selected>=0 && unsigned(selected)<vm_read32(object+0x1d0) &&   // WKC local (hotbar P2)
        vm_read32(object+0x208+unsigned(selected)*24+4)==controls_marker;
    hud_requested=selected>=0 && unsigned(selected)<vm_read32(object+0x1d0) &&   // WKC local (hotbar P2)
        vm_read32(object+0x208+unsigned(selected)*24+4)==hud_marker;
    dlc_requested=selected>=0 && unsigned(selected)<vm_read32(object+0x1d0) &&   // WKC local (dlc extras)
        vm_read32(object+0x208+unsigned(selected)*24+4)==dlc_marker;
    return 0; // The native action opens the panel.
}
extern "C" int wkc2_graphics_panel_owns(uint32_t object) { return object && object==panel; }
extern "C" void wkc2_graphics_panel_begin(uint32_t object) {
    panel=(requested||controls_requested||hud_requested||dlc_requested)?object:0; page=0;   // WKC local (dlc extras): + dlc
    controls_mode=panel && controls_requested;   // WKC local (hotbar P2)
    hud_mode=panel && hud_requested;
    dlc_mode=panel && dlc_requested;             // WKC local (dlc extras)
    if(controls_mode || hud_mode) {   // the overlay window opens at once (Vulkan); closing it returns to System
        pc_input_ui_panel(1);
        if(pc_input_overlay_available()) pc_input_ui_request(hud_mode ? PCI_UI_REQ_HUD_PANEL : PCI_UI_REQ_PANEL);
    }
}
extern "C" void wkc2_graphics_panel_end(uint32_t object) {
    if(object==panel) {
        if(controls_mode || hud_mode) pc_input_ui_panel(0);
        panel=0;requested=false;controls_requested=false;controls_mode=false;hud_requested=false;hud_mode=false;
        dlc_requested=false;dlc_mode=false;   // WKC local (dlc extras)
    }
}
extern "C" void wkc2_graphics_panel_selection(uint32_t object) {
    if(object==panel) vm_write16(object+0x66,item_count);
}
extern "C" void wkc2_graphics_panel_labels(ppu_context* ctx,uint32_t object,uint32_t render) {
    if(!render || !wkc2_graphics_panel_owns(object)) return;
    const auto name_base=call(ctx,func_00048E54,render,0x236,0x834);
    const auto value_base=call(ctx,func_00048E54,render,0x238,0x834);
    const auto settings=wkc::graphics_snapshot();
    for(unsigned i=0;i<12;++i) {
        std::string name="",value="";
        if(i<option_count) {
            const auto item=item_at(i);
            if(item.kind==Row::page) { name="Page";value=page_names[page]; }
            else if(item.kind==Row::preset) { name="Preset";value=wkc::graphics_preset_label(wkc::graphics_preset_of(settings)); }
            else if(item.kind==Row::reset) { name="Reset to Defaults";value="Press X"; }
            else if(item.kind==Row::control_reset) { name="Reset Controls";value="Press X"; }
            else if(item.kind==Row::controls_window) {   // WKC local (hotbar P2)
                name=hud_mode?"HUD window":"Key Bind & Controls window";
                if(!pc_input_overlay_available()) value="Vulkan only";
                else { PciConfig c;pc_input_get_config(&c);char key[40];pci_code_name(c.bind[hud_mode?PCI_UI_HUD:PCI_UI_BINDINGS][0],key,sizeof key);
                       value=key[0]?std::string("Press X (or ")+key+")":std::string("Press X"); }
            }
            else if(item.kind==Row::control) {
                char buffer[64];
                name=pc_input_option_label(item.control);value=pc_input_value_label(item.control,buffer,sizeof buffer);
            }
            else if(item.kind==Row::blank) { name="";value=""; }
            else if(item.kind==Row::dlc) {   // WKC local (dlc extras): On / Off, " *" = changed (applies at the next start)
                const auto now=wkc::dlc::current(),boot=wkc::dlc::active();
                name=wkc::dlc::label(item.control);
                if(item.control==wkc::dlc::DLC_GEORAMA && !wkc::dlc::georama_layer_present()) value="Not installed";
                else value=now.on[item.control]?"On":"Off";
                if(now.on[item.control]!=boot.on[item.control]) value+=" *";
            }
            else if(item.kind==Row::dlc_reset) { name="Reset to Defaults";value="Press X"; }
            else if(item.kind==Row::hd) {
                name="HD Textures";
                const int hd=wkc::hd_textures_setting();
                value=hd<0?"Not installed":hd?"On":"Off";
                if(hd>=0 && hd!=wkc::hd_textures_active()) value+=" *";
            } else {
                const auto option=item.option;name=wkc::graphics_option_label(option);
                value=pending(option)?"Pending":wkc::graphics_choice_label(option,wkc::graphics_value(settings,option));
                if(restart_marked(settings,option)) value+=" *";
            }
        } else if(i==option_count) name="Back";
        widget_text(ctx,render,name_base+i,text(ctx,1+i,name));
        widget_text(ctx,render,value_base+i,text(ctx,13+i,value));
    }
    widget_text(ctx,render,0x90,text(ctx,30,dlc_mode?"DLC & Extras":hud_mode?"HUD":controls_mode?"Key Bind & Controls":"Graphics Settings"));   // WKC local (dlc extras): + DLC & Extras
    footer(ctx,render,help(vm_read16(object+0x32)));
}
// Return true only for consumed changes. The original handler retains native
// Up/Down repeat, row highlight, hand, sounds, scrollbar and exit animation.
extern "C" int wkc2_graphics_panel_input(ppu_context* ctx) {
    const auto object=uint32_t(ctx->gpr[3]), input=uint32_t(ctx->gpr[7]);
    if(!wkc2_graphics_panel_owns(object) || !input) return 0;
    const auto buttons=vm_read32(input+4),directions=vm_read32(input+0xc);
    const unsigned selected=vm_read16(object+0x32);
    if(buttons&4) return 0; // Circle follows the native close path.
    if(!(buttons&2) && !(directions&0xc000)) return 0;
    if(selected==option_count && (buttons&2)) {
        vm_write32(input+4,(buttons&~2u)|4u);return 0;
    }
    const int direction=directions&0x4000?-1:1;
    if(selected<option_count) {
        const auto item=item_at(selected);
        bool ok=true;
        if(item.kind==Row::page) page=(page+(direction>0?1u:page_count-1u))%page_count;
        else if(item.kind==Row::preset) {
            const unsigned now=wkc::graphics_preset_of(wkc::graphics_snapshot());
            ok=wkc::graphics_apply_preset(direction>0 ? now%4u+1u : (now<=1u ? 4u : now-1u));
        }
        else if(item.kind==Row::reset) { if(buttons&2) ok=wkc::graphics_reset(); }
        else if(item.kind==Row::control) ok=pc_input_change(item.control,direction);
        else if(item.kind==Row::control_reset) { if(buttons&2) { PciConfig o,c;pc_input_get_config(&o);pci_defaults(&c);c.hint_seen=o.hint_seen;ok=pc_input_set_config(&c); } }
        else if(item.kind==Row::controls_window) { if((buttons&2) && pc_input_overlay_available()) pc_input_ui_request(hud_mode ? PCI_UI_REQ_HUD_PANEL : PCI_UI_REQ_PANEL); }
        else if(item.kind==Row::hd) { if(wkc::hd_textures_setting()>=0) ok=wkc::hd_textures_toggle(); }
        else if(item.kind==Row::dlc) ok=wkc::dlc::set(item.control,!wkc::dlc::current().on[item.control]);   // WKC local (dlc extras): Left/Right/X flip
        else if(item.kind==Row::dlc_reset) { if(buttons&2) ok=wkc::dlc::reset(); }
        else if(available(item.option)) ok=wkc::graphics_change(item.option,direction);
        if(!ok) std::fprintf(stderr,"[graphics-menu] preference write failed\n");
    }
    ctx->gpr[3]=1;return 1;
}
