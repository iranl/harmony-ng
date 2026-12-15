package io.github.avias8.harmonyng.android;

import android.content.Context;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import android.util.AtomicFile;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.security.KeyStore;
import java.util.Arrays;
import java.util.TreeSet;
import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.spec.GCMParameterSpec;

/** One non-exportable AndroidKeyStore key per service, one atomic file per grant.
 * A missing key never triggers regeneration when reading existing ciphertext. */
final class SealedStore {
    private static final int LIMIT = 64 * 1024;
    private static final String PROVIDER = "AndroidKeyStore";
    private static final byte[] OK = new byte[0];

    private static SecretKey key(String alias, boolean create) throws Exception {
        KeyStore store = KeyStore.getInstance(PROVIDER);
        store.load(null);
        if (store.containsAlias(alias)) return (SecretKey) store.getKey(alias, null);
        if (!create) throw new IOException("Storage unavailable");
        KeyGenerator generator = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, PROVIDER);
        generator.init(new KeyGenParameterSpec.Builder(alias,
                KeyProperties.PURPOSE_ENCRYPT | KeyProperties.PURPOSE_DECRYPT)
            .setKeySize(256)
            .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
            .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
            .setRandomizedEncryptionRequired(true)
            .build());
        return generator.generateKey();
    }

    static synchronized byte[] apply(Context context, String scope, String op, String id,
                                      byte[] input) throws Exception {
        try {
            if (!scope.matches("setup|companion|owner|test_[ab]")) throw new IOException("Service");
            String alias = context.getPackageName() + ".v1." + scope;
            File root = new File(context.getNoBackupFilesDir(), alias);
            if (!root.isDirectory() && !root.mkdirs()) throw new IOException("Vault unavailable");
            if ("list".equals(op)) {
                String[] files = root.list();
                if (files == null || files.length > 1024) throw new IOException("Vault unavailable");
                TreeSet<String> keys = new TreeSet<>();
                for (String file : files) {
                    if (file.matches("[a-f0-9]{64}(\\.bak)?")) keys.add(file.substring(0, 64));
                }
                return String.join("\n", keys).getBytes(StandardCharsets.US_ASCII);
            }
            if (!id.matches("[a-f0-9]{64}")) throw new IOException("Invalid record");
            AtomicFile record = new AtomicFile(new File(root, id));
            if ("delete".equals(op)) {
                record.delete();
                return OK;
            }
            byte[] aad = (alias + "/" + id).getBytes(StandardCharsets.US_ASCII);
            Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
            if ("read".equals(op)) {
                if (!record.getBaseFile().exists() && !new File(root, id + ".bak").exists()) return null;
                try (FileInputStream stream = record.openRead()) {
                    long size = stream.getChannel().size();
                    if (size < 29 || size > LIMIT + 28) throw new IOException("Bad record");
                    byte[] bytes = new byte[(int) size];
                    new DataInputStream(stream).readFully(bytes);
                    cipher.init(Cipher.DECRYPT_MODE, key(alias, false),
                        new GCMParameterSpec(128, bytes, 0, 12));
                    cipher.updateAAD(aad);
                    return cipher.doFinal(bytes, 12, bytes.length - 12);
                }
            }
            if (!"write".equals(op) || input.length == 0 || input.length > LIMIT)
                throw new IOException("Invalid grant");
            cipher.init(Cipher.ENCRYPT_MODE, key(alias, true));
            cipher.updateAAD(aad);
            byte[] iv = cipher.getIV();
            if (iv.length != 12) throw new IOException("Invalid IV");
            byte[] data = cipher.doFinal(input);
            FileOutputStream out = record.startWrite();
            try {
                out.write(iv);
                out.write(data);
                record.finishWrite(out);
            } catch (Exception e) {
                record.failWrite(out);
                throw e;
            }
            return OK;
        } finally {
            Arrays.fill(input, (byte) 0);
        }
    }
}
