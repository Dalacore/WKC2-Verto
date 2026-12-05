# Project-local environment only. No registry or global PATH changes.
# Finds Clang in <workspace>\work\tools\llvm\bin and the NEWEST installed MSVC toolset and Windows 10/11 SDK
# (Visual Studio 2019 or 2022: Build Tools, Community, Professional or Enterprise). Override with
#   $env:WKC2_MSVC_ROOT   = '...\VC\Tools\MSVC\<version>'
#   $env:WKC2_WINSDK_VERSION = '10.0.xxxxx.0'
param([string]$Workspace = (Resolve-Path "$PSScriptRoot/../../.."))
$ErrorActionPreference = 'Stop'
$toolRoot = Join-Path $Workspace 'work/tools/llvm/bin'

function Find-MsvcRoot {
    if ($env:WKC2_MSVC_ROOT) { return $env:WKC2_MSVC_ROOT }
    $candidates = @()
    foreach ($pf in @(${env:ProgramFiles(x86)}, $env:ProgramFiles)) {
        if (-not $pf) { continue }
        foreach ($year in '2022', '2019') {
            foreach ($edition in 'BuildTools', 'Community', 'Professional', 'Enterprise') {
                $msvc = Join-Path $pf "Microsoft Visual Studio\$year\$edition\VC\Tools\MSVC"
                if (Test-Path -LiteralPath $msvc) {
                    $candidates += Get-ChildItem -LiteralPath $msvc -Directory |
                        Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'include') }
                }
            }
        }
    }
    $best = $candidates | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
    if (-not $best) { throw 'Missing build prerequisite: Visual Studio Build Tools with "Desktop development with C++" (MSVC)' }
    return $best.FullName
}

function Find-SdkVersion([string]$SdkRoot) {
    if ($env:WKC2_WINSDK_VERSION) { return $env:WKC2_WINSDK_VERSION }
    $best = Get-ChildItem -LiteralPath (Join-Path $SdkRoot 'Include') -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^10\.' -and (Test-Path -LiteralPath (Join-Path $_.FullName 'um')) } |
        Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
    if (-not $best) { throw 'Missing build prerequisite: Windows 10/11 SDK' }
    return $best.Name
}

$vcRoot = Find-MsvcRoot
$sdkRoot = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10'
$sdkVersion = Find-SdkVersion $sdkRoot
foreach ($required in @("$toolRoot/clang-cl.exe", "$vcRoot/include", "$sdkRoot/Include/$sdkVersion/um")) {
    if (-not (Test-Path -LiteralPath $required)) { throw "Missing build prerequisite: $required" }
}
$env:PATH = "$toolRoot;$Workspace/work/venv/Scripts;$vcRoot/bin/Hostx64/x64;$sdkRoot/bin/$sdkVersion/x64;$env:PATH"
$env:INCLUDE = "$vcRoot/include;$sdkRoot/Include/$sdkVersion/ucrt;$sdkRoot/Include/$sdkVersion/shared;$sdkRoot/Include/$sdkVersion/um;$sdkRoot/Include/$sdkVersion/winrt"
$env:LIB = "$vcRoot/lib/x64;$sdkRoot/Lib/$sdkVersion/ucrt/x64;$sdkRoot/Lib/$sdkVersion/um/x64"
$env:CC = 'clang-cl'
$env:CXX = 'clang-cl'
# Windows PowerShell 5.1: native tools' stderr warnings (CMake deprecation notices) become terminating
# errors under 'Stop'. The callers check $LASTEXITCODE and throw on real failures, so continue past
# stderr text here (PowerShell 7 behaves this way by default).
$ErrorActionPreference = 'Continue'
