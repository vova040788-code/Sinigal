package ru.rekto.controller;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.net.nsd.NsdManager;
import android.net.nsd.NsdServiceInfo;
import android.net.wifi.WifiManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public class SetupActivity extends Activity {

    private EditText input;
    private TextView status;
    private ProgressBar busy;
    private LinearLayout found;
    private Button scanBtn, goBtn;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private final ExecutorService io = Executors.newSingleThreadExecutor();
    private final Map<String, String> devices = new LinkedHashMap<>();

    private NsdManager nsd;
    private NsdManager.DiscoveryListener discovery;
    private WifiManager.MulticastLock mlock;
    private boolean scanning = false;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);

        String saved = Store.host(this);
        if (!saved.isEmpty() && getIntent().getBooleanExtra("force", false) == false) {
            startActivity(new Intent(this, MainActivity.class));
            finish();
            return;
        }

        setContentView(R.layout.activity_setup);
        input   = findViewById(R.id.input);
        status  = findViewById(R.id.status);
        busy    = findViewById(R.id.busy);
        found   = findViewById(R.id.found);
        scanBtn = findViewById(R.id.scan);
        goBtn   = findViewById(R.id.go);

        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        if (!saved.isEmpty()) input.setText(saved);

        scanBtn.setOnClickListener(v -> { if (scanning) stopScan(); else startScan(); });
        goBtn.setOnClickListener(v -> connect(Store.normalize(input.getText().toString())));

        setStatus("Введите адрес контроллера или найдите его в сети.", 0);
    }

    /* ---------------- поиск в сети ---------------- */

    private void startScan() {
        devices.clear();
        found.removeAllViews();
        scanning = true;
        scanBtn.setText(R.string.scan_stop);
        busy.setVisibility(View.VISIBLE);
        setStatus("Ищем колонну в вашей Wi-Fi сети…", 0);

        try {
            WifiManager wm = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
            if (wm != null) {
                mlock = wm.createMulticastLock("rekto-mdns");
                mlock.setReferenceCounted(false);
                mlock.acquire();
            }
        } catch (Throwable ignored) {}

        nsd = (NsdManager) getSystemService(Context.NSD_SERVICE);
        discovery = new NsdManager.DiscoveryListener() {
            @Override public void onStartDiscoveryFailed(String t, int e) { ui.runOnUiThread(() -> {
                setStatus("Не удалось запустить поиск (код " + e + "). Введите адрес вручную.", 2);
                stopScan();
            }); }
            @Override public void onStopDiscoveryFailed(String t, int e) { }
            @Override public void onDiscoveryStarted(String t) { }
            @Override public void onDiscoveryStopped(String t) { }
            @Override public void onServiceLost(NsdServiceInfo s) { }
            @Override public void onServiceFound(NsdServiceInfo s) {
                try { nsd.resolveService(s, resolveListener); } catch (Throwable ignored) {}
            }
        };
        try {
            nsd.discoverServices("_http._tcp.", NsdManager.PROTOCOL_DNS_SD, discovery);
        } catch (Throwable t) {
            setStatus("Поиск недоступен на этом устройстве. Введите адрес вручную.", 2);
            stopScan();
            return;
        }
        ui.postDelayed(() -> { if (scanning) stopScan(); }, 12000);
    }

    private final NsdManager.ResolveListener resolveListener = new NsdManager.ResolveListener() {
        @Override public void onResolveFailed(NsdServiceInfo s, int e) { }
        @Override public void onServiceResolved(NsdServiceInfo s) {
            if (s.getHost() == null) return;
            String host = s.getHost().getHostAddress();
            if (host == null) return;
            int port = s.getPort();
            String addr = port == 80 ? host : host + ":" + port;
            String name = s.getServiceName() == null ? addr : s.getServiceName();
            ui.runOnUiThread(() -> {
                if (devices.containsKey(addr)) return;
                devices.put(addr, name);
                addDeviceRow(name, addr);
                if (name.toLowerCase().contains("rekto") && input.getText().toString().trim().isEmpty())
                    input.setText(addr);
            });
        }
    };

    private void addDeviceRow(String name, String addr) {
        TextView tv = new TextView(this);
        tv.setText(name + "  ·  " + addr);
        tv.setTextColor(0xFFE8ECF4);
        tv.setTextSize(14f);
        tv.setPadding(dp(14), dp(13), dp(14), dp(13));
        tv.setBackgroundResource(R.drawable.row_bg);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(8);
        tv.setLayoutParams(lp);
        tv.setOnClickListener(v -> { input.setText(addr); connect(addr); });
        found.addView(tv);
        setStatus("Найдено устройств: " + devices.size() + ". Нажмите на нужное.", 1);
    }

    private void stopScan() {
        scanning = false;
        scanBtn.setText(R.string.scan);
        busy.setVisibility(View.GONE);
        if (nsd != null && discovery != null) {
            try { nsd.stopServiceDiscovery(discovery); } catch (Throwable ignored) {}
        }
        discovery = null;
        if (mlock != null) { try { if (mlock.isHeld()) mlock.release(); } catch (Throwable ignored) {} mlock = null; }
        if (devices.isEmpty()) setStatus("Устройств не найдено. Введите IP вручную — он показан в мониторе порта при старте платы.", 0);
    }

    /* ---------------- проверка и вход ---------------- */

    private void connect(String addr) {
        if (addr.isEmpty()) { setStatus("Укажите адрес, например 192.168.1.50", 2); return; }
        goBtn.setEnabled(false);
        busy.setVisibility(View.VISIBLE);
        setStatus("Проверяем связь с " + addr + "…", 0);

        io.execute(() -> {
            String err = probe(addr);
            ui.runOnUiThread(() -> {
                busy.setVisibility(View.GONE);
                goBtn.setEnabled(true);
                if (err == null) {
                    Store.setHost(this, addr);
                    startActivity(new Intent(this, MainActivity.class));
                    finish();
                } else {
                    setStatus(err, 2);
                    Toast.makeText(this, R.string.no_link, Toast.LENGTH_SHORT).show();
                }
            });
        });
    }

    /** null = контроллер ответил корректно. */
    static String probe(String addr) {
        HttpURLConnection c = null;
        try {
            URL u = new URL("http://" + addr + "/api/status");
            c = (HttpURLConnection) u.openConnection();
            c.setConnectTimeout(2500);
            c.setReadTimeout(2500);
            c.setRequestProperty("Cache-Control", "no-store");
            int code = c.getResponseCode();
            if (code != 200) return "Контроллер ответил кодом " + code + ". Проверьте адрес.";
            BufferedReader r = new BufferedReader(new InputStreamReader(c.getInputStream(), "UTF-8"));
            StringBuilder sb = new StringBuilder();
            String line;
            while ((line = r.readLine()) != null) sb.append(line);
            r.close();
            if (sb.indexOf("\"sc\"") < 0) return "По этому адресу отвечает не контроллер Ректо.";
            return null;
        } catch (Exception e) {
            return "Нет ответа от " + addr + ". Телефон и плата должны быть в одной Wi-Fi сети 2.4 ГГц.";
        } finally {
            if (c != null) c.disconnect();
        }
    }

    private void setStatus(String text, int kind) {
        status.setText(text);
        int col = kind == 2 ? 0xFFFF8A80 : kind == 1 ? 0xFF9FE8C0 : 0xFF8FA3C8;
        status.setTextColor(col);
    }

    private int dp(int v) { return Math.round(getResources().getDisplayMetrics().density * v); }

    @Override protected void onPause() { super.onPause(); if (scanning) stopScan(); }

    @Override protected void onDestroy() {
        super.onDestroy();
        io.shutdownNow();
        ui.removeCallbacksAndMessages(null);
    }
                                           }
