package io.github.avias8.harmonyng.android;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.nio.file.StandardOpenOption;
import java.security.MessageDigest;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

/** A portable verified settings backup. Only two files are allowed, with flat
 * names. The Rust validator also checks the selected Hub and TAR contents
 * before any imported copy is offered for recovery. */
final class BackupPair {
    static final int LIMIT = 128 * 1024 * 1024;
    private static final String TAR = "stock_hub_backup_[0-9]{8}_[0-9]{6}(_[0-9]{3})?-[0-9a-f]{24}[.]tar";

    private static byte[] transfer(InputStream source, OutputStream target, int limit)
            throws Exception {
        MessageDigest hash = MessageDigest.getInstance("SHA-256");
        byte[] buffer = new byte[32768];
        int n;
        while ((n = source.read(buffer)) != -1) {
            if (n > limit) throw new IOException("Backup size");
            limit -= n;
            hash.update(buffer, 0, n);
            if (target != null) target.write(buffer, 0, n);
        }
        return hash.digest();
    }

    private static byte[] checksum(String name, byte[] digest) {
        StringBuilder line = new StringBuilder(160);
        for (byte b : digest) line.append(String.format(Locale.ROOT, "%02x", b & 255));
        return line.append("  ").append(name).append("\n").toString().getBytes(StandardCharsets.US_ASCII);
    }

    // ZipInputStream alone will accept a transfer cut off just after the
    // last entry. Check the end record of our own two-entry, single-disk ZIP
    // as well. Bound both compressed input and expanded data.
    private static final class CheckedInput extends FilterInputStream {
        private final byte[] tail = new byte[22];
        private int total;

        CheckedInput(InputStream in) { super(in); }

        @Override public int read(byte[] data, int start, int length) throws IOException {
            int n = super.read(data, start, length);
            if (n <= 0) return n;
            if (n > LIMIT + 1024 * 1024 - total) throw new IOException("ZIP size");
            total += n;
            int copy = Math.min(n, tail.length);
            System.arraycopy(tail, copy, tail, 0, tail.length - copy);
            System.arraycopy(data, start + n - copy, tail, tail.length - copy, copy);
            return n;
        }

        @Override public int read() throws IOException {
            byte[] one = new byte[1];
            return read(one, 0, 1) < 0 ? -1 : one[0] & 255;
        }

        void finish() throws IOException {
            byte[] buffer = new byte[8192];
            while (read(buffer) != -1) { /* read through the central directory */ }
            ByteBuffer end = ByteBuffer.wrap(tail).order(ByteOrder.LITTLE_ENDIAN);
            if (end.getInt() != 0x06054b50 || end.getInt() != 0
                    || end.getShort() != 2 || end.getShort() != 2)
                throw new IOException("Incomplete ZIP");
            int size = end.getInt(), offset = end.getInt();
            if (offset <= 0 || size < 92 || (long) size + offset != total - tail.length
                    || end.getShort() != 0) throw new IOException("Incomplete ZIP");
        }
    }

    // Android can hand Rust and Java different aliases for the same app
    // directory. Accept the OS alias at the root only. Reject traversal,
    // symbolic links below it and any file outside this application's tree.
    static File privateFile(File root, File requested) throws IOException {
        if (!requested.isAbsolute() || !requested.toPath().normalize().equals(requested.toPath()))
            throw new IOException("Invalid backup path");
        File base = root.toPath().toRealPath().toFile();
        File resolved = requested.toPath().toRealPath().toFile();
        if (!resolved.isFile() || !resolved.toPath().startsWith(base.toPath()))
            throw new IOException("Outside app storage");
        File source = requested;
        for (File step = resolved; !step.equals(base); step = step.getParentFile()) {
            if (source == null || !source.getName().equals(step.getName())
                    || Files.isSymbolicLink(source.toPath())) throw new IOException("Linked backup");
            source = source.getParentFile();
        }
        if (source == null || !source.toPath().toRealPath().toFile().equals(base))
            throw new IOException("Changed backup root");
        return resolved;
    }

    static byte[] write(File root, File archive, OutputStream target) throws Exception {
        String name = archive.getName();
        File sum = privateFile(root, new File(archive.getPath() + ".sha256"));
        archive = privateFile(root, archive);
        if (!name.matches(TAR) || sum.length() > 256)
            throw new IOException("Invalid source");
        try (ZipOutputStream out = new ZipOutputStream(new BufferedOutputStream(target))) {
            out.setLevel(1);
            out.putNextEntry(new ZipEntry(name));
            byte[] digest;
            try (InputStream in = new FileInputStream(archive)) {
                digest = transfer(in, out, LIMIT);
            }
            out.closeEntry();
            byte[] expected = checksum(name, digest);
            if (!MessageDigest.isEqual(expected, Files.readAllBytes(sum.toPath())))
                throw new IOException("Settings changed");
            out.putNextEntry(new ZipEntry(name + ".sha256"));
            out.write(expected);
            out.closeEntry();
            return expected;
        }
    }

    /** Readback can discard the body. Import stages it in a new private
     * directory never inspected by the recovery picker. */
    static String read(InputStream source, File staging, byte[] expected) throws Exception {
        CheckedInput checked = new CheckedInput(source);
        try (ZipInputStream zip = new ZipInputStream(new BufferedInputStream(checked))) {
            ZipEntry first = zip.getNextEntry();
            if (first == null || !first.getName().matches(TAR)) throw new IOException("Missing settings");
            String name = first.getName();
            byte[] digest;
            if (staging == null) {
                digest = transfer(zip, null, LIMIT);
            } else {
                File archive = new File(staging, name);
                if (!archive.createNewFile()) throw new IOException("Destination already exists");
                try (FileOutputStream out = new FileOutputStream(archive)) {
                    digest = transfer(zip, out, LIMIT);
                    out.getFD().sync();
                }
            }
            ZipEntry second = zip.getNextEntry();
            if (second == null || !second.getName().equals(name + ".sha256"))
                throw new IOException("Missing checksum");
            ByteArrayOutputStream sum = new ByteArrayOutputStream();
            transfer(zip, sum, 256);
            byte[] actual = sum.toByteArray();
            if (!MessageDigest.isEqual(actual, checksum(name, digest))
                    || expected != null && !MessageDigest.isEqual(actual, expected)
                    || zip.getNextEntry() != null) throw new IOException("Verification failed");
            checked.finish();
            if (staging != null) Files.write(new File(staging, name + ".sha256").toPath(), actual,
                    StandardOpenOption.CREATE_NEW);
            return name;
        }
    }
}
