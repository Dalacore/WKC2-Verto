/* WKC local (hotbar P2): the overlay composite shader on a GPU fixture. The shader text is the production one
 * (s_ovc_hlsl, extracted from rsx_vulkan_backend.c by tools/prepare_overlay_fixture.py), compiled by the
 * production HLSL translator and run with the backend's descriptor layout (0 = picture, storage, in place;
 * 1 = UI, sampled; 2 = rectangle, 1x1 RGBA32UI cleared to x0,y0,x1,y1) and dispatch rule.
 * Checks against a CPU reference: out = ui.rgb + pic.rgb * (1 - ui.a) inside the rectangle where the UI covers,
 * every other texel (outside the rectangle, or alpha 0) and the picture's alpha byte-identical; an all-transparent
 * UI leaves the picture byte-identical; the bindings are 0, 1, 2 in set 0. No window or game data. */
#include "overlay_gpu_util.h"
#include "overlay-fixture.inc"
#include <cmath>
#include <cstdint>

static uint32_t rng = 12345u;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

static bool bindings_ok()
{
    uint32_t words[16384], count = 0; char log[4096] = {};
    if (rsx_hlsl_to_spirv(s_ovc_hlsl, RSX_SHADER_STAGE_COMPUTE, words, 16384, &count, log, sizeof log)) { std::fprintf(stderr, "%s\n", log); return false; }
    std::vector<uint32_t> b;
    for (uint32_t i = 5; i < count;) {
        const uint32_t n = words[i] >> 16, op = words[i] & 65535u;
        if (!n || n > count - i) return false;
        if (op == 71 && n == 4 && words[i + 2] == 33) b.push_back(words[i + 3]);
        if (op == 71 && n == 4 && words[i + 2] == 34 && words[i + 3] != 0) return false;
        i += n;
    }
    return b.size() == 3 && std::count(b.begin(), b.end(), 0u) == 1 && std::count(b.begin(), b.end(), 1u) == 1 && std::count(b.begin(), b.end(), 2u) == 1;
}

static void run_case(uint32_t W, uint32_t H, const uint32_t rect[4], bool transparent)
{
    std::vector<uint8_t> pic((size_t)W * H * 4), ui((size_t)W * H * 4);
    for (auto& v : pic) v = (uint8_t)rnd();
    for (size_t i = 0; i < (size_t)W * H; i++) {
        uint8_t a = (uint8_t)rnd();
        const uint32_t kind = rnd() % 4;
        if (kind == 0 || transparent) a = 0; else if (kind == 1) a = 255;
        ui[i * 4 + 3] = a;
        for (int c = 0; c < 3; c++) ui[i * 4 + c] = a ? (uint8_t)(rnd() % (a + 1u)) : 0;   /* premultiplied: rgb <= a */
    }
    OvtImage P = ovt_image(VK_FORMAT_R8G8B8A8_UNORM, W, H, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    OvtImage U = ovt_image(VK_FORMAT_R8G8B8A8_UNORM, W, H, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    OvtImage R = ovt_image(VK_FORMAT_R32G32B32A32_UINT, 1, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    ovt_upload(P, W, H, pic.data(), 4); ovt_upload(U, W, H, ui.data(), 4);
    ovt_begin(); ovt_barrier(R.img, VK_IMAGE_LAYOUT_UNDEFINED); ovt_submit();
    OvtPass pass = ovt_pass(s_ovc_hlsl, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE});
    ovt_begin();
    ovt_rect(R, rect);
    ovt_barrier(P.img);
    ovt_run(pass, {P.view, U.view, R.view}, (rect[2] - rect[0] + 7u) / 8u, (rect[3] - rect[1] + 7u) / 8u);   /* as vk_overlay_pass */
    ovt_barrier(P.img);
    ovt_submit();
    const std::vector<uint8_t> out = ovt_read(P, W, H);
    unsigned composited = 0, kept = 0, worst = 0;
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++) {
            const size_t i = ((size_t)y * W + x) * 4;
            const bool inside = x >= rect[0] && x < rect[2] && y >= rect[1] && y < rect[3];
            const uint8_t a = ui[i + 3];
            if (!inside || a == 0) {
                assert(!std::memcmp(&out[i], &pic[i], 4));   /* untouched, byte for byte */
                kept++;
                continue;
            }
            assert(out[i + 3] == pic[i + 3]);                 /* the picture's alpha is kept */
            for (int c = 0; c < 3; c++) {
                const double want = std::fmin(1.0, ui[i + c] / 255.0 + pic[i + c] / 255.0 * (1.0 - a / 255.0)) * 255.0;
                const unsigned d = (unsigned)std::fabs(out[i + c] - want + 0.0);
                if (d > worst) worst = d;
                assert(std::fabs(out[i + c] - want) <= 1.0);
            }
            composited++;
        }
    std::printf("composite %ux%u rect (%u,%u)-(%u,%u)%s: %u texels composited, %u kept byte-identical, worst error %u/255\n",
                W, H, rect[0], rect[1], rect[2], rect[3], transparent ? " transparent UI" : "", composited, kept, worst);
    if (transparent) assert(composited == 0);
    else assert(composited + kept == W * H && (W * H == 1 || (composited > 0 && kept > 0)));
    ovt_free(pass); ovt_free(P); ovt_free(U); ovt_free(R);
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (!bindings_ok()) { std::fputs("overlay composite bindings do not match the backend's layout (0 storage, 1 ui, 2 rect)\n", stderr); return 1; }
    ovt_init();
    const uint32_t partial[4] = {5, 3, 37, 21};    /* an offset rectangle, not a multiple of the 8x8 group */
    const uint32_t full[4] = {0, 0, 64, 40};
    const uint32_t edge[4] = {57, 33, 64, 40};     /* bottom-right corner, partial groups */
    run_case(64, 40, partial, false);
    run_case(64, 40, full, false);
    run_case(64, 40, edge, false);
    run_case(64, 40, full, true);
    run_case(1, 1, full, false);                   /* rect larger than the image: clamped by the host, harmless here */
    ovt_done();
    std::puts("Overlay composite shader: premultiplied over inside the rectangle, everything else byte-identical, bindings 0/1/2.");
    return 0;
}
