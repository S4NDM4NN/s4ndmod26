package com.s4ndmod.client;

import org.libsdl.app.SDLActivity;

public class S4ndActivity extends SDLActivity {
    @Override
    protected void onCreate(android.os.Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        // the menus show who this phone is linked as; the engine picks it up on its first frames
        S4ndAccount.publishInfo(this);
    }

    @Override
    protected void onResume() {
        super.onResume();
        S4ndUpdate.check(this);       // a too-old build is held at a screen that goes to the store (S4ndUpdate)
    }

    // The engine's gamestate check calls this when the server needs a newer build (cl_parse.c).
    public void showUpdatePrompt(int needed) {
        S4ndUpdate.showServerPrompt(this, needed);
    }

    @Override
    protected String[] getLibraries() {
        return new String[] { "c++_shared", "openxr_loader", "SDL2", "main" };
    }

    // The engine's "accountlogin" command (sys_android_account.c) calls this: the app, not the engine, makes the web requests.
    public void accountSignIn() {
        S4ndAccount.signIn(this);
    }

    private static final int REQ_IMPORT = 77;

    // The engine's "upgraderetail" command (the UPGRADE button) calls this: the setup screen's importer opens on top of the
    // game, and when it reports files imported the engine rescans its files and reloads the menu (no restart needed).
    public void importRetail() {
        runOnUiThread(new Runnable() {
            @Override public void run() {
                android.content.Intent i = new android.content.Intent(S4ndActivity.this, S4ndSetupActivity.class);
                i.putExtra("import_retail", true);
                i.putExtra("restart_game", true);
                startActivityForResult(i, REQ_IMPORT);
            }
        });
    }

    @Override
    protected void onActivityResult(int req, int result, android.content.Intent data) {
        super.onActivityResult(req, result, data);
        if (req == REQ_IMPORT && result == RESULT_OK) restartGame();
    }

    // New game files: start the app over rather than reloading the video system in place (which leaves a black
    // screen).  The setup screen runs first on the new start; it removes the demo pak the retail one replaces.
    private void restartGame() {
        android.content.Intent i = new android.content.Intent(this, S4ndSetupActivity.class);
        i.addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK | android.content.Intent.FLAG_ACTIVITY_CLEAR_TASK);
        startActivity(i);
        android.os.Process.killProcess(android.os.Process.myPid());
    }

    // Passed to the engine as its command line (argv[1..]).
    @Override
    protected String[] getArguments() {
        java.util.ArrayList<String> a = new java.util.ArrayList<>();
        // extra engine arguments from the launch intent, e.g.  am start -n ... --es args "+connect 10.0.0.5:27960"
        String extra = getIntent() != null ? getIntent().getStringExtra("args") : null;
        if (extra != null) for (String t : extra.trim().split("\\s+")) if (!t.isEmpty()) a.add(t);
        // Always start in the mod's own folder (its menus are in it), whatever started the app, unless told otherwise.
        boolean hasGame = false;
        for (String t : a) if (t.equals("fs_game")) hasGame = true;
        if (!hasGame) { a.add("+set"); a.add("fs_game"); a.add("s4ndmod26"); }
        a.add("+set"); a.add("cl_buildCode"); a.add(String.valueOf(S4ndUpdate.buildCode(this)));   // for servers that require a minimum build
        return a.toArray(new String[0]);
    }
}
