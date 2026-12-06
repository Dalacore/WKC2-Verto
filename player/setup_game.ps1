# setup_game.ps1 -- the Setup wizard: checks YOUR game files, lays them out as the PC version needs them, and
# starts the build of the game program. Pages: Welcome > Game disc > Update 1.01 > Decrypted EBOOT > Game folder >
# Check files > Set up > Build > Finish.
#   <game folder>\disc\PS3_DISC.SFB, disc\PS3_GAME\...        the disc (BLUS30784)
#   <game folder>\disc\game\BLUS30784\...                      update 1.01 (the game adds its HDD install on first start)
#   <game folder>\system\EBOOT.elf                             the decrypted v01.01 executable
# Big read-only archives are hard-linked when they are on the same drive (no extra space); everything else is copied.
# Nothing is downloaded by this window and nothing outside the game folder is written. The build (last page) opens
# its own window running tools\prepare_workspace.ps1 + tools\build_v101.ps1 -GameFolder <game folder>.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
[System.Windows.Forms.Application]::EnableVisualStyles()
# sharp on scaled (high-DPI) screens: the process is DPI-aware and every position / size is scaled here
Add-Type -Namespace Wkc2Setup -Name Dpi -MemberDefinition '[DllImport("user32.dll")] public static extern bool SetProcessDPIAware();'
[void][Wkc2Setup.Dpi]::SetProcessDPIAware()
$gfx = [System.Drawing.Graphics]::FromHwnd([IntPtr]::Zero); $scale = $gfx.DpiX / 96.0; $gfx.Dispose()
function Pt([double]$x, [double]$y) { New-Object System.Drawing.Point([int][math]::Round($x * $script:scale), [int][math]::Round($y * $script:scale)) }
function Sz([double]$w, [double]$h) { New-Object System.Drawing.Size([int][math]::Round($w * $script:scale), [int][math]::Round($h * $script:scale)) }
$project = (Resolve-Path "$PSScriptRoot/..").Path
$manifest = Get-Content (Join-Path $project 'tools\game_files.json') -Raw | ConvertFrom-Json
. (Join-Path $PSScriptRoot 'sony_update.ps1')   # update 1.01 straight from Sony: download, verify, install
$v101Sha = 'a88f20b429fa72996999b508b994ada1d9b85c6dccad43fdda9a0052953f9213'
$quickHashLimit = 256MB   # files up to this size are always fingerprinted; bigger ones only with "Thorough check"
$linkLimit = 64MB         # files from this size up are hard-linked when possible (read-only archives)
$TICK = [string][char]0x2714; $CROSS = [string][char]0x2716; $DOT = [string][char]0x2022; $ARROW = [string][char]0x2192
$green = [System.Drawing.Color]::FromArgb(0, 128, 60); $red = [System.Drawing.Color]::FromArgb(190, 30, 30)
$dim = [System.Drawing.Color]::FromArgb(90, 90, 90)
$state = @{ Disc = $null; Data = $null; Elf = $null; Game = $null; Checked = $false; CheckedKey = ''; SetUp = $false
            SetUpKey = ''; Busy = $false; BuildStarted = $false; Workspace = ''; PrereqOk = $false }

# ---------------------------------------------------------------- window frame
$form = New-Object System.Windows.Forms.Form
$form.Text = 'White Knight Chronicles II (PC) - Setup'
$form.ClientSize = (Sz 960 640)
$form.FormBorderStyle = 'FixedDialog'; $form.MaximizeBox = $false
$form.StartPosition = 'CenterScreen'
$form.Font = New-Object System.Drawing.Font('Segoe UI', 10)
$form.BackColor = [System.Drawing.Color]::White
$iconPath = Join-Path $project 'assets\wkcii.ico'
if (Test-Path $iconPath) { $form.Icon = New-Object System.Drawing.Icon($iconPath) }

$side = New-Object System.Windows.Forms.Panel
$side.Location = (Pt 0 0); $side.Size = (Sz 220 640); $side.BackColor = [System.Drawing.Color]::FromArgb(28, 34, 52)
$form.Controls.Add($side)
$brand = New-Object System.Windows.Forms.Label
$brand.Text = "White Knight`nChronicles II`n(PC)"; $brand.ForeColor = [System.Drawing.Color]::White
$brand.Font = New-Object System.Drawing.Font('Segoe UI', 13, [System.Drawing.FontStyle]::Bold)
$brand.Location = (Pt 18 18); $brand.Size = (Sz 190 84); $side.Controls.Add($brand)

$title = New-Object System.Windows.Forms.Label
$title.Font = New-Object System.Drawing.Font('Segoe UI', 15, [System.Drawing.FontStyle]::Bold)
$title.Location = (Pt 244 16); $title.Size = (Sz 700 34); $form.Controls.Add($title)
$subtitle = New-Object System.Windows.Forms.Label
$subtitle.ForeColor = $dim; $subtitle.Location = (Pt 246 52); $subtitle.Size = (Sz 700 24); $form.Controls.Add($subtitle)
$rule = New-Object System.Windows.Forms.Label
$rule.BorderStyle = 'Fixed3D'; $rule.Location = (Pt 220 580); $rule.Size = (Sz 740 2); $form.Controls.Add($rule)

function New-NavButton([string]$text, [double]$x, [double]$w) {
    $b = New-Object System.Windows.Forms.Button
    $b.Text = $text; $b.Location = (Pt $x 594); $b.Size = (Sz $w 34); $b.UseVisualStyleBackColor = $true
    $form.Controls.Add($b); return $b
}
$bBack = New-NavButton '< Back' 612 108
$bNext = New-NavButton 'Next >' 728 112
$bCancel = New-NavButton 'Cancel' 848 96
$form.AcceptButton = $bNext

# ---------------------------------------------------------------- page building helpers
$pages = New-Object System.Collections.ArrayList
function New-Page([string]$step, [string]$head, [string]$sub) {
    $p = New-Object System.Windows.Forms.Panel
    $p.Location = (Pt 244 92); $p.Size = (Sz 700 478); $p.Visible = $false
    $form.Controls.Add($p)
    $sl = New-Object System.Windows.Forms.Label
    $sl.Text = $step; $sl.Location = (Pt 22 (124 + 30 * $pages.Count)); $sl.Size = (Sz 196 26)
    $sl.ForeColor = [System.Drawing.Color]::FromArgb(150, 160, 185); $side.Controls.Add($sl)
    $page = @{ Panel = $p; Step = $sl; Head = $head; Sub = $sub; Y = 0; NextText = 'Next >'
               CanNext = { $true }; OnEnter = { } }
    [void]$pages.Add($page)
    return $page
}
function Add-Text($page, [string]$text, [double]$h, [string]$style = '') {
    $l = New-Object System.Windows.Forms.Label
    $l.Text = $text; $l.Location = (Pt 0 $page.Y); $l.Size = (Sz 690 $h)
    if ($style -eq 'bold') { $l.Font = New-Object System.Drawing.Font('Segoe UI', 10, [System.Drawing.FontStyle]::Bold) }
    if ($style -eq 'dim') { $l.ForeColor = $script:dim }
    $page.Panel.Controls.Add($l); $page.Y += $h
    return $l
}
function Add-Path($page, [bool]$file, [string]$filter = '') {
    $t = New-Object System.Windows.Forms.TextBox
    $t.Location = (Pt 0 $page.Y); $t.Size = (Sz 576 28)
    $b = New-Object System.Windows.Forms.Button
    $b.Text = 'Browse...'; $b.Location = (Pt 586 ($page.Y - 1)); $b.Size = (Sz 104 30); $b.UseVisualStyleBackColor = $true
    $b.Tag = @{ Box = $t; File = $file; Filter = $filter }
    $b.Add_Click({
        $info = $this.Tag
        if ($info.File) {
            $d = New-Object System.Windows.Forms.OpenFileDialog
            $d.Filter = $info.Filter
            $cur = $info.Box.Text.Trim()
            if ($cur -and (Test-Path -LiteralPath (Split-Path $cur -Parent))) { $d.InitialDirectory = Split-Path $cur -Parent }
            if ($d.ShowDialog() -eq 'OK') { $info.Box.Text = $d.FileName }
        } else {
            $d = New-Object System.Windows.Forms.FolderBrowserDialog
            if ($info.Box.Text -and (Test-Path -LiteralPath $info.Box.Text)) { $d.SelectedPath = $info.Box.Text }
            if ($d.ShowDialog() -eq 'OK') { $info.Box.Text = $d.SelectedPath }
        }
    })
    $page.Panel.Controls.Add($t); $page.Panel.Controls.Add($b); $page.Y += 40
    return $t
}
function Add-Status($page, [double]$h = 50) {
    $l = New-Object System.Windows.Forms.Label
    $l.Location = (Pt 0 $page.Y); $l.Size = (Sz 690 $h)
    $l.Font = New-Object System.Drawing.Font('Segoe UI', 10, [System.Drawing.FontStyle]::Bold)
    $page.Panel.Controls.Add($l); $page.Y += $h
    return $l
}
function Set-Status($label, [bool]$ok, [string]$text) {
    if (-not $text) { $label.Text = ''; return }
    $label.ForeColor = if ($ok) { $script:green } else { $script:red }
    $label.Text = $(if ($ok) { $script:TICK } else { $script:CROSS }) + '  ' + $text
}
function Add-Log($page, [double]$h) {
    $t = New-Object System.Windows.Forms.TextBox
    $t.Multiline = $true; $t.ScrollBars = 'Vertical'; $t.ReadOnly = $true; $t.BackColor = [System.Drawing.Color]::FromArgb(248, 248, 250)
    $t.Font = New-Object System.Drawing.Font('Consolas', 9.5)
    $t.Location = (Pt 0 $page.Y); $t.Size = (Sz 690 $h)
    $page.Panel.Controls.Add($t); $page.Y += $h + 8
    return $t
}
function Add-Progress($page) {
    $p = New-Object System.Windows.Forms.ProgressBar
    $p.Location = (Pt 0 $page.Y); $p.Size = (Sz 690 22); $page.Panel.Controls.Add($p); $page.Y += 32
    return $p
}
function Say($box, [string]$text) { $box.AppendText($text + "`r`n"); [System.Windows.Forms.Application]::DoEvents() }

# ---------------------------------------------------------------- file checks (shared)
function Find-Bytes([string]$path, [string]$ascii) {
    if (-not (Test-Path -LiteralPath $path)) { return $false }
    $text = [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($path))
    return $text.Contains($ascii)
}
function Resolve-DiscRoot([string]$p) {
    if (-not $p) { return $null }
    try {
        if (Test-Path -LiteralPath (Join-Path $p 'PS3_GAME\PARAM.SFO')) { return $p }
        if ((Split-Path $p -Leaf) -eq 'PS3_GAME' -and (Test-Path -LiteralPath (Join-Path $p 'PARAM.SFO'))) { return (Split-Path $p -Parent) }
    } catch { }
    return $null
}
function Resolve-DataRoot([string]$p) {
    if (-not $p) { return $null }
    try {
        if (Test-Path -LiteralPath (Join-Path $p 'USRDIR\EBOOT.BIN')) { return $p }
        if (Test-Path -LiteralPath (Join-Path $p 'BLUS30784\USRDIR\EBOOT.BIN')) { return (Join-Path $p 'BLUS30784') }
        if ((Split-Path $p -Leaf) -eq 'USRDIR' -and (Test-Path -LiteralPath (Join-Path $p 'EBOOT.BIN'))) { return (Split-Path $p -Parent) }
    } catch { }
    return $null
}
function Find-UpdateNear([string]$disc) {
    # RPCS3 keeps games\<game> and dev_hdd0\game\BLUS30784 side by side: walk up from the disc folder
    $d = $disc
    for ($i = 0; $i -lt 5 -and $d; $i++) {
        $c = Join-Path $d 'dev_hdd0\game\BLUS30784'
        if (Test-Path -LiteralPath (Join-Path $c 'USRDIR\EBOOT.BIN')) { return $c }
        $d = Split-Path $d -Parent
    }
    return $null
}
function Source-Of($entry, [string]$disc, [string]$data) {
    if ($entry.path.StartsWith('game/BLUS30784/')) {
        $p = Join-Path $data ($entry.path.Substring(15) -replace '/', '\')
        # a GeoNet-patched RPCS3 install keeps the update's own file as <name>.ORIGINAL
        if ((Test-Path -LiteralPath "$p.ORIGINAL") -and (Test-Path -LiteralPath $p) -and
            (Get-Item -LiteralPath $p).Length -ne $entry.size) { return "$p.ORIGINAL" }
        if ((Test-Path -LiteralPath "$p.ORIGINAL") -and (Test-Path -LiteralPath $p) -and $entry.size -le $quickHashLimit -and
            (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLower() -ne $entry.sha256) { return "$p.ORIGINAL" }
        return $p
    }
    return Join-Path $disc ($entry.path -replace '/', '\')
}
function Get-Drive([string]$path) { try { return [System.IO.Path]::GetPathRoot([System.IO.Path]::GetFullPath($path)).ToUpper() } catch { return '' } }
function Get-FreeBytes([string]$path) {
    try { return (New-Object System.IO.DriveInfo((Get-Drive $path))).AvailableFreeSpace } catch { return -1 }
}
function Get-InputKey { return "$($state.Disc)|$($state.Data)|$($state.Elf)|$($state.Game)" }

# ================================================================ page 1: welcome
$pWelcome = New-Page 'Welcome' 'Set up White Knight Chronicles II (PC)' 'This wizard builds the PC version from your own copy of the game.'
Add-Text $pWelcome ("You need:`n`n" +
    "  $DOT  Your White Knight Chronicles II disc (BLUS30784), dumped to a folder" + "`n" +
    "      (for example the one RPCS3 uses: games\White Knight Chronicles II).`n`n" +
    "  $DOT  RPCS3: the wizard uses it to install update 1.01 and to decrypt the game program (EBOOT).`n`n" +
    "  $DOT  Update 1.01: the wizard downloads it from Sony's own update server for you" + "`n" +
    "      (or uses one already installed in RPCS3, or a .pkg file you have).") 230 | Out-Null
Add-Text $pWelcome ("The wizard then checks every file, puts them into a game folder the way the PC version needs them, " +
    "and builds the game program on your PC. Your original files are never changed; the only game file downloaded " +
    "is Sony's free official update, straight from Sony.") 70 'dim' | Out-Null

# ================================================================ page 2: game disc
$pDisc = New-Page 'Game disc' 'Your game disc' 'Choose the folder that contains PS3_GAME.'
Add-Text $pDisc ("This is your dump of the White Knight Chronicles II disc (BLUS30784). In RPCS3 it is usually " +
    "<RPCS3 folder>\games\White Knight Chronicles II. Right-click the game in RPCS3 > Open Install Folder shows it.") 70 | Out-Null
$tDisc = Add-Path $pDisc $false
$sDisc = Add-Status $pDisc
$pDisc.CanNext = { [bool]$state.Disc }
$tDisc.Add_TextChanged({
    $r = Resolve-DiscRoot $tDisc.Text.Trim()
    $state.Disc = $null
    if (-not $tDisc.Text.Trim()) { Set-Status $sDisc $true '' }
    elseif (-not $r) { Set-Status $sDisc $false 'No PS3_GAME\PARAM.SFO in this folder. Choose the folder that contains PS3_GAME.' }
    elseif (-not (Find-Bytes (Join-Path $r 'PS3_GAME\PARAM.SFO') 'BLUS30784')) { Set-Status $sDisc $false 'This is a different game (not BLUS30784, the North American release).' }
    else { $state.Disc = $r; Set-Status $sDisc $true 'Found the White Knight Chronicles II disc (BLUS30784).' }
    Update-Nav
})

# ================================================================ page 3: update 1.01
$pData = New-Page 'Update 1.01' 'Update 1.01' 'Get the official update straight from Sony, or use one you already have.'
Add-Text $pData ("Update 1.01 comes from Sony's own PS3 update server - the same file a PS3 downloads (208 MB). The " +
    "wizard checks it against its fingerprint, then installs it with your RPCS3 (no window opens).") 52 | Out-Null
$bDownload = New-Object System.Windows.Forms.Button
$bDownload.Text = 'Download update 1.01 from Sony'; $bDownload.Location = (Pt 0 $pData.Y); $bDownload.Size = (Sz 300 34); $bDownload.UseVisualStyleBackColor = $true
$bPkg = New-Object System.Windows.Forms.Button
$bPkg.Text = 'Use a .pkg I already have...'; $bPkg.Location = (Pt 312 $pData.Y); $bPkg.Size = (Sz 250 34); $bPkg.UseVisualStyleBackColor = $true
$pData.Panel.Controls.Add($bDownload); $pData.Panel.Controls.Add($bPkg); $pData.Y += 44
$prData = Add-Progress $pData
$sDl = Add-Status $pData 50
Add-Text $pData 'Already installed in RPCS3? Its update folder (dev_hdd0\game\BLUS30784) is found here:' 26 'dim' | Out-Null
$tData = Add-Path $pData $false
$sData = Add-Status $pData
$manifestForUpdate = $manifest
function Find-Rpcs3ForUpdate {
    $exe = Find-Rpcs3
    if ($exe) { return $exe }
    $d = New-Object System.Windows.Forms.OpenFileDialog
    $d.Title = 'Where is your rpcs3.exe? (it installs the update)'; $d.Filter = 'rpcs3.exe|rpcs3.exe|Programs|*.exe'
    if ($d.ShowDialog() -eq 'OK') { return $d.FileName }
    return $null
}
function Install-UpdateFrom([string]$pkg) {
    $exe = Find-Rpcs3ForUpdate
    if (-not $exe) { Set-Status $sDl $false 'Install needs your rpcs3.exe - press the button again and choose it.'; return }
    $say = { param($t) Set-Status $sDl $true $t; [System.Windows.Forms.Application]::DoEvents() }
    try {
        $target = Install-Wkc2UpdatePkg $exe $pkg $manifestForUpdate $say
    } catch {
        if ($_.Exception.Message -notlike 'REPLACE?*') { throw }
        $q = "Your RPCS3 already has update files for White Knight Chronicles II that differ from Sony's update 1.01 " +
             "(for example, edited for an online server).`n`nReplace them with Sony's original update 1.01?`n`n" +
             "Choose No to keep your RPCS3 as it is - the wizard then uses those files."
        if ([System.Windows.Forms.MessageBox]::Show($form, $q, 'Update 1.01', 'YesNo', 'Question') -eq 'Yes') {
            $target = Install-Wkc2UpdatePkg $exe $pkg $manifestForUpdate $say -AllowReplace
        } else {
            $target = Join-Path (Get-Wkc2Rpcs3Hdd0 $exe) 'game\BLUS30784'
        }
    }
    Set-Status $sDl $true 'Update 1.01 is installed in your RPCS3 and checked.'
    $tData.Text = $target
}
function Invoke-UpdateStep([scriptblock]$step) {
    $state.Busy = $true; Update-Nav; $bDownload.Enabled = $false; $bPkg.Enabled = $false; $form.Cursor = 'WaitCursor'
    try { & $step }
    catch { Set-Status $sDl $false $_.Exception.Message }
    finally { $form.Cursor = 'Default'; $bDownload.Enabled = $true; $bPkg.Enabled = $true; $state.Busy = $false; Update-Nav }
}
$bDownload.Add_Click({
    Invoke-UpdateStep {
        $prData.Maximum = 1000; $prData.Value = 0
        $progress = {
            param($d, $t, $h)
            if ([int64]$d -lt 0) { Set-Status $sDl $true 'Checking the download against Sony''s fingerprint...' }
            else {
                $prData.Value = [int][Math]::Min(1000, [int64]$d * 1000 / [int64]$t)
                Set-Status $sDl $true ('Downloading from Sony ({0}): {1:N0} of {2:N0} MB' -f $h, ([int64]$d / 1000000), ([int64]$t / 1000000))
            }
            [System.Windows.Forms.Application]::DoEvents()
        }
        Set-Status $sDl $true 'Connecting to Sony''s update server...'; [System.Windows.Forms.Application]::DoEvents()
        $pkg = Get-Wkc2UpdatePkg (Join-Path $project 'downloads') $progress
        $prData.Value = 1000
        Install-UpdateFrom $pkg
    }
})
$bPkg.Add_Click({
    $d = New-Object System.Windows.Forms.OpenFileDialog
    $d.Title = 'Update 1.01 package (.pkg)'; $d.Filter = 'PS3 package|*.pkg|All files|*.*'
    if ($d.ShowDialog() -ne 'OK') { return }
    $pkg = $d.FileName
    Invoke-UpdateStep {
        Set-Status $sDl $true 'Checking the package against Sony''s fingerprint...'; [System.Windows.Forms.Application]::DoEvents()
        $why = Test-Wkc2UpdatePkg $pkg
        if ($why) { throw "That file is not Sony's update 1.01 for this game: $why." }
        Install-UpdateFrom $pkg
    }
})
$pData.CanNext = { [bool]$state.Data }
$pData.OnEnter = { if (-not $tData.Text.Trim() -and $state.Disc) { $g = Find-UpdateNear $state.Disc; if ($g) { $tData.Text = $g } } }
$tData.Add_TextChanged({
    $r = Resolve-DataRoot $tData.Text.Trim()
    $state.Data = $null
    if (-not $tData.Text.Trim()) { Set-Status $sData $true '' }
    elseif (-not $r) { Set-Status $sData $false 'No USRDIR\EBOOT.BIN here. Choose dev_hdd0\game\BLUS30784 in your RPCS3 folder.' }
    else {
        $sfo = Join-Path $r 'PARAM.SFO'
        $is101 = (Find-Bytes $sfo '01.01') -or (Find-Bytes "$sfo.ORIGINAL" '01.01')
        if (-not $is101) { Set-Status $sData $false 'This update folder is not version 1.01. Install update 1.01 in RPCS3.' }
        else { $state.Data = $r; Set-Status $sData $true 'Found update 1.01.' }
    }
    Update-Nav
})

# ================================================================ page 4: decrypt the EBOOT (with the player's RPCS3)
$pElf = New-Page 'Decrypt EBOOT' 'Decrypt the 1.01 EBOOT' 'The game program is built from the update''s EBOOT.BIN, which is encrypted.'
Add-Text $pElf ("Your RPCS3 decrypts it (rpcs3.exe --decrypt). The wizard works on a copy in a temporary folder, so " +
    "nothing in your RPCS3 folder changes.") 52 | Out-Null
Add-Text $pElf 'Your RPCS3 (rpcs3.exe):' 26 'bold' | Out-Null
$tRpcs3 = Add-Path $pElf $true 'rpcs3.exe|rpcs3.exe|Programs|*.exe'
$bDecrypt = New-Object System.Windows.Forms.Button
$bDecrypt.Text = 'Decrypt'; $bDecrypt.Location = (Pt 0 $pElf.Y); $bDecrypt.Size = (Sz 130 32); $bDecrypt.UseVisualStyleBackColor = $true
$pElf.Panel.Controls.Add($bDecrypt); $pElf.Y += 42
$sElf = Add-Status $pElf 64
Add-Text $pElf 'Or pick an EBOOT.elf you decrypted yourself (RPCS3: Utilities > Decrypt PS3 Binaries):' 26 'dim' | Out-Null
$tElf = Add-Path $pElf $true 'EBOOT.elf|EBOOT.elf;*.elf|All files|*.*'
$decryptDir = Join-Path ([System.IO.Path]::GetTempPath()) 'wkc2-setup-decrypt'
function Find-Rpcs3 {
    # RPCS3 keeps dev_hdd0 and games next to rpcs3.exe: walk up from the update and disc folders
    foreach ($start in $state.Data, $state.Disc) {
        $d = $start
        for ($i = 0; $i -lt 6 -and $d; $i++) {
            $c = Join-Path $d 'rpcs3.exe'
            if (Test-Path -LiteralPath $c) { return $c }
            $d = Split-Path $d -Parent
        }
    }
    $run = Get-Process rpcs3 -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($run -and $run.Path) { return $run.Path }
    return $null
}
function Invoke-Decrypt {
    $exe = $tRpcs3.Text.Trim()
    if (-not $exe -or -not (Test-Path -LiteralPath $exe -PathType Leaf)) { Set-Status $sElf $false 'Choose your rpcs3.exe first.'; return }
    if (-not $state.Data) { Set-Status $sElf $false 'Choose the update 1.01 folder first (Back).'; return }
    $bin = Join-Path $state.Data 'USRDIR\EBOOT.BIN'
    if (Test-Path -LiteralPath "$bin.ORIGINAL") { $bin = "$bin.ORIGINAL" }
    $state.Busy = $true; Update-Nav; $form.Cursor = 'WaitCursor'
    try {
        Set-Status $sElf $true 'Decrypting with RPCS3...'; [System.Windows.Forms.Application]::DoEvents()
        if (Test-Path -LiteralPath $decryptDir) { Remove-Item -LiteralPath $decryptDir -Recurse -Force }
        New-Item -ItemType Directory -Force $decryptDir | Out-Null
        $copy = Join-Path $decryptDir 'EBOOT.BIN'
        Copy-Item -LiteralPath $bin -Destination $copy
        $p = Start-Process -FilePath $exe -ArgumentList @('--decrypt', "`"$copy`"") -WorkingDirectory (Split-Path $exe -Parent) -PassThru
        $t0 = Get-Date
        while (-not $p.HasExited -and ((Get-Date) - $t0).TotalSeconds -lt 120) { Start-Sleep -Milliseconds 200; [System.Windows.Forms.Application]::DoEvents() }
        if (-not $p.HasExited) { try { $p.Kill() } catch { } }
        $out = Join-Path $decryptDir 'EBOOT.elf'
        if (Test-Path -LiteralPath $out) { $tElf.Text = $out }   # validated by the box's own check below
        else { Set-Status $sElf $false 'RPCS3 did not decrypt it. Update RPCS3 (older versions have no --decrypt), or decrypt it yourself and pick the EBOOT.elf below.' }
    } catch {
        Set-Status $sElf $false ('Decrypting failed: ' + $_.Exception.Message)
    } finally { $form.Cursor = 'Default'; $state.Busy = $false; Update-Nav }
}
$pElf.OnEnter = {
    if ($state.Elf) { return }
    if (-not $tRpcs3.Text.Trim()) { $r = Find-Rpcs3; if ($r) { $tRpcs3.Text = $r } }
    # already decrypted next to the update's EBOOT.BIN?
    if ($state.Data) {
        $c = Join-Path $state.Data 'USRDIR\EBOOT.elf'
        if ((Test-Path -LiteralPath $c) -and (Get-FileHash -LiteralPath $c -Algorithm SHA256).Hash.ToLower() -eq $v101Sha) { $tElf.Text = $c; return }
    }
    if ($tRpcs3.Text.Trim()) { Invoke-Decrypt }
    else { Set-Status $sElf $false 'Could not find RPCS3. Browse to your rpcs3.exe, then press Decrypt.' }
}
$bDecrypt.Add_Click({ $state.Elf = $null; Invoke-Decrypt })
$pElf.CanNext = { [bool]$state.Elf }
$tElf.Add_TextChanged({
    $p = $tElf.Text.Trim()
    $state.Elf = $null
    if (-not $p) { Set-Status $sElf $true '' }
    elseif (-not (Test-Path -LiteralPath $p -PathType Leaf)) { Set-Status $sElf $false 'File not found.' }
    else {
        $form.Cursor = 'WaitCursor'
        try { $sha = (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLower() } finally { $form.Cursor = 'Default' }
        if ($sha -eq $v101Sha) { $state.Elf = $p; Set-Status $sElf $true 'This is the decrypted 1.01 executable.' }
        elseif ([System.IO.Path]::GetExtension($p) -eq '.BIN') { Set-Status $sElf $false 'This is the encrypted EBOOT.BIN. Decrypt it in RPCS3 first (see above) and pick the EBOOT.elf it makes.' }
        else { Set-Status $sElf $false 'This is not the decrypted 1.01 executable. Make sure you decrypted the UPDATE''s EBOOT.BIN (in dev_hdd0\game\BLUS30784\USRDIR), not the disc''s.' }
    }
    Update-Nav
})

# ================================================================ page 5: game folder
$pGame = New-Page 'Game folder' 'Where to put the game' 'A new or empty folder. The game, its saves and settings will live here.'
Add-Text $pGame ("On the same drive as your game files it takes almost no extra space: the big archives are linked, " +
    "not copied. The game's first start adds its game-data install (about 8 GB), as on a PS3.") 52 | Out-Null
$tGame = Add-Path $pGame $false
$sGame = Add-Status $pGame 70
$pGame.CanNext = { [bool]$state.Game }
$pGame.OnEnter = {
    if (-not $tGame.Text.Trim()) {
        $drive = if ($state.Disc) { Get-Drive $state.Disc } else { '' }
        if ($drive) { $tGame.Text = Join-Path $drive 'Games\White Knight Chronicles II (PC)' }
        else { $tGame.Text = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'White Knight Chronicles II (PC)' }
    }
}
$tGame.Add_TextChanged({
    $p = $tGame.Text.Trim()
    $state.Game = $null
    if (-not $p) { Set-Status $sGame $true ''; Update-Nav; return }
    try { $full = [System.IO.Path]::GetFullPath($p) } catch { Set-Status $sGame $false 'That is not a valid folder path.'; Update-Nav; return }
    if (-not [System.IO.Path]::IsPathRooted($p)) { Set-Status $sGame $false 'Give a full path, for example D:\Games\White Knight Chronicles II (PC).'; Update-Nav; return }
    foreach ($src in $state.Disc, $state.Data) {
        if ($src -and ($full.TrimEnd('\') + '\').StartsWith(([System.IO.Path]::GetFullPath($src).TrimEnd('\') + '\'), 'OrdinalIgnoreCase')) {
            Set-Status $sGame $false 'Choose a folder outside your game files.'; Update-Nav; return
        }
    }
    if ((Test-Path -LiteralPath $full) -and -not (Test-Path -LiteralPath (Join-Path $full 'disc')) -and
        @(Get-ChildItem -LiteralPath $full -Force -ErrorAction SilentlyContinue).Count -gt 0) {
        Set-Status $sGame $false 'This folder is not empty. Choose a new or empty folder.'; Update-Nav; return
    }
    $same = $state.Disc -and ((Get-Drive $full) -eq (Get-Drive $state.Disc))
    $copyBytes = 0
    foreach ($e in $manifest.files) {
        if (-not $same -or $e.size -lt $linkLimit) { $copyBytes += $e.size }
    }
    $need = $copyBytes + 8GB   # first start: decrypted archives (~3.2 GB) + the HDD install (~4.4 GB)
    $free = Get-FreeBytes $full
    $gb = { param($b) '{0:N1} GB' -f ($b / 1GB) }
    if ($free -ge 0 -and $free -lt $need) {
        Set-Status $sGame $false ("Not enough space on $(Get-Drive $full): needs about $(& $gb $need), $(& $gb $free) free."); Update-Nav; return
    }
    $state.Game = $full
    if ($same) { $how = "Same drive as your game files: about $(& $gb $need) needed (the big archives are linked)." }
    else { $how = "Different drive from your game files: about $(& $gb $need) needed (files are copied)." }
    Set-Status $sGame $true $how
    Update-Nav
})

# ================================================================ page 6: check
$pCheck = New-Page 'Check files' 'Checking your files' 'Every file is compared with the fingerprints of the real disc and update 1.01.'
$cThorough = New-Object System.Windows.Forms.CheckBox
$cThorough.Text = 'Thorough check (also fingerprint the big archives - takes a few minutes)'
$cThorough.Location = (Pt 0 $pCheck.Y); $cThorough.Size = (Sz 540 28); $pCheck.Panel.Controls.Add($cThorough)
$bRecheck = New-Object System.Windows.Forms.Button
$bRecheck.Text = 'Check again'; $bRecheck.Location = (Pt 560 ($pCheck.Y - 2)); $bRecheck.Size = (Sz 130 32); $bRecheck.UseVisualStyleBackColor = $true
$pCheck.Panel.Controls.Add($bRecheck); $pCheck.Y += 40
$prCheck = Add-Progress $pCheck
$sCheck = Add-Status $pCheck 30
$lCheck = Add-Log $pCheck 330
$pCheck.NextText = 'Set up >'
$pCheck.CanNext = { $state.Checked -and $state.CheckedKey -eq (Get-InputKey) }
function Test-GameFiles {
    $state.Checked = $false; $state.Busy = $true; Update-Nav
    $lCheck.Clear(); Set-Status $sCheck $true ''
    $files = @($manifest.files); $prCheck.Maximum = $files.Count + 1; $prCheck.Value = 0
    $missing = 0; $wrong = 0; $skipped = 0; $optional = 0; $n = 0
    try {
        foreach ($e in $files) {
            $n++; $prCheck.Value = $n
            $src = Source-Of $e $state.Disc $state.Data
            if (-not (Test-Path -LiteralPath $src)) {
                if ($e.path -eq 'PS3_DISC.SFB') { $optional++; continue }
                Say $lCheck "$CROSS  missing: $($e.path)  (expected at $src)"; $missing++; continue
            }
            $len = (Get-Item -LiteralPath $src).Length
            if ($len -ne $e.size) { Say $lCheck "$CROSS  wrong size: $($e.path)  ($len bytes, should be $($e.size))"; $wrong++; continue }
            if ($len -le $quickHashLimit -or $cThorough.Checked) {
                if ($len -gt $quickHashLimit) { Say $lCheck "   fingerprinting $($e.path) ($([math]::Round($len / 1GB, 1)) GB)..." }
                if ((Get-FileHash -LiteralPath $src -Algorithm SHA256).Hash.ToLower() -ne $e.sha256) {
                    $why = if ($e.from -eq 'update') { ' (not the 1.01 update file - reinstall update 1.01 in RPCS3)' } else { ' (damaged or a different disc version)' }
                    Say $lCheck "$CROSS  different file: $($e.path)$why"; $wrong++; continue
                }
            } else { $skipped++ }
            if ($n % 20 -eq 0) { Say $lCheck "   checked $n of $($files.Count)" }
        }
        $prCheck.Value = $prCheck.Maximum
        $total = $files.Count - $optional
        Say $lCheck ''
        if ($missing -or $wrong) {
            Set-Status $sCheck $false "$missing missing, $wrong different. Fix those (Back to change a folder), then Check again."
            Say $lCheck "PROBLEMS: $missing missing, $wrong different."
        } else {
            $note = if ($skipped) { " ($skipped big archives checked by size; tick Thorough check to fingerprint them too)" } else { '' }
            Say $lCheck "OK: all $total game files and the 1.01 EBOOT.elf are correct$note."
            Set-Status $sCheck $true "All $total game files and the 1.01 EBOOT.elf are correct. Press Set up."
            $state.Checked = $true; $state.CheckedKey = Get-InputKey
        }
    } catch {
        Set-Status $sCheck $false ('Check failed: ' + $_.Exception.Message)
    } finally { $state.Busy = $false; Update-Nav }
}
$pCheck.OnEnter = { if (-not ($state.Checked -and $state.CheckedKey -eq (Get-InputKey))) { Test-GameFiles } }
$bRecheck.Add_Click({ Test-GameFiles })

# ================================================================ page 7: set up
$pSetup = New-Page 'Set up' 'Setting up the game folder' 'Your files are linked or copied into the game folder. Your originals are not changed.'
$prSetup = Add-Progress $pSetup
$sSetup = Add-Status $pSetup 30
$lSetup = Add-Log $pSetup 370
$pSetup.CanNext = { $state.SetUp -and $state.SetUpKey -eq (Get-InputKey) }
function Place-File([string]$src, [string]$dst) {
    New-Item -ItemType Directory -Force (Split-Path $dst -Parent) | Out-Null
    if (Test-Path -LiteralPath $dst) {
        if ((Get-Item -LiteralPath $dst).Length -eq (Get-Item -LiteralPath $src).Length) { return 'kept' }
        Remove-Item -LiteralPath $dst -Force
    }
    # Small files are always COPIED, so nothing the game might rewrite is shared with your RPCS3 install;
    # only the big read-only archives are hard-linked (same drive) to save space.
    if ((Get-Item -LiteralPath $src).Length -lt $script:linkLimit) { Copy-Item -LiteralPath $src -Destination $dst; return 'copied' }
    try { New-Item -ItemType HardLink -Path $dst -Target $src -ErrorAction Stop | Out-Null; return 'linked' }
    catch { Copy-Item -LiteralPath $src -Destination $dst; return 'copied' }
}
function Invoke-Setup {
    $state.SetUp = $false; $state.Busy = $true; Update-Nav
    $lSetup.Clear(); Set-Status $sSetup $true ''
    $game = $state.Game
    $files = @($manifest.files); $prSetup.Maximum = $files.Count + 1; $prSetup.Value = 0
    try {
        Say $lSetup "Setting up $game ..."
        $count = @{ linked = 0; copied = 0; kept = 0 }
        $n = 0
        foreach ($e in $files) {
            $n++; $prSetup.Value = $n
            $src = Source-Of $e $state.Disc $state.Data
            if (-not (Test-Path -LiteralPath $src)) { continue }   # optional PS3_DISC.SFB
            $how = Place-File $src (Join-Path $game ('disc\' + ($e.path -replace '/', '\')))
            $count[$how]++
            if ($n % 25 -eq 0) { Say $lSetup "   $n of $($files.Count) files placed" }
        }
        New-Item -ItemType Directory -Force (Join-Path $game 'disc\cache') | Out-Null
        $how = Place-File $state.Elf (Join-Path $game 'system\EBOOT.elf'); $count[$how]++
        $prSetup.Value = $prSetup.Maximum
        Say $lSetup "Done: $($count.linked) files linked, $($count.copied) copied, $($count.kept) already there."
        Say $lSetup 'The game''s first start adds its game-data install to the folder (about 8 GB, a few minutes), as on a PS3.'
        Set-Status $sSetup $true 'The game folder is ready. Next: build the game program.'
        $state.SetUp = $true; $state.SetUpKey = Get-InputKey
    } catch {
        Say $lSetup ('ERROR: ' + $_.Exception.Message)
        Set-Status $sSetup $false ('Setting up failed: ' + $_.Exception.Message)
    } finally { $state.Busy = $false; Update-Nav }
}
$pSetup.OnEnter = { if (-not ($state.SetUp -and $state.SetUpKey -eq (Get-InputKey))) { Invoke-Setup } }

# ================================================================ page 8: build
$pBuild = New-Page 'Build' 'Build the game program' 'The game program is made on your PC from your own 1.01 EBOOT and this project''s source.'
Add-Text $pBuild ("The build runs in its own window. It downloads the build tools it needs (about 1.5 GB, kept in the build " +
    "folder below, nothing is installed system-wide) and takes a while the first time. When it finishes, the game " +
    "is installed into your game folder.") 70 | Out-Null
Add-Text $pBuild 'You need these installed first (free):' 26 'bold' | Out-Null
$prereqDefs = @(
    @{ Name = 'Visual Studio 2022 Build Tools with "Desktop development with C++"'; Url = 'https://visualstudio.microsoft.com/visual-cpp-build-tools/'; Test = {
        $vsw = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
        $vs = if (Test-Path $vsw) { & $vsw -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath } else { $null }
        $sdk = Test-Path (Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\Include')
        [bool]$vs -and $sdk } },
    @{ Name = 'Git'; Url = 'https://git-scm.com/download/win'; Test = { [bool](Get-Command git -ErrorAction SilentlyContinue) } },
    @{ Name = 'Python 3.11 or newer (tick "Add python.exe to PATH")'; Url = 'https://www.python.org/downloads/windows/'; Test = {
        if (-not (Get-Command python -ErrorAction SilentlyContinue)) { return $false }
        try { $v = & python -c "import sys; print('%d.%d' % sys.version_info[:2])" 2>$null; return ($LASTEXITCODE -eq 0 -and [version]$v -ge [version]'3.11') } catch { return $false } } },
    @{ Name = 'CMake'; Url = 'https://cmake.org/download/'; Test = { [bool](Get-Command cmake -ErrorAction SilentlyContinue) } },
    @{ Name = 'Ninja'; Url = 'https://github.com/ninja-build/ninja/releases'; Test = { [bool](Get-Command ninja -ErrorAction SilentlyContinue) } }
)
$prereqRows = @()
foreach ($d in $prereqDefs) {
    $l = New-Object System.Windows.Forms.LinkLabel
    $l.Location = (Pt 12 $pBuild.Y); $l.Size = (Sz 678 26); $l.Tag = $d.Url
    $l.Add_LinkClicked({ Start-Process $this.Tag })
    $pBuild.Panel.Controls.Add($l); $pBuild.Y += 28
    $prereqRows += @{ Def = $d; Label = $l }
}
$bPrereq = New-Object System.Windows.Forms.Button
$bPrereq.Text = 'Check again'; $bPrereq.Location = (Pt 12 ($pBuild.Y + 4)); $bPrereq.Size = (Sz 130 32); $bPrereq.UseVisualStyleBackColor = $true
$pBuild.Panel.Controls.Add($bPrereq); $pBuild.Y += 48
Add-Text $pBuild 'Build folder (about 10 GB; any drive):' 26 'bold' | Out-Null
$tWs = Add-Path $pBuild $false
$sBuild = Add-Status $pBuild 50
$lSkip = New-Object System.Windows.Forms.LinkLabel
$lSkip.Text = 'Skip for now - I will build later (run Setup again)'
$lSkip.Location = (Pt 0 $pBuild.Y); $lSkip.Size = (Sz 690 26); $pBuild.Panel.Controls.Add($lSkip)
function Test-Prereqs {
    $form.Cursor = 'WaitCursor'
    $all = $true
    foreach ($r in $prereqRows) {
        $ok = $false; try { $ok = [bool](& $r.Def.Test) } catch { }
        if ($ok) {
            $r.Label.Text = "$TICK  $($r.Def.Name)"; $r.Label.LinkArea = New-Object System.Windows.Forms.LinkArea(0, 0)
            $r.Label.ForeColor = $green
        } else {
            $all = $false
            $text = "$CROSS  $($r.Def.Name)  -  get it"
            $r.Label.Text = $text; $r.Label.ForeColor = $red
            $r.Label.LinkArea = New-Object System.Windows.Forms.LinkArea(($text.Length - 6), 6)
        }
    }
    $state.PrereqOk = $all
    $form.Cursor = 'Default'
    Update-BuildStatus
}
function Update-BuildStatus {
    $ws = $tWs.Text.Trim()
    $state.Workspace = ''
    if (-not $state.PrereqOk) { Set-Status $sBuild $false 'Install the missing tools above (then press Check again), or skip for now.' }
    elseif (-not $ws -or -not [System.IO.Path]::IsPathRooted($ws)) { Set-Status $sBuild $false 'Choose a build folder.' }
    elseif ($state.Game -and ([System.IO.Path]::GetFullPath($ws).TrimEnd('\') + '\').StartsWith($state.Game.TrimEnd('\') + '\', 'OrdinalIgnoreCase')) {
        Set-Status $sBuild $false 'Choose a build folder outside the game folder.'
    } else {
        $state.Workspace = [System.IO.Path]::GetFullPath($ws)
        Set-Status $sBuild $true 'Ready. Press Start build.'
    }
    Update-Nav
}
$bPrereq.Add_Click({ Test-Prereqs })
$tWs.Add_TextChanged({ Update-BuildStatus })
$pBuild.NextText = 'Start build'
$pBuild.CanNext = { [bool]$state.Workspace }
$pBuild.OnEnter = {
    if (-not $tWs.Text.Trim() -and $state.Game) { $tWs.Text = Join-Path (Get-Drive $state.Game) 'WKC2-build' }
    Test-Prereqs
}
$lSkip.Add_LinkClicked({ $state.BuildStarted = $false; Show-Page ($pages.Count - 1) })
function Start-Build {
    $ws = $state.Workspace; $game = $state.Game
    New-Item -ItemType Directory -Force $ws | Out-Null
    $q = { param($s) "'" + ($s -replace "'", "''") + "'" }
    $cmd = "`$host.UI.RawUI.WindowTitle = 'White Knight Chronicles II (PC) - Build'; " +
        "& $(& $q "$project\tools\prepare_workspace.ps1") -Workspace $(& $q $ws); " +
        "if (`$?) { & $(& $q "$project\tools\build_v101.ps1") -Workspace $(& $q $ws) -GameFolder $(& $q $game) }; " +
        "Write-Host ''; if (`$?) { Write-Host 'Finished: the game is installed. Start it with Play White Knight Chronicles II.bat in the game folder.' -ForegroundColor Green } " +
        "else { Write-Host 'The build stopped with an error (see above).' -ForegroundColor Red }; Read-Host 'Press Enter to close'"
    Start-Process powershell.exe -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-Command', $cmd)
    $state.BuildStarted = $true
}

# ================================================================ page 9: finish
$pDone = New-Page 'Finish' 'All done here' ''
$lDone = Add-Text $pDone '' 200
$bOpen = New-Object System.Windows.Forms.Button
$bOpen.Text = 'Open the game folder'; $bOpen.Location = (Pt 0 $pDone.Y); $bOpen.Size = (Sz 200 34); $bOpen.UseVisualStyleBackColor = $true
$pDone.Panel.Controls.Add($bOpen)
$bOpen.Add_Click({ if ($state.Game -and (Test-Path -LiteralPath $state.Game)) { Start-Process explorer.exe $state.Game } })
$pDone.NextText = 'Finish'
$pDone.OnEnter = {
    if ($state.BuildStarted) {
        $pDone.Sub = 'The build is running in its own window.'
        $lDone.Text = ("The game folder is set up and the build has started in its own window " +
            "(White Knight Chronicles II (PC) - Build).`n`nWhen it says Finished, open the game folder and start " +
            "Play White Knight Chronicles II.bat. The first start installs the game data (a few minutes), as on a PS3.`n`n" +
            "If the build stops with an error, run Setup again - it remembers nothing, but checking and setting up " +
            "again are quick and skip files that are already in place.")
    } else {
        $pDone.Sub = 'The game folder is set up.'
        $lDone.Text = ("The game folder is set up, but the game program is not built yet.`n`n" +
            "When you are ready, run Setup again with the same choices: the check and set-up steps are quick the " +
            "second time, and the Build page starts the build.")
    }
    $subtitle.Text = $pDone.Sub
}

# ---------------------------------------------------------------- navigation
$script:current = 0
function Update-Nav {
    $page = $pages[$script:current]
    $last = $script:current -eq $pages.Count - 1
    $bBack.Enabled = (-not $state.Busy) -and $script:current -gt 0 -and -not $last
    $ok = $false; try { $ok = [bool](& $page.CanNext) } catch { }
    $bNext.Enabled = (-not $state.Busy) -and $ok
    $bCancel.Enabled = -not $state.Busy
    $bCancel.Visible = -not $last
}
function Show-Page([int]$i) {
    $script:current = $i
    for ($k = 0; $k -lt $pages.Count; $k++) {
        $pg = $pages[$k]
        $pg.Panel.Visible = ($k -eq $i)
        if ($k -eq $i) { $pg.Step.ForeColor = [System.Drawing.Color]::White; $pg.Step.Font = New-Object System.Drawing.Font('Segoe UI', 10, [System.Drawing.FontStyle]::Bold) }
        elseif ($k -lt $i) { $pg.Step.ForeColor = [System.Drawing.Color]::FromArgb(120, 200, 150); $pg.Step.Font = New-Object System.Drawing.Font('Segoe UI', 10) }
        else { $pg.Step.ForeColor = [System.Drawing.Color]::FromArgb(150, 160, 185); $pg.Step.Font = New-Object System.Drawing.Font('Segoe UI', 10) }
    }
    $page = $pages[$i]
    $title.Text = $page.Head; $subtitle.Text = $page.Sub
    $bNext.Text = $page.NextText
    Update-Nav
    $form.Refresh()
    & $page.OnEnter
    Update-Nav
}
$bNext.Add_Click({
    if ($state.Busy) { return }
    $page = $pages[$script:current]
    if ($page -eq $pDone) { $form.Close(); return }
    if ($page -eq $pBuild) { Start-Build }
    Show-Page ($script:current + 1)
})
$bBack.Add_Click({ if (-not $state.Busy -and $script:current -gt 0) { Show-Page ($script:current - 1) } })
$bCancel.Add_Click({ $form.Close() })
$form.Add_FormClosing({
    param($s, $e)
    if ($state.Busy) { $e.Cancel = $true; return }
})
$form.Add_Shown({ Show-Page 0 })
[void]$form.ShowDialog()
