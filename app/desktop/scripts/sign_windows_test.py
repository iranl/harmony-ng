"""Create a distinctly labelled local test ZIP. No trust installation, publishing or timestamp service."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess

import package_setup as setup


HELPER = "hng-remote.exe"
SUBJECT = "CN=Harmony-NG Local Test Only"
POWERSHELL = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32/WindowsPowerShell/v1.0/powershell.exe"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check_certificate(thumbprint, files=()):
    # Never treat an arbitrary UnknownError as success. Windows must report the
    # specific untrusted-root HRESULT in its own locale and the exact signer.
    script = r"""
$ErrorActionPreference = 'Stop'
$env:PSModulePath = "$PSHOME\Modules"
Import-Module Microsoft.PowerShell.Security
$pin = $env:HNG_TEST_CERT
$c = Get-Item -LiteralPath "Cert:\CurrentUser\My\$pin"
if ($c.Subject -ne $env:HNG_TEST_SUBJECT -or $c.Subject -ne $c.Issuer -or
    !$c.HasPrivateKey -or $c.NotAfter -lt (Get-Date) -or $c.NotBefore -gt (Get-Date) -or
    '1.3.6.1.5.5.7.3.3' -notin $c.EnhancedKeyUsageList.ObjectId) {
    throw 'Expected the current user Harmony-NG test code signing certificate'
}
foreach ($store in 'CurrentUser\Root','LocalMachine\Root','CurrentUser\TrustedPublisher','LocalMachine\TrustedPublisher') {
    if (Test-Path -LiteralPath "Cert:\$store\$pin") { throw 'Test certificate must remain untrusted' }
}
$untrusted = [ComponentModel.Win32Exception]::new(-2146762487).Message.Trim()
foreach ($file in ($env:HNG_TEST_FILES -split "\n")) {
    if (!$file) { continue }
    $sig = Get-AuthenticodeSignature -LiteralPath $file
    if ($sig.SignatureType -ne 'Authenticode' -or $sig.SignerCertificate.Thumbprint -ne $pin -or
        $sig.Status -ne 'UnknownError' -or $sig.StatusMessage.Trim() -ne $untrusted) {
        throw "Unexpected test signature on $file ($($sig.Status))"
    }
}
"""
    env = dict(os.environ, HNG_TEST_CERT=thumbprint, HNG_TEST_SUBJECT=SUBJECT,
               HNG_TEST_FILES="\n".join(map(str, files)))
    env.pop("PSModulePath", None)
    subprocess.run([POWERSHELL, "-NoProfile", "-NonInteractive", "-Command", script],
                   env=env, check=True, timeout=60)


class TestSigner:
    def __init__(self, tool, thumbprint, helper, helper_sha256):
        if not re.fullmatch(r"[0-9a-fA-F]{40}", thumbprint):
            raise ValueError("Expected a Windows certificate thumbprint")
        if not re.fullmatch(r"[0-9a-fA-F]{64}", helper_sha256):
            raise ValueError("Expected the reviewed helper SHA-256")
        self.tool = tool
        self.thumbprint = thumbprint
        self.source = helper
        self.expected = helper_sha256.lower()
        self.signed = {}

    def sign(self, path):
        # /sha1 selects the certificate by thumbprint. The file digest is SHA-256.
        subprocess.run([self.tool, "sign", "/s", "My", "/sha1", self.thumbprint,
                        "/fd", "SHA256", "/d", "Harmony-NG Local Test Only", path],
                       check=True, timeout=60)
        self.signed[path.name] = digest(path)

    def build(self, root):
        helper = root / HELPER
        shutil.copyfile(self.source, helper)
        if digest(helper) != self.expected:
            raise ValueError("Wrong helper. Review the existing-remote build before signing.")
        check_certificate(self.thumbprint)
        self.sign(helper)
        # Setup checks the entire helper, including its Authenticode signature.
        target = root.parent / "build"
        env = dict(os.environ, HNG_REMOTE_SHA256=self.signed[HELPER],
                   HNG_EXISTING_REMOTES_ONLY="1", CARGO_TARGET_DIR=str(target))
        env.pop("HNG_REMOTE_PHOTOS", None)
        # The environment flag alone only limits touchscreen actions. The feature also
        # removes stock Hub installation, so the signed build matches the upgrade download.
        subprocess.run(["cargo", "build", "--locked", "--release", "--offline",
                        "--features", "upgrade-only"],
                       cwd=setup.DESKTOP, env=env, check=True)
        app = root / setup.WIN_EXE
        shutil.copyfile(target / "release/harmony-ng-setup.exe", app)
        self.sign(app)

    def verify_bundle(self, root):
        paths = (root / HELPER, root / setup.WIN_EXE)
        if {p.name: digest(p) for p in paths} != self.signed:
            raise ValueError("Signed files changed during packaging")
        check_certificate(self.thumbprint, paths)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--signtool", type=Path, required=True)
    parser.add_argument("--thumbprint", required=True)
    parser.add_argument("--helper", type=Path, required=True, help="Reviewed existing-remote helper")
    parser.add_argument("--helper-sha256", required=True)
    parser.add_argument("--hub-zip", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    signer = TestSigner(args.signtool.resolve(strict=True), args.thumbprint,
                        args.helper.resolve(strict=True), args.helper_sha256)
    setup.package(args.output.resolve(), args.hub_zip.read_bytes(), signing=signer)


if __name__ == "__main__":
    main()
