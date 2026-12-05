// jpgdec_hle.cpp -- WKC local (2026-11-25): cellJpgDec the way RPCS3 answers it.
//
// The SDK's libs/codec/cellJpgDec.c declares the guest structs with the wrong layout (an inline
// 1 KB fileName where the PS3 has a 4-byte pointer, InParam fields in the wrong order), so for a
// BUFFER source it read streamPtr/streamSize from the wrong offsets and never decoded anything.
// GeoNet's pictures (HomePage top image, HomeTown/diorama image, guild image, portraits) are JFIF
// JPEGs served inline by the CGI server, so every one of them showed the red X on the PC version
// while RPCS3 showed them. RPCS3 runs Sony's real libjpgdec.sprx by default (sys_prx.cpp g_prx_list:
// libjpgdec 0 = LLE), so the behaviour followed here is the firmware's: proper RGB/RGBA/ARGB rows,
// alpha = InParam outputColorAlpha; the handle bookkeeping follows RPCS3's HLE cellJpgDec.cpp.
// These ctx handlers win over the SDK's generic table entries.
//
// Guest layouts (big-endian, from RPCS3 cellJpgDec.h):
//   CellJpgDecSrc      srcSelect@0 fileName*@4 fileOffset u64@8 fileSize@16 streamPtr@20
//                      streamSize@24 spuThreadEnable@28
//   CellJpgDecInParam  commandPtr@0 downScale@4 method@8 outputMode@12 outputColorSpace@16 alpha u8@20
//   CellJpgDecOutParam outputWidthByte u64@0 width@8 height@12 components@16 mode@20 colorSpace@24
//                      downScale@28 useMemorySpace@32
//   CellJpgDecInfo     width@0 height@4 numComponents@8 colorSpace@12
//   CellJpgDecDataCtrlParam outputBytesPerLine u64@0;  CellJpgDecDataOutInfo mean f32@0 lines@4 status@8
#include "ppu_recomp.h"
#include "ps3emu/nid.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

extern "C" {
extern uint8_t* vm_base;
void ps3_hle_register_ctx(uint32_t, const char*, void (*)(ppu_context*));
int cellfs_translate_path(const char* ps3_path, char* host_buf, size_t buf_size);
int stbi_info_from_memory(const unsigned char* buffer, int len, int* x, int* y, int* comp);
unsigned char* stbi_load_from_memory(const unsigned char* buffer, int len, int* x, int* y, int* comp, int req_comp);
void stbi_image_free(void* retval_from_stbi_load);
}

namespace {
constexpr uint32_t err_header = 0x80611101, err_stream_format = 0x80611102, err_arg = 0x80611103,
                   err_fatal = 0x80611106, err_open_file = 0x80611107;
constexpr uint32_t src_file = 0, src_buffer = 1;
constexpr uint32_t cs_grayscale = 1, cs_rgb = 2, cs_ycbcr = 3, cs_rgba = 10, cs_upsample = 11,
                   cs_argb = 20, cs_gray_rgba = 40, cs_gray_argb = 41;

uint32_t r32(uint32_t a) { const uint8_t* p = vm_base + a; return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint64_t r64(uint32_t a) { return uint64_t(r32(a)) << 32 | r32(a + 4); }
void w32(uint32_t a, uint32_t v) { for (unsigned i = 0; i < 4; ++i) vm_base[a + i] = uint8_t(v >> (24 - 8 * i)); }
void w64(uint32_t a, uint64_t v) { w32(a, uint32_t(v >> 32)); w32(a + 4, uint32_t(v)); }
uint32_t arg(ppu_context* c, unsigned i) { return uint32_t(c->gpr[3 + i]); }
void result(ppu_context* c, uint32_t v) { c->gpr[3] = uint64_t(int64_t(int32_t(v))); }

struct Sub {
    bool used = false;
    uint32_t select = 0, stream = 0;
    std::vector<uint8_t> file;          // FILE source: the whole file, read at open
    uint64_t size = 0;
    uint32_t width = 0, height = 0, components = 3;
    uint32_t out_mode = 0, out_space = 0;
    uint8_t alpha = 0xFF;
};
std::mutex mutex;
Sub subs[1024];                         // ids 1..1023, like RPCS3's idm range

Sub* sub_of(uint32_t id) { return id && id < 1024 && subs[id].used ? &subs[id] : nullptr; }
// The source bytes, copied (RPCS3 copies too: the game may reuse its stream buffer afterwards).
std::vector<uint8_t> bytes_of(const Sub& s) {
    if (s.select == src_buffer) return std::vector<uint8_t>(vm_base + s.stream, vm_base + s.stream + s.size);
    if (s.select == src_file) return s.file;
    return std::vector<uint8_t>(size_t(s.size), 0);
}

void jpg_create(ppu_context* c) { result(c, 0); }
void jpg_destroy(ppu_context* c) { result(c, 0); }

// cellJpgDecOpen(mainHandle, u32* subHandle, const CellJpgDecSrc* src, CellJpgDecOpnInfo* openInfo)
void jpg_open(ppu_context* c) {
    const uint32_t out = arg(c, 1), src = arg(c, 2);
    if (!out || !src) { result(c, err_arg); return; }
    Sub s; s.used = true;
    s.select = r32(src);
    if (s.select == src_buffer) { s.stream = r32(src + 20); s.size = r32(src + 24); }
    else if (s.select == src_file) {
        std::string name;
        for (uint32_t p = r32(src + 4); p && vm_base[p] && name.size() < 1024; ++p) name.push_back(char(vm_base[p]));
        char host[1024];
        if (cellfs_translate_path(name.c_str(), host, sizeof host) != 0) { result(c, err_open_file); return; }
        FILE* f = std::fopen(host, "rb");
        if (!f) { result(c, err_open_file); return; }
        std::fseek(f, 0, SEEK_END); const long n = std::ftell(f); std::fseek(f, 0, SEEK_SET);
        s.file.resize(n > 0 ? size_t(n) : 0);
        if (n > 0 && std::fread(s.file.data(), 1, s.file.size(), f) != s.file.size()) s.file.clear();
        std::fclose(f);
        s.size = s.file.size();
    }
    std::lock_guard<std::mutex> lock(mutex);
    for (uint32_t id = 1; id < 1024; ++id)
        if (!subs[id].used) { subs[id] = std::move(s); w32(out, id); result(c, 0); return; }
    result(c, err_fatal);
}

void jpg_close(ppu_context* c) {
    std::lock_guard<std::mutex> lock(mutex);
    Sub* s = sub_of(arg(c, 1));
    if (!s) { result(c, err_fatal); return; }
    *s = Sub{};
    result(c, 0);
}

// cellJpgDecReadHeader(mainHandle, subHandle, CellJpgDecInfo* info): walk the markers to SOF0,
// exactly as RPCS3 does (JFIF required; numComponents reported as 3, colour space RGB).
void jpg_read_header(ppu_context* c) {
    std::lock_guard<std::mutex> lock(mutex);
    Sub* s = sub_of(arg(c, 1));
    if (!s) { result(c, err_fatal); return; }
    const std::vector<uint8_t> b = bytes_of(*s);
    int w = 0, h = 0, comp = 0;
    if (b.size() < 4 || b[0] != 0xFF || b[1] != 0xD8 ||
        !stbi_info_from_memory(b.data(), int(b.size()), &w, &h, &comp)) { result(c, err_header); return; }
    s->width = uint32_t(w); s->height = uint32_t(h);
    s->components = comp == 1 ? 1 : 3;
    // Colour space reported as RPCS3's HLE does (RGB, or grayscale for a 1-component file).
    if (const uint32_t info = arg(c, 2)) {
        w32(info, s->width); w32(info + 4, s->height); w32(info + 8, s->components);
        w32(info + 12, s->components == 1 ? cs_grayscale : cs_rgb);
    }
    printf("[jpgdec] header %ux%u, %u components (%zu bytes)\n", s->width, s->height, s->components, b.size());
    result(c, 0);
}

// cellJpgDecSetParameter(mainHandle, subHandle, const CellJpgDecInParam*, CellJpgDecOutParam*)
void jpg_set_parameter(ppu_context* c) {
    std::lock_guard<std::mutex> lock(mutex);
    Sub* s = sub_of(arg(c, 1));
    const uint32_t in = arg(c, 2), out = arg(c, 3);
    if (!s) { result(c, err_fatal); return; }
    if (!in) { result(c, err_arg); return; }
    const uint32_t space = r32(in + 16);
    uint32_t comps;
    switch (space) {
    case cs_grayscale: comps = 1; break;
    case cs_rgb: case cs_ycbcr: comps = 3; break;
    case cs_upsample: comps = s->components; break;
    case cs_rgba: case cs_argb: case cs_gray_rgba: case cs_gray_argb: comps = 4; break;
    default: result(c, err_arg); return;
    }
    s->out_space = space;
    s->out_mode = r32(in + 12);
    s->alpha = vm_base[in + 20];                         // outputColorAlpha
    if (out) {
        w64(out, uint64_t(s->width) * s->components);
        w32(out + 8, s->width); w32(out + 12, s->height); w32(out + 16, comps);
        w32(out + 20, s->out_mode); w32(out + 24, space); w32(out + 28, r32(in + 4)); w32(out + 32, 0);
    }
    result(c, 0);
}

// cellJpgDecDecodeData(mainHandle, subHandle, u8* data, const CellJpgDecDataCtrlParam*, CellJpgDecDataOutInfo*)
void jpg_decode_data(ppu_context* c) {
    const uint32_t data = arg(c, 2), ctrl = arg(c, 3), info = arg(c, 4);
    if (info) w32(info + 8, 1);                          // CELL_JPGDEC_DEC_STATUS_STOP until done
    std::vector<uint8_t> src; uint32_t space, mode; uint8_t alpha;
    {
        std::lock_guard<std::mutex> lock(mutex);
        Sub* s = sub_of(arg(c, 1));
        if (!s) { result(c, err_fatal); return; }
        src = bytes_of(*s); space = s->out_space; mode = s->out_mode; alpha = s->alpha;
    }
    int width = 0, height = 0, actual = 0;
    unsigned char* image = stbi_load_from_memory(src.data(), int(src.size()), &width, &height, &actual, 4);
    if (!image) { printf("[jpgdec] stream format error (%zu bytes)\n", src.size()); result(c, err_stream_format); return; }
    const bool flip = mode == 1;                         // CELL_JPGDEC_BOTTOM_TO_TOP
    const int per_line = ctrl ? int(r64(ctrl)) : 0;
    size_t image_size = size_t(width) * height;
    switch (space) {
    case cs_rgb: case cs_rgba: case cs_argb: {
        // Sony's libjpgdec (what RPCS3 runs, LLE): RGB = 3 bytes a pixel; RGBA / ARGB = 4, the alpha
        // byte being the caller's InParam outputColorAlpha. A row is outputBytesPerLine apart (or
        // packed when that is 0 / too small).
        const int comps = space == cs_rgb ? 3 : 4;
        image_size *= comps;
        const int row = width * comps;
        const size_t pitch = per_line >= row ? size_t(per_line) : size_t(row);
        for (int y = 0; y < height; ++y) {
            const uint8_t* s = image + size_t(width) * 4 * (flip ? height - y - 1 : y);
            uint8_t* d = vm_base + data + size_t(y) * pitch;
            for (int x = 0; x < width; ++x, s += 4, d += comps) {
                if (space == cs_rgb) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; }
                else if (space == cs_rgba) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = alpha; }
                else { d[0] = alpha; d[1] = s[0]; d[2] = s[1]; d[3] = s[2]; }
            }
        }
        break;
    }
    case cs_grayscale: case cs_ycbcr: case cs_upsample: case cs_gray_rgba: case cs_gray_argb:
        printf("[jpgdec] unsupported colour space %u (as in RPCS3)\n", space);
        break;
    default:
        stbi_image_free(image); result(c, err_arg); return;
    }
    stbi_image_free(image);
    if (info) {
        w32(info + 8, 0);                                // CELL_JPGDEC_DEC_STATUS_FINISH
        if (per_line) w32(info + 4, uint32_t(image_size / uint64_t(per_line)));
    }
    result(c, 0);
}
}  // namespace

extern "C" void wkc2_register_jpgdec(void) {
    struct Binding { const char* name; void (*fn)(ppu_context*); };
    const Binding bindings[] = {
        {"cellJpgDecCreate", jpg_create}, {"cellJpgDecDestroy", jpg_destroy},
        {"cellJpgDecOpen", jpg_open}, {"cellJpgDecClose", jpg_close},
        {"cellJpgDecReadHeader", jpg_read_header}, {"cellJpgDecSetParameter", jpg_set_parameter},
        {"cellJpgDecDecodeData", jpg_decode_data},
    };
    for (const auto& b : bindings) ps3_hle_register_ctx(ps3_compute_nid(b.name), b.name, b.fn);
}
