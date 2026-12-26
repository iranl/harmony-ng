#!/bin/bash
# Tests of the host tools: the Python and shell scripts that run on the user's computer (install,
# deploy, backup, recovery, migration, firmware and build tools). No device contact: ssh, USB and
# the devices are replaced by fakes. The firmware tests are in tests/run_mock_suite.sh.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="$REPO_ROOT/build/tmp/test_host"
mkdir -p "$BUILD_DIR"
# The tests expect the backups/ folder of this checkout (tools/backup_location.py)
unset HNG_BACKUP_DIR

echo "==========================================================="
echo "  Harmony Host Tools Test Suite (Python $(python3 -c 'import sys; print("%d.%d" % sys.version_info[:2])'))"
echo "==========================================================="

# Every tool stops with a clear message on Python older than 3.13 (docs/FIRST_INSTALL_*.md)
python3 "$SCRIPT_DIR/test_python_minimum.py"

# build/deploy_hub.py: services started again after an early end (ssh and npm replaced), free space
python3 "$SCRIPT_DIR/test_deploy_hub_restart.py"
python3 "$SCRIPT_DIR/test_deploy_hub_ssh_guard.py"
python3 "$SCRIPT_DIR/test_deploy_hub_space.py"
# build/deploy_hub.py --no-icons: no question about icons.tar.gz and no download of Logitech's remote firmware
python3 "$SCRIPT_DIR/test_deploy_hub_no_icons.py"
# build/deploy_hub.py: a cut upload or switch leaves all old or all new programs (fake Hub, issue #917)
python3 "$SCRIPT_DIR/test_deploy_hub_switch.py"
python3 "$SCRIPT_DIR/test_deploy_hub_icons_version.py"
python3 "$SCRIPT_DIR/test_deploy_hub_stock_import.py"
python3 "$SCRIPT_DIR/test_deploy_hub_stage_remote_ota.py"
# build/deploy_hub.py: the files of the removed recovery access point go from older Hubs
python3 "$SCRIPT_DIR/test_deploy_hub_recovery_ap.py"
# build/gzip_assets.py: the output does not change between builds of the same input
python3 "$SCRIPT_DIR/test_gzip_assets_reproducible.py"

# remote/setup_remote.py: --no-screen writes remote_settings.conf, release bundle layout, SSH key names
python3 "$SCRIPT_DIR/test_setup_remote_no_screen.py"
python3 "$SCRIPT_DIR/test_setup_remote_bundle.py"
python3 "$SCRIPT_DIR/test_host_tools_ssh.py"
# remote/deploy_remote.py: stops before the restart when an upload fails (fake remote)
python3 "$SCRIPT_DIR/test_deploy_remote_failures.py"
# remote/deploy_remote.py: theme archives are built locally with USTAR and streamed to BusyBox
python3 "$SCRIPT_DIR/test_deploy_remote_archives.py"
# Remote plugins: tools/remote_plugin.py pack and put, deploy_remote.py's theme command (bundled
# themes refreshed, removed or replaced ones kept), the bundled themes' manifests
python3 "$SCRIPT_DIR/test_remote_plugin_tools.py"
# USB root boot scripts of tools/root_hub_usb.py and remote/setup_remote.py (refuse the other device class)
python3 "$SCRIPT_DIR/test_root_boot_scripts.py"

# tools/backup_hub.py keeps only complete tar archives (fake ssh)
python3 "$SCRIPT_DIR/test_backup_hub_check.py"
# tools/install_kernel6.py (mode detection, free space without Harmony-NG's BusyBox) and
# tools/uboot_mm_load.py (serial RAM load)
python3 "$SCRIPT_DIR/test_install_kernel6.py"
python3 "$SCRIPT_DIR/test_install_remote_kernel6.py"
# build/kernel6_remote/layout.sh (the volume layout under U-Boot-NG) and U-Boot-NG's logo on the remote
python3 "$SCRIPT_DIR/test_remote_layout_sh.py"
python3 "$SCRIPT_DIR/test_uboot_ng_remote_logo.py"
# tools/ssh_session.py: one login for the commands of a run; tools/install_kernel6.py: a backup's volumes
# in one stream; tools/link_speed.py: the USB link's speed; tools/backup_skip.py: skipping a backup (#805 s. 8)
python3 "$SCRIPT_DIR/test_ssh_session.py"
python3 "$SCRIPT_DIR/test_backup_stream.py"
python3 "$SCRIPT_DIR/test_link_speed.py"
python3 "$SCRIPT_DIR/test_backup_skip.py"
# tools/uncut.py: the part of a tool a stop must not cut (a kernel write)
python3 "$SCRIPT_DIR/test_uncut.py"
# tools/progress.py: the counts of a long transfer or wait, which install_core.py sends as progress events
python3 "$SCRIPT_DIR/test_progress.py"
python3 "$SCRIPT_DIR/test_uboot_loady_boot.py"
# build/deploy_hub.py: stock-kernel refusal, the Hub's 6.18 system against the local images
python3 "$SCRIPT_DIR/test_deploy_hub_kernel_check.py"
python3 "$SCRIPT_DIR/test_publish_ota_platform.py"
python3 "$SCRIPT_DIR/test_uboot_mm_load.py"
# tools/factory_reset.py stops and exits non-zero when a step fails (fake ssh)
python3 "$SCRIPT_DIR/test_factory_reset_tool.py"
# tools/factory_reset.py: every ssh login of a Hub reset (also the one that sends the script) carries the host key options
python3 "$SCRIPT_DIR/test_factory_reset_hostkey.py"
# tools/restore_stock.py against a fake Hub root (no network)
python3 "$SCRIPT_DIR/test_restore_stock.py"
# tools/backup_location.py: backups/ of a checkout or release bundle as before, else
# $XDG_STATE_HOME/harmony-ng/backups (0700); --backup-dir, then HNG_BACKUP_DIR, come first
python3 "$SCRIPT_DIR/test_backup_location.py"
# tools/root_hub_usb.py stock backup: the staged BusyBox must read a file, an archive needs entries
python3 "$SCRIPT_DIR/test_root_hub_stock_backup.py"
# tools/root_hub_usb.py LAN address: --hub-ip when USB gives none, the scan takes only a Hub
python3 "$SCRIPT_DIR/test_root_hub_usb_lan_address.py"
# tools/harmony_hid.py reports a cut file write (fake USB HID transport)
python3 "$SCRIPT_DIR/test_hid_write_result.py"
# tools/harmony_firmware.py flash flow (fake USB device)
python3 "$SCRIPT_DIR/test_harmony_firmware_flash.py"
# tools/migrate_hub_configs.py: tar.gz members stay in the extraction folder, transport, isMacro,
# Combined devices and command sequences kept
python3 "$SCRIPT_DIR/test_migrate_tar_paths.py"
python3 "$SCRIPT_DIR/test_migrate_keep_transport.py"
# tools/migrate_hub_configs.py: remote maps written compact, one the Hub would not read stops it
python3 "$SCRIPT_DIR/test_migrate_map_size.py"
python3 "$SCRIPT_DIR/test_root_hub_lan.py"
# tools/hub_discovery.py: the Hubs on the network (mDNS, SSDP) against loopback responders
python3 "$SCRIPT_DIR/test_hub_discovery.py"
# tools/install_hub.py: the one-command install against a fake Hub (steps, resume, order, JSON events)
python3 "$SCRIPT_DIR/test_install_hub.py"
# tools/install_remote.py: the same against a fake remote
python3 "$SCRIPT_DIR/test_install_remote.py"
# tools/diagnose.py: the installer's diagnostics against fake devices
python3 "$SCRIPT_DIR/test_diagnose.py"
# tools/setup_remote_driver.ps1: a static address on the remote's adapter alone (fake Windows cmdlets, needs pwsh)
python3 "$SCRIPT_DIR/test_setup_remote_driver.py"
# The release bundles (release.yml packaging step, fake build outputs): tools, documents, links
python3 "$SCRIPT_DIR/test_release_bundle_docs.py"
# docs/RELEASE_TESTS.md and its issue form list the same checks
python3 "$SCRIPT_DIR/test_release_checklist.py"

# Test groups of the host tools kept in their own files (tests/suite.d/*host-tools*.sh)
for suite_part in "$SCRIPT_DIR"/suite.d/*host-tools*.sh; do
    [ -e "$suite_part" ] || continue
    echo "[-] Test group $(basename "$suite_part" .sh)"
    . "$suite_part"
done

echo "==========================================================="
echo "  ALL HOST TOOLS TESTS COMPLETED WITH 100% PASS"
echo "==========================================================="
