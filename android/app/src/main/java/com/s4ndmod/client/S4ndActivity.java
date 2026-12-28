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
    protected String[] getLibraries() {
        return new String[] { "c++_shared", "openxr_loader", "SDL2", "main" };
    }

    // The engine's "accountlogin" command (sys_android_account.c) calls this: the app, not the engine, makes the web requests.
    public void accountSignIn() {
        S4ndAccount.signIn(this);
    }

    // Passed to the engine as its command line (argv[1..]).
    @Override
    protected String[] getArguments() {
        java.util.ArrayList<String> a = new java.util.ArrayList<>();
        // extra engine arguments from the launch intent, e.g.  am start -n ... --es args "+connect 10.0.0.5:27960"
        String extra = getIntent() != null ? getIntent().getStringExtra("args") : null;
        if (extra != null) for (String t : extra.trim().split("\\s+")) if (!t.isEmpty()) a.add(t);
        return a.toArray(new String[0]);
    }
}
