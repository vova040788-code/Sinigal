package ru.rekto.controller;

import android.content.Context;
import android.content.SharedPreferences;

public final class Store {
    private static final String FILE = "rekto";
    private static final String K_HOST = "host";
    private static final String K_AWAKE = "awake";

    private Store() {}

    private static SharedPreferences p(Context c) {
        return c.getApplicationContext().getSharedPreferences(FILE, Context.MODE_PRIVATE);
    }

    public static String host(Context c) { return p(c).getString(K_HOST, ""); }

    public static void setHost(Context c, String h) {
        p(c).edit().putString(K_HOST, h == null ? "" : h.trim()).apply();
    }

    public static boolean awake(Context c) { return p(c).getBoolean(K_AWAKE, true); }

    public static void setAwake(Context c, boolean v) { p(c).edit().putBoolean(K_AWAKE, v).apply(); }

    /** Приводит ввод пользователя к виду host[:port] без схемы и хвостов. */
    public static String normalize(String raw) {
        if (raw == null) return "";
        String s = raw.trim();
        if (s.isEmpty()) return "";
        s = s.replaceFirst("(?i)^https?://", "");
        int slash = s.indexOf('/');
        if (slash >= 0) s = s.substring(0, slash);
        while (s.endsWith(".")) s = s.substring(0, s.length() - 1);
        return s.trim();
    }

    public static String baseUrl(Context c) { return "http://" + host(c) + "/"; }
            }
