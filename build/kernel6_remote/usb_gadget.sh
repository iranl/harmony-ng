#!/bin/sh
# usb_gadget.sh start|stop: the remote's USB network on the Linux 6.18 system (configfs), in
# place of the stock /usr/bin/usbeth. Same identity as stock (0525:A4A2) and dual-configuration
# layout as g_ether:
#   configs/c.1  RNDIS + MS OS descriptor (Windows 10/11 and tools/setup_remote_driver.ps1)
#   configs/c.2  CDC Ethernet (ECM)       (macOS and Linux)
# The remote is 192.168.2.1 on whichever configuration the host selects, and udhcpd gives the PC
# 192.168.2.2 (a PC set to that static address works too).
G=/sys/kernel/config/usb_gadget/remote

# udhcpd_alive PID IFACE: PID is a udhcpd that still runs, for IFACE. A stale pid file may name
# another program now, or another interface's udhcpd, and a killed udhcpd can stay a while as a
# zombie, which keeps its /proc entry and name.
udhcpd_alive() {
    [ -n "$1" ] && [ "$(cat "/proc/$1/comm" 2>/dev/null)" = udhcpd ] &&
        ! grep -q '^State:[[:space:]]*Z' "/proc/$1/status" 2>/dev/null &&
        tr '\0' ' ' 2>/dev/null < "/proc/$1/cmdline" | grep -q "udhcpd\.$2\.conf"
}

# udhcpd_end PID IFACE: stops it and waits until it is gone; one that is still there after 1 s
# gets SIGKILL. An exiting udhcpd deletes its pid file, and would then take a new one's pid with it.
# After 2 s it goes on anyway (a process stuck in the kernel), so the caller never hangs here.
udhcpd_end() {
    kill "$1" 2>/dev/null
    n=0
    while udhcpd_alive "$1" "$2" && [ $n -lt 10 ]; do
        [ $n = 5 ] && kill -9 "$1" 2>/dev/null
        sleep 0.2
        n=$((n + 1))
    done
}

case "$1" in
start)
    grep -q ' /sys/kernel/config ' /proc/mounts || mount -t configfs none /sys/kernel/config || exit 1
    if [ ! -d $G ]; then
        mkdir -p $G && cd $G || exit 1
        echo 0x0525 > idVendor
        echo 0xa4a2 > idProduct
        echo 0x0200 > bcdUSB
        echo 0x02 > bDeviceClass
        mkdir -p strings/0x409
        echo Logitech > strings/0x409/manufacturer
        echo "Harmony Remote" > strings/0x409/product

        echo 1 > os_desc/use
        echo 0xcd > os_desc/b_vendor_code
        echo MSFT100 > os_desc/qw_sign

        mkdir -p functions/rndis.usb0
        echo 02:4c:6f:67:69:01 > functions/rndis.usb0/dev_addr
        echo 02:4c:6f:67:69:02 > functions/rndis.usb0/host_addr
        echo RNDIS > functions/rndis.usb0/os_desc/interface.rndis/compatible_id
        echo 5162001 > functions/rndis.usb0/os_desc/interface.rndis/sub_compatible_id

        mkdir -p configs/c.1/strings/0x409
        echo RNDIS > configs/c.1/strings/0x409/configuration
        echo 500 > configs/c.1/MaxPower
        ln -s functions/rndis.usb0 configs/c.1/
        ln -s configs/c.1 os_desc/

        mkdir -p functions/ecm.usb0
        echo 02:4c:6f:67:69:03 > functions/ecm.usb0/dev_addr
        echo 02:4c:6f:67:69:04 > functions/ecm.usb0/host_addr
        mkdir -p configs/c.2/strings/0x409
        echo "CDC Ethernet (ECM)" > configs/c.2/strings/0x409/configuration
        echo 500 > configs/c.2/MaxPower
        ln -s functions/ecm.usb0 configs/c.2/
    fi
    # bound=1: the gadget was bound here, so its network interfaces are new
    bound=0
    if ! grep -q '[^[:space:]]' "$G/UDC" 2>/dev/null; then
        ls /sys/class/udc > $G/UDC || exit 1
        bound=1
    fi

    ifaces=""
    for f in $G/functions/rndis.usb0 $G/functions/ecm.usb0; do
        if [ -r "$f/ifname" ]; then
            iface=$(cat "$f/ifname")
            [ -n "$iface" ] && ifaces="$ifaces $iface"
        fi
    done
    [ -n "$ifaces" ] || ifaces=usb0

    # Both functions create a netdev, but only the host-selected configuration has carrier.
    # Ignore routes on the inactive interface so replies always leave via the active link.
    echo 1 > /proc/sys/net/ipv4/conf/all/ignore_routes_with_linkdown 2>/dev/null || true
    mkdir -p /var/run
    for iface in $ifaces; do
        echo 1 > "/proc/sys/net/ipv4/conf/$iface/ignore_routes_with_linkdown" 2>/dev/null || true
        ifconfig "$iface" 192.168.2.1 netmask 255.255.255.0 up || exit 1
        conf="/tmp/udhcpd.$iface.conf"
        pid="/var/run/udhcpd.$iface.pid"
        leases="/tmp/udhcpd.$iface.leases"
        touch "$leases"
        printf 'start 192.168.2.2\nend 192.168.2.2\ninterface %s\nlease_file %s\npidfile %s\noption subnet 255.255.255.0\n' \
            "$iface" "$leases" "$pid" > "$conf"
        # A udhcpd that still serves this interface stays. On new interfaces the old one serves
        # nothing: it goes before the new one starts.
        old=$(cat "$pid" 2>/dev/null)
        if udhcpd_alive "$old" "$iface"; then
            [ $bound = 0 ] && continue
            udhcpd_end "$old" "$iface"
        fi
        udhcpd "$conf"
    done
    ;;
stop)
    for pid in /var/run/udhcpd.*.pid; do
        old=$(cat "$pid" 2>/dev/null)
        iface=${pid##*/udhcpd.}
        udhcpd_alive "$old" "${iface%.pid}" && kill "$old" 2>/dev/null
    done
    [ -d $G ] || exit 0
    echo "" > $G/UDC 2>/dev/null
    # configfs: links, then configs, functions and strings, then the gadget
    rm -f $G/os_desc/c.1 $G/configs/c.1/rndis.usb0 $G/configs/c.2/ecm.usb0
    rmdir $G/configs/c.1/strings/0x409 $G/configs/c.1 \
        $G/configs/c.2/strings/0x409 $G/configs/c.2 \
        $G/functions/rndis.usb0 $G/functions/ecm.usb0 \
        $G/strings/0x409 $G 2>/dev/null
    ;;
*)
    echo "usage: $0 start|stop" >&2
    exit 2
    ;;
esac
