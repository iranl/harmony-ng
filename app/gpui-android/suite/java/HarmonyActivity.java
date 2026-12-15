package io.github.avias8.harmonyng.android;

import android.app.NativeActivity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.ClipData;
import android.content.ClipDescription;
import android.content.ClipboardManager;
import android.os.Build;
import android.os.PersistableBundle;
import android.view.KeyEvent;
import android.widget.Toast;
import android.net.Uri;
import java.io.File;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.Files;
import android.text.InputType;
import android.view.View;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;

/** One Android window hosts the GPUI Companion and Setup views. */
public final class HarmonyActivity extends NativeActivity {
    private AlertDialog editor;
    private long document;
    private int limit;
    private File export;
    private boolean importing;
    private static final int PICK = 2001;
    private native void complete(long request, byte[] value);
    private native void navigateBack();
    native void controlAction(long revision, int index, int action);
    private ControlLayer controls;
    boolean hasEditor() { return editor != null || document != 0; }

    public void controls(long revision, String json) {
        runOnUiThread(() -> {
            if (isFinishing() || isDestroyed()) return;
            if (controls == null) {
                controls = new ControlLayer(this);
                addContentView(controls, new android.view.ViewGroup.LayoutParams(-1, -1));
            }
            controls.present(revision, json);
        });
    }
    private boolean backReady;

    public void listenForBack() {
        runOnUiThread(() -> {
            if (backReady || isDestroyed()) return;
            backReady = true;
            if (Build.VERSION.SDK_INT >= 33) {
                getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
                    android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, this::navigateBack);
            }
        });
    }

    @Override public boolean dispatchKeyEvent(KeyEvent event) {
        if (controls != null && !hasEditor() && controls.navigate(event)) return true;
        if (backReady && editor == null && event.getKeyCode() == KeyEvent.KEYCODE_BACK) {
            if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled()) navigateBack();
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @SuppressWarnings("deprecation")
    @Override public void onBackPressed() {
        if (backReady) navigateBack();
        else super.onBackPressed();
    }

    public void hint(String text) {
        runOnUiThread(() -> Toast.makeText(this, text, Toast.LENGTH_SHORT).show());
    }

    public void tapFeedback() {
        runOnUiThread(() -> {
            if (!isDestroyed() && hasWindowFocus()) {
                getWindow().getDecorView().performHapticFeedback(
                    android.view.HapticFeedbackConstants.VIRTUAL_KEY);
            }
        });
    }

    public void keepAwake(boolean enabled) {
        runOnUiThread(() -> {
            if (isDestroyed() || isFinishing()) return;
            if (enabled) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        });
    }

    public void minimizePanel() {
        runOnUiThread(() -> moveTaskToBack(true));
    }

    // Called only from an explicit Paste action. Do not coerce a URI into
    // content, follow a provider or touch the clipboard on focus changes.
    public String pasteText() {
        try {
            ClipData clip = getSystemService(ClipboardManager.class).getPrimaryClip();
            if (clip == null || clip.getItemCount() == 0) return "";
            CharSequence value = clip.getItemAt(0).getText();
            return value == null || value.length() > 16384 ? "" : value.toString();
        } catch (RuntimeException unavailable) {
            return "";
        }
    }

    public boolean copyText(String value) {
        try {
            ClipData clip = ClipData.newPlainText("Harmony-NG", value);
            PersistableBundle flags = new PersistableBundle();
            flags.putBoolean(ClipDescription.EXTRA_IS_SENSITIVE, true);
            clip.getDescription().setExtras(flags);
            getSystemService(ClipboardManager.class).setPrimaryClip(clip);
            return true;
        } catch (RuntimeException unavailable) {
            return false;
        }
    }

    // A Hub can provide a release URL. Never treat it as an Android intent,
    // a local file or an arbitrary scheme. Do not pass authentication headers.
    public void openPage(String url) {
        runOnUiThread(() -> {
            try {
                if (!PageLink.allowed(url)) throw new IllegalArgumentException();
                Uri uri = Uri.parse(url);
                startActivity(new Intent(Intent.ACTION_VIEW, uri).addCategory(Intent.CATEGORY_BROWSABLE));
            } catch (RuntimeException unavailable) {
                Toast.makeText(this, "Cannot open this link on this device.", Toast.LENGTH_SHORT).show();
            }
        });
    }

    // Only the separate lab package has simulated Setup screens.
    public String example() {
        if (!getPackageName().endsWith(".lab")) return "";
        String name = getIntent().getStringExtra("example");
        return name != null && name.matches("[a-z0-9-]{1,48}") ? name : "";
    }

    public int prepareRuntime() throws Exception {
        return SetupRuntime.prepare(this);
    }

    public byte[] remoteRuntime() throws Exception {
        return SetupRuntime.handset(this);
    }

    public String remoteNetwork() {
        if (getPackageName().endsWith(".lab")) return "usb";
        return RemoteNetwork.inspect(this);
    }

    public long backupSpace() {
        return getFilesDir().getUsableSpace();
    }

    public int countRemoteHid() {
        return HubUsb.countRemotes(this);
    }

    public HubUsb openHid(boolean prompt, boolean remote) {
        return HubUsb.open(this, prompt, remote);
    }

    public byte[] vault(String scope, String operation, String id, byte[] data) throws Exception {
        if (getPackageName().endsWith(".lab") && scope.equals("companion")
                && operation.equals("write") &&
                (example().equals("vault-unavailable") ||
                 example().equals("vault-full") && data.length > 16)) {
            Arrays.fill(data, (byte) 0);
            throw new java.io.IOException("Simulated storage failure");
        }
        return SealedStore.apply(this, scope, operation, id, data);
    }

    // GPUI owns the view. A system editor supplies IME composition, selection,
    // paste, accessibility and hardware keyboard support on phones and Quest.
    public void interact(long request, String mode, String label, byte[] data) {
        runOnUiThread(() -> {
            try {
                if (isFinishing() || isDestroyed() || editor != null || document != 0) {
                    complete(request, null);
                    return;
                }
                if ("backup-open".equals(mode) || "backup-save".equals(mode)) {
                    boolean save = mode.equals("backup-save");
                    Intent pick = new Intent(save ? Intent.ACTION_CREATE_DOCUMENT : Intent.ACTION_OPEN_DOCUMENT)
                        .addCategory(Intent.CATEGORY_OPENABLE).setType("application/zip")
                        .putExtra(Intent.EXTRA_LOCAL_ONLY, true);
                    if (save) pick.putExtra(Intent.EXTRA_TITLE, "Harmony-NG-settings.zip");
                    if (pick.resolveActivity(getPackageManager()) == null) {
                        complete(request, new byte[0]);
                        return;
                    }
                    export = save ? new File(new String(data, StandardCharsets.UTF_8)) : null;
                    importing = !save;
                    document = request;
                    startActivityForResult(pick, PICK);
                    return;
                }
                if (mode.startsWith("file:")) {
                    limit = Integer.parseInt(mode.substring(5));
                    if (limit < 1 || limit > 16 * 1024 * 1024) throw new IllegalArgumentException();
                    Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT)
                        .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
                        .putExtra(Intent.EXTRA_LOCAL_ONLY, true);
                    if (pick.resolveActivity(getPackageManager()) == null) {
                        complete(request, new byte[0]);
                        return;
                    }
                    document = request;
                    startActivityForResult(pick, PICK);
                    return;
                }
                edit(request, mode, label, data);
            } catch (RuntimeException e) {
                if (document == request) {
                    document = 0;
                    export = null;
                    importing = false;
                    complete(request, new byte[0]);
                } else {
                    complete(request, null);
                }
            } finally {
                Arrays.fill(data, (byte) 0);
            }
        });
    }

    @Override protected void onActivityResult(int requestCode, int result, Intent data) {
        super.onActivityResult(requestCode, result, data);
        if (requestCode != PICK || document == 0) return;
        long id = document;
        File archive = export;
        boolean restore = importing;
        export = null;
        importing = false;
        document = 0;
        Uri uri = data == null ? null : data.getData();
        if (result != RESULT_OK || uri == null || !"content".equals(uri.getScheme())) {
            complete(id, null);
            return;
        }
        if (archive != null || restore) {
            new Thread(() -> transferSettings(id, archive, uri), "Settings file").start();
            return;
        }
        int max = limit;
        new Thread(() -> {
            try (InputStream stream = getContentResolver().openInputStream(uri)) {
                byte[] bytes = SetupRuntime.bounded(stream, max);
                complete(id, bytes);
                Arrays.fill(bytes, (byte) 0);
            } catch (Exception e) {
                complete(id, new byte[0]);
            }
        }, "Harmony document").start();
    }

    private void transferSettings(long id, File archive, Uri uri) {
        File stage = null;
        try {
            if (archive != null) {
                byte[] expected;
                try (OutputStream out = getContentResolver().openOutputStream(uri, "wt")) {
                    expected = BackupPair.write(getFilesDir(), archive, out);
                }
                try (InputStream in = getContentResolver().openInputStream(uri)) {
                    BackupPair.read(in, null, expected);
                }
                complete(id, new byte[]{1});
                return;
            }
            stage = Files.createTempDirectory(getFilesDir().toPath(), "settings-import-").toFile();
            try (InputStream in = getContentResolver().openInputStream(uri)) {
                String name = BackupPair.read(in, stage, null);
                complete(id, new File(stage, name).getPath().getBytes(StandardCharsets.UTF_8));
            }
        } catch (Exception failure) {
            if (stage != null) {
                File[] files = stage.listFiles();
                if (files != null) for (File file : files) file.delete();
                stage.delete();
            }
            complete(id, new byte[0]);
        }
    }

    private void edit(long request, String mode, String label, byte[] data) {
        boolean secret = "password".equals(mode);
        EditText field = new EditText(this);
        field.setHint(label);
        field.setSingleLine(true);
        field.setSaveEnabled(false);
        field.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO_EXCLUDE_DESCENDANTS);
        field.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS |
            (secret ? InputType.TYPE_TEXT_VARIATION_PASSWORD : InputType.TYPE_TEXT_VARIATION_NORMAL));
        field.setImeOptions(EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING |
            EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        field.setText(new String(data, StandardCharsets.UTF_8));
        field.setSelection(field.length());
        int margin = (int) (20 * getResources().getDisplayMetrics().density);
        android.widget.FrameLayout box = new android.widget.FrameLayout(this);
        box.setPadding(margin, 0, margin, 0);
        box.addView(field);
        AlertDialog dialog = new AlertDialog.Builder(this)
            .setTitle(label)
            .setView(box)
            .setPositiveButton("Done", (d, which) -> {
                byte[] value = field.getText().toString().getBytes(StandardCharsets.UTF_8);
                complete(request, value);
                Arrays.fill(value, (byte) 0);
            })
            .setNegativeButton("Cancel", null).create();
        dialog.setOnDismissListener(d -> {
            field.getText().clear();
            editor = null;
            complete(request, null);
        });
        field.setOnEditorActionListener((v, action, key) -> {
            if (action != EditorInfo.IME_ACTION_DONE && action != EditorInfo.IME_NULL) return false;
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).performClick();
            return true;
        });
        if (secret) dialog.getWindow().addFlags(WindowManager.LayoutParams.FLAG_SECURE);
        dialog.getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE);
        field.requestFocus();
        dialog.show();
        editor = dialog;
    }

    @Override protected void onDestroy() {
        if (document != 0) complete(document, null);
        if (editor != null) editor.dismiss();
        super.onDestroy();
    }
}
