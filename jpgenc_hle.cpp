// jpgenc_hle.cpp -- WKC local (2026-11-25): cellJpgEnc for GeoNet picture uploads.
//
// RPCS3 runs Sony's libjpgenc.sprx (LLE), so on RPCS3 the game's HomeTown / HomePage pictures reach
// the server as real JPEGs. Here the six imports the game uses (QueryAttr, Open, WaitForInput,
// EncodePicture, WaitForOutput, GetStreamInfo, Close) were UNRESOLVED (NIDs 0x2AE79BE8.. in the
// analysis), answering CELL_OK and writing nothing -- an upload would have sent an empty stream.
// This encodes synchronously with stb_image_write (compiled into the SDK by cellPngEnc.c).
//
// Guest layouts, read from the game's own wrapper (func_000DE3DC open, func_000DDC48 encode,
// func_000DDEA0 / func_000DDC18) and Sony's libjpgenc API:
//   CellJpgEncConfig   maxWidth@0 maxHeight@4 encodeColorSpace@8 (game: 3) sampling@0xC enableSpu u8@0x10
//                      numOfSpus@0x14 @0x18
//   CellJpgEncAttr     memSize@0 cmdQueueDepth@4 versionUpper@8 versionLower@0xC
//   CellJpgEncResource memAddr@0 memSize@4 ppuThreadPriority@8 spuThreadPriority@0xC
//   CellJpgEncPicture  width@0 height@4 pitchWidth@8 pictureAddr@0xC userData u64@0x10
//   CellJpgEncEncodeParam  enableSpu u8@0 @4 (game: 0x1000) @8 @0xC quality@0x10 (game: 50) @0x14 @0x18
//   CellJpgEncOutputParam  location@0 (1 = buffer) streamFileName@4 streamAddr@8 limitSize@0xC
//   CellJpgEncStreamInfo   state@0 location@4 streamFileName@8 streamAddr@0xC limitSize@0x10
//                          streamSize@0x14 processedLine@0x18 userData u64@0x20
// The picture's pixel layout is not named anywhere the game passes, so it is read from the buffer:
// pitch / width gives bytes per pixel; with 4, the byte lane that is constant across the picture is
// alpha (lane 0 = ARGB, the RSX A8R8G8B8 order; lane 3 = RGBA). The first picture of a run is logged
// with that decision, and WKC_JPGENC_DUMP=<dir> also writes its raw bytes for checking.
#include "ppu_recomp.h"
#include "ps3emu/nid.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

extern "C" {
extern uint8_t* vm_base;
void ps3_hle_register_ctx(uint32_t, const char*, void (*)(ppu_context*));
typedef void stbi_write_func(void* context, void* data, int size);
int stbi_write_jpg_to_func(stbi_write_func* func, void* context, int x, int y, int comp, const void* data, int quality);
}

namespace {
constexpr uint32_t err_arg = 0x80611191, err_seq = 0x80611192, err_empty = 0x80611194,
                   err_fatal = 0x80611196, err_overflow = 0x806111A3;
uint32_t r32(uint32_t a) { const uint8_t* p = vm_base + a; return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint64_t r64(uint32_t a) { return uint64_t(r32(a)) << 32 | r32(a + 4); }
void w32(uint32_t a, uint32_t v) { for (unsigned i = 0; i < 4; ++i) vm_base[a + i] = uint8_t(v >> (24 - 8 * i)); }
void w64(uint32_t a, uint64_t v) { w32(a, uint32_t(v >> 32)); w32(a + 4, uint32_t(v)); }
uint32_t arg(ppu_context* c, unsigned i) { return uint32_t(c->gpr[3 + i]); }
void result(ppu_context* c, uint32_t v) { c->gpr[3] = uint64_t(int64_t(int32_t(v))); }

struct Encoder {
    bool used = false, pending = false;
    uint32_t color_space = 0;
    // the last stream (CellJpgEncStreamInfo)
    int32_t state = 0;
    uint32_t location = 0, file_name = 0, stream_addr = 0, limit = 0, size = 0, lines = 0;
    uint64_t user_data = 0;
};
std::mutex mutex;
Encoder encoders[8];                     // handles 1..7
bool logged_first = false;
Encoder* enc_of(uint32_t h) { return h && h < 8 && encoders[h].used ? &encoders[h] : nullptr; }

// cellJpgEncQueryAttr(const CellJpgEncConfig*, CellJpgEncAttr*)
void jpe_query_attr(ppu_context* c) {
    const uint32_t cfg = arg(c, 0), attr = arg(c, 1);
    if (!cfg || !attr) { result(c, err_arg); return; }
    w32(attr, 0x100);                    // memSize: the game allocates this for the encoder; ours needs none
    w32(attr + 4, 1);                    // cmdQueueDepth
    w32(attr + 8, 0); w32(attr + 12, 0);
    result(c, 0);
}
// cellJpgEncOpen(const CellJpgEncConfig*, const CellJpgEncResource*, CellJpgEncHandle*)
void jpe_open(ppu_context* c) {
    const uint32_t cfg = arg(c, 0), out = arg(c, 2);
    if (!cfg || !out) { result(c, err_arg); return; }
    std::lock_guard<std::mutex> lock(mutex);
    for (uint32_t h = 1; h < 8; ++h)
        if (!encoders[h].used) {
            encoders[h] = Encoder{}; encoders[h].used = true; encoders[h].color_space = r32(cfg + 8);
            w32(out, h); result(c, 0); return;
        }
    result(c, err_fatal);
}
void jpe_close(ppu_context* c) {
    std::lock_guard<std::mutex> lock(mutex);
    Encoder* e = enc_of(arg(c, 0));
    if (!e) { result(c, err_arg); return; }
    *e = Encoder{};
    result(c, 0);
}
void jpe_wait_for_input(ppu_context* c) {
    std::lock_guard<std::mutex> lock(mutex);
    result(c, enc_of(arg(c, 0)) ? 0 : err_arg);
}

struct Sink { std::vector<uint8_t> bytes; };
void sink_write(void* ctx, void* data, int size) {
    auto* s = static_cast<Sink*>(ctx);
    s->bytes.insert(s->bytes.end(), static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + size);
}

// cellJpgEncEncodePicture(handle, const CellJpgEncPicture*, const CellJpgEncEncodeParam*, const CellJpgEncOutputParam*)
extern "C" void wkc2_screenshot_readback(uint32_t source, uint32_t width, uint32_t height);
void jpe_encode_picture(ppu_context* c) {
    const uint32_t pic = arg(c, 1), prm = arg(c, 2), out = arg(c, 3);
    std::lock_guard<std::mutex> lock(mutex);
    Encoder* e = enc_of(arg(c, 0));
    if (!e || !pic || !out) { result(c, err_arg); return; }
    const uint32_t width = r32(pic), height = r32(pic + 4), pitch = r32(pic + 8), src = r32(pic + 12);
    const uint64_t user = r64(pic + 16);
    uint32_t quality = prm ? r32(prm + 16) : 75;
    if (quality < 1 || quality > 100) quality = 75;
    const uint32_t location = r32(out), file_name = r32(out + 4), dst = r32(out + 8), limit = r32(out + 12);
    if (!width || !height || !src || width > 4096 || height > 4096) { result(c, err_arg); return; }
    // The Crystal Camera hands over a render target in RSX local memory, which the renderer never
    // writes: read the GPU surface back first (no-op for main-memory pictures). graphics_readback.cpp.
    wkc2_screenshot_readback(src, width, height);
    // bytes per pixel from the pitch (bytes); a pitch equal to the width is taken as 4-byte pixels
    uint32_t bpp = pitch >= width * 4 ? 4 : pitch >= width * 3 ? 3 : 4;
    const uint32_t stride = pitch >= width * 3 ? pitch : width * bpp;
    // with 4 bytes, the alpha lane is the one that never changes
    int alpha_lane = 0;
    if (bpp == 4) {
        bool varies[4] = {};
        const uint8_t* first = vm_base + src;
        for (uint32_t y = 0; y < height; y += 7)
            for (uint32_t x = 0; x < width; x += 5)
                for (int l = 0; l < 4; ++l)
                    if (vm_base[src + y * stride + x * 4 + l] != first[l]) varies[l] = true;
        alpha_lane = !varies[0] ? 0 : !varies[3] ? 3 : 0;
    }
    std::vector<uint8_t> rgb(size_t(width) * height * 3);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* s = vm_base + src + size_t(y) * stride;
        uint8_t* d = rgb.data() + size_t(y) * width * 3;
        for (uint32_t x = 0; x < width; ++x, d += 3) {
            const uint8_t* p = s + size_t(x) * bpp;
            if (bpp == 3) { d[0] = p[0]; d[1] = p[1]; d[2] = p[2]; }
            else if (alpha_lane == 0) { d[0] = p[1]; d[1] = p[2]; d[2] = p[3]; }
            else { d[0] = p[0]; d[1] = p[1]; d[2] = p[2]; }
        }
    }
    if (!logged_first) {
        logged_first = true;
        printf("[jpgenc] first picture %ux%u pitch %u src 0x%08X -> %u bytes/pixel%s, config colour space %u, quality %u, "
               "output location %u limit %u\n", width, height, pitch, src, bpp,
               bpp == 4 ? (alpha_lane == 0 ? " ARGB" : " RGBA") : " RGB", e->color_space, quality, location, limit);
        if (const char* dir = std::getenv("WKC_JPGENC_DUMP"); dir && *dir) {
            const std::string base = std::string(dir) + "\\jpgenc_input_" + std::to_string(width) + "x" +
                                     std::to_string(height) + "_pitch" + std::to_string(pitch);
            if (FILE* f = std::fopen((base + ".raw").c_str(), "wb")) {
                std::fwrite(vm_base + src, 1, size_t(stride) * height, f); std::fclose(f);
            }
        }
    }
    Sink sink;
    if (!stbi_write_jpg_to_func(sink_write, &sink, int(width), int(height), 3, rgb.data(), int(quality))) {
        result(c, err_fatal); return;
    }
    e->location = location; e->file_name = file_name; e->stream_addr = dst; e->limit = limit;
    e->user_data = user; e->lines = height; e->pending = true;
    if (location == 1) {                 // CELL_JPGENC_LOCATION_BUFFER
        if (!dst || sink.bytes.size() > limit) {
            printf("[jpgenc] stream %zu bytes does not fit the %u-byte buffer\n", sink.bytes.size(), limit);
            e->state = int32_t(err_overflow); e->size = 0; result(c, 0); return;
        }
        memcpy(vm_base + dst, sink.bytes.data(), sink.bytes.size());
        e->size = uint32_t(sink.bytes.size()); e->state = 0;
    } else {
        printf("[jpgenc] file output is not supported (location %u)\n", location);
        e->state = int32_t(err_fatal); e->size = 0;
    }
    printf("[jpgenc] encoded %ux%u -> %u bytes (quality %u)\n", width, height, e->size, quality);
    result(c, 0);
}
// cellJpgEncWaitForOutput(handle, u32* streamInfoNum, bool wait)
void jpe_wait_for_output(ppu_context* c) {
    std::lock_guard<std::mutex> lock(mutex);
    Encoder* e = enc_of(arg(c, 0));
    if (!e) { result(c, err_arg); return; }
    if (const uint32_t n = arg(c, 1)) w32(n, e->pending ? 1 : 0);
    result(c, e->pending ? 0 : err_empty);
}
// cellJpgEncGetStreamInfo(handle, CellJpgEncStreamInfo*)
void jpe_get_stream_info(ppu_context* c) {
    std::lock_guard<std::mutex> lock(mutex);
    Encoder* e = enc_of(arg(c, 0));
    const uint32_t info = arg(c, 1);
    if (!e || !info) { result(c, err_arg); return; }
    if (!e->pending) { result(c, err_seq); return; }
    w32(info, uint32_t(e->state)); w32(info + 4, e->location); w32(info + 8, e->file_name);
    w32(info + 12, e->stream_addr); w32(info + 16, e->limit); w32(info + 20, e->size);
    w32(info + 24, e->lines); w32(info + 28, 0); w64(info + 32, e->user_data);
    e->pending = false;
    result(c, 0);
}
}  // namespace

extern "C" void wkc2_register_jpgenc(void) {
    struct Binding { const char* name; void (*fn)(ppu_context*); };
    const Binding bindings[] = {
        {"cellJpgEncQueryAttr", jpe_query_attr}, {"cellJpgEncOpen", jpe_open}, {"cellJpgEncClose", jpe_close},
        {"cellJpgEncWaitForInput", jpe_wait_for_input}, {"cellJpgEncEncodePicture", jpe_encode_picture},
        {"cellJpgEncWaitForOutput", jpe_wait_for_output}, {"cellJpgEncGetStreamInfo", jpe_get_stream_info},
    };
    for (const auto& b : bindings) ps3_hle_register_ctx(ps3_compute_nid(b.name), b.name, b.fn);
}
