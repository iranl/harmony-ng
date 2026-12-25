#!/bin/sh
# Hub Network Monitor - Link supervisor & failover watchdog
# Sourced or executed by network_manager.sh

# run_monitor calls this at each poll that finds no carrier on Ethernet while Ethernet holds the
# address ($1: the interface). Returns 0 when the address should move to Wi-Fi now. A single
# reading of 0 can be a blip of about 1 s (the Hub Pro 2400's switch, issue #863), so it waits for
# a second poll in a row. With ETH_FALLBACK_WIFI=0, or no Wi-Fi network stored (an Ethernet-only
# Hub Pro 2400), there is nothing to move to: the address and the DHCP client stay on Ethernet.
eth_down_should_fail_over() {
  eth_down_polls=$(( ${eth_down_polls:-0} + 1 ))
  [ "$eth_down_polls" -ge 2 ] || return 1
  if [ "$ETH_FALLBACK_WIFI" != "1" ] || ! grep -q '^[[:space:]]*ssid=' "$WPA_CONF" 2>/dev/null; then
    [ "$eth_down_polls" -eq 2 ] && log "Ethernet ($1) has no link, and the Wi-Fi fallback is off or no Wi-Fi network is stored: the address stays on $1"
    return 1
  fi
  return 0
}

# Background watchdog: monitors Ethernet link, Wi-Fi failover, Wi-Fi health & DHCP
run_monitor() {
  wifi_disc_count=0
  dhcp_fail_count=0
  gw_fail_count=0
  no_gw_count=0
  ping_check_cycle=0
  gw_seen=0
  eth_down_polls=0
  eth_client=""
  _conf_mtime=""

  # Cache initial working gateway on startup
  get_current_gw >/dev/null 2>&1

  # Ensure stock Pro 2400 network_switch.sh is not running to avoid route/DNS conflicts
  killall -9 network_switch.sh 2>/dev/null || true

  while true; do
    sleep 3
    _m=$(stat -c %Y "$CONF" 2>/dev/null || echo 0)
    if [ "$_m" != "$_conf_mtime" ]; then
      load_config
      _conf_mtime="$_m"
    fi

    cur_eth=""
    [ "$ETH_ENABLED" = "1" ] && cur_eth=$(find_eth_interface)
    if [ -n "$cur_eth" ]; then
      # Ensure interface is up administratively for PHY auto-negotiation & carrier
      ifconfig "$cur_eth" up 2>/dev/null || true

      cfile="/sys/class/net/$cur_eth/carrier"
      carrier="0"
      [ -f "$cfile" ] && [ "$(cat "$cfile" 2>/dev/null)" = "1" ] && carrier="1"

      # Determine canonical static IP
      canonical_ip="$ETH_IP"
      if [ -z "$canonical_ip" ]; then
        canonical_ip=$(ifconfig ath0 2>/dev/null | grep 'inet addr' | awk -F: '{print $2}' | awk '{print $1}')
      fi
      [ -z "$canonical_ip" ] && [ -f "$STATE_FILE" ] && canonical_ip=$(cat "$STATE_FILE" 2>/dev/null | awk -F: '{print $3}')

      cur_state=$(cat "$STATE_FILE" 2>/dev/null)

      if [ "$carrier" = "1" ]; then
        eth_down_polls=0
        echo 1 > /tmp/eth_conn_pipe 2>/dev/null || true
        case "$cur_state" in
          "$cur_eth:ethernet:"*)
            # Already active on Ethernet; ensure ath0 has no lingering IP or subnet routes
            if ifconfig ath0 2>/dev/null | grep -q 'inet addr'; then
              flush_iface_routes "ath0"
              ifconfig ath0 0.0.0.0 2>/dev/null || true
              # its DHCP client too: the next renewal would bring the address back
              kill -9 $(cat /var/run/udhcpc.ath0.pid 2>/dev/null) 2>/dev/null || true
              rm -f /var/run/udhcpc.ath0.pid
            fi
            # Verify default gateway route is present
            if ! route -n 2>/dev/null | grep -q '^0\.0\.0\.0'; then
              gw=$(get_current_gw)
              [ -z "$gw" ] && [ -n "$target_ip" ] && gw=$(echo "$target_ip" | sed 's/\.[0-9]*$/.1/')
              if [ -n "$gw" ]; then
                route add default gw "$gw" dev "$cur_eth" 2>/dev/null || true
                echo "$gw" > "/tmp/default_gw.$cur_eth" 2>/dev/null || true
              fi
            fi
            ;;
          *)
            # DHCP mode: Ethernet asks for a lease of its own, and Wi-Fi goes on until it has one. The
            # lease of Wi-Fi is for another MAC address, and no client would renew it here. Only the
            # address that moved to Wi-Fi when the link was lost comes back: its client still runs.
            target_ip="$ETH_IP"
            if [ -z "$target_ip" ] && kill -0 $(cat "/var/run/udhcpc.$cur_eth.pid" 2>/dev/null) 2>/dev/null; then
              case "$cur_state" in ath0:wifi-fallback:*) target_ip="${cur_state##*:}" ;; esac
            fi
            if [ -n "$target_ip" ]; then
              migrate_to_ethernet "$cur_eth" "$target_ip" "$(effective_netmask "$cur_eth")" "$ETH_GATEWAY"
            else
              # Pure DHCP mode: one new client each time the link comes up. Without an answer it goes
              # on asking in the background.
              if [ -z "$eth_client" ] || ! kill -0 "$eth_client" 2>/dev/null; then
                kill -9 $(cat "/var/run/udhcpc.$cur_eth.pid" 2>/dev/null) 2>/dev/null || true
                start_udhcpc_eth "$cur_eth"
                eth_client=$(cat "/var/run/udhcpc.$cur_eth.pid" 2>/dev/null)
              fi
              for i in 1 2 3 4 5; do
                e_ip=$(ifconfig "$cur_eth" 2>/dev/null | grep 'inet addr' | awk -F: '{print $2}' | awk '{print $1}')
                [ -n "$e_ip" ] && break
                sleep 1
              done
              if [ -n "$e_ip" ]; then
                route del default dev ath0 2>/dev/null || true
                send_garp "$cur_eth" "$e_ip"
                echo 1 > /tmp/eth_conn_pipe 2>/dev/null || true
                echo "$cur_eth:ethernet:$e_ip" > "$STATE_FILE"
                log "Ethernet connected via DHCP: $cur_eth has IP $e_ip"
              else
                case "$cur_state" in ath0:*) monitor_wifi ;; esac
              fi
            fi
            ;;
        esac
      else
        # Carrier == 0 (Cable disconnected or switch powered down)
        eth_client=""
        case "$cur_state" in
          "$cur_eth:ethernet:"*)
            if eth_down_should_fail_over "$cur_eth"; then
              target_ip="${ETH_IP:-$canonical_ip}"
              if [ -n "$target_ip" ]; then
                migrate_to_wifi "$cur_eth" "$target_ip" "$(effective_netmask "$cur_eth")" "$ETH_GATEWAY"
              else
                ensure_wifi
                echo "ath0:wifi-fallback:" > "$STATE_FILE"
              fi
            fi
            # a single poll without carrier is no lost link: not even the pipe hears of it
            [ "$eth_down_polls" -lt 2 ] || echo 0 > /tmp/eth_conn_pipe 2>/dev/null || true
            ;;
          *)
            echo 0 > /tmp/eth_conn_pipe 2>/dev/null || true
            # If ETH_FALLBACK_WIFI=1 and static IP configured, ensure ath0 has the fallback IP
            target_ip="${ETH_IP:-$canonical_ip}"
            if [ "$ETH_FALLBACK_WIFI" = "1" ] && [ -n "$target_ip" ]; then
              cur_wifi_ip=$(ifconfig ath0 2>/dev/null | grep 'inet addr' | awk -F: '{print $2}' | awk '{print $1}')
              if [ "$cur_wifi_ip" != "$target_ip" ]; then
                log "Ethernet carrier 0: migrating ath0 ($cur_wifi_ip) to fallback IP $target_ip..."
                migrate_to_wifi "$cur_eth" "$target_ip" "$(effective_netmask "$cur_eth")" "$ETH_GATEWAY"
              fi
            fi
            # Wi-Fi active: verify default gateway route is present
            if ! route -n 2>/dev/null | grep -q '^0\.0\.0\.0'; then
              gw=$(get_current_gw)
              [ -z "$gw" ] && [ -n "$target_ip" ] && gw=$(echo "$target_ip" | sed 's/\.[0-9]*$/.1/')
              [ -n "$gw" ] && route add default gw "$gw" dev ath0 2>/dev/null || true
            fi
            monitor_wifi
            ;;
        esac
      fi
    else
      # cur_eth not detected on bus
      eth_down_polls=0
      eth_client=""
      cur_state=$(cat "$STATE_FILE" 2>/dev/null)
      case "$cur_state" in
        *:ethernet:*)
          log "Ethernet interface disappeared! Triggering Wi-Fi fallback..."
          ensure_wifi
          echo "ath0:wifi-fallback:" > "$STATE_FILE"
          ;;
        *)
          monitor_wifi
          ;;
      esac
    fi
    trial_check
  done
}

start_monitor() {
  stop_monitor
  run_monitor </dev/null >> "$LOG" 2>&1 &
  pid=$!
  echo "$pid" > /var/run/hub_net_monitor.pid
  log "Network monitor started (PID $pid)"
}

stop_monitor() {
  for pidfile in /var/run/hub_net_monitor.pid; do
    if [ -f "$pidfile" ]; then
      old_pid=$(cat "$pidfile" 2>/dev/null)
      if [ -n "$old_pid" ]; then
        kill -9 "$old_pid" 2>/dev/null || true
      fi
      rm -f "$pidfile"
    fi
  done
}
