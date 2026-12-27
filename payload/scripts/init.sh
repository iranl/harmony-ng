#!/bin/sh
PATH=/data/harmony/bin:/cache/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
trap '' HUP
# run from a plugin (or a shell that exported these): hub_daemon and the other services must
# not look like plugin processes to the stop sweeps. unset alone is not enough: a forked
# ( ... ) & supervisor keeps this shell's exec-time /proc/<pid>/environ, so run again clean.
if [ -n "$HARMONY_PLUGIN_ID$HARMONY_SOCKET$HARMONY_PLUGIN_DATA" ]; then
  unset HARMONY_PLUGIN_ID HARMONY_SOCKET HARMONY_PLUGIN_DATA
  exec /bin/sh "$0" "$@"
fi
LOG=/tmp/harmony-init.log

sync_fs() {
  sync 2>/dev/null || true
}

# / is a union over /data, so these are flash writes: a file is rewritten only when its content
# changes (every start used to rewrite them), through a temporary name, so a power cut never
# leaves it empty. Usage: write_if_changed PATH MODE
write_if_changed() {
  _wic_new=$(cat)
  if [ -f "$1" ] && [ "$(cat "$1" 2>/dev/null)" = "$_wic_new" ]; then
    return 0
  fi
  printf '%s\n' "$_wic_new" > "$1.tmp" && chmod "$2" "$1.tmp" && mv -f "$1.tmp" "$1"
}

# A symlink is replaced only when it does not point there already. Usage: link_if_changed TARGET LINK
# The stock BusyBox has no readlink (the extended one in /cache/bin has): ls -l tells it then.
link_target() {
  readlink "$1" 2>/dev/null || ls -l "$1" 2>/dev/null | sed -n 's/.* -> //p'
}
link_if_changed() {
  if [ -L "$2" ] && [ "$(link_target "$2")" = "$1" ]; then
    return 0
  fi
  ln -sf "$1" "$2"
}

echo "$(date) harmony init start: $1" >> "$LOG"

case "$1" in
  stop)
    echo "$(date) Stopping harmony services..." >> "$LOG"
    touch /tmp/harmony_stop
    # Gracefully terminate hub_rf so it releases SPI device and closes /dev/rfspi
    killall -15 hub_rf 2>/dev/null || true
    sleep 1
    # Terminate recorded supervisor loops
    if [ -f /tmp/harmony_supervisors.pid ]; then
      for _spid in $(cat /tmp/harmony_supervisors.pid 2>/dev/null); do
        kill -9 "$_spid" 2>/dev/null || true
      done
      rm -f /tmp/harmony_supervisors.pid 2>/dev/null || true
    fi
    # Terminate any legacy or untracked init.sh subshell loops, but not the caller: a shell
    # that runs "init.sh stop" (such as deploy_hub over SSH) has init.sh in its command line
    for _p in $(ps | grep 'init\.sh' | grep -v 'grep' | sed 's/^[ ]*//' | cut -d' ' -f1 2>/dev/null); do
      [ -n "$_p" ] && [ "$_p" != "$$" ] && [ "$_p" != "$PPID" ] && kill -9 "$_p" 2>/dev/null || true
    done
    # Plugins are children of hub_daemon: on SIGTERM it stops each one (SIGTERM, 1 s, SIGKILL)
    killall -15 hub_daemon 2>/dev/null || true
    sleep 2
    # Terminate all daemon processes
    killall -9 hub_rf hub_daemon hub_btstack hub_usbwifi 2>/dev/null || true
    # Plugin processes still left (hub_daemon was hung or already gone, or a helper still runs
    # the EXIT trap of hub_daemon's SIGTERM): found by the HARMONY_SOCKET that hub_daemon puts
    # in their environment. A shell or a program started by hand in a plugin folder has none
    # (a sweep by working directory killed the caller's shell). This script and the shells
    # that started it are never taken. Up to 5 s to finish on their own (the ps5-wake helper
    # restores the Hub's Bluetooth address and removes its lock), then SIGTERM, 1 s, SIGKILL
    # to the ones that still have the plugin environment (a pid freed and reused is not).
    _keep=" $$ "
    _a=$PPID
    _i=0
    while [ -n "$_a" ] && [ "$_a" -gt 1 ] 2>/dev/null && [ $_i -lt 32 ]; do
      _keep="$_keep$_a "
      _a=$(awk '/^PPid:/ { print $2 }' "/proc/$_a/status" 2>/dev/null)
      _i=$((_i + 1))
    done
    plugin_pids() {
      for _e in /proc/[0-9]*/environ; do
        _p=${_e#/proc/}
        _p=${_p%/environ}
        case "$_keep" in *" $_p "*) continue ;; esac
        tr '\000' '\n' < "$_e" 2>/dev/null | grep -q '^HARMONY_SOCKET=/tmp/plugins/' && echo "$_p"
      done
    }
    _left=$(plugin_pids)
    _i=0
    while [ -n "$_left" ] && [ $_i -lt 5 ]; do
      sleep 1
      _i=$((_i + 1))
      _left=$(plugin_pids)
    done
    if [ -n "$_left" ]; then
      kill -15 $_left 2>/dev/null || true
      sleep 1
      _left=$(plugin_pids)
      [ -n "$_left" ] && kill -9 $_left 2>/dev/null || true
    fi
    rm -f /tmp/plugins/*.sock 2>/dev/null || true
    # the USB Wi-Fi setup started as "hub_util usbwifi" (no hub_usbwifi link) runs as hub_util
    for _p in $(pidof hub_util 2>/dev/null); do
      case "$(tr '\000' ' ' < "/proc/$_p/cmdline" 2>/dev/null)" in
        *" usbwifi"*) kill -9 "$_p" 2>/dev/null || true ;;
      esac
    done
    rm -f /tmp/harmony_watchdog.pid 2>/dev/null || true
    sync_fs
    exit 0
    ;;
  restart)
    echo "$(date) Restarting harmony services..." >> "$LOG"
    $0 stop
    sleep 1
    $0 start &
    exit 0
    ;;
  start)
    # Continue below
    ;;
esac

# Clear stop trigger flag and any stale LED busy flag from an interrupted pairing/update
rm -f /tmp/harmony_stop /tmp/hub_led_busy 2>/dev/null || true

# Avoid duplicate supervisor loop spawns
if [ -f /tmp/harmony_supervisors.pid ]; then
  _any_alive=0
  for _spid in $(cat /tmp/harmony_supervisors.pid 2>/dev/null); do
    if [ -d "/proc/$_spid" ]; then
      _any_alive=1
      break
    fi
  done
  if [ "$_any_alive" = "1" ]; then
    echo "$(date) harmony supervisors already running" >> "$LOG"
    exit 0
  fi
fi
rm -f /tmp/harmony_supervisors.pid 2>/dev/null || true

# An update cut while its new files took their place (update.sh switch_files) is finished before
# anything starts, and the new files of one cut earlier go. This file may have been one of them:
# the installed one starts over (once: the list is gone then).
if [ -f /data/harmony/finish_install.sh ] && sh /data/harmony/finish_install.sh >> "$LOG" 2>&1; then
  echo "$(date) the last update was cut while its files took their place: finished" >> "$LOG"
  exec /bin/sh "$0" "$@"
fi
# One that could not be finished, nor undone (update_trial.sh boot), leaves new and old programs: some
# files of its list still wait and some do not (all of them: the old programs are whole), or going
# back has begun and not ended (also when only settings of the new version are left). As on a
# platform mismatch (4b) no Hub service starts then, and the network and SSH stay. The next start
# tries again.
SWITCH_UNFINISHED=""
if [ -f /data/harmony/update_prev/list ] && [ -f /data/harmony/update_prev/back ]; then
  SWITCH_UNFINISHED=1
elif [ -f /data/harmony/install_switch ]; then
  _waits=""
  _placed=""
  while read -r _md5 _file; do
    [ "$_md5" = end ] && break
    if [ -f "$_file.new" ]; then _waits=1; else _placed=1; fi
  done < /data/harmony/install_switch
  [ -n "$_waits" ] && SWITCH_UNFINISHED=$_placed
fi
if [ -n "$SWITCH_UNFINISHED" ]; then
  _way="check that /data and /cache are neither full nor read-only (df, mount, dmesg; the lines above may name the file), then restart the Hub, which tries again"
  # (deploy_hub.py refuses while the list is there)
  [ -f /data/harmony/install_switch ] || _way="$_way, or deploy a release from a PC (build/deploy_hub.py)"
  echo "$(date) The files of the last update could not all be put in place: no Hub service is started. Over SSH, $_way." >> "$LOG"
  echo "init.sh: the last update is half installed: no Hub service started" > /dev/kmsg 2>/dev/null || true
fi
echo "$$" > /tmp/harmony_watchdog.pid

# 5-minute stability timer in background
(
  sleep 300
  echo 0 > /data/harmony/reboot_counter 2>/dev/null || true
  sync_fs
  echo "$(date) Hub uptime > 5m achieved, reboot counter reset" >> /tmp/boot_stability.log
) &

export LD_PRELOAD=""

# Set kernel printk loglevel according to debug logging config
# On Linux 6.18, keep console_loglevel at 1 so kernel messages do not blast
# ASCII text onto the CSR8811 Bluetooth BCSP UART link.
case "$(uname -r 2>/dev/null)" in
  6.*)
    echo "1 4 1 7" > /proc/sys/kernel/printk 2>/dev/null || true
    ;;
  *)
    if [ -f /data/harmony/debug_logging.conf ]; then
      echo "7 4 1 7" > /proc/sys/kernel/printk 2>/dev/null || true
    else
      echo "3 4 1 7" > /proc/sys/kernel/printk 2>/dev/null || true
    fi
    ;;
esac

# 1. Clean up legacy flash artifacts to minimize flash wear and reclaim space
rm -rf /cache/*.log /cache/crashlog-*.json /tmp/harmony_bthid_remote.pid 2>/dev/null || true
rm -rf /cache/www/assets/icons 2>/dev/null || true
for _f in /cache/www/assets/*.js /cache/www/assets/*.css /cache/www/index.html; do
  [ -f "${_f}.gz" ] && rm -f "$_f" 2>/dev/null || true
done
rm -f /cache/www/assets/*.png.gz /cache/www/*.png.gz 2>/dev/null || true
rm -f /data/*.ota* /data/*.tar.gz /data/*.zip /data/harmony/*.log /data/harmony/bin/*.old /data/harmony/bin/*.bak 2>/dev/null || true
rm -f /data/harmony/bin/pair_b25.sh /data/harmony/bin/do_pair.sh /data/harmony/bin/test_ble_diag /data/harmony/bin/test_smp /data/harmony/bin/test_hci_sniff /data/rf_pair_test /data/test_hub_tx 2>/dev/null || true
rm -f /data/harmony/g_serial.ko /data/harmony/mknod_bin /data/harmony/mknod 2>/dev/null || true
rm -f /data/harmony/modules/*.bak 2>/dev/null || true

# Maintain WebUI in /cache/www to preserve critical /data flash space
if [ -d /data/harmony/www ] && [ ! -L /data/harmony/www ]; then
  mkdir -p /cache/www 2>/dev/null
  cp -rf /data/harmony/www/* /cache/www/ 2>/dev/null || true
  rm -rf /data/harmony/www 2>/dev/null || true
fi
mkdir -p /cache/www/assets/icons 2>/dev/null || true
[ -L /data/harmony/www ] || ln -sfn /cache/www /data/harmony/www 2>/dev/null || true

# Prune unreferenced/orphaned web UI bundles in /cache/www/assets
if [ -f /cache/www/index.html ] && [ -d /cache/www/assets ]; then
  _ajs=$(sed -n 's/.*src=["'\'']\.\/assets\/\(index-[^"'\'']*\.js\)["'\''].*/\1/p' /cache/www/index.html 2>/dev/null)
  _acss=$(sed -n 's/.*href=["'\'']\.\/assets\/\(index-[^"'\'']*\.css\)["'\''].*/\1/p' /cache/www/index.html 2>/dev/null)
  if [ -n "$_ajs" ] && [ -n "$_acss" ]; then
    _ajsb="${_ajs%.js}"
    _acssb="${_acss%.css}"
    for _f in /cache/www/assets/index-*.js* /cache/www/assets/index-*.css*; do
      [ -f "$_f" ] || continue
      _fn="${_f##*/}"
      case "$_fn" in
        "${_ajsb}"*|"${_acssb}"*) ;;
        *) rm -f "$_f" ;;
      esac
    done
  fi
fi

# 3. Shell Profile & Extended BusyBox (Installed strictly into /cache/bin; /bin/sh is NEVER touched)
rm -f /data/bin/sh /data/bin/ash /data/bin/busybox 2>/dev/null || true
mkdir -p /data/harmony/bin /data/harmony/config /data/harmony/plugins /tmp/plugins 2>/dev/null || true
if [ "$(readlink /cache/bin/busybox 2>/dev/null)" = /bin/busybox ]; then
  # Linux 6.18 system: its root file system has every applet in /bin, /sbin, /usr/bin and
  # /usr/sbin. The applet links an earlier install made in /cache/bin go; /cache/bin/busybox stays.
  for _l in /cache/bin/*; do
    [ -L "$_l" ] || continue
    case "${_l##*/}" in busybox) continue ;; esac
    case "$(readlink "$_l")" in /bin/busybox|/cache/bin/busybox|busybox) rm -f "$_l" ;; esac
  done
  link_if_changed /cache/bin/busybox /data/harmony/bin/busybox 2>/dev/null || true
elif [ -x /cache/bin/busybox ]; then
  /cache/bin/busybox --install -s /cache/bin 2>/dev/null || true
  link_if_changed /cache/bin/busybox /data/harmony/bin/busybox 2>/dev/null || true
fi
rm -f /data/harmony/bin/hub_sync /data/harmony/bin/sync /cache/bin/sync /data/harmony/bin/mknod /data/harmony/bin/register_ehci /data/harmony/bin/eth_fix 2>/dev/null || true
echo 0 > /proc/sys/vm/page-cluster 2>/dev/null || true
echo 150 > /proc/sys/vm/vfs_cache_pressure 2>/dev/null || true
echo 32768 > /proc/sys/net/core/rmem_default 2>/dev/null || true
echo 32768 > /proc/sys/net/core/wmem_default 2>/dev/null || true
echo "4096 32768 131072" > /proc/sys/net/ipv4/tcp_rmem 2>/dev/null || true
echo "4096 16384 131072" > /proc/sys/net/ipv4/tcp_wmem 2>/dev/null || true
# Local datagram sockets (hub_btstack's replies to hub_daemon, hub_rf's key channel) hold 11 unread
# lines by default: a burst lost the rest. 64 (about 43 short lines with the 32 KB buffers above).
# Set before the daemons start: a socket takes the value it finds when it is made.
echo 64 > /proc/sys/net/unix/max_dgram_qlen 2>/dev/null || true

[ -f /data/harmony/bin/safe_reboot.sh ] && chmod +x /data/harmony/bin/safe_reboot.sh 2>/dev/null || true
[ -f /data/harmony/safe_reboot.sh ] && link_if_changed /data/harmony/safe_reboot.sh /data/harmony/bin/safe_reboot.sh 2>/dev/null || true
# the web UI's factory reset runs /data/harmony/bin/factory_reset.sh; the installers put it here
[ -f /data/harmony/factory_reset.sh ] && link_if_changed /data/harmony/factory_reset.sh /data/harmony/bin/factory_reset.sh 2>/dev/null || true

mkdir -p /etc/profile.d 2>/dev/null || true
write_if_changed /etc/profile.d/00-harmony.sh 644 <<'EOF'
export PATH=/data/harmony/bin:/cache/bin:$PATH
EOF

for prof in /root/.profile /home/root/.profile; do
  mkdir -p "$(dirname "$prof")" 2>/dev/null || true
  write_if_changed "$prof" 644 <<'EOF'
BB_PATH=""
if [ -x /cache/bin/busybox ]; then
    BB_PATH=/cache/bin/busybox
elif [ -x /cache/busybox ]; then
    BB_PATH=/cache/busybox
fi
if [ -t 0 ] && [ -n "$BB_PATH" ] && [ -z "$BB_EXTENDED" ]; then
    export BB_EXTENDED=1
    export PATH=/data/harmony/bin:/cache/bin:$PATH
    exec "$BB_PATH" sh -l
fi
export PATH=/data/harmony/bin:/cache/bin:$PATH
EOF
done

# SSH: /usr/sbin/dropbear is a copy of /data/harmony/hub_sshd (key logins only), as rcS.local sets
# it at boot, written only when it differs. A server that already runs keeps its options until it
# is started again (the next boot).
_sshd_bin=""
if [ -s /data/harmony/hub_sshd ] && grep -q '^# harmony-ng hub_sshd$' /data/harmony/hub_sshd 2>/dev/null; then
  _sshd_bin=$(sh /data/harmony/hub_sshd --binary 2>/dev/null)
fi
if [ -n "$_sshd_bin" ] && [ -x "$_sshd_bin" ]; then
  _sshd_cur=""
  [ -f /usr/sbin/dropbear ] && [ ! -L /usr/sbin/dropbear ] && _sshd_cur=$(cat /usr/sbin/dropbear 2>/dev/null)
  if [ "$_sshd_cur" != "$(cat /data/harmony/hub_sshd)" ]; then
    cp /data/harmony/hub_sshd /usr/sbin/dropbear.new 2>/dev/null && chmod 755 /usr/sbin/dropbear.new &&
      mv -f /usr/sbin/dropbear.new /usr/sbin/dropbear
  fi
  if ! ps | grep '[d]ropbear' >/dev/null 2>&1; then
    # not with this script's ignored SIGHUP: SSH sessions would inherit it. The wrapper directly
    # when /usr/sbin/dropbear could not be written
    if [ -x /usr/sbin/dropbear ] && [ -s /usr/sbin/dropbear ]; then
      (trap - HUP; /usr/sbin/dropbear -p 0.0.0.0:22)
    else
      (trap - HUP; sh /data/harmony/hub_sshd -p 0.0.0.0:22)
    fi
  fi
fi

# 4b. Platform check: the programs in /data/harmony (/data/harmony/platform, written by the
# update, the deploy and the crossing's first boot) must be built for the running root file
# system's C library (/rom/etc/harmony/platform, in the squashfs). "v4-time64" (uClibc-ng 1.0.59,
# 64-bit time_t) and "v4" (1.0.24) are an ABI break both ways: a program of one on the other's
# libc.so.0 reads garbage times and oversized structs. None: v4 (from before the markers). On a
# mismatch no daemon starts; the network (network_manager.sh falls back to the root file system's
# hub_util) and SSH (the root file system's server) stay, for a deploy or an update.
PLATFORM_MISMATCH=""
_pf_rom=$(tr -d '\r\n ' 2>/dev/null < /rom/etc/harmony/platform)
_pf_data=$(tr -d '\r\n ' 2>/dev/null < /data/harmony/platform)
[ "${_pf_rom:-v4}" = "${_pf_data:-v4}" ] || PLATFORM_MISMATCH="${_pf_data:-v4} on ${_pf_rom:-v4}"
if [ -n "$PLATFORM_MISMATCH" ]; then
  echo "$(date) The programs in /data/harmony are for platform ${_pf_data:-v4} but the root file system is ${_pf_rom:-v4}: no Hub service is started. Deploy the matching release (build/deploy_hub.py) or run the update again." >> "$LOG"
  echo "init.sh: Hub programs for ${_pf_data:-v4} on a ${_pf_rom:-v4} root file system: no Hub service started" > /dev/kmsg 2>/dev/null || true
fi

# 5. Network Time Sync (SNTP)
_sntp_bin=""
[ -z "$PLATFORM_MISMATCH$SWITCH_UNFINISHED" ] && [ -x /data/harmony/bin/hub_sntp ] && _sntp_bin=/data/harmony/bin/hub_sntp
if [ -n "$_sntp_bin" ]; then
  (
    # no attempt before the network has a default route (each one would log a failure)
    _w=0
    while [ "$_w" -lt 120 ] && ! awk '$2 == "00000000" { f = 1 } END { exit !f }' /proc/net/route 2>/dev/null; do
      sleep 2
      _w=$((_w + 2))
    done
    _ok=0
    for i in 1 2 3 4 5 6 7 8 9 10; do
      if "$_sntp_bin" pool.ntp.org --set >> "$LOG" 2>/dev/null; then
        _ok=1
        break
      fi
      sleep 3
    done
    [ "$_ok" = 1 ] || echo "$(date) SNTP sync failed after 10 tries (no time server answered)" >> "$LOG"
  ) &
fi

# 5.1 Wi-Fi setup over USB. The stock /usr/bin/usbhid (started by the stock boot script) shows
# the Hub to a computer as its USB HID device and relays the reports to a program on
# 127.0.0.1:16716, which was the stock hal (not run by harmony-ng). hub_usbwifi (hub_util) listens
# there and answers the Wi-Fi requests only (set and read /sys/wifi/connect). Started before the
# network manager: it keeps the USB port a USB device while a computer is using it at boot.
link_if_changed /data/harmony/bin/hub_util /data/harmony/bin/hub_usbwifi 2>/dev/null || true
# USB_WIFI_SETUP=0 in ethernet.conf (POST /api/ethernet-save usb_wifi_setup) turns it off
if tr -d ' \t"\r' < /data/harmony/ethernet.conf 2>/dev/null | grep -q '^USB_WIFI_SETUP=0$'; then
  echo "$(date) USB Wi-Fi setup is turned off in the settings; hub_usbwifi not started" >> "$LOG"
fi

# 5.2 Network Manager (USB Gadget 15s check, Ethernet startup & Wi-Fi fallback)
_net_mgr=""
[ -x /data/harmony/network_manager.sh ] && _net_mgr=/data/harmony/network_manager.sh
[ -z "$_net_mgr" ] && [ -x /data/harmony/bin/network_manager.sh ] && _net_mgr=/data/harmony/bin/network_manager.sh
# Once per boot. "init.sh stop" leaves the network as it is (Wi-Fi, DHCP, the monitor), so a later
# start (init.sh restart, which every deploy and update runs) leaves Wi-Fi, DHCP and the USB port
# alone and only starts the network monitor again, from the network_monitor.sh installed now (the
# running one keeps the old functions in memory). The boot sequence run again on a Hub already on
# the network switched the USB port to host mode a second time (start_usb_eth.sh) and waited for
# a USB computer while Wi-Fi was up. The marker holds the PID of the boot: while that boot still
# runs, a start leaves it alone (it starts the monitor at its end).
NET_BOOTED=/tmp/harmony_network_booted
if [ -n "$_net_mgr" ]; then
  if [ ! -f "$NET_BOOTED" ]; then
    : > "$NET_BOOTED" 2>/dev/null || true
    "$_net_mgr" boot >> "$LOG" 2>&1 &
    echo "$!" > "$NET_BOOTED" 2>/dev/null || true
  else
    _boot=$(cat "$NET_BOOTED" 2>/dev/null)
    if [ -n "$_boot" ] && [ -d "/proc/$_boot" ] && grep -q network_manager "/proc/$_boot/cmdline" 2>/dev/null; then
      echo "$(date) network boot still running (PID $_boot): it starts the network monitor at its end" >> "$LOG"
    else
      echo "$(date) network already set up this boot, starting its monitor again" >> "$LOG"
      "$_net_mgr" start_monitor >> "$LOG" 2>&1
    fi
  fi
fi

# No Hub service starts in either case below: the light flashes red slowly (hub_led.h
# HUB_LED_FAILED, docs/HUB_LED.md) instead of the green of a Hub that is starting
[ -n "$PLATFORM_MISMATCH$SWITCH_UNFINISHED" ] && echo 3 > /sys/class/input/input0/led 2>/dev/null
# Programs of another platform (4b): none of them is started
[ -n "$PLATFORM_MISMATCH" ] && exit 0
# Nor new and old ones together
[ -n "$SWITCH_UNFINISHED" ] && exit 0

# 6. Unified Hub Daemon and Services Supervisor (hub_usbwifi, hub_daemon, hub_btstack, hub_rf, cap_log)
# Consolidates all daemons into 1 supervisor loop saving ~1.2 MB RAM compared to 5 subshells.
# Log cap: logs live in tmpfs (RAM). At the default levels (0, 1) a log over 64 KB is cut and its
# last 16 KB kept in <log>.1; at Developer and Debug (hub_log.h), which print a line per key, 256 KB
# and 64 KB.
cap_log() {
  [ -f "$1" ] || return 0
  _max=65536; _keep=16
  if [ -f /data/harmony/debug_logging.conf ]; then _max=262144; _keep=64; fi
  case "$(cat /data/harmony/config/log_level 2>/dev/null)" in 2|3) _max=262144; _keep=64 ;; esac
  _sz=$(wc -c < "$1" 2>/dev/null)
  [ -n "$_sz" ] || _sz=0
  if [ "$_sz" -gt "$_max" ] 2>/dev/null; then
    # keep the last _keep KB in <log>.1, then truncate in place. Without dd (only the extended
    # BusyBox has it) no tail is kept: a copy of the whole log doubled the RAM it took. The
    # stock ash has no "command" builtin, so dd is simply tried.
    dd if="$1" of="$1.1" bs=1024 skip=$(( _sz / 1024 - _keep )) 2>/dev/null || rm -f "$1.1"
    : > "$1"
    echo "$(date) log capped: was ${_sz} bytes, last ${_keep} KB in $1.1" >> "$1"
  fi
}

(
  _started_usbwifi=0; _delay_usbwifi=0; _backoff_usbwifi=5; _pid_usbwifi=""
  _started_daemon=0;  _delay_daemon=0;  _backoff_daemon=5;  _pid_daemon=""
  _started_btstack=0; _delay_btstack=0; _backoff_btstack=5; _pid_btstack=""
  _started_rf=0;      _delay_rf=0;      _backoff_rf=5;      _pid_rf=""
  _cap_tick=0
  _lock_wait=0

  while true; do
    [ -f /tmp/harmony_stop ] && exit 0
    _now=$(cut -d. -f1 /proc/uptime 2>/dev/null || date +%s 2>/dev/null || echo 0)

    # 6.1 hub_usbwifi
    # Only useful when USB gadget mode is enabled AND connected to a PC.
    # Never run in host mode, never run when port mode is 'host' or 'none',
    # and never run when USB_WIFI_SETUP=0 in ethernet.conf.
    _usbwifi_bin=""
    [ -x /data/harmony/bin/hub_usbwifi ] && _usbwifi_bin=/data/harmony/bin/hub_usbwifi
    [ -z "$_usbwifi_bin" ] && [ -x /data/harmony/bin/hub_util ] && _usbwifi_bin=/data/harmony/bin/hub_util
    _usb_mode=$(cat /tmp/harmony_usb_port_mode 2>/dev/null)
    _usb_role=$(cat /sys/bus/platform/devices/1b000000.usb/ci_hdrc.0/role 2>/dev/null)
    if [ "$_usb_mode" = "host" ] || [ "$_usb_mode" = "none" ] || [ "$_usb_role" = "host" ] || \
       { [ -f /data/harmony/ethernet.conf ] && tr -d ' \t"\r' < /data/harmony/ethernet.conf 2>/dev/null | grep -q '^USB_WIFI_SETUP=0$'; }; then
      if { [ -n "$_pid_usbwifi" ] && [ -n "$_usbwifi_bin" ] && [ "/proc/$_pid_usbwifi/exe" -ef "$_usbwifi_bin" ]; } || pidof hub_usbwifi >/dev/null 2>&1; then
        echo "$(date) USB port not in device mode (mode=${_usb_mode:-unset}, role=${_usb_role:-unset}), stopping hub_usbwifi..." >> "$LOG"
        killall -9 hub_usbwifi 2>/dev/null || true
        [ -n "$_pid_usbwifi" ] && kill -9 "$_pid_usbwifi" 2>/dev/null || true
      fi
      _started_usbwifi=0
      _delay_usbwifi=0
      _pid_usbwifi=""
    elif [ -n "$_usbwifi_bin" ]; then
      _allow_usbwifi=0
      if [ "$_usb_mode" = "device" ]; then
        _allow_usbwifi=1
      elif [ -z "$_usb_mode" ] && [ "$_usb_role" != "host" ] && grep -q '^ath_udc ' /proc/modules 2>/dev/null; then
        _allow_usbwifi=1
      fi

      if [ "$_allow_usbwifi" = "1" ]; then
        if { [ -n "$_pid_usbwifi" ] && [ "/proc/$_pid_usbwifi/exe" -ef "$_usbwifi_bin" ]; } || pidof hub_usbwifi >/dev/null 2>&1; then
          if [ "$_started_usbwifi" -gt 0 ]; then
            _ran=$(( _now - _started_usbwifi ))
            [ "$_ran" -ge 60 ] 2>/dev/null && _backoff_usbwifi=5
          else
            _started_usbwifi=$_now
          fi
          _delay_usbwifi=0
        else
          if [ "$_started_usbwifi" -gt 0 ]; then
            _ran=$(( _now - _started_usbwifi ))
            [ "$_ran" -ge 60 ] 2>/dev/null && _backoff_usbwifi=5
            _delay_usbwifi=$(( _now + _backoff_usbwifi ))
            echo "$(date) hub_usbwifi exited, retry in ${_backoff_usbwifi}s" >> "$LOG"
            [ "$_backoff_usbwifi" -lt 60 ] && _backoff_usbwifi=$(( _backoff_usbwifi + _backoff_usbwifi ))
            _started_usbwifi=0
            _pid_usbwifi=""
          fi
          if [ "$_now" -ge "$_delay_usbwifi" ]; then
            if [ -f /tmp/harmony_usbwifi.started ] && [ -x /usr/bin/usbhid ] && \
               grep -q '^ath_udc ' /proc/modules 2>/dev/null; then
              killall -9 usbhid 2>/dev/null || true
              _i=0
              while [ "$_i" -lt 5 ] && pidof usbhid >/dev/null 2>&1; do
                sleep 1
                _i=$(( _i + 1 ))
              done
              umount /dev/gadget 2>/dev/null || true
              (trap - HUP; /usr/bin/usbhid -s >/dev/null 2>&1 &)
            fi
            touch /tmp/harmony_usbwifi.started
            echo "$(date) Starting hub_usbwifi..." >> "$LOG"
            _started_usbwifi=$_now
            _delay_usbwifi=0
            if [ -x /data/harmony/bin/hub_usbwifi ]; then
              /data/harmony/bin/hub_usbwifi >> "$LOG" 2>&1 &
              _pid_usbwifi=$!
            else
              /data/harmony/bin/hub_util usbwifi >> "$LOG" 2>&1 &
              _pid_usbwifi=$!
            fi
          fi
        fi
      fi
    fi

    # 6.2 hub_daemon (WebUI & API on 8089)
    _daemon=""
    [ -x /data/harmony/bin/hub_daemon ] && _daemon=/data/harmony/bin/hub_daemon
    if [ -n "$_daemon" ]; then
      if { [ -n "$_pid_daemon" ] && [ "/proc/$_pid_daemon/exe" -ef "$_daemon" ]; } || pidof hub_daemon >/dev/null 2>&1; then
        if [ "$_started_daemon" -gt 0 ]; then
          _ran=$(( _now - _started_daemon ))
          [ "$_ran" -ge 60 ] 2>/dev/null && _backoff_daemon=5
        else
          _started_daemon=$_now
        fi
        _delay_daemon=0
      else
        if [ "$_started_daemon" -gt 0 ]; then
          _ran=$(( _now - _started_daemon ))
          [ "$_ran" -ge 60 ] 2>/dev/null && _backoff_daemon=5
          _delay_daemon=$(( _now + _backoff_daemon ))
          echo "$(date) hub_daemon exited, retry in ${_backoff_daemon}s" >> "$LOG"
          [ "$_backoff_daemon" -lt 60 ] && _backoff_daemon=$(( _backoff_daemon + _backoff_daemon ))
          _started_daemon=0
          _pid_daemon=""
        fi
        if [ "$_now" -ge "$_delay_daemon" ]; then
          echo "$(date) Starting hub_daemon..." >> "$LOG"
          _started_daemon=$_now
          _delay_daemon=0
          "$_daemon" 8089 >> "$LOG" 2>&1 &
          _pid_daemon=$!
        fi
      fi
    fi

    # 6.3 BTstack Bluetooth Engine
    # One hub_btstack per Bluetooth adapter (bt_adapters.json, docs/API.md 6.10): "default" in 6.3
    # as always (the CSR chip on the UART), each other id ($_bt_named, from hub_btstack
    # --list-instances) by bt_named_tick with its state in _pid_bt_<id>, _started_bt_<id>, ...
    # With no other id everything below is as with one adapter.
    # state set once; the functions are (re)defined each pass, which costs nothing
    [ -n "${_bt_init:-}" ] || { _bt_sig=""; _bt_listed=0; _bt_named=""; _bt_init=1; }
    # hciN of the Hub's own radio, the one on the UART: a USB adapter plugged in at boot comes
    # before hciattach and may be hci0. "hci99", a number no Hub has, when none is on a serial port
    # (not attached): hciconfig reads the digits after "hci", and a name without any is hci0 to it.
    # hci0 with one adapter, and when nothing says (no class folder, no device links, no readlink)
    bt_uart_hci() {
      [ -n "$_bt_named" ] && [ -d /sys/class/bluetooth ] || { echo hci0; return; }
      _u=""; _any=0; _links=0
      for _h in /sys/class/bluetooth/hci*; do
        [ -e "$_h" ] || continue
        _any=1
        _hd=$(readlink -f "$_h/device" 2>/dev/null)
        [ -n "$_hd" ] && [ -e "$_h/device" ] || continue
        _links=1
        case "$_hd" in *serial*|*/tty/*) _u=${_h##*/}; break ;; esac
      done
      if [ -n "$_u" ]; then echo "$_u"
      elif [ "$_any" = 1 ] && [ "$_links" = 0 ]; then echo hci0
      else echo hci99; fi
    }
    _bt_uh=$(bt_uart_hci)
    # the default instance runs (with other instances pidof cannot tell which one it is)
    bt_default_alive() {
      [ -z "$_bt_named" ] && { pidof hub_btstack >/dev/null 2>&1; return; }
      _bp=$(cat /tmp/hub_btstack.pid 2>/dev/null)
      [ -n "$_bp" ] && grep -q hub_btstack "/proc/$_bp/cmdline" 2>/dev/null
    }
    bt_kill_default() {
      if [ -z "$_bt_named" ]; then killall -9 hub_btstack 2>/dev/null; return 0; fi
      _bp=$(cat /tmp/hub_btstack.pid 2>/dev/null)
      [ -n "$_bp" ] && grep -q hub_btstack "/proc/$_bp/cmdline" 2>/dev/null && kill -9 "$_bp" 2>/dev/null
      [ -n "$_pid_btstack" ] && kill -9 "$_pid_btstack" 2>/dev/null
      return 0
    }
    # one supervisor pass for instance $1: started when not running, with the same backoff as 6.3.
    # A USB adapter that is not plugged in makes it exit at once (code 3): retried at the backoff,
    # and logged once, or a dongle left out would push the boot out of the log.
    bt_named_tick() {
      _bi=$1
      eval "_np=\${_pid_bt_$_bi:-}; _ns=\${_started_bt_$_bi:-0}; _nd=\${_delay_bt_$_bi:-0}; _nb=\${_backoff_bt_$_bi:-5}; _nm=\${_miss_bt_$_bi:-0}"
      _alive=0
      if [ -n "$_np" ] && [ "/proc/$_np/exe" -ef "$_bt_bin" ]; then
        _alive=1
      else
        _bp=$(cat "/tmp/hub_btstack-$_bi.pid" 2>/dev/null)
        [ -n "$_bp" ] && grep -q hub_btstack "/proc/$_bp/cmdline" 2>/dev/null && _alive=1
      fi
      if [ "$_alive" = 1 ]; then
        if [ "$_ns" -gt 0 ]; then
          [ $(( _now - _ns )) -ge 60 ] 2>/dev/null && { _nb=5; _nm=0; }
        else
          _ns=$_now
        fi
        _nd=0
      else
        if [ "$_ns" -gt 0 ]; then
          [ $(( _now - _ns )) -ge 60 ] 2>/dev/null && _nb=5
          _nd=$(( _now + _nb ))
          # its exit code, only once it is surely gone: wait must never hold the supervisor
          _nx=0
          if [ -n "$_np" ] && { [ ! -d "/proc/$_np" ] || grep -q '^State:.*Z' "/proc/$_np/status" 2>/dev/null; }; then
            wait "$_np" 2>/dev/null
            _nx=$?
          fi
          if [ "$_nx" != 3 ]; then
            _nm=0
            echo "$(date) BTstack ($_bi) exited, retry in ${_nb}s" >> "$LOG"
          elif [ "$_nm" = 0 ]; then
            _nm=1
            echo "$(date) BTstack ($_bi): its adapter is not plugged in, looking for it every 80 s at most (not logged again)" >> "$LOG"
          fi
          [ "$_nb" -lt 60 ] && _nb=$(( _nb + _nb ))
          _ns=0
          _np=""
        fi
        if [ "$_now" -ge "$_nd" ]; then
          _no=$LOG
          if [ "$_nm" = 1 ]; then _no=/dev/null; else echo "$(date) Starting BTstack backend ($_bi)..." >> "$LOG"; fi
          "$_bt_bin" --instance "$_bi" >> "$_no" 2>&1 &
          _np=$!
          _ns=$_now
          _nd=0
        fi
      fi
      eval "_pid_bt_$_bi=\$_np; _started_bt_$_bi=\$_ns; _delay_bt_$_bi=\$_nd; _backoff_bt_$_bi=\$_nb; _miss_bt_$_bi=\$_nm"
    }
    _bt_bin=""
    [ -x /data/harmony/bin/hub_btstack ] && _bt_bin=/data/harmony/bin/hub_btstack
    if [ -f /data/harmony/bt_disabled.conf ]; then
      if { [ -n "$_pid_btstack" ] && [ -n "$_bt_bin" ] && [ "/proc/$_pid_btstack/exe" -ef "$_bt_bin" ]; } || pidof hub_btstack >/dev/null 2>&1; then
        echo "$(date) BT disabled flag detected, stopping BTstack..." >> "$LOG"
        killall -9 hub_btstack 2>/dev/null || true
        [ -n "$_pid_btstack" ] && kill -9 "$_pid_btstack" 2>/dev/null || true
        hciconfig "$_bt_uh" down 2>/dev/null || true
      fi
      _started_btstack=0
      _delay_btstack=0
      _pid_btstack=""
      for _bi in $_bt_named; do eval "_pid_bt_$_bi=''; _started_bt_$_bi=0; _delay_bt_$_bi=0"; done
    else
      # bt_adapters.json read again when it changed: the instances it lists, and every running
      # hub_btstack restarted (each reads its roles once, at its start)
      _bt_sig_now=""
      [ -f /data/harmony/config/bt_adapters.json ] && _bt_sig_now=$(md5sum < /data/harmony/config/bt_adapters.json 2>/dev/null)
      if [ -n "$_bt_bin" ] && { [ "$_bt_listed" = 0 ] || [ "$_bt_sig_now" != "$_bt_sig" ]; }; then
        # without the file there is only the default instance: hub_btstack not run to say so
        _bt_all=default
        [ -n "$_bt_sig_now" ] && _bt_all=$("$_bt_bin" --list-instances 2>/dev/null)
        # an answer always has "default": without it the call failed, asked again at the next pass
        if echo "$_bt_all" | grep -qx default; then
          _bt_new=$(echo "$_bt_all" | grep -vx default | grep -v '[^a-z0-9]' | tr '\n' ' ')
          if [ "$_bt_listed" = 1 ]; then
            echo "$(date) bt_adapters.json changed (adapters: default $_bt_new), restarting hub_btstack" >> "$LOG"
            # -9 for one that does not stop: left running, it would count as the default instance
            killall hub_btstack 2>/dev/null && { sleep 1; killall -9 hub_btstack 2>/dev/null; }
          fi
          _bt_named=$_bt_new
          for _bi in $_bt_named; do eval "_pid_bt_$_bi=''; _started_bt_$_bi=0; _delay_bt_$_bi=0; _backoff_bt_$_bi=5; _miss_bt_$_bi=0"; done
          _bt_uh=$(bt_uart_hci)
          _bt_sig=$_bt_sig_now
          _bt_listed=1
        fi
      fi
      if [ -f /tmp/hub_btstack.lock ]; then
        _delay_btstack=0
        _backoff_btstack=5
        if ! bt_default_alive && { [ -z "$_pid_btstack" ] || [ ! -d "/proc/$_pid_btstack" ]; }; then
          _started_btstack=0
          _pid_btstack=""
        fi
        _lock_wait=$(( ${_lock_wait:-0} + 5 ))
        if [ "$_lock_wait" -ge 120 ]; then
          echo "$(date) /tmp/hub_btstack.lock older than 120 s, removing it" >> "$LOG"
          rm -f /tmp/hub_btstack.lock
          _lock_wait=0
        fi
      else
        _lock_wait=0
      fi

      if [ -n "$_bt_bin" ] && [ ! -f /tmp/hub_btstack.lock ]; then
        if { [ -n "$_pid_btstack" ] && [ "/proc/$_pid_btstack/exe" -ef "$_bt_bin" ]; } || bt_default_alive; then
          if [ "$_started_btstack" -gt 0 ]; then
            _ran=$(( _now - _started_btstack ))
            [ "$_ran" -ge 60 ] 2>/dev/null && _backoff_btstack=5
          else
            _started_btstack=$_now
          fi
          _delay_btstack=0
        else
          if [ "$_started_btstack" -gt 0 ]; then
            _ran=$(( _now - _started_btstack ))
            [ "$_ran" -ge 60 ] 2>/dev/null && _backoff_btstack=5
            _delay_btstack=$(( _now + _backoff_btstack ))
            echo "$(date) BTstack exited, retry in ${_backoff_btstack}s" >> "$LOG"
            [ "$_backoff_btstack" -lt 60 ] && _backoff_btstack=$(( _backoff_btstack + _backoff_btstack ))
            _started_btstack=0
            _pid_btstack=""
          fi
          if [ "$_now" -ge "$_delay_btstack" ]; then
            _up=$(cut -d. -f1 /proc/uptime 2>/dev/null)
            if [ "${_up:-0}" -ge 60 ] 2>/dev/null && ! pidof bccmd >/dev/null 2>&1 && \
               { ! pidof hciattach >/dev/null 2>&1 || ! hciconfig "$_bt_uh" >/dev/null 2>&1; }; then
              echo "$(date) Bluetooth radio not attached (hciattach/$_bt_uh missing), re-attaching..." >> "$LOG"
              bt_kill_default
              killall -9 hciattach 2>/dev/null || true
              sleep 1

              _bcsp="-t bcsp -b 115200"
              if [ ! -f /tmp/pskeys.psr ]; then
                _mfg=/dev/$(grep mfg /proc/mtd 2>/dev/null | cut -d: -f1)
                _hw_ver=$(sed -n '/hw_ver/{N N N N s/^[^0-9]*\([0-9][0-9]\)/\1/p}' "$_mfg" 2>/dev/null)
                _bcsp="-t bcsp"
                _bname=$(bccmd $_bcsp buildname 2>/dev/null) || {
                  _bcsp="-t bcsp -b 115200"
                  _bname=$(bccmd $_bcsp buildname 2>/dev/null)
                }
                case "$_bname" in
                  *A06*) _pskeys=csr8811-a06.psr ;;
                  *A08*) case "$_hw_ver" in
                    00.40) _pskeys=csr8811-a08-pb1.psr ;;
                    *)     _pskeys=csr8811-a08.psr ;;
                  esac ;;
                  *) _pskeys="" ;;
                esac
                if [ -n "$_pskeys" ]; then
                  if [ -f "/lib/firmware/$_pskeys" ]; then
                    cat "/lib/firmware/$_pskeys" > /tmp/pskeys.psr.new
                  else
                    # The stock file is gone (a factory reset by the kernel of v4.0.0 erased it, #602):
                    # its board settings alone (26 MHz clock, BCSP, 115200 baud, sleep, clock request,
                    # TX power, crystal trim) are enough to attach; CSR's ROM patches are missing
                    echo "$(date) Bluetooth: /lib/firmware/$_pskeys (stock firmware) is missing, starting with the basic settings, without the chip's patches (docs/FIRST_INSTALL_HUB.md)" >> "$LOG"
                    case "$_pskeys" in
                      *-a08.psr)     _keys="0x0021=0x0004 0x0017=0x0004 0x01f6=0x0019" ;;
                      *-a08-pb1.psr) _keys="0x0021=0x0014 0x01f6=0x0035" ;;
                      *)             _keys="0x0021=0x0014" ;;
                    esac
                    echo "&0x01ea = 0x0001 0xc200" > /tmp/pskeys.psr.new
                    for _k in 0x01fe=0x6590 0x01f9=0x0001 0x2578=0x0008 0x0246=0x0000 $_keys; do
                      echo "&${_k%=*} = ${_k#*=}" >> /tmp/pskeys.psr.new
                    done
                  fi
                  for _i in 1 2 3 4 5; do
                    [ -f /sys/class/net/ath0/address ] && break
                    sleep 1
                  done
                  cat /sys/class/net/ath0/address 2>/dev/null | sed 's/\([0-9a-f][0-9a-f]\):\([0-9a-f][0-9a-f]\):\([0-9a-f][0-9a-f]\):\([0-9a-f][0-9a-f]\):\([0-9a-f][0-9a-f]\):\([0-9a-f][0-9a-f]\).*/\&0x0001 = 0x\4 0x\5\6 0x\3 0x\1\2/' >> /tmp/pskeys.psr.new
                  mv /tmp/pskeys.psr.new /tmp/pskeys.psr
                elif [ -n "$_bname" ]; then
                  echo "$(date) Bluetooth cannot start: no key file is known for this chip ($_bname)" >> "$LOG"
                else
                  echo "$(date) The Bluetooth chip does not answer (bccmd buildname)" >> "$LOG"
                fi
              fi
              if [ -f /tmp/pskeys.psr ] && [ ! -f /tmp/hub_btstack.lock ]; then
                bccmd $_bcsp psload -r /tmp/pskeys.psr 2>/dev/null || \
                  { [ "$_bcsp" != "-t bcsp" ] && bccmd -t bcsp psload -r /tmp/pskeys.psr 2>/dev/null; } || true
                sleep 1
              fi

              [ -f /tmp/hub_btstack.lock ] || hciconfig "$_bt_uh" >/dev/null 2>&1 || hciattach ttyS0 bcsp 2>/dev/null || true
              _bt_uh=$(bt_uart_hci) # hciattach just made it
              sleep 1
            fi

            if [ ! -f /tmp/hub_btstack.lock ]; then
              if ! hciconfig "$_bt_uh" 2>/dev/null | grep -q 'UP'; then
                hciconfig "$_bt_uh" up 2>/dev/null || true
                hciconfig "$_bt_uh" sspmode 1 2>/dev/null || true
                sleep 1
              fi

              if hciconfig "$_bt_uh" >/dev/null 2>&1; then
                echo "$(date) Starting BTstack backend..." >> "$LOG"
                _started_btstack=$_now
                _delay_btstack=0
                "$_bt_bin" >> "$LOG" 2>&1 &
                _pid_btstack=$!
              else
                # Early in boot, hci0 may take up to 60s; keep retry delay at 5s without inflating crash backoff
                if [ "${_up:-0}" -lt 60 ] 2>/dev/null; then
                  _delay_btstack=$(( _now + 5 ))
                  _backoff_btstack=5
                else
                  _delay_btstack=$(( _now + _backoff_btstack ))
                  echo "$(date) Bluetooth radio did not attach, retry in ${_backoff_btstack}s" >> "$LOG"
                  [ "$_backoff_btstack" -lt 60 ] && _backoff_btstack=$(( _backoff_btstack + _backoff_btstack ))
                fi
              fi
            fi
          fi
        fi
      fi
      # the other adapters' instances (not while the lock holds hub_btstack back)
      if [ -n "$_bt_bin" ] && [ -n "$_bt_named" ] && [ ! -f /tmp/hub_btstack.lock ]; then
        for _bi in $_bt_named; do bt_named_tick "$_bi"; done
      fi
    fi

    # 6.4 CC2544 RF Daemon
    _rf_bin=""
    [ -x /data/harmony/bin/hub_rf ] && _rf_bin=/data/harmony/bin/hub_rf
    if [ -f /data/harmony/rf_disabled.conf ]; then
      if { [ -n "$_pid_rf" ] && [ -n "$_rf_bin" ] && [ "/proc/$_pid_rf/exe" -ef "$_rf_bin" ]; } || pidof hub_rf >/dev/null 2>&1; then
        echo "$(date) RF disabled flag detected, stopping RF..." >> "$LOG"
        killall -9 hub_rf 2>/dev/null || true
        [ -n "$_pid_rf" ] && kill -9 "$_pid_rf" 2>/dev/null || true
      fi
      _started_rf=0
      _delay_rf=0
      _pid_rf=""
    else
      if [ -n "$_rf_bin" ]; then
        if { [ -n "$_pid_rf" ] && [ "/proc/$_pid_rf/exe" -ef "$_rf_bin" ]; } || pidof hub_rf >/dev/null 2>&1; then
          if [ "$_started_rf" -gt 0 ]; then
            _ran=$(( _now - _started_rf ))
            [ "$_ran" -ge 60 ] 2>/dev/null && _backoff_rf=5
          else
            _started_rf=$_now
          fi
          _delay_rf=0
        else
          if [ "$_started_rf" -gt 0 ]; then
            _ran=$(( _now - _started_rf ))
            [ "$_ran" -ge 60 ] 2>/dev/null && _backoff_rf=5
            _delay_rf=$(( _now + _backoff_rf ))
            echo "$(date) hub_rf exited, retry in ${_backoff_rf}s" >> "$LOG"
            [ "$_backoff_rf" -lt 60 ] && _backoff_rf=$(( _backoff_rf + _backoff_rf ))
            _started_rf=0
            _pid_rf=""
          fi
          if [ "$_now" -ge "$_delay_rf" ]; then
            echo "$(date) Starting hub_rf daemon..." >> "$LOG"
            rm -f /tmp/icon_push.* 2>/dev/null
            _started_rf=$_now
            _delay_rf=0
            "$_rf_bin" >> "$LOG" 2>&1 &
            _pid_rf=$!
          fi
        fi
      fi
    fi

    # 6.5 Periodic Log Capping (every 20s)
    _cap_tick=$(( (_cap_tick + 5) % 20 ))
    if [ "$_cap_tick" -eq 0 ]; then
      for _log in "$LOG" /tmp/harmony-network.log; do
        cap_log "$_log"
      done
    fi

    sleep 5
  done
) &
echo "$!" > /tmp/harmony_supervisors.pid

# hub_fetch or libbearssl.so.0 missing (an update from v2.5.3 or older does not install them):
# fetch the ones of this release once the network is up. Up to 6 tries, 10 minutes apart.
if { [ ! -x /data/harmony/bin/hub_fetch ] || [ ! -s /data/harmony/lib/libbearssl.so.0 ]; } && \
   [ -x /data/harmony/update.sh ]; then
  (
    # 6 tries 10 minutes apart, then one an hour (the network may come back much later). The log
    # (RAM) keeps the first 6 tries, then only the latest one.
    _try=0
    sleep 120
    while :; do
      [ -f /tmp/harmony_stop ] && exit 0
      [ $_try -ge 6 ] && : > /tmp/update_repair.log
      /bin/sh /data/harmony/update.sh repair-tls >> /tmp/update_repair.log 2>&1 && exit 0
      _try=$((_try + 1))
      if [ $_try -lt 6 ]; then sleep 600; else sleep 3600; fi
    done
  ) &
  echo "$!" >> /tmp/harmony_supervisors.pid
fi

echo "$(date) harmony init done" >> "$LOG"