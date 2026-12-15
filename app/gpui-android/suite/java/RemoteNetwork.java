package io.github.avias8.harmonyng.android;

import android.content.Context;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbManager;
import android.net.ConnectivityManager;
import android.net.LinkAddress;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;

/** Read only. Never request network changes, enumerate Wi-Fi peers, or use the
 * default network to reach the USB-only address. */
final class RemoteNetwork {
    private static boolean candidate(UsbDevice d) {
        int id = (d.getVendorId() << 16) | d.getProductId();
        // Same gadget IDs as tools/usb_state.py. Identity still has to come
        // from the owner-authenticated remote, not from USB descriptors.
        return id == 0x0525a4a2 || id == 0x050d010d || id == 0x046dc12b || id == 0x046dc132;
    }

    @SuppressWarnings("deprecation") // A point-in-time snapshot for each explicit check.
    static String inspect(Context context) {
        UsbManager usb = context.getSystemService(UsbManager.class);
        ConnectivityManager cm = context.getSystemService(ConnectivityManager.class);
        if (usb == null || cm == null) return "driver";
        UsbDevice device = null;
        for (UsbDevice d : usb.getDeviceList().values()) {
            if (!candidate(d)) continue;
            if (device != null) return "multiple";
            device = d;
        }
        if (device == null) return "usb";
        String found = null;
        for (Network network : cm.getAllNetworks()) {
            LinkProperties properties = cm.getLinkProperties(network);
            NetworkCapabilities caps = cm.getNetworkCapabilities(network);
            if (caps == null || properties == null) continue;
            String name = properties.getInterfaceName();
            if (name == null || !name.matches("(usb|rndis|eth)[0-9]+")
                    || caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)
                    || caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN)
                    || !(caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)
                        || android.os.Build.VERSION.SDK_INT >= 31
                        && caps.hasTransport(NetworkCapabilities.TRANSPORT_USB))) continue;
            for (LinkAddress link : properties.getLinkAddresses()) {
                byte[] ip = link.getAddress().getAddress();
                if (ip.length != 4 || (ip[0]&255) != 192 || (ip[1]&255) != 168 || ip[2] != 2
                        || (ip[3]&255) < 2 || (ip[3]&255) == 255 || link.getPrefixLength() != 24) continue;
                if (found != null || network.getNetworkHandle() == 0) return "route";
                found = Long.toUnsignedString(network.getNetworkHandle()) + ":" + (ip[3]&255)
                    + ":" + device.getDeviceId();
            }
        }
        return found != null ? found : "driver";
    }
}
