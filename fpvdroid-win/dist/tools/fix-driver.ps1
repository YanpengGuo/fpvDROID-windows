# fpvDROID: bind WinUSB to the RTL8812BU (0bda:b812)
#
# Why this is needed at all: the 8812BU negotiates USB 2 until a driver performs
# the chip's USB23_SW_MODE switch, which Realtek's own driver does at probe.
# Windows also ships a Realtek "Net" driver (netrtwlane6.inf, 2021) that matches
# this adapter, so after a re-enumeration it can take the device back and libusb
# can no longer open it. This script makes sure our WinUSB binding is in place.
#
# Since v1.0.13 the driver package ships inside the zip (tools\winusb): a fresh
# machine needs no Zadig. The package declares DriverVer 2099, which outranks the
# inbox Realtek net driver, so once installed Windows stops handing the adapter
# over and there is nothing left to rebind on every open.
#
#   -Watch <seconds>   keep watching: rebind again whenever the adapter shows up
#                      under another driver. fpvDROID starts it that way only
#                      when it finds the adapter on the wrong driver.
#
# fpvDROID runs this for you (and from the sidebar's 重装驱动 button); you do not
# need to start it by hand. 修复驱动.bat stays as a fallback.
#
# Speed note: this used to ask Get-PnpDevice / Get-PnpDeviceProperty what driver
# the adapter had. On some machines the CIM layer takes 20+ seconds to answer,
# which made "open adapter" feel stuck. Everything here now reads the device's
# class/service straight from the USB enum registry key (about a millisecond),
# and the WinUSB INF lookup is cached between runs.

param([int]$Watch = 0)

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$log = Join-Path $here "driver-fix.log"
$hwid = "USB\VID_0BDA&PID_B812"
$regBase = "HKLM:\SYSTEM\CurrentControlSet\Enum\USB\VID_0BDA&PID_B812"
$infCache = Join-Path $here "winusb-inf.txt"
$pkgDir = Join-Path $here "winusb"
$pkgInf = Join-Path $pkgDir "fpvdroid_b812.inf"
$pkgCer = Join-Path $pkgDir "fpvdroid_usb.cer"

function Say($s) {
    Write-Host $s
    try { Add-Content -LiteralPath $log -Value ((Get-Date -Format "HH:mm:ss") + "  " + $s) -Encoding UTF8 } catch { }
}

$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$admin = (New-Object Security.Principal.WindowsPrincipal($id)).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) {
    $a = @("-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", "`"$PSCommandPath`"")
    if ($Watch -gt 0) { $a += @("-Watch", "$Watch") }
    try { Start-Process -FilePath "powershell.exe" -Verb RunAs -Wait -ArgumentList $a -ErrorAction Stop } catch { }
    exit
}

if (-not (Test-Path -LiteralPath $log)) { New-Item -ItemType File -Path $log -Force | Out-Null }
Say "fpvDROID driver fix - $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')"

# Registry instead of CIM: a millisecond instead of tens of seconds.
function Get-State {
    $r = [pscustomobject]@{ present = $false; service = ""; guid = ""; desc = ""; driver = "" }
    foreach ($k in @(Get-ChildItem -LiteralPath $regBase -ErrorAction SilentlyContinue)) {
        $p = Get-ItemProperty -LiteralPath $k.PSPath -ErrorAction SilentlyContinue
        if (-not $p) { continue }
        if (-not $p.Service) { continue }
        $r.present = $true
        $r.service = "$($p.Service)"
        $r.guid = "$($p.ClassGUID)"
        $r.desc = "$($p.DeviceDesc)"
        $r.driver = "$($p.Driver)"
        break
    }
    $r
}

function Test-Winusb($s) { $s.present -and ($s.service -ieq "WINUSB") }

# Is the adapter already running the package we ship (and not some older libwdi
# one)? Read the class registration the device points at; the INF's Provider
# line tells us whose package it is.
function Device-Uses-Bundled($st) {
    if (-not $st.driver) { return $false }
    $key = "HKLM:\SYSTEM\CurrentControlSet\Control\Class\$($st.driver)"
    $d = Get-ItemProperty -LiteralPath $key -ErrorAction SilentlyContinue
    if (-not $d -or -not $d.InfPath) { return $false }
    $inf = Join-Path $env:WINDIR ("INF\" + $d.InfPath)
    if (-not (Test-Path -LiteralPath $inf)) { return $false }
    $head = Get-Content -LiteralPath $inf -TotalCount 40 -Encoding Unicode -ErrorAction SilentlyContinue
    if (-not $head) { return $false }
    return (($head -join "`n") -match 'Provider\s*=\s*"fpvDROID"')
}

# Is our package present in the store at all (installed on some other port)?
function Have-Bundled {
    foreach ($f in Get-ChildItem (Join-Path $env:WINDIR "INF\oem*.inf") -ErrorAction SilentlyContinue) {
        $head = Get-Content -LiteralPath $f.FullName -TotalCount 40 -Encoding Unicode -ErrorAction SilentlyContinue
        if ($head -and (($head -join "`n") -match 'Provider\s*=\s*"fpvDROID"')) { return $true }
    }
    return $false
}

function Find-Inf {
    if (Test-Path -LiteralPath $infCache) {
        $c = (Get-Content -LiteralPath $infCache -TotalCount 1 -ErrorAction SilentlyContinue)
        if ($c -and (Test-Path -LiteralPath $c)) { return $c }
    }
    $hit = $null
    foreach ($f in Get-ChildItem "C:\Windows\INF\oem*.inf" -ErrorAction SilentlyContinue) {
        if (Select-String -LiteralPath $f.FullName -SimpleMatch "VID_0BDA&PID_B812" -ErrorAction SilentlyContinue) {
            $hit = $f.FullName
            break
        }
    }
    if ($hit) { Set-Content -LiteralPath $infCache -Value $hit -Encoding ASCII -ErrorAction SilentlyContinue }
    return $hit
}

# Install the package that travels with fpvDROID. Two steps: our self-signed
# code-signing certificate has to be trusted for the catalog to verify, then
# pnputil adds the package and binds it to whatever matches.
function Install-Bundled {
    if (-not (Test-Path -LiteralPath $pkgInf)) {
        Say "bundled driver package missing: $pkgInf"
        return $false
    }
    if (Test-Path -LiteralPath $pkgCer) {
        # already-present certificate makes certutil return non-zero: ignore that
        & certutil.exe -addstore -f Root $pkgCer 2>&1 | Out-Null
        & certutil.exe -addstore -f TrustedPublisher $pkgCer 2>&1 | Out-Null
        Say "signing certificate trusted (Root + TrustedPublisher)"
    } else {
        Say "warning: $pkgCer missing - pnputil will refuse an untrusted catalog"
    }
    Say "installing bundled WinUSB package (DriverVer 2099)"
    $out = & pnputil.exe /add-driver "$pkgInf" /install 2>&1
    $code = $LASTEXITCODE
    foreach ($ln in $out) { if ("$ln".Trim()) { Say ("  " + ("$ln").Trim()) } }
    # 0 = installed, 3010 = installed and wants a reboot; both are fine here
    if ($code -ne 0 -and $code -ne 3010) {
        Say "pnputil failed (exit=$code)"
        return $false
    }
    Remove-Item -LiteralPath $infCache -Force -ErrorAction SilentlyContinue
    return $true
}

$src = @"
using System;
using System.Runtime.InteropServices;
public static class DrvFix {
  [DllImport("newdev.dll", CharSet = CharSet.Unicode, SetLastError = true)]
  public static extern bool UpdateDriverForPlugAndPlayDevicesW(
      IntPtr hwndParent, string HardwareId, string FullInfPath, uint InstallFlags, out bool bRebootRequired);
}
"@
if (-not ("DrvFix" -as [type])) { Add-Type -TypeDefinition $src }

$script:inf = $null

function Invoke-Rebind {
    $st = Get-State
    if (-not $st.present) { Say "adapter $hwid not present - plug the dongle in"; return $false }
    if (Test-Winusb $st) { Say ("already WinUSB (service=" + $st.service + ")"); return $true }
    if (-not $script:inf) { $script:inf = Find-Inf }
    if (-not $script:inf) {
        # Nothing in the store matched. Install what we ship, then look again.
        Say "no WinUSB INF for 0bda:b812 in the driver store - installing the bundled one"
        if (-not (Install-Bundled)) { return $false }
        Remove-Item -LiteralPath $infCache -Force -ErrorAction SilentlyContinue
        # the device re-enumerates while the package binds: give it a moment
        for ($i = 0; $i -lt 60; $i++) {
            Start-Sleep -Milliseconds 100
            if ((Get-State).present) { break }
        }
        $script:inf = Find-Inf
        $st = Get-State
        if (-not $st.present) { Say "adapter did not come back after installing the package"; return $false }
        if (Test-Winusb $st) { Say "bundled package took the adapter - WinUSB is bound"; return $true }
    }
    if (-not $script:inf) { Say "still no INF for 0bda:b812 - cannot rebind"; return $false }
    Say ("rebinding: service=" + $st.service + " class=" + $st.guid + " -> " + $script:inf)
    [bool]$reboot = $false
    $ok = [DrvFix]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, $hwid, $script:inf, 1, [ref]$reboot)
    if (-not $ok) {
        $err = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
        Say "UpdateDriverForPlugAndPlayDevices failed (win32=$err, reboot=$reboot)"
        Say "unplug/replug the dongle and run this again."
        return $false
    }
    for ($i = 0; $i -lt 60; $i++) {
        Start-Sleep -Milliseconds 50
        if (Test-Winusb (Get-State)) {
            Say ("rebound - WinUSB is bound ({0:N2}s)" -f ($i * 0.05))
            break
        }
    }
    return $true
}

$t = [Diagnostics.Stopwatch]::StartNew()
$st0 = Get-State
if ($st0.present -and (Test-Winusb $st0)) {
    if (Device-Uses-Bundled $st0) {
        Say "adapter already on the bundled WinUSB package - nothing to do"
    } else {
        # WinUSB is bound but by an older package (libwdi 2012), which loses the
        # ranking contest. Upgrade in place so this stops recurring.
        Say "adapter is on WinUSB but not our package - upgrading to the bundled one"
        if (Install-Bundled) {
            Remove-Item -LiteralPath $infCache -Force -ErrorAction SilentlyContinue
            $script:inf = Find-Inf
            Invoke-Rebind | Out-Null
        }
    }
} else {
    Invoke-Rebind | Out-Null
}
Say ("rebind step took {0:N2}s" -f $t.Elapsed.TotalSeconds)

if ($Watch -gt 0) {
    $t = [Diagnostics.Stopwatch]::StartNew()
    Say "watching for $Watch s: any non-WinUSB state gets rebound (fpvDROID is switching USB 2 to USB 3)"
    $end = (Get-Date).AddSeconds($Watch)
    $was = ""
    while ((Get-Date) -lt $end) {
        $st = Get-State
        if ($st.present -and -not (Test-Winusb $st)) {
            $now = $st.service + "|" + $st.guid
            if ($now -ne $was) { Say ("adapter is back under " + $st.service + " - rebinding"); $was = $now }
            Invoke-Rebind | Out-Null
        } else {
            $was = ""
        }
        Start-Sleep -Milliseconds 250
    }
    Say ("watch ended after {0:N2}s" -f $t.Elapsed.TotalSeconds)
}

$st = Get-State
if (Test-Winusb $st) {
    Say "OK - WinUSB is bound. Start fpvDROID and press the Open adapter button."
} elseif (-not $st.present) {
    Say "adapter not on the bus right now - replug it."
} else {
    Say "still on another driver - replug the dongle and re-run."
}
