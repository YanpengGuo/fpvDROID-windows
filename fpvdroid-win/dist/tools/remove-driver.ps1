# fpvDROID: uninstall the WinUSB binding (the sidebar's 删除驱动 button)
#
# Removes every driver package that claims 0bda:b812 -- ours (fpvdroid_b812.inf,
# DriverVer 2099) and the older libwdi one Zadig used to leave behind
# (usb3.0_802.11ac_1200m_adapter.inf, 2012) -- and drops our code-signing
# certificate. Windows then re-picks the inbox Realtek driver on the next
# enumeration, so the adapter goes back to being a WiFi network card.
#
# Note that this is the reverse of what fpvDROID normally wants: only do it to
# tidy up, or to use the dongle as a network adapter again. 重装驱动 undoes it.
#
#   -KeepCert   leave the certificate installed (default removes it)

param([switch]$KeepCert)

$ErrorActionPreference = "Continue"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$log = Join-Path $here "driver-remove.log"
$hwid = "USB\VID_0BDA&PID_B812"
$regBase = "HKLM:\SYSTEM\CurrentControlSet\Enum\USB\VID_0BDA&PID_B812"
$pkgCer = Join-Path $here "winusb\fpvdroid_usb.cer"

function Say($s) {
    Write-Host $s
    try { Add-Content -LiteralPath $log -Value ((Get-Date -Format "HH:mm:ss") + "  " + $s) -Encoding UTF8 } catch { }
}

$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$admin = (New-Object Security.Principal.WindowsPrincipal($id)).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) {
    $a = @("-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", "`"$PSCommandPath`"")
    if ($KeepCert) { $a += "-KeepCert" }
    try { Start-Process -FilePath "powershell.exe" -Verb RunAs -Wait -ArgumentList $a -ErrorAction Stop } catch { }
    exit
}

Say "fpvDROID driver removal - $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')"

function Get-State {
    $r = [pscustomobject]@{ present = $false; service = "" }
    foreach ($k in @(Get-ChildItem -LiteralPath $regBase -ErrorAction SilentlyContinue)) {
        $p = Get-ItemProperty -LiteralPath $k.PSPath -ErrorAction SilentlyContinue
        if (-not $p) { continue }
        if (-not $p.Service) { continue }
        $r.present = $true
        $r.service = "$($p.Service)"
        break
    }
    $r
}

$before = Get-State
Say ("adapter before: present=" + $before.present + " service=" + $before.service)

# Packages we are allowed to remove: only ones whose INF names the 8812BU.
$targets = @("fpvdroid_b812.inf", "usb3.0_802.11ac_1200m_adapter.inf")

Say "enumerating driver packages..."
$text = (& pnputil.exe /enum-drivers 2>&1) -join "`n"
$blocks = [regex]::Split($text, "(?:\r?\n){2,}")
$removed = 0
foreach ($b in $blocks) {
    $pub = [regex]::Match($b, '(?m)^\s*(?:发布名称|Published Name)\s*[:：]\s*(\S+\.inf)')
    $org = [regex]::Match($b, '(?m)^\s*(?:原始名称|Original Name)\s*[:：]\s*(\S+\.inf)')
    if (-not $pub.Success -or -not $org.Success) { continue }
    $original = $org.Groups[1].Value.ToLowerInvariant()
    if ($targets -notcontains $original) { continue }
    $published = $pub.Groups[1].Value
    Say ("removing package " + $published + "  (original " + $original + ")")
    $o = & pnputil.exe /delete-driver $published /uninstall /force 2>&1
    $code = $LASTEXITCODE
    foreach ($ln in $o) { if ("$ln".Trim()) { Say ("  " + ("$ln").Trim()) } }
    if ($code -eq 0 -or $code -eq 3010) { $removed++ } else { Say ("  delete-driver exit=" + $code) }
}

if ($removed -eq 0) { Say "no package for 0bda:b812 found in the store - nothing to remove" }

if (-not $KeepCert) {
    if (Test-Path -LiteralPath $pkgCer) {
        try {
            $c = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2($pkgCer)
            & certutil.exe -delstore Root $c.Thumbprint 2>&1 | Out-Null
            & certutil.exe -delstore TrustedPublisher $c.Thumbprint 2>&1 | Out-Null
            Say ("certificate removed from Root + TrustedPublisher (" + $c.Thumbprint + ")")
        } catch { Say ("could not remove the certificate: " + $_) }
    } else {
        Say "certificate file not found - nothing to remove"
    }
} else {
    Say "certificate kept (-KeepCert)"
}

# Let Windows look at the hardware again so it picks a driver right now.
Say "rescanning hardware..."
& pnputil.exe /scan-devices 2>&1 | ForEach-Object { if ("$_".Trim()) { Say ("  " + ("$_").Trim()) } }
Start-Sleep -Seconds 2

$after = Get-State
if (-not $after.present) {
    Say "adapter is not on the bus right now - replug it, Windows will pick the Realtek driver."
} elseif ($after.service -ieq "WINUSB") {
    Say ("adapter is still on WinUSB - another package still claims it; replug and check Device Manager.")
} else {
    Say ("done - adapter is now on '" + $after.service + "' (back to network-card mode)")
}
Say "重装驱动 (or 打开适配器) puts the WinUSB binding back."
