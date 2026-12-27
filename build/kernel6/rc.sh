#!/bin/sh
# Boot script of the Linux 6.18 Hub system, started by its init (build/kernel6/init.c) as PID 1:
#   root file system boot  /etc/init.d/rcS of the overlay root (build/build_rootfs6.sh)
#   fallback boot          /cache/kernel6/rc.sh (the root partition holds no root file system of
#                          ours): rescue only, the dynamic tools need the root file system's libc
#
# It plays the part of the stock /etc/init.d/rcS: it gives the Harmony-NG scripts written for the
# stock kernel their environment (paths, tool names, the ath0 interface, ttyS0), loads the
# drivers, and sources /etc/init.d/rcS.local as rcS did. rcS.local starts wpa_supplicant,
# Bluetooth and init.sh (network_manager.sh, hub_daemon, hub_rf, hub_btstack, SSH). Without
# Harmony-NG installed it brings up Wi-Fi, USB network and SSH itself.
#
# /cache/kernel6/serial-console  present: keep the serial console, no Bluetooth or RF (shared UART / GPIO 15)
# harmony.serial=1 on the kernel command line: the same for this boot only, from U-Boot without
#                                writing flash ("setenv bootargs console=ttyATH0,115200
#                                harmony.serial=1" then "bootm 0x9f010000")
# Pair button held at boot for 5 s: factory reset (data and cache erased by init at the reboot).
#                                Not when U-Boot-NG booted the Hub: there Pair at power on starts
#                                fastboot (USB recovery) instead.

if grep -q '^overlay / overlay' /proc/mounts; then
    # root file system: everything at its place in the squashfs, the stock layout in the overlay
    ROOTFS=1
    B=/bin/busybox
    K=/usr/lib/kernel6          # its scripts
    T=/usr/lib/kernel6/bin      # its tools
else
    # fallback: a RAM root; the tools on the flash partitions. The data partition holds the
    # stock layout at its top, or in upper/ once a root file system booted (init.c moved it).
    ROOTFS=0
    D=/mnt/data
    [ -d /mnt/data/upper ] && D=/mnt/data/upper
    # the static rescue copy (init.c started this script with it): /cache/bin/busybox links to
    # the root file system's dynamic one after a root file system boot, and that is not here
    B=/cache/kernel6/busybox
    [ -x $B ] || B=/cache/bin/busybox
    K=/cache/kernel6
    T=$D/kernel6/bin
    # The RAM root has no /bin: the applets go there, so /bin/sh (the login shell in /etc/passwd)
    # and the default PATH work. (mkdir is not an ash builtin: use $B.)
    $B mkdir -p /bin /sbin /usr/bin /usr/sbin /usr/share/udhcpc /var/run /var/log /var/volatile/tmp /lib
    $B --install -s /bin
fi
# boot stage times, also in the kernel log (dmesg): the console is not read on a normal Hub
up() { echo "rc.sh: [$(cut -d' ' -f1 /proc/uptime) s] $*"; echo "rc.sh: $*" > /dev/kmsg 2>/dev/null; }
F=/cache/kernel6               # flags
# wait for a path, up to $2 tenths of a second (0.2 s steps: a driver's device shows up fast)
waitfor() { _n=0; while [ ! -e "$1" ] && [ $_n -lt $2 ]; do sleep 0.2; _n=$((_n + 2)); done; }
export PATH=/data/harmony/bin:/cache/bin:/usr/sbin:/usr/bin:/sbin:/bin
# Redirect output to console only if /dev/console is writable
if [ -c /dev/console ] && ( : > /dev/console ) 2>/dev/null; then
    exec > /dev/console 2>&1
fi
echo "rc.sh: $(uname -r), $([ $ROOTFS = 1 ] && echo 'root file system' || echo 'fallback') boot"
up "start"
SERIAL=0
[ -f $F/serial-console ] && SERIAL=1
grep -qw 'harmony.serial=1' /proc/cmdline && SERIAL=1
# The fallback boot is a shell on the serial console and nothing else: its user space beyond the
# static BusyBox (wpa_supplicant, dropbear, the BlueZ tools, Harmony-NG) links the root file
# system's C library, which it does not have, so no network or SSH comes up even with drivers
# (and once an update ran there are none: /cache/kernel6/modules goes). Bluetooth would only take
# the UART, and with it that shell, away.
[ $ROOTFS = 0 ] && SERIAL=1
# data and cache on a USB stick (usb_storage.sh): the port stays in host mode for it; with the
# stick missing at boot (init: usb-missing) the rescue, no Harmony-NG on the flash's old data
USBDATA=0
grep -q ' /usb ' /proc/mounts && USBDATA=1
RESCUE=0
[ -f $F/usb-missing ] && RESCUE=1

# --- the stock layout ---
if [ $ROOTFS = 1 ]; then
    mount -t tmpfs tmpfs /var/volatile
    mkdir -p /var/volatile/run /var/volatile/log /var/volatile/lock /var/volatile/tmp
    # Harmony-NG's scripts call /cache/bin/busybox and /data/harmony/bin/dropbearmulti, which
    # were its own static copies on the stock root: here the root file system's dynamic ones.
    # A static copy left from before moves to /cache/kernel6/busybox: the fallback boot
    # (build/kernel6/init.c) runs this script with it, and its initramfs has no /bin/busybox.
    mkdir -p /cache/bin /cache/kernel6
    # a copy of the next root file system that an update staged and never used (power cut or
    # kill -9 during the update, update.sh kernel6_fetch): up to 4 MB of flash
    rm -f /cache/kernel6/rootfs.sqfs.new
    # Hub programs an update staged for a crossing to another platform (update.sh platform_guard,
    # v4 -> v4-time64): they take their place here, before anything runs them, when they are
    # for this root file system's platform (/rom: no file in the overlay can hide it). Each is
    # copied beside its place and renamed over it, then dropped from the stage: a power cut
    # leaves whole files, and the next boot goes on. For another platform (the new root file
    # system was refused, init.c: rootfs.sqfs.failed) they never run: the old programs stay, and
    # the version they are is recorded again (also as the remote image's version, hub_rf offers
    # that one; and their development build mark), so the update is offered again. Not on a rescue
    # boot: /data is then the flash's old data, not the USB stick's the stage was made for (it
    # waits for the boot with the stick). stage.new: one an update did not finish. stage.old: the
    # stage of this root, set aside by an update cut before it put its own in place (update.sh
    # stage_commit): it is this root's again.
    S=/cache/kernel6/stage
    if [ $RESCUE = 0 ]; then
        rm -rf $S.new
        if [ -d $S.old ]; then
            if [ -d $S ]; then rm -rf $S.old; else mv -f $S.old $S; fi
        fi
    fi
    if [ $RESCUE = 0 ] && [ -d $S ]; then
        pf=$(cat /rom/etc/harmony/platform 2>/dev/null)
        [ -n "$pf" ] || pf=v4
        spf=$(cat $S/platform 2>/dev/null)
        if [ -n "$spf" ] && [ "$spf" = "$pf" ]; then
            ok=1
            for f in $S/bin/* $S/lib/*; do
                [ -f "$f" ] || continue
                d=/data/harmony/${f#$S/}
                mkdir -p "${d%/*}" && cp "$f" "$d.new" && chmod 755 "$d.new" && mv -f "$d.new" "$d" && rm -f "$f" ||
                    { ok=0; rm -f "$d.new"; }
            done
            if [ $ok = 1 ] && { echo "$pf" > /data/harmony/platform.new && mv -f /data/harmony/platform.new /data/harmony/platform; }; then
                rm -rf $S
                up "staged Hub programs for $pf installed"
            else
                up "staged Hub programs for $pf: not all installed (flash full?), again at the next boot"
            fi
        else
            v=$(cat $S/prev_version 2>/dev/null)
            # superseded: an update of the running platform replaced this pending crossing and
            # installed its own programs in place (update.sh apply_kernel6): its record is stale
            [ -e $S/superseded ] && v=""
            if [ -n "$v" ]; then
                for f in VERSION remote_ui.version; do
                    echo "$v" > /data/harmony/$f.new && mv -f /data/harmony/$f.new /data/harmony/$f
                done
                [ -f /etc/harmony_version ] && echo "$v" > /etc/harmony_version
                if [ -f $S/prev_installed_build ]; then
                    cp $S/prev_installed_build /data/harmony/installed_build.new &&
                        mv -f /data/harmony/installed_build.new /data/harmony/installed_build
                else
                    rm -f /data/harmony/installed_build
                fi
            fi
            rm -rf $S
            up "staged Hub programs for ${spf:-an unfinished update} not installed: this root file system is $pf${v:+ (version $v kept)}"
        fi
    fi
    if [ "$(readlink /cache/bin/busybox)" != /bin/busybox ]; then
        if [ -f /cache/bin/busybox ] && [ ! -L /cache/bin/busybox ] && [ ! -e /cache/kernel6/busybox ]; then
            mv /cache/bin/busybox /cache/kernel6/busybox
        fi
        ln -sf /bin/busybox /cache/bin/busybox
    fi
    # /cache/bin comes first in PATH: an applet link of an older BusyBox named modprobe would
    # hide /sbin/modprobe (modules.dep) and load the drivers without what they need
    for a in modprobe depmod; do [ -L /cache/bin/$a ] && rm -f /cache/bin/$a; done
    # the fallback boot runs its scripts from /cache/kernel6 (an OTA updates only this root, a
    # factory reset erases them): the root file system's copies when they differ
    for s in rc.sh udhcpc.sh modprobe.sh usb_gadget.sh; do
        cmp -s /usr/lib/kernel6/$s /cache/kernel6/$s 2>/dev/null ||
            { cp /usr/lib/kernel6/$s /cache/kernel6/$s.new && mv -f /cache/kernel6/$s.new /cache/kernel6/$s; }
    done
    if [ -d /data/harmony/bin ] && [ "$(readlink /data/harmony/bin/dropbearmulti)" != /usr/sbin/dropbearmulti ]; then
        ln -sf /usr/sbin/dropbearmulti /data/harmony/bin/dropbearmulti
    fi
else
    # The stock union root put the writable layer under /: its /data, /etc, /home (root's home is
    # /home/root) and /root are the paths every script and tool uses.
    for d in data etc home root; do
        [ -e /$d ] || ln -s $D/$d /$d
    done
    [ -e /lib/modules ] || ln -s $K/modules /lib/modules
    [ -e /lib/firmware ] || ln -s $D/kernel6/firmware /lib/firmware
fi
# Kernel module packages (docs/KERNEL_PACKAGES.md): the drivers this root file system leaves out
# (USB storage, USB Wi-Fi), downloaded on demand into /cache/kernel6/pkg/<kernel build>/<name>.
# Only those of this root file system's kernel build load (modprobe.sh); the ones of another
# build (an update put them there for the root file system it staged) go once that one is not
# pending any more: written, it is this root file system and its packages are $KP.
KB=""
KP=""
if [ $ROOTFS = 1 ]; then
    KB=$(cat $K/kpkg.build 2>/dev/null)
    [ -n "$KB" ] && KP=/cache/kernel6/pkg/$KB
    if [ ! -e /cache/kernel6/rootfs.sqfs ]; then
        for d in /cache/kernel6/pkg/*; do
            [ -d "$d" ] && [ "$d" != "$KP" ] && rm -rf "$d" && echo "rc.sh: kernel module packages of build ${d##*/} removed"
        done
    fi
fi
# 0 when package $1 can load: installed, or its modules are in this root file system
kpkg_ok() { ! grep -q "^$1 " $K/kpkg.index 2>/dev/null || { [ -n "$KP" ] && [ -f "$KP/$1/PACKAGE" ]; }; }
# kpkg_bg_install NAME...: one background run of update.sh kpkg-install for each, in turn (it does
# not wait for another one's lock), once a default route is up (at most 3 minutes), as the web
# API's job kernel_pkg (/tmp/kernel_pkg_running, .log, .rc: its state in GET /api/kernel-packages).
# It ends with the install: nothing stays resident.
kpkg_bg_install() {
    U=/data/harmony/update.sh
    [ -f $U ] && grep -q 'kpkg-install' $U || return 1
    cut -d. -f1 /proc/uptime > /tmp/kernel_pkg_running
    rm -f /tmp/kernel_pkg.rc
    (n=0
     while [ $n -lt 90 ] && ! ip route 2>/dev/null | grep -q '^default'; do sleep 2; n=$((n + 1)); done
     rc=0
     for p; do
         sh $U kpkg-install "$p" > /tmp/kernel_pkg.log 2>&1
         r=$?
         [ $r = 0 ] || { rc=$r; cp /tmp/kernel_pkg.log /tmp/kernel_pkg.failed; }
     done
     # one failed: the job ends with its code and log, also when a later one was installed
     [ $rc = 0 ] || mv -f /tmp/kernel_pkg.failed /tmp/kernel_pkg.log
     echo $rc > /tmp/kernel_pkg.rc
     rm -f /tmp/kernel_pkg_running) < /dev/null > /dev/null 2>&1 &
    return 0
}

ln -sf ttyATH0 /dev/ttyS0      # the stock name of the UART (Bluetooth)
mount -t devpts devpts /dev/pts 2>/dev/null || { mkdir -p /dev/pts && mount -t devpts devpts /dev/pts; }
hostname -F /etc/hostname 2>/dev/null || hostname HarmonyHub
ifconfig lo 127.0.0.1 up

# modprobe that follows modules.dep (BusyBox's small one loads by trial), also for the kernel
if [ $ROOTFS = 0 ]; then
    cp $K/modprobe.sh /sbin/modprobe && chmod 755 /sbin/modprobe
fi
echo /sbin/modprobe > /proc/sys/kernel/modprobe

# stock tool names: wpa_supplicant with the nl80211 driver (stock: athr), wlanconfig not needed
# (ath0 is the renamed wlan0), udhcpc's default script (in the root file system these exist)
if [ $ROOTFS = 0 ]; then
    printf '#!/bin/sh\nexec %s -D nl80211 "$@"\n' "$T/wpa_supplicant" > /usr/sbin/wpa_supplicant
    printf '#!/bin/sh\nexit 0\n' > /sbin/wlanconfig
    chmod 755 /usr/sbin/wpa_supplicant /sbin/wlanconfig
    ln -sf $T/wpa_cli /usr/sbin/wpa_cli
    ln -sf $K/udhcpc.sh /usr/share/udhcpc/default.script
fi
# The BlueZ tools under their stock names only without the serial console (rcS.local and
# init.sh run them on ttyS0). In the root file system the links are in the overlay: changed
# only when the mode changed.
for t in bccmd hciattach hciconfig; do
    if [ $SERIAL = 0 ]; then
        [ "$(readlink /usr/sbin/$t 2>/dev/null)" = "$T/$t" ] || ln -sf $T/$t /usr/sbin/$t || echo "rc.sh: failed to link $t"
    else
        [ -e /usr/sbin/$t ] && rm -f /usr/sbin/$t
    fi
done
skin=$(cat /data/harmony/skin 2>/dev/null)
[ -n "$skin" ] || skin=$($T/hub_util mfg skin 2>/dev/null)

up "layout done"
# --- drivers ---
# USB: device mode by default. The OTG ID pin is not wired and reads "host"; start_usb_eth.sh
# switches to host mode for USB Ethernet and sticks.
modprobe phy-ath79-usb
modprobe ci_hdrc_usb2
R=/sys/bus/platform/devices/1b000000.usb/ci_hdrc.0/role
waitfor $R 50
if [ "$skin" = 115 ]; then
    # The internal USB hub (GL850G) holds the IR port controller (STM32 "Moosehead", 046d:c12e),
    # which switches the IR outputs on (ir_i2s.c). At boot the hub often fails to enumerate (seen
    # at full speed, -EPROTO); a role cycle brings it up at 480 Mb/s (issue #827). Looked at as soon
    # as the controller is up (the failure is final ~5 s later), in the background: the boot does
    # not wait for it.
    (
        _pro_hub_up() { [ "$(cat /sys/bus/usb/devices/1-1/speed 2>/dev/null)" = 480 ]; }
        _pro_wait() { _n=0; while ! _pro_hub_up && [ $_n -lt 10 ]; do sleep 1; _n=$((_n + 1)); done; _pro_hub_up; }
        _try=0
        while ! _pro_wait && [ $_try -lt 3 ]; do
            _try=$((_try + 1))
            echo "rc.sh: Pro 2400: internal USB hub not up, role cycle $_try"
            echo gadget > $R 2>/dev/null
            sleep 2
            echo host > $R 2>/dev/null
        done
        if _pro_hub_up; then
            echo "rc.sh: Pro 2400: internal USB hub up"
        else
            echo "rc.sh: Pro 2400: internal USB hub did not come up: no IR outputs"
        fi
    ) &
fi
[ $USBDATA = 1 ] && echo host > /tmp/harmony_usb_port_mode   # init.sh: no USB device side
# The root file system's firmware first (regulatory.db for cfg80211, which loads it with the
# Wi-Fi driver) and the installed packages' (the USB Wi-Fi adapters' firmware: one path only, so
# links to both in RAM); /lib/firmware (the data partition: PSKEY files) stays the fallback
FW=/usr/lib/kernel6/firmware
if [ -n "$KP" ] && ls -d $KP/*/firmware > /dev/null 2>&1; then
    FW=/var/volatile/firmware
    mkdir -p $FW
    for e in /usr/lib/kernel6/firmware/* $KP/*/firmware/*; do
        [ -e "$e" ] && [ ! -e "$FW/${e##*/}" ] && ln -s "$e" "$FW/${e##*/}"
    done
fi
[ -f /usr/lib/kernel6/firmware/regulatory.db ] &&
    echo $FW > /sys/module/firmware_class/parameters/path

# USB Wi-Fi adapter (MediaTek MT7610U, MT7612U: mt76x0u, mt76x2u; Realtek RTL8821CU/8811CU,
# RTL8821AU/8811AU, RTL8812AU, RTL8812BU/8822BU: rtw88_8821cu, rtw88_8821au, rtw88_8812au,
# rtw88_8822bu), looked for only when turned on in the web UI (USB_WIFI_ADAPTER=1 in
# ethernet.conf; off by default, then the boot does not touch the USB port for it). One plugged
# in at boot is the Hub's Wi-Fi in place of the built-in radio (ath9k not loaded), under the same
# name ath0. The port stays in host mode for the boot then: no USB device side (Wi-Fi setup and
# network over USB), USB Ethernet and sticks through a USB hub. /tmp/harmony_wifi_adapter names
# its driver (network_manager.sh keeps host mode for it). Root file system boot only, and only
# with the usb-wifi package installed (drivers and firmware; without it the adapter's driver goes
# to /tmp/harmony_usb_wifi_pkg_missing for the web UI, and the built-in radio stays); the rescue
# keeps the built-in radio and the USB device side.
# The driver for a plugged-in adapter: the interfaces' modaliases against these drivers' aliases.
# Only the aliases of the same vendor and product id go through the glob match (theirs all name
# both): all of them took 0.8 s per pass on the Hub, these 0.3 s.
usb_wifi_driver() {
    for f in /sys/bus/usb/devices/*-[1-9]*:*/modalias; do
        [ -e "$f" ] || continue
        m=$(cat "$f")
        grep "^alias ${m%%d*}" "/lib/modules/$(uname -r)/modules.alias" |
            grep -e ' mt76x[02]u$' -e ' rtw88_88[0-9][0-9][abc]u$' | while read -r a pat d; do
                case "$m" in $pat) echo "$d"; break ;; esac
            done | grep . && return 0
    done
    return 1
}
# USB interfaces of plugged-in devices (the root hub's 1-0:1.0 not counted)
usb_interfaces() { ls -d /sys/bus/usb/devices/*-[1-9]*:* 2>/dev/null | wc -l; }
uptime_ds() { sed 's/^\([0-9]*\)\.\([0-9]\).*/\1\2/' /proc/uptime; }
WIFI_DRV=""
KPKG_BG=""   # packages to install in the background, in one job
if [ $ROOTFS = 1 ] && [ $RESCUE = 0 ] &&
   tr -d '\r"' < /data/harmony/ethernet.conf 2>/dev/null | grep -qx 'USB_WIFI_ADAPTER=1'; then
    if [ $USBDATA = 1 ]; then
        # host mode since init mounted the stick: the devices are there
        WIFI_DRV=$(usb_wifi_driver)
    else
        echo host > $R 2>/dev/null
        # A device shows up about 0.3 s after host mode, the ones behind a USB hub within 1.5 s
        # (seen on a Hub). The search ends at the adapter; with nothing on the port after 1.6 s
        # (a computer, a charger); when no new interface came for 1 s; at 6 s at the latest.
        t0=$(uptime_ds)
        last=0
        seen=$t0
        while :; do
            WIFI_DRV=$(usb_wifi_driver) && break
            now=$(uptime_ds)
            cnt=$(usb_interfaces)
            [ "$cnt" != "$last" ] && { last=$cnt; seen=$now; }
            [ "$cnt" = 0 ] && [ $((now - t0)) -ge 16 ] && break
            [ "$cnt" != 0 ] && [ $((now - seen)) -ge 10 ] && break
            [ $((now - t0)) -ge 60 ] && break
            sleep 0.2
        done
        up "USB Wi-Fi adapter search: ${WIFI_DRV:-none} ($(( $(uptime_ds) - t0 ))00 ms, $(usb_interfaces) USB interfaces)"
    fi
    rm -f /tmp/harmony_usb_wifi_pkg_missing
    if [ -n "$WIFI_DRV" ] && ! kpkg_ok usb-wifi; then
        echo "$WIFI_DRV" > /tmp/harmony_usb_wifi_pkg_missing
        up "USB Wi-Fi adapter ($WIFI_DRV): the usb-wifi package is not installed: built-in Wi-Fi, installing it (the adapter at the next restart)"
        KPKG_BG=usb-wifi
        WIFI_DRV=""
    fi
    if [ -n "$WIFI_DRV" ] && modprobe "$WIFI_DRV"; then
        waitfor /sys/class/net/wlan0 50   # after its firmware loaded
    fi
    if [ -n "$WIFI_DRV" ] && [ -e /sys/class/net/wlan0 ]; then
        # the built-in radio's MAC (mfg partition 0x1002, as the DTS gives it to ath9k): the Hub
        # keeps its DHCP address and reservation with the adapter
        n=$(sed -n 's/^mtd\([0-9]*\):.*"mfg"$/\1/p' /proc/mtd)
        mac=$(od -An -tx1 -j 4098 -N6 /dev/mtdblock$n 2>/dev/null | tr -s ' \n' '::' | sed 's/^://; s/:$//')
        case "$mac" in
            ??:??:??:??:??:??) ip link set wlan0 address "$mac" || echo "rc.sh: cannot set the adapter's MAC" ;;
        esac
        echo "$WIFI_DRV" > /tmp/harmony_wifi_adapter
        echo host > /tmp/harmony_usb_port_mode
        up "USB Wi-Fi adapter ($WIFI_DRV): the Hub's Wi-Fi, USB port in host mode"
    else
        [ -n "$WIFI_DRV" ] && up "USB Wi-Fi adapter ($WIFI_DRV) did not start: built-in Wi-Fi"
        WIFI_DRV=""
    fi
fi
# USB Bluetooth adapter: bt_adapters.json names an adapter besides "default" (docs/API.md 6.10).
# The port stays in host mode for the boot, as for a USB Wi-Fi adapter (no USB device side;
# /tmp/harmony_bt_adapter tells network_manager.sh), and btusb comes from the usb-bluetooth
# package (installed in the background when it is missing: the adapter at the next restart).
# Not with Bluetooth turned off (bt_disabled.conf). Root file system boot only; init.sh starts each
# adapter's hub_btstack.
BT_USB=0
rm -f /tmp/harmony_usb_bt_pkg_missing
if [ $ROOTFS = 1 ] && [ $RESCUE = 0 ] && [ ! -f /data/harmony/bt_disabled.conf ] &&
   grep -o '"id"[[:space:]]*:[[:space:]]*"[a-z0-9]*"' /data/harmony/config/bt_adapters.json 2>/dev/null |
   grep -qv '"default"'; then
    if ! kpkg_ok usb-bluetooth; then
        up "USB Bluetooth adapter: the usb-bluetooth package is not installed: installing it (the adapter at the next restart)"
        echo btusb > /tmp/harmony_usb_bt_pkg_missing
        KPKG_BG="$KPKG_BG usb-bluetooth"
    else
        [ $USBDATA = 1 ] || [ -n "$WIFI_DRV" ] || echo host > $R 2>/dev/null
        if modprobe btusb; then
            BT_USB=1
            echo btusb > /tmp/harmony_bt_adapter
            echo host > /tmp/harmony_usb_port_mode
            up "USB Bluetooth adapter: btusb loaded, USB port in host mode"
        else
            up "USB Bluetooth adapter: btusb did not load"
        fi
    fi
fi
# shellcheck disable=SC2086
[ -n "$KPKG_BG" ] && kpkg_bg_install $KPKG_BG
if [ $USBDATA = 0 ] && [ -z "$WIFI_DRV" ] && [ $BT_USB = 0 ] && [ "$skin" != 115 ]; then
    echo gadget > $R 2>/dev/null || echo "rc.sh: cannot set the USB role"
fi

up "USB drivers"
# Wi-Fi: the USB adapter or ath9k; its interface gets the stock name ath0
if [ -n "$WIFI_DRV" ] || modprobe ath9k; then
    waitfor /sys/class/net/wlan0 50
    ip link set wlan0 name ath0 || echo "rc.sh: cannot rename wlan0"
else
    echo "rc.sh: no Wi-Fi driver"
fi

up "Wi-Fi driver"
# Hub hardware with the stock interfaces (build/kernel6/drivers): Pair button and light
# (input0), RF (/dev/rfspi), IR (/dev/i2s). harmony_pimento first: it disables JTAG, whose pins
# are the RF ready line and chip select and the Pair button.
for m in harmony_pimento evdev harmony_cc2544 harmony_i2s harmony_bootstate; do
    if [ "$m" = harmony_cc2544 ] && [ $SERIAL = 1 ]; then
        echo "rc.sh: skipping harmony_cc2544 on serial console (keeps GPIO 15 / UART RX free)"
        continue
    fi
    modprobe $m || echo "rc.sh: $m did not load"
done

# The light (docs/HUB_LED.md): green flashing slowly while the system starts, until hub_daemon
# shows the led_mode colour. Dark before this point (the driver was not loaded).
echo 12 > /sys/class/input/input0/led 2>/dev/null

# Factory reset: the Pair button (harmony_pimento's button attribute) held from power on until
# here and for 5 s more. The light flashes red fast, init erases the data partition at the
# reboot. Not under U-Boot-NG (its partition in /proc/mtd): Pair at power on is its fastboot,
# and a press that only starts during the boot must not wipe the Hub.
pressed() { [ "$(cat /sys/class/input/input0/button 2>/dev/null)" = 1 ]; }
UBOOTNG=0
grep -q '"u-boot-ng"' /proc/mtd 2>/dev/null && UBOOTNG=1
# booted from a USB stick by U-Boot-NG (its flash partitions read-only, no "u-boot-ng" among them)
grep -q 'harmony.usb=' /proc/cmdline && UBOOTNG=1
if [ $UBOOTNG = 0 ] && pressed; then
    i=0
    while [ $i -lt 10 ] && pressed; do sleep 0.5; i=$((i + 1)); done
    if [ $i = 10 ]; then
        echo "rc.sh: Pair button held: factory reset"
        echo 2 > /sys/class/input/input0/led
        touch $F/factory-reset
        sync
        sleep 2
        echo b > /proc/sysrq-trigger
    fi
fi

# Hub Pro 2400 (skin 115) Ethernet: the AR9331 MACs and the internal switch (DSA). The stock
# kernel showed the jack as eth1; here eth1 is a bridge of the switch ports and eth0, so it has
# a link whichever port the jack is on, and network_manager.sh keeps using eth1. bridge (and the
# switch drivers) need ipv6's symbols: modprobe.sh loads it with disable=1 unless a plugin needs
# IPv6 (/data/harmony/ipv6), so a Pro 2400 gets IPv6 for a plugin only from the next boot.
if [ "$skin" = 115 ]; then
    if modprobe ag71xx && modprobe tag_ar9331 && modprobe ar9331 && modprobe bridge; then
        waitfor /sys/class/net/lan0 50
        ip link set eth1 name ethsw && ip link set ethsw up
        brctl addbr eth1
        for p in eth0 lan0 lan1 lan2 lan3; do
            [ -e /sys/class/net/$p ] && brctl addif eth1 $p && ip link set $p up
        done
        # Use eth0's mfg@6 MAC for bridge eth1 unless locally administered (erased 0x6 -> ath0 + 1)
        _eth_mac=$(cat /sys/class/net/eth0/address 2>/dev/null)
        case "$_eth_mac" in
            ?[2367abef]:*)
                _wmac=$(cat /sys/class/net/ath0/address 2>/dev/null)
                if [ -n "$_wmac" ]; then
                    _last=$((0x${_wmac##*:} + 1))
                    _eth_mac=$(printf '%s:%02x' "${_wmac%:*}" "$((_last & 0xff))")
                fi
                ;;
        esac
        [ -n "$_eth_mac" ] && ip link set eth1 address "$_eth_mac"
    fi
fi

up "Hub drivers, factory reset check, Pro Ethernet"
# Bluetooth: the CSR8811 is on the only UART, also the serial console. rcS.local/init.sh load
# its PSKEYs and attach it (bccmd, hciattach on ttyS0); keep the kernel off the UART.
if [ $SERIAL = 0 ]; then
    modprobe hci_uart
    echo "rc.sh: Bluetooth takes the UART; console output from here on in /tmp/rc.log"
    # stdin too: PID 1 holding /dev/console (the UART) kept the tty open after hciattach ended,
    # so its line discipline (N_HCI) stayed and every later bccmd (ps5-wake, the init.sh
    # re-attach) talked to the kernel's BCSP instead of the chip ("Initialization timed out")
    exec < /dev/null > /tmp/rc.log 2>&1
    dmesg -n 1
fi

# --- the system ---
# syslogd logs system messages into a ring buffer (read with logread). 64 KB on 32 MB Hubs, 256 KB on 64 MB.
# Kernel messages remain in dmesg ring buffer (and ramoops); omitting klogd saves ~1.0 MB RSS.
_mem_kb=$(sed -n 's/^MemTotal: *\([0-9]*\) kB/\1/p' /proc/meminfo 2>/dev/null)
if [ "${_mem_kb:-0}" -lt 40000 ] 2>/dev/null; then
    syslogd -C64
else
    syslogd -C256
fi
# Hardware watchdog (ath79_wdt, at most about 21 s): the kernel restarts the Hub when nothing
# feeds it for 15 s, after a hang that stops the scheduler. A panic restarts it after 5 s
# (CONFIG_PANIC_TIMEOUT). Killed, the Hub restarts 15 s later: it runs as "busybox", because
# Harmony-NG scripts before the 6.18 system (rcS.local, init.sh) "killall -9 watchdog" (the stock
# one), which restarted the Hub over and over after an update of the system alone.
[ -c /dev/watchdog ] && $B watchdog -T 15 -t 5 /dev/watchdog
# Crash records of the last warm reset (pstore/ramoops, DTS reserved-memory): the kernel log up
# to the reset (console-ramoops-0) and oops/panic dumps (dmesg-ramoops-N) go to flash, the five
# newest kept; then the RAM copies are cleared
mkdir -p /sys/fs/pstore
if mount -t pstore pstore /sys/fs/pstore 2>/dev/null && [ -n "$(ls /sys/fs/pstore 2>/dev/null)" ] &&
   [ -d /data/harmony ]; then
    C=/data/harmony/crashlogs
    mkdir -p $C
    n=$(($(cat $C/.next 2>/dev/null || echo 0) + 1))
    for f in /sys/fs/pstore/*; do
        cp "$f" "$C/$n-${f##*/}.txt" && rm -f "$f"
    done
    echo $n > $C/.next
    rm -f $C/$((n - 5))-*.txt
    echo "rc.sh: crash records of the last reset saved as $C/$n-*.txt"
fi
echo 1 > /proc/sys/vm/overcommit_memory
echo 0 > /proc/sys/vm/page-cluster 2>/dev/null || true
echo 150 > /proc/sys/vm/vfs_cache_pressure 2>/dev/null || true
echo 32768 > /proc/sys/net/core/rmem_default 2>/dev/null || true
echo 32768 > /proc/sys/net/core/wmem_default 2>/dev/null || true
echo "4096 32768 131072" > /proc/sys/net/ipv4/tcp_rmem 2>/dev/null || true
echo "4096 16384 131072" > /proc/sys/net/ipv4/tcp_wmem 2>/dev/null || true
# zram swap: a quarter of the RAM (16 MB on a 64 MB Hub, 8 MB on a 32 MB one), LZ4. A safety
# margin for peaks (icons, plugin unpacks in /tmp, Bluetooth with several plugins), not room to
# run more: low swappiness, so pages go there only under memory pressure. GET /api/system-info
# shows how much is in use (swap_total_kb, swap_free_kb).
Z=/sys/block/zram0
if [ -e $Z ] || modprobe zram 2>/dev/null; then
    mem=$(sed -n 's/^MemTotal: *\([0-9]*\) kB/\1/p' /proc/meminfo)
    echo lz4 > $Z/comp_algorithm 2>/dev/null
    if echo "$((mem / 4))K" > $Z/disksize && mkswap /dev/zram0 > /dev/null && swapon -p 100 /dev/zram0; then
        if [ "${mem:-0}" -lt 40000 ] 2>/dev/null; then
            echo 60 > /proc/sys/vm/swappiness
        else
            echo 20 > /proc/sys/vm/swappiness
        fi
    else
        echo "rc.sh: no zram swap"
    fi
fi

up "syslog, watchdog, crash records, zram"
# USB device side (usb_gadget.sh): the HID device of the stock USB Wi-Fi setup (046D:C129,
# relayed to hub_util usbwifi by hub_util usbhid) and a network to the PC (CDC NCM): the Hub is
# 192.168.7.1 and gives the PC 192.168.7.2. The network interface is renamed usb0 -> gadget0:
# network_manager.sh takes usb* for a USB Ethernet adapter. start_usb_eth.sh takes all of it
# down for host mode.
if [ "$skin" = 115 ]; then
    echo none > /tmp/harmony_usb_port_mode
    echo "rc.sh: Pro 2400 (skin 115): skipping USB gadget"
elif [ $USBDATA = 0 ] && [ -z "$WIFI_DRV" ] && [ $BT_USB = 0 ] && HUB_UTIL=$T/hub_util sh $K/usb_gadget.sh start; then
    :
else
    echo "rc.sh: no USB device side"
fi

[ $RESCUE = 1 ] && echo "rc.sh: the USB stick with the Hub's data is missing: rescue (no Harmony-NG)"
# The stick could not mount because the usb-storage package of this root file system's kernel
# build is not on flash (usb_storage.sh boot: usb-pkg-missing; after an update by an update.sh
# that did not know packages). It is fetched once the Wi-Fi is up, and the Hub restarts onto the
# stick; when that fails the Hub stays in the rescue. With the root image's own update.sh and
# hub_util: the flash's Harmony-NG is the copy from the day the data moved to the stick, which may
# be older than the packages.
if [ $RESCUE = 1 ] && [ $ROOTFS = 1 ] && [ -n "$KB" ] && [ "$(cat $F/usb-pkg-missing 2>/dev/null)" = "$KB" ]; then
    echo "rc.sh: the usb-storage package of this system (build $KB) is missing: fetching it"
    (n=0
     while [ $n -lt 90 ] && ! ip route 2>/dev/null | grep -q '^default'; do sleep 2; n=$((n + 1)); done
     HARMONY_HUB_UTIL=$T/hub_util sh $K/update.sh kpkg-install usb-storage > /tmp/kpkg_rescue.log 2>&1
     rc=$?
     if [ $rc = 0 ] && [ -f "$KP/usb-storage/PACKAGE" ]; then
         echo "rc.sh: usb-storage package installed: restarting onto the stick" > /dev/kmsg
         sync
         sleep 2
         echo b > /proc/sysrq-trigger
     elif [ $rc = 4 ]; then
         # the update source holds a newer system: the update brings its usb-storage package
         # (required with the data on a stick) and restarts onto it
         echo "rc.sh: the usb-storage package comes with a newer system: updating" > /dev/kmsg
         HARMONY_HUB_UTIL=$T/hub_util sh $K/update.sh apply >> /tmp/kpkg_rescue.log 2>&1 ||
             echo "rc.sh: that update was not installed (/tmp/kpkg_rescue.log): tools/install_kernel6.py installs a release from a PC" > /dev/kmsg
     else
         echo "rc.sh: the usb-storage package could not be installed (/tmp/kpkg_rescue.log): tools/install_kernel6.py does it from a PC" > /dev/kmsg
     fi) &
fi
up "USB device side"
_dropbear_auth_flags() {
    _has_key=0
    for _ak in /home/root/.ssh/authorized_keys /root/.ssh/authorized_keys /etc/dropbear/authorized_keys /data/dropbear/authorized_keys; do
        [ -f "$_ak" ] || continue
        if tr -d '\r' < "$_ak" 2>/dev/null |
           grep -v '^[[:blank:]]*#' |
           grep -q '^\([[:blank:]]*\([^[:blank:]"]\|"[^"]*"\)\{1,\}[[:blank:]]\)\{0,1\}\(ssh-ed25519\|ssh-rsa\|ecdsa-sha2-nistp256\|ecdsa-sha2-nistp384\|ecdsa-sha2-nistp521\|sk-ssh-ed25519@openssh\.com\|sk-ecdsa-sha2-nistp256@openssh\.com\)[[:blank:]]\{1,\}[A-Za-z0-9+/]\{16,\}=\{0,2\}\([[:blank:]]\|$\)'; then
            _has_key=1
            break
        fi
    done
    if [ "$_has_key" = 1 ]; then
        $T/hub_util mfg clear-root-pw 2>/dev/null || true
        echo "-s -g"
    elif $T/hub_util mfg set-root-pw 2>/dev/null; then
        echo ""
    else
        echo "-s -g"
    fi
}
if [ -f /etc/init.d/rcS.local ] && [ $RESCUE = 0 ]; then
    # As the stock rcS: source rcS.local (in a subshell: its emergency branch ends in exit, and
    # PID 1 must not exit), then start /usr/sbin/dropbear, which rcS.local set up.
    load_modules() { :; }   # the stock rcS function: the drivers are loaded above
    ( . /etc/init.d/rcS.local )
    _ssh_flags=$(_dropbear_auth_flags)
    # 0.0.0.0:22: Dropbear's default listens on [::] too once IPv6 is loaded (a plugin needs it),
    # and the password login of a Hub without a key would then be on its global address
    [ -x /usr/sbin/dropbear ] && /usr/sbin/dropbear -p 0.0.0.0:22 $_ssh_flags -K 300 -R
else
    # no Harmony-NG: Wi-Fi with the stock configuration, USB Wi-Fi/SSH setup, and SSH. The light
    # flashes red slowly (hub_led.h HUB_LED_FAILED): nothing will set the led_mode colour. The first
    # start after the switch from stock (the mark of tools/install_kernel6.py, for this start only):
    # red and green take turns (HUB_LED_WORKING), the deploy follows.
    _led=3
    [ $RESCUE = 0 ] && [ -f $F/installing ] && _led=15
    rm -f $F/installing
    echo $_led > /sys/class/input/input0/led 2>/dev/null
    if [ $ROOTFS = 1 ] && [ $USBDATA = 0 ] && [ -z "$WIFI_DRV" ] && [ "$skin" != 115 ] && [ -x "$T/hub_util" ]; then
        (while [ $RESCUE = 1 ] || [ ! -f /etc/init.d/rcS.local ]; do "$T/hub_util" usbwifi >> /tmp/usbwifi.log 2>&1; sleep 2; done) &
    fi
    mkdir -p /var/run/wpa_supplicant /etc/dropbear
    /usr/sbin/wpa_supplicant -B -i ath0 -c /etc/wpa_supplicant.conf
    udhcpc -b -i ath0 -p /var/run/udhcpc.ath0.pid -x hostname:HarmonyHub
    # Pro 2400: also its Ethernet (the bridge eth1 built above), or an Ethernet-only Pro is on no
    # network after the first 6.18 boot or a factory reset, and the deploy can't reach it (#758).
    # Same pid file as network_manager.sh, which stops this client when it takes over eth1.
    if [ "$skin" = 115 ] && [ -e /sys/class/net/eth1 ]; then
        ip link set eth1 up
        udhcpc -b -i eth1 -p /var/run/udhcpc.eth1.pid -x hostname:HarmonyHub
    fi
    _ssh_flags=$(_dropbear_auth_flags)
    for d in /usr/sbin/dropbearmulti /data/harmony/bin/dropbearmulti; do
        [ -x $d ] && { $d dropbear -p 0.0.0.0:22 $_ssh_flags -K 300 -R; break; }
    done
fi

# A healthy boot (the network and SSH are up): U-Boot-NG's boot count starts over. Seven starts
# in a row that never get here make it start fastboot instead (harmony_bootstate).
echo 0 > /sys/devices/platform/bootstate/count 2>/dev/null
up "done (rcS.local returned)"
if [ $SERIAL = 1 ]; then
    # Only plain sh: the BusyBox on a Hub's /cache may lack setsid and cttyhack. The sleep keeps
    # any failure from spinning.
    while true; do
        $B sh < /dev/console > /dev/console 2>&1
        sleep 1
    done
fi
# PID 1 must not exit
while true; do
    sleep 3600
done
