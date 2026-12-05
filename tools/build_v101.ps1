# build_v101.ps1 -- build White Knight Chronicles II (PC) from YOUR decrypted BLUS30784 v01.01 (update 1.01)
# executable. Converts the game code (PPU + the 24 SPU programs), installs this project's hooks, applies the
# SDK patch stack (WK2D's 136 + patches 0137/0138), builds the Release game with the bundled PGO profile +
# ThinLTO, runs the regression checks, and (with -GameFolder) installs the game into a folder made by Setup.
#
#   .\tools\prepare_workspace.ps1 -Workspace D:\wkc2-work            # once: toolchain + pinned sources
#   .\tools\build_v101.ps1 -Workspace D:\wkc2-work -Elf <EBOOT.elf> -GameFolder "D:\Games\White Knight Chronicles II (PC)"
#
# -Elf         the decrypted v01.01 EBOOT.elf (default: <GameFolder>\system\EBOOT.elf, as Setup puts it there)
# -Regenerate  convert the game code again even if <workspace>\work\wkc2-generated-101 exists
# -NoPgo       plain Release build (no profile, no LTO) -- faster to build, a little slower to play
# -SkipTests   do not run the regression checks
param([Parameter(Mandatory = $true)][string]$Workspace, [string]$Elf = '', [string]$GameFolder = '',
      [switch]$Regenerate, [switch]$NoPgo, [switch]$SkipTests, [int]$Jobs = [Environment]::ProcessorCount)
$ErrorActionPreference = 'Stop'
$Workspace = (Resolve-Path $Workspace).Path
$project = (Resolve-Path "$PSScriptRoot/..").Path
. "$PSScriptRoot/windows-env.ps1" -Workspace $Workspace
$ErrorActionPreference = 'Stop'
$work = Join-Path $Workspace 'work'
$sdk = Join-Path $work 'deps/ps3recomp'
$python = Join-Path $work 'venv/Scripts/python.exe'
$analysis = Join-Path $work 'wkc2-analysis-101'
$generated = Join-Path $work 'wkc2-generated-101'
$ppu = Join-Path $generated 'ppu'
$spu = Join-Path $generated 'spu'
$images = Join-Path $analysis 'spu-images'
$map = Join-Path $project 'tools/map_v101.json'
$build = Join-Path $work 'build/wkc2-v101'
$expectedSdk = 'a2c20108af45174dbb7d3e2f87f6acaaef09c6b4'
$v101Sha = 'a88f20b429fa72996999b508b994ada1d9b85c6dccad43fdda9a0052953f9213'

function Invoke-CheckedPython {
    & $python @args
    if ($LASTEXITCODE -ne 0) { throw "Python step failed: $args" }
}
if (-not (Test-Path $python)) { throw "No Python environment in $work\venv -- run tools\prepare_workspace.ps1 first" }
if ((git -C $sdk rev-parse HEAD) -ne $expectedSdk) { throw 'SDK revision mismatch -- run tools\prepare_workspace.ps1 first' }

# ---- the executable
if (-not $Elf -and $GameFolder) { $Elf = Join-Path $GameFolder 'system\EBOOT.elf' }
if (-not $Elf) { throw 'Give -Elf <decrypted v01.01 EBOOT.elf> or -GameFolder <folder made by Setup>' }
if (-not (Test-Path $Elf)) { throw "Not found: $Elf" }
if ((Get-FileHash $Elf -Algorithm SHA256).Hash.ToLower() -ne $v101Sha) {
    throw "$Elf is not the decrypted BLUS30784 v01.01 executable (SHA-256 must be $v101Sha)"
}
# WK2D's analyzer names its outputs after the file (EBOOT.*), so work on a copy called EBOOT.elf
$inspection = Join-Path $work 'wkc2-inspection-101\PS3_GAME\USRDIR'
$workElf = Join-Path $inspection 'EBOOT.elf'
if (-not (Test-Path $workElf) -or (Get-FileHash $workElf -Algorithm SHA256).Hash.ToLower() -ne $v101Sha) {
    New-Item -ItemType Directory -Force $inspection | Out-Null
    Copy-Item -LiteralPath $Elf -Destination $workElf -Force
}
$Elf = $workElf

# ---- 1. SDK patch stack (WK2D's 0001-0136 + this project's 0137-0138)
Invoke-CheckedPython "$project/tools/apply_sdk_patches.py" --sdk $sdk --patches "$project/patches" --expected-commit $expectedSdk

# ---- 2. convert the game code (once; -Regenerate to redo)
if ($Regenerate -or -not (Test-Path (Join-Path $ppu 'ppu_recomp.h')) -or -not (Test-Path (Join-Path $spu 'spu_workloads.c'))) {
    foreach ($d in $analysis, $generated) { if (Test-Path $d) { Remove-Item -Recurse -Force $d } }
    Invoke-CheckedPython "$project/tools/analyze.py" --sdk $sdk --elf $Elf --output $analysis
    $meta = Get-Content "$analysis/summary.json" -Raw | ConvertFrom-Json
    Invoke-CheckedPython "$sdk/tools/ppu_lifter.py" $Elf --functions "$analysis/functions.bounded.json" --hle-stubs "$analysis/EBOOT.imports.json" --code-end $meta.code_end --chunk-lines 50000 --jobs $Jobs --output $ppu
    # update 1.01 carries the disc release's 24 SPU programs byte for byte (only their addresses moved)
    Invoke-CheckedPython "$project/tools/extract_spu_v101.py" --sdk $sdk --elf $Elf --images $images --python $python
    Invoke-CheckedPython "$project/tools/build_spu.py" --sdk $sdk --images $images --lifted $spu
}

# ---- 3. hooks (idempotent; WK2D's v01.00 installers run through the verified v01.00 -> v01.01 address map)
Invoke-CheckedPython "$project/tools/apply_native_geometry.py" $spu
Invoke-CheckedPython "$project/tools/apply_native_normals.py" $spu
Invoke-CheckedPython "$project/tools/apply_native_stream.py" $spu
Invoke-CheckedPython "$project/tools/apply_native_render_commands.py" $spu
Invoke-CheckedPython "$project/tools/apply_spu_direct_jumps.py" $spu
Invoke-CheckedPython "$project/tools/run_mapped.py" $map "$project/tools/apply_port_hooks.py" $ppu
Invoke-CheckedPython "$project/tools/run_mapped.py" $map "$project/tools/apply_diagnostics.py" $ppu
Invoke-CheckedPython "$project/tools/apply_v101_view_hooks.py" $ppu
Invoke-CheckedPython "$project/tools/apply_v101_input_hooks.py" $ppu
$m = Get-Content $map -Raw | ConvertFrom-Json
$alias = @"
// Generated by build_v101.ps1: v1.00 names used by WK2D's graphics_menu.cpp -> v1.01 functions.
#include "ppu_recomp.h"
void func_$($m.functions.'00048E54'.v101)(ppu_context*);
void func_$($m.functions.'0004EB10'.v101)(ppu_context*);
void func_00048E54(ppu_context* ctx) { func_$($m.functions.'00048E54'.v101)(ctx); }
void func_0004EB10(ppu_context* ctx) { func_$($m.functions.'0004EB10'.v101)(ctx); }
"@
Set-Content -Path (Join-Path $ppu 'wkc2_v100_aliases.cpp') -Value $alias -Encoding ascii

# ---- 4. dependencies (pinned; each step skips itself when done)
Invoke-CheckedPython "$project/tools/prepare_ffmpeg.py" (Join-Path $work 'deps')
. "$project/tools/media-env.ps1" -Workspace $Workspace
& "$project/tools/prepare-vulkan.ps1" -Workspace $Workspace -Jobs $Jobs
& "$project/tools/prepare_release_deps.ps1" -Workspace $Workspace -Jobs $Jobs
$ErrorActionPreference = 'Stop'

# ---- 5. the game (Release /MD; PGO + ThinLTO with the bundled profile unless -NoPgo)
$content = $m.data.'0134C544'.v101
$root = $m.data.'013539E4'.v101
$flags = "/w /arch:AVX2 /DWKC2_ADDR_CONTENT_MANAGER=0x$($content)u /DWKC2_ADDR_GAME_ROOT=0x$($root)u"
$linker = '/INCREMENTAL:NO /DEBUG /OPT:REF /OPT:ICF'
$profile = Join-Path $project 'pgo/wkc2.profdata'
if (-not $NoPgo -and (Test-Path $profile)) {
    $p = (Resolve-Path $profile).Path -replace '\\', '/'
    $flags += " /clang:-flto=thin /clang:-fprofile-instr-use=$p /clang:-Wno-profile-instr-unprofiled /clang:-Wno-profile-instr-out-of-date /clang:-Wno-backend-plugin"
    $linker += ' /opt:lldltojobs=all /lldltocache:' + ((Join-Path $work 'build/lto-cache') -replace '\\', '/')
    $build = Join-Path $work 'build/wkc2-v101-pgolto'
}
$ws = $Workspace -replace '\\', '/'
# an update builds from a new source folder (<workspace>\source\<tag>): CMake will not reuse a build folder made for another
# source folder, so its cache goes (the compiled objects stay; Ninja rebuilds what changed)
$cache = Join-Path $build 'CMakeCache.txt'
if (Test-Path $cache) {
    $was = (Select-String -LiteralPath $cache -Pattern '^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$' | Select-Object -First 1).Matches
    if ($was -and (($was[0].Groups[1].Value -replace '/', '\').TrimEnd('\') -ne $project.TrimEnd('\'))) {
        Write-Output "Source folder changed -- resetting the CMake cache in $build"
        Remove-Item -LiteralPath $cache -Force
        Remove-Item -LiteralPath (Join-Path $build 'CMakeFiles') -Recurse -Force -ErrorAction SilentlyContinue
    }
}
cmake -S $project -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release `
  '-DCMAKE_C_FLAGS_RELEASE=/MD /O2 /Ob2' '-DCMAKE_CXX_FLAGS_RELEASE=/MD /O2 /Ob2' "-DCMAKE_EXE_LINKER_FLAGS_RELEASE=$linker" `
  -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl `
  "-DCMAKE_C_FLAGS=$flags" "-DCMAKE_CXX_FLAGS=$flags" `
  "-DPS3RECOMP_DIR=$ws/work/deps/ps3recomp" "-DRECOMP_DIR=$($ppu -replace '\\', '/')" "-DSPU_DIR=$($spu -replace '\\', '/')" `
  "-DDIRECTX_HEADERS_DIR=$ws/work/deps/DirectX-Headers" "-DPython3_EXECUTABLE=$python" `
  -DPORT_ENABLE_SPU=ON -DWKC2_BUILD_TESTS=ON -DPS3RECOMP_FFMPEG_RUNTIME=ON `
  "-DPS3RECOMP_FFMPEG_INCLUDE_DIR=$ws/work/deps/ffmpeg-8.1" -DPS3RECOMP_RSX_VULKAN=ON `
  "-DCMAKE_PREFIX_PATH=$ws/work/deps/vulkan-prefix-rel" "-DPS3RECOMP_VULKAN_INCLUDE_DIR=$ws/work/deps/Vulkan-Headers/include"
if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed' }
cmake --build $build -j $Jobs
if ($LASTEXITCODE -ne 0) { throw 'Compilation failed' }
if (-not $SkipTests) {
    ctest --test-dir $build -j $Jobs --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw 'Regression checks failed' }
}
Write-Output "built: $build\WKC2Native.exe"

# ---- 6. install into the game folder
if ($GameFolder) {
    & "$project/player/install_game.ps1" -GameFolder $GameFolder -Build $build -Workspace $Workspace
    if (-not $?) { throw 'Install failed' }
}
