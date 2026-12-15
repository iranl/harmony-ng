package io.github.avias8.harmonyng.android;

import android.content.Context;
import android.util.AtomicFile;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.*;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import org.json.JSONObject;

/** Stages only desktop-manifest entries from the signed APK. The Rust preflight
 * independently checks every deployed file before a job can run. */
final class SetupRuntime {
    private static String digest(byte[] bytes) throws Exception {
        byte[] hash = MessageDigest.getInstance("SHA-256").digest(bytes);
        StringBuilder result = new StringBuilder(64);
        for (byte b : hash) result.append(String.format(Locale.ROOT, "%02x", b & 255));
        return result.toString();
    }

    static byte[] bounded(InputStream stream, int max) throws IOException {
        byte[] block = new byte[8192];
        ByteArrayOutputStream result = new ByteArrayOutputStream();
        int count;
        while ((count = stream.read(block)) != -1) {
            if (count > max - result.size()) throw new IOException("File too large");
            result.write(block, 0, count);
        }
        return result.toByteArray();
    }

    static byte[] handset(Context app) throws IOException {
        try (ZipInputStream zip = new ZipInputStream(app.getAssets().open("hub.zip"))) {
            ZipEntry entry;
            while ((entry = zip.getNextEntry()) != null) {
                if ("remote.zip".equals(entry.getName())) return bounded(zip, 4 * 1024 * 1024);
            }
        }
        throw new IOException("Missing touchscreen package");
    }

    static synchronized int prepare(Context app) throws Exception {
        File root = new File(app.getFilesDir(), "Hub files");
        JSONObject pins;
        try (InputStream stream = app.getAssets().open("hub-pins.json")) {
            pins = new JSONObject(new String(bounded(stream, 128 * 1024), StandardCharsets.UTF_8));
        }
        Set<String> seen = new HashSet<>();
        try (ZipInputStream zip = new ZipInputStream(app.getAssets().open("hub.zip"))) {
            ZipEntry entry;
            while ((entry = zip.getNextEntry()) != null) {
                String name = entry.getName();
                if ("remote.zip".equals(name)) continue; // handset() checks this separately in Rust
                File file = new File(root, name);
                if (entry.isDirectory() || !pins.has(name) || !seen.add(name) ||
                    !file.getCanonicalPath().startsWith(root.getCanonicalPath() + File.separator))
                    throw new IOException("Unexpected runtime entry");
                String expected = pins.getString(name);
                byte[] bytes = bounded(zip, 32 * 1024 * 1024);
                if (!digest(bytes).equals(expected)) throw new IOException("Invalid Hub runtime");
                if (file.isFile() && file.length() == bytes.length) {
                    try (InputStream existing = new FileInputStream(file)) {
                        if (digest(bounded(existing, bytes.length)).equals(expected)) continue;
                    }
                }
                AtomicFile target = new AtomicFile(file);
                FileOutputStream out = target.startWrite();
                try {
                    out.write(bytes);
                    target.finishWrite(out);
                } catch (Exception e) {
                    target.failWrite(out);
                    throw e;
                }
            }
        }
        if (seen.size() != pins.length()) throw new IOException("Incomplete Hub runtime");
        return seen.size();
    }
}
