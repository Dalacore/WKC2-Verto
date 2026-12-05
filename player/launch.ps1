# White Knight Chronicles II (PC) -- starts the game from this folder. Run it with "Play White Knight Chronicles II.bat".
# Same player settings as WK2D's player launcher, with every path inside this folder:
#   ..\WKC2Native.exe (settings + saves beside it)   ..\disc (the game disc + update 1.01)   EBOOT.elf   ffmpeg\ (movies)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (@(Get-Process -Name WKC2Native -ErrorAction SilentlyContinue).Count) { exit 1 }   # already running

$ff = Join-Path $PSScriptRoot 'ffmpeg'
$env:PATH = "$ff;$env:PATH"
$env:PS3RECOMP_FFMPEG_AVUTIL = (Get-ChildItem -LiteralPath $ff -Filter 'avutil-60-*.dll' | Select-Object -First 1).FullName
$env:PS3RECOMP_FFMPEG_AVCODEC = (Get-ChildItem -LiteralPath $ff -Filter 'avcodec-62-*.dll' | Select-Object -First 1).FullName

$env:PS3_VFS_ROOT = Join-Path $root 'disc'
$env:PS3_TITLE = 'White Knight Chronicles II'
$env:PS3RECOMP_VK_GUEST_PROGRAMS = '1'
$env:PS3RECOMP_VK_WINDOW = '1'
$env:PS3RECOMP_RSX_ENGINE = 'dispatch'
$env:WKC2_FLIP_ON_VBLANK = '1'
$env:GCM_FLIPCB_ONTICK = '1'
$env:GCM_SEMA_ACQUIRE = '1'
$env:RSX_ENGINE_ZTEX_GPU = '1'
$env:RSX_VK_PRESENT_MODE = 'mailbox'
$env:WKC2_GUEST_PRESENT_ONLY = '1'
$env:WKC_NATIVE_GEOMETRY_JOB = '1'
Remove-Item Env:WKC_GEOM_PIPELINE -ErrorAction SilentlyContinue
$env:WKC2_PLAYER_MODE = '1'
$env:WKC2_DISCARD_LOGS = '1'
$env:PS3_VERBOSE = '0'
$env:WKC2_SKIP_INTRO = '1'

$launch = New-Object System.Diagnostics.ProcessStartInfo
$launch.FileName = Join-Path $root 'WKC2Native.exe'
$launch.Arguments = '"' + (Join-Path $PSScriptRoot 'EBOOT.elf') + '"'
$launch.WorkingDirectory = $root          # saves and trophies go to <this folder>\gamedata
$launch.UseShellExecute = $false; $launch.CreateNoWindow = $true
$game = [System.Diagnostics.Process]::Start($launch); $null = $game.Handle
$game.WaitForExit(); exit $game.ExitCode
