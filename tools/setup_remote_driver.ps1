<#
.SYNOPSIS
    Automated RNDIS Driver Installer and Network Setup for Logitech Harmony touchscreen remotes (Elite / Ultimate) on Windows.

.DESCRIPTION
    Installs the Microsoft WHQL-signed RNDIS template driver for Linux USB Ethernet gadgets (VID_0525&PID_A4A2),
    forces Windows to unbind any stuck USB Serial Device (COM port) driver, binds the RNDIS Network Adapter,
    and assigns a static IP 192.168.2.x/24 (without a default gateway; x = 2 unless another adapter has it) so the
    remote at 192.168.2.1 is immediately reachable.

    On Windows on ARM (ARM64) the bundled driver package does not apply (its signed INF has no ARM64 section):
    Windows' own RNDIS driver (netrndis.inf, "Remote NDIS Compatible Device") is bound to the remote's USB
    device instead, as on x86/x64 when the bundled driver does not take the device. When that fails too, the
    script prints the Device Manager steps that do it by hand and exits with status 3.

.PARAMETER NonInteractive
    Skip waiting for keypress at exit.

.PARAMETER AdapterGuid
    Only give the network adapter with this InterfaceGuid a static IP: the driver and every other adapter are left
    alone, and nothing is changed when the adapter has an address of its own (other than 169.254.x.x) by now.
#>
[CmdletBinding()]
param(
    [switch]$NonInteractive,
    [ValidatePattern('^[0-9A-Fa-f-]{36}$')][string]$AdapterGuid
)

$ErrorActionPreference = "Stop"

trap {
    Write-Host "`n[-] ERROR OCCURRED: $_" -ForegroundColor Red
    if (-not $NonInteractive) {
        Write-Host "`nPress any key to close this window..."
        $null = $Host.UI.RawUI.ReadKey("NoEcho,IncludeKeyDown")
    }
    exit 1
}

Write-Host "======================================================================" -ForegroundColor Cyan
Write-Host " Harmony Remote (Elite / Ultimate) - Windows RNDIS Driver & Network Setup" -ForegroundColor Cyan
Write-Host "======================================================================" -ForegroundColor Cyan

# 1. Ensure Administrator Privileges (Auto-Elevate)
$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    Write-Host "[*] Administrator elevation required. Prompting for UAC..." -ForegroundColor Yellow
    $scriptFile = $PSCommandPath
    if (-not $scriptFile -and $MyInvocation.MyCommand.Path) {
        $scriptFile = $MyInvocation.MyCommand.Path
    }
    if (-not $scriptFile) {
        $scriptFile = (Resolve-Path "tools\setup_remote_driver.ps1").Path
    }
    $argList = @(
        "-NoProfile",
        "-ExecutionPolicy", "Bypass",
        "-File", "`"$scriptFile`""
    )
    if ($NonInteractive) {
        $argList += "-NonInteractive"
    }
    if ($AdapterGuid) {
        $argList += @("-AdapterGuid", $AdapterGuid)
    }
    try {
        $proc = Start-Process powershell.exe -WorkingDirectory (Get-Location).Path -Verb RunAs -ArgumentList $argList -PassThru -Wait
        exit $proc.ExitCode
    } catch {
        Write-Error "[-] Administrator elevation was declined or failed: $_"
        exit 1
    }
}

# Windows on ARM (#986): the bundled driver package has no ARM64 section (rndis.inf lists only NTx86,
# NTamd64 and NTia64, and cannot be changed without breaking the signature in RNDIS.cat). Under x64
# emulation PROCESSOR_ARCHITECTURE says AMD64: the processor itself says ARM64 (Architecture 12).
function Test-Arm64Windows {
    if ($env:PROCESSOR_ARCHITECTURE -eq "ARM64" -or $env:PROCESSOR_ARCHITEW6432 -eq "ARM64") { return $true }
    try {
        return [bool](@(Get-CimInstance -ClassName Win32_Processor -ErrorAction Stop) | Where-Object { $_.Architecture -eq 12 })
    } catch {
        return $false
    }
}

# Windows' own RNDIS driver (netrndis.inf, "Remote NDIS Compatible Device") bound to one device, as Device
# Manager does with Update driver > Let me pick > Network adapters > Microsoft: the device's class becomes
# Net, the driver list is read from netrndis.inf alone, and its RNDIS driver is installed although the
# device's ids are not in that INF (the stock remote's gadget has no MS OS descriptor). On failure the
# device's class is set back. Returns 0 or the Windows error code; $Detail says what was done or failed.
$RndisBinderSource = @'
using System;
using System.Runtime.InteropServices;
using System.Text;

namespace HarmonyNg {
    public static class RndisBinder {
        const int SPDIT_CLASSDRIVER = 1;
        const int SPDRP_CLASSGUID = 0x8;
        const int DI_ENUMSINGLEINF = 0x00010000;
        const int DI_FLAGSEX_ALLOWEXCLUDEDDRVS = 0x00000800;
        const int DIIDFLAG_NOFINISHINSTALLUI = 0x2;
        const int ERROR_NO_MORE_ITEMS = 259;
        static readonly IntPtr INVALID_HANDLE_VALUE = new IntPtr(-1);
        static readonly Guid NetClass = new Guid("4d36e972-e325-11ce-bfc1-08002be10318");

        [StructLayout(LayoutKind.Sequential)]
        struct SP_DEVINFO_DATA {
            public int cbSize; public Guid ClassGuid; public int DevInst; public IntPtr Reserved;
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        struct SP_DEVINSTALL_PARAMS {
            public int cbSize; public int Flags; public int FlagsEx; public IntPtr hwndParent;
            public IntPtr InstallMsgHandler; public IntPtr InstallMsgHandlerContext; public IntPtr FileQueue;
            public UIntPtr ClassInstallReserved; public int Reserved;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string DriverPath;
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        struct SP_DRVINFO_DATA {
            public int cbSize; public int DriverType; public UIntPtr Reserved;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 256)] public string Description;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 256)] public string MfgName;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 256)] public string ProviderName;
            public System.Runtime.InteropServices.ComTypes.FILETIME DriverDate;
            public ulong DriverVersion;
        }

        [DllImport("setupapi.dll", SetLastError = true)]
        static extern IntPtr SetupDiCreateDeviceInfoList(IntPtr classGuid, IntPtr hwndParent);
        [DllImport("setupapi.dll", SetLastError = true)]
        static extern bool SetupDiDestroyDeviceInfoList(IntPtr set);
        [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode, EntryPoint = "SetupDiOpenDeviceInfoW")]
        static extern bool SetupDiOpenDeviceInfo(IntPtr set, string instanceId, IntPtr hwnd, int flags, ref SP_DEVINFO_DATA dev);
        [DllImport("setupapi.dll", SetLastError = true, EntryPoint = "SetupDiSetDeviceRegistryPropertyW")]
        static extern bool SetupDiSetDeviceRegistryProperty(IntPtr set, ref SP_DEVINFO_DATA dev, int property, byte[] buffer, int size);
        [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode, EntryPoint = "SetupDiGetDeviceInstallParamsW")]
        static extern bool SetupDiGetDeviceInstallParams(IntPtr set, ref SP_DEVINFO_DATA dev, ref SP_DEVINSTALL_PARAMS p);
        [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode, EntryPoint = "SetupDiSetDeviceInstallParamsW")]
        static extern bool SetupDiSetDeviceInstallParams(IntPtr set, ref SP_DEVINFO_DATA dev, ref SP_DEVINSTALL_PARAMS p);
        [DllImport("setupapi.dll", SetLastError = true)]
        static extern bool SetupDiBuildDriverInfoList(IntPtr set, ref SP_DEVINFO_DATA dev, int type);
        [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode, EntryPoint = "SetupDiEnumDriverInfoW")]
        static extern bool SetupDiEnumDriverInfo(IntPtr set, ref SP_DEVINFO_DATA dev, int type, int index, ref SP_DRVINFO_DATA drv);
        [DllImport("newdev.dll", SetLastError = true, CharSet = CharSet.Unicode, EntryPoint = "DiInstallDevice")]
        static extern bool DiInstallDevice(IntPtr hwnd, IntPtr set, ref SP_DEVINFO_DATA dev, ref SP_DRVINFO_DATA drv, int flags, out bool reboot);

        static int Fail(string what, out string detail) {
            return Fail(Marshal.GetLastWin32Error(), what, out detail);
        }

        static int Fail(int err, string what, out string detail) {
            detail = what;
            return err == 0 ? -1 : err;
        }

        // A new device information set holding only this device: its class is read again from the registry
        static IntPtr Open(string instanceId, ref SP_DEVINFO_DATA dev, out int err) {
            err = 0;
            IntPtr set = SetupDiCreateDeviceInfoList(IntPtr.Zero, IntPtr.Zero);
            if (set == INVALID_HANDLE_VALUE) {
                err = Marshal.GetLastWin32Error();
                return set;
            }
            dev = new SP_DEVINFO_DATA();
            dev.cbSize = Marshal.SizeOf(typeof(SP_DEVINFO_DATA));
            if (!SetupDiOpenDeviceInfo(set, instanceId, IntPtr.Zero, 0, ref dev)) {
                err = Marshal.GetLastWin32Error();
                SetupDiDestroyDeviceInfoList(set);
                return INVALID_HANDLE_VALUE;
            }
            return set;
        }

        static bool SetClass(IntPtr set, ref SP_DEVINFO_DATA dev, Guid cls) {
            byte[] value = Encoding.Unicode.GetBytes(cls.ToString("B") + "\0");
            return SetupDiSetDeviceRegistryProperty(set, ref dev, SPDRP_CLASSGUID, value, value.Length);
        }

        public static int Bind(string instanceId, string infPath, out string detail) {
            SP_DEVINFO_DATA dev = new SP_DEVINFO_DATA();
            int err;
            IntPtr set = Open(instanceId, ref dev, out err);
            if (set == INVALID_HANDLE_VALUE) return Fail(err, "the device " + instanceId + " could not be opened", out detail);
            Guid oldClass = dev.ClassGuid;
            bool changed = false;
            try {
                if (oldClass != NetClass) {
                    if (!SetClass(set, ref dev, NetClass)) return Fail("its device class could not be set to Net", out detail);
                    changed = true;
                    SetupDiDestroyDeviceInfoList(set);
                    set = Open(instanceId, ref dev, out err);
                    if (set == INVALID_HANDLE_VALUE) return Fail(err, "the device could not be opened again", out detail);
                }
                int rc = Install(set, ref dev, infPath, out detail);
                if (rc != 0 && changed && oldClass != Guid.Empty) SetClass(set, ref dev, oldClass);
                return rc;
            } finally {
                if (set != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(set);
            }
        }

        static int Install(IntPtr set, ref SP_DEVINFO_DATA dev, string infPath, out string detail) {
            SP_DEVINSTALL_PARAMS p = new SP_DEVINSTALL_PARAMS();
            p.cbSize = Marshal.SizeOf(typeof(SP_DEVINSTALL_PARAMS));
            if (!SetupDiGetDeviceInstallParams(set, ref dev, ref p)) return Fail("its install parameters could not be read", out detail);
            p.Flags |= DI_ENUMSINGLEINF;
            p.FlagsEx |= DI_FLAGSEX_ALLOWEXCLUDEDDRVS;
            p.DriverPath = infPath;
            if (!SetupDiSetDeviceInstallParams(set, ref dev, ref p)) return Fail("its install parameters could not be set", out detail);
            if (!SetupDiBuildDriverInfoList(set, ref dev, SPDIT_CLASSDRIVER)) return Fail(infPath + " could not be read", out detail);

            // netrndis.inf holds only RNDIS drivers (all usb8023.sys); the plain "Remote NDIS Compatible
            // Device" rather than the "Internet Sharing" one when the names tell them apart
            SP_DRVINFO_DATA chosen = new SP_DRVINFO_DATA();
            bool found = false;
            for (int i = 0; ; i++) {
                SP_DRVINFO_DATA drv = new SP_DRVINFO_DATA();
                drv.cbSize = Marshal.SizeOf(typeof(SP_DRVINFO_DATA));
                if (!SetupDiEnumDriverInfo(set, ref dev, SPDIT_CLASSDRIVER, i, ref drv)) {
                    if (Marshal.GetLastWin32Error() == ERROR_NO_MORE_ITEMS) break;
                    return Fail("the drivers of " + infPath + " could not be listed", out detail);
                }
                bool sharing = drv.Description.IndexOf("Sharing", StringComparison.OrdinalIgnoreCase) >= 0;
                if (!found || (!sharing && chosen.Description.IndexOf("Sharing", StringComparison.OrdinalIgnoreCase) >= 0)) {
                    chosen = drv;
                    found = true;
                }
            }
            if (!found) {
                detail = infPath + " offers no driver for this device";
                return -1;
            }
            bool reboot;
            if (!DiInstallDevice(IntPtr.Zero, set, ref dev, ref chosen, DIIDFLAG_NOFINISHINSTALLUI, out reboot))
                return Fail("'" + chosen.Description + "' could not be installed", out detail);
            detail = chosen.Description + (reboot ? " (Windows asks for a restart)" : "");
            return 0;
        }
    }
}
'@

function Install-InboxRndis([string]$InstanceId) {
    $inf = Join-Path $env:SystemRoot "INF\netrndis.inf"
    if (-not (Test-Path -Path $inf)) {
        Write-Host "[!] Windows' own RNDIS driver ($inf) is not on this computer." -ForegroundColor Yellow
        return $false
    }
    if (-not [Environment]::Is64BitProcess) {
        Write-Host "[!] This is a 32-bit PowerShell: it cannot install drivers on 64-bit Windows." -ForegroundColor Yellow
        return $false
    }
    Write-Host "[*] Binding Windows' own RNDIS driver (Remote NDIS Compatible Device, $inf)..." -ForegroundColor Yellow
    $detail = ""
    try {
        if (-not ("HarmonyNg.RndisBinder" -as [type])) {
            Add-Type -TypeDefinition $RndisBinderSource -Language CSharp
        }
        $rc = [HarmonyNg.RndisBinder]::Bind($InstanceId, $inf, [ref]$detail)
    } catch {
        Write-Host "[!] Windows' own RNDIS driver could not be bound: $_" -ForegroundColor Yellow
        return $false
    }
    if ($rc -eq 0) {
        Write-Host "[+] Bound Windows' own RNDIS driver: $detail" -ForegroundColor Green
        return $true
    }
    Write-Host ("[!] Windows' own RNDIS driver could not be bound: {0} (error 0x{1:X8})." -f $detail, $rc) -ForegroundColor Yellow
    return $false
}

# A Logitech id (046D) also names the remote in USB HID mode and the Pro 2400 Hub: one of their
# nodes is the USB network only when its compatible ids show an RNDIS function.
$rndisCompatibleIds = @(
    "USB\Class_E0&SubClass_01&Prot_03",
    "USB\Class_EF&SubClass_04&Prot_01",
    "USB\Class_02&SubClass_02&Prot_FF",
    "USB\MS_COMP_RNDIS"
)

function Test-RndisFunction([string]$InstanceId) {
    $prop = Get-PnpDeviceProperty -InstanceId $InstanceId -KeyName "DEVPKEY_Device_CompatibleIds" -ErrorAction SilentlyContinue
    foreach ($id in @($prop.Data)) {
        foreach ($rndis in $rndisCompatibleIds) {
            if ([string]$id -like "$rndis*") { return $true }
        }
    }
    return $false
}

function Write-ManualRndisSteps {
    Write-Host ""
    Write-Host "[!] Bind Windows' own RNDIS driver to the remote by hand:" -ForegroundColor Yellow
    Write-Host "    1. Open Device Manager (Win+X > Device Manager)." -ForegroundColor Gray
    Write-Host "    2. Right-click the remote: a USB serial device or COM port under Ports (COM & LPT), or a device" -ForegroundColor Gray
    Write-Host "       with a warning sign under Other devices. Choose Update driver." -ForegroundColor Gray
    Write-Host "    3. Browse my computer for drivers > Let me pick from a list of available drivers on my computer." -ForegroundColor Gray
    Write-Host "    4. Network adapters > Next > Manufacturer: Microsoft > Model: Remote NDIS Compatible Device." -ForegroundColor Gray
    Write-Host "       (No Network adapters in the list: Have Disk... > Browse > C:\Windows\INF\netrndis.inf.)" -ForegroundColor Gray
    Write-Host "    5. Next, and Yes to the warning that the driver may not be compatible." -ForegroundColor Gray
    Write-Host "    6. Then run the install again: this script gives the new network adapter its address." -ForegroundColor Gray
}

$manualStepsNeeded = $false
$inboxBound = $false

if (-not $AdapterGuid) {
    $isArm64 = Test-Arm64Windows

    # Remote USB ids: the gadget of the stock and the 6.18 system (0525:A4A2), older gadgets, and the
    # Logitech ids of a remote whose USB network is part of its composite device. Only a device bound as
    # a network adapter, as a serial port (COM), or to no driver at all is the USB network: never the
    # remote's HID function or its composite parent. A Logitech id node must also be an RNDIS function
    # (Test-RndisFunction): the same ids name the remote in USB HID mode and the Pro 2400 Hub.
    $hardwareIds = @(
        "USB\VID_0525&PID_A4A2",
        "USB\VID_050D&PID_010D",
        "USB\VID_0502&PID_3210",
        "USB\VID_046D&PID_C12B",
        "USB\VID_046D&PID_C132"
    )
    $networkClasses = @("Net", "Ports", "")

    if ($isArm64) {
        Write-Host "[i] Windows on ARM (ARM64): the bundled RNDIS driver package is for x86/x64 Windows only." -ForegroundColor Gray
        Write-Host "    Windows' own RNDIS driver (netrndis.inf) is bound to the remote instead." -ForegroundColor Gray
    } else {
        # 2. Locate WHQL-signed RNDIS Driver INF
        $scriptDir = $PSScriptRoot
        if (-not $scriptDir -and $MyInvocation.MyCommand.Path) {
            $scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
        }
        if (-not $scriptDir) {
            $scriptDir = (Get-Location).Path
        }

        $candidatePaths = @(
            (Join-Path $scriptDir "..\drivers\windows\rndis\rndis.inf"),
            (Join-Path $scriptDir "drivers\windows\rndis\rndis.inf"),
            (Join-Path (Get-Location).Path "drivers\windows\rndis\rndis.inf"),
            (Join-Path (Get-Location).Path "..\drivers\windows\rndis\rndis.inf")
        )

        $infPath = $null
        foreach ($c in $candidatePaths) {
            if (Test-Path -Path $c) {
                $infPath = (Resolve-Path -Path $c).Path
                break
            }
        }

        if (-not $infPath) {
            Write-Host "[!] Could not find drivers\windows\rndis\rndis.inf (run from the repository root or tools/)." -ForegroundColor Yellow
            Write-Host "    Windows' own RNDIS driver is tried instead." -ForegroundColor Gray
        } else {
            Write-Host "[*] Found RNDIS driver package: $infPath" -ForegroundColor Gray

            # 3. Add Driver Package to Windows DriverStore via pnputil. Its exit status says more than its
            # text, which Windows translates: 0 done, 259 added but no device needed it (the remote is
            # bound already or not plugged in), 3010 and 1641 done but Windows wants a restart.
            Write-Host "[*] Staging and installing WHQL-signed RNDIS driver package..." -ForegroundColor Yellow
            $pnpOutput = & pnputil.exe /add-driver "$infPath" /install
            $pnpExit = $LASTEXITCODE
            $pnpText = $pnpOutput -join "`n"

            if ($pnpExit -in @(0, 259, 1641, 3010) -or $pnpText -match "Added successfully" -or
                $pnpText -match "Driver package added" -or $pnpText -match "already exists") {
                Write-Host "[+] Driver package installed in DriverStore." -ForegroundColor Green
            } else {
                # Not the end: Windows' own RNDIS driver is tried below, and an adapter that is there
                # already still gets its address
                Write-Host "[!] pnputil could not add the driver package (exit code $pnpExit):" -ForegroundColor Yellow
                Write-Host $pnpText -ForegroundColor Gray
                Write-Host "    If it reports a catalog hash mismatch, rndis.inf must have CRLF line endings exactly as signed in RNDIS.cat." -ForegroundColor Gray
            }
        }
    }

    # 4. Check for Connected Gadget & Force Re-binding
    Write-Host "[*] Checking for connected USB Ethernet gadget..." -ForegroundColor Yellow
    $gadgetFound = $false

    foreach ($hwId in $hardwareIds) {
        $devices = @(Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object {
            $_.InstanceId -like "*$hwId*" -and $networkClasses -contains [string]$_.Class -and
            ($hwId -notlike "USB\VID_046D&*" -or (Test-RndisFunction $_.InstanceId))
        })
        foreach ($dev in $devices) {
            $gadgetFound = $true
            Write-Host "[+] Detected remote hardware: $($dev.FriendlyName) ($($dev.InstanceId))" -ForegroundColor Green
            Write-Host "    Current Class: $($dev.Class) | Status: $($dev.Status)" -ForegroundColor Gray

            $bound = ($dev.Class -eq "Net" -and "$($dev.Problem)" -eq "CM_PROB_NONE")
            # If bound to Ports / COM serial or in Problem state, restart/remove to force driver re-match
            # (the bundled driver; on ARM64 there is none to match)
            if (-not $bound -and -not $isArm64) {
                Write-Host "[*] Device is bound to Serial or error state. Re-binding to RNDIS driver..." -ForegroundColor Yellow
                & pnputil.exe /restart-device "$($dev.InstanceId)" 2>$null | Out-Null
                Start-Sleep -Seconds 1

                # Re-check if still Ports
                $recheck = Get-PnpDevice -PresentOnly -InstanceId $dev.InstanceId -ErrorAction SilentlyContinue
                if ($recheck -and $recheck.Class -eq "Ports") {
                    Write-Host "[*] Forcing driver swap via device removal and PnP scan..." -ForegroundColor Yellow
                    & pnputil.exe /remove-device "$($dev.InstanceId)" 2>$null | Out-Null
                    Start-Sleep -Seconds 1
                    & pnputil.exe /scan-devices 2>$null | Out-Null
                    Start-Sleep -Seconds 2
                    $recheck = Get-PnpDevice -PresentOnly -InstanceId $dev.InstanceId -ErrorAction SilentlyContinue
                }
                $bound = ($recheck -and $recheck.Class -eq "Net" -and "$($recheck.Problem)" -eq "CM_PROB_NONE")
                # The bundled driver may take a few seconds more to bind: wait before Windows' own
                # driver is put over it
                for ($wait = 0; -not $bound -and $wait -lt 5; $wait++) {
                    Start-Sleep -Seconds 1
                    $recheck = Get-PnpDevice -PresentOnly -InstanceId $dev.InstanceId -ErrorAction SilentlyContinue
                    $bound = ($recheck -and $recheck.Class -eq "Net" -and "$($recheck.Problem)" -eq "CM_PROB_NONE")
                }
            }

            # Windows on ARM, or a device the bundled driver does not match: Windows' own RNDIS driver
            if (-not $bound) {
                if (Install-InboxRndis $dev.InstanceId) {
                    $inboxBound = $true
                } else {
                    $manualStepsNeeded = $true
                }
            }
        }
    }

    if (-not $gadgetFound) {
        Write-Host "[i] No g_ether device currently plugged in or remote is still in USB HID mode." -ForegroundColor Gray
        if ($isArm64) {
            Write-Host "    Run this again once the remote is on its USB network (after it is opened)." -ForegroundColor Gray
        } else {
            Write-Host "    Driver is installed in DriverStore and will bind automatically once remote enters Ethernet mode." -ForegroundColor Gray
        }
    }
    if ($manualStepsNeeded) {
        Write-ManualRndisSteps
    }
}

# 5. Locate RNDIS Network Adapter and Configure Static IP
Write-Host "[*] Looking for RNDIS / USB Ethernet Network Adapter..." -ForegroundColor Yellow
$adapter = $null

# The adapter is taken from the remote's own USB device (its PnPDeviceID holds the VID/PID
# above). Phones in USB tethering mode and LTE sticks are RNDIS adapters too: an adapter found
# only by its description is used only while the remote's device is present, and never when
# it has a default route or an address of another network (that is someone's Internet link).
function Test-OtherNetwork($ad) {
    if (Get-NetRoute -InterfaceIndex $ad.ifIndex -DestinationPrefix "0.0.0.0/0" -ErrorAction SilentlyContinue) { return $true }
    $other = Get-NetIPAddress -InterfaceIndex $ad.ifIndex -AddressFamily IPv4 -ErrorAction SilentlyContinue |
        Where-Object { $_.IPAddress -notlike "169.254.*" -and $_.IPAddress -notlike "192.168.2.*" }
    return [bool]$other
}

if ($AdapterGuid) {
    $adapter = Get-NetAdapter | Where-Object { [string]$_.InterfaceGuid -eq "{$AdapterGuid}" -and $_.Status -eq "Up" } |
        Select-Object -First 1
    if (-not $adapter) { throw "The network adapter {$AdapterGuid} is not up." }
    $ownIps = @(Get-NetIPAddress -InterfaceIndex $adapter.ifIndex -AddressFamily IPv4 -ErrorAction SilentlyContinue |
        Where-Object { $_.IPAddress -notlike "169.254.*" })
    if ($ownIps) {
        Write-Host "[+] '$($adapter.Name)' already has the address $($ownIps[0].IPAddress): nothing changed." -ForegroundColor Green
        exit 0
    }
}

# Windows sets a newly bound adapter up in a few seconds: it gets longer than one that may not come at all
$adapterTries = if ($inboxBound) { 40 } else { 10 }
for ($i = 0; -not $adapter -and $i -lt $adapterTries; $i++) {
    $candidates = @(Get-NetAdapter -ErrorAction SilentlyContinue | Where-Object {
        $_.Status -eq "Up" -or $_.Status -eq "Disconnected"
    })
    # Every remote gets its own adapter in Windows: the adapter of a remote set up before can
    # still be listed (Disconnected). The adapter that is Up is the remote plugged in now.
    $adapter = $candidates | Where-Object {
        $pnpId = [string]$_.PnPDeviceID
        @($hardwareIds | Where-Object { $pnpId -like "$_*" }).Count -gt 0
    } | Sort-Object { $_.Status -ne "Up" } | Select-Object -First 1

    if (-not $adapter -and $gadgetFound) {
        $adapter = $candidates | Where-Object {
            $_.InterfaceDescription -like "*RNDIS*" -or
            $_.InterfaceDescription -like "*Ethernet Gadget*" -or
            $_.InterfaceDescription -like "*Acer*" -or
            $_.DriverFileName -like "*rndis*"
        } | Where-Object { -not (Test-OtherNetwork $_) } | Select-Object -First 1
    }

    if ($adapter) {
        break
    }
    Start-Sleep -Milliseconds 500
}

if ($adapter) {
    Write-Host "[+] Found Network Adapter: '$($adapter.Name)' ($($adapter.InterfaceDescription))" -ForegroundColor Green

    # Assign a static 192.168.2.x/24 WITHOUT default gateway (prevents overriding host internet route).
    # Windows can make a new adapter for each remote (or USB port), and the adapter of a remote set up
    # before keeps its address even while that remote is unplugged (the adapter is hidden then).
    # A new address is chosen among those no other adapter holds (static ones in the registry, live
    # ones of any kind): 192.168.2.2, .3, ... The remote is always 192.168.2.1 and answers any host
    # address in 192.168.2.0/24.
    $ownGuid = [string]$adapter.InterfaceGuid
    $usedByOthers = @{}
    Get-ChildItem "HKLM:\SYSTEM\CurrentControlSet\Services\Tcpip\Parameters\Interfaces" -ErrorAction SilentlyContinue |
        Where-Object { $_.PSChildName -ne $ownGuid } | ForEach-Object {
            foreach ($a in @((Get-ItemProperty $_.PSPath -ErrorAction SilentlyContinue).IPAddress)) {
                if ($a) { $usedByOthers[[string]$a] = $true }
            }
        }
    Get-NetIPAddress -AddressFamily IPv4 -ErrorAction SilentlyContinue |
        Where-Object { $_.InterfaceIndex -ne $adapter.ifIndex } | ForEach-Object { $usedByOthers[[string]$_.IPAddress] = $true }

    $currentIps = Get-NetIPAddress -InterfaceIndex $adapter.ifIndex -AddressFamily IPv4 -ErrorAction SilentlyContinue
    $hostIp = $null
    foreach ($ip in $currentIps) {
        # Kept: a 192.168.2.x/24 that Windows did not mark Duplicate or Invalid, unless another adapter
        # holds it and the remote does not answer on port 22
        if (-not $hostIp -and $ip.IPAddress -like "192.168.2.*" -and $ip.IPAddress -ne "192.168.2.1" -and
            $ip.PrefixLength -eq 24 -and
            "$($ip.AddressState)" -ne "Duplicate" -and "$($ip.AddressState)" -ne "Invalid" -and
            (-not $usedByOthers.ContainsKey($ip.IPAddress) -or
             (Test-NetConnection -ComputerName "192.168.2.1" -Port 22 -WarningAction SilentlyContinue).TcpTestSucceeded)) {
            $hostIp = $ip.IPAddress
        } elseif ($ip.IPAddress -notlike "169.254.*") {
            # Clean up old/conflicting static IPs on this interface
            Remove-NetIPAddress -InterfaceIndex $adapter.ifIndex -IPAddress $ip.IPAddress -Confirm:$false -ErrorAction SilentlyContinue
        }
    }

    # Ensure no default gateway is assigned to this point-to-point link
    Get-NetRoute -InterfaceIndex $adapter.ifIndex -DestinationPrefix "0.0.0.0/0" -ErrorAction SilentlyContinue |
        Remove-NetRoute -Confirm:$false -ErrorAction SilentlyContinue

    if ($hostIp) {
        Write-Host "[+] IP $hostIp/24 already assigned to '$($adapter.Name)'." -ForegroundColor Green
    } else {
        $hostIp = 2..254 | ForEach-Object { "192.168.2.$_" } | Where-Object { -not $usedByOthers.ContainsKey($_) } |
            Select-Object -First 1
        if (-not $hostIp) { throw "Every address in 192.168.2.2-254 is set on another adapter." }
        Write-Host "[*] Assigning static IP $hostIp/24 (no gateway) to '$($adapter.Name)'..." -ForegroundColor Yellow
        New-NetIPAddress -InterfaceIndex $adapter.ifIndex -IPAddress $hostIp -PrefixLength 24 -Confirm:$false | Out-Null
        Write-Host "[+] Configured $hostIp/24 on '$($adapter.Name)'." -ForegroundColor Green
    }

    # install_remote.py waits for the remote itself
    if ($AdapterGuid) { exit 0 }

    # 6. Test Connectivity to Remote
    Write-Host "[*] Probing connection to remote at 192.168.2.1..." -ForegroundColor Yellow
    $reachable = $false
    for ($attempt = 1; $attempt -le 5; $attempt++) {
        $tcp = Test-NetConnection -ComputerName "192.168.2.1" -Port 8088 -WarningAction SilentlyContinue
        if ($tcp.TcpTestSucceeded) {
            $reachable = $true
            Write-Host "[+] SUCCESS: Connected to Remote HTTP Setup Server (192.168.2.1:8088)!" -ForegroundColor Green
            break
        }
        $tcpSsh = Test-NetConnection -ComputerName "192.168.2.1" -Port 22 -WarningAction SilentlyContinue
        if ($tcpSsh.TcpTestSucceeded) {
            $reachable = $true
            Write-Host "[+] SUCCESS: Connected to Remote Dropbear SSH (192.168.2.1:22)!" -ForegroundColor Green
            break
        }
        Start-Sleep -Seconds 1
    }

    if (-not $reachable) {
        Write-Host "[i] Remote IP 192.168.2.1 not responding yet. Ensure remote is powered on and booted." -ForegroundColor Gray
    }
} else {
    Write-Host "[i] No active RNDIS network adapter detected yet." -ForegroundColor Gray
    if ($manualStepsNeeded) {
        # Exit status 3: install_remote.py names the Device Manager steps above in its hint
        Write-Host "[-] The remote has no RNDIS network driver: bind it by hand (steps above), then run this again." -ForegroundColor Red
        if (-not $NonInteractive) {
            Write-Host "`nPress any key to close this window..."
            $null = $Host.UI.RawUI.ReadKey("NoEcho,IncludeKeyDown")
        }
        exit 3
    }
    Write-Host "    Driver is ready; adapter will appear when remote boots with USB Ethernet enabled." -ForegroundColor Gray
}

Write-Host "======================================================================" -ForegroundColor Cyan
Write-Host " Setup complete! You can now run: python remote/setup_remote.py" -ForegroundColor Green
Write-Host "======================================================================" -ForegroundColor Cyan

if (-not $NonInteractive) {
    Write-Host "`nPress any key to close this window..."
    $null = $Host.UI.RawUI.ReadKey("NoEcho,IncludeKeyDown")
}
