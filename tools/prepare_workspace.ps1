# prepare_workspace.ps1 -- downloads the pinned toolchain pieces WK2D's scripts expect but do not fetch:
#   <workspace>\work\tools\llvm        Clang/LLVM 23.1.5 (official llvm-project release archive)
#   <workspace>\work\venv              Python environment with the tool packages (exact versions below)
#   <workspace>\work\deps\ps3recomp    PS3Recomp SDK at a2c20108 (WK2D's pin; the patches are applied by the build)
#   <workspace>\work\deps\DirectX-Headers  at 461ef513
# SDL2 / glslang / Vulkan-Headers (prepare-vulkan.ps1) and the FFmpeg headers (prepare_ffmpeg.py) are fetched by
# the build itself. Everything stays inside the workspace; nothing is installed system-wide. Safe to re-run.
#
# You install first (once): Git, Python 3.11+, CMake 3.20+, Ninja, and Visual Studio 2022 Build Tools with
# "Desktop development with C++" (MSVC + Windows 10/11 SDK).
param([Parameter(Mandatory = $true)][string]$Workspace)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'   # Invoke-WebRequest is very slow with the progress bar on
$work = Join-Path $Workspace 'work'
New-Item -ItemType Directory -Force (Join-Path $work 'tools'), (Join-Path $work 'deps'), (Join-Path $work 'downloads') | Out-Null

foreach ($tool in 'git', 'python', 'cmake', 'ninja') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { throw "Missing prerequisite: $tool (install it and make sure it is on PATH)" }
}
$pyver = [version](python -c "import sys; print('%d.%d' % sys.version_info[:2])")
if ($pyver -lt [version]'3.11') { throw "Python 3.11 or newer is needed (found $pyver)" }

# ---- 1. Clang / LLVM
$llvmVersion = '23.1.5'
$llvm = Join-Path $work 'tools\llvm'
if (-not (Test-Path (Join-Path $llvm 'bin\clang-cl.exe'))) {
    $name = "clang+llvm-$llvmVersion-x86_64-pc-windows-msvc"
    $archive = Join-Path $work "downloads\$name.tar.xz"
    if (-not (Test-Path $archive)) {
        Write-Output "Downloading LLVM $llvmVersion (about 900 MB)..."
        Invoke-WebRequest "https://github.com/llvm/llvm-project/releases/download/llvmorg-$llvmVersion/$name.tar.xz" -OutFile "$archive.part"
        Move-Item "$archive.part" $archive
    }
    Write-Output 'Unpacking LLVM (a few minutes)...'
    # Python's tarfile, not Windows' tar.exe: the tar.exe in Windows 10 has no built-in xz support and can hang
    # forever on a .tar.xz (GitHub issue #1). A half-unpacked folder from an earlier attempt is removed first.
    $partial = Join-Path $work "tools\$name"
    if (Test-Path $partial) { Remove-Item -Recurse -Force $partial }
    python (Join-Path $PSScriptRoot 'unpack_tar.py') $archive (Join-Path $work 'tools')
    if ($LASTEXITCODE -ne 0) { throw 'LLVM unpack failed (delete work\downloads\*.tar.xz and run the setup again if the download was cut short)' }
    Move-Item (Join-Path $work "tools\$name") $llvm
}
Write-Output ("Clang: " + (& (Join-Path $llvm 'bin\clang-cl.exe') --version | Select-Object -First 1))

# ---- 2. Python environment
$venvPython = Join-Path $work 'venv\Scripts\python.exe'
if (-not (Test-Path $venvPython)) {
    python -m venv (Join-Path $work 'venv')
    if ($LASTEXITCODE -ne 0) { throw 'python -m venv failed' }
}
& $venvPython -m pip install --disable-pip-version-check --quiet `
    'av==16.1.0' 'capstone==5.0.9' 'colorama==0.4.6' 'construct==2.10.70' 'pillow==13.0.0' `
    'pycryptodome==4.4.0' 'tabulate==0.10.0' 'tqdm==4.70.1'
if ($LASTEXITCODE -ne 0) { throw 'pip install failed' }
Write-Output 'Python environment ready.'

# ---- 3. pinned sources
function PinnedSource([string]$Directory, [string]$Url, [string]$Revision) {
    if (-not (Test-Path (Join-Path $Directory '.git'))) {
        New-Item -ItemType Directory -Force $Directory | Out-Null
        git -C $Directory init --quiet
        git -C $Directory remote add origin $Url
        git -C $Directory fetch --quiet --depth 1 origin $Revision
        if ($LASTEXITCODE -ne 0) { throw "fetch failed: $Url" }
        git -C $Directory -c core.autocrlf=false checkout --quiet --detach FETCH_HEAD
        if ($LASTEXITCODE -ne 0) { throw "checkout failed: $Url" }
    }
    if ((git -C $Directory rev-parse HEAD) -ne $Revision) { throw "$Directory is not at $Revision" }
    Write-Output "$(Split-Path $Directory -Leaf) at $($Revision.Substring(0, 8))"
}
PinnedSource (Join-Path $work 'deps\ps3recomp') 'https://github.com/sp00nznet/ps3recomp.git' 'a2c20108af45174dbb7d3e2f87f6acaaef09c6b4'
PinnedSource (Join-Path $work 'deps\DirectX-Headers') 'https://github.com/microsoft/DirectX-Headers.git' '461ef5138bd30922b44fbad77c4e47662812d2d5'
Write-Output "Workspace ready: $Workspace"
