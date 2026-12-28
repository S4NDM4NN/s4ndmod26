/*
 * WASM IO support code
 *
 * Based on the Return to Castle Wolfenstein GPL Source Code
 * Copyright (C) 1999-2010 id Software LLC, a ZeniMax Media company.
 *
 * Additional modifications Copyright (C) 2025 Gregory Maynard-Hoare
 *
 * For license details, see the COPYING.txt file included with this project.
 */

#include "wasm_io.h"

#include "../qcommon/q_shared.h"
#include "../qcommon/qcommon.h"
#include "../client/client.h"

#include <emscripten.h>

void wasm_init_fs(void)
{
	// Fetch from IDBFS in the background
	EM_ASM(
		Module.restore_busy = 1;
		FS.mkdir("/s4ndmod");

		// We must autoPersist data because QVM programs can handle saves
		FS.mount(IDBFS, {autoPersist: true}, "/s4ndmod");

		if (Module._debug) console.info("Loading data...");
		FS.syncfs(true, function(err) {
			if (err)
				console.warn("Failed to load data:", err);
			else if (Module._debug)
				console.info("Data loaded.");

			Module.restore_busy = 0;
		});
	);
}

int wasm_restore_busy(void)
{
	// Verify whether IDBFS restore is complete
	return EM_ASM_INT(
		return Module.restore_busy;
	);
}

void wasm_hide_console(void)
{
	// Hide the game console and show the canvas
	EM_ASM(
		if (typeof Module.hideConsole === 'function')
			Module.hideConsole();
	);
}

void wasm_show_console(void)
{
	// Show the game console and hide the canvas
	EM_ASM(
		if (typeof Module.showConsole === 'function')
			Module.showConsole();
	);
}

void wasm_set_connected(int connected)
{
	// Let the browser know whether a game session is active, so it can
	// warn before the tab is closed/reloaded (see beforeunload in shell.html)
	EM_ASM({
		if (typeof Module.setConnected === 'function')
			Module.setConnected($0);
	}, connected);
}

void wasm_export_file(char* filepath)
{
	// Prompt the user to optionally save a file to the host filesystem
	EM_ASM({
		if (typeof Module.exportFile === 'function')
			Module.exportFile(UTF8ToString($0));
	}, filepath);
}

/*
 * EM_JS avoids the C preprocessor comma-splitting bug:
 * [ ] brackets don't protect commas in macro argument parsing (only ( ) do),
 * so EM_ASM breaks when JS contains arrays-of-arrays.  EM_JS captures the
 * entire body as __VA_ARGS__ and sidesteps the issue entirely.
 */
EM_JS(void, js_ensure_paks, (), {
	Module.paks_ready = 0;

	// The mod pk3's name carries the build version (s4ndmod26_<version>.pk3) and latest.txt names the
	// current one, so a given name never changes content and a cached copy can be trusted.
	function start(pk3) {

	var urls  = [];
	var replayClipUrl = null;   // the replay clip's URL (stored under another name)
	var dests = [];
	// The free demo pak is only the starting point: a player who imported their retail paks (mp_pak0
	// present) plays from those, so the demo pak is neither fetched nor kept.
	var retail = false;
	try { retail = FS.analyzePath("/s4ndmod/main/mp_pak0.pk3").exists; } catch(e) {}
	if (!retail) { urls.push("/downloads/main/demopak0.pk3"); dests.push("/s4ndmod/main/"); }
	urls.push("/downloads/s4ndmod26/" + pk3);        dests.push("/s4ndmod/s4ndmod26/");

	try { FS.mkdir("/s4ndmod/main/"); }      catch(e) {}
	try { FS.mkdir("/s4ndmod/s4ndmod26/"); } catch(e) {}

	// Ask the browser to keep this origin's storage (IDBFS holds ~70 MB of paks) instead of evicting
	// it under disk pressure, which is the usual reason a returning player has to download again.
	// Firefox would show a permission prompt for this, so only ask where it is granted silently.
	try {
		if (navigator.storage && navigator.storage.persist && navigator.userAgent.indexOf("Firefox") < 0)
			navigator.storage.persist();
	} catch(e) {}

	// Clean up what earlier visits left in IDBFS.  Everything removed here is either re-created on
	// demand or no longer wanted:
	//  - mod pk3s from other builds: with sv_pure only the server's pk3 is wanted, and a stale one
	//    would be searched alongside it;
	//  - cgame/ui modules the engine extracted from an older pk3 (re-extracted from the pk3 when
	//    needed, so a stale copy can never be loaded);
	//  - crc-suffixed duplicates (name.<crc>.pk3) and zero-length paks from interrupted downloads.
	var pruned = 0;
	function prune(dir, why, test) {
		try {
			FS.readdir(dir).forEach(function(f) {
				if (f === "." || f === "..") return;
				var st = null;
				try { st = FS.stat(dir + f); } catch(e) { return; }
				if (FS.isDir(st.mode) || !test(f, st)) return;
				try { FS.unlink(dir + f); pruned++; console.log("pak cleanup: removed " + dir + f + " (" + why + ")"); } catch(e) {}
			});
		} catch(e) {}
	}
	prune("/s4ndmod/s4ndmod26/", "other build", function(f) { return /^s4ndmod26.*\.pk3$/i.test(f) && f !== pk3; });
	prune("/s4ndmod/s4ndmod26/", "extracted module", function(f) { return /^(cgame|ui)\.mp\.wasm$/.test(f); });
	prune("/s4ndmod/s4ndmod26/", "empty pak", function(f, st) { return /\.pk3$/i.test(f) && st.size === 0; });
	prune("/s4ndmod/main/", "duplicate", function(f) { return /\.[0-9a-f]{8}\.pk3$/i.test(f); });
	prune("/s4ndmod/main/", "empty pak", function(f, st) { return /\.pk3$/i.test(f) && st.size === 0; });

	// Replay viewing (?replay=<name>, see wasm/shell.html): fetch that game's .rpl and its sidecar
	// .txt.  Replays are immutable but big, so keep only the one being watched.
	if (Module.replayName) {
		var rdir = "/s4ndmod/s4ndmod26/replays/";
		try { FS.mkdir(rdir); } catch(e) {}
		try {
			FS.readdir(rdir).forEach(function(f) {
				if (f !== "." && f !== ".." && f.indexOf(Module.replayName + ".") !== 0) {
					try { FS.unlink(rdir + f); } catch(e) {}
				}
			});
		} catch(e) {}
		// The .rpl is the server's small clip file when it has one (<game>.potg.rpl / <game>.hl<slot>.rpl, see
		// shell.html), stored under the game's own name because that is what the game loads.  A stored file only
		// counts as present when its marker says it is the same clip, since a clip and the whole recording (or
		// two clips) share a name here and could by chance share a size.
		var rbase = (Module.replayBase || "/downloads/s4ndmod26/replays") + "/" + Module.replayName;
		var clip = Module.replayClip || "";
		urls.push(rbase + (clip ? "." + clip : "") + ".rpl");  dests.push(rdir);
		urls.push(rbase + ".txt");                              dests.push(rdir);
		if (clip) replayClipUrl = urls[urls.length - 2];
		try {
			var mk = rdir + Module.replayName + ".clip";
			var stored = FS.analyzePath(mk).exists ? FS.readFile(mk, { encoding: "utf8" }) : "";
			if (stored !== clip) {
				try { FS.unlink(rdir + Module.replayName + ".rpl"); } catch(e) {}
				FS.writeFile(mk, clip);
				pruned++;   // persisted by the syncfs below
			}
		} catch(e) {}
	}

	// Versioned names are immutable, so a pk3 that is already present is current.  Unversioned
	// dev/local builds reuse one name, so those are always re-downloaded.
	var always_refresh = {};
	if (/_(dev|local)\.pk3$/i.test(pk3) || pk3 === "s4ndmod26.pk3")
		always_refresh["/downloads/s4ndmod26/" + pk3] = true;

	var statusEl   = document.getElementById("status");
	var progressEl = document.getElementById("progress");
	if (statusEl) statusEl.innerHTML = "Checking game files...";

	// the clip's file is stored as the game's own <game>.rpl
	function destName(u) {
		var n = u.split("/").pop();
		return (u === replayClipUrl) ? Module.replayName + ".rpl" : n;
	}

	// A file counts as present when it has the expected name AND the size the server reports, so a
	// truncated or replaced file is fetched again and an intact one never is.  HEAD failing (offline,
	// server hiccup) keeps whatever is already stored.
	Promise.all(urls.map(function(u) {
		return fetch(u, { method: "HEAD", cache: "no-store" }).then(function(r) {
			return r.ok ? parseInt(r.headers.get("content-length") || "0") : -1;
		}).catch(function() { return -1; });
	})).then(function(sizes) {

	var needed_urls  = [];
	var needed_dests = [];
	for (var i = 0; i < urls.length; i++) {
		var name = destName(urls[i]);
		var have = -1;
		try { have = FS.stat(dests[i] + name).size; } catch(e) {}
		if (always_refresh[urls[i]] || have < 0 || (sizes[i] > 0 && have !== sizes[i])) {
			needed_urls.push(urls[i]);
			needed_dests.push(dests[i]);
		}
	}

	if (!needed_urls.length) {
		if (statusEl) statusEl.innerHTML = "Starting...";
		// persist the cleanup above, nothing else changed
		if (pruned) FS.syncfs(false, function(err) { if (err) console.warn("cleanup syncfs:", err); Module.paks_ready = 1; });
		else Module.paks_ready = 1;
		return;
	}

	var idx = 0;

	function next() {
		if (idx >= needed_urls.length) {
			if (statusEl) statusEl.innerHTML = "Saving game files...";
			FS.syncfs(false, function(err) {
				if (err) console.warn("pak syncfs:", err);
				if (progressEl) progressEl.hidden = true;
				if (statusEl)   statusEl.innerHTML = "Starting...";
				Module.paks_ready = 1;
			});
			return;
		}
		var url  = needed_urls[idx];
		var dest = needed_dests[idx];
		idx++;
		var name = destName(url);
		if (statusEl)   statusEl.innerHTML = "Downloading " + name + " (" + idx + "/" + needed_urls.length + ")...";
		if (progressEl) { progressEl.value = 0; progressEl.max = 100; progressEl.hidden = false; }

		// versioned pks are immutable: let the HTTP cache serve them if IndexedDB was cleared
		fetch(url, { cache: always_refresh[url] ? "no-store" : "default" }).then(function(resp) {
			if (!resp.ok) throw new Error("HTTP " + resp.status);
			var total  = parseInt(resp.headers.get("content-length") || "0");
			var reader = resp.body.getReader();
			var chunks = [];
			var loaded = 0;

			function pump() {
				return reader.read().then(function(r) {
					if (r.done) {
						var buf = new Uint8Array(loaded);
						var off = 0;
						for (var j = 0; j < chunks.length; j++) {
							buf.set(chunks[j], off);
							off += chunks[j].length;
						}
						FS.writeFile(dest + name, buf);
						next();
						return;
					}
					chunks.push(r.value);
					loaded += r.value.length;
					if (total && progressEl)
						progressEl.value = Math.round(loaded / total * 100);
					return pump();
				});
			}
			return pump();
		}).catch(function(err) {
			console.error("pak download failed:", url, err);
			next();
		});
	}
	next();

	});  // sizes

	}  // start

	fetch("/downloads/s4ndmod26/latest.txt", { cache: "no-store" }).then(function(resp) {
		if (!resp.ok) throw new Error("HTTP " + resp.status);
		return resp.text();
	}).then(function(t) {
		var name = t.trim();
		if (!/^s4ndmod26[A-Za-z0-9._-]*\.pk3$/.test(name)) throw new Error("bad name: " + name);
		return name;
	}).catch(function(err) {
		console.error("latest.txt failed, falling back to s4ndmod26.pk3:", err);
		return "s4ndmod26.pk3";
	}).then(start);
});

EM_JS(void, js_begin_download, (const char *localNamePtr, const char *remoteNamePtr, const char *baseUrlPtr), {
	var localName = UTF8ToString(localNamePtr);
	var remoteName = UTF8ToString(remoteNamePtr);
	var baseUrl = UTF8ToString(baseUrlPtr);
	var statusEl = document.getElementById("status");
	var progressEl = document.getElementById("progress");

	function ensureDirTree(path) {
		var parts = path.split("/").filter(Boolean);
		var acc = "";
		for (var i = 0; i < parts.length; i++) {
			acc += "/" + parts[i];
			try { FS.mkdir(acc); } catch (e) {}
		}
	}

	function writeFile(destPath, bytes) {
		var slash = destPath.lastIndexOf("/");
		if (slash > 0) {
			ensureDirTree(destPath.slice(0, slash));
		}
		FS.writeFile(destPath, bytes);
	}

	function normalizeBase(url) {
		if (!url) {
			return "";
		}
		while (url.length > 0 && url.charAt(url.length - 1) === "/") {
			url = url.slice(0, -1);
		}
		return url;
	}

	var normalizedBase = normalizeBase(baseUrl);
	var url = normalizedBase ? (normalizedBase + "/" + remoteName) : remoteName;
	var destPath = "/s4ndmod/" + localName;

	Module.download_status = 1;

	if (statusEl) statusEl.innerHTML = "Downloading " + remoteName + "...";
	if (progressEl) {
		progressEl.value = 0;
		progressEl.max = 100;
		progressEl.hidden = false;
	}

	fetch(url, { cache: "no-store" }).then(function(resp) {
		if (!resp.ok) throw new Error("HTTP " + resp.status);
		var total = parseInt(resp.headers.get("content-length") || "0", 10);
		var reader = resp.body.getReader();
		var chunks = [];
		var loaded = 0;

		function pump() {
			return reader.read().then(function(r) {
				if (r.done) {
					var buf = new Uint8Array(loaded);
					var off = 0;
					for (var j = 0; j < chunks.length; j++) {
						buf.set(chunks[j], off);
						off += chunks[j].length;
					}
					writeFile(destPath, buf);
					FS.syncfs(false, function(err) {
						if (err) {
							console.error("download syncfs failed:", err);
							Module.download_status = -1;
						} else {
							if (progressEl) progressEl.hidden = true;
							if (statusEl) statusEl.innerHTML = "Download complete.";
							Module.download_status = 2;
						}
					});
					return;
				}
				chunks.push(r.value);
				loaded += r.value.length;
				if (total && progressEl) {
					progressEl.value = Math.round(loaded / total * 100);
				}
				return pump();
			});
		}

		return pump();
	}).catch(function(err) {
		console.error("WASM download failed:", url, err);
		Module.download_status = -1;
	});
});

void wasm_ensure_paks(void)
{
	js_ensure_paks();
}

int wasm_paks_ready(void)
{
	return EM_ASM_INT(return Module.paks_ready | 0;);
}

void wasm_begin_download(const char *localName, const char *remoteName, const char *baseUrl)
{
	js_begin_download(localName, remoteName, baseUrl);
}

int wasm_download_status(void)
{
	return EM_ASM_INT(return Module.download_status | 0;);
}

void wasm_vid_resize(void)
{
	// Notify JS after a resolution change
	EM_ASM(
		if (typeof Module.winResized === 'function')
			Module.winResized();
	);
}

void wasm_capture_mouse(void)
{
	// Ensure the pointer is captured in the canvas
	EM_ASM(
		if (typeof Module.captureMouse === 'function')
			Module.captureMouse();
	);
}

EMSCRIPTEN_KEEPALIVE
void wasm_set_cvar(const char *name, const char *value)
{
	Cvar_Set(name, value);
}

EMSCRIPTEN_KEEPALIVE
const char *wasm_get_cvar(const char *name)
{
	return Cvar_VariableString(name);
}

EMSCRIPTEN_KEEPALIVE
const char *wasm_get_raw_config(void)
{
	// Returns the actual on-disk wolfconfig_mp.cfg content (the file the
	// engine itself execs at boot via Com_ExecuteCfg()), not a synthesized
	// subset - lets the Raw Config tab show/edit the real thing. Static
	// buffer freed-then-reallocated each call rather than left to leak,
	// since this can be called repeatedly across a long session.
	static char *contents = NULL;
	void *data;
	long len;

	if (contents) {
		Z_Free(contents);
		contents = NULL;
	}

	len = FS_ReadFile(Q3CONFIG_CFG, &data);
	if (len < 0) {
		return "";
	}

	contents = Z_Malloc(len + 1);
	Com_Memcpy(contents, data, len);
	contents[len] = '\0';
	FS_FreeFile(data);
	return contents;
}

EMSCRIPTEN_KEEPALIVE
void wasm_set_raw_config(const char *text)
{
	// Written verbatim - the engine execs this file at boot the same as
	// any other startup cfg (see Com_ExecuteCfg()), so whatever's here
	// takes effect on the next reload with no argv/cvar plumbing needed.
	FS_WriteFile(Q3CONFIG_CFG, text, (int)strlen(text));
}

// K_PAD0_A..K_PAD0_TOUCHPAD is one contiguous block in keycodes.h (see the
// "Gamepad controls" comment there) - everything below it is keyboard/
// mouse, everything in it is gamepad. Used to keep the Keyboard Binds and
// Controller Binds tabs from finding/clobbering each other's bind for the
// same command (most actions are legitimately bound on both at once, e.g.
// +forward on both UPARROW and PAD0_LEFTSTICK_UP - see wasmjoy.cfg).
//
// K_JOY1/K_JOY2 are the one exception: legacy generic-joystick-button
// keycodes that sit earlier in the enum, alongside K_AUX*/K_WORLD_*/etc,
// not inside the K_PAD0_* block - but this project's default config binds
// them to +leanleft/+leanright (see IN_GamepadMove's trigger+modifier
// lean handling in sdl_input.c and "bind JOY1/JOY2" in wolfconfig_mp.cfg),
// so they're gamepad binds in practice. Without carving them out here,
// the Controller Binds tab could never find or clear a lean bind - it
// would always show as unbound, and rebinding would leave the old JOY1/
// JOY2 bind stuck alongside the new one instead of replacing it.
static int wasm_bind_ranges(int gamepadOnly, int spans[2][2])
{
	if (gamepadOnly) {
		spans[0][0] = K_JOY1;   spans[0][1] = K_JOY2 + 1;
		spans[1][0] = K_PAD0_A; spans[1][1] = K_PAD0_TOUCHPAD + 1;
	} else {
		spans[0][0] = 0;        spans[0][1] = K_JOY1;
		spans[1][0] = K_JOY2 + 1; spans[1][1] = K_PAD0_A;
	}
	return 2;
}

EMSCRIPTEN_KEEPALIVE
const char *wasm_get_bound_key(const char *command, int gamepadOnly)
{
	int i, s, nSpans, spans[2][2];

	nSpans = wasm_bind_ranges(gamepadOnly, spans);

	for (s = 0; s < nSpans; s++) {
		for (i = spans[s][0]; i < spans[s][1]; i++) {
			char *binding = Key_GetBinding(i);
			if (binding && binding[0] && !Q_stricmp(binding, command)) {
				return Key_KeynumToString(i, qfalse);
			}
		}
	}
	return "";
}

EMSCRIPTEN_KEEPALIVE
void wasm_rebind_command(const char *keyName, const char *command, int gamepadOnly)
{
	int i, s, nSpans, spans[2][2], newKeynum;

	nSpans = wasm_bind_ranges(gamepadOnly, spans);

	// Clear any existing key (within this input type's spans only - a
	// keyboard rebind must not touch the gamepad bind for the same
	// command, and vice versa) already bound to this command, so
	// rebinding doesn't leave two keys pointing at the same action.
	for (s = 0; s < nSpans; s++) {
		for (i = spans[s][0]; i < spans[s][1]; i++) {
			char *binding = Key_GetBinding(i);
			if (binding && binding[0] && !Q_stricmp(binding, command)) {
				Key_SetBinding(i, "");
			}
		}
	}

	newKeynum = Key_StringToKeynum((char *)keyName);
	if (newKeynum >= 0) {
		Key_SetBinding(newKeynum, command);
	}
}

// Not declared in qcommon.h - only ever called internally by common.c/
// cl_main.c on a throttle. We bypass that throttle for a one-off flush
// right when the user closes the settings panel, so a live-applied cvar
// (e.g. cg_fov) is durable on disk before any reconnect/map-load re-execs
// the persisted mod config over top of it.
void Com_WriteConfiguration( void );
void wasm_persist_fs(void);

EMSCRIPTEN_KEEPALIVE
void wasm_flush_config(void)
{
	// This only rewrites the in-memory (MEMFS-backed) copy of the file -
	// IDBFS's autoPersist push to IndexedDB is asynchronous and NOT done
	// by the time this returns. A location.reload() right after this call
	// can and does race ahead of that persist and lose the write (seen
	// directly: config.cfg read back after reload still had the old
	// value). JS must poll wasm_config_flush_busy() and wait for it to
	// clear before reloading/navigating - see the settings overlay's
	// Apply/Cancel handlers.
	Com_WriteConfiguration();
	wasm_persist_fs();
}

int wasm_config_flush_busy(void)
{
	// Verify whether the config persist to IDBFS is complete
	return EM_ASM_INT(
		return Module.config_flush_busy;
	);
}

EMSCRIPTEN_KEEPALIVE
void wasm_persist_fs(void)
{
	// Same IDBFS push (and Module.config_flush_busy tracking, reused by JS
	// via the existing wasm_config_flush_busy() poll) as wasm_flush_config()
	// above, but WITHOUT the Com_WriteConfiguration() call - that rewrites
	// wolfconfig_mp.cfg from the live cvars, which would immediately
	// clobber a hand-edit just written via wasm_set_raw_config().
	// Also called by Com_Frame after every config write.  A push already in flight
	// does not see a file written after it started, so ask for one more when it ends.
	EM_ASM(
		if (Module.config_flush_busy) { Module.config_persist_again = 1; return; }
		Module.config_flush_busy = 1;
		var push = function() {
			Module.config_persist_again = 0;
			FS.syncfs(false, function(err) {
				if (err)
					console.warn("Failed to persist config:", err);
				else if (Module._debug)
					console.info("Config persisted.");

				if (Module.config_persist_again) push();
				else Module.config_flush_busy = 0;
			});
		};
		push();
	);
}

EMSCRIPTEN_KEEPALIVE
const char *wasm_get_cvar_pending(const char *name)
{
	return Cvar_PendingString(name);
}

// vid_restart in the browser: save the config, let the page copy the pending (latched) settings into its own
// saved copy, wait for the IndexedDB push, then reload.
void wasm_reload_page(void)
{
	Com_WriteConfiguration();
	wasm_persist_fs();
	EM_ASM(
		try { if (Module.beforeReload) Module.beforeReload(); } catch (e) { console.warn(e); }
		var wait = function() {
			if (Module.config_flush_busy) setTimeout(wait, 20);
			else location.reload();
		};
		setTimeout(wait, 50);
	);
}

EMSCRIPTEN_KEEPALIVE
void wasm_exec(const char *text)
{
	// run a console command (used by the page's tests)
	Cbuf_AddText(text);
}

/*
 * Touch controls (the page's on-screen joysticks and buttons, wasm/shell.html).
 */

// 1 while a match is running with no menu, console or chat prompt up: the page shows its touch controls only then,
// so in every menu a touch is an ordinary tap (the engine follows the pointer there).
EMSCRIPTEN_KEEPALIVE
int wasm_touch_active(void)
{
	return clc.state == CA_ACTIVE && !CL_TouchSuppressed() &&
		!( Key_GetCatcher() & ( KEYCATCH_CONSOLE | KEYCATCH_UI | KEYCATCH_MESSAGE ) );
}

// The two sticks, each axis -1..1 (screen y down is +).  Fed through the same joystick-axis path a gamepad uses
// (so look speed, the zoom scaling and aim assist behave as on a controller).  Movement: the engine multiplies the
// axis by j_forward/j_side (0.25) into a -127..127 move command, so a full stick is +-508; look uses the full range.
EMSCRIPTEN_KEEPALIVE
void wasm_touch_axes(float moveX, float moveY, float lookX, float lookY)
{
	if ( moveX != 0.0f || moveY != 0.0f || lookX != 0.0f || lookY != 0.0f ) {
		CL_NoteInput( CL_INPUT_TOUCH );
	}
	Com_QueueEvent( 0, SE_JOYSTICK_AXIS, j_side_axis->integer,    (int)( moveX * 508.0f ),   0, NULL );
	Com_QueueEvent( 0, SE_JOYSTICK_AXIS, j_forward_axis->integer, (int)( moveY * 508.0f ),   0, NULL );
	Com_QueueEvent( 0, SE_JOYSTICK_AXIS, j_yaw_axis->integer,     (int)( lookX * 32767.0f ), 0, NULL );
	Com_QueueEvent( 0, SE_JOYSTICK_AXIS, j_pitch_axis->integer,   (int)( lookY * 32767.0f ), 0, NULL );
}

// The in-game menu (a phone has no Escape key).
// swipe look: finger movement in CSS pixels since the last call (see CL_TouchLook)
EMSCRIPTEN_KEEPALIVE
void wasm_touch_look(float dx, float dy)
{
	CL_NoteInput( CL_INPUT_TOUCH );
	CL_TouchLook( dx, dy );
}

// Which of the class-specific buttons the page shows: bit 0 Scope (a soldier holding the Mauser), bit 1 Binoc (a
// lieutenant with binoculars).  Same rules as the Android controls (cl_touch.c).
EMSCRIPTEN_KEEPALIVE
int wasm_touch_extras(void)
{
	const playerState_t *ps;
	int bits = 0;

	if ( !cl.snap.valid ) {
		return 0;
	}
	ps = &cl.snap.ps;
	if ( ps->stats[STAT_PLAYER_CLASS] == PC_SOLDIER && ( ps->weapon == WP_MAUSER || ps->weapon == WP_SNIPERRIFLE ) ) {
		bits |= 1;
	}
	if ( ps->stats[STAT_PLAYER_CLASS] == PC_LT && ( ps->stats[STAT_KEYS] & ( 1 << INV_BINOCS ) ) ) {
		bits |= 2;
	}
	return bits;
}

// 1 while something takes typed text: a text field in a menu (the ui sets ui_textInput), the console or the chat
// line.  The page raises the phone's on-screen keyboard while this is set (same rule as the Android client).
EMSCRIPTEN_KEEPALIVE
int wasm_wants_text(void)
{
	return ( Cvar_VariableIntegerValue( "ui_textInput" ) && ( Key_GetCatcher() & KEYCATCH_UI ) ) ||
		( Key_GetCatcher() & ( KEYCATCH_CONSOLE | KEYCATCH_MESSAGE ) );
}

// Text from the page's on-screen keyboard (a phone keyboard sends no key events the engine could read): one
// character, as a Unicode code point, and the three editing keys (1 = backspace, 2 = enter, 3 = escape).
EMSCRIPTEN_KEEPALIVE
void wasm_text_char(int codepoint)
{
	if ( codepoint >= 32 ) {
		Com_QueueEvent( 0, SE_CHAR, codepoint, 0, 0, NULL );
	}
}

EMSCRIPTEN_KEEPALIVE
void wasm_text_key(int which)
{
	int key = which == 1 ? K_BACKSPACE : ( which == 3 ? K_ESCAPE : K_ENTER );

	Com_QueueEvent( 0, SE_KEY, key, qtrue,  0, NULL );
	Com_QueueEvent( 0, SE_KEY, key, qfalse, 0, NULL );
}

EMSCRIPTEN_KEEPALIVE
void wasm_touch_menu(void)
{
	Com_QueueEvent( 0, SE_KEY, K_ESCAPE, qtrue,  0, NULL );
	Com_QueueEvent( 0, SE_KEY, K_ESCAPE, qfalse, 0, NULL );
}
