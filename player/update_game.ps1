# update_game.ps1 -- started by the sign-in window's "Update now..." (installed as <game folder>\system\update_game.ps1).
# Waits for the game to close, downloads the release's source from GitHub into the player's build folder
# (<build folder>\source\<tag>), rebuilds the game with the same build folder and installs it into the game folder.
# Saves and settings in the game folder are kept; the previous exe stays as backups\WKC2Native.previous.exe.
param([Parameter(Mandatory = $true)][string]$GameFolder, [Parameter(Mandatory = $true)][string]$Repo,
      [Parameter(Mandatory = $true)][string]$Tag, [Parameter(Mandatory = $true)][string]$ZipUrl)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'   # Invoke-WebRequest / Expand-Archive are very slow with the progress bar
# The game starts this script, so its player-mode settings (WKC2_PLAYER_MODE, WKC2_DISCARD_LOGS, PS3_VFS_ROOT, RSX_/GCM_ ...)
# are in the environment -- and they make the build's regression checks fail (6 of them crash). Same prefixes as the game's
# own play_environment.cpp: none of them belongs in a build.
Get-ChildItem Env: | Where-Object { $_.Name -match '^(WKC_|WKC2_|SPU_|SPURS_|PPU_|RSX_|GCM_|PS3_|PS3RECOMP_|PAD_|CELLMARK_|YDKJ_|YZ_)' } |
    ForEach-Object { Remove-Item -LiteralPath "Env:$($_.Name)" }
$host.UI.RawUI.WindowTitle = "White Knight Chronicles II (PC) - Update to $Tag"
function Stop-Update([string]$why) {
    Write-Host ''; Write-Host $why -ForegroundColor Red
    Write-Host 'The game you had is still installed and works as before.'
    Read-Host 'Press Enter to close'; exit 1
}
try {
    if ($Tag -notmatch '^[A-Za-z0-9._-]+$') { Stop-Update "Not a release name: $Tag" }
    if ($Repo -notmatch '^[A-Za-z0-9._-]+/[A-Za-z0-9._-]+$') { Stop-Update "Not a GitHub repository: $Repo" }
    $ini = Join-Path $GameFolder 'system\build.ini'
    if (-not (Test-Path -LiteralPath $ini)) { Stop-Update 'This game folder has no system\build.ini. Run Setup again to update.' }
    $cfg = @{}
    foreach ($line in Get-Content -LiteralPath $ini) { if ($line -match '^\s*([^=#]+?)\s*=\s*(.*?)\s*$') { $cfg[$Matches[1]] = $Matches[2] } }
    $ws = $cfg['workspace']
    if (-not $ws -or -not (Test-Path -LiteralPath $ws)) { Stop-Update "The build folder ($ws) is gone. Run Setup again to update." }
    Write-Host "Updating White Knight Chronicles II (PC) from $($cfg['version']) to $Tag" -ForegroundColor Cyan
    Write-Host "  game folder:  $GameFolder"
    Write-Host "  build folder: $ws"
    Write-Host ''

    # ---- 1. the game must be closed (it closes itself after "Update now")
    $exe = Join-Path $GameFolder 'WKC2Native.exe'
    for ($i = 0; $i -lt 120; $i++) {
        if (-not (Get-Process WKC2Native -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe })) { break }
        if ($i -eq 0) { Write-Host 'Waiting for the game to close...' }
        Start-Sleep -Seconds 1
    }
    if (Get-Process WKC2Native -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe }) { Stop-Update 'The game is still running. Close it and press Update again.' }

    # ---- 2. the release's source (kept per release: <build folder>\source\<tag>)
    $src = Join-Path $ws "source\$Tag"
    if (-not (Test-Path -LiteralPath (Join-Path $src 'tools\build_v101.ps1'))) {
        $dl = Join-Path $ws 'downloads'
        New-Item -ItemType Directory -Force $dl | Out-Null
        $zip = Join-Path $dl "wkc2-pc-$Tag.zip"
        Write-Host "Downloading the $Tag source from GitHub ($Repo)..."
        Invoke-WebRequest -Uri $ZipUrl -OutFile "$zip.part" -UseBasicParsing -Headers @{ 'User-Agent' = 'WKC2-PC-Updater/1' }
        Move-Item -LiteralPath "$zip.part" -Destination $zip -Force
        Write-Host 'Unpacking...'
        $tmp = "$src.unpack"
        if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Recurse -Force }
        Expand-Archive -LiteralPath $zip -DestinationPath $tmp
        $inside = @(Get-ChildItem -LiteralPath $tmp)
        $root = if ($inside.Count -eq 1 -and $inside[0].PSIsContainer) { $inside[0].FullName } else { $tmp }   # GitHub: one <owner>-<repo>-<commit> folder
        if (-not (Test-Path -LiteralPath (Join-Path $root 'tools\build_v101.ps1')) -or -not (Test-Path -LiteralPath (Join-Path $root 'release.json'))) {
            Stop-Update 'The download is not this project''s source.'
        }
        # the release's own version must be the tag, or the rebuilt game would offer the same update again for ever
        $relVersion = (Get-Content -LiteralPath (Join-Path $root 'release.json') -Raw | ConvertFrom-Json).version
        if ($relVersion -ne ($Tag -replace '^[vV]', '')) {
            Stop-Update "Release $Tag carries version $relVersion in its release.json -- the release needs fixing on GitHub."
        }
        New-Item -ItemType Directory -Force (Split-Path $src -Parent) | Out-Null
        Move-Item -LiteralPath $root -Destination $src
        if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Recurse -Force }
    }

    # ---- 3. build + install with the new source (same build folder: no big downloads again)
    Write-Host ''; Write-Host 'Checking the build tools...'
    & (Join-Path $src 'tools\prepare_workspace.ps1') -Workspace $ws
    Write-Host ''; Write-Host "Building $Tag (this takes a while)..."
    & (Join-Path $src 'tools\build_v101.ps1') -Workspace $ws -GameFolder $GameFolder -Regenerate
    Write-Host ''
    Write-Host "Finished: White Knight Chronicles II (PC) $Tag is installed. Start the game as usual." -ForegroundColor Green
    Read-Host 'Press Enter to close'
} catch {
    Stop-Update ('The update stopped: ' + $_.Exception.Message)
}
