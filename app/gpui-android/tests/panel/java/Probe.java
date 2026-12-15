package proof;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Instrumentation;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.provider.MediaStore;
import android.net.Uri;
import android.graphics.Bitmap;
import android.os.*;
import android.view.*;
import android.widget.EditText;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.security.KeyStore;
import java.io.*;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/** A separate, locally signed test APK. Capture the panel only, never headset passthrough. */
public final class Probe extends Instrumentation {
    private Bundle args;
    private Uri testDocument;
    private ActivityMonitor picker;
    @Override public void onCreate(Bundle b) { args = b; start(); }

    @Override public void onStart() {
        Bundle result = new Bundle();
        Activity activeLab = null;
        try {
            String pkg = getTargetContext().getPackageName();
            Intent intent = new Intent(Intent.ACTION_MAIN)
                .setClassName(pkg, "io.github.avias8.harmonyng.android.HarmonyActivity").addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            if (pkg.endsWith(".lab") && args.containsKey("example")) {
                intent.putExtra("example", args.getString("example"));
            }
            Activity a = startActivitySync(intent);
            if (pkg.endsWith(".lab")) activeLab = a;
            runOnMainSync(() -> a.getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON));
            Thread.sleep(1700);
            for (String step : args.getString("steps", "shot-home").split(",")) {
                String[] parts = step.split("-");
                switch (parts[0]) {
                    case "wait": Thread.sleep(Integer.parseInt(parts[1])); break;
                    case "shot": capture(a, parts[1]); break;
                    case "see": case "press": case "scroll": case "up": case "disabled":
                        accessible(a, parts[0], step.substring(parts[0].length() + 1)
                            .replace('_', ' ')); break;
                    case "tab": sendKeyDownUpSync(KeyEvent.KEYCODE_TAB); Thread.sleep(380); break;
                    case "enter": sendKeyDownUpSync(KeyEvent.KEYCODE_ENTER); Thread.sleep(380); break;
                    case "vault": verifyVault(a); break;
                    case "archive": verifyExport(a); break;
                    case "absent":
                        if (!pkg.endsWith(".lab")) throw new IOException("Lab controls only");
                        Thread.sleep(500);
                        // Horizon may briefly suspend the panel between wake events.
                        // Only inspect a focused, populated screen. A forbidden
                        // control in the first valid frame is an immediate failure.
                        String forbidden = step.substring("absent-".length()).replace('_', ' ');
                        boolean[] checked = {false}, present = {false};
                        for (int i=0; i<50 && !checked[0]; i++) {
                            runOnMainSync(() -> {
                                View decor = a.getWindow().getDecorView();
                                if (!a.hasWindowFocus() || labeled(decor, "", false) == null) return;
                                present[0] = labeled(decor, forbidden, true) != null;
                                checked[0] = true;
                            });
                            if (!checked[0]) Thread.sleep(120);
                        }
                        if (!checked[0]) throw new IOException("Lost window focus checking " + forbidden);
                        if (present[0]) throw new IOException("Unexpected control " + forbidden);
                        break;
                    case "hotspots": verifyPhoto(a, parts.length > 1 && parts[1].equals("touch")); break;
                    case "document": document(a, parts[1]); break;
                    case "picked":
                        if (picker == null || picker.getHits() != 1) throw new IOException("No picker request");
                        removeMonitor(picker);
                        picker = null;
                        java.lang.reflect.Field pending = a.getClass().getDeclaredField("document");
                        pending.setAccessible(true);
                        for (int i=0; i<50 && pending.getLong(a)!=0; i++) Thread.sleep(100);
                        if (pending.getLong(a)!=0) throw new IOException("Picker result did not arrive");
                        break;
                    case "text": edit(a,parts[1]); break;
                    case "tap": gesture(Integer.parseInt(parts[1]), Integer.parseInt(parts[2]), 0, 0); break;
                    case "drag": gesture(Integer.parseInt(parts[1]), Integer.parseInt(parts[2]),
                        Integer.parseInt(parts[3]), Integer.parseInt(parts[4])); break;
                    case "back": sendKeyDownUpSync(KeyEvent.KEYCODE_BACK); break;
                    default: throw new IllegalArgumentException("Unknown step");
                }
            }
            deleteDocument();
            finish(Activity.RESULT_OK, result);
        } catch (Throwable e) {
            deleteDocument();
            if (activeLab != null) {
                try { capture(activeLab, "failure"); } catch (Throwable ignored) {}
            }
            result.putString("Error", android.util.Log.getStackTraceString(e));
            finish(Activity.RESULT_CANCELED, result);
        }
    }

    private void deleteDocument() {
        if (testDocument != null) {
            getTargetContext().getContentResolver().delete(testDocument, null, null);
            testDocument = null;
        }
    }

    // Independent readback of the simulated settings ZIP via ContentResolver.
    private void verifyExport(Activity a) throws Exception {
        if (!a.getPackageName().endsWith(".lab") || testDocument == null)
            throw new IOException("Missing lab document");
        for (int k = 0; k < 24; k++) {
            Thread.sleep(190);
            try (java.util.zip.ZipInputStream zip = new java.util.zip.ZipInputStream(
                    a.getContentResolver().openInputStream(testDocument))) {
                java.util.zip.ZipEntry entry = zip.getNextEntry();
                if (entry == null) continue;
                String name = entry.getName();
                if (name.contains("/") || !name.endsWith(".tar")) throw new IOException("Not the backup");
                java.security.MessageDigest digest = java.security.MessageDigest.getInstance("SHA-256");
                byte[] buffer = new byte[4096];
                int n, size = 0;
                while ((n = zip.read(buffer)) != -1) {
                    size += n;
                    if (size > 1024 * 1024) throw new IOException("Unexpected fixture size");
                    digest.update(buffer, 0, n);
                }
                if (size < 1024 || size % 512 != 0) throw new IOException("Truncated archive");
                entry = zip.getNextEntry();
                if (entry == null || !entry.getName().equals(name + ".sha256"))
                    throw new IOException("Missing checksum");
                StringBuilder expected = new StringBuilder();
                for (byte b : digest.digest()) expected.append(String.format(java.util.Locale.ROOT, "%02x", b & 255));
                expected.append("  ").append(name).append("\n");
                ByteArrayOutputStream sidecar = new ByteArrayOutputStream();
                while ((n = zip.read(buffer)) != -1) {
                    if (sidecar.size() + n > 256) throw new IOException("Unexpected checksum size");
                    sidecar.write(buffer, 0, n);
                }
                if (!Arrays.equals(expected.toString().getBytes(StandardCharsets.US_ASCII), sidecar.toByteArray())
                        || zip.getNextEntry() != null) throw new IOException("Checksum mismatch");
                return;
            } catch (IOException partial) {
                if (k == 23) throw partial;
            }
        }
        throw new IOException("No settings archive was written");
    }

    // Stub only the picker UI. The app still has to issue a storage access intent,
    // read the resulting content URI, validate bytes and ask for confirmation.
    private void document(Activity a, String fixture) throws Exception {
        if (!a.getPackageName().endsWith(".lab") || picker != null)
            throw new IOException("Document test is lab-only");
        boolean save = fixture.equals("save");
        boolean restore = fixture.equals("restore");
        if (!restore) {
            deleteDocument();
            ContentValues values = new ContentValues();
            values.put(MediaStore.MediaColumns.DISPLAY_NAME, "hng-lab-" + java.util.UUID.randomUUID()
                + (save ? ".zip" : ".json"));
            values.put(MediaStore.MediaColumns.MIME_TYPE, save ? "application/zip" : "application/json");
            values.put(MediaStore.MediaColumns.IS_PENDING, 1);
            ContentResolver resolver = a.getContentResolver();
            testDocument = resolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values);
            if (testDocument == null) throw new IOException("No local document");
            if (!save) {
                String json = fixture.equals("ir")
                    ? "{\"commands\":[{\"name\":\"Power\",\"raw\":\"0000 006d 0000 0001 0015 00ad\",\"plugin\":\"ignored\",\"deviceId\":\"9\"},"
                        + "{\"name\":\"Mute\",\"raw\":\"0000 006D 0001 0000 0010 0020\"},"
                        + "{\"name\":\"Bad\",\"raw\":\"1234\"}]}" : "{";
                try (OutputStream output = resolver.openOutputStream(testDocument)) {
                    output.write(json.getBytes(StandardCharsets.UTF_8));
                }
            }
        }
        if (testDocument == null) throw new IOException("No saved test document");
        IntentFilter filter = new IntentFilter(save ? Intent.ACTION_CREATE_DOCUMENT : Intent.ACTION_OPEN_DOCUMENT);
        filter.addCategory(Intent.CATEGORY_OPENABLE);
        filter.addDataType("*/*");
        picker = addMonitor(filter, new ActivityResult(Activity.RESULT_OK,
            new Intent().setData(testDocument)), true);
    }

    private static View labeled(View view, String label, boolean exact) {
        return labeled(view, label, exact, false);
    }

    private static View labeled(View view, String label, boolean exact, boolean actionable) {
        CharSequence name = view.getContentDescription();
        if (view.isShown() && view.getWidth() > 0 && name != null
                && (!actionable || view.isEnabled() && view.isClickable())
                && (!exact || name.length() == label.length())
                && name.toString().toLowerCase(java.util.Locale.ROOT)
                    .startsWith(label.toLowerCase(java.util.Locale.ROOT))) return view;
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int i=0; i<group.getChildCount(); i++) {
                View result = labeled(group.getChildAt(i), label, exact, actionable);
                if (result != null) return result;
            }
        }
        return null;
    }

    // Test the physical photo targets, rather than selecting the same key in
    // the list. Use their clipped accessibility rectangles to find a visible
    // centre, activate it and compare the resulting assignment heading.
    private static void markers(View v, java.util.Map<String, View> targets) {
        if (v instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) v;
            for (int i = 0; i < group.getChildCount(); ++i) markers(group.getChildAt(i), targets);
        } else if (v.isShown() && v.isClickable() && v.getContentDescription() != null
                && v.getHeight() >= 14 * v.getResources().getDisplayMetrics().density) {
            String title = v.getContentDescription().toString();
            int divider = title.indexOf(" · ");
            if (divider > 0) targets.put(title.substring(0, divider), v);
        }
    }

    private void verifyPhoto(Activity a, boolean touch) throws Exception {
        if (!a.getPackageName().endsWith(".lab")) throw new IOException("Lab photo only");
        java.util.Set<String> checked = new java.util.LinkedHashSet<>();
        View decor = a.getWindow().getDecorView();
        int scrolls = 0;
        while (checked.size() < 51) {
            String[] selected = {null};
            int[] pos = new int[2];
            boolean[] scrolled = {false};
            runOnMainSync(() -> {
                if (!a.hasWindowFocus() || labeled(decor, "Photo", true) == null) return;
                java.util.Map<String, View> spots = new java.util.LinkedHashMap<>();
                markers(decor, spots);
                for (java.util.Map.Entry<String, View> entry : spots.entrySet()) {
                    if (checked.contains(entry.getKey())) continue;
                    View spot = entry.getValue();
                    spot.getLocationInWindow(pos);
                    pos[0] += spot.getWidth()/2;
                    pos[1] += spot.getHeight()/2;
                    if (touch || spot.performAccessibilityAction(16, null)) selected[0] = entry.getKey();
                    return;
                }
                if (!spots.isEmpty()) scrolled[0] = spots.values().iterator().next()
                    .performAccessibilityAction(android.view.accessibility.AccessibilityNodeInfo.ACTION_SCROLL_FORWARD, null);
            });
            if (selected[0] == null) {
                if (++scrolls > 12) throw new IOException("Photo stopped after " + checked);
                Thread.sleep(scrolled[0] ? 420 : 190);
                continue;
            }
            scrolls = 0;
            if (touch) gesture(pos[0], pos[1], 0, 0);
            else Thread.sleep(150);
            boolean[] opened = {false};
            for (int i=0; i < 28 && !opened[0]; ++i) {
                runOnMainSync(() -> {
                    View heading = labeled(decor, selected[0], true);
                    View photo = labeled(decor, "Photo", true);
                    if (a.hasWindowFocus() && heading != null && heading.isAccessibilityHeading()
                            && photo != null) opened[0] = photo.performAccessibilityAction(16, null);
                });
                if (!opened[0]) Thread.sleep(115);
            }
            if (!opened[0]) throw new IOException("No matching assignment for " + selected[0]);
            checked.add(selected[0]);
            Bundle info = new Bundle();
            info.putString("Photo", selected[0]);
            sendStatus(1, info);
            // Allow the newly displayed photo to draw before injecting the
            // next touch. Never retry a tap or skip a missing assignment.
            Thread.sleep(touch ? 650 : 240);
        }
    }

    private void accessible(Activity a, String mode, String label) throws Exception {
        if (!mode.equals("see") && !a.getPackageName().endsWith(".lab"))
            throw new IOException("Only activate simulated controls");
        boolean[] ok = new boolean[1];
        for (int attempt=0; attempt<48; attempt++) {
            runOnMainSync(() -> {
                boolean actionable = mode.equals("press");
                View target = labeled(a.getWindow().getDecorView(), label, true, actionable);
                if (target == null) target = labeled(a.getWindow().getDecorView(), label, false, actionable);
                if (target == null || !a.hasWindowFocus()) return;
                android.view.accessibility.AccessibilityNodeInfo info = target.createAccessibilityNodeInfo();
                if (!info.isVisibleToUser()) return;
                if (mode.equals("see")) ok[0] = true;
                else if (mode.equals("disabled")) ok[0] = !info.isEnabled() && !info.isClickable();
                else if (mode.equals("press")) {
                    if (info.isClickable() && info.isEnabled())
                        ok[0] = target.performAccessibilityAction(16, null);
                } else ok[0] = target.performAccessibilityAction(mode.equals("scroll") ? 4096 : 8192, null);
            });
            if (ok[0]) {
                if (!mode.equals("see")) Thread.sleep(540);
                return;
            }
            Thread.sleep(185);
        }
        throw new IOException("Control unavailable: " + label);
    }

    private static EditText findField(View v) {
        if (v instanceof EditText) return (EditText) v;
        if (v instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) v;
            for (int i = 0; i < group.getChildCount(); ++i) {
                EditText result = findField(group.getChildAt(i));
                if (result != null) return result;
            }
        }
        return null;
    }

    private void edit(Activity a, String value) throws Exception {
        // Test-only values, never pass a password or token over adb.
        if (!a.getPackageName().endsWith(".lab") && !"unicode".equals(value))
            throw new IOException("Only use fixture input with -Lab");
        String text;
        switch (value) {
            case "hub": text = "127.0.0.1:18189"; break;
            case "search": text = "Home"; break;
            case "apple": text = "Apple"; break;
            case "pin": text = "1234"; break;
            case "player": text = "192.0.2.45"; break;
            case "matter": text = "MT:Y.K9042C00KA0648G00"; break;
            case "name": text = "Fictional player"; break;
            case "unicode": text = "Café こんにちは"; break;
            case "user": text = "alex"; break;
            case "fixture": text = "demo"; break;
            default: throw new IllegalArgumentException("Unknown fixture value");
        }
        java.lang.reflect.Field editor = a.getClass().getDeclaredField("editor");
        editor.setAccessible(true);
        // A newly shown dialog can exist before its window receives focus.
        // Let the input connection attach before editing or dismissing it.
        long deadline = SystemClock.uptimeMillis() + 12_000;
        boolean[] submitted = {false};
        while (!submitted[0] && SystemClock.uptimeMillis() < deadline) {
            runOnMainSync(() -> {
                AlertDialog dialog;
                try { dialog = (AlertDialog) editor.get(a); }
                catch (IllegalAccessException e) { throw new AssertionError(e); }
                if (dialog == null || !dialog.isShowing() || dialog.getWindow() == null) return;
                View decor = dialog.getWindow().getDecorView();
                EditText field = findField(decor);
                if (!decor.hasWindowFocus() || field == null || !field.isShown() || !field.hasFocus()) return;
                field.setText(text);
                submitted[0] = dialog.getButton(AlertDialog.BUTTON_POSITIVE).performClick();
            });
            if (!submitted[0]) Thread.sleep(80);
        }
        if (!submitted[0]) throw new IOException("Editor did not acquire focus");
        Thread.sleep(420);
    }

    private static final String TEST_ID = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    private byte[] store(Activity a, String scope, String op, String text) throws Exception {
        return (byte[]) a.getClass().getMethod("vault", String.class, String.class, String.class, byte[].class)
            .invoke(a, scope, op, TEST_ID, text.getBytes(StandardCharsets.UTF_8));
    }

    private void verifyVault(Activity a) throws Exception {
        KeyStore keys = KeyStore.getInstance("AndroidKeyStore");
        keys.load(null);
        String alias = a.getPackageName() + ".v1.";
        try {
            for (String scope : new String[]{"test_a","test_b"}) {
                store(a, scope, "write", scope + "_fictional_grant");
                if (keys.getKey(alias + scope, null).getEncoded() != null)
                    throw new IOException("Exportable key");
            }
            for (String scope : new String[]{"test_a","test_b"}) {
                if (!Arrays.equals(store(a, scope, "read", ""),
                    (scope + "_fictional_grant").getBytes(StandardCharsets.UTF_8)))
                    throw new IOException("Namespace mismatch");
                if (!new String(store(a, scope, "list", ""), StandardCharsets.US_ASCII).equals(TEST_ID))
                    throw new IOException("Listing mismatch");
            }
            File data = new File(a.getNoBackupFilesDir(),alias + "test_a/" + TEST_ID);
            try (RandomAccessFile file = new RandomAccessFile(data, "rw")) {
                byte[] bytes = new byte[(int) file.length()];
                file.readFully(bytes);
                if (new String(bytes, StandardCharsets.ISO_8859_1).contains("fictional_grant"))
                    throw new IOException("Unencrypted record");
                file.seek(12);
                file.write(bytes[12] ^ 1);
            }
            try {
                store(a, "test_a", "read", "");
                throw new IOException("Tampering accepted");
            } catch (java.lang.reflect.InvocationTargetException expected) {
                if (!(expected.getCause() instanceof java.security.GeneralSecurityException)) throw expected;
            }
            store(a, "test_a", "delete", "");
            if (store(a,"test_a","read","") != null || store(a,"test_b","read","") == null)
                throw new IOException("Deletion crossed namespaces");
            Bundle info = new Bundle();
            info.putString("Keystore", "non-exportable keys, authenticated encryption, scope isolation, readback and deletion passed");
            sendStatus(1,info);
        } finally {
            for (String scope : new String[]{"test_a","test_b"}) {
                store(a, scope, "delete", "");
                keys.deleteEntry(alias + scope);
            }
        }
    }

    private void gesture(int x, int y, int endX, int endY) throws Exception {
        int moves = endX == 0 && endY == 0 ? 0 : 15;
        long start = SystemClock.uptimeMillis();
        for (int i = 0; i <= moves + 1; i++) {
            int action = i == 0 ? MotionEvent.ACTION_DOWN :
                (i > moves ? MotionEvent.ACTION_UP : MotionEvent.ACTION_MOVE);
            float t = moves == 0 ? 0 : Math.min(1, i / (float)moves);
            MotionEvent event = MotionEvent.obtain(start, SystemClock.uptimeMillis(), action,
                x + (endX - x) * t, y + (endY - y) * t, 0);
            event.setSource(InputDevice.SOURCE_TOUCHSCREEN);
            sendPointerSync(event);
            event.recycle();
            Thread.sleep(moves == 0 ? 60 : 22);
        }
        Thread.sleep(380);
    }

    private void capture(Activity a, String name) throws Exception {
        // Horizon may be resuming the panel after proximity sleep.
        for (int i = 0; i < 6; i++) {
            try {
                copyFrame(a, name);
                return;
            } catch (IOException e) {
                if (i == 5) throw e;
                Thread.sleep(350);
            }
        }
    }

    private void copyFrame(Activity a, String name) throws Exception {
        if (!name.matches("[A-Za-z0-9_]+")) throw new IllegalArgumentException("Bad file name");
        View v = a.getWindow().getDecorView();
        Bitmap b = Bitmap.createBitmap(v.getWidth(), v.getHeight(), Bitmap.Config.ARGB_8888);
        CountDownLatch done = new CountDownLatch(1);
        int[] status = {-1};
        runOnMainSync(() -> {
            try {
                PixelCopy.request(a.getWindow(), b, value -> {
                    status[0] = value;
                    done.countDown();
                }, new Handler(Looper.getMainLooper()));
            } catch (IllegalArgumentException unavailable) {
                done.countDown();
            }
        });
        if (!done.await(4, TimeUnit.SECONDS) || status[0] != PixelCopy.SUCCESS)
            throw new IOException("PixelCopy status " + status[0]);
        File file = new File(a.getExternalFilesDir(null), "test_" + name + ".png");
        try (FileOutputStream stream = new FileOutputStream(file)) {
            if (!b.compress(Bitmap.CompressFormat.PNG, 100, stream)) throw new IOException("PNG");
        }
        b.recycle();
        Bundle info = new Bundle();
        info.putString("Screenshot", file.getAbsolutePath());
        sendStatus(1, info);
    }
}
