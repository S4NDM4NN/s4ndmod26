/*
===========================================================================

Return to Castle Wolfenstein multiplayer GPL Source Code
Copyright (C) 1999-2010 id Software LLC, a ZeniMax Media company. 

This file is part of the Return to Castle Wolfenstein multiplayer GPL Source Code (RTCW MP Source Code).  

RTCW MP Source Code is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

RTCW MP Source Code is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with RTCW MP Source Code.  If not, see <http://www.gnu.org/licenses/>.

In addition, the RTCW MP Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU General Public License which accompanied the RTCW MP Source Code.  If not, please request a copy in writing from id Software at the address below.

If you have questions concerning this license or the applicable additional terms, you may contact in writing id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

===========================================================================
*/

// cl_scrn.c -- master for refresh, status bar, console, chat, notify, etc

#include "client.h"
#ifdef __ANDROID__
#include "../sdl/sdl_xr.h"
#endif

qboolean scr_initialized;           // ready to draw

cvar_t      *cl_timegraph;
cvar_t      *cl_debuggraph;
cvar_t      *cl_graphheight;
cvar_t      *cl_graphscale;
cvar_t      *cl_graphshift;
#ifdef __EMSCRIPTEN__
enum {
	WASM_ACTIVE_RENDER_NORMAL = 0,
	WASM_ACTIVE_RENDER_BLACK = 1,
	WASM_ACTIVE_RENDER_BLACK_CONSOLE = 2,
	WASM_ACTIVE_RENDER_BLACK_CONSOLE_PROBE = 3
};

#define WASM_ACTIVE_RENDER_STAGE WASM_ACTIVE_RENDER_NORMAL
#endif

#ifdef __EMSCRIPTEN__
static void SCR_DrawWasmOverlayProbe( void ) {
	static const vec4_t topColor = { 1.0f, 0.0f, 0.0f, 1.0f };
	static const vec4_t midColor = { 0.0f, 1.0f, 0.0f, 1.0f };
	static const vec4_t botColor = { 0.0f, 0.0f, 1.0f, 1.0f };
	static byte rawProbe[256 * 256 * 4];
	static qboolean rawProbeInitialized;
	const char *msg = "WASM 2D PROBE";
	float x, y, w, h;
	int i;
	int j;

	if ( !rawProbeInitialized ) {
		for ( j = 0; j < 256; j++ ) {
			for ( i = 0; i < 256; i++ ) {
				int idx = ( j * 256 + i ) * 4;
				rawProbe[idx + 0] = i;
				rawProbe[idx + 1] = j;
				rawProbe[idx + 2] = ( ( i ^ j ) & 0xff );
				rawProbe[idx + 3] = 255;
			}
		}
		rawProbeInitialized = qtrue;
	}

	SCR_FillRect( 0, 0, 640, 32, topColor );
	SCR_FillRect( 0, 224, 640, 32, midColor );
	SCR_FillRect( 0, 448, 640, 32, botColor );

	// Draw the full charset atlas as a large probe. If this lands correctly
	// while individual glyph quads do not, the remaining bug is in the glyph
	// draw path rather than the general textured-quad path.
	x = 440;
	y = 40;
	w = 160;
	h = 160;
	SCR_AdjustFrom640( &x, &y, &w, &h );
	re.DrawStretchPic( x, y, w, h, 0, 0, 1, 1, cls.charSetShader );
	re.DrawStretchRaw( cls.glconfig.vidWidth - 192, 32, 160, 160, 256, 256, rawProbe, 0, qtrue );

	re.SetColor( g_color_table[ColorIndex( COLOR_WHITE )] );
	for ( i = 0; msg[i]; i++ ) {
		SCR_DrawSmallChar( 16 + i * SMALLCHAR_WIDTH, 40, msg[i] );
	}
	re.SetColor( NULL );
}

static void SCR_DrawWasmActiveIsolation( void ) {
	static const vec4_t testRect = { 1.0f, 0.0f, 0.0f, 1.0f };

	re.SetColor( g_color_table[0] );
	re.DrawStretchPic( 0, 0, cls.glconfig.vidWidth, cls.glconfig.vidHeight,
		0, 0, 0, 0, cls.whiteShader );
	re.SetColor( NULL );

#if WASM_ACTIVE_RENDER_STAGE >= WASM_ACTIVE_RENDER_BLACK
	re.SetColor( testRect );
	re.DrawStretchPic( 32, 32, 256, 128, 0, 0, 0, 0, cls.whiteShader );
	re.SetColor( NULL );
#endif

#if WASM_ACTIVE_RENDER_STAGE >= WASM_ACTIVE_RENDER_BLACK_CONSOLE_PROBE
	SCR_DrawWasmOverlayProbe();
#endif
}
#endif

/*
================
SCR_DrawNamedPic

Coordinates are 640*480 virtual values
=================
*/
void SCR_DrawNamedPic( float x, float y, float width, float height, const char *picname ) {
	qhandle_t hShader;

	assert( width != 0 );

	hShader = re.RegisterShader( picname );
	SCR_AdjustFrom640( &x, &y, &width, &height );
	re.DrawStretchPic( x, y, width, height, 0, 0, 1, 1, hShader );
}


/*
================
SCR_AdjustFrom640

Adjusted for resolution and screen aspect ratio
================
*/
void SCR_AdjustFrom640( float *x, float *y, float *w, float *h ) {
	float xscale;
	float yscale;
	float xbias;

	// Scaling X and Y independently is only distortion-free at 4:3 - same
	// issue as cgs.screenXScale/screenYScale in cg_main.c and
	// uiInfo.uiDC.xscale/yscale in ui_main.c (see those for the fuller
	// writeup), and this is the third, previously-disabled attempt at the
	// same fix: use one uniform scale so nothing stretches, and center the
	// 640-wide virtual screen with a bias instead. This is what backs
	// SCR_FillRect/SCR_DrawNamedPic (console, RoQ cinematics via
	// CIN_SetExtents) - console text and menu-briefing videos were
	// stretching/misaligning the same way cgame's HUD was.
	xscale = cls.glconfig.vidWidth / 640.0;
	yscale = cls.glconfig.vidHeight / 480.0;
	if ( xscale > yscale ) {
		xscale = yscale;
		xbias = 0.5f * ( cls.glconfig.vidWidth - 640.0f * xscale );
	} else {
		xbias = 0.0f;
	}

	if ( x ) {
		*x = *x * xscale + xbias;
	}
	if ( y ) {
		*y *= yscale;
	}
	if ( w ) {
		*w *= xscale;
	}
	if ( h ) {
		*h *= yscale;
	}
}

/*
================
SCR_FillRect

Coordinates are 640*480 virtual values
=================
*/
void SCR_FillRect( float x, float y, float width, float height, const float *color ) {
	re.SetColor( color );

	SCR_AdjustFrom640( &x, &y, &width, &height );
	re.DrawStretchPic( x, y, width, height, 0, 0, 0, 0, cls.whiteShader );

	re.SetColor( NULL );
}


/*
================
SCR_DrawPic

Coordinates are 640*480 virtual values
=================
*/
void SCR_DrawPic( float x, float y, float width, float height, qhandle_t hShader ) {
	SCR_AdjustFrom640( &x, &y, &width, &height );
	re.DrawStretchPic( x, y, width, height, 0, 0, 1, 1, hShader );
}

/*
================
SCR_FillRectFullWidth / SCR_DrawPicFullWidth

A backdrop meant to always span the true left-to-right screen edges (the
console dropdown background, its edge divider) - x is always 0 for these
by convention, but SCR_AdjustFrom640's letterboxing (see its screenXBias)
would otherwise center a "640-wide" 0,0,SCREEN_WIDTH,y rect the same as
anything else, leaving the console looking like a floating box instead
of the edge-to-edge backdrop it always was. y/height still scale
normally; only the horizontal span bypasses the virtual-640 math.
================
*/
void SCR_FillRectFullWidth( float y, float height, const float *color ) {
	SCR_AdjustFrom640( NULL, &y, NULL, &height );
	re.SetColor( color );
	re.DrawStretchPic( 0, y, cls.glconfig.vidWidth, height, 0, 0, 0, 0, cls.whiteShader );
	re.SetColor( NULL );
}

void SCR_DrawPicFullWidth( float y, float height, qhandle_t hShader ) {
	SCR_AdjustFrom640( NULL, &y, NULL, &height );
	re.DrawStretchPic( 0, y, cls.glconfig.vidWidth, height, 0, 0, 1, 1, hShader );
}



/*
** SCR_DrawChar
** chars are drawn at 640*480 virtual screen size
*/
static void SCR_DrawChar( int x, int y, float size, int ch ) {
	int row, col;
	float frow, fcol;
	float ax, ay, aw, ah;

	ch &= 255;

	if ( ch == ' ' ) {
		return;
	}

	if ( y < -size ) {
		return;
	}

	ax = x;
	ay = y;
	aw = size;
	ah = size;
	SCR_AdjustFrom640( &ax, &ay, &aw, &ah );

	row = ch >> 4;
	col = ch & 15;

	frow = row * 0.0625;
	fcol = col * 0.0625;
	size = 0.0625;

	re.DrawStretchPic( ax, ay, aw, ah,
					   fcol, frow,
					   fcol + size, frow + size,
					   cls.charSetShader );
}

/*
** SCR_DrawSmallChar
** small chars are drawn at native screen resolution
*/
void SCR_DrawSmallChar( int x, int y, int ch ) {
	int row, col;
	float frow, fcol;
	float size;

	ch &= 255;

	if ( ch == ' ' ) {
		return;
	}

	if ( y < -SMALLCHAR_HEIGHT ) {
		return;
	}

	row = ch >> 4;
	col = ch & 15;

	frow = row * 0.0625;
	fcol = col * 0.0625;
	size = 0.0625;

	re.DrawStretchPic( x, y, SMALLCHAR_WIDTH, SMALLCHAR_HEIGHT,
					   fcol, frow,
					   fcol + size, frow + size,
					   cls.charSetShader );
}


/*
==================
SCR_DrawBigString[Color]

Draws a multi-colored string with a drop shadow, optionally forcing
to a fixed color.

Coordinates are at 640 by 480 virtual resolution
==================
*/
void SCR_DrawStringExt( int x, int y, float size, const char *string, float *setColor, qboolean forceColor,
		qboolean noColorEscape ) {
	vec4_t color;
	const char  *s;
	int xx;

	// draw the drop shadow
	color[0] = color[1] = color[2] = 0;
	color[3] = setColor[3];
	re.SetColor( color );
	s = string;
	xx = x;
	while ( *s ) {
		if ( !noColorEscape && Q_IsColorString( s ) ) {
			s += 2;
			continue;
		}
		SCR_DrawChar( xx + 2, y + 2, size, *s );
		xx += size;
		s++;
	}


	// draw the colored text
	s = string;
	xx = x;
	re.SetColor( setColor );
	while ( *s ) {
		if ( Q_IsColorString( s ) ) {
			if ( !forceColor ) {
				memcpy( color, g_color_table[ColorIndex( *( s + 1 ) )], sizeof( color ) );
				color[3] = setColor[3];
				re.SetColor( color );
			}
			if ( !noColorEscape ) {
				s += 2;
				continue;
			}
		}
		SCR_DrawChar( xx, y, size, *s );
		xx += size;
		s++;
	}
	re.SetColor( NULL );
}


void SCR_DrawBigString( int x, int y, const char *s, float alpha, qboolean noColorEscape ) {
	float color[4];

	color[0] = color[1] = color[2] = 1.0;
	color[3] = alpha;
	SCR_DrawStringExt( x, y, BIGCHAR_WIDTH, s, color, qfalse, noColorEscape );
}

void SCR_DrawBigStringColor( int x, int y, const char *s, vec4_t color, qboolean noColorEscape ) {
	SCR_DrawStringExt( x, y, BIGCHAR_WIDTH, s, color, qtrue, noColorEscape );
}


/*
==================
SCR_DrawSmallString[Color]

Draws a multi-colored string with a drop shadow, optionally forcing
to a fixed color.
==================
*/
void SCR_DrawSmallStringExt( int x, int y, const char *string, float *setColor, qboolean forceColor,
		qboolean noColorEscape ) {
	vec4_t color;
	const char  *s;
	int xx;

	// draw the colored text
	s = string;
	xx = x;
	re.SetColor( setColor );
	while ( *s ) {
		if ( Q_IsColorString( s ) ) {
			if ( !forceColor ) {
				memcpy( color, g_color_table[ColorIndex( *( s + 1 ) )], sizeof( color ) );
				color[3] = setColor[3];
				re.SetColor( color );
			}
			if ( !noColorEscape ) {
				s += 2;
				continue;
			}
		}
		SCR_DrawSmallChar( xx, y, *s );
		xx += SMALLCHAR_WIDTH;
		s++;
	}
	re.SetColor( NULL );
}



/*
** SCR_Strlen -- skips color escape codes
*/
static int SCR_Strlen( const char *str ) {
	const char *s = str;
	int count = 0;

	while ( *s ) {
		if ( Q_IsColorString( s ) ) {
			s += 2;
		} else {
			count++;
			s++;
		}
	}

	return count;
}

/*
** SCR_GetBigStringWidth
*/
int SCR_GetBigStringWidth( const char *str ) {
	return SCR_Strlen( str ) * BIGCHAR_WIDTH;
}


//===============================================================================

/*
=================
SCR_DrawDemoRecording
=================
*/
void SCR_DrawDemoRecording( void ) {
	char string[1024];
	int pos;

	if ( !clc.demorecording ) {
		return;
	}

	pos = FS_FTell( clc.demofile );
	sprintf( string, "RECORDING %s: %ik", clc.demoName, pos / 1024 );

	SCR_DrawStringExt( 320 - strlen( string ) * 4, 20, 8, string, g_color_table[7], qtrue, qfalse );
}

#ifdef USE_VOIP
/*
=================
SCR_DrawVoipMeter
=================
*/
void SCR_DrawVoipMeter( void ) {
	char	buffer[16];
	char	string[256];
	int limit, i;

	if (!cl_voipShowMeter->integer)
		return;  // player doesn't want to show meter at all.
	else if (!cl_voipSend->integer)
		return;  // not recording at the moment.
	else if (clc.state != CA_ACTIVE)
		return;  // not connected to a server.
	else if (!clc.voipEnabled)
		return;  // server doesn't support VoIP.
	else if (clc.demoplaying)
		return;  // playing back a demo.
	else if (!cl_voip->integer)
		return;  // client has VoIP support disabled.

	limit = (int) (clc.voipPower * 10.0f);
	if (limit > 10)
		limit = 10;

	for (i = 0; i < limit; i++)
		buffer[i] = '*';
	while (i < 10)
		buffer[i++] = ' ';
	buffer[i] = '\0';

	sprintf( string, "VoIP: [%s]", buffer );
	SCR_DrawStringExt( 320 - strlen( string ) * 4, 10, 8, string, g_color_table[7], qtrue, qfalse );
}
#endif

/*
=================
SCR_ShowPing
=================
*/
void SCR_ShowPing( void ) {
	char	string[11];
	int	ping, w, x;

	if (!cl_showPing->integer)
		return;

	if ( Cvar_VariableIntegerValue( "ui_limboMode" ) )
		return;

	ping = cl.snap.ping;

	Com_sprintf( string, sizeof( string ), "ping: %i", ping );

	w = strlen( string ) * TINYCHAR_WIDTH;
	x = 320 - ( w * 0.5 );

	if ( ping < 999 )
		SCR_DrawStringExt( x, 386, TINYCHAR_HEIGHT, string, g_color_table[7], qtrue, qfalse );
	else
		return;
}

/*
===============================================================================

DEBUG GRAPH

===============================================================================
*/

static int current;
static float values[1024];

/*
==============
SCR_DebugGraph
==============
*/
void SCR_DebugGraph( float value ) {
	values[current] = value;
	current = (current + 1) % ARRAY_LEN(values);
}

/*
==============
SCR_DrawDebugGraph
==============
*/
void SCR_DrawDebugGraph( void ) {
	int a, x, y, w, i, h;
	float v;

	//
	// draw the graph
	//
	w = cls.glconfig.vidWidth;
	x = 0;
	y = cls.glconfig.vidHeight;
	re.SetColor( g_color_table[0] );
	re.DrawStretchPic( x, y - cl_graphheight->integer,
					   w, cl_graphheight->integer, 0, 0, 0, 0, cls.whiteShader );
	re.SetColor( NULL );

	for ( a = 0 ; a < w ; a++ )
	{
		i = (ARRAY_LEN(values)+current-1-(a % ARRAY_LEN(values))) % ARRAY_LEN(values);
		v = values[i];
		v = v * cl_graphscale->integer + cl_graphshift->integer;

		if ( v < 0 ) {
			v += cl_graphheight->integer * ( 1 + (int)( -v / cl_graphheight->integer ) );
		}
		h = (int)v % cl_graphheight->integer;
		re.DrawStretchPic( x + w - 1 - a, y - h, 1, h, 0, 0, 0, 0, cls.whiteShader );
	}
}

//=============================================================================

/*
==================
SCR_Init
==================
*/
void SCR_Init( void ) {
	cl_timegraph = Cvar_Get( "timegraph", "0", CVAR_CHEAT );
	cl_debuggraph = Cvar_Get( "debuggraph", "0", CVAR_CHEAT );
	cl_graphheight = Cvar_Get( "graphheight", "32", CVAR_CHEAT );
	cl_graphscale = Cvar_Get( "graphscale", "1", CVAR_CHEAT );
	cl_graphshift = Cvar_Get( "graphshift", "0", CVAR_CHEAT );

	scr_initialized = qtrue;
}


/*
==============
SCR_DrawLine2D

Draws a 2-px-wide line in 640x480 virtual coordinates by stepping 2x2
squares along the path.
==============
*/
static void SCR_DrawLine2D( float x1, float y1, float x2, float y2, const float *color ) {
	float dx = x2 - x1;
	float dy = y2 - y1;
	float len = sqrt( dx * dx + dy * dy );
	int i, steps;

	if ( len < 1.0f ) {
		return;
	}
	steps = (int)len;
	for ( i = 0; i <= steps; i++ ) {
		float t = (float)i / steps;
		SCR_FillRect( x1 + dx * t - 1.0f, y1 + dy * t - 1.0f, 2.0f, 2.0f, color );
	}
}

/*
================
SCR_DrawCircle2D

Approximates a circle in 640x480 virtual coordinates using `steps` dots.
radius is in virtual pixels.  Drawn dashed (every other segment) so it is
clearly distinct from solid game UI elements.
================
*/
static void SCR_DrawCircle2D( float cx, float cy, float radius, int steps,
	const float *color ) {
	int i;
	for ( i = 0; i < steps; i++ ) {
		float angle;
		float px;
		float py;
		if ( i & 1 ) {
			continue;	/* dashed — skip every other dot */
		}
		angle = ( (float)i / steps ) * 2.0f * M_PI;
		px    = cx + radius * cos( angle ) - 1.0f;
		py    = cy + radius * sin( angle ) - 1.0f;
		SCR_FillRect( px, py, 2.0f, 2.0f, color );
	}
}

/*
=======================
SCR_DebugMetrics

The HUD uses ONE uniform scale for both axes, with the 640x480 virtual
canvas centred (see SCR_AdjustFrom640), so on a wide window the visible
virtual x range is wider than 0..640 (e.g. about -80..720 at 16:9).  Returns
the pixels per virtual unit, the pixel bias of virtual x=0, the visible
virtual x range, and the 3D camera's focal length in virtual units
(cgame renders with a horizontal fov of cg_fov across the full window
width, square pixels, so f = (width/2) / tan(fov_x/2)).
=======================
*/
static void SCR_DebugMetrics( float *scale, float *xbias, float *left, float *right, float *focal ) {
	float xs = cls.glconfig.vidWidth / 640.0f;
	float ys = cls.glconfig.vidHeight / 480.0f;
	// cgame publishes the fov it is really rendering (zoom, binoculars, scope);
	// fall back to cg_fov before it has
	float fov_x = Cvar_VariableValue( "cg_actualFov" );

	if ( fov_x <= 0.0f ) {
		fov_x = Cvar_VariableValue( "cg_fov" );
	}

	*scale = ( xs > ys ) ? ys : xs;
	*xbias = ( xs > ys ) ? 0.5f * ( cls.glconfig.vidWidth - 640.0f * *scale ) : 0.0f;
	*left  = -*xbias / *scale;
	*right = ( cls.glconfig.vidWidth - *xbias ) / *scale;

	if ( fov_x < 1.0f ) {
		fov_x = 1.0f;
	} else if ( fov_x > 160.0f ) {
		fov_x = 160.0f;
	}
	*focal = ( cls.glconfig.vidWidth * 0.5f ) / tanf( DEG2RAD( fov_x * 0.5f ) ) / *scale;
}

/*
=======================
SCR_WorldToVirtual

Projects a world-space point into 640×480 virtual screen coordinates using
the current snapshot's eye origin and view angles.  Returns qfalse if the
point is behind the camera.
=======================
*/
/*
cgame publishes its final view (origin + angles incl. weapon/damage kick,
roll and sway) as cg_debugView while the aim-assist debug is on. Parsed once
per frame into scrDebugView; falls back to the snapshot view if absent.
*/
static struct {
	qboolean valid;
	vec3_t   origin;
	vec3_t   angles;
} scrDebugView;

static void SCR_DebugViewRefresh( void ) {
	const char *s = Cvar_VariableString( "cg_debugView" );
	float v[6];

	scrDebugView.valid = qfalse;
	if ( s[0] && sscanf( s, "%f %f %f %f %f %f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5] ) == 6 ) {
		VectorCopy( v, scrDebugView.origin );
		VectorCopy( v + 3, scrDebugView.angles );
		scrDebugView.valid = qtrue;
	}
}

static qboolean SCR_WorldToVirtual( const vec3_t pt, float *sx, float *sy ) {
	vec3_t eye, diff, fwd, right, up;
	float  fwd_proj, rt_proj, up_proj;

	if ( clc.state != CA_ACTIVE || !cl.snap.valid ) {
		return qfalse;
	}

	/*
	 * Use the same eye origin as the aim assist scan so the projection is
	 * consistent with the snapshot entities.
	 */
	VectorCopy( cl.snap.ps.origin, eye );
	eye[2] += cl.snap.ps.viewheight;
	if ( scrDebugView.valid ) {
		VectorCopy( scrDebugView.origin, eye );
	}

	VectorSubtract( pt, eye, diff );

	/*
	 * Use the snapshot's authoritative view angles, NOT cl.viewangles.
	 *
	 * cl.viewangles accumulates client joystick/mouse input every frame.
	 * In follow-spectator mode the rendered 3D scene uses the followed
	 * player's angles (from cl.snap.ps.viewangles), so cl.viewangles
	 * diverges from the actual camera direction and the boxes drift.
	 * cl.snap.ps.viewangles is consistent with the snapshot entity
	 * positions and with what cgame uses as its base render direction
	 * in all modes (normal play, follow-spectator, dead, etc.).
	 */
	AngleVectors( scrDebugView.valid ? scrDebugView.angles : cl.snap.ps.viewangles, fwd, right, up );
	fwd_proj = DotProduct( diff, fwd );
	if ( fwd_proj < 1.0f ) {
		return qfalse;   /* behind camera */
	}

	rt_proj = DotProduct( diff, right );
	up_proj = DotProduct( diff, up );

	{
		float scale, xbias, left, right, focal;

		SCR_DebugMetrics( &scale, &xbias, &left, &right, &focal );
		*sx = 320.0f + ( rt_proj / fwd_proj ) * focal;
		*sy = 240.0f - ( up_proj / fwd_proj ) * focal;
	}
	return qtrue;
}

/*
=======================
SCR_DrawPlayerBoxes

Draws a colored 2D bounding box around every visible player in the current
snapshot when cl_controllerAimAssistDebug >= 1.  Team colour is determined
by the same CL_GetClientTeam() call used by the aim assist, so the boxes
directly confirm whether team detection is correct:

  RED   — TEAM_RED  (Axis)
  BLUE  — TEAM_BLUE (Allies)
  WHITE — unknown / spectator (config string not yet received)

The local player's own entity is never boxed.  Dead or hidden (EF_NODRAW)
entities are also skipped, matching aim assist eligibility exactly.
=======================
*/
void SCR_DrawPlayerBoxes( void ) {
	int      i;
	int      selfClient;
	int      debugLevel;
	qboolean doDebugPrint;
	float    scale, xbias, left, right, focal;

	debugLevel = Cvar_VariableIntegerValue( "cl_controllerAimAssistDebug" );
	if ( !debugLevel ) {
		return;
	}
	// Limbo has no first-person 3D view to project onto, and third person
	// (cg_thirdPerson, death cam) renders from a different camera
	if ( ( Key_GetCatcher() & KEYCATCH_UI ) || Cvar_VariableIntegerValue( "cg_renderingThirdPerson" ) ) {
		return;
	}
	SCR_DebugViewRefresh();
	if ( clc.state != CA_ACTIVE || !cl.snap.valid ) {
		return;
	}

	selfClient   = cl.snap.ps.clientNum;
	doDebugPrint = ( debugLevel >= 2 );
	SCR_DebugMetrics( &scale, &xbias, &left, &right, &focal );

	for ( i = 0; i < cl.snap.numEntities; i++ ) {
		entityState_t *ent;
		int   targetTeam;
		float color[4];
		float top, bot, hw;
		float minX, minY, maxX, maxY;
		qboolean anyVisible;
		int   c;
		vec3_t base;
		/* 8 AABB corners relative to entity origin */
		vec3_t corners[8];

		ent = &cl.parseEntities[
			( cl.snap.parseEntitiesNum + i ) & ( MAX_PARSE_ENTITIES - 1 )];

		if ( ent->eType != ET_PLAYER ) {
			continue;
		}
		if ( ent->number == selfClient || ent->clientNum == selfClient ) {
			continue;
		}
		if ( ent->eFlags & ( EF_DEAD | EF_NODRAW ) ) {
			continue;
		}

		targetTeam = CL_GetClientTeam( ent->clientNum );

		/* Colour by team — matches aim assist enemy logic */
		if ( targetTeam == TEAM_RED ) {
			color[0] = 1.0f; color[1] = 0.2f; color[2] = 0.2f; color[3] = 0.9f;
		} else if ( targetTeam == TEAM_BLUE ) {
			color[0] = 0.2f; color[1] = 0.5f; color[2] = 1.0f; color[3] = 0.9f;
		} else {
			/* Unknown / spectator — white so it's obvious */
			color[0] = 1.0f; color[1] = 1.0f; color[2] = 1.0f; color[3] = 0.6f;
		}

		/*
		 * Standard RTCW player AABB (matches cg_predict.c solid decoding):
		 *   hw  = ±15 in X/Y
		 *   bot = -24  (feet below origin)
		 *   top = +40 standing, +24 crouched
		 */
		hw  = 15.0f;
		bot = -24.0f;
		top = ent->animMovetype ? 24.0f : 40.0f;

		VectorCopy( ent->pos.trBase, base );

		if ( doDebugPrint ) {
			vec3_t eye;
			float  dotF, dotR, dotU;
			vec3_t fwd2, rt2, up2, diff2;
			VectorCopy( cl.snap.ps.origin, eye );
			eye[2] += cl.snap.ps.viewheight;
			AngleVectors( cl.snap.ps.viewangles, fwd2, rt2, up2 );
			VectorSubtract( base, eye, diff2 );
			dotF = DotProduct( diff2, fwd2 );
			dotR = DotProduct( diff2, rt2 );
			dotU = DotProduct( diff2, up2 );
			Com_Printf( "[BOX] client=%d team=%d base=(%.0f,%.0f,%.0f) eye=(%.0f,%.0f,%.0f) fwd=%.1f rt=%.1f up=%.1f\n",
				ent->clientNum, targetTeam,
				base[0], base[1], base[2],
				eye[0], eye[1], eye[2],
				dotF, dotR, dotU );
		}

		corners[0][0] = base[0] - hw; corners[0][1] = base[1] - hw; corners[0][2] = base[2] + bot;
		corners[1][0] = base[0] + hw; corners[1][1] = base[1] - hw; corners[1][2] = base[2] + bot;
		corners[2][0] = base[0] - hw; corners[2][1] = base[1] + hw; corners[2][2] = base[2] + bot;
		corners[3][0] = base[0] + hw; corners[3][1] = base[1] + hw; corners[3][2] = base[2] + bot;
		corners[4][0] = base[0] - hw; corners[4][1] = base[1] - hw; corners[4][2] = base[2] + top;
		corners[5][0] = base[0] + hw; corners[5][1] = base[1] - hw; corners[5][2] = base[2] + top;
		corners[6][0] = base[0] - hw; corners[6][1] = base[1] + hw; corners[6][2] = base[2] + top;
		corners[7][0] = base[0] + hw; corners[7][1] = base[1] + hw; corners[7][2] = base[2] + top;

		minX = right; minY = 480.0f; maxX = left; maxY = 0.0f;
		anyVisible = qfalse;

		for ( c = 0; c < 8; c++ ) {
			float sx, sy;
			if ( !SCR_WorldToVirtual( corners[c], &sx, &sy ) ) {
				continue;
			}
			anyVisible = qtrue;
			if ( sx < minX ) { minX = sx; }
			if ( sx > maxX ) { maxX = sx; }
			if ( sy < minY ) { minY = sy; }
			if ( sy > maxY ) { maxY = sy; }
		}

		/* Always draw a small center dot at the chest/aim point even
		 * if the full bounding box is partially off-screen.
		 * This is a simpler projection and easier to verify visually. */
		{
			vec3_t aimPt;
			float  dotX, dotY;
			VectorCopy( base, aimPt );
			aimPt[2] += ent->animMovetype ? 0.0f : 8.0f;
			if ( SCR_WorldToVirtual( aimPt, &dotX, &dotY ) ) {
				dotX = Com_Clamp( left + 2.0f, right - 2.0f, dotX );
				dotY = Com_Clamp( 2.0f, 478.0f, dotY );
				SCR_FillRect( dotX - 3.0f, dotY - 3.0f, 6.0f, 6.0f, color );
			}
		}

		if ( !anyVisible || maxX <= minX || maxY <= minY ) {
			continue;
		}

		/* Clamp to virtual screen bounds */
		minX = Com_Clamp( left, right - 1.0f, minX );
		minY = Com_Clamp( 0.0f, 479.0f, minY );
		maxX = Com_Clamp( left + 1.0f, right, maxX );
		maxY = Com_Clamp( 1.0f, 480.0f, maxY );

		/* Draw two-pixel-wide edges for visibility */
		SCR_FillRect( minX,     minY,     maxX - minX, 2.0f,        color );  /* top    */
		SCR_FillRect( minX,     maxY - 2, maxX - minX, 2.0f,        color );  /* bottom */
		SCR_FillRect( minX,     minY,     2.0f,        maxY - minY, color );  /* left   */
		SCR_FillRect( maxX - 2, minY,     2.0f,        maxY - minY, color );  /* right  */

		/*
		 * Draw client name above the box.
		 *
		 * IMPORTANT: SCR_DrawSmallChar (called by SCR_DrawSmallStringExt) draws
		 * at NATIVE SCREEN PIXEL coordinates, not virtual 640×480 coords.
		 * Convert virtual (minX, minY) → pixels before passing to it.
		 */
		{
			char       label[MAX_NAME_LENGTH + 8];
			const char *name = NULL;
			int        labelOffset;
			vec4_t     nameColor;
			int        px, py;

			labelOffset = cl.gameState.stringOffsets[CS_PLAYERS + ent->clientNum];
			if ( labelOffset ) {
				name = Info_ValueForKey( cl.gameState.stringData + labelOffset, "n" );
			}

			if ( name && *name ) {
				Com_sprintf( label, sizeof( label ), "%s [%d]", name, ent->clientNum );
			} else {
				Com_sprintf( label, sizeof( label ), "#%d", ent->clientNum );
			}

			/* Strip color escapes so the fixed-width SMALLCHAR draw is positioned correctly */
			Q_CleanStr( label );

			nameColor[0] = color[0];
			nameColor[1] = color[1];
			nameColor[2] = color[2];
			nameColor[3] = 1.0f;

			/* Virtual → pixel: same uniform scale + centring bias as SCR_AdjustFrom640 */
			px = (int)( minX * scale + xbias );
			py = (int)( minY * scale ) - SMALLCHAR_HEIGHT;

			if ( py < 0 ) {
				py = 0;
			}

			SCR_DrawSmallStringExt( px, py, label, nameColor, qtrue, qtrue );
		}
	}
}

/*
=======================
SCR_DrawBuildInfo

A small, faint line in the bottom left corner with the build (the mod's version, the same text the web page shows), on every
platform, the browser too.  Turn it off with cl_buildInfo 0.
=======================
*/
static void SCR_DrawBuildInfo( void ) {
	static cvar_t *cvar;
	char text[96];
	const char *v;
	float h, w, x, y, st = 0.0625f;
	vec4_t c = { 1.0f, 1.0f, 1.0f, 0.35f };
	int i;

	if ( !cvar ) {
		cvar = Cvar_Get( "cl_buildInfo", "1", CVAR_ARCHIVE );
	}
	if ( !cvar->integer || !cls.charSetShader ) {
		return;
	}
	v = Cvar_VariableString( "ui_buildVersion" );
	if ( !v[0] ) {
		v = Cvar_VariableString( "cg_buildVersion" );
	}
	if ( !v[0] ) {
		return;
	}
	Com_sprintf( text, sizeof( text ), "Build %s", v );

	h = cls.glconfig.vidHeight / 72.0f;     // 15 pixels on a 1080-line screen
	if ( h < 8.0f ) {
		h = 8.0f;
	}
	w = h * 0.5f;
	x = h * 0.4f;
	y = cls.glconfig.vidHeight - h - h * 0.25f;
	re.SetColor( c );
	for ( i = 0; text[i]; i++ ) {
		int ch = (unsigned char)text[i];

		if ( ch != ' ' ) {
			re.DrawStretchPic( x, y, w, h, ( ch & 15 ) * st, ( ch >> 4 ) * st, ( ch & 15 ) * st + st, ( ch >> 4 ) * st + st, cls.charSetShader );
		}
		x += w;
	}
	re.SetColor( NULL );
}

/*
=======================
SCR_DrawAimAssistOverlay

What the aim assist (CL_AimAssist) is doing, while cl_controllerAimAssistDebug is non-zero:

  - top right: the tuning cvars and, when the assist is off, why (e.g. the mouse was used last)
  - a small cross where the player is aiming
  - around the target: its bubble (outer circle, where the assist starts) and the inner half (full
    strength), drawn from the point of its body nearest the crosshair; green when at full strength,
    yellow while fading in.  A line joins the crosshair to that point.
  - an arrow from the crosshair showing which way and how fast tracking is turning the view
  - below the crosshair: strength, slowdown and the turn rates
=======================
*/
void SCR_DrawAimAssistOverlay( void ) {
	const aimAssistVis_t *v;
	float scale, xbias, left, right, focal;
	float cx = 320.0f, cy = 240.0f;
	float white[4] = { 1.0f, 1.0f, 1.0f, 0.9f };
	float grey[4] = { 0.7f, 0.7f, 0.7f, 0.8f };
	char line[160];
	int rx = 420, ry = 110;     // right side, below the game's team overlay
	static const char *cvars[] = {
		"cl_controllerAimAssist", "cl_controllerAimAssistTrack", "cl_controllerAimAssistPull", "cl_controllerAimAssistSlowdown",
		"cl_controllerAimAssistRadius", "cl_controllerAimAssistMinAngle", "cl_controllerAimAssistMaxAngle", NULL
	};
	int i;
	qboolean noView;

	if ( !Cvar_VariableIntegerValue( "cl_controllerAimAssistDebug" ) ) {
		return;
	}
	SCR_DebugViewRefresh();
	v = CL_AimAssistVis();
	// A menu (limbo included: it shrinks the 3D view into its window) or a camera that is not the player's eyes
	// (dead, third person) leaves nothing to project onto; the readout and the reason are still drawn, so the
	// overlay never just vanishes.  Key catchers, not ui_limboMode: that cvar is not cleared by every way the
	// limbo menu closes.
	noView = ( Key_GetCatcher() & KEYCATCH_UI ) || Cvar_VariableIntegerValue( "cg_renderingThirdPerson" );

	SCR_DrawStringExt( rx, ry, TINYCHAR_HEIGHT, "AIM ASSIST DEBUG", g_color_table[7], qtrue, qfalse );
	ry += TINYCHAR_HEIGHT + 1;
	for ( i = 0; cvars[i]; i++ ) {
		Com_sprintf( line, sizeof( line ), "%-31s %s", cvars[i], Cvar_VariableString( cvars[i] ) );
		SCR_DrawStringExt( rx, ry, TINYCHAR_HEIGHT, line, g_color_table[7], qtrue, qfalse );
		ry += TINYCHAR_HEIGHT + 1;
	}

	if ( noView ) {
		Com_sprintf( line, sizeof( line ), "OFF: %s", ( Key_GetCatcher() & KEYCATCH_UI ) ? "menu open" : "dead / not the player's own view" );
		SCR_DrawStringExt( 320 - (int)strlen( line ) * 4, 256, 8, line, grey, qtrue, qfalse );
		return;
	}

	// where the player aims: the current view direction through the camera that is rendering
	{
		vec3_t eye, fwd, aimPt;
		float px, py;

		VectorCopy( cl.cgameClientLerpOrigin, eye );
		if ( VectorLength( eye ) == 0.0f ) {
			VectorCopy( cl.snap.ps.origin, eye );
			eye[2] += cl.snap.ps.viewheight;
		}
		vec3_t view;
		CL_ViewAngles( view );
		AngleVectors( view, fwd, NULL, NULL );
		VectorMA( eye, 1024.0f, fwd, aimPt );
		if ( SCR_WorldToVirtual( aimPt, &px, &py ) ) {
			cx = px;
			cy = py;
		}
	}
	SCR_DrawLine2D( cx - 5.0f, cy, cx + 5.0f, cy, v->off ? grey : white );
	SCR_DrawLine2D( cx, cy - 5.0f, cx, cy + 5.0f, v->off ? grey : white );

	if ( v->off ) {
		Com_sprintf( line, sizeof( line ), "OFF: %s", v->off );
		SCR_DrawStringExt( (int)cx - (int)strlen( line ) * 4, (int)cy + 16, 8, line, grey, qtrue, qfalse );
		return;
	}
	if ( v->target < 0 ) {
		if ( v->nVisible ) {
			Com_sprintf( line, sizeof( line ), "no target  enemies:%d visible:%d  nearest %.1f deg off (bubble %.1f)",
				v->nEnemy, v->nVisible, v->nearOff, v->nearBubble );
		} else {
			Com_sprintf( line, sizeof( line ), "no target  enemies:%d visible:0", v->nEnemy );
		}
		SCR_DrawStringExt( (int)cx - (int)strlen( line ) * 4, (int)cy + 16, 8, line, grey, qtrue, qfalse );
		return;
	}

	SCR_DebugMetrics( &scale, &xbias, &left, &right, &focal );
	{
		float tx, ty;
		float color[4];
		float full = v->blend >= 0.99f ? 1.0f : 0.0f;

		color[0] = full ? 0.1f : 1.0f;
		color[1] = full ? 1.0f : 0.8f;
		color[2] = 0.1f;
		color[3] = 0.5f + 0.5f * v->blend;
		if ( SCR_WorldToVirtual( v->targetPoint, &tx, &ty ) ) {
			float outer = tanf( DEG2RAD( v->bubble ) ) * focal;
			SCR_DrawCircle2D( tx, ty, outer, 72, color );
			SCR_DrawCircle2D( tx, ty, outer * 0.5f, 48, color );
			SCR_FillRect( tx - 2.0f, ty - 2.0f, 4.0f, 4.0f, color );
			SCR_DrawLine2D( cx, cy, tx, ty, color );
		}

		// tracking arrow: direction and speed the assist turns the view (30 deg/s = 30 units)
		{
			float ax = -v->trackYaw, ay = v->trackPitch;    // yaw left is screen left; pitch down is screen down
			float len = sqrtf( ax * ax + ay * ay );
			if ( len > 0.5f ) {
				float k = Com_Clamp( 8.0f, 60.0f, len ) / len;
				float ex = cx + ax * k, ey = cy + ay * k;
				float ux = ax / len, uy = ay / len;
				float cyan[4] = { 0.2f, 0.9f, 1.0f, 1.0f };
				SCR_DrawLine2D( cx, cy, ex, ey, cyan );
				SCR_DrawLine2D( ex, ey, ex - ux * 6.0f - uy * 5.0f, ey - uy * 6.0f + ux * 5.0f, cyan );
				SCR_DrawLine2D( ex, ey, ex - ux * 6.0f + uy * 5.0f, ey - uy * 6.0f - ux * 5.0f, cyan );
			}
		}

		Com_sprintf( line, sizeof( line ), "strength %.2f  slow x%.2f  off %.1f/%.1f", v->blend, v->scale, v->offAngle, v->bubble );
		SCR_DrawStringExt( (int)cx - (int)strlen( line ) * 4, (int)cy + 16, 8, line, color, qtrue, qfalse );
		Com_sprintf( line, sizeof( line ), "target turns %.0f/%.0f  view follows %.0f/%.0f  pull %.0f deg/s",
			v->rateYaw, v->ratePitch, v->trackYaw, v->trackPitch, v->pull );
		SCR_DrawStringExt( (int)cx - (int)strlen( line ) * 4, (int)cy + 26, 8, line, color, qtrue, qfalse );
	}
}


/*
=======================
SCR_DrawGamepadDebugOverlay

Engine-side gamepad diagnostic, gated by cl_debugGamepad. Draws the raw
SDL_Joystick axis/button values (what the OS/browser reported, before
any mapping), the SDL_GameController-translated trigger/button values
(after mapping), and whether the resulting K_PAD0_* keys are actually
registering as down in the engine's own key state, plus the analog
values cl.joystickAxis ends up with. Comparing the four tells you
exactly which layer (raw input -> SDL controller mapping -> engine key
state -> analog movement) first stops seeing a given input. Drawn from
SCR_DrawScreenField's "on top of anything" block, so it's visible in
menus too, not just in-game - and it works identically on the native
desktop client and the WASM build, since both share this same SDL
input layer.
=======================
*/
void SCR_DrawGamepadDebugOverlay( void ) {
	qboolean hasStick, hasGameController;
	int rawAxes[MAX_JOYSTICK_AXIS];
	int rawButtons[32];
	int numRawAxes, numRawButtons;
	int gcTriggerLeft, gcTriggerRight, gcButtonA, gcButtonB, gcButtonLeftStickClick;
	char mapping[512];
	char joyName[128];
	char line[256];
	int x, y;
	int i;

	IN_GetGamepadDebugState( &hasStick, &hasGameController,
		&numRawAxes, rawAxes, MAX_JOYSTICK_AXIS,
		&numRawButtons, rawButtons, 32,
		&gcTriggerLeft, &gcTriggerRight,
		&gcButtonA, &gcButtonB, &gcButtonLeftStickClick,
		mapping, sizeof( mapping ),
		joyName, sizeof( joyName ) );

	x = 4;
	y = 4;

	SCR_DrawStringExt( x, y, TINYCHAR_HEIGHT, "GAMEPAD DEBUG", g_color_table[7], qtrue, qfalse );
	y += TINYCHAR_HEIGHT + 1;

	Com_sprintf( line, sizeof( line ), "stick:%s  gamecontroller:%s  name:%s",
		hasStick ? "yes" : "no", hasGameController ? "yes" : "no", joyName );
	SCR_DrawStringExt( x, y, TINYCHAR_HEIGHT, line, g_color_table[7], qtrue, qfalse );
	y += TINYCHAR_HEIGHT + 1;

	line[0] = '\0';
	Q_strcat( line, sizeof( line ), "raw axes:" );
	for ( i = 0; i < numRawAxes; i++ ) {
		char tmp[16];
		Com_sprintf( tmp, sizeof( tmp ), " %d", rawAxes[i] );
		Q_strcat( line, sizeof( line ), tmp );
	}
	SCR_DrawStringExt( x, y, TINYCHAR_HEIGHT, line, g_color_table[7], qtrue, qfalse );
	y += TINYCHAR_HEIGHT + 1;

	line[0] = '\0';
	Q_strcat( line, sizeof( line ), "raw buttons:" );
	for ( i = 0; i < numRawButtons; i++ ) {
		char tmp[8];
		Com_sprintf( tmp, sizeof( tmp ), " %d", rawButtons[i] );
		Q_strcat( line, sizeof( line ), tmp );
	}
	SCR_DrawStringExt( x, y, TINYCHAR_HEIGHT, line, g_color_table[7], qtrue, qfalse );
	y += TINYCHAR_HEIGHT + 1;

	Com_sprintf( line, sizeof( line ), "gamecontroller  trigL:%d trigR:%d A:%d B:%d LStickClick:%d",
		gcTriggerLeft, gcTriggerRight, gcButtonA, gcButtonB, gcButtonLeftStickClick );
	SCR_DrawStringExt( x, y, TINYCHAR_HEIGHT, line, g_color_table[7], qtrue, qfalse );
	y += TINYCHAR_HEIGHT + 1;

	Com_sprintf( line, sizeof( line ), "keys down  LTrig:%d RTrig:%d B:%d LStickClick:%d",
		Key_IsDown( K_PAD0_LEFTTRIGGER ), Key_IsDown( K_PAD0_RIGHTTRIGGER ),
		Key_IsDown( K_PAD0_B ), Key_IsDown( K_PAD0_LEFTSTICK_CLICK ) );
	SCR_DrawStringExt( x, y, TINYCHAR_HEIGHT, line, g_color_table[7], qtrue, qfalse );
	y += TINYCHAR_HEIGHT + 1;

	Com_sprintf( line, sizeof( line ), "cl.joystickAxis[0..3]: %d %d %d %d",
		cl.joystickAxis[0], cl.joystickAxis[1], cl.joystickAxis[2], cl.joystickAxis[3] );
	SCR_DrawStringExt( x, y, TINYCHAR_HEIGHT, line, g_color_table[7], qtrue, qfalse );
	y += TINYCHAR_HEIGHT + 1;

	// the live SDL mapping string actually in effect for this controller -
	// ground truth for which GUID matched (our synthetic "default" entry,
	// some other built-in DB entry, or none), wrapped across lines since
	// a full mapping string easily runs past 200 characters
	{
		int mappingLen = strlen( mapping );
		int chunkSize = 70;
		int offset = 0;
		qboolean first = qtrue;

		if ( mappingLen == 0 ) {
			SCR_DrawStringExt( x, y, TINYCHAR_HEIGHT, "sdl mapping: (none)", g_color_table[7], qtrue, qfalse );
			y += TINYCHAR_HEIGHT + 1;
		}

		while ( offset < mappingLen ) {
			int n = mappingLen - offset;
			if ( n > chunkSize )
				n = chunkSize;
			Com_sprintf( line, sizeof( line ), "%s%.*s", first ? "sdl mapping: " : "  ", n, mapping + offset );
			SCR_DrawStringExt( x, y, TINYCHAR_HEIGHT, line, g_color_table[7], qtrue, qfalse );
			y += TINYCHAR_HEIGHT + 1;
			offset += n;
			first = qfalse;
		}
	}
}


//=======================================================

/*
==================
SCR_DrawScreenField

This will be called twice if rendering in stereo mode
==================
*/

/*
=============================================================================

VR on-screen keyboard

The Quest has no system keyboard for a game that owns the whole headset, so while a text field (or the chat line) wants
typing, the keyboard is drawn over the menu and the right controller's laser (the menu pointer) presses its keys with the
trigger.  A key sends the same events a real keyboard would (SE_CHAR for a letter, SE_KEY for backspace and enter), so
the field needs no special code.  The keyboard is in the menu's 640x480 units, at the bottom; the key marked with the arrows
moves it to the top when the field being edited is under it.
=============================================================================
*/
int cl_vrKeyboard;				// vr_ownKeyboard 0 leaves it to the headset's own keyboard; set by the input code: 1 while something wants typing and the headset is in use

#define VRK_KEYS 64
typedef struct {
	float x, y, w, h;
	int code;					// a character, or one of the VRK_ values
	char label[8];
} vrkKey_t;

enum { VRK_SHIFT = 1, VRK_BACK, VRK_ENTER, VRK_SPACE, VRK_MOVE };

static qboolean vrkShift, vrkTop;

static int VRK_Layout( vrkKey_t *k ) {
	static const char *rows[4] = { "1234567890", "qwertyuiop", "asdfghjkl-", "zxcvbnm._@" };
	const float kw = 46.0f, kh = 26.0f, gap = 3.0f;
	float y0 = vrkTop ? 12.0f : 480.0f - 12.0f - 5 * ( kh + gap );
	int n = 0, r, i;

	for ( r = 0; r < 4; r++ ) {
		float x0 = ( 640.0f - 10 * ( kw + gap ) ) / 2;

		for ( i = 0; rows[r][i]; i++ ) {
			char c = rows[r][i];

			k[n].x = x0 + i * ( kw + gap );
			k[n].y = y0 + r * ( kh + gap );
			k[n].w = kw;
			k[n].h = kh;
			k[n].code = ( vrkShift && c >= 'a' && c <= 'z' ) ? c - 32 : c;
			k[n].label[0] = (char)k[n].code;
			k[n].label[1] = 0;
			n++;
		}
	}
	{
		// the bottom row: shift, move, space, backspace, enter
		static const struct { int code; float w; const char *label; } sp[5] = {
			{ VRK_SHIFT, 74, "Shift" }, { VRK_MOVE, 46, "^v" }, { VRK_SPACE, 168, "Space" }, { VRK_BACK, 74, "Back" }, { VRK_ENTER, 74, "OK" }
		};
		float tot = 0, x;

		for ( i = 0; i < 5; i++ ) {
			tot += sp[i].w + gap;
		}
		x = ( 640.0f - tot + gap ) / 2;
		for ( i = 0; i < 5; i++ ) {
			k[n].x = x;
			k[n].y = y0 + 4 * ( kh + gap );
			k[n].w = sp[i].w;
			k[n].h = kh;
			k[n].code = sp[i].code;
			Q_strncpyz( k[n].label, sp[i].label, sizeof( k[n].label ) );
			x += sp[i].w + gap;
			n++;
		}
	}
	return n;
}

void CL_VRKeyboardDraw( void ) {
	vrkKey_t k[VRK_KEYS];
	vec4_t panel = { 0.0f, 0.0f, 0.0f, 0.88f }, key = { 0.22f, 0.23f, 0.26f, 1.0f }, hot = { 0.95f, 0.62f, 0.12f, 1.0f },
		   on = { 0.35f, 0.5f, 0.75f, 1.0f }, text = { 1.0f, 1.0f, 1.0f, 1.0f };
	float px = Cvar_VariableValue( "cl_menuAbsX" ), py = Cvar_VariableValue( "cl_menuAbsY" );
	int n = VRK_Layout( k ), i;

	SCR_FillRect( k[0].x - 10, k[0].y - 8, 10 * 49.0f + 17, 5 * 29.0f + 13, panel );
	for ( i = 0; i < n; i++ ) {
		qboolean over = ( px >= k[i].x && px < k[i].x + k[i].w && py >= k[i].y && py < k[i].y + k[i].h ) ? qtrue : qfalse;
		int len = (int)strlen( k[i].label ), size = 14;

		SCR_FillRect( k[i].x, k[i].y, k[i].w, k[i].h, over ? hot : ( k[i].code == VRK_SHIFT && vrkShift ? on : key ) );
		SCR_DrawStringExt( (int)( k[i].x + ( k[i].w - len * size ) / 2 ), (int)( k[i].y + ( k[i].h - size ) / 2 ), size, k[i].label, text, qtrue, qtrue );
	}
}

// A press of the trigger at (x, y), in the menu's 640x480 units: returns qtrue if it was on the keyboard (the click is then not
// for the menu behind it), and sends what the key stands for.
qboolean CL_VRKeyboardClick( float x, float y ) {
	vrkKey_t k[VRK_KEYS];
	int n = VRK_Layout( k ), i;

	if ( x < k[0].x - 10 || x > k[0].x + 10 * 49.0f + 7 || y < k[0].y - 8 || y > k[0].y + 5 * 29.0f + 5 ) {
		return qfalse;
	}
	for ( i = 0; i < n; i++ ) {
		if ( x >= k[i].x && x < k[i].x + k[i].w && y >= k[i].y && y < k[i].y + k[i].h ) {
			switch ( k[i].code ) {
			case VRK_SHIFT:
				vrkShift = !vrkShift;
				break;
			case VRK_MOVE:
				vrkTop = !vrkTop;
				break;
			case VRK_SPACE:
				Com_QueueEvent( 0, SE_CHAR, ' ', 0, 0, NULL );
				break;
			case VRK_BACK:
				Com_QueueEvent( 0, SE_KEY, K_BACKSPACE, qtrue, 0, NULL );
				Com_QueueEvent( 0, SE_KEY, K_BACKSPACE, qfalse, 0, NULL );
				break;
			case VRK_ENTER:
				Com_QueueEvent( 0, SE_KEY, K_ENTER, qtrue, 0, NULL );
				Com_QueueEvent( 0, SE_KEY, K_ENTER, qfalse, 0, NULL );
				break;
			default:
				Com_QueueEvent( 0, SE_CHAR, k[i].code, 0, 0, NULL );
				vrkShift = qfalse;			// one capital at a time
				break;
			}
			return qtrue;
		}
	}
	return qtrue;		// on the panel between the keys: still the keyboard's
}

void SCR_DrawScreenField( stereoFrame_t stereoFrame ) {
	qboolean uiFullscreen;
#ifdef __EMSCRIPTEN__
	qboolean wasmActiveIsolated = qfalse;
#endif

	re.BeginFrame( stereoFrame );

	uiFullscreen = (uivm && VM_Call( uivm, UI_IS_FULLSCREEN ));

	// wide aspect ratio screens need to have the sides cleared
	// unless they are displaying game renderings
	if ( uiFullscreen || clc.state < CA_LOADING ) {
		if ( cls.glconfig.vidWidth * 480 > cls.glconfig.vidHeight * 640 ) {
			re.SetColor( g_color_table[0] );
			re.DrawStretchPic( 0, 0, cls.glconfig.vidWidth, cls.glconfig.vidHeight, 0, 0, 0, 0, cls.whiteShader );
			re.SetColor( NULL );
		}
	}

	// if the menu is going to cover the entire screen, we
	// don't need to render anything under it
#ifdef __EMSCRIPTEN__
	if ( clc.state == CA_ACTIVE && WASM_ACTIVE_RENDER_STAGE != WASM_ACTIVE_RENDER_NORMAL ) {
		SCR_DrawWasmActiveIsolation();
		return;
	}
#endif

	if ( uivm && !uiFullscreen ) {
		switch( clc.state ) {
		default:
			Com_Error( ERR_FATAL, "SCR_DrawScreenField: bad clc.state" );
			break;
		case CA_CINEMATIC:
			SCR_DrawCinematic();
			break;
		case CA_DISCONNECTED:
			// force menu up
			S_StopAllSounds();
			VM_Call( uivm, UI_SET_ACTIVE_MENU, UIMENU_MAIN );
			break;
		case CA_CONNECTING:
		case CA_CHALLENGING:
		case CA_CONNECTED:
			// connecting clients will only show the connection dialog
			// refresh to update the time
			VM_Call( uivm, UI_REFRESH, cls.realtime );
			VM_Call( uivm, UI_DRAW_CONNECT_SCREEN, qfalse );
			break;
//			// Ridah, if the cgame is valid, fall through to there
//			if (!cls.cgameStarted || !com_sv_running->integer) {
//				// connecting clients will only show the connection dialog
//				VM_Call( uivm, UI_DRAW_CONNECT_SCREEN, qfalse );
//				break;
//			}
		case CA_LOADING:
		case CA_PRIMED:
			// draw the game information screen and loading progress
			CL_CGameRendering( stereoFrame );

			// also draw the connection information, so it doesn't
			// flash away too briefly on local or lan games
			//if (!com_sv_running->value || Cvar_VariableIntegerValue("sv_cheats"))	// Ridah, don't draw useless text if not in dev mode
			VM_Call( uivm, UI_REFRESH, cls.realtime );
			VM_Call( uivm, UI_DRAW_CONNECT_SCREEN, qtrue );
			break;
		case CA_ACTIVE:
#ifdef __EMSCRIPTEN__
			if ( WASM_ACTIVE_RENDER_STAGE != WASM_ACTIVE_RENDER_NORMAL ) {
				wasmActiveIsolated = qtrue;
				break;
			}
#endif
			// always supply STEREO_CENTER as vieworg offset is now done by the engine.
			CL_CGameRendering( stereoFrame );
			SCR_ShowPing();
			SCR_DrawDemoRecording();
#ifdef USE_VOIP
			SCR_DrawVoipMeter();
#endif
			SCR_DrawPlayerBoxes();
			SCR_DrawAimAssistOverlay();
			break;
		}
	}

#ifdef __EMSCRIPTEN__
	if ( wasmActiveIsolated ) {
		SCR_DrawWasmActiveIsolation();
		return;
	}
#endif

	// the menu draws next
	if ( Key_GetCatcher( ) & KEYCATCH_UI && uivm ) {
		VM_Call( uivm, UI_REFRESH, cls.realtime );
	}
	if ( cl_vrKeyboard ) {
		CL_VRKeyboardDraw();
	}

#ifdef __ANDROID__
	// on-screen touch controls (phones): only while playing with no menu up
	CL_TouchDraw();
#endif

	// console draws next
	Con_DrawConsole();

	SCR_DrawBuildInfo();

	// debug graph can be drawn on top of anything
	if ( cl_debuggraph->integer || cl_timegraph->integer || cl_debugMove->integer ) {
		SCR_DrawDebugGraph();
	}

	// gamepad debug can be drawn on top of anything too, so it's usable
	// from the main menu (no need to be in-game to test a controller)
	if ( Cvar_VariableIntegerValue( "cl_debugGamepad" ) ) {
		SCR_DrawGamepadDebugOverlay();
	}
}

/*
==================
SCR_UpdateScreen

This is called every frame, and can also be called explicitly to flush
text to the screen.
==================
*/
void SCR_UpdateScreen( void ) {
	static int recursive;

	if ( !scr_initialized ) {
		return;             // not initialized yet
	}

	if ( ++recursive > 2 ) {
		Com_Error( ERR_FATAL, "SCR_UpdateScreen: recursively called" );
	}
	recursive = 1;

	// If there is no VM, there are also no rendering commands issued. Stop the renderer in
	// that case.
	if( uivm || com_dedicated->integer )
	{
		// XXX
		int in_anaglyphMode = Cvar_VariableIntegerValue("r_anaglyphMode");
#ifdef __ANDROID__
		XR_Poll();
		CL_SetPlatformVR( XR_Active() ? qtrue : qfalse );
		if ( XR_Active() ) {
			// VR: the world is drawn once per eye (each with its own EndFrame, since the backend has to
			// run while that eye's target is the one bound); menus and the HUD go to a panel
			static int xrNest;
			qboolean playing = ( clc.state == CA_ACTIVE && cgvm && !( Key_GetCatcher() & KEYCATCH_UI ) ) ? qtrue : qfalse;
			qboolean flat = playing && CL_XRFlat();
			qboolean world = playing && !flat;      // spectating / play of the game: a flat screen, not stereo
			int eye;

			xr_flatWorld = flat;

			if ( xrNest ) {
				// called from inside a frame (the loading screen while cgame starts): draw onto the panel
				// of the frame that is already open
				int outer = xr_pass;
				XR_PassBegin( XR_PASS_MENU );
				SCR_DrawScreenField( STEREO_CENTER );
				re.EndFrame( NULL, NULL );
				XR_PassEnd();
				xr_pass = outer;
				recursive = 1;
				return;
			}

			xrNest = 1;
			XR_FrameBegin( world );
			if ( world && XR_WorldReady() ) {
				for ( eye = 0; eye < 2; eye++ ) {
					XR_PassBegin( XR_PASS_LEFT + eye );
					SCR_DrawScreenField( STEREO_CENTER );
					re.EndFrame( NULL, NULL );
					XR_PassEnd();
				}
			} else {
				XR_PassBegin( XR_PASS_MENU );
				SCR_DrawScreenField( STEREO_CENTER );
				re.EndFrame( NULL, NULL );
				XR_PassEnd();
			}
			XR_FrameEnd();
			xrNest = 0;
			recursive = 0;
			return;
		}
#endif
		// if running in stereo, we need to draw the frame twice
		if ( cls.glconfig.stereoEnabled || in_anaglyphMode) {
			SCR_DrawScreenField( STEREO_LEFT );
			SCR_DrawScreenField( STEREO_RIGHT );
		} else {
			SCR_DrawScreenField( STEREO_CENTER );
		}

		if ( com_speeds->integer ) {
			re.EndFrame( &time_frontend, &time_backend );
		} else {
			re.EndFrame( NULL, NULL );
		}
	}

	recursive = 0;
}
