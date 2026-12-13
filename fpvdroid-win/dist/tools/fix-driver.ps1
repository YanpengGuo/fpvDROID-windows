# fpvDROID: bind WinUSB to the RTL8812BU (0bda:b812)
#
# Why this is needed: the 8812BU negotiates USB 2 until a driver performs the
# chip's USB23_SW_MODE switch, which Realtek's own driver does at probe. Windows
# also ships a Realtek "Net" driver (netrtlwlanu.inf, 2019) that matches this
# adapter and outranks the WinUSB package we install (libwdi, 2012), so every
# time the device re-enumerates (a replug, or a USB 2 -> USB 3 switch) Windows
# hands it to that driver and libusb can no longer open it. This script puts the
# WinUSB binding back.
#
#   -Watch <seconds>   keep watching: rebind again whenever the adapter shows up
#                      under another driver. fpvDROID starts it that way right
#                      before it switches the chip from USB 2 to USB 3.
#
# fpvDROID runs this for you the moment the adapter is not openable; you do not
# need to start it by hand. (The .bat next to it stays as a fallback.)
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
    $r = [pscustomobject]@{ present = $false; service = ""; guid = ""; desc = "" }
    foreach ($k in @(Get-ChildItem -LiteralPath $regBase -ErrorAction SilentlyContinue)) {
        $p = Get-ItemProperty -LiteralPath $k.PSPath -ErrorAction SilentlyContinue
        if (-not $p) { continue }
        if (-not $p.Service) { continue }
        $r.present = $true
        $r.service = "$($p.Service)"
        $r.guid = "$($p.ClassGUID)"
        $r.desc = "$($p.DeviceDesc)"
        break
    }
    $r
}

function Test-Winusb($s) { $s.present -and ($s.service -ieq "WINUSB") }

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
        Say "no WinUSB INF for 0bda:b812 in the driver store."
        Say "Install one first: run Zadig, pick 'USB3.0 802.11ac 1200M Adapter', choose WinUSB, Install Driver."
        return $false
    }
    Say ("rebinding: service=" + $st.service + " class=" + $st.guid + " -> " + $script:inf)
    [bool]$reboot = $false
    $ok = [DrvFix]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, $hwid, $script:inf, 1, [ref]$reboot)
    if (-not $ok) {
        $err = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
        Say "UpdateDriverForPlugAndPlayDevices failed (win32=$err, reboot=$reboot)"
        Say "unplug/replug the dongle and run this again; if it keeps failing, use Zadig."
        return $false
    }
    for ($i = 0; $i -lt 40; $i++) {
        Start-Sleep -Milliseconds 50
        if (Test-Winusb (Get-State)) {
            Say ("rebound - WinUSB is bound ({0:N2}s)" -f ($i * 0.05))
            break
        }
    }
    return $true
}

$t = [Diagnostics.Stopwatch]::StartNew()
Invoke-Rebind | Out-Null
Say ("rebind step took {0:N2}s" -f ($t.Elapsed.TotalSeconds))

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
    Say ("watch ended after {0:N2}s" -f ($t.Elapsed.TotalSeconds))
}

$st = Get-State
if (Test-Winusb $st) {
    Say "OK - WinUSB is bound. Start fpvDROID and press the Open adapter button."
} else {
    Say "still on another driver - replug the dongle and re-run."
}
