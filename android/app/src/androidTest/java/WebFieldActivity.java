package io.github.ccjake.morekeyboard;

import android.app.Activity;
import android.os.Bundle;
import android.view.ViewGroup;
import android.webkit.WebView;
import android.widget.LinearLayout;
import android.widget.TextView;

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

    private void poll() {
        if (isDestroyed()) return;
        web.evaluateJavascript("document.activeElement.id + ' ' + t.selectionStart + ' ' + t.selectionEnd",
            value -> state.setText("web " + value.replace("\"", "")));
        web.postDelayed(this::poll, 100);
    }
}
