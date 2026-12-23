#!/usr/bin/env python3
"""tools/setup_remote_driver.ps1 -AdapterGuid: a static address on the remote's network adapter, nothing else;
and the whole script: the bundled driver on x86/x64, Windows' own RNDIS driver on Windows on ARM (#986).

The script runs in PowerShell with the Windows cmdlets and the administrator check replaced; the fakes
write each change they are asked for. Skipped where there is no pwsh (the CI runners have it).
"""

from __future__ import annotations

import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "tools"))
import install_remote  # noqa: E402

SCRIPT = REPO_DIR / "tools" / "setup_remote_driver.ps1"
REMOTE, OTHER = "4D36E972-E325-11CE-BFC1-08002BE10318", "11111111-2222-3333-4444-555555555555"
ADMIN_CHECK = "$isAdmin = ([Security.Principal.WindowsPrincipal]"
FAKES = """
$ips = @(%(ips)s)
function Get-NetAdapter {
    [pscustomobject]@{ Name = 'Ethernet 2'; Status = 'Up'; ifIndex = 2; InterfaceGuid = '{%(other)s}' }
    [pscustomobject]@{ Name = 'Ethernet 3'; Status = '%(status)s'; ifIndex = 3; InterfaceGuid = '{%(remote)s}' }
}
function Get-NetIPAddress {
    [CmdletBinding()] param($InterfaceIndex, $AddressFamily)
    $ips | Where-Object { -not $InterfaceIndex -or $_.InterfaceIndex -eq $InterfaceIndex }
}
function Get-ChildItem { [CmdletBinding()] param($Path) [pscustomobject]@{ PSChildName = '{OLD}'; PSPath = 'OLD' } }
function Get-ItemProperty { [CmdletBinding()] param($Path) [pscustomobject]@{ IPAddress = @(%(registry)s) } }
function Get-NetRoute { }
function New-NetIPAddress {
    [CmdletBinding()] param($InterfaceIndex, $IPAddress, $PrefixLength, $DefaultGateway, [switch]$Confirm)
    Write-Host "CHANGE add $IPAddress/$PrefixLength on $InterfaceIndex gateway=$DefaultGateway"
}
function Remove-NetIPAddress { Write-Host "CHANGE remove $args" }
function Remove-NetRoute { process { Write-Host "CHANGE route $_" } }   # as the cmdlet: once per route piped in
function Get-PnpDevice { Write-Host "CHANGE device" }
function pnputil.exe { Write-Host "CHANGE driver" }
"""


@unittest.skipUnless(shutil.which("pwsh"), "no PowerShell")
class AddressOnly(unittest.TestCase):
    def run_script(self, *ips: tuple[int, str], registry: str = "", status: str = "Up") -> tuple[int, list[str]]:
        rows = ", ".join(f"[pscustomobject]@{{ InterfaceIndex = {index}; IPAddress = '{ip}'; PrefixLength = 24 }}"
                         for index, ip in ips)
        fakes = FAKES % {"ips": rows, "registry": registry, "status": status, "remote": REMOTE, "other": OTHER}
        lines = SCRIPT.read_text(encoding="utf-8").splitlines()
        at = next(i for i, line in enumerate(lines) if line.startswith(ADMIN_CHECK))
        lines[at] = fakes + "$isAdmin = $true"
        with tempfile.TemporaryDirectory() as tmp:
            script = pathlib.Path(tmp) / SCRIPT.name
            script.write_text("\n".join(lines), encoding="utf-8")
            res = subprocess.run(["pwsh", "-NoProfile", "-File", str(script), "-NonInteractive", "-AdapterGuid",
                                  REMOTE], capture_output=True, text=True, timeout=60)
        return res.returncode, [line for line in res.stdout.splitlines() if line.startswith("CHANGE")]

    def test_first_free_address_without_a_gateway(self):
        self.assertEqual(self.run_script((2, "192.168.1.20"), (3, "169.254.12.34")),
                         (0, ["CHANGE add 192.168.2.2/24 on 3 gateway="]))

    def test_addresses_of_other_adapters_are_not_taken(self):
        self.assertEqual(self.run_script((2, "192.168.2.3"), (3, "169.254.12.34"), registry="'192.168.2.2'"),
                         (0, ["CHANGE add 192.168.2.4/24 on 3 gateway="]))

    def test_an_address_the_adapter_got_meanwhile_stays(self):
        for ip in ("192.168.2.7", "10.0.0.5"):
            self.assertEqual(self.run_script((3, "169.254.12.34"), (3, ip)), (0, []), ip)

    def test_an_adapter_that_is_gone(self):
        self.assertEqual(self.run_script((3, "169.254.12.34"), status="Disconnected"), (1, []))


# The whole script (no -AdapterGuid): the driver, then the address. The remote is bound as a serial port
# (COM) or as a network adapter; Windows' own RNDIS driver is bound by a fake HarmonyNg.RndisBinder, which
# the script then takes instead of compiling its own.
FULL_FAKES = """
$env:PROCESSOR_ARCHITECTURE = '%(arch)s'
$env:PROCESSOR_ARCHITEW6432 = $null
$env:SystemRoot = '%(root)s'
function Get-CimInstance { [CmdletBinding()] param($ClassName) [pscustomobject]@{ Architecture = %(cpu)s } }
function Test-Path { [CmdletBinding()] param($Path) $true }
function Resolve-Path { [CmdletBinding()] param($Path) [pscustomobject]@{ Path = $Path } }
function Start-Sleep { }
function pnputil.exe { Write-Host "CHANGE pnputil $($args[0])"; $global:LASTEXITCODE = %(pnputil)s }
function Get-PnpDevice {
    [CmdletBinding()] param([switch]$PresentOnly, $InstanceId)
    [pscustomobject]@{ InstanceId = '%(device)s'; FriendlyName = 'USB Serial Device (COM5)'; Class = '%(cls)s';
                       Status = 'OK'; Problem = 'CM_PROB_NONE' }
}
function Get-PnpDeviceProperty {
    [CmdletBinding()] param($InstanceId, $KeyName)
    [pscustomobject]@{ KeyName = $KeyName; Data = @(%(compat)s) }
}
$global:bound = %(bound_before)s
function Get-NetAdapter {
    if ($global:bound) {
        [pscustomobject]@{ Name = 'Ethernet 3'; Status = 'Up'; ifIndex = 3; InterfaceGuid = '{%(remote)s}';
                           PnPDeviceID = '%(device)s'; InterfaceDescription = 'Remote NDIS Compatible Device' }
    }
}
function Get-NetIPAddress { }
function Get-NetRoute { }
function Remove-NetRoute { process { Write-Host "CHANGE route $_" } }
function Remove-NetIPAddress { Write-Host "CHANGE remove $args" }
function Get-ChildItem { }
function New-NetIPAddress {
    [CmdletBinding()] param($InterfaceIndex, $IPAddress, $PrefixLength, $DefaultGateway, [switch]$Confirm)
    Write-Host "CHANGE add $IPAddress/$PrefixLength on $InterfaceIndex gateway=$DefaultGateway"
}
function Test-NetConnection { [CmdletBinding()] param($ComputerName, $Port) [pscustomobject]@{ TcpTestSucceeded = $true } }
Add-Type -TypeDefinition @'
namespace HarmonyNg {
    public static class RndisBinder {
        public static int Bind(string instanceId, string inf, out string detail) {
            detail = "fake";
            // the file name, whichever separator Join-Path used (92: a backslash)
            string name = inf.Substring(inf.LastIndexOfAny(new char[] { '/', (char)92 }) + 1);
            System.Console.WriteLine("CHANGE bind " + instanceId + " " + name);
            return %(bind_rc)s;
        }
    }
}
'@
"""
DEVICE = r"USB\VID_0525&PID_A4A2\5&1A2B3C4D&0&1"
# An interface of the remote in USB HID mode (046D:C12B) with no driver: not its USB network
HID_CHILD = r"USB\VID_046D&PID_C12B&MI_01\6&2B3C4D5E&0&0001"
HID_COMPAT = "'USB\\Class_03&SubClass_00&Prot_00', 'USB\\Class_03&SubClass_00', 'USB\\Class_03'"
RNDIS_COMPAT = "'USB\\Class_E0&SubClass_01&Prot_03', 'USB\\Class_E0&SubClass_01', 'USB\\Class_E0'"


@unittest.skipUnless(shutil.which("pwsh"), "no PowerShell")
class Driver(unittest.TestCase):
    def run_script(self, arch: str = "ARM64", cpu: int = 12, cls: str = "Ports", bind_rc: int = 0,
                   pnputil: int = 0, device: str = DEVICE, compat: str = "") -> tuple[int, list[str], str]:
        with tempfile.TemporaryDirectory() as tmp:
            # the fake binder sets the adapter up once it is called (the bound flag is read by Get-NetAdapter)
            binder_sets = "$global:bound = $true; " if bind_rc == 0 else ""
            fakes = FULL_FAKES % {"arch": arch, "cpu": cpu, "root": tmp, "pnputil": pnputil, "device": device,
                                  "cls": cls, "compat": compat, "bound_before": "$true" if cls == "Net" else "$false",
                                  "remote": REMOTE, "bind_rc": bind_rc}
            lines = SCRIPT.read_text(encoding="utf-8").splitlines()
            at = next(i for i, line in enumerate(lines) if line.startswith(ADMIN_CHECK))
            lines[at] = fakes + "$isAdmin = $true"
            text = "\n".join(lines).replace(
                "$rc = [HarmonyNg.RndisBinder]::Bind($InstanceId, $inf, [ref]$detail)",
                "$rc = [HarmonyNg.RndisBinder]::Bind($InstanceId, $inf, [ref]$detail); " + binder_sets)
            script = pathlib.Path(tmp) / SCRIPT.name
            script.write_text(text, encoding="utf-8")
            res = subprocess.run(["pwsh", "-NoProfile", "-File", str(script), "-NonInteractive"],
                                 capture_output=True, text=True, timeout=120)
        # sorted: the fake binder writes to the console itself, beside PowerShell's host output
        return res.returncode, sorted(line for line in res.stdout.splitlines() if line.startswith("CHANGE")), res.stdout

    def test_windows_on_arm_binds_windows_own_rndis_driver(self):
        """#986: the bundled driver has no ARM64 section; netrndis.inf is bound, then the address is set"""
        for arch, cpu in (("ARM64", 12), ("AMD64", 12)):   # native, and PowerShell under x64 emulation
            with self.subTest(arch=arch):
                rc, changes, _ = self.run_script(arch=arch, cpu=cpu)
                self.assertEqual((rc, changes), (0, ["CHANGE add 192.168.2.2/24 on 3 gateway=",
                                                     f"CHANGE bind {DEVICE} netrndis.inf"]))

    def test_a_driver_that_cannot_be_bound_names_the_device_manager_steps(self):
        rc, changes, out = self.run_script(bind_rc=5)
        self.assertEqual((rc, changes), (3, [f"CHANGE bind {DEVICE} netrndis.inf"]))
        self.assertIn("Remote NDIS Compatible Device", out)
        self.assertIn("netrndis.inf", out)

    def test_a_logitech_node_that_is_no_rndis_function_is_left_alone(self):
        """046D:C12B is also the remote in USB HID mode (and C132 the Pro 2400 Hub): a driverless interface
        whose compatible ids show no RNDIS function gets no restart, removal or driver"""
        for arch, cpu in (("ARM64", 12), ("AMD64", 9)):
            with self.subTest(arch=arch):
                rc, changes, out = self.run_script(arch=arch, cpu=cpu, cls="", device=HID_CHILD, compat=HID_COMPAT)
                pnputil = ["CHANGE pnputil /add-driver"] if arch == "AMD64" else []
                self.assertEqual((rc, changes), (0, pnputil))
                self.assertNotIn("Detected remote hardware", out)

    def test_a_logitech_rndis_function_is_bound(self):
        rc, changes, _ = self.run_script(cls="", device=HID_CHILD, compat=RNDIS_COMPAT)
        self.assertEqual((rc, changes), (0, ["CHANGE add 192.168.2.2/24 on 3 gateway=",
                                             f"CHANGE bind {HID_CHILD} netrndis.inf"]))

    def test_x64_uses_the_bundled_driver(self):
        """The remote bound already: pnputil adds the package but installs it nowhere (259), which is no
        failure, and the adapter without an IPv4 address gets one (#986)"""
        rc, changes, _ = self.run_script(arch="AMD64", cpu=9, cls="Net", pnputil=259)
        self.assertEqual((rc, changes), (0, ["CHANGE add 192.168.2.2/24 on 3 gateway=", "CHANGE pnputil /add-driver"]))


@unittest.skipUnless(shutil.which("pwsh"), "no PowerShell")
class Elevation(unittest.TestCase):
    def test_a_start_that_fails_is_not_a_success(self):
        """Administrator rights refused: Start-Process fails and there is no process to take the exit code of"""
        command = install_remote.driver_command(SCRIPT)
        fake = "function Start-Process { [CmdletBinding()] param($FilePath, $Verb, [switch]$Wait, [switch]$PassThru, " \
               "$ArgumentList) Write-Error 'canceled by the user' }; "
        res = subprocess.run(["pwsh", "-NoProfile", "-Command", fake + command], capture_output=True, timeout=60)
        self.assertEqual(res.returncode, 1)


if __name__ == "__main__":
    unittest.main()
