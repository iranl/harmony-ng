# Hub network services and Hub shell scripts (network, update, maintenance)

# Wi-Fi values written as typed, checked before use, one Wi-Fi test at a time (wifi_config.c)
build_test -Wall -O2 -pthread -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_wpa_conf" "$SCRIPT_DIR/test_wpa_conf.c" \
    "$REPO_ROOT/payload/source/hub_network_util.c" "$REPO_ROOT/payload/source/wifi_config.c" "$REPO_ROOT/payload/source/cJSON.c" -ldl -lm && "$BUILD_DIR/test_wpa_conf"
# Wi-Fi and static Ethernet settings the Hub cannot use get 400 (daemon on a private mock root, port 9143)
python3 "$SCRIPT_DIR/test_network_settings_api.py"
python3 "$SCRIPT_DIR/test_usb_storage.py"
python3 "$SCRIPT_DIR/test_kernel_packages.py"
# network_manager.sh: Ethernet settings read, DNS list, wpa_supplicant configuration file
python3 "$SCRIPT_DIR/test_network_manager_sh.py"
# mDNS and SSDP answer unicast queries only from senders on the Hub's own links
build_test -Wall -O2 -pthread -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_net_source_local" "$SCRIPT_DIR/test_net_source_local.c" \
    "$REPO_ROOT/payload/source/hub_network_util.c" "$REPO_ROOT/payload/source/wifi_config.c" "$REPO_ROOT/payload/source/cJSON.c" -lm && "$BUILD_DIR/test_net_source_local"
# The USB Ethernet interface the API reports: a USB adapter left as eth0 (relative sysfs links)
build_test -Wall -O2 -DNET_SYSFS="\"$BUILD_DIR/usb_eth_sysfs/class/net\"" -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_usb_eth_ifname" "$SCRIPT_DIR/test_usb_eth_ifname.c"     "$REPO_ROOT/payload/source/hub_network_util.c" "$REPO_ROOT/payload/source/wifi_config.c" "$REPO_ROOT/payload/source/cJSON.c" -ldl -lm && "$BUILD_DIR/test_usb_eth_ifname"
# update.sh: the token is one header argument, one apply at a time (sandbox, stub busybox)
python3 "$SCRIPT_DIR/test_update_sh.py"
# releases shown but installed with the bundle only (another major version, release.json), the beta channel
python3 "$SCRIPT_DIR/test_update_channel_notice.py"
# update-apply refused while one runs (409), update-check writes only on change (port 9145)
python3 "$SCRIPT_DIR/test_update_api_once.py"
# a host build's release revision (x.y.z-N): update-check and update-status compare it (port 9156)
python3 "$SCRIPT_DIR/test_update_api_revision.py"
# factory_reset.sh: supervisors stopped, sync and read-only remount before the reset
python3 "$SCRIPT_DIR/test_factory_reset_sh.py"
# init.sh: profile files, dropbear wrapper and links rewritten only when they change
python3 "$SCRIPT_DIR/test_init_flash_writes.py"
python3 "$SCRIPT_DIR/test_start_usb_eth_kernel6.py"
# the 6.18 system's modprobe (also the kernel's on-demand loader: a slow miss stalled Wi-Fi)
python3 "$SCRIPT_DIR/test_modprobe_sh.py"
python3 "$SCRIPT_DIR/test_usb_hid_relay.py"
# init.sh: the network boot runs once per boot; a restart keeps the network, replaces its monitor
python3 "$SCRIPT_DIR/test_init_network_once.py"
# hub_util CLI tests (subcommands validated; standalone mknod and eth_fix removed)
python3 "$SCRIPT_DIR/test_hub_util_cli.py"
# Hostname sanitization for SSH and DHCP leases (net_sanitize_hostname)
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_hostname" "$SCRIPT_DIR/test_hostname.c" \
    "$REPO_ROOT/payload/source/hub_network_util.c" "$REPO_ROOT/payload/source/wifi_config.c" "$REPO_ROOT/payload/source/cJSON.c" -lm && "$BUILD_DIR/test_hostname"
