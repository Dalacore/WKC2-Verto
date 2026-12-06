# sony_update.ps1 -- update 1.01 for White Knight Chronicles II (BLUS30784), straight from Sony's own PS3 update server
# (the same file a PS3 downloads). Dot-sourced by setup_game.ps1. Nothing here is hosted by this project.
#   Get-Wkc2UpdatePkg   download (resumable) and verify; Test-Wkc2UpdatePkg   verify a .pkg the player already has
#   Install-Wkc2UpdatePkg   install a verified .pkg with the player's RPCS3 (rpcs3 --headless --installpkg: no window,
#                           no game start) and check every installed file against tools\game_files.json
# Trust: the file is accepted only if its size, Sony's SHA-1 (over the file minus its last 32 bytes, the value Sony's
# update list publishes), the SHA-1 stored in its last 32 bytes and its full SHA-256 all match the values below. The
# HTTPS connection trusts only Sony's own root certificate "SCEI DNAS Root 05" (pinned by thumbprint, embedded below;
# Windows does not ship it), checked per request -- nothing else in the process is affected.

$Wkc2Update = @{
    Version   = '01.01'
    FileName  = 'UP0367-BLUS30784_00-PATCH0100TO0101P-A0101-V0100-PE.pkg'
    Size      = [int64]208044976
    Sha1Body  = '09bbf3795cd537c670099eec0a9e012884b20244'   # Sony's own value (BLUS30784-ver.xml), file minus last 32 bytes
    Sha256    = '7234d58c0e06174986766c969fa762da165019c1510541e778cc4386285a63a7'
    Urls      = @(
        'https://a0.ww.np.dl.playstation.net/tppkg/np/BLUS30784/BLUS30784_T2/89b2008df7a3f9c9/UP0367-BLUS30784_00-PATCH0100TO0101P-A0101-V0100-PE.pkg',
        'http://b0.ww.np.dl.playstation.net/tppkg/np/BLUS30784/BLUS30784_T2/89b2008df7a3f9c9/UP0367-BLUS30784_00-PATCH0100TO0101P-A0101-V0100-PE.pkg')
    ListUrl   = 'https://a0.ww.np.dl.playstation.net/tpl/np/BLUS30784/BLUS30784-ver.xml'
    RootThumb = 'F22923F218BAB9CD966A1FDEA3C0F434B8663A22'
}

if (-not ('Wkc2SonyPin' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Net;
using System.Net.Security;
using System.Security.Cryptography.X509Certificates;
public static class Wkc2SonyPin {
    // Sony's PS3 update-server root, "SCEI DNAS Root 05" (C=JP, O=Sony Computer Entertainment Inc.), valid 2004-2037.
    // Public: every PS3 and every client of the update server receives it in the TLS handshake.
    const string RootB64 =
        "MIID0jCCArqgAwIBAgIBADANBgkqhkiG9w0BAQUFADBUMQswCQYDVQQGEwJKUDEpMCcGA1UEChMgU29ueSBDb21wdXRlciBFbnRl" +
        "cnRhaW5tZW50IEluYy4xGjAYBgNVBAMTEVNDRUkgRE5BUyBSb290IDA1MB4XDTA0MDcxMjA5MDExOVoXDTM3MTIwNjA5MDExOVow" +
        "VDELMAkGA1UEBhMCSlAxKTAnBgNVBAoTIFNvbnkgQ29tcHV0ZXIgRW50ZXJ0YWlubWVudCBJbmMuMRowGAYDVQQDExFTQ0VJIERO" +
        "QVMgUm9vdCAwNTCCASIwDQYJKoZIhvcNAQEBBQADggEPADCCAQoCggEBANmPeza8PwCqlI7esOGIkoSESnINg72ZD3Ut63jy7Sdo" +
        "thPIvGBqVZWYkIpqJYJd1I4Nh//IpXQCQL0PnJLrh9BBeowqMuf5NNq3Us80Ihiu9CvNEAEO18g3OFV1TYdSwQ5zUsk33OUeI7h4" +
        "aBPDVcZXYeHtdbPLqe4K8igian5prrAD5S6h28t8aAm+qMWRo+bW25B/841XwDGBP7/IxZv8YoiorCo80CVYe6lGoU08eeqQiaHI" +
        "5zAF281DWZSoVfLjJUEWmEnxqr8aOhszRGePi+Ei7UQjHDuZX9rLhDI1zAND+BA259tn/iwOqVXe20OccJllHJcG4Ecmd98f5qMC" +
        "AwEAAaOBrjCBqzAdBgNVHQ4EFgQUxlahM1tPzoN3YgVEhm0gV7Wv2twwfAYDVR0jBHUwc4AUxlahM1tPzoN3YgVEhm0gV7Wv2tyh" +
        "WKRWMFQxCzAJBgNVBAYTAkpQMSkwJwYDVQQKEyBTb255IENvbXB1dGVyIEVudGVydGFpbm1lbnQgSW5jLjEaMBgGA1UEAxMRU0NF" +
        "SSBETkFTIFJvb3QgMDWCAQAwDAYDVR0TBAUwAwEB/zANBgkqhkiG9w0BAQUFAAOCAQEACZPihjwXA27wJ03tEKcHAeFLi8aBw2ys" +
        "H4GwuH1dWb3UpuznWOB0iQT1wQocnEFYCJx5XFEnj4aLWpSHLEq/sSO+my+aPoTEsy20ajF+YLYZm0bZxH50CJYhrkET4C2aC0Xv" +
        "hGp9k1JQ1o0W6+cFT5LTlXapsq8Btt31t+XDPX7RqGV4WGekt3hMT7xRc7JWXdAQijIrbYi8mtbM07KEGnPU6IT8C47+0mSurpwL" +
        "OoWL1tPgo6ePpLNic4quUMgh9RXVjeTyXOMmyYdeUm2gt7qErvQONli+6Epmhm0A2khpIMHSpQjTE8gVrZp42a6+zg1iYy2vFBOm" +
        "iQ17GRUl0A==";
    public const string RootThumbprint = "F22923F218BAB9CD966A1FDEA3C0F434B8663A22";
    static readonly X509Certificate2 Root = new X509Certificate2(Convert.FromBase64String(RootB64));
    public static string LastError = "";

    // Per-request check: the server name must match, and the chain must end at exactly this root.
    public static bool Validate(object sender, X509Certificate certificate, X509Chain chain, SslPolicyErrors errors) {
        if ((errors & SslPolicyErrors.RemoteCertificateNameMismatch) != 0) { LastError = "certificate name mismatch"; return false; }
        if (certificate == null) { LastError = "no certificate"; return false; }
        if (!string.Equals(Root.Thumbprint, RootThumbprint, StringComparison.OrdinalIgnoreCase)) { LastError = "embedded root damaged"; return false; }
        using (var c = new X509Chain()) {
            c.ChainPolicy.RevocationMode = X509RevocationMode.NoCheck;
            c.ChainPolicy.VerificationFlags = X509VerificationFlags.AllowUnknownCertificateAuthority;
            c.ChainPolicy.ExtraStore.Add(Root);
            bool built = c.Build(new X509Certificate2(certificate));
            if (c.ChainElements.Count < 2) { LastError = "certificate not issued by Sony's root"; return false; }
            var top = c.ChainElements[c.ChainElements.Count - 1].Certificate;
            if (!string.Equals(top.Thumbprint, RootThumbprint, StringComparison.OrdinalIgnoreCase)) { LastError = "certificate not issued by Sony's root"; return false; }
            foreach (var st in c.ChainStatus) {
                if (st.Status != X509ChainStatusFlags.UntrustedRoot && st.Status != X509ChainStatusFlags.NoError) { LastError = "certificate problem: " + st.Status; return false; }
            }
            LastError = "";
            return true;
        }
    }
    public static void Pin(HttpWebRequest r) { r.ServerCertificateValidationCallback = Validate; }
}
'@
}

function Test-Wkc2UpdatePkg([string]$Path) {
    # returns '' when the file is Sony's genuine update 1.01, otherwise the reason it is not
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return 'file not found' }
    $len = (Get-Item -LiteralPath $Path).Length
    if ($len -ne $Wkc2Update.Size) { return "wrong size ($len bytes, update 1.01 is $($Wkc2Update.Size))" }
    $fs = [IO.File]::OpenRead($Path)
    try {
        $sha1 = [Security.Cryptography.SHA1]::Create(); $sha256 = [Security.Cryptography.SHA256]::Create()
        $buf = New-Object byte[] (4MB); $bodyLeft = $len - 32; $tail = New-Object byte[] 32; $tailAt = 0
        while ($true) {
            $n = $fs.Read($buf, 0, $buf.Length); if ($n -le 0) { break }
            [void]$sha256.TransformBlock($buf, 0, $n, $null, 0)
            $body = [int][Math]::Min([int64]$n, [Math]::Max([int64]0, $bodyLeft))
            if ($body -gt 0) { [void]$sha1.TransformBlock($buf, 0, $body, $null, 0); $bodyLeft -= $body }
            if ($body -lt $n) { [Array]::Copy($buf, $body, $tail, $tailAt, $n - $body); $tailAt += $n - $body }
            [System.Windows.Forms.Application]::DoEvents()
        }
        [void]$sha1.TransformFinalBlock((New-Object byte[] 0), 0, 0); [void]$sha256.TransformFinalBlock((New-Object byte[] 0), 0, 0)
        $hex = { param($b) -join ($b | ForEach-Object { $_.ToString('x2') }) }
        if ((& $hex $sha1.Hash) -ne $Wkc2Update.Sha1Body) { return 'not the genuine update 1.01 (Sony fingerprint differs)' }
        if ((& $hex $tail[0..19]) -ne $Wkc2Update.Sha1Body) { return 'not the genuine update 1.01 (package checksum differs)' }
        if ((& $hex $sha256.Hash) -ne $Wkc2Update.Sha256) { return 'not the genuine update 1.01 (SHA-256 differs)' }
        return ''
    } finally { $fs.Dispose() }
}

function Get-Wkc2UpdatePkg([string]$Folder, [scriptblock]$Progress) {
    # downloads update 1.01 from Sony into $Folder (resuming a partial download), verifies it; returns the file path.
    # $Progress gets (bytesDone, bytesTotal, sourceHost). Throws with a readable message on failure.
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    New-Item -ItemType Directory -Force $Folder | Out-Null
    $final = Join-Path $Folder $Wkc2Update.FileName
    if ((Test-Path -LiteralPath $final) -and -not (Test-Wkc2UpdatePkg $final)) { return $final }   # already here and genuine
    $part = "$final.part"
    $errors = @()
    foreach ($url in $Wkc2Update.Urls) {
        try {
            $have = if (Test-Path -LiteralPath $part) { (Get-Item -LiteralPath $part).Length } else { [int64]0 }
            if ($have -gt $Wkc2Update.Size) { Remove-Item -LiteralPath $part -Force; $have = 0 }
            if ($have -lt $Wkc2Update.Size) {
                $req = [Net.HttpWebRequest]::Create($url)
                $req.UserAgent = 'WKC2-Verto-Setup/1'; $req.Timeout = 30000; $req.ReadWriteTimeout = 60000
                if ($url.StartsWith('https://')) { [Wkc2SonyPin]::Pin($req) }
                if ($have -gt 0) { $req.AddRange($have) }
                $resp = $req.GetResponse()
                try {
                    $append = $have -gt 0 -and [int]$resp.StatusCode -eq 206
                    if (-not $append) { $have = 0 }
                    $total = if ($append) { $have + $resp.ContentLength } else { $resp.ContentLength }
                    if ($total -ne $Wkc2Update.Size) { throw "the server offers $total bytes, update 1.01 is $($Wkc2Update.Size)" }
                    $in = $resp.GetResponseStream()
                    $out = New-Object IO.FileStream($part, $(if ($append) { [IO.FileMode]::Append } else { [IO.FileMode]::Create }), [IO.FileAccess]::Write)
                    try {
                        $buf = New-Object byte[] (1MB); $done = $have; $tick = [Environment]::TickCount
                        while (($n = $in.Read($buf, 0, $buf.Length)) -gt 0) {
                            $out.Write($buf, 0, $n); $done += $n
                            if ($Progress -and ([Environment]::TickCount - $tick -gt 200 -or $done -eq $total)) { & $Progress $done $total ([Uri]$url).Host; $tick = [Environment]::TickCount }
                        }
                    } finally { $out.Dispose(); $in.Dispose() }
                } finally { $resp.Close() }
            }
            if ($Progress) { & $Progress ([int64]-1) $Wkc2Update.Size 'checking' }   # ([int64]-1): a bare -1 would arrive as text
            $why = Test-Wkc2UpdatePkg $part
            if ($why) { Remove-Item -LiteralPath $part -Force; throw $why }
            Move-Item -LiteralPath $part -Destination $final -Force
            return $final
        } catch {
            $msg = $_.Exception.Message
            if ([Wkc2SonyPin]::LastError) { $msg += " ($([Wkc2SonyPin]::LastError))" }
            if ($env:WKC2_SETUP_DEBUG) { $msg += " [at " + ($_.ScriptStackTrace -split "`n")[0] + "]" }
            $errors += "$(([Uri]$url).Host): $msg"
        }
    }
    throw ("Could not download update 1.01 from Sony. " + ($errors -join '; '))
}

function Get-Wkc2Rpcs3Hdd0([string]$Rpcs3Exe) {
    # where this RPCS3 keeps dev_hdd0 (config\vfs.yml; default <rpcs3 folder>\dev_hdd0)
    $dir = Split-Path $Rpcs3Exe -Parent
    $vfs = Join-Path $dir 'config\vfs.yml'
    if (Test-Path -LiteralPath $vfs) {
        $line = Get-Content -LiteralPath $vfs | Where-Object { $_ -match '^\s*/dev_hdd0/:\s*(.+?)\s*$' } | Select-Object -First 1
        if ($line -and $line -match '^\s*/dev_hdd0/:\s*(.+?)\s*$') {
            $p = $Matches[1].Trim('"', "'") -replace '\$\(EmulatorDir\)', ($dir.TrimEnd('\') + '\')
            if ($p) { return $p.TrimEnd('/', '\') }
        }
    }
    return Join-Path $dir 'dev_hdd0'
}

function Install-Wkc2UpdatePkg([string]$Rpcs3Exe, [string]$Pkg, $Manifest, [scriptblock]$Say, [switch]$AllowReplace) {
    # installs a verified update 1.01 with the player's RPCS3 and checks the result; returns the installed
    # dev_hdd0\game\BLUS30784 folder. Headless mode: RPCS3 shows no window and does not start the game.
    # An existing BLUS30784 folder that differs (e.g. edited for an online server) is never replaced without -AllowReplace.
    $why = Test-Wkc2UpdatePkg $Pkg
    if ($why) { throw "This is not Sony's genuine update 1.01: $why" }
    $target = Join-Path (Get-Wkc2Rpcs3Hdd0 $Rpcs3Exe) 'game\BLUS30784'
    $update = @($Manifest.files | Where-Object { $_.path.StartsWith('game/BLUS30784/') })
    $check = {
        foreach ($e in $update) {
            $f = Join-Path $target ($e.path.Substring(15) -replace '/', '\')
            if (-not (Test-Path -LiteralPath $f)) { return "missing $($e.path.Substring(15))" }
            if ((Get-Item -LiteralPath $f).Length -ne $e.size) { return "wrong size: $($e.path.Substring(15))" }
            if ((Get-FileHash -LiteralPath $f -Algorithm SHA256).Hash.ToLower() -ne $e.sha256) { return "different file: $($e.path.Substring(15))" }
        }
        return ''
    }
    if (-not (& $check)) { if ($Say) { & $Say 'Update 1.01 is already installed in your RPCS3.' }; return $target }
    if ((Test-Path -LiteralPath $target) -and -not $AllowReplace) {
        throw "REPLACE? Your RPCS3 already has a BLUS30784 folder that differs from update 1.01 ($(& $check)). Installing would replace those files."
    }
    if ($Say) { & $Say 'Installing update 1.01 with your RPCS3 (no window opens)...' }
    $p = Start-Process -FilePath $Rpcs3Exe -ArgumentList @('--headless', '--installpkg', "`"$Pkg`"") -WorkingDirectory (Split-Path $Rpcs3Exe -Parent) -PassThru -WindowStyle Hidden
    $t0 = Get-Date
    while (-not $p.HasExited -and ((Get-Date) - $t0).TotalSeconds -lt 300) { Start-Sleep -Milliseconds 250; [System.Windows.Forms.Application]::DoEvents() }
    if (-not $p.HasExited) { try { $p.Kill() } catch { } ; throw 'RPCS3 did not finish installing within 5 minutes.' }
    # judged by the files, not RPCS3's exit code (some builds end with an error code after a successful install)
    $bad = & $check
    if ($bad) { throw "RPCS3 did not install update 1.01 correctly ($bad). Update RPCS3, or install the update in RPCS3 yourself (File > Install Packages)." }
    return $target
}
