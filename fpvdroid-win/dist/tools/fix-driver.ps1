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
# Run it as administrator (the .bat next to it does that, and fpvDROID asks for
# elevation itself).

param([int]$Watch = 0)

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$log = Join-Path $here "driver-fix.log"
$hwid = "USB\VID_0BDA&PID_B812"

function Say($s) {
    Write-Host $s
    Add-Content -Path $log -Value ((Get-Date -Format "HH:mm:ss") + "  " + $s) -Encoding UTF8
}

$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$admin = (New-Object Security.Principal.WindowsPrincipal($id)).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) {
    $a = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "`"$PSCommandPath`"")
    if ($Watch -gt 0) { $a += @("-Watch", "$Watch") }
    Start-Process -FilePath "powershell.exe" -Verb RunAs -Wait -ArgumentList $a
    exit
}

New-Item -ItemType File -Path $log -Force | Out-Null
Say "fpvDROID driver fix - $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')"

function Get-Dev {
    Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue |
        Where-Object { $_.InstanceId -like "$hwid*" } | Select-Object -First 1
}
function Get-Cls($d) {
    (Get-PnpDeviceProperty -InstanceId $d.InstanceId -KeyName 'DEVPKEY_Device_Class' -ErrorAction SilentlyContinue).Data
}
function Get-Drv($d) {
    (Get-PnpDeviceProperty -InstanceId $d.InstanceId -KeyName 'DEVPKEY_Device_DriverInfPath' -ErrorAction SilentlyContinue).Data
}
function Find-Inf {
    foreach ($f in Get-ChildItem "C:\Windows\INF\oem*.inf" -ErrorAction SilentlyContinue) {
        if (Select-String -Path $f.FullName -SimpleMatch "VID_0BDA&PID_B812" -ErrorAction SilentlyContinue) {
            return $f.FullName
        }
    }
    return $null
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
    $dev = Get-Dev
    if (-not $dev) { Say "adapter $hwid not present - plug the dongle in"; return $false }
    $cls = Get-Cls $dev
    if ($cls -eq "USBDevice" -and (Get-Drv $dev) -like "oem*.inf") {
        Say ("already WinUSB: " + (Get-Drv $dev))
        return $true
    }
    if (-not $script:inf) { $script:inf = Find-Inf }
    if (-not $script:inf) {
        Say "no WinUSB INF for 0bda:b812 in the driver store."
        Say "Install one first: run Zadig, pick 'USB3.0 802.11ac 1200M Adapter', choose WinUSB, Install Driver."
        return $false
    }
    Say ("rebinding: class=" + $cls + " driver=" + (Get-Drv $dev) + " -> " + $script:inf)
    [bool]$reboot = $false
    $ok = [DrvFix]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, $hwid, $script:inf, 1, [ref]$reboot)
    $err = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
    if (-not $ok) {
        Say "UpdateDriverForPlugAndPlayDevices failed (win32=$err, reboot=$reboot)"
        Say "unplug/replug the dongle and run this again; if it keeps failing, use Zadig."
        return $false
    }
    Start-Sleep -Milliseconds 900
    $dev = Get-Dev
    if ($dev) { Say ("now: class=" + (Get-Cls $dev) + " driver=" + (Get-Drv $dev)) }
    return $true
}

Invoke-Rebind | Out-Null

if ($Watch -gt 0) {
    Say "watching for $Watch s: any non-WinUSB state gets rebound (fpvDROID is switching USB 2 to USB 3)"
    $end = (Get-Date).AddSeconds($Watch)
    while ((Get-Date) -lt $end) {
        Start-Sleep -Milliseconds 600
        $dev = Get-Dev
        if (-not $dev) { continue }
        if ((Get-Cls $dev) -ne "USBDevice") { Invoke-Rebind | Out-Null }
    }
}

$dev = Get-Dev
if ($dev -and (Get-Cls $dev) -eq "USBDevice") {
    Say "OK - WinUSB is bound. Start fpvDROID and press the Open adapter button."
} else {
    Say "still on another driver - replug the dongle and re-run."
}
