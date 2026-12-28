package com.s4ndmod.client;

import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.util.Base64;

import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.net.URLEncoder;
import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;

/**
 * Signs in to s4ndmod.com the way the desktop launcher does (launcher/account.go), and links this phone's player key
 * to the account.  The app never sees a password: it asks the site for a sign-in (POST /api/device/start), opens the
 * site's approval page in the browser, waits for the player to approve (POST /api/device/poll), then makes the same two
 * calls the website's play page makes (POST /api/link/start, then /api/link/direct with the key's signature over the
 * code) and ends the session at once.  The key is the Ed25519 seed in identity.dat; signing is done by the game's own
 * code (nativeSign), so there is one implementation of it.
 *
 * Progress goes to the game with nativeStatus, which shows it in the account menu.
 */
final class S4ndAccount {
    private static final String SITE = "https://s4ndmod.com";
    private static final String MOD = "s4ndmod26";
    private static volatile boolean running;

    static native void nativeStatus(String text);
    static native byte[] nativeSign(byte[] seed, byte[] msg);
    static native byte[] nativePublic(byte[] seed);
    static native void nativeInfo(String user, String key);

    private static final class ApiError extends Exception {
        final int status;
        ApiError(int status, String msg) { super(msg); this.status = status; }
    }

    static void signIn(final Context ctx) {
        if (running) return;
        running = true;
        new Thread(new Runnable() {
            @Override public void run() {
                try {
                    nativeStatus(flow(ctx));
                } catch (ApiError e) {
                    nativeStatus(e.getMessage());
                } catch (Exception e) {
                    nativeStatus("Could not reach s4ndmod.com: " + e.getMessage());
                } finally {
                    running = false;
                }
            }
        }, "s4nd-account").start();
    }

    private static String flow(Context ctx) throws Exception {
        nativeStatus("Asking the site...");
        JSONObject st = call("POST", "/api/device/start", null,
                new JSONObject().put("label", "S4NDMoD on " + Build.MODEL));
        String deviceCode = st.getString("device_code");
        String userCode = st.getString("user_code");
        long interval = Math.max(2, st.optInt("interval", 2)) * 1000L;
        long deadline = System.currentTimeMillis() + st.optInt("expires_in", 600) * 1000L;
        // the page to open is built here, never taken from the answer
        String page = SITE + "/account/device/?code=" + URLEncoder.encode(userCode, "UTF-8");
        Intent i = new Intent(Intent.ACTION_VIEW, Uri.parse(page));
        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        ctx.startActivity(i);
        nativeStatus("Approve the sign-in on the website, then come back here.");

        JSONObject got = null;
        while (got == null) {
            Thread.sleep(interval);
            if (System.currentTimeMillis() > deadline) {
                return "The sign-in was not approved in time. Press Sign in to try again.";
            }
            try {
                JSONObject r = call("POST", "/api/device/poll", null, new JSONObject().put("device_code", deviceCode));
                if (r.optString("token").length() > 0) got = r;
            } catch (ApiError e) {
                if (e.status == 429) continue;
                if (e.status == 403) return "The sign-in was refused on the website.";
                if (e.status == 410) return "The sign-in expired. Press Sign in to try again.";
                throw e;
            }
        }
        String token = got.getString("token"), user = got.optString("username", "your account");
        nativeStatus("Linking this phone to " + user + "...");
        try {
            String note = linkKey(ctx, token, user);
            saveUser(ctx, user);
            publishInfo(ctx);
            return note;
        } catch (ApiError e) {
            return "Signed in as " + user + ", but linking the player key failed: " + e.getMessage();
        } finally {
            try { call("POST", "/api/account/logout", token, null); } catch (Exception ignored) { }
        }
    }

    // ---- the player key: identity.dat = 32-byte seed + 'w' or 's' ----

    private static File identityFile(Context ctx) {
        return new File(new File(ctx.getFilesDir(), MOD), "identity.dat");
    }

    private static byte[] readSeed(File f) throws Exception {
        if (!f.isFile() || f.length() != 33) return null;
        byte[] b = new byte[33];
        java.io.FileInputStream in = new java.io.FileInputStream(f);
        try { if (in.read(b) != 33) return null; } finally { in.close(); }
        if (b[32] != 'w' && b[32] != 's') return null;
        byte[] seed = new byte[32];
        System.arraycopy(b, 0, seed, 0, 32);
        return seed;
    }

    private static void writeSeed(File f, byte[] seed, char quality) throws Exception {
        f.getParentFile().mkdirs();
        byte[] b = new byte[33];
        System.arraycopy(seed, 0, b, 0, 32);
        b[32] = (byte) quality;
        File tmp = new File(f.getPath() + ".tmp");
        FileOutputStream out = new FileOutputStream(tmp);
        try { out.write(b); } finally { out.close(); }
        if (!tmp.renameTo(f)) throw new Exception("could not save the player key");
    }

    // Who this phone was last linked as (only a name to show: the app keeps no session, so it can't know if that is later undone).
    private static File userFile(Context ctx) { return new File(ctx.getFilesDir(), "account-user.txt"); }

    private static void saveUser(Context ctx, String user) {
        try {
            FileOutputStream out = new FileOutputStream(userFile(ctx));
            try { out.write(user.getBytes(StandardCharsets.UTF_8)); } finally { out.close(); }
        } catch (Exception ignored) { }
    }

    /** Tells the game who this phone is linked as and what its public player key is (for the menus and the stats link). */
    static void publishInfo(Context ctx) {
        String user = "", key = "";
        try {
            File f = userFile(ctx);
            if (f.isFile() && f.length() < 64) {
                java.io.FileInputStream in = new java.io.FileInputStream(f);
                try { byte[] b = new byte[(int) f.length()]; int n = in.read(b); user = new String(b, 0, Math.max(n, 0), StandardCharsets.UTF_8).trim(); } finally { in.close(); }
            }
            byte[] seed = readSeed(identityFile(ctx));
            if (seed != null) { byte[] pub = nativePublic(seed); if (pub != null) key = b64(pub); }
        } catch (Exception ignored) { }
        nativeInfo(user, key);
    }

    private static String b64(byte[] b) {
        return Base64.encodeToString(b, Base64.URL_SAFE | Base64.NO_PADDING | Base64.NO_WRAP);
    }

    private static byte[] newSeed() {
        byte[] seed = new byte[32];
        new SecureRandom().nextBytes(seed);
        return seed;
    }

    /** The launcher's rules: link the key the game has been using; if it belongs to someone else, keep it and use a new one. */
    private static String linkKey(Context ctx, String token, String user) throws Exception {
        File f = identityFile(ctx);
        byte[] seed = readSeed(f);
        boolean have = seed != null;
        String note = "Signed in as " + user + ".";
        if (!have) {
            seed = newSeed();
            writeSeed(f, seed, 's');
            note += " Made a player key for this phone.";
        }
        try {
            linkDirect(token, seed);
        } catch (ApiError e) {
            if (e.status != 409) throw e;
            // the key belongs to another account: keep it aside, use a new one
            File keep = new File(f.getParentFile(), "identity-" + b64(nativePublic(seed)).substring(0, 10) + ".dat");
            if (!keep.exists()) f.renameTo(keep);
            seed = newSeed();
            writeSeed(f, seed, 's');
            linkDirect(token, seed);
            return "Signed in as " + user + ". The player key on this phone belongs to another account, so the game now uses a key of yours. The other one is kept.";
        }
        if (have) note += " This phone's player key is linked: its past games are yours.";
        return note + " Rejoin a server to use it.";
    }

    private static void linkDirect(String token, byte[] seed) throws Exception {
        JSONObject c = call("POST", "/api/link/start", token, new JSONObject());
        String code = c.getString("code");
        String signed = "s4nd-link-v1\n" + code.replace("-", "").replace(" ", "").toUpperCase(java.util.Locale.ROOT) + "\ndirect";
        byte[] sig = nativeSign(seed, signed.getBytes(StandardCharsets.UTF_8));
        byte[] pub = nativePublic(seed);
        if (sig == null || pub == null) throw new Exception("signing failed");
        call("POST", "/api/link/direct", token, new JSONObject()
                .put("key", b64(pub)).put("code", code).put("sig", b64(sig)).put("label", Build.MODEL));
    }

    // ---- the site's calls ----

    private static JSONObject call(String method, String path, String token, JSONObject body) throws Exception {
        HttpURLConnection c = (HttpURLConnection) new URL(SITE + path).openConnection();
        c.setRequestMethod(method);
        c.setConnectTimeout(15000);
        c.setReadTimeout(20000);
        c.setRequestProperty("Accept", "application/json");
        if (token != null) c.setRequestProperty("Authorization", "Bearer " + token);
        if (body != null) {
            c.setDoOutput(true);
            c.setRequestProperty("Content-Type", "application/json");
            OutputStream o = c.getOutputStream();
            try { o.write(body.toString().getBytes(StandardCharsets.UTF_8)); } finally { o.close(); }
        }
        int status = c.getResponseCode();
        InputStream in = status >= 400 ? c.getErrorStream() : c.getInputStream();
        String text = "";
        if (in != null) {
            ByteArrayOutputStream bo = new ByteArrayOutputStream();
            byte[] buf = new byte[4096];
            int n;
            while ((n = in.read(buf)) > 0) bo.write(buf, 0, n);
            in.close();
            text = bo.toString("UTF-8");
        }
        if (status >= 300) {
            String msg = "the site answered " + status;
            try { String e = new JSONObject(text).optString("error"); if (e.length() > 0) msg = e; } catch (Exception ignored) { }
            throw new ApiError(status, msg);
        }
        return text.trim().isEmpty() ? new JSONObject() : new JSONObject(text);
    }
}
