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

// Button groups: the right thumb's, the left thumb's, the top menu row.  The player can move each one and size it on its own
// (the layout editor below); the setting is the cvar cl_touchLayout: "dx dy size" for each group in that order, dx/dy as a
// share of the screen's width/height from where the group sits by default, size a multiplier on top of cl_touchScale.
// Three groups come with the template; the player's own (GR_CUSTOM...) are made by dropping a button in empty space, and go away
// when their last button leaves.  GR_FREE is only the state of a button in the air (or when every custom slot is taken).
enum { GR_RIGHT, GR_LEFT, GR_TOP, GR_CUSTOM, GR_COUNT = GR_CUSTOM + 3, GR_FREE = GR_COUNT };
static float grAnx[GR_COUNT], grAny[GR_COUNT];                      // a custom group scales about this point (screen shares); the built-in ones about their corner
static float grDx[GR_COUNT], grDy[GR_COUNT], grS[GR_COUNT];         // as laid out this frame (offsets after the on-screen clamp)
static float grBox[GR_COUNT][4];                                    // each group's bounds on screen: x0 y0 x1 y1
static qboolean grHas[GR_COUNT];                                    // the group has a member (an empty group has no outline)
static float grK[GR_COUNT], grAx[GR_COUNT], grAy[GR_COUNT], grOxPx[GR_COUNT], grOyPx[GR_COUNT];   // this frame's transform of each group

// Per button (cl_touchButtons): the group it is in (GR_FREE: none), where it sits and how big it is.  Only buttons that differ from the
// template are stored, as "id:group,x,y,size" (x and y in thousandths of the screen's width/height, size in tenths):
//   in a group: x,y are an offset from the button's default spot, in the group's own (unscaled) space, so the group still scales it;
//   free:       x,y are the screen position of its centre; it is sized by cl_touchScale only.
static int   btnG[TB_COUNT];                                        // current group
static float btnOx[TB_COUNT], btnOy[TB_COUNT], btnS[TB_COUNT];     // offset or position (shares of the screen), own size multiplier
static float btnDefX[TB_COUNT], btnDefY[TB_COUNT], btnDefR[TB_COUNT];   // the template's spot and radius (before any scaling)

#define GR_DEFAULT "0 0 1 0 0 1 0 0 1"
static float TouchClamp( float lo, float v, float hi );
#define TouchClampF TouchClamp

static int TouchGroupOf( int i ) {
	switch ( i ) {
	case TB_JUMP: case TB_CROUCH: case TB_RELOAD: case TB_NEXT: case TB_PREV: case TB_DROP:
		return GR_RIGHT;
	case TB_LEANL: case TB_LEANR: case TB_USE: case TB_SCOPE: case TB_BINOC:
		return GR_LEFT;
	default:
		return GR_TOP;
	}
}

// every button is the same size to begin with; Jump just starts at a larger multiplier (so it is an ordinary button the player can size)
static float TouchDefSize( int i ) {
	return i == TB_JUMP ? 1.4f : 1.0f;
}

static void TouchButtonsLoad( void ) {
	char buf[256], *tok, *save = NULL;
	int i;

	for ( i = 0; i < TB_COUNT; i++ ) {
		btnG[i] = TouchGroupOf( i );
		btnOx[i] = btnOy[i] = 0.0f;
		btnS[i] = TouchDefSize( i );
	}
	Q_strncpyz( buf, Cvar_VariableString( "cl_touchButtons" ), sizeof( buf ) );
	for ( tok = strtok_r( buf, " ", &save ); tok; tok = strtok_r( NULL, " ", &save ) ) {
		int id, g, x, y, sz;

		if ( sscanf( tok, "%d:%d,%d,%d,%d", &id, &g, &x, &y, &sz ) != 5 || id < 0 || id >= TB_COUNT || g < 0 || g > GR_FREE ) {
			continue;
		}
		btnG[id] = g;
		btnOx[id] = TouchClampF( -1.5f, x / 1000.0f, 1.5f );
		btnOy[id] = TouchClampF( -1.5f, y / 1000.0f, 1.5f );
		btnS[id] = TouchClampF( 0.5f, sz / 10.0f, 2.0f );
	}
	// Scope and Binoc share one spot and are never shown together: Binoc follows Scope
	btnG[TB_BINOC] = btnG[TB_SCOPE];
	btnOx[TB_BINOC] = btnOx[TB_SCOPE];
	btnOy[TB_BINOC] = btnOy[TB_SCOPE];
	btnS[TB_BINOC] = btnS[TB_SCOPE];
}

static void TouchButtonsStore( void ) {
	char out[256] = "";
	int i;

	for ( i = 0; i < TB_COUNT; i++ ) {
		int x = (int)floorf( btnOx[i] * 1000.0f + 0.5f ), y = (int)floorf( btnOy[i] * 1000.0f + 0.5f ), sz = (int)floorf( btnS[i] * 10.0f + 0.5f );
		const char *t;

		if ( i == TB_BINOC ) {
			continue;                   // follows Scope
		}
		if ( btnG[i] == TouchGroupOf( i ) && x == 0 && y == 0 && sz == (int)floorf( TouchDefSize( i ) * 10.0f + 0.5f ) ) {
			continue;                   // as in the template
		}
		t = va( "%d:%d,%d,%d,%d ", i, btnG[i], x, y, sz );
		if ( strlen( out ) + strlen( t ) < sizeof( out ) ) {
			Q_strcat( out, sizeof( out ), t );
		}
	}
	Cvar_Set( "cl_touchButtons", out );
}

// cl_touchGroups: the player's own groups, "g:ax,ay,dx,dy,size" each (thousandths of the screen; size in tenths)
static void TouchGroupsLoad( void ) {
	char buf[256], *tok, *save = NULL;
	int i;

	for ( i = GR_CUSTOM; i < GR_COUNT; i++ ) {
		grDx[i] = grDy[i] = 0.0f;
		grS[i] = 1.0f;
		grAnx[i] = grAny[i] = 0.5f;
	}
	Q_strncpyz( buf, Cvar_VariableString( "cl_touchGroups" ), sizeof( buf ) );
	for ( tok = strtok_r( buf, " ", &save ); tok; tok = strtok_r( NULL, " ", &save ) ) {
		int g, ax, ay, dx, dy, sz;

		if ( sscanf( tok, "%d:%d,%d,%d,%d,%d", &g, &ax, &ay, &dx, &dy, &sz ) != 6 || g < GR_CUSTOM || g >= GR_COUNT ) {
			continue;
		}
		grAnx[g] = TouchClampF( 0.0f, ax / 1000.0f, 1.0f );
		grAny[g] = TouchClampF( 0.0f, ay / 1000.0f, 1.0f );
		grDx[g] = TouchClampF( -1.0f, dx / 1000.0f, 1.0f );
		grDy[g] = TouchClampF( -1.0f, dy / 1000.0f, 1.0f );
		grS[g] = TouchClampF( 0.6f, sz / 10.0f, 1.4f );
	}
}

static void TouchGroupsStore( void ) {
	char out[256] = "";
	int g, i;

	for ( g = GR_CUSTOM; g < GR_COUNT; g++ ) {
		const char *t;
		qboolean used = qfalse;

		for ( i = 0; i < TB_COUNT; i++ ) {
			if ( btnG[i] == g ) {
				used = qtrue;
			}
		}
		if ( !used ) {
			continue;
		}
		t = va( "%d:%d,%d,%d,%d,%d ", g, (int)floorf( grAnx[g] * 1000.0f + 0.5f ), (int)floorf( grAny[g] * 1000.0f + 0.5f ),
			(int)floorf( grDx[g] * 1000.0f + 0.5f ), (int)floorf( grDy[g] * 1000.0f + 0.5f ), (int)floorf( grS[g] * 10.0f + 0.5f ) );
		if ( strlen( out ) + strlen( t ) < sizeof( out ) ) {
			Q_strcat( out, sizeof( out ), t );
		}
	}
	Cvar_Set( "cl_touchGroups", out );
}

static void TouchLayoutLoad( void ) {
	float v[9];
	int i, n = sscanf( Cvar_VariableString( "cl_touchLayout" ), "%f %f %f %f %f %f %f %f %f",
		&v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8] );

	for ( i = 0; i < GR_CUSTOM; i++ ) {
		grDx[i] = n == 9 ? TouchClampF( -1.0f, v[i * 3], 1.0f ) : 0.0f;
		grDy[i] = n == 9 ? TouchClampF( -1.0f, v[i * 3 + 1], 1.0f ) : 0.0f;
		grS[i]  = n == 9 ? TouchClampF( 0.6f, v[i * 3 + 2], 1.4f ) : 1.0f;
	}
	TouchGroupsLoad();
}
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
static float TouchClamp( float lo, float v, float hi ) {
	return v < lo ? lo : ( v > hi ? hi : v );
}

static qboolean editOpen;               // the layout editor is up (below)

static qboolean TouchBtnVisible( int i ) {
	const playerState_t *ps;

	// in the layout editor the class buttons are shown (Scope and Binoc share one spot: one combined button stands for both)
	if ( editOpen && ( i == TB_SCOPE || i == TB_BINOC ) ) {
		return i == TB_SCOPE;
	}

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
	// cl_touchScale (touch settings panel) resizes the buttons and the stick, and the groups of buttons move toward their
	// screen corner as they shrink (see the end of this function), so smaller controls sit closer together
	scale = TouchClamp( 0.5f, Cvar_VariableValue( "cl_touchScale" ), 1.25f );
	lyBtn  = TouchClamp( 52.0f, 15.0f * vcss, 72.0f ) * lyDp;      // the unscaled layout is laid out first
	lyBase = TouchClamp( 110.0f, 30.0f * vcss, 170.0f ) * lyDp;
	b  = lyBtn;
	sm = lyBtn * 0.8f;

#define PLACE( i, cx, cy, size ) do { btnX[i] = (cx); btnY[i] = (cy); btnR[i] = (size) * 0.5f; } while ( 0 )
	PLACE( TB_JUMP,   lyW - 28 * v - b * 0.7f, lyH - 28 * v - b * 0.7f, b );       // (drawn at 1.4 times this: its default size)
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

	// The player's own placement of single buttons (cl_touchButtons) on top of the template: a button in a group is moved and sized
	// in the group's own space (so the group still scales it); a free button is put at its screen position.
	TouchButtonsLoad();
	{
		int i;

		for ( i = 0; i < TB_COUNT; i++ ) {
			btnDefX[i] = btnX[i];
			btnDefY[i] = btnY[i];
			btnDefR[i] = btnR[i];
			if ( btnG[i] >= GR_CUSTOM ) {              // (in a custom group or free: where it is, not an offset)
				btnX[i] = btnOx[i] * lyW;
				btnY[i] = btnOy[i] * lyH;
			} else {
				btnX[i] += btnOx[i] * lyW;
				btnY[i] += btnOy[i] * lyH;
			}
			btnR[i] *= btnS[i];
		}
	}

	// Groups: each cluster of buttons shrinks about its own screen corner (thumbs rest in the corners), so with a smaller size
	// the buttons are smaller AND closer together.  The player's own offset and size for the group (cl_touchLayout) come on
	// top; the group as a whole is kept on screen.  A free button belongs to no group: only the overall size applies.
	{
		int g, i;

		TouchLayoutLoad();
		for ( g = 0; g < GR_COUNT; g++ ) {
			float ax = ( g == GR_RIGHT ) ? lyW : 0.0f, ay = ( g == GR_TOP ) ? 0.0f : lyH;

			if ( g >= GR_CUSTOM ) {
				ax = grAnx[g] * lyW;
				ay = grAny[g] * lyH;
			}
			float k = scale * grS[g], x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, ox, oy, sx = 0.0f, sy = 0.0f, sr = 0.0f;

			for ( i = 0; i < TB_COUNT; i++ ) {
				if ( btnG[i] != g ) {
					continue;
				}
				btnX[i] = ax + ( btnX[i] - ax ) * k;
				btnY[i] = ay + ( btnY[i] - ay ) * k;
				btnR[i] *= k;
				if ( btnX[i] - btnR[i] < x0 ) x0 = btnX[i] - btnR[i];
				if ( btnY[i] - btnR[i] < y0 ) y0 = btnY[i] - btnR[i];
				if ( btnX[i] + btnR[i] > x1 ) x1 = btnX[i] + btnR[i];
				if ( btnY[i] + btnR[i] > y1 ) y1 = btnY[i] + btnR[i];
			}
			if ( g == GR_LEFT ) {
				// the move stick's resting circle is part of the left thumb's group: it shrinks and moves with it
				sr = lyBase * 0.5f * k;
				sx = ax + ( idleBaseX - ax ) * k;
				sy = ay + ( idleBaseY - ay ) * k;
				if ( sx - sr < x0 ) x0 = sx - sr;
				if ( sy - sr < y0 ) y0 = sy - sr;
				if ( sx + sr > x1 ) x1 = sx + sr;
				if ( sy + sr > y1 ) y1 = sy + sr;
			}
			grHas[g] = x1 >= x0;
			grK[g] = k; grAx[g] = ax; grAy[g] = ay;
			if ( !grHas[g] ) {
				ox = oy = 0.0f;                 // an empty group: nothing to place
				x0 = y0 = x1 = y1 = 0.0f;
			} else {
				ox = TouchClamp( -x0, grDx[g] * lyW, lyW - x1 );
				oy = TouchClamp( -y0, grDy[g] * lyH, lyH - y1 );
			}
			for ( i = 0; i < TB_COUNT; i++ ) {
				if ( btnG[i] == g ) {
					btnX[i] += ox;
					btnY[i] += oy;
				}
			}
			if ( g == GR_LEFT ) {
				idleBaseX = sx + ox;
				idleBaseY = sy + oy;
				lyBase *= k;
			}
			grDx[g] = ox / lyW;                 // what the clamp left: the editor moves from here
			grDy[g] = oy / lyH;
			grOxPx[g] = ox; grOyPx[g] = oy;
			grBox[g][0] = x0 + ox; grBox[g][1] = y0 + oy; grBox[g][2] = x1 + ox; grBox[g][3] = y1 + oy;
		}
		for ( i = 0; i < TB_COUNT; i++ ) {
			if ( btnG[i] == GR_FREE ) {
				btnR[i] *= scale;
				btnX[i] = TouchClamp( btnR[i], btnX[i], lyW - btnR[i] );
				btnY[i] = TouchClamp( btnR[i], btnY[i], lyH - btnR[i] );
			}
		}
		lyBtn  *= scale;
	}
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
	{ "Button size",      "cl_touchScale",    0.5f,  1.25f, 1.0f, 0.05f, qtrue  },
	{ "Button opacity",   "cl_touchAlpha",    0.3f,  1.0f, 1.0f, 0.05f, qtrue  },
};

static qboolean panelOpen;
static int panelFinger = -1, panelDrag = -1;
static float pnX, pnY, pnW, pnH;                                    // the panel
static float pnTrX0, pnTrX1, pnRowY[PS_COUNT], pnRowH, pnBtn;       // slider tracks, row geometry, -/+ button size
static float pnResetX, pnEditX, pnDoneX, pnBtnY, pnBtnW, pnBtnH;    // the three buttons at the bottom
static void TouchEditOpen( void );

qboolean CL_TouchPanelOpen( void ) {
	return panelOpen || editOpen;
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
	pnBtnW = ( pnW - 14.0f * d * 4.0f ) / 3.0f;
	pnBtnH = 38.0f * d;
	pnBtnY = pnY + pnH - 10.0f * d - pnBtnH;
	pnResetX = pnX + 14.0f * d;
	pnEditX = pnResetX + pnBtnW + 14.0f * d;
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
	if ( !panelOpen && !editOpen ) {
		return;
	}
	panelOpen = qfalse;
	editOpen = qfalse;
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
	if ( panelOpen || editOpen ) {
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
			Cvar_Set( "cl_touchLayout", GR_DEFAULT );
			Cvar_Set( "cl_touchButtons", "" );
			Cvar_Set( "cl_touchGroups", "" );
		} else if ( InRect( x, y, pnEditX, pnBtnY, pnBtnW, pnBtnH ) ) {
			TouchEditOpen();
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
		track = { 1, 1, 1, 0.25f }, fill = { 1, 0.78f, 0.31f, 0.9f }, btn = { 0.38f, 0.5f, 0.75f, 0.75f };
	float d = lyDp, cw = 7.0f * d, savedAlpha = touchAlpha;
	int i;

	TouchLayout();
	TouchPanelLayout();
	touchAlpha = 1.0f;                                    // the panel itself ignores the opacity setting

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
	TouchRect( pnEditX, pnBtnY, pnBtnW, pnBtnH, btn );
	TouchRect( pnDoneX, pnBtnY, pnBtnW, pnBtnH, btn );
	re.SetColor( white );
	TouchText( pnResetX + pnBtnW * 0.5f, pnBtnY + pnBtnH * 0.5f, cw * 1.05f, "Reset" );
	TouchText( pnEditX + pnBtnW * 0.5f, pnBtnY + pnBtnH * 0.5f, cw * 0.95f, "Edit layout" );
	TouchText( pnDoneX + pnBtnW * 0.5f, pnBtnY + pnBtnH * 0.5f, cw * 1.05f, "Done" );
	re.SetColor( NULL );
	touchAlpha = savedAlpha;
}


/* ---- the layout editor ----
Opened by the panel's Edit layout button.  The three button groups get an outline: drag one to move it, tap it and use - / + in
the bar at the top to size it.  Reset puts every group back, Done returns to the panel.  The result is cl_touchLayout.
*/
static int editSel = -1, editBtn = -1, editFinger = -1;       // the selected group / button (one of them, or neither), the dragging finger
static int editSnapFinger = -1;                               // a second finger down while a button is dragged: no snapping until it lifts
static float snapGuide[2];                                    // the lines the dragged button snapped to (x, y; < 0: none)
static float snapSeg[4][4];                                   // equal-gap markers: x0 y0 x1 y1
static int snapSegs;
static int editDragBtn = -1;                                  // a button is being dragged
static float editLx, editLy;
static float frzBox[GR_COUNT][4];                             // while a button is dragged: the groups' outlines without it
static qboolean frzHas[GR_COUNT];
static float edX, edY, edW, edH, edMinusX, edPlusX, edResetX, edDoneX, edBtn, edBtnW;

static void TouchEditLayout( void ) {
	float d = lyDp;

	edBtn = 38.0f * d;
	edBtnW = 64.0f * d;
	edW = 340.0f * d;
	edH = 46.0f * d;
	edX = floorf( ( lyW - edW ) * 0.5f );
	edY = 8.0f * d;
	edMinusX = edX + 8.0f * d;
	edDoneX = edX + edW - 8.0f * d - edBtnW;
	edResetX = edDoneX - 8.0f * d - edBtnW;
	edPlusX = edResetX - 8.0f * d - edBtn;
}

static void TouchLayoutStore( void ) {
	Cvar_Set( "cl_touchLayout", va( "%g %g %g %g %g %g %g %g %g", grDx[0], grDy[0], grS[0], grDx[1], grDy[1], grS[1], grDx[2], grDy[2], grS[2] ) );
	TouchGroupsStore();
}

static void TouchEditOpen( void ) {
	panelOpen = qfalse;
	editOpen = qtrue;
	editSel = editBtn = editFinger = editDragBtn = -1;
	panelFinger = panelDrag = -1;
}

// the outlines of the groups as they would be without button `skip` (what a dropped button is tested against)
static void TouchFreezeBoxes( int skip ) {
	int g, i;

	for ( g = 0; g < GR_COUNT; g++ ) {
		float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;

		for ( i = 0; i < TB_COUNT; i++ ) {
			if ( btnG[i] != g || i == skip || i == TB_BINOC ) {
				continue;
			}
			if ( btnX[i] - btnR[i] < x0 ) x0 = btnX[i] - btnR[i];
			if ( btnY[i] - btnR[i] < y0 ) y0 = btnY[i] - btnR[i];
			if ( btnX[i] + btnR[i] > x1 ) x1 = btnX[i] + btnR[i];
			if ( btnY[i] + btnR[i] > y1 ) y1 = btnY[i] + btnR[i];
		}
		if ( g == GR_LEFT ) {                              // the stick's resting circle is always in the left group
			float sr = lyBase * 0.5f;

			if ( idleBaseX - sr < x0 ) x0 = idleBaseX - sr;
			if ( idleBaseY - sr < y0 ) y0 = idleBaseY - sr;
			if ( idleBaseX + sr > x1 ) x1 = idleBaseX + sr;
			if ( idleBaseY + sr > y1 ) y1 = idleBaseY + sr;
		}
		frzHas[g] = x1 >= x0;
		frzBox[g][0] = x0; frzBox[g][1] = y0; frzBox[g][2] = x1; frzBox[g][3] = y1;
	}
}

// the group whose (frozen) outline holds this point, the smallest one if several do; -1 for none
static int TouchFrozenGroupAt( float x, float y ) {
	int g, best = -1;
	float bestArea = 1e18f, pad = 28.0f * lyDp;      // (a thumb's width past the outline still counts: joining stretches it)

	for ( g = 0; g < GR_COUNT; g++ ) {
		float area;

		if ( !frzHas[g] || !InRect( x, y, frzBox[g][0] - pad, frzBox[g][1] - pad, frzBox[g][2] - frzBox[g][0] + 2 * pad, frzBox[g][3] - frzBox[g][1] + 2 * pad ) ) {
			continue;
		}
		area = ( frzBox[g][2] - frzBox[g][0] ) * ( frzBox[g][3] - frzBox[g][1] );
		if ( area < bestArea ) {
			bestArea = area;
			best = g;
		}
	}
	return best;
}

/*
Snapping of a dragged button (centre px, py): to the centre line of any other button (and of the stick's resting circle and the screen),
or to the spot that makes its gap to a neighbour the same as the gap between two other buttons in a row or column.  Within a thumb's
width; the lines and gap markers it locked to are left in snapGuide / snapSeg for the editor to draw.
*/
static void TouchSnap( int self, float rs, float *px, float *py ) {
	float ox[TB_COUNT + 1], oy[TB_COUNT + 1], orad[TB_COUNT + 1], T = 9.0f * lyDp, c[2], *P[2], best, snap, other;
	int n = 0, i, a, b, k, ax, sgn, spk[2], spa[2], spb[2], og[TB_COUNT + 1];
	qboolean got, spacing, aligned, sp[2];

	snapGuide[0] = snapGuide[1] = -1.0f;
	snapSegs = 0;
	for ( i = 0; i < TB_COUNT; i++ ) {
		if ( i == self || i == TB_BINOC || !TouchBtnVisible( i ) ) {
			continue;
		}
		ox[n] = btnX[i]; oy[n] = btnY[i]; orad[n] = btnR[i]; og[n] = btnG[i];
		n++;
	}
	ox[n] = idleBaseX; oy[n] = idleBaseY; orad[n] = lyBase * 0.5f; og[n] = GR_LEFT;
	n++;
	c[0] = *px; c[1] = *py;
	P[0] = ox; P[1] = oy;
	for ( ax = 0; ax < 2; ax++ ) {
		best = T;
		snap = c[ax];
		got = spacing = qfalse;
		spk[ax] = spa[ax] = spb[ax] = 0;
		other = c[1 - ax];
		for ( k = 0; k < n; k++ ) {
			float d = fabsf( c[ax] - P[ax][k] );

			if ( d < best ) {
				best = d; snap = P[ax][k]; got = qtrue; spacing = qfalse;
			}
		}
		{
			float mid = ( ax == 0 ? lyW : lyH ) * 0.5f, d = fabsf( c[ax] - mid );

			if ( d < best ) {
				best = d; snap = mid; got = qtrue; spacing = qfalse;
			}
		}
		aligned = got;
		for ( k = 0; k < n && !aligned; k++ ) {               // (a line-up wins; gaps only count when there is none)
			if ( fabsf( other - P[1 - ax][k] ) > orad[k] * 1.6f ) {
				continue;                                     // not in this row / column
			}
			for ( a = 0; a < n; a++ ) {
				for ( b = a + 1; b < n; b++ ) {
					float gap = fabsf( P[ax][a] - P[ax][b] );

					if ( og[a] != og[k] || og[b] != og[k] || fabsf( other - P[1 - ax][a] ) > orad[a] * 1.6f || fabsf( other - P[1 - ax][b] ) > orad[b] * 1.6f || gap < 4.0f * lyDp ) {
						continue;                             // the pair is not in this row / column too, or sits on top of each other
					}
					for ( sgn = -1; sgn <= 1; sgn += 2 ) {
						float cand = P[ax][k] + sgn * gap, d = fabsf( c[ax] - cand );

						if ( d < best ) {
							best = d; snap = cand; got = qtrue; spacing = qtrue; spk[ax] = k; spa[ax] = a; spb[ax] = b;
						}
					}
				}
			}
		}
		sp[ax] = got && spacing;
		if ( got ) {
			c[ax] = snap;
			if ( !spacing ) {
				snapGuide[ax] = snap;
			}
		}
	}
	for ( ax = 0; ax < 2; ax++ ) {
		if ( sp[ax] && snapSegs + 2 <= 4 ) {                      // the two gaps, centre to centre: the one being made and the one it copies
			float *s0 = snapSeg[snapSegs], *s1 = snapSeg[snapSegs + 1];

			snapSegs += 2;
			if ( ax == 0 ) {
				s0[0] = ox[spk[0]]; s0[1] = c[1]; s0[2] = c[0]; s0[3] = c[1];
				s1[0] = ox[spa[0]]; s1[1] = oy[spa[0]]; s1[2] = ox[spb[0]]; s1[3] = oy[spa[0]];
			} else {
				s0[0] = c[0]; s0[1] = oy[spk[1]]; s0[2] = c[0]; s0[3] = c[1];
				s1[0] = ox[spa[1]]; s1[1] = oy[spa[1]]; s1[2] = ox[spa[1]]; s1[3] = oy[spb[1]];
			}
		}
	}
	*px = c[0];
	*py = c[1];
}

// Buttons must not sit on each other: slide a dropped button (radius rs, centre px, py) out from under any it overlaps, to the nearest free spot
static void TouchClearOverlap( int self, float rs, float *px, float *py ) {
	int iter, i;

	for ( iter = 0; iter < 24; iter++ ) {
		qboolean moved = qfalse;

		for ( i = 0; i < TB_COUNT; i++ ) {
			float dx, dy, d, need;

			if ( i == self || i == TB_BINOC || !TouchBtnVisible( i ) ) {
				continue;
			}
			dx = *px - btnX[i];
			dy = *py - btnY[i];
			d = sqrtf( dx * dx + dy * dy );
			need = rs + btnR[i] + 4.0f * lyDp;
			if ( d >= need ) {
				continue;
			}
			if ( d < 1.0f ) {
				dx = 1.0f; dy = 0.0f; d = 1.0f;
			}
			*px = btnX[i] + dx / d * need;
			*py = btnY[i] + dy / d * need;
			moved = qtrue;
		}
		*px = TouchClamp( rs, *px, lyW - rs );
		*py = TouchClamp( rs, *py, lyH - rs );
		if ( !moved ) {
			break;
		}
	}
}

// A button that grew pushes the ones it now overlaps away (each moves in its own group's space), and they push on in turn
static void TouchPushNeighbours( int sel ) {
	int iter, j;

	for ( iter = 0; iter < 8; iter++ ) {
		qboolean moved = qfalse;

		TouchLayout();
		for ( j = 0; j < TB_COUNT; j++ ) {
			float dx, dy, d, need, k;

			if ( j == sel || j == TB_BINOC || !TouchBtnVisible( j ) ) {
				continue;
			}
			dx = btnX[j] - btnX[sel];
			dy = btnY[j] - btnY[sel];
			d = sqrtf( dx * dx + dy * dy );
			need = btnR[sel] + btnR[j] + 4.0f * lyDp;
			if ( d >= need ) {
				continue;
			}
			if ( d < 1.0f ) {
				dx = 1.0f; dy = 0.0f; d = 1.0f;
			}
			k = ( btnG[j] == GR_FREE || grK[btnG[j]] < 0.01f ) ? 1.0f : grK[btnG[j]];
			btnOx[j] += dx / d * ( need - d ) / k / lyW;
			btnOy[j] += dy / d * ( need - d ) / k / lyH;
			moved = qtrue;
		}
		if ( !moved ) {
			break;
		}
		TouchButtonsStore();
	}
}

static void TouchEditEvent( int type, int id, float x, float y ) {
	int g, i;
	float pad;

	TouchLayout();
	TouchEditLayout();
	pad = 8.0f * lyDp;

	if ( type == 0 ) {
		if ( editFinger >= 0 ) {
			if ( editDragBtn >= 0 && id != editFinger && editSnapFinger < 0 ) {
				editSnapFinger = id;                                   // a second finger: no snapping while it is down
			}
			return;
		}
		if ( InRect( x, y, edX, edY, edW, edH ) ) {                    // the bar
			float by = edY + ( edH - edBtn ) * 0.5f;
			qboolean any = editBtn >= 0 || editSel >= 0;
			float step = 0.0f;

			if ( any && InRect( x, y, edMinusX, by, edBtn, edBtn ) ) {
				step = -0.1f;
			} else if ( any && InRect( x, y, edPlusX, by, edBtn, edBtn ) ) {
				step = 0.1f;
			} else if ( InRect( x, y, edResetX, by, edBtnW, edBtn ) ) {
				Cvar_Set( "cl_touchLayout", GR_DEFAULT );
				Cvar_Set( "cl_touchButtons", "" );
				Cvar_Set( "cl_touchGroups", "" );
				editSel = editBtn = -1;
			} else if ( InRect( x, y, edDoneX, by, edBtnW, edBtn ) ) {
				editOpen = qfalse;
				panelOpen = qtrue;
				editSel = editBtn = editFinger = editDragBtn = -1;
			}
			if ( step != 0.0f ) {
				if ( editBtn >= 0 ) {
					btnS[editBtn] = TouchClamp( 0.5f, floorf( ( btnS[editBtn] + step ) * 10.0f + 0.5f ) / 10.0f, 2.0f );
					TouchButtonsStore();
					if ( step > 0.0f ) {
						TouchPushNeighbours( editBtn );
					}
				} else {
					grS[editSel] = TouchClamp( 0.6f, floorf( ( grS[editSel] + step ) * 10.0f + 0.5f ) / 10.0f, 1.4f );
					TouchLayoutStore();
				}
			}
			return;
		}
		// a button first (the nearest centre among those under the finger), then a group's outline
		{
			int hit = -1;
			float bestD = 1e18f;

			for ( i = 0; i < TB_COUNT; i++ ) {
				float dx = x - btnX[i], dy = y - btnY[i], r = btnR[i] + 4.0f * lyDp, dd = dx * dx + dy * dy;

				if ( !TouchBtnVisible( i ) || dd > r * r || dd >= bestD ) {
					continue;
				}
				bestD = dd;
				hit = i;
			}
			if ( hit >= 0 ) {
				editBtn = hit;
				editSel = -1;
				editDragBtn = hit;
				editFinger = id;
				editLx = btnX[hit] - x;                         // where the finger holds it
				editLy = btnY[hit] - y;
				TouchFreezeBoxes( -1 );                         // the outlines stay as they were when it was picked up (it still counts as in its group)
				return;
			}
		}
		// a group: the selected one wins when outlines overlap, then the smallest
		g = -1;
		if ( editSel >= 0 && grHas[editSel] && InRect( x, y, grBox[editSel][0] - pad, grBox[editSel][1] - pad,
				grBox[editSel][2] - grBox[editSel][0] + 2 * pad, grBox[editSel][3] - grBox[editSel][1] + 2 * pad ) ) {
			g = editSel;
		} else {
			float best = 1e18f;

			for ( i = 0; i < GR_COUNT; i++ ) {
				float area = ( grBox[i][2] - grBox[i][0] ) * ( grBox[i][3] - grBox[i][1] );

				if ( grHas[i] && InRect( x, y, grBox[i][0] - pad, grBox[i][1] - pad, grBox[i][2] - grBox[i][0] + 2 * pad, grBox[i][3] - grBox[i][1] + 2 * pad ) && area < best ) {
					best = area;
					g = i;
				}
			}
		}
		editSel = g;
		editBtn = -1;
		editDragBtn = -1;
		if ( g >= 0 ) {
			editFinger = id;
			editLx = x;
			editLy = y;
		}
		return;
	}
	if ( id != editFinger ) {
		if ( type == 2 && id == editSnapFinger ) {
			editSnapFinger = -1;
		}
		return;
	}
	if ( type == 1 && editDragBtn >= 0 ) {
		// the button follows the finger, as a free button; where it lands decides its group (on release)
		btnG[editDragBtn] = GR_FREE;
		{
			float px = x + editLx, py = y + editLy;

			if ( editSnapFinger < 0 ) {
				TouchSnap( editDragBtn, btnR[editDragBtn], &px, &py );
			} else {
				snapGuide[0] = snapGuide[1] = -1.0f;
				snapSegs = 0;
			}
			btnOx[editDragBtn] = px / lyW;
			btnOy[editDragBtn] = py / lyH;
		}
		TouchButtonsStore();
		return;
	}
	if ( type == 1 && editSel >= 0 ) {
		// grDx/grDy hold where the group sits now (after the on-screen clamp): move on from there
		grDx[editSel] += ( x - editLx ) / lyW;
		grDy[editSel] += ( y - editLy ) / lyH;
		editLx = x;
		editLy = y;
		TouchLayoutStore();
	}
	if ( type == 2 ) {
		if ( editDragBtn >= 0 ) {
			int tg = TouchFrozenGroupAt( btnX[editDragBtn], btnY[editDragBtn] );

			if ( btnG[editDragBtn] == GR_FREE ) {
				float px = btnX[editDragBtn], py = btnY[editDragBtn];

				TouchClearOverlap( editDragBtn, btnR[editDragBtn] * ( tg >= 0 ? grS[tg] : 1.0f ), &px, &py );
				btnX[editDragBtn] = px;
				btnY[editDragBtn] = py;
			}
			if ( tg >= 0 && btnG[editDragBtn] == GR_FREE ) {
				// join that group, where it is now: in the group's own (unscaled) space, as an offset from the button's default spot
				// (a built-in group) or as a position (a custom one)
				float k = grK[tg] > 0.01f ? grK[tg] : 1.0f;
				float ux = ( btnX[editDragBtn] - grOxPx[tg] - grAx[tg] ) / k + grAx[tg];
				float uy = ( btnY[editDragBtn] - grOyPx[tg] - grAy[tg] ) / k + grAy[tg];

				btnG[editDragBtn] = tg;
				if ( tg >= GR_CUSTOM ) {
					btnOx[editDragBtn] = ux / lyW;
					btnOy[editDragBtn] = uy / lyH;
				} else {
					btnOx[editDragBtn] = ( ux - btnDefX[editDragBtn] ) / lyW;
					btnOy[editDragBtn] = ( uy - btnDefY[editDragBtn] ) / lyH;
				}
			} else if ( btnG[editDragBtn] == GR_FREE ) {
				// dropped in empty space: it starts a group of its own, if a slot is free (else it just stays where it is)
				int ng;

				btnOx[editDragBtn] = btnX[editDragBtn] / lyW;
				btnOy[editDragBtn] = btnY[editDragBtn] / lyH;
				for ( ng = GR_CUSTOM; ng < GR_COUNT; ng++ ) {          // the first custom slot nobody else is in
					int m;

					for ( m = 0; m < TB_COUNT && btnG[m] != ng; m++ ) {
					}
					if ( m == TB_COUNT ) {
						break;
					}
				}
				if ( ng < GR_COUNT ) {
					btnG[editDragBtn] = ng;
					grAnx[ng] = btnOx[editDragBtn];
					grAny[ng] = btnOy[editDragBtn];
					grDx[ng] = grDy[ng] = 0.0f;
					grS[ng] = 1.0f;
				}
			}
			TouchButtonsStore();
			TouchGroupsStore();
		}
		editFinger = -1;
		editDragBtn = -1;
		editSnapFinger = -1;
		snapGuide[0] = snapGuide[1] = -1.0f;
		snapSegs = 0;
	}
}

static void TouchOutline( float x0, float y0, float x1, float y1, float t, const vec4_t color ) {
	TouchRect( x0, y0, x1 - x0, t, color );
	TouchRect( x0, y1 - t, x1 - x0, t, color );
	TouchRect( x0, y0, t, y1 - y0, color );
	TouchRect( x1 - t, y0, t, y1 - y0, color );
}

static void TouchEditDraw( void ) {
	static const vec4_t bg = { 0, 0, 0, 0.90f }, edge = { 1, 1, 1, 0.35f }, white = { 1, 1, 1, 0.95f }, dim = { 1, 1, 1, 0.55f },
		btn = { 0.38f, 0.5f, 0.75f, 0.75f }, grey = { 0.38f, 0.5f, 0.75f, 0.3f }, gold = { 1, 0.78f, 0.31f, 0.95f }, faint = { 1, 1, 1, 0.45f },
		veil = { 0, 0, 0, 0.55f };
	float d = lyDp, cw = 7.0f * d, savedAlpha = touchAlpha, by, a = 7.0f * d, t = 2.0f * d;
	int g;
	qboolean any;

	TouchLayout();
	TouchEditLayout();
	touchAlpha = 1.0f;
	any = editSel >= 0 || editBtn >= 0;

	if ( editDragBtn >= 0 ) {
		// a button is in the air: the groups' outlines without it, the one it would land in lit
		int tg = TouchFrozenGroupAt( btnX[editDragBtn], btnY[editDragBtn] );

		for ( g = 0; g < GR_COUNT; g++ ) {
			float pad = 6.0f * d;

			if ( frzHas[g] ) {
				TouchOutline( frzBox[g][0] - pad, frzBox[g][1] - pad, frzBox[g][2] + pad, frzBox[g][3] + pad, g == tg ? 3.0f * d : 1.5f * d, g == tg ? gold : faint );
			}
		}
	} else {
		for ( g = 0; g < GR_COUNT; g++ ) {
			float pad = 6.0f * d;

			if ( grHas[g] ) {
				TouchOutline( grBox[g][0] - pad, grBox[g][1] - pad, grBox[g][2] + pad, grBox[g][3] + pad, g == editSel ? 3.0f * d : 1.5f * d,
					g == editSel ? gold : faint );
			}
		}
	}
	if ( editDragBtn >= 0 ) {
		float t = 2.0f * d;
		int sgi;

		if ( snapGuide[0] >= 0.0f ) {
			TouchRect( snapGuide[0] - t * 0.5f, 0.0f, t, lyH, gold );
		}
		if ( snapGuide[1] >= 0.0f ) {
			TouchRect( 0.0f, snapGuide[1] - t * 0.5f, lyW, t, gold );
		}
		for ( sgi = 0; sgi < snapSegs; sgi++ ) {                       // each gap: a tick through the middle of both buttons and a line between the two middles
			float *sg = snapSeg[sgi], tick = 20.0f * d;
			float x0 = sg[0] < sg[2] ? sg[0] : sg[2], x1 = sg[0] < sg[2] ? sg[2] : sg[0];
			float y0 = sg[1] < sg[3] ? sg[1] : sg[3], y1 = sg[1] < sg[3] ? sg[3] : sg[1];

			if ( sg[1] == sg[3] ) {                                    // across
				TouchRect( x0, y0 - t * 0.5f, x1 - x0, t, gold );
				TouchRect( x0 - t * 0.5f, y0 - tick * 0.5f, t, tick, gold );
				TouchRect( x1 - t * 0.5f, y0 - tick * 0.5f, t, tick, gold );
			} else {                                                   // up and down
				TouchRect( x0 - t * 0.5f, y0, t, y1 - y0, gold );
				TouchRect( x0 - tick * 0.5f, y0 - t * 0.5f, tick, t, gold );
				TouchRect( x0 - tick * 0.5f, y1 - t * 0.5f, tick, t, gold );
			}
		}
	}
	if ( editBtn >= 0 && TouchBtnVisible( editBtn ) ) {
		static const vec4_t tint = { 1, 0.78f, 0.31f, 0.35f };

		TouchDisc( btnX[editBtn], btnY[editBtn], btnR[editBtn] + 4.0f * d, tint );          // the selected button: a gold glow under its label
	}

	TouchRect( edX - 2.0f, edY - 2.0f, edW + 4.0f, edH + 4.0f, edge );
	TouchRect( edX, edY, edW, edH, bg );
	by = edY + ( edH - edBtn ) * 0.5f;
	TouchRing( edMinusX + edBtn * 0.5f, by + edBtn * 0.5f, edBtn * 0.5f, dim, any ? btn : grey );
	TouchRing( edPlusX + edBtn * 0.5f, by + edBtn * 0.5f, edBtn * 0.5f, dim, any ? btn : grey );
	TouchRect( edMinusX + edBtn * 0.5f - a, by + edBtn * 0.5f - t, 2.0f * a, 2.0f * t, white );
	TouchRect( edPlusX + edBtn * 0.5f - a, by + edBtn * 0.5f - t, 2.0f * a, 2.0f * t, white );
	TouchRect( edPlusX + edBtn * 0.5f - t, by + edBtn * 0.5f - a, 2.0f * t, 2.0f * a, white );
	re.SetColor( any ? gold : dim );
	{
		const char *label = editBtn >= 0 ? va( "Button %d%%", (int)( btnS[editBtn] * 100.0f + 0.5f ) ) :
			( editSel >= 0 ? va( "Group %d%%", (int)( grS[editSel] * 100.0f + 0.5f ) ) : "Tap to select" );

		TouchText( ( edMinusX + edBtn + edPlusX ) * 0.5f, edY + edH * 0.5f, cw * 0.9f, label );
	}
	TouchRect( edResetX, by, edBtnW, edBtn, btn );
	TouchRect( edDoneX, by, edBtnW, edBtn, btn );
	re.SetColor( white );
	TouchText( edResetX + edBtnW * 0.5f, edY + edH * 0.5f, cw * 0.95f, "Reset" );
	TouchText( edDoneX + edBtnW * 0.5f, edY + edH * 0.5f, cw * 0.95f, "Done" );

	// a hint at the bottom
	{
		const char *hint = "Drag a button or a group. Tap one, then - or + to resize it. A second finger turns snapping off.";
		float hw = strlen( hint ) * 5.0f * d;

		TouchRect( ( lyW - hw ) * 0.5f - 8.0f * d, lyH - 30.0f * d, hw + 16.0f * d, 22.0f * d, veil );
		re.SetColor( white );
		TouchText( lyW * 0.5f, lyH - 19.0f * d, 5.0f * d, hint );
	}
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
	if ( editOpen ) {
		TouchEditEvent( type, id, x, y );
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
The stick and the buttons themselves (also the preview behind the settings panel and the layout editor).
*/
static void TouchDrawControls( void ) {
	static const vec4_t ringIdle = { 1, 1, 1, 0.30f }, ringOn = { 1, 1, 1, 0.55f }, ringSprint = { 1, 0.78f, 0.31f, 0.95f };
	static const vec4_t fillIdle = { 0, 0, 0, 0.25f }, fillOn = { 0.38f, 0.5f, 0.75f, 0.7f };
	static const vec4_t knobCol = { 1, 1, 1, 0.55f }, knobIdle = { 1, 1, 1, 0.28f }, textCol = { 1, 1, 1, 0.9f };
	vec4_t textColA;
	int i;

	Vector4Copy( textCol, textColA );
	textColA[3] *= touchAlpha;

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
		if ( i == TB_SETTINGS ) {
			// "Touch" over a gear: the touch controls' settings (not the game's)
			float R = btnR[i], gx = btnX[i], gy = btnY[i] + R * 0.34f, gr = R * 0.30f, tsz = R * 2.0f * 0.8f / 5.0f;
			vec4_t gc;
			int k;

			re.SetColor( textColA );
			TouchText( btnX[i], btnY[i] - R * 0.36f, tsz > maxSize ? maxSize : tsz, "Touch" );
			Vector4Copy( textCol, gc );
			for ( k = 0; k < 8; k++ ) {                              // teeth
				float a = k * ( 2.0f * M_PI / 8.0f );

				TouchDisc( gx + cosf( a ) * gr * 1.05f, gy + sinf( a ) * gr * 1.05f, gr * 0.34f, gc );
			}
			TouchDisc( gx, gy, gr, gc );                             // body
			TouchDisc( gx, gy, gr * 0.42f, on ? fillOn : fillIdle ); // hole
			continue;
		}
		re.SetColor( textColA );
		if ( editOpen && i == TB_SCOPE ) {
			float ts = btnR[i] * 2.0f * 0.8f / 5.0f;

			TouchText( btnX[i], btnY[i] - btnR[i] * 0.28f, ts > maxSize ? maxSize : ts, "Scope" );
			TouchText( btnX[i], btnY[i] + btnR[i] * 0.28f, ts > maxSize ? maxSize : ts, "Binoc" );
			continue;
		}
		TouchText( btnX[i], btnY[i], size > maxSize ? maxSize : size, tbDefs[i].label );
	}
	re.SetColor( NULL );
}

/*
===============
CL_TouchDraw

Runs once a frame: does the per-frame upkeep (the tap-to-fire release, letting go when the controls
disappear) and draws the controls while they are active.
===============
*/
void CL_TouchDraw( void ) {
	static const vec4_t ringOn = { 1, 1, 1, 0.55f }, fillOn = { 0.38f, 0.5f, 0.75f, 0.7f }, textCol = { 1, 1, 1, 0.9f }, shade = { 0, 0, 0, 0.45f };
	qboolean active = CL_TouchActive();
	vec4_t textColA;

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
	if ( ( panelOpen || editOpen ) && !active ) {
		// no match behind it (main menu): the controls as a preview over the dimmed menu, with the panel or editor on top
		TouchLayout();
		TouchRect( 0, 0, lyW, lyH, shade );
		TouchDrawControls();
		if ( panelOpen ) {
			TouchPanelDraw();
		} else {
			TouchEditDraw();
		}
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
	TouchDrawControls();
	if ( panelOpen ) {
		TouchPanelDraw();
	}
	if ( editOpen ) {
		TouchEditDraw();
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
