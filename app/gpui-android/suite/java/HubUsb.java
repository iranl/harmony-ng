package io.github.avias8.harmonyng.android;

import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.hardware.usb.*;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;

/** A single Harmony Hub HID interface, held only for the lifetime of a core transport.
 * Opening never prompts. Setup requests permission only after an explicit tap. */
final class HubUsb implements AutoCloseable {
    private static final int REPORT = 64;
    private static final int MISSING = 0, MULTIPLE = -1, PERMISSION = -2,
        INTERFACE = -3, BUSY = -4, NO_HOST = -5;
    int status;
    private UsbDeviceConnection device;
    private UsbInterface hid;
    private UsbRequest read, write;
    private final ByteBuffer buffer = ByteBuffer.allocateDirect(REPORT);
    private boolean reading, complete;

    private HubUsb(int status) { this.status = status; }

    private static boolean candidate(UsbDevice device, boolean remote) {
        if (device.getVendorId() != 0x046d || (device.getProductId() != 0xc132
                && device.getProductId() != (remote ? 0xc12b : 0xc129))) return false;
        // The Pro product ID can also belong to a USB network interface.
        // A descriptor is only a candidate. The protocol still checks identity.
        for (int i = 0; i < device.getInterfaceCount(); i++) {
            if (device.getInterface(i).getInterfaceClass() == UsbConstants.USB_CLASS_HID) return true;
        }
        return false;
    }

    static int countRemotes(Context context) {
        UsbManager manager = context.getSystemService(UsbManager.class);
        if (manager == null) return -1;
        int count = 0;
        for (UsbDevice device : manager.getDeviceList().values()) {
            if (candidate(device, true)) ++count;
        }
        return count;
    }

    static HubUsb open(Context context, boolean requestPermission, boolean remote) {
        if (!context.getPackageManager().hasSystemFeature("android.hardware.usb.host"))
            return new HubUsb(NO_HOST);
        UsbManager manager = context.getSystemService(UsbManager.class);
        if (manager == null) return new HubUsb(NO_HOST);
        UsbDevice found = null;
        for (UsbDevice item : manager.getDeviceList().values()) {
            if (!candidate(item, remote)) continue;
            if (found != null) return new HubUsb(MULTIPLE);
            found = item;
        }
        if (found == null) return new HubUsb(MISSING);
        if (!manager.hasPermission(found)) {
            if (requestPermission) {
                // Do not trust permission broadcasts. The next poll checks the
                // actual grant with UsbManager, including after detach/replug.
                Intent result = new Intent(context.getPackageName() + ".USB")
                    .setPackage(context.getPackageName());
                manager.requestPermission(found, PendingIntent.getBroadcast(context, 1,
                    result, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT));
            }
            return new HubUsb(PERMISSION);
        }
        if (requestPermission) return new HubUsb(MISSING);

        UsbInterface hid = null;
        UsbEndpoint input = null, output = null;
        for (int i = 0; i < found.getInterfaceCount(); ++i) {
            UsbInterface candidate = found.getInterface(i);
            if (candidate.getInterfaceClass() != UsbConstants.USB_CLASS_HID ||
                candidate.getAlternateSetting() != 0) continue;
            UsbEndpoint in = null, out = null;
            for (int j = 0; j < candidate.getEndpointCount(); ++j) {
                UsbEndpoint ep = candidate.getEndpoint(j);
                if (ep.getType() != UsbConstants.USB_ENDPOINT_XFER_INT) continue;
                if (ep.getMaxPacketSize() != REPORT || ep.getEndpointNumber() == 0 ||
                    (ep.getAddress() & 0x70) != 0) return new HubUsb(INTERFACE);
                if (ep.getDirection() == UsbConstants.USB_DIR_IN) {
                    if (in != null) return new HubUsb(INTERFACE);
                    in = ep;
                } else {
                    if (out != null) return new HubUsb(INTERFACE);
                    out = ep;
                }
            }
            if (in == null) continue;
            if (hid != null) return new HubUsb(INTERFACE);
            hid = candidate;
            input = in;
            output = out;
        }
        if (hid == null) return new HubUsb(INTERFACE);
        HubUsb link = new HubUsb(BUSY);
        try {
            link.device = manager.openDevice(found);
            if (link.device == null || !link.device.claimInterface(hid, true)) return link;
            link.hid = hid;
            link.read = new UsbRequest();
            if (!link.read.initialize(link.device, input)) return link;
            if (output != null) {
                link.write = new UsbRequest();
                if (!link.write.initialize(link.device, output)) return link;
            }
            link.status = found.getProductId();
            return link;
        } finally {
            if (link.status <= 0) link.close();
        }
    }

    // Keep a pending IN transfer after a timeout. A late response can finish
    // before the next OUT transfer and must be retained, never replayed.
    private boolean await(UsbRequest expected, long millis) throws IOException {
        long deadline = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(millis);
        do {
            long remaining = deadline - System.nanoTime();
            if (remaining <= 0) return false;
            UsbRequest done;
            try {
                done = device.requestWait(Math.max(1, TimeUnit.NANOSECONDS.toMillis(remaining)));
            } catch (TimeoutException timeout) { return false; }
            if (done == null) throw new IOException("USB disconnected");
            if (done == read) {
                if (buffer.position() != REPORT) throw new IOException("Short USB read");
                reading = false;
                complete = true;
            } else if (done != write) throw new IOException("Unexpected USB report");
            if (done == expected) return true;
        } while (true);
    }

    public byte[] receive(int millis) throws IOException {
        if (!reading && !complete) {
            buffer.clear();
            if (!read.queue(buffer)) throw new IOException("USB read unavailable");
            reading = true;
        }
        if (!complete && !await(read, millis)) return null;
        byte[] bytes = new byte[REPORT];
        buffer.flip();
        buffer.get(bytes);
        complete = false;
        return bytes;
    }

    public void send(byte[] report) throws IOException {
        if (report.length != REPORT) throw new IOException("Invalid report");
        if (write == null) {
            // HID SET_REPORT(Output, report ID 0), like the usbfs transport.
            if (device.controlTransfer(0x21, 9, 0x0200, hid.getId(), report, REPORT, 2000) != REPORT)
                throw new IOException("USB transfer incomplete");
        } else {
            ByteBuffer data = ByteBuffer.allocateDirect(REPORT);
            data.put(report);
            data.flip();
            if (!write.queue(data) || !await(write, 2000) || data.position() != REPORT)
                throw new IOException("USB write incomplete");
        }
    }

    @Override public void close() {
        if (device == null) return;
        try {
            if (read != null) { if (reading) read.cancel(); read.close(); }
            if (write != null) { write.cancel(); write.close(); }
            if (hid != null) device.releaseInterface(hid);
        } finally {
            device.close();
            device = null;
        }
    }
}
