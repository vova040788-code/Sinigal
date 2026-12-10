package ru.rekto.controller;

import android.annotation.SuppressLint;
import android.app.Activity;
import android.content.Intent;
import android.graphics.Bitmap;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowManager;
import android.webkit.DownloadListener;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Button;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

public class MainActivity extends Activity {

    private WebView web;
    private LinearLayout errorBox;
    private TextView errorText, hostLabel, dot;
    private ProgressBar progress;
    private ImageButton awakeBtn;
    private boolean pageOk = false;
    private boolean awake;

    @SuppressLint("SetJavaScriptEnabled")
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
                if (pageOk || !errorShown) { errorBox.setVisibility(View.GONE); web.setVisibility(View.VISIBLE); setDot(true); }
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
        findViewById(R.id.setup).setOnClickListener(v -> {
            startActivity(new Intent(this, SetupActivity.class).putExtra("force", true));
        });
        findViewById(R.id.retry).setOnClickListener(v -> reload());
        findViewById(R.id.change).setOnClickListener(v ->
                startActivity(new Intent(this, SetupActivity.class).putExtra("force", true)));
        awakeBtn.setOnClickListener(v -> { awake = !awake; Store.setAwake(this, awake); applyAwake(); });

        awake = Store.awake(this);
        applyAwake();
        reload();
    }

    private boolean errorShown = false;

    private void fail(String msg) {
        errorShown = true;
        errorText.setText(msg + "\nАдрес: " + Store.host(this) +
                "\n\nПроверьте, что телефон в той же Wi-Fi сети, плата включена, а процесс не в режиме точки доступа Rekto.");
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
        if (h != null && (h.equalsIgnoreCase(mine) || h.equalsIgnoreCase("rekto.local"))) return false;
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
        if (k == KeyEvent.KEYCODE_BACK && web != null && web.canGoBack()) { web.goBack(); return true; }
        return super.onKeyDown(k, e);
    }

    @Override protected void onResume() { super.onResume(); if (web != null) web.onResume(); }
    @Override protected void onPause() { if (web != null) web.onPause(); super.onPause(); }
    @Override protected void onDestroy() {
        if (web != null) { web.stopLoading(); web.destroy(); }
        super.onDestroy();
    }
                                 }
