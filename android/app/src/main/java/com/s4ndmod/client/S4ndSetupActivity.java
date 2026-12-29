package com.s4ndmod.client;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.database.Cursor;
import android.net.ConnectivityManager;
import android.net.Uri;
import android.os.Bundle;
import android.os.StatFs;
import android.provider.DocumentsContract;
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
 * A player who owns the retail game can instead import its files (main/pak0.pk3 and the mp_ paks) from a folder they
 * copied onto the phone: the folder picker (no storage permission needed) lists the files, each is checked against the
 * table of official files (assets/retail_paks.json, shared with the launcher and the browser) while it is copied, and
 * the demo pak is then not needed.  Nothing retail is ever downloaded.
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
    private Button button2;
    private static final int REQ_RETAIL_FOLDER = 41;
    private boolean restartAfter;      // opened from the running game: finish back to it (RESULT_OK once files were imported, so it rescans them)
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
        int pad = dp(24);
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

        // the buttons sit side by side so a phone held sideways still shows both
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams rp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rp.topMargin = dp(18);
        col.addView(row, rp);

        LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        bp.leftMargin = bp.rightMargin = dp(8);
        button = new Button(this);
        button.setTextSize(14 * sc);
        button.setVisibility(View.GONE);
        row.addView(button, bp);

        button2 = new Button(this);
        button2.setTextSize(14 * sc);
        button2.setVisibility(View.GONE);
        row.addView(button2, bp);

        // a small screen scrolls rather than cutting the buttons off
        android.widget.ScrollView sv = new android.widget.ScrollView(this);
        sv.setFillViewport(true);
        sv.setBackgroundColor(Color.rgb(20, 23, 26));
        sv.addView(col, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        setContentView(sv);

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
                button2.setVisibility(View.GONE);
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
        // the retail pak0 replaces the demo pak (an import from the running game leaves the demo for this start)
        File retail = new File(root(), "main/pak0.pk3");
        if (retail.isFile() && retail.length() > 0) new File(root(), "main/demopak0.pk3").delete();
        // "import_retail" (adb, or a menu button later) goes straight to the importer, for an install that already runs
        if (getIntent() != null && getIntent().getBooleanExtra("import_retail", false)) {
            getIntent().removeExtra("import_retail");
            // from the game's UPGRADE button: straight to the folder picker; the game rescans its files once they are in
            restartAfter = getIntent().getBooleanExtra("restart_game", false);
            if (restartAfter) { pickRetailFolder(); return; }
            showImport();
            return;
        }
        if (haveDemo() && haveMod()) { startGame(); return; }
        // no base pak at all: a new install chooses between the free demo and the player's own retail files
        if (!haveDemo()) { showChoice(); return; }
        downloadFiles();
    }

    private void downloadFiles() {
        ConnectivityManager cm = (ConnectivityManager) getSystemService(Context.CONNECTIVITY_SERVICE);
        final Runnable go = new Runnable() { @Override public void run() { startDownload(); } };
        if (cm != null && cm.isActiveNetworkMetered()) {
            ui("The game files (about " + ROUGH_SIZE_MB + " MB) are not on this device yet. You are on mobile data.", 0, "Download now", go);
        } else {
            go.run();
        }
    }

    // ---- the retail import ----

    /** First launch: the free demo, or the player's own copy of the game. */
    private void showChoice() {
        ui("S4NDMoD needs the game's base files.\n\nGet the free multiplayer demo (about " + ROUGH_SIZE_MB
                + " MB), or if you own Return to Castle Wolfenstein, import its files from your computer to play with all the retail maps.",
                null, "Download the free demo", new Runnable() { @Override public void run() { downloadFiles(); } });
        bar.setVisibility(View.INVISIBLE);
        button2.setText("Import my retail files");
        button2.setVisibility(View.VISIBLE);
        button2.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { showImport(); }
        });
    }

    private void showImport() {
        ui("Copy your RTCW folder (or just its Main folder) from your computer to this phone, for example into Downloads, "
                + "then choose that folder here. Needed: pak0.pk3, mp_pak0.pk3 and mp_pak1.pk3; the other mp_ files are optional.",
                null, "Choose folder", new Runnable() { @Override public void run() { pickRetailFolder(); } });
        bar.setVisibility(View.INVISIBLE);
        button2.setText("Back");
        button2.setVisibility(View.VISIBLE);
        button2.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { if (haveDemo() && haveMod()) startGame(); else begin(); }
        });
    }

    private void pickRetailFolder() {
        try {
            startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), REQ_RETAIL_FOLDER);
        } catch (Exception e) {
            ui("This phone has no folder picker (" + e.getMessage() + ").", null, "Back", new Runnable() { @Override public void run() { begin(); } });
        }
    }

    @Override
    protected void onActivityResult(int req, int result, Intent data) {
        super.onActivityResult(req, result, data);
        if (req != REQ_RETAIL_FOLDER) return;
        if (result != RESULT_OK || data == null || data.getData() == null) {
            if (restartAfter) { finish(); return; }      // back to the game that opened this
            showImport();
            return;
        }
        final Uri tree = data.getData();
        stopped = false;
        ui("Looking at the folder...", 0, null, null);
        worker = new Thread(new Runnable() {
            @Override public void run() {
                try {
                    String msg = importRetail(tree);
                    if (stopped) return;
                    if (msg != null) { ui(msg, null, "Choose another folder", new Runnable() { @Override public void run() { showImport(); } }); return; }
                    runOnUiThread(new Runnable() { @Override public void run() { if (restartAfter) { setResult(RESULT_OK); finish(); } else begin(); } });
                } catch (Exception e) {
                    if (stopped) return;
                    ui("Could not import the files: " + e.getMessage(), null, "Choose another folder", new Runnable() { @Override public void run() { showImport(); } });
                }
            }
        }, "s4nd-import");
        worker.start();
    }

    private static final class Doc {
        String id, name;
        boolean dir;
        long size;
    }

    private List<Doc> listDocs(Uri tree, String parentId) {
        List<Doc> out = new ArrayList<>();
        Uri kids = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parentId);
        Cursor c = getContentResolver().query(kids, new String[] {
                DocumentsContract.Document.COLUMN_DOCUMENT_ID, DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE, DocumentsContract.Document.COLUMN_SIZE }, null, null, null);
        if (c == null) return out;
        try {
            while (c.moveToNext()) {
                Doc d = new Doc();
                d.id = c.getString(0);
                d.name = c.getString(1);
                d.dir = DocumentsContract.Document.MIME_TYPE_DIR.equals(c.getString(2));
                d.size = c.isNull(3) ? -1 : c.getLong(3);
                if (d.name != null) out.add(d);
            }
        } finally {
            c.close();
        }
        return out;
    }

    private static Doc named(List<Doc> l, String name, boolean dir) {
        for (Doc d : l) if (d.dir == dir && d.name.equalsIgnoreCase(name)) return d;
        return null;
    }

    private static final class Pak {
        String name, sha;
        long size;
        boolean required;
    }

    /** The table of official paks shared with the launcher and the browser (assets/retail_paks.json). */
    private List<Pak> retailTable() throws Exception {
        InputStream in = getAssets().open("retail_paks.json");
        java.io.ByteArrayOutputStream bo = new java.io.ByteArrayOutputStream();
        byte[] b = new byte[8192];
        int r;
        while ((r = in.read(b)) > 0) bo.write(b, 0, r);
        in.close();
        JSONArray a = new JSONObject(bo.toString("UTF-8")).getJSONArray("paks");
        List<Pak> out = new ArrayList<>();
        for (int i = 0; i < a.length(); i++) {
            JSONObject o = a.getJSONObject(i);
            Pak p = new Pak();
            p.name = o.getString("name");
            p.size = o.getLong("size");
            p.sha = o.getString("sha256").toLowerCase(java.util.Locale.ROOT);
            p.required = o.optBoolean("required");
            out.add(p);
        }
        return out;
    }

    /** True when main/ already holds this official pak (same name and size; it was checked when it was copied). */
    private boolean haveRetail(Pak p) {
        File f = new File(root(), "main/" + p.name);
        return f.isFile() && f.length() == p.size;
    }

    /**
     * Copy the official paks from the folder the player chose.  Returns null when the required ones are in place, or a
     * message saying what is wrong.  Each file is hashed while it is copied and kept only if it matches the table.
     */
    private String importRetail(Uri tree) throws Exception {
        List<Pak> table = retailTable();
        List<Doc> top = listDocs(tree, DocumentsContract.getTreeDocumentId(tree));
        List<Doc> pakDocs = top;
        if (named(top, "pak0.pk3", false) == null) {
            Doc main = named(top, "main", true);
            if (main == null) return "That folder has no pak0.pk3 and no Main folder. Choose your RTCW folder or its Main folder.";
            pakDocs = listDocs(tree, main.id);
        }
        List<Pak> todo = new ArrayList<>();
        List<Doc> src = new ArrayList<>();
        long total = 0;
        StringBuilder missing = new StringBuilder();
        for (Pak p : table) {
            Doc d = named(pakDocs, p.name, false);
            if (d == null) {
                if (p.required && !haveRetail(p)) missing.append(missing.length() > 0 ? ", " : "").append(p.name);
                continue;
            }
            if (d.size >= 0 && d.size != p.size) {
                if (p.required && !haveRetail(p)) return p.name + " is not the official 1.41 file (wrong size). Update your game to 1.41 or use another copy.";
                continue;
            }
            if (haveRetail(p)) continue;
            todo.add(p);
            src.add(d);
            total += p.size;
        }
        if (missing.length() > 0) return "Missing from that folder: " + missing + ". These are needed to run the game.";
        if (!todo.isEmpty()) {
            StatFs fs = new StatFs(root().getPath());
            if (fs.getAvailableBytes() < total + 30L * 1024 * 1024) return "Not enough free space: " + (total / (1024 * 1024) + 30) + " MB needed.";
        }
        File dir = new File(root(), "main");
        dir.mkdirs();
        long done = 0;
        String skipped = "";
        for (int i = 0; i < todo.size(); i++) {
            Pak p = todo.get(i);
            if (stopped) return "Cancelled.";
            File part = new File(dir, p.name + ".part");
            MessageDigest md = MessageDigest.getInstance("SHA-256");
            InputStream in = getContentResolver().openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, src.get(i).id));
            if (in == null) throw new Exception("could not open " + p.name);
            FileOutputStream out = new FileOutputStream(part);
            long copied = 0, last = 0;
            try {
                byte[] buf = new byte[256 * 1024];
                int r;
                while ((r = in.read(buf)) > 0) {
                    if (stopped) { part.delete(); return "Cancelled."; }
                    out.write(buf, 0, r);
                    md.update(buf, 0, r);
                    copied += r;
                    long now = System.currentTimeMillis();
                    if (now - last > 200) {
                        last = now;
                        long all = done + copied;
                        ui("Importing " + p.name + " (" + (i + 1) + " of " + todo.size() + "): " + mb(all) + " of " + mb(total) + " MB",
                                (int) (all * 1000 / total), null, null);
                    }
                }
            } finally {
                in.close();
                out.close();
            }
            StringBuilder hex = new StringBuilder();
            for (byte x : md.digest()) hex.append(String.format("%02x", x));
            if (copied != p.size || !hex.toString().equals(p.sha)) {
                part.delete();
                if (p.required) return p.name + " is not the official 1.41 file, so it was not imported.";
                skipped += (skipped.isEmpty() ? "" : ", ") + p.name;     // an optional pak that is not official is simply left out
                done += p.size;
                continue;
            }
            File dest = new File(dir, p.name);
            if (dest.exists()) dest.delete();
            if (!part.renameTo(dest)) throw new Exception("could not save " + p.name);
            done += p.size;
        }
        // a complete retail set replaces the demo pak
        boolean all = true;
        for (Pak p : table) if (p.required && !haveRetail(p)) all = false;
        if (!all) return "Some required files are still missing.";
        // From the running game the demo pak stays until the app starts over (the game has it open): begin() removes it.
        if (!restartAfter) new File(dir, "demopak0.pk3").delete();
        return null;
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
