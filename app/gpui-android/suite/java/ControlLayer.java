package io.github.avias8.harmonyng.android;

import android.graphics.Canvas;
import android.graphics.Paint;
import android.os.Bundle;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.accessibility.AccessibilityNodeInfo;
import android.widget.FrameLayout;
import org.json.JSONArray;
import org.json.JSONException;

/**
 * Accessible counterparts of the controls painted by GPUI. Android owns
 * focus and exploration. Ordinary pointer input stays with the native panel.
 * An activation refers to an exact visible frame and index, never a free-form
 * screen coordinate or retained command.
 */
final class ControlLayer extends FrameLayout {
    private final HarmonyActivity activity;
    private long revision;
    private final Paint outline = new Paint(Paint.ANTI_ALIAS_FLAG);

    ControlLayer(HarmonyActivity activity) {
        super(activity);
        this.activity = activity;
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        setFocusable(false);
        outline.setColor(0xff56d9ff);
        outline.setStyle(Paint.Style.STROKE);
        outline.setStrokeWidth(3 * getResources().getDisplayMetrics().density);
    }

    @Override public boolean dispatchTouchEvent(MotionEvent event) { return false; }

    private final class Control extends View {
        final String title;
        final int role, index;
        final boolean active;

        Control(int index, String title, int role) {
            super(activity);
            this.title = title;
            this.role = role;
            this.index = index;
            active = role == 1 || role == 3 || role == 5 || role == 6 || role == 7;
            setContentDescription(title);
            setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_YES);
            setScreenReaderFocusable(true);
            setEnabled(role != 2);
            setFocusable(active);
            setAccessibilityHeading(role == 4);
            setSelected(role == 5);
            if (active) setOnClickListener(view -> send(0));
        }

        private boolean send(int action) {
            if (getParent() != ControlLayer.this || activity.isFinishing()
                    || !isShown() || !hasWindowFocus() || activity.hasEditor()) return false;
            activity.controlAction(revision, index, action);
            return true;
        }

        @Override public CharSequence getAccessibilityClassName() {
            if (role == 3) return "android.widget.EditText";
            if (role == 6 || role == 7) return "android.widget.Switch";
            if (active || role == 2) return "android.widget.Button";
            return "android.widget.TextView";
        }

        @Override public void onInitializeAccessibilityNodeInfo(AccessibilityNodeInfo info) {
            super.onInitializeAccessibilityNodeInfo(info);
            if (role == 6 || role == 7) {
                info.setCheckable(true);
                info.setChecked(role == 7);
            }
            info.addAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_FORWARD);
            info.addAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_BACKWARD);
        }

        @Override public boolean performAccessibilityAction(int action, Bundle arguments) {
            if (action == AccessibilityNodeInfo.ACTION_SCROLL_FORWARD) return send(1);
            if (action == AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD) return send(-1);
            return super.performAccessibilityAction(action, arguments);
        }

        @Override protected void onDraw(Canvas canvas) {
            if (isFocused() && !isInTouchMode()) {
                float m = outline.getStrokeWidth() / 2;
                canvas.drawRoundRect(m, m, getWidth() - m, getHeight() - m, 12, 12, outline);
            }
        }
    }

    void present(long serial, String json) {
        if (serial <= revision) return;
        revision = serial;
        try {
            JSONArray nodes = new JSONArray(json);
            for (int i = 0; i < nodes.length(); i++) {
                JSONArray row = nodes.getJSONArray(i);
                String name = row.getString(0);
                int role = row.getInt(1);
                Control child = (Control) getChildAt(i);
                if (child == null || child.role != role || !child.title.equals(name)) {
                    if (child != null) removeViewAt(i);
                    child = new Control(i, name, role);
                    addView(child, i);
                }
                LayoutParams rect = new LayoutParams(row.getInt(4), row.getInt(5), Gravity.TOP | Gravity.LEFT);
                rect.leftMargin = row.getInt(2);
                rect.topMargin = row.getInt(3);
                child.setLayoutParams(rect);
            }
            while (getChildCount() > nodes.length()) removeViewAt(getChildCount() - 1);
        } catch (JSONException badFrame) {
            removeAllViews();
        }
    }

    boolean navigate(KeyEvent event) {
        int code = event.getKeyCode();
        if (!hasFocus() && code != KeyEvent.KEYCODE_TAB) return false;
        View focused = findFocus();
        if (code == KeyEvent.KEYCODE_TAB) {
            if (event.getAction() != KeyEvent.ACTION_DOWN) return true;
            int count = getChildCount(), at = indexOfChild(focused);
            if (at < 0 && event.isShiftPressed()) at = count;
            for (int n = 1; n <= count; ++n) {
                View next = getChildAt(Math.floorMod(at + (event.isShiftPressed() ? -n : n), count));
                if (next.isFocusable() && next.requestFocus()) return true;
            }
            return false;
        }
        if (focused == null) return false;
        if (code == KeyEvent.KEYCODE_ENTER || code == KeyEvent.KEYCODE_DPAD_CENTER
                || code == KeyEvent.KEYCODE_SPACE) {
            if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled()) focused.performClick();
            return true;
        }
        if (code == KeyEvent.KEYCODE_PAGE_DOWN || code == KeyEvent.KEYCODE_PAGE_UP) {
            if (event.getAction() == KeyEvent.ACTION_DOWN)
                ((Control)focused).send(code == KeyEvent.KEYCODE_PAGE_DOWN ? 1 : -1);
            return true;
        }
        return false;
    }
}
