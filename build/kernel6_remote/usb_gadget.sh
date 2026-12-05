#!/bin/sh
# usb_gadget.sh start|stop: the remote's USB network on the Linux 6.18 system (configfs), in
# place of the stock /usr/bin/usbeth. Same identity as stock (RNDIS, 0525:A4A2), so the driver
# tools/setup_remote_driver.ps1 installed still binds; the remote is 192.168.2.1 and a DHCP
# server gives the PC 192.168.2.2 (a PC set to that static address works too). The Microsoft OS
# descriptor lets Windows 10 and newer bind its own RNDIS driver without that tool.
G=/sys/kernel/config/usb_gadget/remote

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
        echo RNDIS > functions/rndis.usb0/os_desc/interface.rndis/compatible_id
        echo 5162001 > functions/rndis.usb0/os_desc/interface.rndis/sub_compatible_id

        mkdir -p configs/c.1/strings/0x409
        echo RNDIS > configs/c.1/strings/0x409/configuration
        echo 500 > configs/c.1/MaxPower
        ln -s functions/rndis.usb0 configs/c.1/
        ln -s configs/c.1 os_desc/
    fi
    ls /sys/class/udc > $G/UDC || exit 1
    ifconfig usb0 192.168.2.1 netmask 255.255.255.0 up || exit 1
    printf 'start 192.168.2.2\nend 192.168.2.2\ninterface usb0\nlease_file /tmp/udhcpd.leases\npidfile /var/run/udhcpd.usb0.pid\noption subnet 255.255.255.0\n' > /tmp/udhcpd.conf
    touch /tmp/udhcpd.leases
    mkdir -p /var/run
    kill "$(cat /var/run/udhcpd.usb0.pid 2>/dev/null)" 2>/dev/null
    udhcpd /tmp/udhcpd.conf
    ;;
stop)
    kill "$(cat /var/run/udhcpd.usb0.pid 2>/dev/null)" 2>/dev/null
    [ -d $G ] || exit 0
    echo "" > $G/UDC 2>/dev/null
    # configfs: links, then configs, functions and strings, then the gadget
    rm -f $G/os_desc/c.1 $G/configs/c.1/rndis.usb0
    rmdir $G/configs/c.1/strings/0x409 $G/configs/c.1 $G/functions/rndis.usb0 \
        $G/strings/0x409 $G 2>/dev/null
    ;;
*)
    echo "usage: $0 start|stop" >&2
    exit 2
    ;;
esac
