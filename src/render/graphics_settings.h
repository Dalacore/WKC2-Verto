#pragma once
#include <cstdint>
#include <filesystem>
#include <string>

namespace wkc {
enum class GraphicsOption : unsigned {
    window_mode, output_resolution, vsync, anisotropy, frame_limit,
    world_distance, npc_distance, distance_fog, fps_counter, anti_aliasing, renderer,
    internal_resolution, sharpening, shadow_quality, background_blur, effects_resolution, brightness, bloom, hdr,
    multisampling, field_of_view, count
};
struct GraphicsSettings {
    unsigned window_mode = 0;       // windowed, borderless, fullscreen
    unsigned output_resolution = 0; // 720p, 1080p, 1440p, 2160p
    unsigned vsync = 1;             // off, on (mailbox), on strict (FIFO), adaptive (FIFO relaxed)
    unsigned anisotropy = 4;        // off, 2x, 4x, 8x, 16x (16x by default: free on every GPU)
    unsigned frame_limit = 0;       // 30, 40, 60
    unsigned world_distance = 0;    // original, 1.5x, 2x, 3x: map object reach + LOD band edges (live)
    unsigned npc_distance = 0;      // original (50 m), 1.5x, 2x: how far NPCs appear (live)
    unsigned distance_fog = 0;      // original, reduced, off
    unsigned fps_counter = 0;       // off, on, detailed (slowest frame)
    unsigned anti_aliasing = 0;     // off, FXAA, SMAA (SMAA: Vulkan)
    unsigned renderer = 0;          // Vulkan, DirectX 12 (restart required)
    unsigned internal_resolution = 0; // 720p, 1440p, 2160p, 2880p (4x SSAA), 4320p (6x SSAA); Vulkan, restart
    unsigned sharpening = 0;        // off, low, medium (Vulkan, live; only while the picture is upscaled)
    unsigned shadow_quality = 0;    // original, high (2x shadow map; Vulkan, restart required)
    unsigned background_blur = 0;   // on (original), off: the depth-of-field composite (Vulkan, live)
    unsigned effects_resolution = 0; // scaled, native: bloom/DOF buffers at the guest size (Vulkan, restart)
    unsigned brightness = 4;        // 0..8, 4 = the game's own (Vulkan, live)
    unsigned bloom = 0;             // original, reduced, off (Vulkan, live)
    unsigned hdr = 0;               // off, on, vivid (Vulkan, scRGB swapchain when the display offers HDR)
    unsigned multisampling = 0;     // off, 2x, 4x, 8x: MSAA of the 720p scene with smooth cut-out edges (Vulkan, restart)
    unsigned field_of_view = 0;     // 45 (original), 50, 55, 60, 65, 70 degrees vertical; gameplay cameras (live)
    bool operator==(const GraphicsSettings&) const = default;
};
unsigned graphics_choice_count(GraphicsOption option);
const char* graphics_option_label(GraphicsOption option);
const char* graphics_choice_label(GraphicsOption option, unsigned value);
unsigned graphics_value(const GraphicsSettings& settings, GraphicsOption option);
bool graphics_set(GraphicsSettings& settings, GraphicsOption option, unsigned value);
bool graphics_cycle(GraphicsSettings& settings, GraphicsOption option, int direction);
unsigned graphics_frame_limit(const GraphicsSettings& settings);
// Game time continues to use the wall clock.
double graphics_vblank_period_ms(const GraphicsSettings& settings);
std::string graphics_serialize(const GraphicsSettings& settings);
bool graphics_parse(const std::string& text, GraphicsSettings& settings);
bool graphics_load(const std::filesystem::path& path, GraphicsSettings& settings);
bool graphics_save(const std::filesystem::path& path, const GraphicsSettings& settings);
GraphicsSettings graphics_snapshot();
unsigned graphics_active_renderer();
// The internal resolution this run started with (0..2); the backend renders
// every target at graphics_internal_scale() x the guest size.
unsigned graphics_active_internal_resolution();
inline unsigned graphics_internal_scale(unsigned internal_resolution) {
    constexpr unsigned scales[] = {1, 2, 3, 4, 6};
    return internal_resolution < 5 ? scales[internal_resolution] : 1;
}
unsigned graphics_active_effects_resolution();
// The multisampling choice this run started with (restart required); graphics_msaa_samples maps it.
unsigned graphics_active_multisampling();
inline unsigned graphics_msaa_samples(unsigned multisampling) {
    constexpr unsigned samples[] = {1, 2, 4, 8};
    return multisampling < 4 ? samples[multisampling] : 1;
}
// The shadow quality this run started with (restart required).
unsigned graphics_active_shadow_quality();
// Every graphics setting back to its default, saved. HD textures are left alone.
bool graphics_reset();
// Presets: 0 = Custom (no match), 1 Original, 2 Balanced, 3 High, 4 Ultra. A preset sets internal
// resolution, anti-aliasing, anisotropic filtering, shadow quality and multisampling; the rest is left alone.
unsigned graphics_preset_of(const GraphicsSettings& settings);
const char* graphics_preset_label(unsigned preset);
bool graphics_apply_preset(unsigned preset);
// First start (no graphics-settings.ini yet): borderless at the desktop's size and a preset picked
// by the caller (from video memory), saved.
bool graphics_first_run(unsigned preset, unsigned output_resolution);
// DirectX 12 failed to start: this run uses Vulkan (the saved choice is kept).
void graphics_use_vulkan_fallback();
// HD textures live in hd-settings.ini next to the exe (the "HD Packs" switch writes it; the
// texture loader reads it once at start). -1 = no hd-settings.ini (no pack set up), else 0/1.
int hd_textures_setting();
int hd_textures_active();   // what this run started with
bool hd_textures_toggle();
// Returns false when there was no (valid) graphics-settings.ini to load.
bool graphics_initialize(const std::filesystem::path& path);
bool graphics_change(GraphicsOption option, int direction);
}
