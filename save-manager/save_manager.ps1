# save_manager.ps1 -- WKC2 Verto Save Manager: bring your White Knight Chronicles II saves from RPCS3 into the PC game
# (Import), or copy PC saves back into RPCS3 (Export). Run it with "Save Manager.bat".
#
# How saves differ: RPCS3 (like a PS3) keeps a binary PARAM.SFO in each save folder and marks protected files with
# '*<name>' keys; the PC game keeps a text PARAM.SFO (TITLE=/SUB_TITLE=/DETAIL=/ATTRIBUTE=/LIST_PARAM=) and lists
# protected files in PARAM.PFD. The data files (SYS-DATA, ICON0.PNG) are byte-identical in both.
# Safety: the source of a copy is never changed; whatever a copy would replace is first copied to
# <game folder>\save-backups\<time>-<what>\; an imported save's original binary PARAM.SFO is kept in
# <game folder>\save-backups\meta\<save>\ so an Export can rebuild an RPCS3-valid one. Nothing is ever deleted.
param([string]$GameFolder = '', [string]$Rpcs3Folder = '')
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
[System.Windows.Forms.Application]::EnableVisualStyles()
Add-Type -Namespace Wkc2SaveUi -Name Dpi -MemberDefinition '[DllImport("user32.dll")] public static extern bool SetProcessDPIAware();'
[void][Wkc2SaveUi.Dpi]::SetProcessDPIAware()
$gfx = [System.Drawing.Graphics]::FromHwnd([IntPtr]::Zero); $scale = $gfx.DpiX / 96.0; $gfx.Dispose()
function Pt([double]$x, [double]$y) { New-Object System.Drawing.Point([int][math]::Round($x * $script:scale), [int][math]::Round($y * $script:scale)) }
function Sz([double]$w, [double]$h) { New-Object System.Drawing.Size([int][math]::Round($w * $script:scale), [int][math]::Round($h * $script:scale)) }

if (-not ('Wkc2Saves' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;

public class PsfEntry { public string Key; public ushort Fmt; public uint Max; public byte[] Raw; }

public static class Wkc2Saves {
    public const string GamePrefix = "BLUS30784";
    static readonly string[] NativeKeys = { "TITLE", "SUB_TITLE", "DETAIL", "ATTRIBUTE", "LIST_PARAM" };

    // ---- binary PARAM.SFO (PSF)
    public static List<PsfEntry> PsfRead(string path) {
        byte[] d = File.ReadAllBytes(path);
        if (d.Length < 20 || d[0] != 0 || d[1] != (byte)'P' || d[2] != (byte)'S' || d[3] != (byte)'F') throw new InvalidDataException("not a binary PARAM.SFO: " + path);
        uint kt = BitConverter.ToUInt32(d, 8), dt = BitConverter.ToUInt32(d, 12), n = BitConverter.ToUInt32(d, 16);
        var o = new List<PsfEntry>();
        for (int i = 0; i < n; i++) {
            int b = 20 + i * 16;
            ushort ko = BitConverter.ToUInt16(d, b), fmt = BitConverter.ToUInt16(d, b + 2);
            uint ln = BitConverter.ToUInt32(d, b + 4), mx = BitConverter.ToUInt32(d, b + 8), dofs = BitConverter.ToUInt32(d, b + 12);
            int ks = (int)(kt + ko), ke = Array.IndexOf(d, (byte)0, ks);
            var raw = new byte[ln]; Array.Copy(d, (int)(dt + dofs), raw, 0, (int)ln);
            o.Add(new PsfEntry { Key = Encoding.ASCII.GetString(d, ks, ke - ks), Fmt = fmt, Max = mx, Raw = raw });
        }
        return o;
    }
    public static void PsfWrite(string path, List<PsfEntry> entries) {
        var sorted = entries.OrderBy(e => e.Key, StringComparer.Ordinal).ToList();
        var keys = new MemoryStream(); var data = new MemoryStream(); var table = new MemoryStream();
        foreach (var e in sorted) {
            byte[] raw = e.Raw;
            if (e.Fmt == 0x0204 && (raw.Length == 0 || raw[raw.Length - 1] != 0)) raw = raw.Concat(new byte[] { 0 }).ToArray();
            uint mx = Math.Max(e.Max, (uint)raw.Length); mx = (mx + 3) & ~3u;
            W16(table, (ushort)keys.Length); W16(table, e.Fmt); W32(table, (uint)raw.Length); W32(table, mx); W32(table, (uint)data.Length);
            var kb = Encoding.ASCII.GetBytes(e.Key); keys.Write(kb, 0, kb.Length); keys.WriteByte(0);
            data.Write(raw, 0, raw.Length); for (uint p = (uint)raw.Length; p < mx; p++) data.WriteByte(0);
        }
        while (keys.Length % 4 != 0) keys.WriteByte(0);
        uint kt = 20 + (uint)table.Length, dt = kt + (uint)keys.Length;
        var o = new MemoryStream();
        o.Write(new byte[] { 0, (byte)'P', (byte)'S', (byte)'F' }, 0, 4); W32(o, 0x101); W32(o, kt); W32(o, dt); W32(o, (uint)sorted.Count);
        table.WriteTo(o); keys.WriteTo(o); data.WriteTo(o);
        File.WriteAllBytes(path, o.ToArray());
    }
    static void W16(Stream s, ushort v) { s.Write(BitConverter.GetBytes(v), 0, 2); }
    static void W32(Stream s, uint v) { s.Write(BitConverter.GetBytes(v), 0, 4); }
    static byte[] Str(List<PsfEntry> e, string key) {
        var x = e.FirstOrDefault(p => p.Key == key);
        if (x == null) return new byte[0];
        int z = Array.IndexOf(x.Raw, (byte)0); return z < 0 ? x.Raw : x.Raw.Take(z).ToArray();
    }
    static long Int(List<PsfEntry> e, string key) {
        var x = e.FirstOrDefault(p => p.Key == key);
        return x == null || x.Raw.Length < 4 ? 0 : BitConverter.ToUInt32(x.Raw, 0);
    }
    static uint? Flag(List<PsfEntry> e, string key) {
        var x = e.FirstOrDefault(p => p.Key == key && p.Fmt == 0x0404);
        return x == null ? (uint?)null : BitConverter.ToUInt32(x.Raw, 0);
    }
    static string Dec(byte[] b) { return Encoding.UTF8.GetString(b).Replace("\uFFFD", ""); }
    static byte[] Cat(params byte[][] parts) { return parts.SelectMany(p => p).ToArray(); }
    static byte[] A(string s) { return Encoding.ASCII.GetBytes(s); }

    // ---- the PC game's text PARAM.SFO; DETAIL may span several lines
    public static Dictionary<string, byte[]> NativeSfo(string dir) {
        var o = new Dictionary<string, byte[]>(); string last = null;
        string f = Path.Combine(dir, "PARAM.SFO"); if (!File.Exists(f)) return o;
        byte[] d = File.ReadAllBytes(f);
        var lines = new List<byte[]>(); int s = 0;
        for (int i = 0; i <= d.Length; i++) if (i == d.Length || d[i] == (byte)'\n') { lines.Add(d.Skip(s).Take(i - s).ToArray()); s = i + 1; }
        foreach (var line in lines) {
            int eq = Array.IndexOf(line, (byte)'=');
            string k = eq < 0 ? null : Encoding.ASCII.GetString(line, 0, eq);
            if (eq >= 0 && NativeKeys.Contains(k)) { o[k] = line.Skip(eq + 1).ToArray(); last = k; }
            else if (last == "DETAIL") o["DETAIL"] = Cat(o["DETAIL"], new byte[] { (byte)'\n' }, line);
        }
        if (o.ContainsKey("DETAIL")) {
            var v = o["DETAIL"]; bool endNl = v.Length > 0 && v[v.Length - 1] == (byte)'\n';
            int n = v.Length; while (n > 0 && v[n - 1] == (byte)'\n') n--;
            o["DETAIL"] = Cat(v.Take(n).ToArray(), endNl ? new byte[] { (byte)'\n' } : new byte[0]);
        }
        return o;
    }

    // ---- listing: label lines "<folder>  <detail or subtitle>  --  <subtitle>"
    public static List<string[]> ListRpcs3(string rpcs3Root) {
        var o = new List<string[]>();
        var home = Path.Combine(rpcs3Root, "dev_hdd0", "home");
        if (!Directory.Exists(home)) return o;
        foreach (var sd in Directory.GetDirectories(home).OrderBy(x => x, StringComparer.Ordinal).Select(u => Path.Combine(u, "savedata")).Where(Directory.Exists))
            foreach (var d in Directory.GetDirectories(sd, GamePrefix + "*").OrderBy(x => x, StringComparer.Ordinal)) {
                var sfo = Path.Combine(d, "PARAM.SFO"); if (!File.Exists(sfo)) continue;
                try { var e = PsfRead(sfo); o.Add(new[] { d, Path.GetFileName(d), Dec(Str(e, "SUB_TITLE")), Dec(Str(e, "DETAIL")).Trim() }); }
                catch { o.Add(new[] { d, Path.GetFileName(d), "(unreadable PARAM.SFO)", "" }); }
            }
        return o;
    }
    public static List<string[]> ListNative(string nativeRoot) {
        var o = new List<string[]>();
        if (!Directory.Exists(nativeRoot)) return o;
        foreach (var d in Directory.GetDirectories(nativeRoot, GamePrefix + "*").OrderBy(x => x, StringComparer.Ordinal)) {
            if (!File.Exists(Path.Combine(d, "PARAM.SFO"))) continue;
            var r = NativeSfo(d); byte[] sub, det;
            r.TryGetValue("SUB_TITLE", out sub); r.TryGetValue("DETAIL", out det);
            o.Add(new[] { d, Path.GetFileName(d), Dec(sub ?? new byte[0]), Dec(det ?? new byte[0]).Trim() });
        }
        return o;
    }
    public static List<string> Rpcs3SavedataDirs(string rpcs3Root) {
        var home = Path.Combine(rpcs3Root, "dev_hdd0", "home");
        if (!Directory.Exists(home)) return new List<string>();
        return Directory.GetDirectories(home).OrderBy(x => x, StringComparer.Ordinal).Select(u => Path.Combine(u, "savedata")).Where(Directory.Exists).ToList();
    }

    // ---- copies
    static string Backup(string path, string backupRoot, string tag) {
        if (!Directory.Exists(path)) return null;
        string dst = Path.Combine(backupRoot, DateTime.Now.ToString("yyyyMMdd-HHmmss") + "-" + tag, Path.GetFileName(path));
        CopyDir(path, dst);
        return dst;
    }
    static void CopyDir(string src, string dst) {
        Directory.CreateDirectory(dst);
        foreach (var f in Directory.GetFiles(src)) CopyFile(f, Path.Combine(dst, Path.GetFileName(f)));
        foreach (var d in Directory.GetDirectories(src)) CopyDir(d, Path.Combine(dst, Path.GetFileName(d)));
    }
    static void CopyFile(string src, string dst) {
        File.Copy(src, dst, true);
        File.SetLastWriteTimeUtc(dst, File.GetLastWriteTimeUtc(src));
    }
    static List<string> DataFiles(string dir) {
        return Directory.GetFiles(dir).Select(Path.GetFileName).Where(f => f != "PARAM.SFO" && f != "PARAM.PFD").OrderBy(f => f, StringComparer.Ordinal).ToList();
    }

    public static List<string> ImportSave(string srcDir, string nativeRoot, string backupRoot, string metaRoot) {
        var log = new List<string>();
        var e = PsfRead(Path.Combine(srcDir, "PARAM.SFO"));
        string name = Path.GetFileName(srcDir), dst = Path.Combine(nativeRoot, name);
        var b = Backup(dst, backupRoot, "pc-game-before-import");
        if (b != null) { log.Add("backed up the PC game's " + name + " to " + b); Directory.Delete(dst, true); }
        Directory.CreateDirectory(dst);
        var secure = new List<string>();
        foreach (var f in Directory.GetFiles(srcDir).Select(Path.GetFileName)) {
            if (f == "PARAM.SFO" || f == "PARAM.PFD") continue;
            CopyFile(Path.Combine(srcDir, f), Path.Combine(dst, f));
            if (Flag(e, "*" + f) == 1) secure.Add(f);
        }
        var nl = new byte[] { (byte)'\n' };
        var text = Cat(A("TITLE="), Str(e, "TITLE"), nl, A("SUB_TITLE="), Str(e, "SUB_TITLE"), nl, A("DETAIL="), Str(e, "DETAIL"), nl,
                       A("ATTRIBUTE=" + Int(e, "ATTRIBUTE")), nl, A("LIST_PARAM="), Str(e, "SAVEDATA_LIST_PARAM"), nl);
        File.WriteAllBytes(Path.Combine(dst, "PARAM.SFO"), text);
        if (secure.Count > 0) File.WriteAllBytes(Path.Combine(dst, "PARAM.PFD"), A(string.Concat(secure.Select(s => s + "\n"))));
        string meta = Path.Combine(metaRoot, name); Directory.CreateDirectory(meta);
        CopyFile(Path.Combine(srcDir, "PARAM.SFO"), Path.Combine(meta, "PARAM.SFO.bin"));
        log.Add("imported " + name + " into the PC game (protected files: " + (secure.Count > 0 ? string.Join(", ", secure) : "none") + ")");
        return log;
    }

    public static List<string> ExportSave(string nativeDir, string rpcs3Savedata, string backupRoot, string metaRoot) {
        var log = new List<string>();
        string name = Path.GetFileName(nativeDir), dst = Path.Combine(rpcs3Savedata, name);
        string template = Path.Combine(metaRoot, name, "PARAM.SFO.bin");
        if (!File.Exists(template) && File.Exists(Path.Combine(dst, "PARAM.SFO"))) template = Path.Combine(dst, "PARAM.SFO");
        if (!File.Exists(template)) {
            var c = new List<string>();
            if (Directory.Exists(metaRoot)) c.AddRange(Directory.GetDirectories(metaRoot).Select(m => Path.Combine(m, "PARAM.SFO.bin")).Where(File.Exists));
            if (Directory.Exists(rpcs3Savedata)) c.AddRange(Directory.GetDirectories(rpcs3Savedata, GamePrefix + "*").Select(m => Path.Combine(m, "PARAM.SFO")).Where(File.Exists));
            if (c.Count == 0) throw new InvalidOperationException("There is no RPCS3 save of this game to model the export on. Import any save once first, or start the game once in RPCS3 and save.");
            template = c[0];
        }
        var entries = PsfRead(template).Where(x => !x.Key.StartsWith("*") && x.Key != "RPCS3_BLIST").ToList();
        var raw = NativeSfo(nativeDir);
        Func<string, byte[]> rv = k => raw.ContainsKey(k) ? raw[k] : new byte[0];
        Action<string, byte[], ushort, uint> put = (key, value, fmt, mx) => {
            var old = entries.FirstOrDefault(x => x.Key == key);
            entries = entries.Where(x => x.Key != key).ToList();
            entries.Add(new PsfEntry { Key = key, Fmt = fmt, Max = Math.Max(mx, old != null ? old.Max : 0), Raw = value });
        };
        put("TITLE", rv("TITLE"), 0x0204, 0); put("SUB_TITLE", rv("SUB_TITLE"), 0x0204, 0);
        put("DETAIL", rv("DETAIL"), 0x0204, 0); put("SAVEDATA_LIST_PARAM", rv("LIST_PARAM"), 0x0204, 0);
        put("SAVEDATA_DIRECTORY", A(name), 0x0204, 0);
        var secure = new HashSet<string>();
        var pfd = Path.Combine(nativeDir, "PARAM.PFD");
        if (File.Exists(pfd)) foreach (var s in File.ReadAllText(pfd).Split((char[])null, StringSplitOptions.RemoveEmptyEntries)) secure.Add(s);
        var files = DataFiles(nativeDir);
        foreach (var f in files) put("*" + f, BitConverter.GetBytes((uint)(secure.Contains(f) ? 1 : 0)), 0x0404, 4);
        put("RPCS3_BLIST", Encoding.UTF8.GetBytes(string.Join("/", files)), 0x0204, 0);
        var b = Backup(dst, backupRoot, "rpcs3-before-export");
        if (b != null) { log.Add("backed up the RPCS3 " + name + " to " + b); Directory.Delete(dst, true); }
        Directory.CreateDirectory(dst);
        foreach (var f in files) CopyFile(Path.Combine(nativeDir, f), Path.Combine(dst, f));
        PsfWrite(Path.Combine(dst, "PARAM.SFO"), entries);
        log.Add("exported " + name + " to RPCS3 (" + dst + ")");
        return log;
    }
}
'@
}

# ---------------------------------------------------------------- where things are
$cfgFile = Join-Path $env:APPDATA 'WKC2 Verto\save-manager.json'
$cfg = @{ game = ''; rpcs3 = '' }
if (Test-Path -LiteralPath $cfgFile) { try { $j = Get-Content -LiteralPath $cfgFile -Raw | ConvertFrom-Json; $cfg.game = "$($j.game)"; $cfg.rpcs3 = "$($j.rpcs3)" } catch { } }
# installed copy: <game folder>\system\save_manager.ps1 -> the game folder is its parent
$installedIn = Split-Path $PSScriptRoot -Parent
if (-not $GameFolder -and (Test-Path -LiteralPath (Join-Path $installedIn 'WKC2Native.exe'))) { $GameFolder = $installedIn }
if (-not $GameFolder) { $GameFolder = $cfg.game }
if (-not $Rpcs3Folder) { $Rpcs3Folder = $cfg.rpcs3 }
if (-not $Rpcs3Folder) {
    $run = Get-Process rpcs3 -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($run -and $run.Path) { $Rpcs3Folder = Split-Path $run.Path -Parent }
}
function Save-Cfg {
    New-Item -ItemType Directory -Force (Split-Path $cfgFile) | Out-Null
    @{ game = $tGame.Text.Trim(); rpcs3 = $tRp.Text.Trim() } | ConvertTo-Json | Set-Content -LiteralPath $cfgFile -Encoding UTF8
}
function Native-Root { Join-Path $tGame.Text.Trim() 'gamedata\dev_hdd0\home\00000001\savedata' }
function Backup-Root { Join-Path $tGame.Text.Trim() 'save-backups' }
function Meta-Root { Join-Path (Backup-Root) 'meta' }

# ---------------------------------------------------------------- window
$form = New-Object System.Windows.Forms.Form
$form.Text = 'White Knight Chronicles II (PC) - Save Manager'
$form.ClientSize = (Sz 960 640); $form.StartPosition = 'CenterScreen'
$form.Font = New-Object System.Drawing.Font('Segoe UI', 10)
$ico = Join-Path $PSScriptRoot 'wkcii.ico'
if (-not (Test-Path -LiteralPath $ico)) { $ico = Join-Path $PSScriptRoot '..\assets\wkcii.ico' }
if (Test-Path -LiteralPath $ico) { $form.Icon = New-Object System.Drawing.Icon((Resolve-Path -LiteralPath $ico).Path) }
function Add-Ctl($c, $x, $y, $w, $h) { $c.Location = (Pt $x $y); $c.Size = (Sz $w $h); $form.Controls.Add($c); $c }
function New-Label([string]$t, [bool]$bold = $false) { $l = New-Object System.Windows.Forms.Label; $l.Text = $t; if ($bold) { $l.Font = New-Object System.Drawing.Font('Segoe UI', 10, [System.Drawing.FontStyle]::Bold) }; $l }
function New-Button([string]$t) { $b = New-Object System.Windows.Forms.Button; $b.Text = $t; $b.UseVisualStyleBackColor = $true; $b }
function Pick-Folder($box, [string]$why) {
    $d = New-Object System.Windows.Forms.FolderBrowserDialog; $d.Description = $why
    if ($box.Text -and (Test-Path -LiteralPath $box.Text)) { $d.SelectedPath = $box.Text }
    if ($d.ShowDialog() -eq 'OK') { $box.Text = $d.SelectedPath; Refresh-Lists }
}

Add-Ctl (New-Label 'Your RPCS3 folder (the one with dev_hdd0 inside):' $true) 16 12 600 24 | Out-Null
$tRp = Add-Ctl (New-Object System.Windows.Forms.TextBox) 16 38 816 28
$bRp = Add-Ctl (New-Button 'Browse...') 840 37 104 30
Add-Ctl (New-Label 'Your White Knight Chronicles II (PC) game folder:' $true) 16 76 600 24 | Out-Null
$tGame = Add-Ctl (New-Object System.Windows.Forms.TextBox) 16 102 816 28
$bGame = Add-Ctl (New-Button 'Browse...') 840 101 104 30
Add-Ctl (New-Label 'Saves in RPCS3' $true) 16 144 440 24 | Out-Null
Add-Ctl (New-Label 'Saves in the PC game' $true) 504 144 440 24 | Out-Null
$lR = Add-Ctl (New-Object System.Windows.Forms.ListBox) 16 170 440 260
$lN = Add-Ctl (New-Object System.Windows.Forms.ListBox) 504 170 440 260
foreach ($l in $lR, $lN) { $l.SelectionMode = 'MultiExtended'; $l.HorizontalScrollbar = $true; $l.IntegralHeight = $false }
$bImp = Add-Ctl (New-Button 'Import selected  ->  PC game') 16 438 440 36
$bExp = Add-Ctl (New-Button '<-  Export selected to RPCS3') 504 438 440 36
$bRef = Add-Ctl (New-Button 'Refresh') 16 484 120 32
$bBak = Add-Ctl (New-Button 'Open backups folder') 146 484 200 32
$log = Add-Ctl (New-Object System.Windows.Forms.TextBox) 16 526 928 100
$log.Multiline = $true; $log.ReadOnly = $true; $log.ScrollBars = 'Vertical'; $log.Font = New-Object System.Drawing.Font('Consolas', 9.5)
function Say([string]$t) { $log.AppendText($t + "`r`n") }

$script:rs = @(); $script:ns = @()
function Label-Of($s) {
    $detail = ($s[3] -replace "`r?`n", '  |  ') -replace [char]0x3000, ' '
    if ($detail) { '{0}   {1}   ({2})' -f $s[1], $detail, $s[2] } else { '{0}   {1}' -f $s[1], $s[2] }
}
function Refresh-Lists {
    $lR.Items.Clear(); $lN.Items.Clear()
    $script:rs = @(); $script:ns = @()
    $rp = $tRp.Text.Trim(); $gf = $tGame.Text.Trim()
    if ($rp -and (Test-Path -LiteralPath $rp)) { $script:rs = @([Wkc2Saves]::ListRpcs3($rp)) }
    if ($gf -and (Test-Path -LiteralPath $gf)) { $script:ns = @([Wkc2Saves]::ListNative((Native-Root))) }
    foreach ($s in $script:rs) { [void]$lR.Items.Add((Label-Of $s)) }
    foreach ($s in $script:ns) { [void]$lN.Items.Add((Label-Of $s)) }
    if ($rp -and -not $script:rs.Count) { Say "No White Knight Chronicles II saves found in $rp\dev_hdd0\home\...\savedata." }
    if ($gf -and -not (Test-Path -LiteralPath (Join-Path $gf 'disc'))) { Say "$gf does not look like a game folder made by Setup (no disc folder)." }
    Save-Cfg
}
function Game-Running {
    $gf = $tGame.Text.Trim()
    @(Get-Process WKC2Native -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith($gf, 'OrdinalIgnoreCase') }).Count -gt 0
}
$bRp.Add_Click({ Pick-Folder $tRp 'Pick your RPCS3 folder (the one with dev_hdd0 inside)' })
$bGame.Add_Click({ Pick-Folder $tGame 'Pick your White Knight Chronicles II (PC) game folder' })
$bRef.Add_Click({ Refresh-Lists })
$bBak.Add_Click({ $p = Backup-Root; New-Item -ItemType Directory -Force $p | Out-Null; Start-Process explorer.exe $p })
$bImp.Add_Click({
    $pick = @($lR.SelectedIndices | ForEach-Object { $script:rs[$_] })
    if (-not $pick.Count) { Say 'Select one or more saves on the left first.'; return }
    if (-not $tGame.Text.Trim()) { Say 'Choose your game folder first.'; return }
    if (Game-Running) { [void][System.Windows.Forms.MessageBox]::Show($form, 'Close White Knight Chronicles II first, then import.', 'Game running', 'OK', 'Warning'); return }
    $names = ($pick | ForEach-Object { $_[1] }) -join ', '
    $q = "Copy $names into the PC game?`n`nA PC save with the same name is backed up first (save-backups in the game folder). Your RPCS3 saves are only read."
    if ([System.Windows.Forms.MessageBox]::Show($form, $q, 'Import', 'YesNo', 'Question') -ne 'Yes') { return }
    foreach ($s in $pick) { try { foreach ($l in [Wkc2Saves]::ImportSave($s[0], (Native-Root), (Backup-Root), (Meta-Root))) { Say $l } } catch { Say "ERROR ($($s[1])): $($_.Exception.Message)" } }
    Refresh-Lists
})
$bExp.Add_Click({
    $pick = @($lN.SelectedIndices | ForEach-Object { $script:ns[$_] })
    if (-not $pick.Count) { Say 'Select one or more saves on the right first.'; return }
    $dirs = @([Wkc2Saves]::Rpcs3SavedataDirs($tRp.Text.Trim()))
    if (-not $dirs.Count) { Say 'Could not find dev_hdd0\home\...\savedata in the RPCS3 folder.'; return }
    if (Get-Process rpcs3 -ErrorAction SilentlyContinue) { [void][System.Windows.Forms.MessageBox]::Show($form, 'Close RPCS3 first, then export.', 'RPCS3 running', 'OK', 'Warning'); return }
    $names = ($pick | ForEach-Object { $_[1] }) -join ', '
    $q = "Copy $names INTO RPCS3 ($($dirs[0]))?`n`nThe RPCS3 save with the same name is backed up first (save-backups in the game folder), then replaced."
    if ([System.Windows.Forms.MessageBox]::Show($form, $q, 'Export to RPCS3', 'YesNo', 'Question') -ne 'Yes') { return }
    foreach ($s in $pick) { try { foreach ($l in [Wkc2Saves]::ExportSave($s[0], $dirs[0], (Backup-Root), (Meta-Root))) { Say $l } } catch { Say "ERROR ($($s[1])): $($_.Exception.Message)" } }
    Refresh-Lists
})

$tRp.Text = $Rpcs3Folder; $tGame.Text = $GameFolder
$form.Add_Shown({
    Say 'Pick saves on the left and press Import to bring them into the PC game. Import only reads your RPCS3 saves.'
    Refresh-Lists
})
[void]$form.ShowDialog()
