#!/bin/sh
# Safe reboot script for Harmony Hub (Atheros AR9330)
# Prevents warm reset SPI arbiter / NOR flash bus lockups.

# The last update could not write the Linux 6.18 kernel and the kernel partition holds no
# bootable kernel (update.sh apply_kernel6): a restart would not come back. Refused (nothing
# stopped) unless --force. Exit 0: the API routes call "safe_reboot.sh || reboot -f".
if [ -e /tmp/harmony_kernel_incomplete ] && [ "$1" != "--force" ]; then
  echo "safe_reboot: the kernel partition is incomplete (the last update could not write it): not restarting. Run the update again, or the install tool from a PC; --force restarts anyway." >&2
  exit 0
fi

# Kernel module packages for the system an update staged for this restart (docs/KERNEL_PACKAGES.md):
# the root file system it brings may leave out drivers this Hub uses (USB storage, which the next
# boot needs when the data are on a stick), and an update by an update.sh that did not know
# packages did not fetch them. update.sh kpkg-sync returns at once when nothing is staged, nothing
# is used, or the update fetched them (apply_kernel6). Before anything stops: it downloads.
# When it fails and the Hub reaches its data (a USB stick) or its network (a USB Wi-Fi adapter)
# only with such a package, the Hub does not restart: the new system would start without them, and
# the old one still runs. The services the update stopped start again, and the reason is shown as
# the update's error (hub_daemon: state=failed, the first "[-]" line of the log). The next restart
# tries again; --force restarts anyway. Exit 0 as above.
if [ -f /cache/kernel6/rootfs.sqfs ] && [ -x /data/harmony/update.sh ] && grep -q 'kpkg-sync' /data/harmony/update.sh 2>/dev/null; then
  if ! /data/harmony/update.sh kpkg-sync > /tmp/kpkg_sync.log 2>&1 < /dev/null && [ "$1" != "--force" ] &&
     { [ -s /cache/kernel6/usb-storage ] || [ -e /tmp/harmony_wifi_adapter ]; }; then
    _why=$(sed -n 's/^\[-\] //p' /tmp/kpkg_sync.log 2>/dev/null | sed -n 1p)
    _msg="[-] Not restarted: the update is installed, but its new system needs a driver package for the USB stick or the USB Wi-Fi adapter this Hub uses, and that package is missing: ${_why:-kpkg-sync failed.} The old system keeps running. Restart the Hub to try again."
    echo "$_msg" >&2
    echo "$_msg" > /tmp/update_apply.log 2>/dev/null
    _run=$(sed -n 's/^run=//p' /tmp/hub_update.state 2>/dev/null | sed -n 1p)
    { echo "state=failed"; [ -z "$_run" ] || echo "run=$_run"; } > /tmp/hub_update.state.tmp 2>/dev/null &&
      mv -f /tmp/hub_update.state.tmp /tmp/hub_update.state 2>/dev/null
    rm -f /tmp/hub_updating.flag 2>/dev/null
    if [ -e /tmp/harmony_stop ]; then
      rm -f /tmp/harmony_stop 2>/dev/null
      [ -x /data/harmony/init.sh ] && /data/harmony/init.sh restart >/dev/null 2>&1 </dev/null &
    fi
    exit 0
  fi
fi

# 0. Stop the init.sh supervisor loops first: they restart a killed daemon after 5 s, which would
#    put hub_rf back on /dev/rfspi inside the reboot window below (same steps as "init.sh stop")
touch /tmp/harmony_stop 2>/dev/null || true
for _spid in $(cat /tmp/harmony_supervisors.pid 2>/dev/null); do
  kill -9 "$_spid" 2>/dev/null || true
done
rm -f /tmp/harmony_supervisors.pid 2>/dev/null || true

# 1. Terminate RF and background workers immediately to release /dev/rfspi and Bluetooth UART
killall -9 hub_rf hub_btstack hub_daemon 2>/dev/null || true

# A requested reboot is not a failed boot: keep it out of the emergency recovery counter
rm -f /data/harmony/reboot_counter 2>/dev/null || true

# 2. Wait for in-flight SPI hardware transactions to complete
sleep 2

# 3. Flush write buffers to NOR flash
/cache/bin/sync 2>/dev/null || sync 2>/dev/null || true
# Allow JFFS2 eraseblock garbage collection and flash sector erasures to settle
sleep 6

# 4. Remount partitions read-only to commit clean JFFS2 superblocks
mount -o remount,ro /data 2>/dev/null || true
mount -o remount,ro /cache 2>/dev/null || true

# 5. Final sync and reset
sync 2>/dev/null || true
sleep 3
reboot -f
