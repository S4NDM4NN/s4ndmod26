package com.s4ndmod.client;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Build;

import org.json.JSONObject;

import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;

/**
 * Keeps players on the current build.  The game's native code lives in the APK (a downloaded .so cannot be loaded), so an
 * old app cannot be fixed from the server: it has to be updated from the store.
 *
 * Two checks, both ending at the store page of whichever store this build came from:
 *   - at start the app reads a small manifest from the website ({"latest": N, "min": N, "play": url, "quest": url}, N being
 *     the app's versionCode).  Below "min" is a blocking screen (it comes back until the app is updated); below "latest" is
 *     a dismissible prompt, shown at most once a day per release.
 *   - a server can require a minimum build (cvar sv_minClientBuild); the engine refuses the connection and calls
 *     showServerPrompt, which says so and offers the same store page.
 *
 * The last manifest is kept, so a blocking minimum still applies without a network.  A failed fetch never blocks anyone.
 */
public class S4ndUpdate {
    private static final String MANIFEST = "https://s4ndmod.com/client-manifest.json";
    private static final String PLAY_PACKAGE = "com.s4ndmod.client";
    private static final String PREFS = "s4nd_update";
    private static final long NAG_EVERY_MS = 24L * 60 * 60 * 1000;

    private static AlertDialog shown;

    /** This install's build number: the versionCode the stores compare. */
    public static int buildCode(Context c) {
        try {
            android.content.pm.PackageInfo pi = c.getPackageManager().getPackageInfo(c.getPackageName(), 0);
            return (int) (Build.VERSION.SDK_INT >= 28 ? pi.getLongVersionCode() : pi.versionCode);
        } catch (Exception e) {
            return 0;
        }
    }

    private static boolean isQuest() {
        return "Oculus".equalsIgnoreCase(Build.MANUFACTURER) || "Meta".equalsIgnoreCase(Build.MANUFACTURER);
    }

    private static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    /** Called when the activity starts and again when it comes back to the front. */
    public static void check(final Activity a) {
        final int have = buildCode(a);
        if (have <= 0) return;
        // Debug builds only (never the store builds): launch extras fakeMin / fakeLatest stand in for the manifest, for testing.
        if ((a.getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) != 0 && a.getIntent() != null
            && a.getIntent().hasExtra("fakeMin")) {
            prefs(a).edit().putInt("min", a.getIntent().getIntExtra("fakeMin", 0))
                .putInt("latest", a.getIntent().getIntExtra("fakeLatest", 0)).putLong("nagAt", 0).apply();
        }
        applyKnown(a, have);                              // the last manifest we saw: a block holds without a network
        new Thread(new Runnable() {
            @Override public void run() {
                try {
                    String body = fetch(MANIFEST);
                    JSONObject j = new JSONObject(body);
                    SharedPreferences.Editor e = prefs(a).edit();
                    e.putInt("latest", j.optInt("latest", 0)).putInt("min", j.optInt("min", 0));
                    e.putString("play", j.optString("play", "")).putString("quest", j.optString("quest", ""));
                    e.apply();
                } catch (Exception ignored) {
                    return;                               // offline, or the site is down: nobody is held up for that
                }
                a.runOnUiThread(new Runnable() { @Override public void run() { applyKnown(a, have); } });
            }
        }, "s4nd-update").start();
    }

    private static void applyKnown(Activity a, int have) {
        SharedPreferences p = prefs(a);
        int min = p.getInt("min", 0), latest = p.getInt("latest", 0);
        if (min > 0 && have < min) {
            show(a, true, "Update required",
                 "This version of S4NDMoD is too old to play. Update it from the store to keep playing.");
        } else if (latest > 0 && have < latest) {
            long now = System.currentTimeMillis();
            if (p.getInt("nagRelease", 0) == latest && now - p.getLong("nagAt", 0) < NAG_EVERY_MS) return;
            p.edit().putInt("nagRelease", latest).putLong("nagAt", now).apply();
            show(a, false, "Update available", "A newer version of S4NDMoD is available.");
        }
    }

    /** The engine calls this when a server needs a newer build than this one (see CL_ParseGamestate). */
    public static void showServerPrompt(final Activity a, final int needed) {
        a.runOnUiThread(new Runnable() {
            @Override public void run() {
                show(a, false, "Update required for this server",
                     "This server needs a newer version of S4NDMoD (build " + needed + " or later; you have " + buildCode(a)
                     + "). Update it from the store, then join again.");
            }
        });
    }

    private static synchronized void show(final Activity a, final boolean blocking, String title, String message) {
        if (a.isFinishing()) return;
        if (shown != null && shown.isShowing()) {
            if (blocking) shown.dismiss(); else return;   // a blocking one replaces a soft one, never the other way
        }
        AlertDialog.Builder b = new AlertDialog.Builder(a).setTitle(title).setMessage(message).setCancelable(!blocking);
        b.setPositiveButton("Update", null);              // set below: a blocking dialog must stay up when it is tapped
        if (!blocking) b.setNegativeButton("Later", null);
        shown = b.create();
        shown.show();
        shown.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(new android.view.View.OnClickListener() {
            @Override public void onClick(android.view.View v) {
                openStore(a);
                if (!blocking && shown != null) shown.dismiss();
            }
        });
    }

    private static void openStore(Activity a) {
        SharedPreferences p = prefs(a);
        String url = isQuest() ? p.getString("quest", "") : p.getString("play", "");
        if (url.isEmpty()) {
            url = isQuest() ? "https://www.meta.com/experiences/" : "market://details?id=" + PLAY_PACKAGE;
        }
        try {
            a.startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)));
        } catch (Exception e) {                           // no store app that takes market:// (or a bad url): the web page of the listing
            try {
                a.startActivity(new Intent(Intent.ACTION_VIEW,
                    Uri.parse("https://play.google.com/store/apps/details?id=" + PLAY_PACKAGE)));
            } catch (Exception ignored) { }
        }
    }

    private static String fetch(String url) throws Exception {
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setConnectTimeout(5000);
        c.setReadTimeout(5000);
        c.setUseCaches(false);
        try {
            if (c.getResponseCode() != 200) throw new Exception("http " + c.getResponseCode());
            InputStream in = c.getInputStream();
            java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
            byte[] buf = new byte[2048];
            int n, total = 0;
            while ((n = in.read(buf)) > 0 && (total += n) < 16384) out.write(buf, 0, n);
            return out.toString("UTF-8");
        } finally {
            c.disconnect();
        }
    }
}
