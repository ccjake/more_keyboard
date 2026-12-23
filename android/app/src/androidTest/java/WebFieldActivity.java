package io.github.ccjake.morekeyboard;

import android.app.Activity;
import android.net.Uri;
import android.os.Bundle;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputConnectionWrapper;
import android.view.inputmethod.InputMethodManager;
import android.webkit.WebView;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.InputStream;

/** A text area of a web page, in another process than the keyboard. In Java: the test package has no Kotlin library. */
public class WebFieldActivity extends Activity {
    private WebView web;
    private TextView state;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(0, 400, 0, 0);
        state = new TextView(this);
        root.addView(state);
        if (getIntent().getBooleanExtra("image", false)) {
            imageField(root);
            return;
        }
        if (getIntent().getBooleanExtra("silent", false)) {
            silentField(root);
            return;
        }
        web = new WebView(this);
        web.getSettings().setJavaScriptEnabled(true);
        root.addView(web, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 700));
        setContentView(root);
        StringBuilder words = new StringBuilder();
        for (int i = 0; i < 30; i++) words.append("wort ");
        web.loadDataWithBaseURL(null, "<meta name=viewport content='width=device-width'><body style='margin:0'>"
            + "<textarea id=t cols=20 rows=8 style='font:20px monospace' "
            + "onfocus=\"setTimeout(()=>t.setSelectionRange(68,68),300)\">" + words + "</textarea>", "text/html", "utf-8", null);
        web.requestFocus();
        poll();
    }

    /** A text field that does not tell where its cursor is on the screen, as some apps' own editors. */
    private void silentField(LinearLayout root) {
        EditText field = new EditText(this) {
            @Override
            public InputConnection onCreateInputConnection(EditorInfo info) {
                return new InputConnectionWrapper(super.onCreateInputConnection(info), false) {
                    @Override
                    public boolean requestCursorUpdates(int mode) {
                        return false;
                    }

                    @Override
                    public boolean requestCursorUpdates(int mode, int filter) {
                        return false;
                    }
                };
            }

            @Override
            protected void onSelectionChanged(int start, int end) {
                if (state != null) state.setText("web s " + start + " " + end);
            }
        };
        root.addView(field);
        setContentView(root);
        StringBuilder words = new StringBuilder();
        for (int i = 0; i < 60; i++) words.append("wort ");
        field.setText(words);
        field.requestFocus();
        field.setSelection(150);
    }

    /** A text field that takes images, as chat apps have it. Shows how long the image is. */
    private void imageField(LinearLayout root) {
        EditText field = new EditText(this);
        field.setOnReceiveContentListener(new String[] {"image/*"}, (view, payload) -> {
            Uri uri = payload.getClip().getItemAt(0).getUri();
            try (InputStream in = getContentResolver().openInputStream(uri)) {
                state.setText("web image " + in.readAllBytes().length);
            } catch (Exception e) {
                state.setText("web failed " + e);
            }
            return null;
        });
        root.addView(field);
        setContentView(root);
        state.setText("web empty");
        field.requestFocus();
        field.postDelayed(() -> getSystemService(InputMethodManager.class).showSoftInput(field, 0), 500);
    }

    private void poll() {
        if (isDestroyed()) return;
        web.evaluateJavascript("document.activeElement.id + ' ' + t.selectionStart + ' ' + t.selectionEnd",
            value -> state.setText("web " + value.replace("\"", "")));
        web.postDelayed(this::poll, 100);
    }
}
