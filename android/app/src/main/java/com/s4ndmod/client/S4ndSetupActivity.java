package com.s4ndmod.client;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.ConnectivityManager;
import android.os.Bundle;
import android.os.StatFs;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.net.HttpURLConnection;
import java.net.URL;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.List;
import java.util.regex.Pattern;

/**
 * The app's entry point.  The game needs two files that are not in the app: the free multiplayer demo's base pak
 * (main/demopak0.pk3) and the current S4NDMoD mod pk3 (s4ndmod26/s4ndmod26_<version>.pk3).  If either is missing this
 * screen downloads it from s4ndmod.com (the same list the desktop launcher uses: GET /api/manifest), checks its sha256,
 * and then starts the game.  With both present it starts the game at once.
 *
 * Only files the player lacks are fetched, and only the two kinds named above: the manifest comes from the network, so
 * a path is used only if it matches one of those names exactly.  An interrupted download resumes where it stopped.
 */
public class S4ndSetupActivity extends Activity {
    private static final String DEFAULT_SITE = "https://s4ndmod.com";
    private static final Pattern DEMO = Pattern.compile("^main/demopak0\\.pk3$");
    private static final Pattern MOD = Pattern.compile("^s4ndmod26/s4ndmod26_[A-Za-z0-9._-]+\\.pk3$");
    private static final long ROUGH_SIZE_MB = 72;

    private TextView status;
    private ProgressBar bar;
    private Button button;
    private volatile boolean stopped;
    private Thread worker;

    // ---- screen ----

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        // the Quest shows this in a window about 1900dp wide: draw everything bigger there
        final float sc = getResources().getConfiguration().screenWidthDp >= 1000 ? 2.2f : 1f;
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setGravity(Gravity.CENTER);
        col.setBackgroundColor(Color.rgb(20, 23, 26));
        int pad = dp(32);
        final int wide = (int) (520 * sc);
        col.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("S4NDMoD");
        title.setTextColor(Color.rgb(214, 40, 40));
        title.setTextSize(34 * sc);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setGravity(Gravity.CENTER);
        col.addView(title);

        status = new TextView(this);
        status.setTextColor(Color.rgb(230, 230, 230));
        status.setTextSize(16 * sc);
        status.setGravity(Gravity.CENTER);
        status.setPadding(0, dp(20), 0, dp(14));
        col.addView(status, new LinearLayout.LayoutParams(dp(wide), ViewGroup.LayoutParams.WRAP_CONTENT));

        bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(1000);
        col.addView(bar, new LinearLayout.LayoutParams(dp(wide), dp((int) (12 * sc))));

        button = new Button(this);
        button.setTextSize(14 * sc);
        button.setVisibility(View.GONE);
        LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        bp.topMargin = dp(18);
        col.addView(button, bp);
        setContentView(col);

        begin();
    }

    private int dp(int v) { return (int) (v * getResources().getDisplayMetrics().density); }

    @Override
    protected void onDestroy() {
        stopped = true;
        super.onDestroy();
    }

    private void ui(final String text, final Integer permille, final String buttonText, final Runnable onButton) {
        runOnUiThread(new Runnable() {
            @Override public void run() {
                if (text != null) status.setText(text);
                if (permille != null) { bar.setVisibility(View.VISIBLE); bar.setProgress(permille); }
                if (buttonText == null) {
                    button.setVisibility(View.GONE);
                } else {
                    button.setText(buttonText);
                    button.setVisibility(View.VISIBLE);
                    button.setOnClickListener(new View.OnClickListener() {
                        @Override public void onClick(View v) { button.setVisibility(View.GONE); if (onButton != null) onButton.run(); }
                    });
                }
            }
        });
    }

    // ---- what is there, what is missing ----

    private File root() {
        File f = getExternalFilesDir(null);
        return f != null ? f : getFilesDir();
    }

    /** The game's base pak: the free demo's, or the retail one that replaces it (a player who has pak0.pk3 needs no demo). */
    private boolean haveDemo() {
        File d = new File(root(), "main/demopak0.pk3"), r = new File(root(), "main/pak0.pk3");
        return ( d.isFile() && d.length() > 0 ) || ( r.isFile() && r.length() > 0 );
    }

    private boolean haveMod() {
        File[] l = new File(root(), "s4ndmod26").listFiles();
        if (l != null) for (File f : l) if (f.isFile() && f.length() > 0 && f.getName().startsWith("s4ndmod26_") && f.getName().endsWith(".pk3")) return true;
        return false;
    }

    /** The site to download from.  A test build may be pointed elsewhere with a file in the app's private folder (nothing outside the app can write it). */
    private String site() {
        try {
            File f = new File(getFilesDir(), "site.txt");
            if (f.isFile() && f.length() < 200) {
                FileInputStream in = new FileInputStream(f);
                byte[] b = new byte[(int) f.length()];
                int n = in.read(b);
                in.close();
                String s = new String(b, 0, Math.max(n, 0), "UTF-8").trim();
                if (s.startsWith("https://") && !s.endsWith("/") ) return s;
            }
        } catch (Exception ignored) { }
        return DEFAULT_SITE;
    }

    /** The mod pk3 that came inside this app (assets/s4ndmod26_*.pk3), or null for a build without one. */
    private String bundledPk3() {
        try {
            String[] l = getAssets().list("");
            if (l != null) for (String n : l) if (n.startsWith("s4ndmod26_") && n.endsWith(".pk3")) return n;
        } catch (java.io.IOException ignored) { }
        return null;
    }

    /**
     * Put the pk3 that shipped with this app in place, once per app version, replacing any older mod pk3 (a server
     * that runs something newer sends its own when you join).  Copied to a .tmp first, so a stop half way leaves nothing
     * that looks like a pk3.
     */
    private void installBundledPk3() {
        String name = bundledPk3();
        if (name == null) return;
        File dir = new File(root(), "s4ndmod26");
        File dst = new File(dir, name);
        android.content.SharedPreferences sp = getSharedPreferences("setup", MODE_PRIVATE);
        if (name.equals(sp.getString("bundled", "")) && dst.isFile() && dst.length() > 0) return;
        try {
            dir.mkdirs();
            File tmp = new File(dir, name + ".tmp");
            java.io.InputStream in = getAssets().open(name);
            java.io.OutputStream out = new java.io.FileOutputStream(tmp);
            byte[] b = new byte[65536];
            int n;
            while ((n = in.read(b)) > 0) out.write(b, 0, n);
            out.close();
            in.close();
            File[] l = dir.listFiles();
            if (l != null) for (File f : l) if (f.getName().startsWith("s4ndmod26_") && !f.equals(tmp)) f.delete();
            if (!tmp.renameTo(dst)) { tmp.delete(); return; }
            sp.edit().putString("bundled", name).apply();
        } catch (Exception ignored) { }
    }

    private void begin() {
        installBundledPk3();
        if (haveDemo() && haveMod()) { startGame(); return; }
        ConnectivityManager cm = (ConnectivityManager) getSystemService(Context.CONNECTIVITY_SERVICE);
        final Runnable go = new Runnable() { @Override public void run() { startDownload(); } };
        if (cm != null && cm.isActiveNetworkMetered()) {
            ui("The game files (about " + ROUGH_SIZE_MB + " MB) are not on this device yet. You are on mobile data.", 0, "Download now", go);
        } else {
            go.run();
        }
    }

    private void startGame() {
        Intent i = new Intent(this, S4ndActivity.class);
        if (getIntent() != null && getIntent().getExtras() != null) i.putExtras(getIntent().getExtras());
        startActivity(i);
        finish();
    }

    // ---- the download ----

    private static final class Item {
        String path, url, sha;
        long size;
    }

    private void startDownload() {
        stopped = false;
        ui("Getting the game files list from s4ndmod.com...", 0, null, null);
        worker = new Thread(new Runnable() {
            @Override public void run() {
                try {
                    download();
                    if (!stopped) runOnUiThread(new Runnable() { @Override public void run() { startGame(); } });
                } catch (Exception e) {
                    if (stopped) return;
                    ui("Could not get the game files: " + e.getMessage(), null, "Try again", new Runnable() { @Override public void run() { startDownload(); } });
                }
            }
        }, "s4nd-setup");
        worker.start();
    }

    private void download() throws Exception {
        String site = site();
        JSONObject m = new JSONObject(readAll(open(site + "/api/manifest?platform=linux", 0)));
        JSONArray files = m.getJSONArray("files");
        List<Item> todo = new ArrayList<>();
        boolean needDemo = !haveDemo(), needMod = !haveMod();
        for (int i = 0; i < files.length(); i++) {
            JSONObject f = files.getJSONObject(i);
            String p = f.getString("path");
            boolean demo = DEMO.matcher(p).matches(), mod = MOD.matcher(p).matches();
            if (!( (demo && needDemo) || (mod && needMod) )) continue;
            Item it = new Item();
            it.path = p; it.url = f.getString("url"); it.sha = f.getString("sha256").toLowerCase(java.util.Locale.ROOT); it.size = f.getLong("size");
            if (!it.url.startsWith("/") || it.url.startsWith("//") || !it.sha.matches("[0-9a-f]{64}") || it.size <= 0) throw new Exception("the site's file list is not valid");
            todo.add(it);
        }
        if (todo.isEmpty()) throw new Exception("the site has no game files to offer right now");
        long total = 0;
        for (Item it : todo) total += it.size;
        StatFs fs = new StatFs(root().getPath());
        if (fs.getAvailableBytes() < total + 30L * 1024 * 1024) {
            throw new Exception("not enough free space: " + (total / (1024 * 1024) + 30) + " MB needed");
        }
        long done = 0;
        int n = 0;
        for (Item it : todo) {
            n++;
            File dest = new File(root(), it.path);
            dest.getParentFile().mkdirs();
            fetch(site + it.url, dest, it, n, todo.size(), done, total);
            done += it.size;
        }
        ui("Done. Starting the game...", 1000, null, null);
    }

    private void fetch(String url, File dest, Item it, int n, int count, long doneBefore, long total) throws Exception {
        File part = new File(dest.getPath() + ".part");
        long have = part.isFile() ? part.length() : 0;
        if (have > it.size) { part.delete(); have = 0; }
        if (have < it.size) {
            HttpURLConnection c = open(url, have);
            int code = c.getResponseCode();
            if (code == 200) have = 0;          // the server ignored the range: start over
            else if (code != 206) throw new Exception("the site answered " + code + " for " + it.path);
            RandomAccessFile out = new RandomAccessFile(part, "rw");
            try {
                out.setLength(have);
                out.seek(have);
                InputStream in = c.getInputStream();
                byte[] buf = new byte[64 * 1024];
                long last = 0;
                int r;
                while ((r = in.read(buf)) > 0) {
                    if (stopped) throw new Exception("cancelled");
                    out.write(buf, 0, r);
                    have += r;
                    long now = System.currentTimeMillis();
                    if (now - last > 200) {
                        last = now;
                        long all = doneBefore + have;
                        ui("Downloading the game files (" + n + " of " + count + "): " + mb(all) + " of " + mb(total) + " MB",
                                (int) (all * 1000 / total), null, null);
                    }
                }
                in.close();
            } finally {
                out.close();
            }
        }
        if (part.length() != it.size) { part.delete(); throw new Exception(it.path + " did not download completely"); }
        ui("Checking " + it.path + "...", null, null, null);
        if (!sha256(part).equals(it.sha)) { part.delete(); throw new Exception(it.path + " did not match the site's checksum"); }
        if (dest.exists()) dest.delete();
        if (!part.renameTo(dest)) throw new Exception("could not save " + it.path);
    }

    private static String mb(long b) { return String.valueOf(b / (1024 * 1024)); }

    private HttpURLConnection open(String url, long from) throws Exception {
        if (!url.startsWith("https://")) throw new Exception("not an https address");
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setConnectTimeout(15000);
        c.setReadTimeout(30000);
        if (from > 0) c.setRequestProperty("Range", "bytes=" + from + "-");
        return c;
    }

    private static String readAll(HttpURLConnection c) throws Exception {
        if (c.getResponseCode() != 200) throw new Exception("the site answered " + c.getResponseCode());
        InputStream in = c.getInputStream();
        java.io.ByteArrayOutputStream bo = new java.io.ByteArrayOutputStream();
        byte[] b = new byte[8192];
        int r;
        while ((r = in.read(b)) > 0) bo.write(b, 0, r);
        in.close();
        return bo.toString("UTF-8");
    }

    private static String sha256(File f) throws Exception {
        MessageDigest d = MessageDigest.getInstance("SHA-256");
        FileInputStream in = new FileInputStream(f);
        byte[] b = new byte[64 * 1024];
        int r;
        while ((r = in.read(b)) > 0) d.update(b, 0, r);
        in.close();
        StringBuilder s = new StringBuilder();
        for (byte x : d.digest()) s.append(String.format("%02x", x));
        return s.toString();
    }
}
