/* WKC local (hotbar P2): the overlay end to end on the GPU, without a window or the game:
 * the production overlay core (rsx_vk_overlay.cpp: Dear ImGui + its Vulkan backend, headless platform) and the
 * production screens (overlay_ui.cpp) render into an RGBA8 image through the same render pass as the backend;
 * the start-up hint, the FPS readout and the Key Bind & Controls screen each draw inside the rectangle the core
 * reports; the screen opens from the settings-page request, from F1 (KEY_FILE) and from Select + Start held
 * 1 s; while it is open the guest gets a neutral pad; a mouse click on a box + a key binds it (controls.ini
 * written), a click on the Controller box + a controller button remaps it; after closing, the held button is
 * swallowed until released; the composite shader then lays the UI over a picture. */
#include "overlay_gpu_util.h"
#include "rsx_vk_overlay.h"
#include "pc_bindings.h"
#include "overlay-fixture.inc"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

extern "C" void wkc_overlay_ui_register(const char* hud_ini);
extern "C" int wkc_overlay_ui_test_hud_ini(const char* text, unsigned* fps, unsigned* scale);
extern "C" int wkc_overlay_ui_test_cell(int action, int col, float out[4]);

static const uint32_t W = 1920, H = 1080;
static VkRenderPass rp;
static OvtImage ui;
static VkFramebuffer fb;
static double clock_ms = 1000;
static void wait_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); clock_ms += ms; }

static VkRenderPass make_render_pass()   /* as vk_ovl_render_pass in rsx_vulkan_backend.c */
{
    VkAttachmentDescription att{}; att.format = VK_FORMAT_R8G8B8A8_UNORM; att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = att.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_GENERAL};
    VkSubpassDescription sub{}; sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; sub.colorAttachmentCount = 1; sub.pColorAttachments = &ref;
    VkSubpassDependency dep[2] = {
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
        {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, 0}};
    VkRenderPassCreateInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO}; ri.attachmentCount = 1; ri.pAttachments = &att;
    ri.subpassCount = 1; ri.pSubpasses = &sub; ri.dependencyCount = 2; ri.pDependencies = dep;
    VkRenderPass r; ovt_ok(vkCreateRenderPass(G.device, &ri, nullptr, &r)); return r;
}

/* One present: what vk_overlay_pass does before the composite. Returns 1 when drawn; rect filled. */
static int frame(uint32_t rect[4])
{
    clock_ms += 16.7;
    rsx_overlay_note_present(clock_ms);
    if (!rsx_overlay_wanted()) return 0;
    if (!rsx_overlay_build(W, H, clock_ms, rect)) return 0;
    assert(rect[0] < rect[2] && rect[1] < rect[3] && rect[2] <= W && rect[3] <= H);
    ovt_begin();
    ovt_barrier(ui.img);
    VkClearValue clear{}; VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = rp; bi.framebuffer = fb; bi.renderArea = {{(int32_t)rect[0], (int32_t)rect[1]}, {rect[2] - rect[0], rect[3] - rect[1]}};
    bi.clearValueCount = 1; bi.pClearValues = &clear;
    vkCmdBeginRenderPass(G.cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    rsx_overlay_record(G.cmd);
    vkCmdEndRenderPass(G.cmd);
    ovt_barrier(ui.img);
    ovt_submit();
    return 1;
}
static unsigned lit_in(const std::vector<uint8_t>& px, const uint32_t r[4])
{
    unsigned n = 0;
    for (uint32_t y = r[1]; y < r[3]; y++) for (uint32_t x = r[0]; x < r[2]; x++) n += px[((size_t)y * W + x) * 4 + 3] > 0;
    return n;
}
static void key_file(const std::string& path, const char* line) { std::ofstream f(path, std::ios::binary); f << line; }
static PciPadState poll(uint16_t buttons)
{
    PciPadState io{buttons, 200, 128, 128, 128};
    pc_input_poll(&io, 1);   /* the harness's PAD_NO_HOST: the machine's own keyboard / mouse never count */
    return io;
}
/* OVERLAY_TEST_DUMP=<dir>: the UI image over mid grey as <dir>/<name>.ppm (to look at the screens) */
static void dump(const char* name, const std::vector<uint8_t>& px)
{
    const char* d = getenv("OVERLAY_TEST_DUMP");
    if (!d || !*d) return;
    FILE* f = fopen((std::string(d) + "/" + name + ".ppm").c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "P6\n%u %u\n255\n", W, H);
    for (size_t i = 0; i < (size_t)W * H; i++) {
        const uint8_t* q = &px[i * 4]; const float a = q[3] / 255.0f;
        for (int c = 0; c < 3; c++) { const float v = q[c] + 90.0f * (1.0f - a); fputc(v > 255 ? 255 : (int)v, f); }
    }
    fclose(f);
}
static std::string ini_text(const std::string& p) { std::ifstream f(p, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), {}); }
static void click(int action, int col)
{
    float r[4]; assert(wkc_overlay_ui_test_cell(action, col, r));
    const float x = (r[0] + r[2]) * 0.5f, y = (r[1] + r[3]) * 0.5f;
    uint32_t rect[4];
    rsx_overlay_test_mouse(x, y, 0); frame(rect);
    rsx_overlay_test_mouse(x, y, 1); frame(rect);
    rsx_overlay_test_mouse(x, y, 0); frame(rect);   /* an ImGui button fires on release */
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const auto dir = std::filesystem::temp_directory_path() / "wkc2-overlay-render-test";
    std::filesystem::remove_all(dir); std::filesystem::create_directories(dir);
    const std::string ini = (dir / "controls.ini").string(), kf = (dir / "keys.txt").string();
    _putenv_s("KEY_FILE", kf.c_str());
    _putenv("WKC_OVERLAY_NO_HINT=");   /* removes it: the start-up hint is on */
    assert(!pc_input_initialize(ini.c_str()));
    poll(0);
    ovt_init();
    rp = make_render_pass();
    ui = ovt_image(VK_FORMAT_R8G8B8A8_UNORM, W, H, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    ovt_begin(); ovt_barrier(ui.img, VK_IMAGE_LAYOUT_UNDEFINED); ovt_submit();
    VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO}; fi.renderPass = rp; fi.attachmentCount = 1; fi.pAttachments = &ui.view;
    fi.width = W; fi.height = H; fi.layers = 1; ovt_ok(vkCreateFramebuffer(G.device, &fi, nullptr, &fb));
    const std::string hud_ini = (dir / "hud-settings.ini").string();
    wkc_overlay_ui_register(hud_ini.c_str());
    assert(ini_text(hud_ini) == "version=1\nfps_readout=0\nui_scale=100\n");   // first start: defaults written
    { unsigned fps = 9, sc = 0;
      assert(wkc_overlay_ui_test_hud_ini("version=1\nfps_readout=2\nui_scale=150\n", &fps, &sc) && fps == 2 && sc == 150);
      assert(!wkc_overlay_ui_test_hud_ini("version=1\nfps_readout=3\n", &fps, &sc) && !wkc_overlay_ui_test_hud_ini("fps_readout=1\n", &fps, &sc));
      assert(!wkc_overlay_ui_test_hud_ini("version=1\nbogus=1\n", &fps, &sc)); }
    uint32_t r[4];
    // ---- nothing wanted before the first present; the start-up hint then wants it ----
    assert(!rsx_overlay_wanted() && !rsx_overlay_ready());
    rsx_overlay_note_present(clock_ms);
    assert(rsx_overlay_wanted());
    RsxOverlayInit oi{G.instance, G.phys, G.device, G.family, G.queue, vkGetInstanceProcAddr, VK_API_VERSION_1_0, rp, nullptr};
    assert(rsx_overlay_init(&oi) == 0 && rsx_overlay_ready() && !rsx_overlay_failed());
    frame(r); assert(frame(r));                                                    // an auto-sized window shows from its 2nd frame
    std::printf("hint rect (%u,%u)-(%u,%u)\n", r[0], r[1], r[2], r[3]);
    assert(r[1] > H / 2 && r[0] > W / 6 && r[2] < W - W / 6);                       // bottom centre
    std::vector<uint8_t> px = ovt_read(ui, W, H); dump("hint", px);
    std::printf("hint rect (%u,%u)-(%u,%u), %u lit texels\n", r[0], r[1], r[2], r[3], lit_in(px, r));
    assert(lit_in(px, r) > 500);
    assert(rsx_overlay_capture() == 0 && pc_input_overlay_captured() == 0);        // the hint takes no input
    clock_ms += RSX_OVL_HINT_MS;
    rsx_overlay_note_present(clock_ms);
    assert(!rsx_overlay_wanted() && !frame(r));                                    // over: nothing drawn, ~0 cost
    // ---- FPS readout (Detailed) ----
    rsx_overlay_set_fps_mode(2);
    for (int i = 0; i < 70; i++) frame(r);                                          // > 1 s of 16.7 ms presents
    assert(frame(r) && r[0] < 60 && r[1] < 60 && r[2] < W / 3 && r[3] < H / 3);    // top left, small
    px = ovt_read(ui, W, H); dump("fps", px);
    std::printf("FPS readout rect (%u,%u)-(%u,%u), %u lit texels\n", r[0], r[1], r[2], r[3], lit_in(px, r));
    assert(lit_in(px, r) > 300);
    assert(pc_input_overlay_captured() == 0);
    { PciPadState io = poll(1u << PCI_CROSS); assert(io.buttons == (1u << PCI_CROSS)); }   // the game still gets the pad
    rsx_overlay_set_fps_mode(0);
    // ---- open from the settings page: everything captured, neutral pad ----
    pc_input_ui_request(PCI_UI_REQ_BINDINGS); rsx_overlay_pump();
    assert(rsx_overlay_is_open() == RSX_OVL_SCREEN_CONTROLS && pc_input_overlay_captured() == PCI_OVL_ALL && rsx_overlay_capture() == PCI_OVL_ALL);
    { PciPadState io = poll(1u << PCI_CROSS); assert(io.buttons == 0 && io.lx == 128 && io.ly == 128); }
    for (int i = 0; i < 3; i++) frame(r);
    assert(frame(r));
    assert(r[2] - r[0] > W / 2 && r[3] - r[1] > H / 2);                            // the big screen
    px = ovt_read(ui, W, H); dump("controls", px);
    std::printf("Key Bind & Controls rect (%u,%u)-(%u,%u), %u lit texels\n", r[0], r[1], r[2], r[3], lit_in(px, r));
    assert(lit_in(px, r) > (r[2] - r[0]) * (r[3] - r[1]) / 2);
    assert(rsx_overlay_hit_test((r[0] + r[2]) * 0.5f, (r[1] + r[3]) * 0.5f) && !rsx_overlay_hit_test(2, 2));
    { PciConfig c; pc_input_get_config(&c); assert(c.hint_seen == 1); }             // found once: no more hint
    assert(ini_text(ini).find("hint_seen=1") != std::string::npos);
    // ---- mouse: click Cross / Key 1, press J ----
    click(PCI_CROSS, PCB_COL_KEY1);
    key_file(kf, "key J 300\n"); wait_ms(40); poll(0);
    for (int i = 0; i < 4; i++) frame(r);
    { PciConfig c; pc_input_get_config(&c); assert(c.bind[PCI_CROSS][0] == 'J'); }
    assert(ini_text(ini).find("cross=J\n") != std::string::npos);
    wait_ms(320); poll(0); frame(r);                                                // J let go
    // ---- controller: click Cross / Controller, press Square ----
    click(PCI_CROSS, PCB_COL_PAD);
    key_file(kf, "ui pad Square 300\n"); wait_ms(40); poll(0);
    for (int i = 0; i < 4; i++) frame(r);
    { PciConfig c; pc_input_get_config(&c); assert(c.pad[PCI_CROSS] == PCI_SQUARE); assert(pcb_any_conflict(&c) > 0); }
    assert(ini_text(ini).find("pad_cross=Square\n") != std::string::npos);
    wait_ms(320); poll(0); frame(r);
    // ---- close with F1 while Circle is held: Circle is swallowed until released ----
    poll(1u << PCI_CIRCLE);
    key_file(kf, "key F1 100\n"); wait_ms(40); poll(1u << PCI_CIRCLE);
    rsx_overlay_pump();
    assert(!rsx_overlay_is_open() && pc_input_overlay_captured() == 0);
    { PciPadState io = poll(1u << PCI_CIRCLE); assert(io.buttons == 0); }          // still the same press
    poll(0);
    { PciPadState io = poll(1u << PCI_CIRCLE); assert(io.buttons == (1u << PCI_CIRCLE)); }   // a new press reaches the game
    wait_ms(150); poll(0);
    // ---- the remap reaches the game: the physical Square is now also Cross ----
    { PciPadState io = poll(1u << PCI_SQUARE); assert(io.buttons == ((1u << PCI_CROSS) | (1u << PCI_SQUARE))); }
    poll(0);
    // ---- Select + Start held 1 s opens it; the chord never reaches the game ----
    const uint16_t ch = (uint16_t)((1u << PCI_SELECT) | (1u << PCI_START));
    bool opened = false;
    for (int i = 0; i < 80 && !opened; i++) {
        PciPadState io = poll(ch); assert((io.buttons & ch) == 0);
        rsx_overlay_pump(); opened = rsx_overlay_is_open() != 0;
        wait_ms(20);
    }
    assert(opened);
    assert(rsx_overlay_is_open() == RSX_OVL_SCREEN_CONTROLS);
    frame(r);
    rsx_overlay_open(0); poll(0);
    wait_ms(30); poll(0);
    // ---- F2 opens the HUD window; F1 switches to Key Bind & Controls; F1 again closes ----
    key_file(kf, "key F2 60\n"); wait_ms(40); poll(0); rsx_overlay_pump();
    assert(rsx_overlay_is_open() == RSX_OVL_SCREEN_HUD && pc_input_overlay_captured() == PCI_OVL_ALL);
    for (int i = 0; i < 2; i++) frame(r);
    assert(frame(r));
    px = ovt_read(ui, W, H); dump("hud", px);
    std::printf("HUD rect (%u,%u)-(%u,%u), %u lit texels\n", r[0], r[1], r[2], r[3], lit_in(px, r));
    assert(r[2] - r[0] > W / 3 && lit_in(px, r) > (r[2] - r[0]) * (r[3] - r[1]) / 2);
    wait_ms(80); poll(0);
    key_file(kf, "key F1 60\n"); wait_ms(40); poll(0); rsx_overlay_pump();
    assert(rsx_overlay_is_open() == RSX_OVL_SCREEN_CONTROLS);
    wait_ms(80); poll(0); rsx_overlay_pump();
    key_file(kf, "key F1 60\n"); wait_ms(40); poll(0); rsx_overlay_pump();
    assert(!rsx_overlay_is_open());
    wait_ms(80); poll(0); rsx_overlay_pump();
    // ---- opened by a System menu entry: closing it sends one synthetic Circle (back to System) ----
    while (pc_input_synthetic_take()) {}
    pc_input_ui_panel(1); pc_input_ui_request(PCI_UI_REQ_HUD_PANEL); rsx_overlay_pump();
    assert(rsx_overlay_is_open() == RSX_OVL_SCREEN_HUD);
    frame(r); rsx_overlay_open(0);
    assert(pc_input_synthetic_take() == 0x2000u && pc_input_synthetic_take() == 0);
    pc_input_ui_request(PCI_UI_REQ_PANEL); rsx_overlay_pump(); frame(r);
    pc_input_ui_panel(0); rsx_overlay_open(0);                                     // the panel already gone: no Circle
    assert(pc_input_synthetic_take() == 0);
    rsx_overlay_open(RSX_OVL_SCREEN_CONTROLS); rsx_overlay_open(0);                // opened by F1 (not a panel): no Circle
    assert(pc_input_synthetic_take() == 0);
    poll(0);
    // ---- WKC local (exit focus): "Quit to desktop?" over Key Bind & Controls, No -> Circle / F1 still close the window ----
    for (int how = 0; how < 2; how++) {
        auto run = [&](int n) { for (int i = 0; i < n; i++) { wait_ms(17); poll(0); rsx_overlay_pump(); frame(r); } };
        key_file(kf, "key F1 60\n"); run(20);
        assert(rsx_overlay_is_open() == RSX_OVL_SCREEN_CONTROLS);
        pc_input_exit_ask(); run(20);
        assert(rsx_overlay_is_open() == RSX_OVL_SCREEN_EXIT);
        key_file(kf, "ui pad Circle 150\n"); run(30);
        std::printf("exit focus %d: after No: state %d, screen %d\n", how, pc_input_exit_state(), rsx_overlay_is_open());
        assert(pc_input_exit_state() == PCI_EXIT_NONE && rsx_overlay_is_open() == RSX_OVL_SCREEN_CONTROLS);
        key_file(kf, how ? "key F1 60\n" : "ui pad Circle 150\n"); run(30);
        std::printf("exit focus %d: after %s: screen %d (0 = closed)\n", how, how ? "F1" : "Circle", rsx_overlay_is_open());
        assert(!rsx_overlay_is_open());
    }
    // ---- the composite lays the screen over a picture (production shader) ----
    rsx_overlay_open(1); for (int i = 0; i < 3; i++) frame(r);
    OvtImage pic = ovt_image(VK_FORMAT_R8G8B8A8_UNORM, W, H, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                             VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    std::vector<uint8_t> grey((size_t)W * H * 4, 128);
    ovt_upload(pic, W, H, grey.data(), 4);
    OvtImage rr = ovt_image(VK_FORMAT_R32G32B32A32_UINT, 1, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    OvtPass pass = ovt_pass(s_ovc_hlsl, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE});
    ovt_begin(); ovt_barrier(rr.img, VK_IMAGE_LAYOUT_UNDEFINED); ovt_rect(rr, r); ovt_barrier(pic.img);
    ovt_run(pass, {pic.view, ui.view, rr.view}, (r[2] - r[0] + 7) / 8, (r[3] - r[1] + 7) / 8); ovt_barrier(pic.img); ovt_submit();
    const std::vector<uint8_t> out = ovt_read(pic, W, H);
    unsigned changed = 0, outside_changed = 0;
    for (uint32_t y = 0; y < H; y++) for (uint32_t x = 0; x < W; x++) {
        const bool in = x >= r[0] && x < r[2] && y >= r[1] && y < r[3];
        const bool diff = std::memcmp(&out[((size_t)y * W + x) * 4], &grey[0], 4) != 0;
        if (in) changed += diff; else outside_changed += diff;
    }
    std::printf("composited: %u texels changed inside the rect, %u outside\n", changed, outside_changed);
    assert(changed > 1000 && outside_changed == 0);
    rsx_overlay_open(0);
    ovt_free(pass); ovt_free(rr); ovt_free(pic);
    ovt_ok(vkDeviceWaitIdle(G.device));
    rsx_overlay_shutdown();
    vkDestroyFramebuffer(G.device, fb, nullptr); ovt_free(ui); vkDestroyRenderPass(G.device, rp, nullptr);
    ovt_done();
    std::filesystem::remove_all(dir);
    std::puts("Overlay end to end: hint, FPS readout, Key Bind & Controls screen, open by request / F1 / Select+Start, "
              "neutral pad, mouse + key rebind, controller remap, swallow after close, composite passed.");
    return 0;
}
