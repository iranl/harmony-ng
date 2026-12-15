package io.github.avias8.harmonyng.android;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.security.MessageDigest;
import java.util.*;
import java.util.zip.*;

/** Portable tests for the exact picker codec. TAR and Hub identity are checked in Rust. */
public final class BackupPairTest {
    static final String NAME = "stock_hub_backup_20261214_124100_001-abcdeffedcba123456789012.tar";
    static final byte[] BODY = "synthetic-private-settings".getBytes(StandardCharsets.UTF_8);
    static int count;

    interface Test { void run() throws Exception; }

    static void check(boolean condition) {
        if (!condition) throw new AssertionError("Failed check " + (count + 1));
        ++count;
    }

    static void rejects(Test test) throws Exception {
        try { test.run(); }
        catch (IOException expected) { ++count; return; }
        throw new AssertionError("Expected rejection " + (count + 1));
    }

    static byte[] archive(String name, byte[] body, String sumName, byte[] sum, boolean extra) throws Exception {
        ByteArrayOutputStream data = new ByteArrayOutputStream();
        try (ZipOutputStream out = new ZipOutputStream(data)) {
            out.putNextEntry(new ZipEntry(name));
            out.write(body);
            if (sum != null) {
                out.putNextEntry(new ZipEntry(sumName));
                out.write(sum);
            }
            if (extra) out.putNextEntry(new ZipEntry("extra.txt"));
        }
        return data.toByteArray();
    }

    static void read(byte[] data, byte[] expected) throws Exception {
        BackupPair.read(new ByteArrayInputStream(data), null, expected);
    }

    static void run(Path root) throws Exception {
        Path source = Files.write(root.resolve(NAME), BODY);
        Path receipt = source.resolveSibling(NAME + ".sha256");
        StringBuilder line = new StringBuilder();
        for (byte b : MessageDigest.getInstance("SHA-256").digest(BODY))
            line.append(String.format(Locale.ROOT, "%02x", b & 255));
        byte[] sum = line.append("  ").append(NAME).append('\n').toString().getBytes(StandardCharsets.UTF_8);
        Files.write(receipt, sum);
        ByteArrayOutputStream stream = new ByteArrayOutputStream();
        byte[] expected = BackupPair.write(root.toFile(), source.toFile(), stream);
        check(Arrays.equals(sum, expected));
        byte[] data = stream.toByteArray();
        read(data, expected);
        Path stage = Files.createDirectory(root.resolve("stage"));
        check(NAME.equals(BackupPair.read(new ByteArrayInputStream(data), stage.toFile(), null)));
        check(Arrays.equals(Files.readAllBytes(stage.resolve(NAME)), BODY));
        check(Arrays.equals(Files.readAllBytes(stage.resolve(NAME + ".sha256")), sum));
        rejects(() -> BackupPair.read(new ByteArrayInputStream(data), stage.toFile(), null));
        rejects(() -> read(Arrays.copyOf(data, data.length - 1), null));
        rejects(() -> read(Arrays.copyOf(data, data.length / 3), null));
        rejects(() -> read(Arrays.copyOf(data, data.length + 1), null));
        rejects(() -> read(data, new byte[sum.length]));
        rejects(() -> read(archive("../" + NAME, BODY, NAME + ".sha256", sum, false), null));
        rejects(() -> read(archive(NAME, BODY, "wrong.sha256", sum, false), null));
        rejects(() -> read(archive(NAME, BODY, "", null, false), null));
        rejects(() -> read(archive(NAME, new byte[12], NAME + ".sha256", sum, false), null));
        rejects(() -> read(archive(NAME, BODY, NAME + ".sha256", sum, true), null));
        rejects(() -> read(archive(NAME, BODY, NAME + ".sha256", new byte[257], false), null));
        rejects(() -> BackupPair.write(stage.toFile(), source.toFile(), new ByteArrayOutputStream()));
        rejects(() -> BackupPair.privateFile(root.toFile(), stage.resolve("..").resolve(NAME).toFile()));
        rejects(() -> BackupPair.privateFile(stage.toFile(), source.toFile()));
        Path files = Files.createDirectories(root.resolve("user").resolve("files"));
        Path backups = Files.createDirectory(files.resolve("backups"));
        Path nested = Files.write(backups.resolve(NAME), BODY);
        check(BackupPair.privateFile(files.toFile(), nested.toFile()).toPath().equals(nested));
        try {
            Path alias = Files.createSymbolicLink(root.resolve("alias"), root.resolve("user"));
            Path viaAlias = alias.resolve("files/backups").resolve(NAME);
            check(BackupPair.privateFile(files.toFile(), viaAlias.toFile()).toPath().equals(nested));
            Path linkedDir = Files.createSymbolicLink(files.resolve("other"), backups);
            rejects(() -> BackupPair.privateFile(files.toFile(), linkedDir.resolve(NAME).toFile()));
            Path linkedFile = Files.createSymbolicLink(files.resolve(NAME), nested);
            rejects(() -> BackupPair.privateFile(files.toFile(), linkedFile.toFile()));
        } catch (java.nio.file.FileSystemException noSymlinks) {
            if (File.separatorChar != 92) throw noSymlinks;
            System.out.println("Symbolic links unavailable on this Windows host");
        }
        Files.write(receipt, new byte[sum.length]);
        rejects(() -> BackupPair.write(root.toFile(), source.toFile(), new ByteArrayOutputStream()));
        check(Arrays.equals(Files.readAllBytes(stage.resolve(NAME + ".sha256")), sum));
    }

    public static void main(String[] args) throws Exception {
        Path root = Files.createTempDirectory("hng-picker-test-").toRealPath();
        try {
            run(root);
            System.out.println("BackupPair: " + count + " checks passed");
        } finally {
            try (java.util.stream.Stream<Path> paths = Files.walk(root)) {
                for (Path path : paths.sorted(Comparator.reverseOrder()).toArray(Path[]::new))
                    Files.delete(path);
            }
        }
    }
}
