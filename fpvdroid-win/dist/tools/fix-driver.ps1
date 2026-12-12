# fpvDROID: bind WinUSB to the RTL8812BU (0bda:b812)
#
# Why this is needed: the 8812BU negotiates USB 2 until a driver performs the
# chip's USB23_SW_MODE switch, which Realtek's own driver does at probe. Windows
# also ships a Realtek "Net" driver (netrtwlanu.inf) that matches this adapter
# and outranks a WinUSB package, so every time the device re-enumerates (a
# replug, or a USB 2 <-> USB 3 switch) Windows hands it to that driver and
# libusb can no longer open it. This script puts the WinUSB binding back.
#
# Run it as administrator (the .bat next to it does that for you).

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$log = Join-Path $here "driver-fix.log"
$hwid = "USB\VID_0BDA&PID_B812"

function Say($s) {
    Write-Host $s
    Add-Content -Path $log -Value ((Get-Date -Format "HH:mm:ss") + "  " + $s) -Encoding UTF8
}

New-Item -ItemType File -Path $log -Force | Out-Null
Say "fpvDROID driver fix - $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')"

$id = ([Security.Principal.WindowsIdentity]::GetCurrent())
$admin = (New-Object Security.Principal.WindowsPrincipal($id)).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) {
    Say "not elevated - relaunching with UAC"
    Start-Process -FilePath "powershell.exe" -Verb RunAs -Wait -ArgumentList @(
        "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "`"$PSCommandPath`"")
    exit
}

# 1. Is the adapter even here?
$dev = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue |
       Where-Object { $_.InstanceId -like "$hwid*" } | Select-Object -First 1
if (-not $dev) {
    Say "adapter $hwid not found - plug the dongle in first"
    exit 1
}
Say ("device: " + $dev.InstanceId + "  class=" + $dev.Class)

# 2. Find the WinUSB package that matches a bare VID/PID (the one Zadig installs,
#    or the one this project's zip ships instructions for).
$inf = $null
foreach ($f in Get-ChildItem "C:\Windows\INF\oem*.inf" -ErrorAction SilentlyContinue) {
    $hit = Select-String -Path $f.FullName -SimpleMatch "VID_0BDA&PID_B812" -ErrorAction SilentlyContinue
    if ($hit) { $inf = $f.FullName; break }
}
if (-not $inf) {
    Say "no WinUSB INF for 0bda:b812 in the driver store."
    Say "Install one first: run Zadig, pick 'USB3.0 802.11ac 1200M Adapter', choose WinUSB, Install Driver."
    exit 2
}
Say "WinUSB INF: $inf"

# 3. Force it onto this device instance (this is what Device Manager's
#    'Update driver > Browse' does, minus the clicking).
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

[bool]$reboot = $false
$ok = [DrvFix]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, $hwid, $inf, 1, [ref]$reboot)
$err = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
Say "UpdateDriverForPlugAndPlayDevices -> $ok (win32=$err, reboot=$reboot)"
if (-not $ok) {
    Say "failed: unplug/replug the dongle and run this again; if it keeps failing, use Zadig."
    exit 3
}

# 4. Report what we ended up with.
Start-Sleep -Seconds 2
$drv = (Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName 'DEVPKEY_Device_DriverInfPath' -ErrorAction SilentlyContinue).Data
$cls = (Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName 'DEVPKEY_Device_Class' -ErrorAction SilentlyContinue).Data
Say "now: class=$cls driver=$drv"
if ($cls -eq "USBDevice") {
    Say "OK - WinUSB is bound. Start fpvDROID and press the Open adapter button."
} else {
    Say "still on another driver - replug the dongle and re-run."
}
