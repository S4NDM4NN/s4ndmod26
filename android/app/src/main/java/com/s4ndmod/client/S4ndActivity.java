package com.s4ndmod.client;

import org.libsdl.app.SDLActivity;

public class S4ndActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] { "c++_shared", "openxr_loader", "SDL2", "main" };
    }

    // Passed to the engine as its command line (argv[1..]).
    @Override
    protected String[] getArguments() {
        java.util.ArrayList<String> a = new java.util.ArrayList<>();
        a.add("+set"); a.add("fs_game"); a.add("s4ndmod26");
        // extra engine arguments from the launch intent, e.g.  am start -n ... --es args "+connect 10.0.0.5:27960"
        String extra = getIntent() != null ? getIntent().getStringExtra("args") : null;
        if (extra != null) for (String t : extra.trim().split("\\s+")) if (!t.isEmpty()) a.add(t);
        return a.toArray(new String[0]);
    }
}
