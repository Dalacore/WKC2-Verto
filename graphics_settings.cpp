#include "graphics_settings.h"
#include <array>
#include <charconv>
#include <fstream>
#include <iterator>
#include <mutex>
#include <system_error>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace wkc {
namespace {
using Member = unsigned GraphicsSettings::*;
constexpr std::array<Member, 21> members = {
    &GraphicsSettings::window_mode, &GraphicsSettings::output_resolution,
    &GraphicsSettings::vsync, &GraphicsSettings::anisotropy, &GraphicsSettings::frame_limit,
    &GraphicsSettings::world_distance, &GraphicsSettings::npc_distance,
    &GraphicsSettings::distance_fog, &GraphicsSettings::fps_counter,
    &GraphicsSettings::anti_aliasing, &GraphicsSettings::renderer,
    &GraphicsSettings::internal_resolution, &GraphicsSettings::sharpening,
    &GraphicsSettings::shadow_quality, &GraphicsSettings::background_blur,
    &GraphicsSettings::effects_resolution, &GraphicsSettings::brightness, &GraphicsSettings::bloom,
    &GraphicsSettings::hdr, &GraphicsSettings::multisampling, &GraphicsSettings::field_of_view
};
constexpr const char* keys[] = {"window_mode", "output_resolution", "vsync", "anisotropy",
    "frame_limit", "world_distance", "npc_distance", "distance_fog", "fps_counter", "anti_aliasing", "renderer",
    "internal_resolution", "sharpening", "shadow_quality", "background_blur",
    "effects_resolution", "brightness", "bloom", "hdr", "multisampling", "field_of_view"};
constexpr const char* labels[] = {"Window Mode", "Output Resolution", "VSync",
    "Anisotropic Filtering", "Frame Rate Limit", "World Distance",
    "NPC Distance", "Distance Fog", "FPS Counter", "Anti-Aliasing", "Graphics API",
    "Internal Resolution", "Sharpening", "Shadow Quality", "Background Blur",
    "Effects Resolution", "Brightness", "Bloom", "HDR Output", "Multisampling", "Field of View"};
constexpr const char* modes[] = {"Windowed", "Borderless", "Fullscreen"};
constexpr const char* resolutions[] = {"720p", "1080p", "1440p", "2160p"};
constexpr const char* toggles[] = {"Off", "On"};
constexpr const char* syncs[] = {"Off", "On", "On (Strict)", "Adaptive"};
constexpr const char* counters[] = {"Off", "On", "Detailed"};
constexpr const char* filtering[] = {"Off", "2x", "4x", "8x", "16x"};
constexpr const char* rates[] = {"30", "40", "60"};
constexpr const char* aa[] = {"Off", "FXAA", "SMAA"};
constexpr const char* backends[] = {"Vulkan", "DirectX 12"};
constexpr const char* distances[] = {"Original", "1.5x", "2x", "3x"};
constexpr const char* npc_distances[] = {"Original", "1.5x", "2x"};
constexpr const char* views[] = {"45 (Original)", "50", "55", "60", "65", "70"};
constexpr const char* fog[] = {"Original", "Reduced", "Off"};
constexpr const char* internal[] = {"720p (Original)", "1440p (2x)", "2160p (3x)", "2880p (4x SSAA)", "4320p (6x SSAA)"};
constexpr const char* sharpen[] = {"Off", "Low", "Medium"};
constexpr const char* effects[] = {"Scaled", "Native (Original)"};
constexpr const char* glow[] = {"Original", "Reduced", "Off"};
constexpr const char* hdrs[] = {"Off", "On", "Vivid"};
constexpr const char* levels[] = {"-4", "-3", "-2", "-1", "0", "+1", "+2", "+3", "+4"};
constexpr const char* shadows[] = {"Original", "High (2x)"};
constexpr const char* blur[] = {"On (Original)", "Off"};
constexpr const char* msaa[] = {"Off", "2x", "4x", "8x"};
struct Choices { const char* const* names; unsigned count; };
constexpr Choices choices[] = {{modes,3}, {resolutions,4}, {syncs,4}, {filtering,5},
    {rates,3}, {distances,4}, {npc_distances,3}, {fog,3}, {counters,3}, {aa,3}, {backends,2}, {internal,5},
    {sharpen,3}, {shadows,2}, {blur,2}, {effects,2}, {levels,9}, {glow,3}, {hdrs,3}, {msaa,4}, {views,6}};
std::mutex settings_mutex;
GraphicsSettings active;
unsigned active_renderer;
std::filesystem::path settings_path;
unsigned active_internal;
unsigned active_shadow;
unsigned active_effects;
unsigned active_msaa;
int active_hd = -1;
std::filesystem::path hd_path() { return settings_path.parent_path() / "hd-settings.ini"; }
// textures=<n> from hd-settings.ini; -1 when the file is missing.
int hd_read(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary); if (!f) return -1;
    std::string line; int value = 0;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("textures=", 0) == 0) value = line.size() > 9 && line[9] == '1' ? 1 : 0;
    }
    return value;
}
bool valid(GraphicsOption o) { return unsigned(o) < members.size(); }
}
unsigned graphics_choice_count(GraphicsOption o) { return valid(o) ? choices[unsigned(o)].count : 0; }
const char* graphics_option_label(GraphicsOption o) { return valid(o) ? labels[unsigned(o)] : ""; }
const char* graphics_choice_label(GraphicsOption o, unsigned v) {
    return valid(o) && v < graphics_choice_count(o) ? choices[unsigned(o)].names[v] : "";
}
unsigned graphics_value(const GraphicsSettings& s, GraphicsOption o) { return valid(o) ? s.*members[unsigned(o)] : 0; }
bool graphics_set(GraphicsSettings& s, GraphicsOption o, unsigned v) {
    if (!valid(o) || v >= graphics_choice_count(o)) return false;
    s.*members[unsigned(o)] = v; return true;
}
bool graphics_cycle(GraphicsSettings& s, GraphicsOption o, int direction) {
    const unsigned count = graphics_choice_count(o);
    if (!count || (direction != 1 && direction != -1)) return false;
    return graphics_set(s, o, (graphics_value(s,o) + (direction > 0 ? 1 : count-1)) % count);
}
unsigned graphics_frame_limit(const GraphicsSettings& s) {
    constexpr unsigned limits[] = {30,40,60};
    return s.frame_limit < 3 ? limits[s.frame_limit] : 30;
}
double graphics_vblank_period_ms(const GraphicsSettings& s) {
    const auto limit=graphics_frame_limit(s);
    return limit==30 ? 1000.0*1001.0/60000.0 : 500.0/limit;
}
std::string graphics_serialize(const GraphicsSettings& s) {
    std::string result = "version=1\n";
    for (unsigned i=0; i<members.size(); ++i)
        result += std::string(keys[i]) + "=" + std::to_string(s.*members[i]) + "\n";
    return result;
}
bool graphics_parse(const std::string& text, GraphicsSettings& result) {
    if (text.size() > 4096) return false;
    GraphicsSettings parsed;
    unsigned seen = 0; bool version = false; size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n',start); if (end == std::string::npos) end = text.size();
        std::string line = text.substr(start,end-start); start = end+1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        const auto equal = line.find('='); if (equal == std::string::npos) return false;
        unsigned value = 0; const char* first = line.data()+equal+1;
        const auto number = std::from_chars(first,line.data()+line.size(),value);
        if (number.ec != std::errc{} || number.ptr != line.data()+line.size()) return false;
        const auto key = line.substr(0,equal);
        if (key == "version") { if (version || value != 1) return false; version = true; continue; }
        unsigned i=0; while (i<members.size() && key != keys[i]) ++i;
        // 120, 144 and Unlocked (3-5) were removed: they read as 60.
        if (i == unsigned(GraphicsOption::frame_limit) && value >= 3 && value <= 5) value = 2;
        if (i == members.size() || (seen & (1u<<i)) || !graphics_set(parsed,GraphicsOption(i),value)) return false;
        seen |= 1u<<i;
    }
    if (!version) return false;
    result = parsed; return true;
}
bool graphics_load(const std::filesystem::path& path, GraphicsSettings& result) {
    std::ifstream f(path,std::ios::binary); if (!f) return false;
    std::string text(4097,'\0'); f.read(text.data(),text.size()); text.resize(size_t(f.gcount()));
    return graphics_parse(text,result);
}
bool graphics_save(const std::filesystem::path& path, const GraphicsSettings& settings) {
    for (unsigned i=0;i<members.size();++i)
        if (graphics_value(settings,GraphicsOption(i)) >= graphics_choice_count(GraphicsOption(i))) return false;
    auto temporary = path; temporary += ".tmp";
    { std::ofstream f(temporary,std::ios::binary|std::ios::trunc); if (!f) return false;
      f << graphics_serialize(settings); f.flush(); if (!f) return false; }
#ifdef _WIN32
    return MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH) != FALSE;
#else
    std::error_code error; std::filesystem::rename(temporary,path,error); return !error;
#endif
}
unsigned graphics_active_renderer() { std::lock_guard lock(settings_mutex); return active_renderer; }
unsigned graphics_active_internal_resolution() { std::lock_guard lock(settings_mutex); return active_internal; }
unsigned graphics_active_shadow_quality() { std::lock_guard lock(settings_mutex); return active_shadow; }
unsigned graphics_active_effects_resolution() { std::lock_guard lock(settings_mutex); return active_effects; }
unsigned graphics_active_multisampling() { std::lock_guard lock(settings_mutex); return active_msaa; }
void graphics_use_vulkan_fallback() { std::lock_guard lock(settings_mutex); active_renderer = 0; }
struct Preset { unsigned internal, aa, anisotropy, shadow, msaa; };
// High: native 4K with 4x MSAA (measured free on an RTX 4090: the game is CPU-bound) and High shadows
// (4K shows the original shadow map's texels as dark specks on faces). Ultra's 6x supersampling is
// already smoother than MSAA, which would only cost there.
constexpr Preset presets[5] = {{0,0,0,0,0}, {0,0,0,0,0}, {1,2,4,0,0}, {2,2,4,1,2}, {4,0,4,1,0}};
constexpr const char* preset_names[5] = {"Custom", "Original", "Balanced", "High", "Ultra"};
unsigned graphics_preset_of(const GraphicsSettings& s) {
    for (unsigned p = 1; p < 5; ++p)
        if (s.internal_resolution == presets[p].internal && s.anti_aliasing == presets[p].aa &&
            s.anisotropy == presets[p].anisotropy && s.shadow_quality == presets[p].shadow &&
            s.multisampling == presets[p].msaa) return p;
    return 0;
}
const char* graphics_preset_label(unsigned p) { return p < 5 ? preset_names[p] : ""; }
static void preset_into(GraphicsSettings& s, unsigned p) {
    s.internal_resolution = presets[p].internal; s.anti_aliasing = presets[p].aa;
    s.anisotropy = presets[p].anisotropy; s.shadow_quality = presets[p].shadow;
    s.multisampling = presets[p].msaa;
}
bool graphics_apply_preset(unsigned p) {
    if (p < 1 || p > 4) return false;
    std::lock_guard lock(settings_mutex);
    auto candidate = active; preset_into(candidate, p);
    if (settings_path.empty() || !graphics_save(settings_path, candidate)) return false;
    active = candidate; return true;
}
bool graphics_first_run(unsigned p, unsigned output_resolution) {
    std::lock_guard lock(settings_mutex);
    auto candidate = active;
    if (p >= 1 && p <= 4) preset_into(candidate, p);
    candidate.window_mode = 1;   // borderless
    if (output_resolution < 4) candidate.output_resolution = output_resolution;
    if (settings_path.empty() || !graphics_save(settings_path, candidate)) return false;
    // A first start has nothing running yet: the restart-required values take effect now.
    active = candidate; active_internal = active.internal_resolution; active_shadow = active.shadow_quality;
    active_msaa = active.multisampling;
    return true;
}
bool graphics_reset() {
    std::lock_guard lock(settings_mutex);
    const GraphicsSettings defaults{};
    if (settings_path.empty() || !graphics_save(settings_path, defaults)) return false;
    active = defaults; return true;
}
int hd_textures_setting() { std::lock_guard lock(settings_mutex); return settings_path.empty() ? -1 : hd_read(hd_path()); }
int hd_textures_active() { std::lock_guard lock(settings_mutex); return active_hd; }
bool hd_textures_toggle() {
    std::lock_guard lock(settings_mutex);
    if (settings_path.empty()) return false;
    const auto path = hd_path();
    std::ifstream in(path, std::ios::binary); if (!in) return false;
    std::string text, line; bool found = false; int now = 0;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("textures=", 0) == 0) { now = line.size() > 9 && line[9] == '1'; line = now ? "textures=0" : "textures=1"; found = true; }
        text += line + "\n";
    }
    in.close();
    if (!found) text = "textures=1\n" + text;
    auto temporary = path; temporary += ".tmp";
    { std::ofstream f(temporary, std::ios::binary | std::ios::trunc); if (!f) return false; f << text; f.flush(); if (!f) return false; }
#ifdef _WIN32
    return MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
#else
    std::error_code error; std::filesystem::rename(temporary, path, error); return !error;
#endif
}
GraphicsSettings graphics_snapshot() { std::lock_guard lock(settings_mutex); return active; }
bool graphics_initialize(const std::filesystem::path& path) {
    std::lock_guard lock(settings_mutex); settings_path = path; active = {};
    const bool loaded = graphics_load(path,active); active_renderer=active.renderer; active_internal=active.internal_resolution;
    active_shadow=active.shadow_quality; active_effects=active.effects_resolution; active_msaa=active.multisampling;
    active_hd=hd_read(hd_path());
    return loaded;
}
bool graphics_change(GraphicsOption o, int direction) {
    std::lock_guard lock(settings_mutex);
    auto candidate = active;
    if (!graphics_cycle(candidate,o,direction) || settings_path.empty() || !graphics_save(settings_path,candidate)) return false;
    active = candidate; return true;
}
}
