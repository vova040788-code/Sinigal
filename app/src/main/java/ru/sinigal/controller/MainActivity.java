package ru.sinigal.controller;

import android.annotation.SuppressLint;
import android.app.Activity;
import android.content.Intent;
import android.graphics.Bitmap;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.view.KeyEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.webkit.JavascriptInterface;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

public class MainActivity extends Activity {

    private WebView web;
    private LinearLayout errorBox;
    private TextView errorText, hostLabel, dot;
    private ProgressBar progress;
    private ImageButton awakeBtn, muteBtn, fsBtn;
    private boolean pageOk = false;
    private boolean errorShown = false;
    private boolean awake;
    private boolean immersive;
    private boolean muted = false;

    @SuppressLint({"SetJavaScriptEnabled", "AddJavascriptInterface"})
    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        if (Store.host(this).isEmpty()) {
            startActivity(new Intent(this, SetupActivity.class).putExtra("force", true));
            finish();
            return;
        }
        setContentView(R.layout.activity_main);

        web       = findViewById(R.id.web);
        errorBox  = findViewById(R.id.error_box);
        errorText = findViewById(R.id.error_text);
        hostLabel = findViewById(R.id.host);
        dot       = findViewById(R.id.dot);
        progress  = findViewById(R.id.progress);
        awakeBtn  = findViewById(R.id.awake);
        muteBtn   = findViewById(R.id.mute);
        fsBtn     = findViewById(R.id.fullscreen);

        hostLabel.setText(Store.host(this));

        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setUseWideViewPort(true);
        s.setLoadWithOverviewMode(true);
        s.setSupportZoom(false);
        s.setBuiltInZoomControls(false);
        s.setAllowFileAccess(false);
        s.setAllowContentAccess(false);
        s.setGeolocationEnabled(false);
        s.setMediaPlaybackRequiresUserGesture(false);
        s.setCacheMode(WebSettings.LOAD_DEFAULT);
        s.setMixedContentMode(WebSettings.MIXED_CONTENT_NEVER_ALLOW);
        web.setBackgroundColor(0xFF0F1420);
        web.setOverScrollMode(View.OVER_SCROLL_NEVER);
        web.addJavascriptInterface(new Bridge(), "SinigalApp");
        if (BuildConfig.DEBUG) WebView.setWebContentsDebuggingEnabled(true);

        web.setWebChromeClient(new WebChromeClient() {
            @Override public void onProgressChanged(WebView v, int p) {
                progress.setProgress(p);
                progress.setVisibility(p >= 100 ? View.GONE : View.VISIBLE);
            }
        });

        web.setWebViewClient(new WebViewClient() {
            @Override public boolean shouldOverrideUrlLoading(WebView v, String url) { return route(url); }
            @Override public boolean shouldOverrideUrlLoading(WebView v, WebResourceRequest r) {
                return r.isForMainFrame() && route(r.getUrl().toString());
            }
            @Override public void onPageStarted(WebView v, String url, Bitmap fav) { pageOk = false; }
            @Override public void onPageFinished(WebView v, String url) {
                if (pageOk || !errorShown) {
                    errorBox.setVisibility(View.GONE);
                    web.setVisibility(View.VISIBLE);
                    setDot(true);
                }
                pushFullscreenToPage();
                syncMuteFromPage();
            }
            @SuppressWarnings("deprecation")
            @Override public void onReceivedError(WebView v, int code, String desc, String url) {
                if (Build.VERSION.SDK_INT < 23) fail("Нет связи с контроллером.");
            }
            @Override public void onReceivedError(WebView v, WebResourceRequest r, WebResourceError e) {
                if (r.isForMainFrame()) fail("Контроллер не отвечает.");
            }
        });

        web.setDownloadListener((url, ua, cd, mime, len) -> openExternal(url));

        findViewById(R.id.refresh).setOnClickListener(v -> reload());
        findViewById(R.id.setup).setOnClickListener(v ->
                startActivity(new Intent(this, SetupActivity.class).putExtra("force", true)));
        findViewById(R.id.retry).setOnClickListener(v -> reload());
        findViewById(R.id.change).setOnClickListener(v ->
                startActivity(new Intent(this, SetupActivity.class).putExtra("force", true)));
        awakeBtn.setOnClickListener(v -> { awake = !awake; Store.setAwake(this, awake); applyAwake(); });
        muteBtn.setOnClickListener(v -> toggleMute());
        fsBtn.setOnClickListener(v -> setImmersive(!immersive));

        awake = Store.awake(this);
        immersive = Store.fullscreen(this);
        applyAwake();
        applyImmersive();
        updateMuteIcon();
        reload();
    }

    /* ---------- мост для страницы ---------- */

    private final class Bridge {
        @JavascriptInterface public void toggleFullscreen() {
            runOnUiThread(() -> setImmersive(!immersive));
        }
        @JavascriptInterface public void onMuteChanged(boolean m) {
            runOnUiThread(() -> { muted = m; updateMuteIcon(); });
        }
    }

    private void toggleMute() {
        if (web == null) return;
        web.evaluateJavascript("window.sinToggleMute ? window.sinToggleMute() : null", value -> {
            if (value != null && !"null".equals(value)) {
                muted = "true".equals(value);
                updateMuteIcon();
            }
        });
    }

    private void syncMuteFromPage() {
        if (web == null) return;
        web.evaluateJavascript("window.sinGetMute ? window.sinGetMute() : false", value -> {
            muted = "true".equals(value);
            updateMuteIcon();
        });
    }

    private void updateMuteIcon() {
        muteBtn.setImageResource(muted ? R.drawable.ic_sound_off : R.drawable.ic_sound_on);
        muteBtn.setColorFilter(muted ? 0xFF5E6C87 : 0xFFFFD24D);
        muteBtn.setContentDescription(getString(muted ? R.string.sound_off : R.string.sound_on));
    }

    /* ---------- полный экран ---------- */

    private void setImmersive(boolean on) {
        immersive = on;
        Store.setFullscreen(this, on);
        applyImmersive();
    }

    @SuppressWarnings("deprecation")
    private void applyImmersive() {
        Window w = getWindow();
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController c = w.getInsetsController();
            if (c != null) {
                if (immersive) {
                    c.hide(WindowInsets.Type.systemBars());
                    c.setSystemBarsBehavior(
                            WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                } else {
                    c.show(WindowInsets.Type.systemBars());
                }
            }
        } else {
            View d = w.getDecorView();
            if (immersive) {
                d.setSystemUiVisibility(
                        View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                        | View.SYSTEM_UI_FLAG_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                        | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
            } else {
                d.setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
            }
        }
        fsBtn.setImageResource(immersive ? R.drawable.ic_fs_exit : R.drawable.ic_fs_enter);
        fsBtn.setColorFilter(immersive ? 0xFFFFD24D : 0xFF8FA3C8);
        fsBtn.setContentDescription(getString(immersive ? R.string.fs_exit : R.string.fs_enter));
        pushFullscreenToPage();
    }

    private void pushFullscreenToPage() {
        if (web == null) return;
        web.evaluateJavascript("window.sinFsSync && window.sinFsSync(" + immersive + ")", null);
    }

    @Override public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus && immersive) applyImmersive();
    }

    /* ---------- прочее ---------- */

    private void fail(String msg) {
        errorShown = true;
        errorText.setText(msg + "\nАдрес: " + Store.host(this) +
                "\n\nПроверьте, что телефон в той же Wi-Fi сети, плата включена, а процесс не в режиме точки доступа Sinigal.");
        errorBox.setVisibility(View.VISIBLE);
        web.setVisibility(View.GONE);
        setDot(false);
        progress.setVisibility(View.GONE);
    }

    private void reload() {
        errorShown = false;
        pageOk = true;
        errorBox.setVisibility(View.GONE);
        web.setVisibility(View.VISIBLE);
        progress.setVisibility(View.VISIBLE);
        web.loadUrl(Store.baseUrl(this));
    }

    private void setDot(boolean ok) {
        dot.setTextColor(ok ? 0xFF2ECC71 : 0xFFFF4136);
        hostLabel.setTextColor(ok ? 0xFF8FA3C8 : 0xFFFF8A80);
    }

    private boolean route(String url) {
        if (url == null) return false;
        Uri u = Uri.parse(url);
        String h = u.getHost();
        String mine = Store.host(this);
        int colon = mine.indexOf(':');
        if (colon > 0) mine = mine.substring(0, colon);
        if (h != null && (h.equalsIgnoreCase(mine) || h.equalsIgnoreCase("sinigal.local"))) return false;
        openExternal(url);
        return true;
    }

    private void openExternal(String url) {
        try { startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url))); } catch (Throwable ignored) {}
    }

    private void applyAwake() {
        if (awake) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        awakeBtn.setImageResource(awake ? R.drawable.ic_awake_on : R.drawable.ic_awake_off);
        awakeBtn.setColorFilter(awake ? 0xFFFFD24D : 0xFF8FA3C8);
        awakeBtn.setContentDescription(getString(awake ? R.string.awake_on : R.string.awake_off));
    }

    @Override public boolean onKeyDown(int k, KeyEvent e) {
        if (k == KeyEvent.KEYCODE_BACK) {
            if (web != null && web.canGoBack()) { web.goBack(); return true; }
            if (immersive) { setImmersive(false); return true; }
        }
        return super.onKeyDown(k, e);
    }

    @Override protected void onResume() {
        super.onResume();
        if (web != null) web.onResume();
        if (immersive) applyImmersive();
    }

    @Override protected void onPause() {
        if (web != null) web.onPause();
        super.onPause();
    }

    @Override protected void onDestroy() {
        if (web != null) { web.removeJavascriptInterface("SinigalApp"); web.stopLoading(); web.destroy(); }
        super.onDestroy();
    }
}
