/*
===========================================================================
cl_touch.c -- on-screen touch controls drawn and handled by the engine (Android).

The same layout and behaviour as the browser client's controls (wasm/shell.html, "Touch controls"):
a floating move stick on the left, swipe-to-look on the right (a quick tap fires one shot, tap then
press again holds fire while the finger drags), and round buttons for jump / crouch / reload /
weapon next+prev / lean / use / menu / limbo.  Pushing the stick all the way forward sprints.

The move stick feeds the joystick-axis path (as wasm_touch_axes does), the swipe goes through
CL_TouchLook, and the buttons are console commands, so look speed, aim assist and key binds behave
exactly as with a controller.  Everything here is in screen pixels (the renderer's 2D space).
===========================================================================
*/

#include "client.h"

#ifdef __ANDROID__
#include "../sdl/sdl_xr.h"

#define TOUCH_MAX 10

enum { OWN_NONE = 0, OWN_MOVE, OWN_LOOK, OWN_BTN };

enum { TB_JUMP, TB_CROUCH, TB_RELOAD, TB_NEXT, TB_PREV, TB_LEANL, TB_LEANR, TB_USE, TB_MENU, TB_LIMBO, TB_SCORES, TB_DROP, TB_SCOPE, TB_BINOC, TB_SETTINGS, TB_COUNT };

typedef struct {
	const char *label;
	const char *press;      // command on press ("+x" ones are released with 'release')
	const char *release;
	qboolean   small;
	qboolean   toggle;      // crouch: tap to crouch, tap again to stand
} tbDef_t;

static const tbDef_t tbDefs[TB_COUNT] = {
	{ "Jump",   "+moveup",    "-moveup",    qfalse, qfalse },
	{ "Crouch", "+movedown",  "-movedown",  qfalse, qtrue  },
	{ "Reload", "+reload",    "-reload",    qtrue,  qfalse },
	{ "Wpn v",  "weapnext",   NULL,         qtrue,  qfalse },
	{ "Wpn ^",  "weapprev",   NULL,         qtrue,  qfalse },
	{ "<Lean",  "+leanleft",  "-leanleft",  qtrue,  qfalse },
	{ "Lean>",  "+leanright", "-leanright", qtrue,  qfalse },
	{ "Use",    "+activate",  "-activate",  qtrue,  qfalse },
	{ "Menu",   NULL,         NULL,         qtrue,  qfalse },
	{ "Limbo",  "OpenLimboMenu", NULL,      qtrue,  qfalse },
	{ "Score",  "+scores",    "-scores",    qtrue,  qfalse },   // hold to look at the scoreboard
	{ "Drop",   "+dropweapon", "-dropweapon", qtrue, qfalse },
	{ "Scope",  "weapalt",    NULL,         qtrue,  qfalse },   // only with the Mauser (soldier)
	{ "Binoc",  "+zoom",      "-zoom",      qtrue,  qfalse },   // only for the lieutenant
	{ "Set",    "touchsettings", NULL,      qtrue,  qfalse },   // the touch settings panel (below)
};

typedef struct {
	int       id;
	int       owner;
	int       btn;
	float     lx, ly;       // last position
} finger_t;

static finger_t fingers[TOUCH_MAX];

// layout, recomputed every frame (screen size can change)
static float lyW, lyH, lyDp;            // screen size, pixels per CSS-like dp
static float lyBase, lyBtn;
static float btnX[TB_COUNT], btnY[TB_COUNT], btnR[TB_COUNT];
static float idleBaseX, idleBaseY;
static float touchAlpha = 1.0f;         // cl_touchAlpha: opacity of everything drawn

static qboolean btnDown[TB_COUNT];
static qboolean crouchOn;

// move stick
static qboolean stickOn;
static float stickCx, stickCy, stickR;
static float moveV[2], sentV[2];
static float knobDx, knobDy;
static qboolean sprinting;

// fire
static struct {
	qboolean down, moved, holding;
	int      lastTapEnd, startT, offAt;
	float    sx, sy;
} fire;

static qboolean wasActive;
static qboolean aaTuned;

// Scope and Binoc only exist when they would do something: a soldier holding the Mauser (weapalt flips it in and
// out of its scope), a lieutenant with binoculars (hold to look through them).
static qboolean TouchBtnVisible( int i ) {
	const playerState_t *ps;

	if ( i != TB_SCOPE && i != TB_BINOC ) {
		return qtrue;
	}
	if ( !cl.snap.valid ) {
		return qfalse;
	}
	ps = &cl.snap.ps;
	if ( i == TB_SCOPE ) {
		return ps->stats[STAT_PLAYER_CLASS] == PC_SOLDIER && ( ps->weapon == WP_MAUSER || ps->weapon == WP_SNIPERRIFLE );
	}
	return ps->stats[STAT_PLAYER_CLASS] == PC_LT && ( ps->stats[STAT_KEYS] & ( 1 << INV_BINOCS ) );
}

static float TouchClamp( float lo, float v, float hi ) {
	return v < lo ? lo : ( v > hi ? hi : v );
}

static void TouchLayout( void ) {
	float v, vcss, sm, b, scale;

	lyW = (float)cls.glconfig.vidWidth;
	lyH = (float)cls.glconfig.vidHeight;
	// a phone's short side is about 390 dp: that is the scale the browser layout (CSS pixels) was made for
	lyDp = ( lyW < lyH ? lyW : lyH ) / 390.0f;
	if ( lyDp < 1.0f ) {
		lyDp = 1.0f;
	}
	v = ( lyW < lyH ? lyW : lyH ) / 100.0f;             // 1 vmin in pixels
	vcss = v / lyDp;
	// cl_touchScale (Touch Controls menu) resizes the buttons and the stick; their positions stay where they are
	scale = TouchClamp( 0.5f, Cvar_VariableValue( "cl_touchScale" ), 1.5f );
	lyBtn  = TouchClamp( 52.0f, 15.0f * vcss, 72.0f ) * lyDp * scale;
	lyBase = TouchClamp( 110.0f, 30.0f * vcss, 170.0f ) * lyDp * scale;
	b  = lyBtn;
	sm = lyBtn * 0.8f;

#define PLACE( i, cx, cy, size ) do { btnX[i] = (cx); btnY[i] = (cy); btnR[i] = (size) * 0.5f; } while ( 0 )
	PLACE( TB_JUMP,   lyW - 28 * v - b * 0.7f, lyH - 28 * v - b * 0.7f, b * 1.4f );
	PLACE( TB_CROUCH, lyW - 8 * v - b * 0.5f,  lyH - 24 * v - b * 0.5f, b );
	// level with Jump, a clear gap to its left (it used to touch the Jump circle)
	PLACE( TB_RELOAD, lyW - 58 * v, lyH - 38 * v, sm );
	PLACE( TB_NEXT,   lyW - 8 * v - sm * 0.5f,  lyH - 42 * v - sm * 0.5f, sm );
	PLACE( TB_PREV,   lyW - 8 * v - sm * 0.5f,  lyH - 56 * v - sm * 0.5f, sm );
	PLACE( TB_LEANL,  15 * v, lyH - 9 * v,  sm );
	PLACE( TB_LEANR,  29 * v, lyH - 9 * v,  sm );
	PLACE( TB_USE,    28 * v, lyH - 61 * v, sm );
	PLACE( TB_MENU,   12 * lyDp + sm * 0.5f, 12 * lyDp + sm * 0.5f, sm );
	PLACE( TB_LIMBO,  22 * lyDp + sm * 1.5f, 12 * lyDp + sm * 0.5f, sm );
	PLACE( TB_SCORES, 32 * lyDp + sm * 2.5f, 12 * lyDp + sm * 0.5f, sm );
	PLACE( TB_SETTINGS, 42 * lyDp + sm * 3.5f, 12 * lyDp + sm * 0.5f, sm );
	PLACE( TB_DROP,   lyW - 8 * v - sm * 0.5f, lyH - 70 * v - sm * 0.5f, sm );
	// left side, beside Use: the left thumb scopes in, the right one fires
	PLACE( TB_SCOPE,  28 * v + sm * 1.3f, lyH - 61 * v, sm );
	PLACE( TB_BINOC,  28 * v + sm * 1.3f, lyH - 61 * v, sm );     // never both at once
#undef PLACE

	idleBaseX = 22 * v;
	idleBaseY = lyH - 36 * v;
}

static void TouchCmd( const char *text ) {
	Cbuf_AddText( text );
	Cbuf_AddText( "\n" );
}

static void TouchSendAxes( void ) {
	if ( moveV[0] == sentV[0] && moveV[1] == sentV[1] ) {
		return;
	}
	sentV[0] = moveV[0];
	sentV[1] = moveV[1];
	// same path as a gamepad's left stick (see wasm_touch_axes): the engine multiplies by j_forward/j_side
	Com_QueueEvent( 0, SE_JOYSTICK_AXIS, j_side_axis->integer,    (int)( moveV[0] * 508.0f ), 0, NULL );
	Com_QueueEvent( 0, SE_JOYSTICK_AXIS, j_forward_axis->integer, (int)( moveV[1] * 508.0f ), 0, NULL );
}

// Sprint: the stick pushed all the way forward (within ~60 degrees of straight up); easing below ~85% stops it.
static void TouchUpdateSprint( void ) {
	float m = sqrtf( moveV[0] * moveV[0] + moveV[1] * moveV[1] );
	qboolean want = sprinting ? ( m >= 0.85f && moveV[1] < -0.4f ) : ( m >= 0.97f && moveV[1] < -0.5f );

	if ( want == sprinting ) {
		return;
	}
	sprinting = want;
	TouchCmd( want ? "+sprint" : "-sprint" );
}

static void TouchStickVec( float x, float y ) {
	float dx = ( x - stickCx ) / stickR, dy = ( y - stickCy ) / stickR;
	float m = sqrtf( dx * dx + dy * dy );

	if ( m > 1.0f ) {
		dx /= m;
		dy /= m;
		m = 1.0f;
	}
	knobDx = dx * stickR;
	knobDy = dy * stickR;
	if ( m < 0.12f ) {
		moveV[0] = moveV[1] = 0.0f;
	} else {
		float s = ( ( m - 0.12f ) / 0.88f ) / m;
		moveV[0] = dx * s;
		moveV[1] = dy * s;
	}
	TouchUpdateSprint();
	TouchSendAxes();
}

static void TouchStickEnd( void ) {
	stickOn = qfalse;
	moveV[0] = moveV[1] = 0.0f;
	knobDx = knobDy = 0.0f;
	TouchUpdateSprint();
	TouchSendAxes();
}

static void FireOn( void )  { if ( !fire.down ) { fire.down = qtrue;  TouchCmd( "+attack" ); } }
static void FireOff( void ) { if ( fire.down )  { fire.down = qfalse; TouchCmd( "-attack" ); } }

static void TouchButtonPress( int i ) {
	const tbDef_t *d = &tbDefs[i];

	if ( i == TB_MENU ) {
		Com_QueueEvent( 0, SE_KEY, K_ESCAPE, qtrue,  0, NULL );
		Com_QueueEvent( 0, SE_KEY, K_ESCAPE, qfalse, 0, NULL );
		btnDown[i] = qtrue;
		return;
	}
	if ( d->toggle ) {
		crouchOn = !crouchOn;
		TouchCmd( crouchOn ? d->press : d->release );
		btnDown[i] = qtrue;
		return;
	}
	TouchCmd( d->press );
	btnDown[i] = qtrue;
}

static void TouchButtonRelease( int i ) {
	const tbDef_t *d = &tbDefs[i];

	btnDown[i] = qfalse;
	if ( !d->toggle && d->release ) {
		TouchCmd( d->release );
	}
}

// let go of everything (the controls went away: a menu opened, the player died, the match ended)
static void TouchReleaseAll( void ) {
	int i;

	for ( i = 0; i < TOUCH_MAX; i++ ) {
		fingers[i].owner = OWN_NONE;
	}
	for ( i = 0; i < TB_COUNT; i++ ) {
		if ( btnDown[i] ) {
			TouchButtonRelease( i );
		}
	}
	if ( crouchOn ) {
		crouchOn = qfalse;
		TouchCmd( "-movedown" );
	}
	if ( stickOn || moveV[0] || moveV[1] ) {
		TouchStickEnd();
	}
	if ( sprinting ) {
		sprinting = qfalse;
		TouchCmd( "-sprint" );
	}
	fire.holding = qfalse;
	fire.offAt = 0;
	FireOff();
}

/*
A thumb is less precise than a stick, so once per device the controller aim assist is made a little
stronger - only for settings still at a shipped default (a player's own tuning is never overwritten).
(Same table as the browser controls.)
*/
static void TouchTuneAimAssist( void ) {
	static const struct { const char *name; float def[3]; int nDef; float want; } aa[] = {
		{ "cl_controllerAimAssistTrack",    { 0.5f, 0.6f, 0 },       2, 0.7f  },
		{ "cl_controllerAimAssistPull",     { 2.0f, 0, 0 },          1, 2.5f  },
		{ "cl_controllerAimAssistSlowdown", { 0.72f, 0.65f, 0.55f }, 3, 0.55f },
		{ "cl_controllerAimAssistRadius",   { 40.0f, 50.0f, 60.0f }, 3, 70.0f },
		{ "cl_controllerAimAssistMaxAngle", { 8.0f, 10.0f, 0 },      2, 12.0f },
		{ "cl_controllerAimAssistMinAngle", { 3.0f, 0, 0 },          1, 4.0f  },
	};
	int i, j;

	if ( aaTuned ) {
		return;
	}
	aaTuned = qtrue;
	if ( Cvar_VariableIntegerValue( "cl_touchAimAssistTuned" ) ) {
		return;
	}
	for ( i = 0; i < (int)ARRAY_LEN( aa ); i++ ) {
		float cur = Cvar_VariableValue( aa[i].name );

		for ( j = 0; j < aa[i].nDef; j++ ) {
			if ( fabsf( cur - aa[i].def[j] ) < 1e-6f ) {
				Cvar_Set( aa[i].name, va( "%g", aa[i].want ) );
				break;
			}
		}
	}
	Cvar_Get( "cl_touchAimAssistTuned", "0", CVAR_ARCHIVE );
	Cvar_Set( "cl_touchAimAssistTuned", "1" );
}


static void TouchText( float cx, float cy, float w, const char *s );
static void TouchDisc( float cx, float cy, float r, const vec4_t color );
static void TouchRing( float cx, float cy, float r, const vec4_t ring, const vec4_t fill );

/* ---- the touch settings panel ----
Opened by the Set button (top left) or the `touchsettings` command (Controls > Misc > Touch Controls...).  A translucent
panel in the middle of the screen with big sliders for look sensitivity, button size and button opacity, over the real
controls (still drawn, so a change is seen as it is made).  While it is open every touch goes to it and the game gets none.
*/
enum { PS_SENS, PS_SCALE, PS_ALPHA, PS_COUNT };

static const struct {
	const char *label, *cvar;
	float lo, hi, def, step;
	qboolean percent;
} psDefs[PS_COUNT] = {
	{ "Look sensitivity", "cl_touchLookSens", 0.05f, 0.6f, 0.2f, 0.01f, qfalse },
	{ "Button size",      "cl_touchScale",    0.5f,  1.5f, 1.0f, 0.05f, qtrue  },
	{ "Button opacity",   "cl_touchAlpha",    0.3f,  1.0f, 1.0f, 0.05f, qtrue  },
};

static qboolean panelOpen;
static int panelFinger = -1, panelDrag = -1;
static float pnX, pnY, pnW, pnH;                                    // the panel
static float pnTrX0, pnTrX1, pnRowY[PS_COUNT], pnRowH, pnBtn;       // slider tracks, row geometry, -/+ button size
static float pnResetX, pnDoneX, pnBtnY, pnBtnW, pnBtnH;             // the two buttons at the bottom

qboolean CL_TouchPanelOpen( void ) {
	return panelOpen;
}

static void TouchPanelLayout( void ) {
	float d = lyDp, rowTop;
	int i;

	pnW = TouchClamp( 300.0f * d, lyW * 0.6f, 460.0f * d );
	pnH = 262.0f * d;
	if ( pnH > lyH - 8.0f * d ) {
		pnH = lyH - 8.0f * d;
	}
	pnX = floorf( ( lyW - pnW ) * 0.5f );
	pnY = floorf( ( lyH - pnH ) * 0.5f );
	pnRowH = 52.0f * d;
	pnBtn = 38.0f * d;
	rowTop = pnY + 34.0f * d;
	for ( i = 0; i < PS_COUNT; i++ ) {
		pnRowY[i] = rowTop + i * pnRowH;
	}
	pnTrX0 = pnX + 14.0f * d + pnBtn + 8.0f * d + 15.0f * d;           // inset by the thumb's radius
	pnTrX1 = pnX + pnW - 14.0f * d - pnBtn - 8.0f * d - 15.0f * d;
	pnBtnW = ( pnW - 14.0f * d * 3.0f ) * 0.5f;
	pnBtnH = 38.0f * d;
	pnBtnY = pnY + pnH - 10.0f * d - pnBtnH;
	pnResetX = pnX + 14.0f * d;
	pnDoneX = pnX + pnW - 14.0f * d - pnBtnW;
}

static float PanelGet( int i ) {
	return TouchClamp( psDefs[i].lo, Cvar_VariableValue( psDefs[i].cvar ), psDefs[i].hi );
}

static void PanelSet( int i, float v ) {
	// snap to the slider's step so the cvar holds a tidy number
	v = TouchClamp( psDefs[i].lo, v, psDefs[i].hi );
	v = floorf( v / psDefs[i].step + 0.5f ) * psDefs[i].step;
	Cvar_Set( psDefs[i].cvar, va( "%g", TouchClamp( psDefs[i].lo, v, psDefs[i].hi ) ) );
}

static qboolean InRect( float x, float y, float rx, float ry, float rw, float rh ) {
	return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

void CL_TouchPanelClose( void ) {
	if ( !panelOpen ) {
		return;
	}
	panelOpen = qfalse;
	panelFinger = panelDrag = -1;
	Cvar_Set( "cl_touchPanelOpen", "0" );
}

/*
===============
CL_TouchSettings_f

`touchsettings`: opens the panel.  From the in-game menu the menu is closed first (the panel and the controls are what
is wanted on screen); from the main menu it stays underneath.
===============
*/
void CL_TouchSettings_f( void ) {
	if ( panelOpen ) {
		return;
	}
	if ( clc.state == CA_ACTIVE && uivm && ( Key_GetCatcher() & KEYCATCH_UI ) ) {
		VM_Call( uivm, UI_SET_ACTIVE_MENU, UIMENU_NONE );
	}
	TouchReleaseAll();
	panelOpen = qtrue;
	panelFinger = panelDrag = -1;
	Cvar_Set( "cl_touchPanelOpen", "1" );
}

static void TouchPanelEvent( int type, int id, float x, float y ) {
	int i;

	TouchLayout();
	TouchPanelLayout();

	if ( type == 0 ) {
		if ( panelFinger >= 0 ) {
			return;
		}
		panelFinger = id;
		panelDrag = -1;
		for ( i = 0; i < PS_COUNT; i++ ) {
			float ty = pnRowY[i] + 22.0f * lyDp;       // the track line of the row

			if ( InRect( x, y, pnX + 14.0f * lyDp, ty, pnBtn, pnBtn ) ) {            // minus
				PanelSet( i, PanelGet( i ) - psDefs[i].step * ( psDefs[i].percent ? 1.0f : 2.0f ) );
				return;
			}
			if ( InRect( x, y, pnX + pnW - 14.0f * lyDp - pnBtn, ty, pnBtn, pnBtn ) ) {   // plus
				PanelSet( i, PanelGet( i ) + psDefs[i].step * ( psDefs[i].percent ? 1.0f : 2.0f ) );
				return;
			}
			if ( InRect( x, y, pnTrX0 - 10.0f * lyDp, ty - 4.0f * lyDp, pnTrX1 - pnTrX0 + 20.0f * lyDp, pnBtn + 8.0f * lyDp ) ) {
				panelDrag = i;
				PanelSet( i, psDefs[i].lo + TouchClamp( 0.0f, ( x - pnTrX0 ) / ( pnTrX1 - pnTrX0 ), 1.0f ) * ( psDefs[i].hi - psDefs[i].lo ) );
				return;
			}
		}
		if ( InRect( x, y, pnResetX, pnBtnY, pnBtnW, pnBtnH ) ) {
			for ( i = 0; i < PS_COUNT; i++ ) {
				PanelSet( i, psDefs[i].def );
			}
		} else if ( InRect( x, y, pnDoneX, pnBtnY, pnBtnW, pnBtnH ) ) {
			CL_TouchPanelClose();
		}
		return;
	}
	if ( id != panelFinger ) {
		return;
	}
	if ( type == 1 && panelDrag >= 0 ) {
		PanelSet( panelDrag, psDefs[panelDrag].lo + TouchClamp( 0.0f, ( x - pnTrX0 ) / ( pnTrX1 - pnTrX0 ), 1.0f ) *
			( psDefs[panelDrag].hi - psDefs[panelDrag].lo ) );
	}
	if ( type == 2 ) {
		panelFinger = panelDrag = -1;
	}
}

static void TouchRect( float x, float y, float w, float h, const vec4_t color ) {
	re.SetColor( color );
	re.DrawStretchPic( x, y, w, h, 0, 0, 0, 0, cls.whiteShader );
}

static void TouchPanelDraw( void ) {
	static const vec4_t bg = { 0, 0, 0, 0.90f }, edge = { 1, 1, 1, 0.35f }, white = { 1, 1, 1, 0.95f }, dim = { 1, 1, 1, 0.55f },
		track = { 1, 1, 1, 0.25f }, fill = { 1, 0.78f, 0.31f, 0.9f }, btn = { 0.38f, 0.5f, 0.75f, 0.75f }, shade = { 0, 0, 0, 0.45f };
	float d = lyDp, cw = 7.0f * d, savedAlpha = touchAlpha;
	int i;

	TouchLayout();
	TouchPanelLayout();
	touchAlpha = 1.0f;                                    // the panel itself ignores the opacity setting

	if ( clc.state != CA_ACTIVE ) {                       // no game behind it: dim the menu
		TouchRect( 0, 0, lyW, lyH, shade );
	}
	TouchRect( pnX - 2.0f, pnY - 2.0f, pnW + 4.0f, pnH + 4.0f, edge );
	TouchRect( pnX, pnY, pnW, pnH, bg );
	re.SetColor( white );
	TouchText( pnX + pnW * 0.5f, pnY + 17.0f * d, cw * 1.15f, "Touch controls" );

	for ( i = 0; i < PS_COUNT; i++ ) {
		float v = PanelGet( i ), f = ( v - psDefs[i].lo ) / ( psDefs[i].hi - psDefs[i].lo );
		float ty = pnRowY[i] + 22.0f * d, tcy = ty + pnBtn * 0.5f;
		float tx = pnTrX0 + f * ( pnTrX1 - pnTrX0 );
		const char *val = psDefs[i].percent ? va( "%d%%", (int)( v * 100.0f + 0.5f ) ) : va( "%.2f", v );
		float th = 6.0f * d;

		re.SetColor( white );
		{
			// label on the left, value on the right (TouchText centres on x)
			float lx = pnX + 14.0f * d + strlen( psDefs[i].label ) * cw * 0.5f;
			float vx = pnX + pnW - 14.0f * d - strlen( val ) * cw * 0.5f;

			TouchText( lx, pnRowY[i] + 11.0f * d, cw, psDefs[i].label );
			re.SetColor( fill );
			TouchText( vx, pnRowY[i] + 11.0f * d, cw, val );
		}
		TouchRect( pnTrX0 - 15.0f * d, tcy - th * 0.5f, pnTrX1 - pnTrX0 + 30.0f * d, th, track );
		TouchRect( pnTrX0, tcy - th * 0.5f, tx - pnTrX0, th, fill );
		TouchDisc( tx, tcy, 15.0f * d, white );
		// - and + buttons
		TouchRing( pnX + 14.0f * d + pnBtn * 0.5f, tcy, pnBtn * 0.5f, dim, btn );
		TouchRing( pnX + pnW - 14.0f * d - pnBtn * 0.5f, tcy, pnBtn * 0.5f, dim, btn );
		{
			// the font's hyphen is a dot: draw the signs
			float mx = pnX + 14.0f * d + pnBtn * 0.5f, px = pnX + pnW - 14.0f * d - pnBtn * 0.5f, a = 7.0f * d, t = 2.0f * d;

			TouchRect( mx - a, tcy - t, 2.0f * a, 2.0f * t, white );
			TouchRect( px - a, tcy - t, 2.0f * a, 2.0f * t, white );
			TouchRect( px - t, tcy - a, 2.0f * t, 2.0f * a, white );
		}
	}

	TouchRect( pnResetX, pnBtnY, pnBtnW, pnBtnH, btn );
	TouchRect( pnDoneX, pnBtnY, pnBtnW, pnBtnH, btn );
	re.SetColor( white );
	TouchText( pnResetX + pnBtnW * 0.5f, pnBtnY + pnBtnH * 0.5f, cw * 1.15f, "Reset" );
	TouchText( pnDoneX + pnBtnW * 0.5f, pnBtnY + pnBtnH * 0.5f, cw * 1.15f, "Done" );
	re.SetColor( NULL );
	touchAlpha = savedAlpha;
}

/*
===============
CL_TouchActive

A match is running with no menu, console or chat prompt up (and not in VR): the controls show then.
In every menu a touch is an ordinary tap (the engine follows the pointer there).
===============
*/
qboolean CL_TouchActive( void ) {
	return clc.state == CA_ACTIVE && !XR_Active() && !CL_TouchSuppressed() &&
		!( Key_GetCatcher() & ( KEYCATCH_CONSOLE | KEYCATCH_UI | KEYCATCH_MESSAGE ) );
}

static finger_t *FindFinger( int id ) {
	int i;

	for ( i = 0; i < TOUCH_MAX; i++ ) {
		if ( fingers[i].owner != OWN_NONE && fingers[i].id == id ) {
			return &fingers[i];
		}
	}
	return NULL;
}

static qboolean OwnerBusy( int owner ) {
	int i;

	for ( i = 0; i < TOUCH_MAX; i++ ) {
		if ( fingers[i].owner == owner ) {
			return qtrue;
		}
	}
	return qfalse;
}

/*
===============
CL_TouchEvent

type 0 = finger down, 1 = moved, 2 = up; x/y in screen pixels.
===============
*/
void CL_TouchEvent( int type, int id, float x, float y ) {
	finger_t *f;
	int i, now;

	if ( panelOpen ) {
		TouchPanelEvent( type, id, x, y );
		return;
	}
	if ( !CL_TouchActive() ) {
		return;
	}
	TouchLayout();
	now = Sys_Milliseconds();

	if ( type == 0 ) {
		float slop = 6.0f * lyDp;

		if ( FindFinger( id ) ) {
			return;
		}
		for ( i = 0; i < TOUCH_MAX && fingers[i].owner != OWN_NONE; i++ ) { }
		if ( i == TOUCH_MAX ) {
			return;
		}
		f = &fingers[i];
		f->id = id;
		f->lx = x;
		f->ly = y;
		f->btn = -1;

		for ( i = 0; i < TB_COUNT; i++ ) {
			float dx = x - btnX[i], dy = y - btnY[i], r = btnR[i] + slop;

			if ( !TouchBtnVisible( i ) ) {
				continue;
			}

			if ( dx * dx + dy * dy <= r * r ) {
				f->owner = OWN_BTN;
				f->btn = i;
				TouchButtonPress( i );
				return;
			}
		}
		if ( x < lyW * 0.45f ) {
			if ( OwnerBusy( OWN_MOVE ) ) {
				return;
			}
			f->owner = OWN_MOVE;
			stickOn = qtrue;
			stickCx = x;
			stickCy = y;
			stickR = lyBase * 0.4f;     // full deflection at 80% of the circle's radius
			TouchStickVec( x, y );
		} else {
			if ( OwnerBusy( OWN_LOOK ) ) {
				return;
			}
			f->owner = OWN_LOOK;
			fire.offAt = 0;
			fire.startT = now;
			fire.sx = x;
			fire.sy = y;
			fire.moved = qfalse;
			// pressed again right after a tap: hold fire until the finger lifts
			fire.holding = ( now - fire.lastTapEnd ) < 350;
			if ( fire.holding ) {
				FireOn();
			}
		}
		return;
	}

	f = FindFinger( id );
	if ( !f ) {
		return;
	}

	if ( type == 1 ) {
		if ( f->owner == OWN_MOVE ) {
			TouchStickVec( x, y );
		} else if ( f->owner == OWN_LOOK ) {
			// look speed is in CSS-like pixels, as in the browser
			CL_TouchLook( ( x - f->lx ) / lyDp, ( y - f->ly ) / lyDp );
			if ( fabsf( x - fire.sx ) > 12.0f * lyDp || fabsf( y - fire.sy ) > 12.0f * lyDp ) {
				fire.moved = qtrue;
			}
		}
		f->lx = x;
		f->ly = y;
		return;
	}

	// finger up
	if ( f->owner == OWN_BTN ) {
		TouchButtonRelease( f->btn );
	} else if ( f->owner == OWN_MOVE ) {
		TouchStickEnd();
	} else if ( f->owner == OWN_LOOK ) {
		if ( fire.holding ) {
			FireOff();
			fire.holding = qfalse;
			fire.lastTapEnd = 0;
		} else if ( !fire.moved && now - fire.startT < 220 ) {
			fire.lastTapEnd = now;
			FireOn();
			fire.offAt = now + 110;
		} else {
			fire.lastTapEnd = 0;
		}
	}
	f->owner = OWN_NONE;
}

/*
===============
Menu button over an open in-game menu

The Menu button opens the in-game menu; while a menu is up the same spot shows "Close", drawn over the menu, and a
tap on it closes the menu again.  (The Menu button itself is under the menu then.)
===============
*/
static qboolean TouchOverlayOn( void ) {
	return clc.state == CA_ACTIVE && !XR_Active() && ( Key_GetCatcher() & KEYCATCH_UI ) &&
		!( Key_GetCatcher() & ( KEYCATCH_CONSOLE | KEYCATCH_MESSAGE ) ) && !Cvar_VariableIntegerValue( "ui_textInput" );
}

qboolean CL_TouchOverlayHit( float x, float y ) {
	float dx, dy, r;

	if ( !TouchOverlayOn() ) {
		return qfalse;
	}
	TouchLayout();
	dx = x - btnX[TB_MENU];
	dy = y - btnY[TB_MENU];
	r = btnR[TB_MENU] + 6.0f * lyDp;
	return dx * dx + dy * dy <= r * r;
}

void CL_TouchOverlayPress( void ) {
	Com_QueueEvent( 0, SE_KEY, K_ESCAPE, qtrue,  0, NULL );
	Com_QueueEvent( 0, SE_KEY, K_ESCAPE, qfalse, 0, NULL );
}

/* ---- drawing (screen pixels) ---- */

static qhandle_t discShader;

static void TouchDisc( float cx, float cy, float r, const vec4_t color ) {
	int n, i;
	float top;

	if ( r < 1.0f ) {
		return;
	}
	// One textured quad per disc (gfx/s4nd/touch_disc, in the mod pk3).  The row-by-row fallback below is hundreds of
	// draw calls per frame, which a browser (every GL call crosses into JavaScript) cannot keep up with.
	if ( discShader ) {
		vec4_t c;

		Vector4Copy( color, c );
		c[3] *= touchAlpha;
		re.SetColor( c );
		re.DrawStretchPic( cx - r, cy - r, 2.0f * r, 2.0f * r, 0, 0, 1, 1, discShader );
		return;
	}
	// rows of about 2 pixels, snapped to whole pixels and exactly adjacent (no gaps, no overlap, so a
	// translucent disc is one even shade)
	n = (int)( r );
	if ( n < 8 ) {
		n = 8;
	}
	if ( n > 120 ) {
		n = 120;
	}
	top = cy - r;
	{
		vec4_t c;

		Vector4Copy( color, c );
		c[3] *= touchAlpha;
		re.SetColor( c );
	}
	for ( i = 0; i < n; i++ ) {
		float y0 = floorf( top + 2.0f * r * i / n + 0.5f );
		float y1 = floorf( top + 2.0f * r * ( i + 1 ) / n + 0.5f );
		float ym = ( y0 + y1 ) * 0.5f - cy;
		float hw = r * r - ym * ym;

		if ( y1 <= y0 || hw <= 0.0f ) {
			continue;
		}
		hw = floorf( sqrtf( hw ) + 0.5f );
		re.DrawStretchPic( floorf( cx + 0.5f ) - hw, y0, 2.0f * hw, y1 - y0, 0, 0, 0, 0, cls.whiteShader );
	}
}

// w = width of one character cell; the engine's font is drawn twice as tall as wide
static void TouchText( float cx, float cy, float w, const char *s ) {
	int len = (int)strlen( s ), i;
	float h = w * 2.0f;
	float x = floorf( cx - len * w * 0.5f + 0.5f ), y = floorf( cy - h * 0.5f + 0.5f );

	for ( i = 0; i < len; i++, x += w ) {
		int ch = (unsigned char)s[i];
		float fr, fc;

		if ( ch == ' ' ) {
			continue;
		}
		fr = ( ch >> 4 ) * 0.0625f;
		fc = ( ch & 15 ) * 0.0625f;
		re.DrawStretchPic( x, y, w, h, fc, fr, fc + 0.0625f, fr + 0.0625f, cls.charSetShader );
	}
}

static void TouchRing( float cx, float cy, float r, const vec4_t ring, const vec4_t fill ) {
	float t = 2.5f * lyDp;
	TouchDisc( cx, cy, r, ring );
	TouchDisc( cx, cy, r - t, fill );
}

/*
===============
CL_TouchDraw

Runs once a frame: does the per-frame upkeep (the tap-to-fire release, letting go when the controls
disappear) and draws the controls while they are active.
===============
*/
void CL_TouchDraw( void ) {
	static const vec4_t ringIdle = { 1, 1, 1, 0.30f }, ringOn = { 1, 1, 1, 0.55f }, ringSprint = { 1, 0.78f, 0.31f, 0.95f };
	static const vec4_t fillIdle = { 0, 0, 0, 0.25f }, fillOn = { 0.38f, 0.5f, 0.75f, 0.7f };
	static const vec4_t knobCol = { 1, 1, 1, 0.55f }, knobIdle = { 1, 1, 1, 0.28f }, textCol = { 1, 1, 1, 0.9f };
	qboolean active = CL_TouchActive();
	vec4_t textColA;
	int i;

	discShader = re.RegisterShaderNoMip( "gfx/s4nd/touch_disc" );
	touchAlpha = TouchClamp( 0.3f, Cvar_VariableValue( "cl_touchAlpha" ), 1.0f );
	Vector4Copy( textCol, textColA );
	textColA[3] *= touchAlpha;
	if ( fire.offAt && Sys_Milliseconds() >= fire.offAt ) {
		fire.offAt = 0;
		FireOff();
	}
	if ( active != wasActive ) {
		wasActive = active;
		if ( !active ) {
			TouchReleaseAll();
		} else {
			TouchTuneAimAssist();
		}
	}
	if ( panelOpen && !active ) {
		// no match behind it (main menu): just the panel, over a dimmed menu
		TouchPanelDraw();
		return;
	}
	if ( !active ) {
		// an in-game menu is up: its own button, drawn over the menu, closes it again
		if ( TouchOverlayOn() ) {
			TouchLayout();
			TouchRing( btnX[TB_MENU], btnY[TB_MENU], btnR[TB_MENU], ringOn, fillOn );
			re.SetColor( textColA );
			TouchText( btnX[TB_MENU], btnY[TB_MENU], btnR[TB_MENU] * 2.0f * 0.8f / 5.0f, "Close" );
			re.SetColor( NULL );
		}
		return;
	}

	TouchLayout();

	// the move stick: faint at its home spot, bright under the thumb
	{
		float bx = stickOn ? stickCx : idleBaseX, by = stickOn ? stickCy : idleBaseY, br = lyBase * 0.5f;

		TouchRing( bx, by, br, sprinting ? ringSprint : ( stickOn ? ringOn : ringIdle ), fillIdle );
		TouchDisc( bx + knobDx, by + knobDy, br * 0.42f, stickOn ? knobCol : knobIdle );
	}

	for ( i = 0; i < TB_COUNT; i++ ) {
		// crouch is a toggle: it stays lit for as long as the player is crouching, not only under the finger
		qboolean on = btnDown[i] || ( i == TB_CROUCH && crouchOn );

		if ( !TouchBtnVisible( i ) ) {
			if ( btnDown[i] ) {
				TouchButtonRelease( i );        // it went away under the finger (weapon switched)
			}
			continue;
		}
		float size = btnR[i] * 2.0f * 0.8f / (float)strlen( tbDefs[i].label );
		float maxSize = 8.0f * lyDp;

		TouchRing( btnX[i], btnY[i], btnR[i], on ? ringOn : ringIdle, on ? fillOn : fillIdle );
		re.SetColor( textColA );
		TouchText( btnX[i], btnY[i], size > maxSize ? maxSize : size, tbDefs[i].label );
	}
	re.SetColor( NULL );
	if ( panelOpen ) {
		TouchPanelDraw();
	}
}

#else   // !__ANDROID__

qboolean CL_TouchActive( void ) { return qfalse; }
qboolean CL_TouchOverlayHit( float x, float y ) { return qfalse; }
void CL_TouchOverlayPress( void ) { }
void CL_TouchEvent( int type, int id, float x, float y ) { }
void CL_TouchDraw( void ) { }
qboolean CL_TouchPanelOpen( void ) { return qfalse; }
void CL_TouchPanelClose( void ) { }
#ifndef __EMSCRIPTEN__
void CL_TouchSettings_f( void ) { Com_Printf( "The touch settings panel is only in the Android and browser clients.\n" ); }
#else
#include <emscripten.h>
// the browser's panel is in the page (wasm/shell.html)
void CL_TouchSettings_f( void ) {
	if ( clc.state == CA_ACTIVE && uivm && ( Key_GetCatcher() & KEYCATCH_UI ) ) {
		VM_Call( uivm, UI_SET_ACTIVE_MENU, UIMENU_NONE );      // the panel and the controls are what is wanted on screen
	}
	EM_ASM( if ( Module.openTouchSettings ) Module.openTouchSettings(); );
}
#endif

#endif
