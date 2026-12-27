#!/bin/sh
# Harmony Network Manager - Ethernet / USB Host & Wi-Fi supervisor
# Handles 15s USB gadget safety boot, Ethernet initialization, and Wi-Fi fallback.

PATH=/cache/bin:/data/harmony/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
CONF=/data/harmony/ethernet.conf
# A new fixed address is tried before it is kept ("Trial of a fixed address" below)
CONF_PREV="$CONF.prev"
CONF_TRIAL="$CONF.trial"
TRIAL_FILE=/tmp/harmony_eth_trial
TRIAL_CONTACT=/tmp/harmony_eth_contact
TRIAL_SECONDS=120
# /etc/wpa_supplicant.conf is the file every writer updates (web UI, backup restore)
# and the one rcS.local starts wpa_supplicant with; the ath0 copy is only a fallback
WPA_CONF=/etc/wpa_supplicant.conf
[ -f "$WPA_CONF" ] || WPA_CONF=/etc/wpa_supplicant.ath0.conf

LOG=/tmp/harmony-network.log
STATE_FILE=/tmp/harmony_active_net_state

set_state() {
  echo "$1" > "$STATE_FILE"
}

get_state() {
  if [ -f "$STATE_FILE" ]; then
    cat "$STATE_FILE" 2>/dev/null
  fi
}

log() {
  echo "$(date '+%Y-%m-%d %H:%M:%S') [NET] $*" >> "$LOG"
}

get_hub_hostname() {
  local raw="" h=""
  if [ -f /etc/hostname ]; then
    h=$(sed -n '1{s/[[:space:]]//g;p;}' /etc/hostname 2>/dev/null)
  fi
  if [ -z "$h" ] && [ -f /data/harmony/config/settings.json ]; then
    raw=$(sed -n 's/.*"hub_name"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' /data/harmony/config/settings.json 2>/dev/null | sed -n 1p)
    if [ -n "$raw" ]; then
      if [ "$raw" = "Harmony Hub" ]; then
        h="HarmonyHub"
      else
        h=$(printf '%s' "$raw" | sed 's/[^A-Za-z0-9]/-/g; s/--*/-/g; s/^-//; s/-$//' | cut -c1-63 | sed 's/-$//')
      fi
    fi
  fi
  [ -z "$h" ] && h="HarmonyHub"
  printf '%s' "$h"
}

start_udhcpc_wifi() {
  local h
  h=$(get_hub_hostname)
  udhcpc -i ath0 -p /var/run/udhcpc.ath0.pid -b -t 5 -T 3 -A 15 -x "hostname:$h" >/dev/null 2>&1 &
}

start_udhcpc_eth() {
  local iface="$1" h
  h=$(get_hub_hostname)
  udhcpc -i "$iface" -p "/var/run/udhcpc.$iface.pid" -b -t 5 -T 3 -x "hostname:$h" >> "$LOG" 2>&1
}

# A new DHCP client clears the address of its interface before it asks for a lease: with the router
# off, the Hub would have no address on a Wi-Fi that still works. This one asks once and leaves
# the interface $1 as it is (-s /bin/true). It gives up by itself (-n) after 6 to 12 seconds; the
# timeout is for a server that refuses each address it offers (KILL: on TERM udhcpc returns 0).
dhcp_server_answers() {
  timeout -s KILL 15 udhcpc -i "$1" -n -q -t 3 -T 2 -s /bin/true >/dev/null 2>&1
}

# USB port mode. The Hub's one USB port is either a USB device (a computer can set the Wi-Fi
# over USB: stock usbhid + hub_usbwifi) or a USB host (Ethernet over USB, start_usb_eth.sh); a
# switch back to device mode needs a restart. The port stays a device for the boot when a
# computer set the Hub's USB device up: usbhid connected to hub_usbwifi a second time, which it
# does each time a computer configures the device (seen on hardware with a Windows PC), or a
# request from the computer reached hub_usbwifi (a host that set the device up on the first
# connection, or a tool already talking to the Hub). An
# interrupt count in /proc/udc (stock usbmgr.lua autoUSBSwap took any count as a computer) only
# makes the boot wait longer for that second connection, up to USB_PC_WAIT_IRQ seconds: a stray
# interrupt from an adapter or a charger never keeps the port a device. Without a count the
# boot waits USB_PC_WAIT seconds. USB_WIFI_SETUP=0 in ethernet.conf skips the wait altogether.
# The mode decided is written to USB_MODE_FILE (init.sh starts usbhid again only in device mode).
UDC_PROC=/proc/udc
PROC_DIR=/proc
USBWIFI_STATE=/tmp/harmony_usbwifi.state
USB_MODE_FILE=/tmp/harmony_usb_port_mode
USB_PC_WAIT=6
USB_PC_WAIT_IRQ=20

udc_interrupts() {
  sed -n 's/.*Total interrupt count = \([0-9][0-9]*\).*/\1/p' "$UDC_PROC" 2>/dev/null | sed -n 1p
}

usbwifi_connections() {
  sed -n 's/^connections=\([0-9][0-9]*\)$/\1/p' "$USBWIFI_STATE" 2>/dev/null | sed -n 1p
}

usbwifi_requests() {
  sed -n 's/^requests=\([0-9][0-9]*\)$/\1/p' "$USBWIFI_STATE" 2>/dev/null | sed -n 1p
}

# Linux 6.18: the ChipIdea controller's device side (build/kernel6/usb_gadget.sh); its state is
# "configured" once a computer set the device up
UDC_STATE=/sys/class/udc/ci_hdrc.0/state
USB_GADGET_SH=/usr/lib/kernel6/usb_gadget.sh
[ -f "$USB_GADGET_SH" ] || USB_GADGET_SH=/cache/kernel6/usb_gadget.sh

# Linux 6.18: a USB Wi-Fi adapter plugged in at boot is the Hub's Wi-Fi (build/kernel6/rc.sh
# writes its driver here): the port stays in host mode for the boot, never back to a USB device
WIFI_ADAPTER_FILE=/tmp/harmony_wifi_adapter
# Linux 6.18: a USB Bluetooth adapter (bt_adapters.json, rc.sh writes btusb here) keeps host mode too
BT_ADAPTER_FILE=/tmp/harmony_bt_adapter

usb_computer_attached() {
  [ -s "$WIFI_ADAPTER_FILE" ] && return 1
  [ -s "$BT_ADAPTER_FILE" ] && return 1
  if [ -e "$UDC_STATE" ]; then
    _wait=0
    while [ "$_wait" -lt "$USB_PC_WAIT_IRQ" ]; do
      case "$(cat "$UDC_STATE" 2>/dev/null)" in
        configured|addressed) return 0 ;;
      esac
      _req=$(usbwifi_requests)
      [ -n "$_req" ] && [ "$_req" -ge 1 ] 2>/dev/null && return 0
      # nothing on the cable after the short wait: no computer
      [ "$_wait" -ge "$USB_PC_WAIT" ] && [ "$(cat "$UDC_STATE" 2>/dev/null)" = "not attached" ] && return 1
      sleep 1
      _wait=$(expr "$_wait" + 1)
    done
    return 1
  fi
  # no device controller driver: the port is already a host (or not a USB device at all)
  [ -e "$UDC_PROC" ] || return 1
  _wait=0
  _limit=$USB_PC_WAIT
  while :; do
    _con=$(usbwifi_connections)
    [ -n "$_con" ] && [ "$_con" -ge 2 ] 2>/dev/null && return 0
    _req=$(usbwifi_requests)
    [ -n "$_req" ] && [ "$_req" -ge 1 ] 2>/dev/null && return 0
    _irq=$(udc_interrupts)
    if [ "$_limit" -lt "$USB_PC_WAIT_IRQ" ] && [ -n "$_irq" ] && [ "$_irq" -gt 0 ] 2>/dev/null; then
      _limit=$USB_PC_WAIT_IRQ
      log "USB device controller interrupts seen: waiting up to ${USB_PC_WAIT_IRQ}s for a computer to set the USB device up"
    fi
    [ "$_wait" -ge "$_limit" ] && return 1
    sleep 1
    _wait=$(expr "$_wait" + 1)
  done
}

set_usb_port_mode() {
  _mode="$1"
  [ -s "$WIFI_ADAPTER_FILE" ] && _mode=host
  [ -s "$BT_ADAPTER_FILE" ] && _mode=host
  [ "$(cat "$USB_MODE_FILE" 2>/dev/null)" = "none" ] && [ "$_mode" = "device" ] && return 0
  echo "$_mode" > "$USB_MODE_FILE" 2>/dev/null || true
  if [ "$_mode" = "host" ] || [ "$_mode" = "none" ]; then
    killall -9 hub_usbwifi 2>/dev/null || true
  fi
}

# Load configuration with safe defaults
ETH_ENABLED=1
ETH_FALLBACK_WIFI=1
ETH_MODE="dhcp"
ETH_IP=""
ETH_NETMASK=""
ETH_GATEWAY=""
ETH_DNS=""
USB_WIFI_SETUP=1

is_pro_2400() {
  [ -e /usr/bin/network_switch.sh ] && return 0
  [ -d /sys/class/net/ethsw ] && return 0
  _skin=$(cat /data/harmony/skin 2>/dev/null)
  if [ -z "$_skin" ]; then
    for _hu in /data/harmony/bin/hub_util /usr/lib/kernel6/bin/hub_util; do
      [ -x "$_hu" ] && _skin=$("$_hu" mfg skin 2>/dev/null) && [ -n "$_skin" ] && break
    done
  fi
  [ "$_skin" = "115" ]
}

effective_netmask() {
  if [ -n "$ETH_NETMASK" ]; then
    echo "$ETH_NETMASK"
    return 0
  fi
  for _mf in "/tmp/udhcpc.${1}.mask" /tmp/udhcpc.eth1.mask /tmp/udhcpc.ath0.mask; do
    if [ -s "$_mf" ]; then
      cat "$_mf"
      return 0
    fi
  done
  _ifm=$(ifconfig "$1" 2>/dev/null | sed -n 's/.*Mask:\([0-9.]*\).*/\1/p' | sed -n 1p)
  if [ -n "$_ifm" ]; then
    echo "$_ifm"
    return 0
  fi
  _ifm=$(ifconfig ath0 2>/dev/null | sed -n 's/.*Mask:\([0-9.]*\).*/\1/p' | sed -n 1p)
  echo "${_ifm:-255.255.255.0}"
}

write_default_conf() {
  mkdir -p /data/harmony 2>/dev/null || true
  _adp=0
  [ -s "$CONF" ] && tr -d '\r"' < "$CONF" 2>/dev/null | grep -qx 'USB_WIFI_ADAPTER=1' && _adp=1
  cat << EOF > "${CONF}.new" && mv -f "${CONF}.new" "$CONF" || rm -f "${CONF}.new"
ETH_ENABLED=1
ETH_FALLBACK_WIFI=1
ETH_MODE="dhcp"
ETH_IP=""
ETH_NETMASK=""
ETH_GATEWAY=""
ETH_DNS=""
USB_WIFI_SETUP=1
USB_WIFI_ADAPTER=${_adp}
EOF
}

load_config() {
  ETH_ENABLED=1
  ETH_FALLBACK_WIFI=1
  ETH_MODE="dhcp"
  ETH_IP=""
  ETH_NETMASK=""
  ETH_GATEWAY=""
  ETH_DNS=""
  USB_WIFI_SETUP=1
  _seen_any=0
  # an address saved but not tried yet waits for the next start or apply
  _conf="$CONF"
  [ -f "$CONF_PREV" ] && _conf="$CONF_PREV"
  if [ -s "$_conf" ]; then
    # Parse KEY=VALUE safely
    while IFS='=' read -r key val || [ -n "$key" ]; do
      key=$(echo "$key" | tr -d ' \t\r\n')
      val=$(echo "$val" | tr -d '\r\n"')
      case "$key" in
        ETH_ENABLED) case "$val" in 0|1) ETH_ENABLED="$val"; _seen_any=1 ;; esac ;;
        ETH_FALLBACK_WIFI) case "$val" in 0|1) ETH_FALLBACK_WIFI="$val"; _seen_any=1 ;; esac ;;
        USB_WIFI_SETUP) case "$val" in 0|1) USB_WIFI_SETUP="$val"; _seen_any=1 ;; esac ;;
        USB_WIFI_ADAPTER) case "$val" in 0|1) _seen_any=1 ;; esac ;;
        ETH_MODE) case "$val" in dhcp|static) ETH_MODE="$val"; _seen_any=1 ;; esac ;;
        ETH_IP) ETH_IP="$val"; _seen_any=1 ;;
        ETH_NETMASK) ETH_NETMASK="$val"; _seen_any=1 ;;
        ETH_GATEWAY) ETH_GATEWAY="$val"; _seen_any=1 ;;
        ETH_DNS) ETH_DNS="$val"; _seen_any=1 ;;
      esac
    done < "$_conf"
  fi
  # "Automatic" keeps the fixed address of before in the file, for the form of the web app. It is not
  # in use: the monitor would put it on an interface in place of the lease.
  if [ "$ETH_MODE" != "static" ]; then
    ETH_IP=""
    ETH_NETMASK=""
    ETH_GATEWAY=""
  fi
  if [ ! -s "$CONF" ] || [ "$_seen_any" = 0 ]; then
    log "ethernet.conf missing, empty, or invalid; writing default (ETH_ENABLED=1, dhcp)."
    write_default_conf
  fi
  if is_pro_2400 && [ "$ETH_ENABLED" != "1" ]; then
    log "Onboard Ethernet (Pro 2400) cannot be disabled; ignoring ETH_ENABLED=0."
    ETH_ENABLED=1
  fi
}

# ETH_DNS may list several servers (space or comma separated): one nameserver line each.
# Only blanks or commas leave /etc/resolv.conf alone (printf wrote an empty "nameserver" line);
# set -f keeps a "*" in the value from expanding to file names.
write_resolv_conf() {
  _resolv=""
  set -f
  for _dns in $(echo "$ETH_DNS" | tr ',' ' '); do
    _resolv="${_resolv}nameserver $_dns
"
  done
  set +f
  [ -n "$_resolv" ] || return 0
  printf '%s' "$_resolv" > /etc/resolv.conf
}

configure_arp_isolation() {
  # Prevent ARP flux and broadcast loops when both eth and wifi are on same subnet
  echo 1 > /proc/sys/net/ipv4/conf/all/arp_ignore 2>/dev/null || true
  echo 1 > /proc/sys/net/ipv4/conf/default/arp_ignore 2>/dev/null || true
  echo 2 > /proc/sys/net/ipv4/conf/all/arp_announce 2>/dev/null || true
  echo 2 > /proc/sys/net/ipv4/conf/default/arp_announce 2>/dev/null || true
  echo 0 > /proc/sys/net/ipv4/conf/all/rp_filter 2>/dev/null || true
  echo 0 > /proc/sys/net/ipv4/conf/default/rp_filter 2>/dev/null || true
}

is_onboard_eth() {
  # Harmony Pro 2400 (Skin 115) has onboard physical GMAC Ethernet on eth1.
  # On standard Hub, eth1 has no physical PHY/RJ45, so carrier is always 0.
  if [ -d /sys/class/net/eth1 ]; then
    [ -e /usr/bin/network_switch.sh ] && return 0
    [ -d /sys/class/net/ethsw ] && return 0
    skin=$(cat /data/harmony/skin 2>/dev/null)
    if [ -z "$skin" ]; then
      for _hu in /data/harmony/bin/hub_util /usr/lib/kernel6/bin/hub_util; do
        [ -x "$_hu" ] && skin=$("$_hu" mfg skin 2>/dev/null) && [ -n "$skin" ] && break
      done
    fi
    [ "$skin" = "115" ] && return 0
    if [ -f /sys/class/net/eth1/carrier ] && [ "$(cat /sys/class/net/eth1/carrier 2>/dev/null)" = "1" ]; then
      return 0
    fi
  fi
  return 1
}
load_config

find_eth_interface() {
  # 1. Onboard physical Ethernet (Pro 2400 has physical eth1 port)
  if is_onboard_eth; then
    echo "eth1"
    return 0
  fi

  # 2. USB-based Ethernet adapters (eth2, usb0, etc.). An adapter plugged in again while its
  # driver is loaded can keep eth0 or eth1 (start_usb_eth.sh renames at its start only): taken
  # when nothing else is there, and only when it is a USB interface (bInterfaceClass, which an
  # onboard port has not; hub_network_util.c does the same)
  _usb_eth01=""
  for ifpath in /sys/class/net/eth* /sys/class/net/usb*; do
    [ -d "$ifpath" ] || continue
    ifname="${ifpath##*/}"
    case "$ifname" in
      eth0|eth1)
        [ -z "$_usb_eth01" ] && [ -e "$ifpath/device/bInterfaceClass" ] && _usb_eth01="$ifname" ;;
      *)
        echo "$ifname"
        return 0 ;;
    esac
  done
  [ -n "$_usb_eth01" ] || return 1
  echo "$_usb_eth01"
}

ensure_wifi() {
  load_config
  log "Ensuring Wi-Fi connection (ath0)..."
  if ! ifconfig ath0 >/dev/null 2>&1; then
    /sbin/wlanconfig ath0 create wlandev wifi0 wlanmode sta 2>/dev/null || true
  fi
  if ! pidof wpa_supplicant >/dev/null 2>&1; then
    /usr/sbin/wpa_supplicant -s -iath0 -c "$WPA_CONF" >/dev/null 2>&1 &
    sleep 2
  fi
  ifconfig ath0 up 2>/dev/null || true
  
  # If static IP is configured, NEVER run udhcpc
  if [ "$ETH_MODE" = "static" ] && [ -n "$ETH_IP" ]; then
    kill -9 $(cat /var/run/udhcpc.ath0.pid 2>/dev/null) 2>/dev/null || killall -9 udhcpc 2>/dev/null || true
    rm -f /var/run/udhcpc.ath0.pid
    cur_state=$(get_state)
    case "$cur_state" in
      *:ethernet:*)
        # Ethernet is active; keep ath0 at L2 standby without IP to avoid IP conflict
        return 0
        ;;
      *)
        wifi_ip=$(ifconfig ath0 2>/dev/null | grep 'inet addr' | awk -F: '{print $2}' | awk '{print $1}')
        if [ "$wifi_ip" != "$ETH_IP" ]; then
          log "Configuring static IP $ETH_IP on ath0..."
          ifconfig ath0 "$ETH_IP" netmask "${ETH_NETMASK:-255.255.255.0}" up 2>/dev/null || true
          [ -n "$ETH_GATEWAY" ] && route add default gw "$ETH_GATEWAY" dev ath0 2>/dev/null || true
          write_resolv_conf
          send_garp "ath0" "$ETH_IP"
        fi
        set_state "ath0:wifi:$ETH_IP"
        return 0
        ;;
    esac
  fi

  # Check if ath0 already has IP
  wifi_ip=$(ifconfig ath0 2>/dev/null | grep 'inet addr' | awk -F: '{print $2}' | awk '{print $1}')
  if [ -z "$wifi_ip" ]; then
    log "Requesting DHCP lease on ath0..."
    if [ ! -f /var/run/udhcpc.ath0.pid ] || ! kill -0 $(cat /var/run/udhcpc.ath0.pid 2>/dev/null) 2>/dev/null; then
      start_udhcpc_wifi
    fi
    for i in 1 2 3 4 5 6 7 8 9 10; do
      wifi_ip=$(ifconfig ath0 2>/dev/null | grep 'inet addr' | awk -F: '{print $2}' | awk '{print $1}')
      [ -n "$wifi_ip" ] && break
      sleep 1
    done
  fi

  if [ -n "$wifi_ip" ]; then
    log "Wi-Fi connected successfully: ath0 has IP $wifi_ip"
    set_state "ath0:wifi:$wifi_ip"
    return 0
  else
    log "Wi-Fi IP lease pending in background"
    return 1
  fi
}

start_eth() {
  eth_if=$(find_eth_interface)
  if [ "$eth_if" = "eth1" ] && is_onboard_eth; then
    log "Found onboard physical Ethernet interface: eth1"
    configure_arp_isolation
    ifconfig "$eth_if" up >> "$LOG" 2>&1
  else
    log "Switching USB to host mode and loading drivers..."
    START_USB_SCRIPT=""
    for s in /data/harmony/bin/start_usb_eth.sh /data/harmony/start_usb_eth.sh /usr/sbin/start_usb_eth.sh; do
      if [ -x "$s" ]; then START_USB_SCRIPT="$s"; break; fi
    done
    if [ -n "$START_USB_SCRIPT" ]; then
      "$START_USB_SCRIPT" >> "$LOG" 2>&1
    else
      log "Error: start_usb_eth.sh script not found!"
      return 1
    fi

    # Wait up to 8s for Ethernet interface to appear
    eth_if=""
    for i in 1 2 3 4 5 6 7 8; do
      eth_if=$(find_eth_interface)
      [ -n "$eth_if" ] && break
      sleep 1
    done

    if [ -z "$eth_if" ]; then
      log "No USB Ethernet adapter found on USB bus"
      # Linux 6.18: the port goes back to a USB device (network and Wi-Fi setup for a computer),
      # never while the USB stick holds data and cache (/usb): device mode cuts it off
      if grep -q ' /usb ' /proc/mounts 2>/dev/null; then
        log "USB port stays in host mode (USB stick with data and cache)"
      elif [ -s "$WIFI_ADAPTER_FILE" ]; then
        log "USB port stays in host mode (USB Wi-Fi adapter)"
      elif [ -s "$BT_ADAPTER_FILE" ]; then
        log "USB port stays in host mode (USB Bluetooth adapter)"
      elif [ -f "$USB_GADGET_SH" ] && [ -e /sys/bus/platform/devices/1b000000.usb/ci_hdrc.0/role ]; then
        log "USB port back to device mode"
        sh "$USB_GADGET_SH" start >> "$LOG" 2>&1 || log "USB device mode did not start"
      fi
      return 1
    fi

    log "Found USB Ethernet interface: $eth_if"
    configure_arp_isolation
    ifconfig "$eth_if" up >> "$LOG" 2>&1
  fi

  # Check link/carrier (up to 5s)
  carrier_ok=0
  for i in 1 2 3 4 5; do
    cfile="/sys/class/net/$eth_if/carrier"
    if [ -f "$cfile" ] && [ "$(cat "$cfile" 2>/dev/null)" = "1" ]; then
      carrier_ok=1
      break
    fi
    sleep 1
  done

  if [ "$carrier_ok" != "1" ]; then
    log "Ethernet link down / cable unplugged on $eth_if"
    echo 0 > /tmp/eth_conn_pipe 2>/dev/null || true
    return 2
  fi

  echo 1 > /tmp/eth_conn_pipe 2>/dev/null || true

  if [ "$ETH_MODE" = "static" ] && [ -n "$ETH_IP" ]; then
    log "Configuring static IP $ETH_IP on $eth_if..."
    ifconfig "$eth_if" "$ETH_IP" netmask "${ETH_NETMASK:-255.255.255.0}" up >> "$LOG" 2>&1
    route del default dev "$eth_if" 2>/dev/null || true
    route del default dev ath0 2>/dev/null || true
    if [ -n "$ETH_GATEWAY" ]; then
      route add default gw "$ETH_GATEWAY" dev "$eth_if" >> "$LOG" 2>&1
    fi
    write_resolv_conf
    send_garp "$eth_if" "$ETH_IP"
    set_state "$eth_if:ethernet:$ETH_IP"
    log "Ethernet configured statically: $eth_if has IP $ETH_IP"
    return 0
  else
    # Pure DHCP mode
    log "Requesting DHCP lease on $eth_if..."
    kill -9 $(cat /var/run/udhcpc.$eth_if.pid 2>/dev/null) 2>/dev/null || true
    start_udhcpc_eth "$eth_if"
    for i in 1 2 3 4 5 6 7 8; do
      eth_ip=$(ifconfig "$eth_if" 2>/dev/null | grep 'inet addr' | awk -F: '{print $2}' | awk '{print $1}')
      [ -n "$eth_ip" ] && break
      sleep 1
    done
    if [ -n "$eth_ip" ]; then
      route del default dev ath0 2>/dev/null || true
      send_garp "$eth_if" "$eth_ip"
      set_state "$eth_if:ethernet:$eth_ip"
      log "Ethernet connected via DHCP: $eth_if has IP $eth_ip"
      return 0
    else
      log "DHCP failed to obtain IP on $eth_if"
      return 3
    fi
  fi
}

stop_eth() {
  log "Stopping Ethernet..."
  echo 0 > /tmp/eth_conn_pipe 2>/dev/null || true
  if is_onboard_eth; then
    ifconfig eth1 0.0.0.0 down 2>/dev/null || true
  else
    STOP_USB_SCRIPT=""
    for s in /data/harmony/bin/stop_usb_eth.sh /data/harmony/stop_usb_eth.sh /usr/sbin/stop_usb_eth.sh; do
      if [ -x "$s" ]; then STOP_USB_SCRIPT="$s"; break; fi
    done
    [ -n "$STOP_USB_SCRIPT" ] && "$STOP_USB_SCRIPT" >> "$LOG" 2>&1 || true
  fi
}

# Linux 6.18: the USB Wi-Fi adapter rc.sh made the Hub's Wi-Fi (/tmp/harmony_wifi_adapter) was
# unplugged: its ath0 is gone. Back to the built-in radio (ath9k, renamed ath0 as rc.sh does) on
# the networks stored (a 2.4 GHz one is always kept: wifi_config.c), and, once nothing is left on
# the port (no USB hub, no stick holding data and cache), the USB device side again.
NET_DIR=/sys/class/net
USB_DEV_DIR=/sys/bus/usb/devices
USB_ROLE=/sys/bus/platform/devices/1b000000.usb/ci_hdrc.0/role
PROC_MODULES=/proc/modules
# the driver behind a network interface (empty when there is none)
iface_driver() {
  _l=$(readlink "$NET_DIR/$1/device/driver" 2>/dev/null)
  echo "${_l##*/}"
}
# ath0 is the built-in radio's: its driver link names ath9k (the AHB platform driver), or, should
# the link say nothing, ath9k is loaded and the adapter's driver ($1) is not
ath0_is_builtin() {
  [ -e "$NET_DIR/ath0" ] || return 1
  [ "$(iface_driver ath0)" = ath9k ] && return 0
  [ -z "$(iface_driver ath0)" ] && grep -q "^ath9k " "$PROC_MODULES" 2>/dev/null &&
    ! grep -q "^$(echo "$1" | tr - _) " "$PROC_MODULES" 2>/dev/null
}
# Each step is checked and the marker goes last, once ath0 is ath9k's: a run that failed or was
# cut short (network_manager.sh apply kills the monitor with -9) is taken up again by the next
# 3 s cycle. Failures are logged once per kind, not every cycle.
adapter_fallback() {
  [ -s "$WIFI_ADAPTER_FILE" ] || return 1
  _drv=$(cat "$WIFI_ADAPTER_FILE")
  if [ -e "$NET_DIR/ath0" ]; then
    # the adapter's ath0: still plugged in. ath9k's: an earlier run got that far
    ath0_is_builtin "$_drv" || return 1
  else
    [ -n "$adapter_fallback_seen" ] || log "USB Wi-Fi adapter ($_drv) unplugged: back to the built-in Wi-Fi"
    adapter_fallback_seen=1
    killall wpa_supplicant 2>/dev/null
    kill -9 $(cat /var/run/udhcpc.ath0.pid 2>/dev/null) 2>/dev/null
    rm -f /var/run/udhcpc.ath0.pid
    _unloaded=1
    if grep -q "^$(echo "$_drv" | tr - _) " "$PROC_MODULES" 2>/dev/null && ! modprobe -r "$_drv" 2>/dev/null; then
      _unloaded=0
      [ -n "$adapter_fallback_err_unload" ] || log "USB Wi-Fi adapter driver ($_drv) did not unload: trying again"
      adapter_fallback_err_unload=1
    fi
    if ! modprobe ath9k 2>/dev/null; then
      [ -n "$adapter_fallback_err_ath9k" ] || log "Built-in Wi-Fi driver (ath9k) did not load: trying again"
      adapter_fallback_err_ath9k=1
      return 0
    fi
    _i=0
    while [ ! -e "$NET_DIR/wlan0" ] && [ ! -e "$NET_DIR/ath0" ] && [ $_i -lt 25 ]; do sleep 0.2; _i=$((_i + 1)); done
    # with the adapter's driver still there, wlan0 may be the adapter come back: not renamed.
    # This run's rename of ath9k's wlan0 is enough; another ath0 must show it is ath9k's.
    _renamed=0
    if [ $_unloaded = 1 ] && [ -e "$NET_DIR/wlan0" ] && [ ! -e "$NET_DIR/ath0" ]; then
      ip link set wlan0 name ath0 && _renamed=1
    fi
    [ $_renamed = 1 ] || ath0_is_builtin "$_drv" || return 0
  fi
  ensure_wifi
  # the port: device mode only when nothing is plugged in any more
  if ls -d "$USB_DEV_DIR"/*-[1-9]* >/dev/null 2>&1; then
    log "USB port stays in host mode (a USB device is still plugged in)"
  elif grep -q ' /usb ' /proc/mounts 2>/dev/null; then
    log "USB port stays in host mode (USB stick with data and cache)"
  elif [ -s "$BT_ADAPTER_FILE" ]; then
    log "USB port stays in host mode (USB Bluetooth adapter)"
  elif [ -f "$USB_GADGET_SH" ] && [ -e "$USB_ROLE" ]; then
    log "USB port back to device mode"
    sh "$USB_GADGET_SH" start >> "$LOG" 2>&1 || log "USB device mode did not start"
  fi
  rm -f "$WIFI_ADAPTER_FILE"
  log "Built-in Wi-Fi (ath9k) is ath0 again"
  adapter_fallback_seen=""
  adapter_fallback_err_unload=""
  adapter_fallback_err_ath9k=""
  return 0
}

monitor_wifi() {
  adapter_fallback && return 0
  # 1. Ensure ath0 interface exists and is up
  if ! ifconfig ath0 >/dev/null 2>&1; then
    log "ath0 missing, creating..."
    /sbin/wlanconfig ath0 create wlandev wifi0 wlanmode sta 2>/dev/null || true
    ifconfig ath0 up 2>/dev/null || true
  fi

  # 2. Ensure wpa_supplicant is running
  if ! pidof wpa_supplicant >/dev/null 2>&1; then
    log "wpa_supplicant died, restarting..."
    /usr/sbin/wpa_supplicant -s -iath0 -c "$WPA_CONF" >/dev/null 2>&1 &
    sleep 2
  fi

  # 3. Check WPA association status
  wpa_status=$(wpa_cli -i ath0 status 2>/dev/null)
  wpa_st=$(echo "$wpa_status" | grep '^wpa_state=' | cut -d= -f2)
  if [ "$wpa_st" != "COMPLETED" ]; then
    wifi_disc_count=$(( ${wifi_disc_count:-0} + 1 ))
    # Counted in cycles of 3 s (network_monitor.sh). A connection in progress is left alone:
    # reassociate starts it again from the beginning.
    case "$wpa_st" in
      AUTHENTICATING|ASSOCIATING|ASSOCIATED|4WAY_HANDSHAKE|GROUP_HANDSHAKE) _connecting=1 ;;
      *) _connecting=0 ;;
    esac
    if [ "$wifi_disc_count" -eq 10 ] && [ "$_connecting" = 0 ]; then
      log "Wi-Fi state is '$wpa_st' for 30s, requesting reconnect..."
      wpa_cli -i ath0 reconnect >/dev/null 2>&1 || true
    elif [ "$wifi_disc_count" -eq 20 ] && [ "$_connecting" = 0 ]; then
      log "Wi-Fi state is '$wpa_st' for 60s, requesting reassociate..."
      wpa_cli -i ath0 reassociate >/dev/null 2>&1 || true
    elif [ "$wifi_disc_count" -ge 34 ]; then
      log "Wi-Fi link stuck for >100s, restarting wpa_supplicant..."
      killall wpa_supplicant 2>/dev/null || true
      sleep 1
      /usr/sbin/wpa_supplicant -s -iath0 -c "$WPA_CONF" >/dev/null 2>&1 &
      wifi_disc_count=0
    fi
    return 1
  fi

  wifi_disc_count=0

  # 3b. On a fallback network (not the file's first one, id 0: wifi_config.c writes the Hub's
  # own network first). wpa_supplicant is built without bgscan, so it does not scan while
  # connected and would stay on the fallback until that one drops. A scan every
  # FALLBACK_SCAN_CYCLES cycles (about 5 minutes) lets it go back by itself once the preferred
  # network is visible again.
  wpa_id=$(echo "$wpa_status" | grep '^id=' | cut -d= -f2)
  if [ -n "$wpa_id" ] && [ "$wpa_id" != 0 ]; then
    if [ -z "$fallback_scan_cycle" ]; then
      log "Wi-Fi is on a fallback network (id $wpa_id): scanning for the preferred one every few minutes"
      fallback_scan_cycle=0
    fi
    fallback_scan_cycle=$(( ${fallback_scan_cycle:-0} + 1 ))
    if [ "$fallback_scan_cycle" -ge "${FALLBACK_SCAN_CYCLES:-100}" ]; then
      fallback_scan_cycle=0
      wpa_cli -i ath0 scan >/dev/null 2>&1 || true
    fi
  else
    fallback_scan_cycle=""
  fi

  # 4. Check IP address on ath0
  wifi_ip=$(ifconfig ath0 2>/dev/null | grep 'inet addr' | awk -F: '{print $2}' | awk '{print $1}')
  cur_state=$(cat "$STATE_FILE" 2>/dev/null)
  if [ -z "$wifi_ip" ]; then
    target_ip="${ETH_IP:-$canonical_ip}"
    if [ "$ETH_MODE" = "static" ] && [ -n "$target_ip" ]; then
      log "Restoring static IP $target_ip on ath0..."
      kill -9 $(cat /var/run/udhcpc.ath0.pid 2>/dev/null) 2>/dev/null || killall -9 udhcpc 2>/dev/null || true
      rm -f /var/run/udhcpc.ath0.pid
      ifconfig ath0 "$target_ip" netmask "${ETH_NETMASK:-255.255.255.0}" up 2>/dev/null || true
      [ -n "$ETH_GATEWAY" ] && route add default gw "$ETH_GATEWAY" dev ath0 2>/dev/null || true
      send_garp "ath0" "$target_ip"
      return 0
    fi
    case "$cur_state" in
      *:wifi-fallback:*)
        if [ -n "$target_ip" ]; then
          log "Restoring fallback static IP $target_ip on ath0..."
          ifconfig ath0 "$target_ip" netmask "${ETH_NETMASK:-255.255.255.0}" up 2>/dev/null || true
          send_garp "ath0" "$target_ip"
          return 0
        fi
        ;;
    esac
    dhcp_fail_count=$(( ${dhcp_fail_count:-0} + 1 ))
    if ! pidof udhcpc >/dev/null 2>&1 || [ "$dhcp_fail_count" -ge 2 ]; then
      log "ath0 has no IP (fail count: $dhcp_fail_count), requesting DHCP lease..."
      kill -9 $(cat /var/run/udhcpc.ath0.pid 2>/dev/null) 2>/dev/null || killall -9 udhcpc 2>/dev/null || true
      rm -f /var/run/udhcpc.ath0.pid
      start_udhcpc_wifi
      dhcp_fail_count=0
    fi
    return 1
  fi

  dhcp_fail_count=0
  case "$cur_state" in
    *:wifi-fallback:*) ;;
    *) echo "ath0:wifi:$wifi_ip" > "$STATE_FILE" ;;
  esac

  # 5. Check Default Gateway connectivity every ~10 seconds (every 3rd cycle)
  ping_check_cycle=$(( ${ping_check_cycle:-0} + 1 ))
  if [ "$ping_check_cycle" -ge 3 ]; then
    ping_check_cycle=0
    gw=$(route -n 2>/dev/null | awk '$1=="0.0.0.0" && $8=="ath0" {print $2}')
    if [ -n "$gw" ]; then
      if ping -c 1 "$gw" >/dev/null 2>&1; then
        gw_seen=1
        gw_fail_count=0
      else
        case "$cur_state" in
          *:wifi-fallback:*)
            # In static fallback mode, gateway might be unreachable (switch off); do not restart DHCP or reassociate
            ;;
          *)
            if [ "$gw_seen" = "1" ]; then
              gw_fail_count=$(( ${gw_fail_count:-0} + 1 ))
              log "Gateway $gw ping failed ($gw_fail_count/5)"
              if [ "$gw_fail_count" -eq 3 ]; then
                if [ "$ETH_MODE" = "static" ]; then
                  log "Gateway unreachable. Static IP mode: preserving IP on ath0..."
                  [ -n "$ETH_GATEWAY" ] && route add default gw "$ETH_GATEWAY" dev ath0 2>/dev/null || true
                elif dhcp_server_answers ath0; then
                  log "Gateway unreachable for 3 checks. Restarting DHCP on ath0..."
                  kill -9 $(cat /var/run/udhcpc.ath0.pid 2>/dev/null) 2>/dev/null || killall -9 udhcpc 2>/dev/null || true
                  rm -f /var/run/udhcpc.ath0.pid
                  start_udhcpc_wifi
                else
                  log "Gateway unreachable for 3 checks and no DHCP server answers: ath0 keeps $wifi_ip"
                fi
              elif [ "$gw_fail_count" -ge 5 ]; then
                log "Gateway unreachable for 5 checks. Reassociating Wi-Fi..."
                wpa_cli -i ath0 reassociate >/dev/null 2>&1 || true
                gw_fail_count=0
              fi
            fi
            ;;
        esac
      fi
    else
      case "$cur_state" in
        *:wifi-fallback:*)
          gw=$(get_current_gw)
          [ -z "$gw" ] && [ -n "$target_ip" ] && gw=$(echo "$target_ip" | sed 's/\.[0-9]*$/.1/')
          [ -n "$gw" ] && route add default gw "$gw" dev ath0 2>/dev/null || true
          ;;
        *)
          no_gw_count=$(( ${no_gw_count:-0} + 1 ))
          if [ "$no_gw_count" -ge 2 ]; then
            if [ "$ETH_MODE" = "static" ] && [ -n "$ETH_GATEWAY" ]; then
              log "Restoring default gateway $ETH_GATEWAY on ath0..."
              route add default gw "$ETH_GATEWAY" dev ath0 2>/dev/null || true
            # a fixed address may have no gateway: a DHCP client would take it off ath0
            elif [ "$ETH_MODE" != "static" ] || [ -z "$ETH_IP" ]; then
              log "ath0 has IP $wifi_ip but no default gateway. Restarting DHCP..."
              kill -9 $(cat /var/run/udhcpc.ath0.pid 2>/dev/null) 2>/dev/null || killall -9 udhcpc 2>/dev/null || true
              rm -f /var/run/udhcpc.ath0.pid
              start_udhcpc_wifi
            fi
            no_gw_count=0
          fi
          ;;
      esac
    fi
  fi
}

get_current_gw() {
  local gw
  gw=$(route -n 2>/dev/null | awk '$1=="0.0.0.0" {print $2; exit}')
  if [ -n "$gw" ] && [ "$gw" != "0.0.0.0" ]; then
    echo "$gw" > /tmp/harmony_saved_gw 2>/dev/null
    echo "$gw"
    return 0
  fi
  if [ -f /tmp/harmony_saved_gw ]; then
    cat /tmp/harmony_saved_gw 2>/dev/null
    return 0
  fi
  if [ -n "$ETH_GATEWAY" ]; then
    echo "$ETH_GATEWAY"
    return 0
  fi
  return 1
}

flush_iface_routes() {
  local iface="$1"
  [ -z "$iface" ] && return 0
  route -n 2>/dev/null | awk -v dev="$iface" '$8==dev && $1!="0.0.0.0" {print $1, $3}' | while read -r dnet dmask; do
    [ -n "$dnet" ] && [ -n "$dmask" ] && route del -net "$dnet" netmask "$dmask" dev "$iface" 2>/dev/null || true
  done
}

# The BusyBox with arping (the stock one has none), in ARP_BB; empty without one
find_arping() {
  ARP_BB=""
  for b in /data/harmony/bin/busybox /cache/bin/busybox; do
    if [ -x "$b" ]; then ARP_BB="$b"; break; fi
  done
}

send_garp() {
  local iface="$1"
  local ip="$2"
  [ -z "$iface" ] || [ -z "$ip" ] && return 0
  find_arping
  if [ -n "$ARP_BB" ]; then
    "$ARP_BB" arping -U -c 3 -I "$iface" "$ip" >/dev/null 2>&1 &
    "$ARP_BB" arping -A -c 3 -I "$iface" "$ip" >/dev/null 2>&1 &
  fi
}

migrate_to_ethernet() {
  local eth_if="$1"
  local target_ip="$2"
  local target_mask="${3:-$(effective_netmask "$eth_if")}"
  local target_gw="$4"
  [ -z "$target_gw" ] && target_gw=$(get_current_gw)
  if [ -z "$target_gw" ] && [ -n "$target_ip" ]; then
    target_gw=$(echo "$target_ip" | sed 's/\.[0-9]*$/.1/')
  fi

  log "Migrating active connection to Ethernet ($eth_if): IP $target_ip, GW $target_gw..."

  # Stop udhcpc on ath0 if running
  if [ -f /var/run/udhcpc.ath0.pid ]; then
    kill -9 $(cat /var/run/udhcpc.ath0.pid 2>/dev/null) 2>/dev/null || true
    rm -f /var/run/udhcpc.ath0.pid
  fi

  # Flush subnet routes from ath0 and unbind IP (wpa_supplicant stays associated at L2)
  flush_iface_routes "ath0"
  ifconfig ath0 0.0.0.0 2>/dev/null || true

  # Assign IP to Ethernet
  ifconfig "$eth_if" "$target_ip" netmask "$target_mask" up >> "$LOG" 2>&1



  # Explicitly configure default route
  while route del default 2>/dev/null; do :; done
  if [ -n "$target_gw" ]; then
    route add default gw "$target_gw" dev "$eth_if" >> "$LOG" 2>&1
    echo "$target_gw" > "/tmp/default_gw.$eth_if" 2>/dev/null || true
  fi

  # Restore DNS if configured
  write_resolv_conf
  [ -f /etc/resolv.conf ] && cp /etc/resolv.conf "/tmp/resolv.conf.$eth_if" 2>/dev/null || true

  configure_arp_isolation
  send_garp "$eth_if" "$target_ip"
  echo 1 > /tmp/eth_conn_pipe 2>/dev/null || true
  set_state "$eth_if:ethernet:$target_ip"
  log "Migration complete: Ethernet ($eth_if) active with IP $target_ip, GW $target_gw"
}

migrate_to_wifi() {
  local eth_if="$1"
  local target_ip="$2"
  local target_mask="${3:-$(effective_netmask "$eth_if")}"
  local target_gw="$4"
  [ -z "$target_gw" ] && target_gw=$(get_current_gw)
  if [ -z "$target_gw" ] && [ -n "$target_ip" ]; then
    target_gw=$(echo "$target_ip" | sed 's/\.[0-9]*$/.1/')
  fi

  log "Migrating active connection to Wi-Fi (ath0): IP $target_ip, GW $target_gw..."

  # Stop udhcpc on ath0 if running. Only a static address stops every DHCP client: in DHCP mode
  # the Ethernet one keeps its lease (killing it too left the Hub with no client, issue #863).
  if [ -f /var/run/udhcpc.ath0.pid ]; then
    kill -9 $(cat /var/run/udhcpc.ath0.pid 2>/dev/null) 2>/dev/null || true
    rm -f /var/run/udhcpc.ath0.pid
  fi
  if [ "$ETH_MODE" = "static" ] && [ -n "$ETH_IP" ]; then
    killall -9 udhcpc 2>/dev/null || true
    rm -f /var/run/udhcpc.*.pid
  fi

  # Flush subnet routes and clear IP from Ethernet
  if [ -n "$eth_if" ]; then
    flush_iface_routes "$eth_if"
    ifconfig "$eth_if" 0.0.0.0 2>/dev/null || true
  fi

  # Ensure ath0 interface is UP and associated
  ensure_wifi

  # Assign IP to ath0
  ifconfig ath0 "$target_ip" netmask "$target_mask" up >> "$LOG" 2>&1

  # Explicitly configure default route
  while route del default 2>/dev/null; do :; done
  if [ -n "$target_gw" ]; then
    route add default gw "$target_gw" dev ath0 >> "$LOG" 2>&1
    echo "$target_gw" > "/tmp/default_gw.ath0" 2>/dev/null || true
  fi

  # Restore DNS if configured
  write_resolv_conf
  [ -f /etc/resolv.conf ] && cp /etc/resolv.conf "/tmp/resolv.conf.ath0" 2>/dev/null || true

  configure_arp_isolation
  send_garp "ath0" "$target_ip"
  echo 0 > /tmp/eth_conn_pipe 2>/dev/null || true
  set_state "ath0:wifi-fallback:$target_ip"
  log "Migration complete: Wi-Fi (ath0) active with IP $target_ip, GW $target_gw"
}

# ---- Trial of a fixed address ----
# A fixed address that is well formed but wrong would leave the Hub out of reach, on Ethernet and
# on Wi-Fi. POST /api/ethernet-save keeps the previous settings in ethernet.conf.prev; the next
# apply or boot renames them ethernet.conf.trial and uses the new ones. The address is kept once
# the gateway answers from it, or a device of the network opens a connection to the Hub there
# (hub_daemon writes TRIAL_CONTACT). After TRIAL_SECONDS without either, or when another device
# already uses the address, ethernet.conf.trial is renamed back over ethernet.conf. Each step on
# flash is one rename or one delete, so a power cut always leaves a whole ethernet.conf, and an
# ethernet.conf.trial found at boot is a trial cut short: the previous settings are back.
# TRIAL_FILE: "trying <ip> [<start>]", "reverting <ip> <reason>" or "reverted <ip> <reason>".

iface_ip() {
  ifconfig "$1" 2>/dev/null | sed -n 's/.*inet addr:\([0-9.]*\).*/\1/p'
}

# The previous settings back in ethernet.conf ($1: the address given up, $2: why), not applied yet
trial_restore_conf() {
  log "Fixed address $1 not kept ($2): back to the previous settings"
  echo "reverting $1 $2" > "$TRIAL_FILE"
  if [ -f "$CONF_TRIAL" ]; then
    mv -f "$CONF_TRIAL" "$CONF" || return 1
    sync
  fi
  load_config
}

trial_revert() {
  trial_restore_conf "$1" "$2" || return 1
  apply_config
  echo "reverted $1 $2" > "$TRIAL_FILE"
}

# At boot and before an apply: undo a trial a power cut ended, start the one a save asked for
trial_prepare() {
  if [ -f "$CONF_TRIAL" ] && [ ! -f "$TRIAL_FILE" ]; then
    load_config
    _ip="$ETH_IP"
    trial_restore_conf "$_ip" interrupted && echo "reverted $_ip interrupted" > "$TRIAL_FILE"
  fi
  [ -f "$CONF_PREV" ] || return 0
  if ! grep -q '^ETH_MODE="static"' "$CONF" || [ "$(cat "$CONF_PREV")" = "$(cat "$CONF")" ]; then
    rm -f "$CONF_PREV"
    return 0
  fi
  rm -f "$TRIAL_CONTACT"
  mv -f "$CONF_PREV" "$CONF_TRIAL" || return 0
  sync
  load_config
  echo "trying $ETH_IP" > "$TRIAL_FILE"
  log "Trying the fixed address $ETH_IP for $TRIAL_SECONDS s"
}

trial_running() {
  grep -q '^trying ' "$TRIAL_FILE" 2>/dev/null
}

# Another device answers for address $2 on $1 (arping -D ignores the Hub's own answers)
address_in_use() {
  find_arping
  [ -n "$ARP_BB" ] || return 1
  "$ARP_BB" arping -D -q -c 2 -w 2 -I "$1" "$2" >/dev/null 2>&1
  [ $? -eq 1 ]
}

# By ARP, which a router that ignores pings still answers; by ping without arping
gateway_answers() {
  [ -n "$ETH_GATEWAY" ] || return 1
  find_arping
  if [ -n "$ARP_BB" ]; then
    "$ARP_BB" arping -f -q -c 2 -w 2 -I "$1" "$ETH_GATEWAY" >/dev/null 2>&1
  else
    ping -c 1 "$ETH_GATEWAY" >/dev/null 2>&1
  fi
}

# Each cycle of the monitor: keep the address on trial, give it up, or wait
trial_check() {
  [ -f "$TRIAL_FILE" ] || return 0
  read -r _state _ip _arg < "$TRIAL_FILE"
  case "$_state" in
    # the monitor was stopped before the previous settings were applied
    reverting) trial_revert "$_ip" "$_arg"; return ;;
    trying) ;;
    *) return 0 ;;
  esac
  read -r _now _rest < "$PROC_DIR/uptime"
  _now=${_now%%.*}
  if [ -z "$_arg" ]; then
    _arg=$_now
    echo "trying $_ip $_arg" > "$TRIAL_FILE"
  fi
  _if=$(get_state | cut -d: -f1)
  if [ -n "$_if" ] && [ "$(iface_ip "$_if")" = "$_ip" ] && { [ -f "$TRIAL_CONTACT" ] || gateway_answers "$_if"; }; then
    if address_in_use "$_if" "$_ip"; then
      trial_revert "$_ip" in_use
      return
    fi
    rm -f "$CONF_TRIAL"
    sync
    rm -f "$TRIAL_FILE" "$TRIAL_CONTACT"
    log "Fixed address $_ip kept: the network reaches the Hub there"
  elif [ $((_now - _arg)) -ge "$TRIAL_SECONDS" ]; then
    trial_revert "$_ip" no_answer
  fi
}

# Source network monitor functions
NET_MON_SCRIPT=""
for s in /data/harmony/scripts/network_monitor.sh /data/harmony/network_monitor.sh "$(dirname "$0")/network_monitor.sh" /payload/scripts/network_monitor.sh; do
  if [ -f "$s" ]; then NET_MON_SCRIPT="$s"; break; fi
done
[ -n "$NET_MON_SCRIPT" ] && . "$NET_MON_SCRIPT"

do_boot() {
  log "Boot initialization started..."
  trial_prepare
  load_config
  hostname "$(get_hub_hostname)" 2>/dev/null || true

  # Kill stock Pro 2400 network_switch.sh to avoid routing conflicts
  killall -9 network_switch.sh 2>/dev/null || true

  # Kill any rogue udhcpc started by stock ifup -a
  if [ "$ETH_MODE" = "static" ]; then
    killall -9 udhcpc 2>/dev/null || true
    rm -f /var/run/udhcpc.*.pid
  fi

  # 1. Initialize Wi-Fi immediately
  ensure_wifi

  # 2. Initialize Ethernet (Onboard eth1 on Pro 2400, or USB Host mode on standard Hub)
  if is_onboard_eth; then
    log "Starting Onboard Ethernet (eth1)..."
  else
    log "Starting Ethernet (USB Host mode)..."
  fi

  # Linux 6.18: probing for a USB Ethernet adapter (host mode) loads drivers from flash for
  # several seconds, which starved the Wi-Fi handshake (connected at 97 s instead of about 40 s).
  # With a Wi-Fi network configured, it connects first (up to 30 s).
  if [ "$ETH_ENABLED" = "1" ] && ! is_onboard_eth && [ -e /sys/class/udc/ci_hdrc.0 ] &&
     grep -q '^[[:space:]]*ssid=' /etc/wpa_supplicant.conf 2>/dev/null; then
    _w=0
    while [ "$_w" -lt 30 ] && ! ifconfig ath0 2>/dev/null | grep -q 'inet addr'; do
      sleep 1
      _w=$((_w + 1))
    done
    log "Wi-Fi first: $( [ "$_w" -lt 30 ] && echo "up after ${_w}s" || echo "not up after 30s" ), then Ethernet"
  fi

  if [ "$ETH_ENABLED" != "1" ]; then
    # Ethernet turned off in the settings: the USB port stays in device mode
    log "Ethernet is disabled in the settings; not starting it."
    is_onboard_eth || set_usb_port_mode device
    false
  elif [ "$USB_WIFI_SETUP" = "1" ] && ! is_onboard_eth && usb_computer_attached; then
    log "A computer is using the USB port: it stays a USB device for this boot (Wi-Fi setup over USB); Ethernet over USB is not started. Restart the Hub with the Ethernet adapter plugged in to use it."
    set_usb_port_mode device
    false
  elif start_eth; then
    if is_onboard_eth; then
      log "Onboard Ethernet interface eth1 initialized on boot."
    else
      log "USB Ethernet adapter initialized on boot."
    fi
  else
    log "No active Ethernet link on boot; evaluating Wi-Fi fallback."
    cur_eth=$(find_eth_interface)
    if [ "$ETH_FALLBACK_WIFI" = "1" ] && [ -n "$ETH_IP" ]; then
      log "ETH_FALLBACK_WIFI active: assigning static fallback IP $ETH_IP to ath0..."
      migrate_to_wifi "$cur_eth" "$ETH_IP" "${ETH_NETMASK:-255.255.255.0}" "$ETH_GATEWAY"
    fi
  fi

  # 3. Start dynamic interface monitor
  start_monitor
}

do_renew_dhcp() {
  load_config
  [ "$ETH_MODE" = "static" ] && return 0
  local h pidfile iface pid cmd
  h=$(get_hub_hostname)
  hostname "$h" 2>/dev/null || true
  for pidfile in /var/run/udhcpc.*.pid; do
    [ -f "$pidfile" ] || continue
    iface=${pidfile#/var/run/udhcpc.}
    iface=${iface%.pid}
    pid=$(cat "$pidfile" 2>/dev/null)
    [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null || continue
    cmd=$(tr '\0' ' ' < "$PROC_DIR/$pid/cmdline" 2>/dev/null || true)
    case "$cmd" in
      *"hostname:$h "*|*"hostname:$h")
        continue
        ;;
    esac
    log "Renewing DHCP lease on $iface with hostname $h..."
    kill -9 "$pid" 2>/dev/null || true
    rm -f "$pidfile"
    if [ "$iface" = "ath0" ]; then
      start_udhcpc_wifi
    else
      start_udhcpc_eth "$iface"
    fi
  done
}

# Takes an address the settings no longer give off interface $1, with its routes: a fixed one that
# was left, or (fixed mode) any other. Without this the Hub kept its old fixed address on Wi-Fi
# after a change to DHCP, and never asked for a lease.
release_old_address() {
  _old=$(iface_ip "$1")
  [ -n "$_old" ] || return 0
  if [ "$ETH_MODE" = "static" ] && [ -n "$ETH_IP" ]; then
    [ "$_old" = "$ETH_IP" ] && return 0
  else
    _pid=$(cat "/var/run/udhcpc.$1.pid" 2>/dev/null)
    [ -n "$_pid" ] && kill -0 "$_pid" 2>/dev/null && return 0
  fi
  log "Releasing $_old from $1"
  flush_iface_routes "$1"
  route del default dev "$1" 2>/dev/null || true
  ifconfig "$1" 0.0.0.0 2>/dev/null || true
  case "$(get_state)" in "$1:"*) rm -f "$STATE_FILE" ;; esac
}

# The loaded settings on the interfaces; do_apply stops the monitor around it, and the monitor
# itself calls it when it goes back to the previous settings
apply_config() {
  cur_eth=""
  [ "$ETH_ENABLED" = "1" ] && cur_eth=$(find_eth_interface)
  _link=ath0
  if [ -n "$cur_eth" ] && [ "$(cat "/sys/class/net/$cur_eth/carrier" 2>/dev/null)" = "1" ]; then
    _link="$cur_eth"
  fi

  # asked before the Hub takes the address; one it holds already is its own
  if trial_running && [ "$(iface_ip ath0)" != "$ETH_IP" ] && [ "$(iface_ip "$_link")" != "$ETH_IP" ] &&
    address_in_use "$_link" "$ETH_IP"; then
    trial_revert "$ETH_IP" in_use
    return
  fi

  if [ "$ETH_MODE" = "static" ]; then
    killall -9 udhcpc 2>/dev/null || true
    rm -f /var/run/udhcpc.*.pid
  fi
  release_old_address ath0
  [ -n "$cur_eth" ] && release_old_address "$cur_eth"

  if [ "$_link" = ath0 ]; then
    ensure_wifi
  else
    start_eth || true
  fi
}

do_apply() {
  log "Applying network configuration live..."
  stop_monitor
  trial_prepare
  load_config
  apply_config
  start_monitor
}


case "$1" in
  boot)
    do_boot
    ;;
  apply|restart)
    do_apply
    ;;
  renew_dhcp)
    do_renew_dhcp
    ;;
  start_eth)
    load_config
    start_eth
    ;;
  stop_eth)
    stop_eth
    ;;
  ensure_wifi)
    ensure_wifi
    ;;
  monitor)
    run_monitor
    ;;
  start_monitor)
    start_monitor
    ;;
  stop_monitor)
    stop_monitor
    ;;
  status)
    load_config
    echo "ETH_ENABLED=$ETH_ENABLED"
    echo "ETH_FALLBACK_WIFI=$ETH_FALLBACK_WIFI"
    echo "ETH_MODE=$ETH_MODE"
    cat "$STATE_FILE" 2>/dev/null
    ;;
  *)
    echo "Usage: $0 {boot|apply|renew_dhcp|start_eth|stop_eth|ensure_wifi|monitor|start_monitor|stop_monitor|status}"
    exit 1
    ;;
esac
