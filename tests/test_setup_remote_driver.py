#!/usr/bin/env python3
"""tools/setup_remote_driver.ps1 -AdapterGuid: a static address on the remote's network adapter, nothing else.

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
