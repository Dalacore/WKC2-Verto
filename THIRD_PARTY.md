# Third-party components

Added by SDK patch `patches/0137-wkc2-third-party.patch` (applied to the PS3Recomp SDK at build time):

| Component | Where (in the SDK) | Licence |
|---|---|---|
| Dear ImGui (core + SDL2 / Vulkan backends) | `third_party/imgui/` | MIT — `third_party/imgui/LICENSE.txt` |
| Roboto font | `third_party/fonts/roboto/` | SIL Open Font License 1.1 — `third_party/fonts/roboto/OFL.txt` |
| SMAA area / search textures | `libs/video/smaa_AreaTex.h`, `smaa_SearchTex.h` | MIT — header of each file |
| AMD FidelityFX FSR 1 + SMAA shaders (embedded HLSL) | `libs/video/rsx_post_vendor_hlsl.inc` | MIT — (c) 2021 Advanced Micro Devices; (c) 2013 Jorge Jimenez et al. |

Fetched at build time (not in this repository): LLVM/Clang, SDL2, glslang, SPIRV-Tools, SPIRV-Headers,
Vulkan-Headers, DirectX-Headers, FFmpeg headers, and the Python packages listed in `tools/prepare_workspace.ps1`
(PyAV provides the FFmpeg DLLs the game uses for movies). Each keeps its own licence.

The WK2D port and the PS3Recomp SDK are MIT licensed: `LICENSE`, `LICENSE.ps3recomp`.
