# install_game.ps1 -- put a freshly built WKC2Native.exe into a game folder made by Setup, with its launcher,
# icon and the movie decoders (FFmpeg DLLs from the build workspace's PyAV). Your settings and saves in the
# folder are left alone; the previous exe is kept as backups\WKC2Native.previous.exe.
# -NoShortcut: leave the desktop alone (no "White Knight Chronicles II (PC)" shortcut).
param([Parameter(Mandatory = $true)][string]$GameFolder, [Parameter(Mandatory = $true)][string]$Build,
      [Parameter(Mandatory = $true)][string]$Workspace, [switch]$NoShortcut)
$ErrorActionPreference = 'Stop'
$project = (Resolve-Path "$PSScriptRoot/..").Path
if (-not (Test-Path (Join-Path $GameFolder 'disc\PS3_GAME'))) { throw "$GameFolder has no disc\PS3_GAME -- run Setup first" }
if (Get-Process -Name WKC2Native -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$GameFolder*" }) {
    throw 'The game is running from that folder -- close it first'
}
$system = Join-Path $GameFolder 'system'
New-Item -ItemType Directory -Force $system, (Join-Path $system 'ffmpeg'), (Join-Path $GameFolder 'backups') | Out-Null
$exe = Join-Path $GameFolder 'WKC2Native.exe'
if (Test-Path $exe) { Copy-Item $exe (Join-Path $GameFolder 'backups\WKC2Native.previous.exe') -Force }
Copy-Item (Join-Path $Build 'WKC2Native.exe') $exe -Force
Copy-Item (Join-Path $PSScriptRoot 'launch.ps1') (Join-Path $system 'launch.ps1') -Force
Copy-Item (Join-Path $PSScriptRoot 'Play White Knight Chronicles II.bat') $GameFolder -Force
Copy-Item (Join-Path $project 'assets\wkcii.ico') (Join-Path $system 'wkcii.ico') -Force
Copy-Item (Join-Path $PSScriptRoot 'README-player.txt') (Join-Path $GameFolder 'README.txt') -Force
Copy-Item (Join-Path $PSScriptRoot 'update_game.ps1') (Join-Path $system 'update_game.ps1') -Force
# the Save Manager (save-manager\): bring RPCS3 saves into this game folder, or copy them back
$sm = Join-Path $project 'save-manager'
if (Test-Path (Join-Path $sm 'save_manager.ps1')) {
    Copy-Item (Join-Path $sm 'save_manager.ps1') (Join-Path $system 'save_manager.ps1') -Force
    Copy-Item (Join-Path $sm 'Save Manager.bat') (Join-Path $GameFolder 'Save Manager.bat') -Force
}
# what "Update now..." on the sign-in window needs: which version this is and where its build folder is. The shortcut
# choice of the first install is kept, so an update never adds a shortcut the player did not want.
$buildIni = Join-Path $system 'build.ini'
$shortcut = '1'
if (Test-Path $buildIni) {
    $was = Get-Content $buildIni | Where-Object { $_ -match '^shortcut=([01])$' } | Select-Object -First 1
    if ($was) { $shortcut = $was.Substring(9) }
}
if ($NoShortcut) { $shortcut = '0' }
$version = ''
$rel = Join-Path $project 'release.json'
if (Test-Path $rel) { $version = (Get-Content $rel -Raw | ConvertFrom-Json).version }
Set-Content -Path $buildIni -Encoding ascii -Value @(
    '; written by install_game.ps1 -- used by update_game.ps1 (the sign-in window''s "Update now...")',
    "version=$version", "project=$((Resolve-Path $project).Path)", "workspace=$((Resolve-Path $Workspace).Path)",
    "shortcut=$shortcut")
$av = Join-Path $Workspace 'work\venv\Lib\site-packages\av.libs'
if (-not (Test-Path $av)) { throw "FFmpeg DLLs not found in $av -- run tools\prepare_workspace.ps1" }
Copy-Item (Join-Path $av '*.dll') (Join-Path $system 'ffmpeg') -Force
if ($shortcut -eq '0') { Write-Output "Installed into $GameFolder"; return }
# desktop shortcut
$lnk = Join-Path ([Environment]::GetFolderPath('Desktop')) 'White Knight Chronicles II (PC).lnk'
$s = (New-Object -ComObject WScript.Shell).CreateShortcut($lnk)
$s.TargetPath = Join-Path $GameFolder 'Play White Knight Chronicles II.bat'
$s.WorkingDirectory = $GameFolder
$s.IconLocation = (Join-Path $system 'wkcii.ico') + ',0'
$s.WindowStyle = 7
$s.Save()
Write-Output "Installed into $GameFolder (desktop shortcut: White Knight Chronicles II (PC))"
