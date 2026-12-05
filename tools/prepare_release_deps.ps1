# prepare_release_deps.ps1 -- SDL2 + glslang built against the RELEASE C runtime (/MD), installed into
# <workspace>\work\deps\vulkan-prefix-rel. WK2D's prepare-vulkan.ps1 builds them with /MDd to match its
# Debug-ABI game build; a Release (/MD) game build cannot link those (CRT + C++ iterator ABI).
# Same pinned sources (work\deps\SDL2, work\deps\glslang, fetched by prepare-vulkan.ps1); separate build
# and install directories. Skips itself when the prefix is already complete.
param([Parameter(Mandatory = $true)][string]$Workspace, [int]$Jobs = [Environment]::ProcessorCount)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\windows-env.ps1" -Workspace $Workspace
$deps = Join-Path $Workspace 'work\deps'
$prefix = Join-Path $deps 'vulkan-prefix-rel'
if ((Test-Path "$prefix\lib\SDL2-static.lib") -and (Test-Path "$prefix\lib\glslang.lib")) {
    Write-Output "Release dependencies already built: $prefix"; return
}
function BuildDependency([string]$Source, [string]$Build, [string[]]$Options) {
    cmake -S $Source -B $Build -G Ninja -DCMAKE_BUILD_TYPE=Release `
        -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl `
        -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL `
        "-DCMAKE_INSTALL_PREFIX=$prefix" @Options
    if ($LASTEXITCODE -ne 0) { throw "configure failed: $Source" }
    cmake --build $Build -j $Jobs
    if ($LASTEXITCODE -ne 0) { throw "build failed: $Source" }
    cmake --install $Build
    if ($LASTEXITCODE -ne 0) { throw "install failed: $Source" }
}
BuildDependency "$deps\SDL2" (Join-Path $Workspace 'work\build\sdl2-rel') @('-DSDL_SHARED=OFF', '-DSDL_STATIC=ON', '-DSDL_TEST=OFF')
BuildDependency "$deps\glslang" (Join-Path $Workspace 'work\build\glslang-rel') @(
    '-DBUILD_SHARED_LIBS=OFF', '-DENABLE_OPT=ON', '-DENABLE_GLSLANG_BINARIES=OFF',
    '-DGLSLANG_TESTS=OFF', '-DSPIRV_SKIP_TESTS=ON', '-DSPIRV_SKIP_EXECUTABLES=ON',
    '-DSPIRV_WERROR=OFF', '-DALLOW_EXTERNAL_SPIRV_TOOLS=OFF')
Write-Output "Release dependencies ready: $prefix"
