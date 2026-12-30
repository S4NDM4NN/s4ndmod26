/*
===========================================================================
Copyright (C) 1999-2005 Id Software, Inc.

This file is part of Quake III Arena source code.

Quake III Arena source code is free software; you can redistribute it
and/or modify it under the terms of the GNU General Public License as
published by the Free Software Foundation; either version 2 of the License,
or (at your option) any later version.

Quake III Arena source code is distributed in the hope that it will be
useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Quake III Arena source code; if not, write to the Free Software
Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
===========================================================================
*/

#ifdef USE_LOCAL_HEADERS
#	include "SDL.h"
#else
#	include <SDL.h>
#endif

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#include "../client/client.h"
#include "../sys/sys_local.h"

#ifdef __EMSCRIPTEN__
#include "../sys/wasm_io.h"
#include <emscripten/html5.h>
#endif

#if !SDL_VERSION_ATLEAST(2, 0, 17)
#define KMOD_SCROLL KMOD_RESERVED
#endif

static cvar_t *in_keyboardDebug     = NULL;

static SDL_GameController *gamepad = NULL;
static SDL_Joystick *stick = NULL;
// Optional second device used ONLY for drone-sim flight (an RC radio), so a
// normal gamepad can keep driving menus/look/movement. Chosen by name
// substring (cvar j_drone_device) rather than index, which shifts on replug.
static SDL_Joystick *droneStick = NULL;
static int droneIndex = -1;
// the device index `stick` was opened from, and when IN_Init last ran (see IN_CheckJoystick)
static int stickIndex = -1;
static int joyInitTime;
static int joyInitRetries;
static int joyReopens;
static cvar_t *j_drone_device = NULL;

// default j_drone_device: comma-separated name fragments of common RC
// transmitters that show up as USB joysticks (matched case-insensitively), so
// a radio is picked up with no configuration. VID/PID 1209:4f54 is the
// generic EdgeTX/OpenTX joystick.
#define DRONE_DEVICE_DEFAULT "radiomaster,edgetx,opentx,jumper,frsky,taranis,flysky,tx16s,tx12,boxer,zorro"

static qboolean IN_IsDroneDevice( int index )
{
	const char *name = SDL_JoystickNameForIndex( index );
	const char *list = j_drone_device->string;
	char tok[64];

#if SDL_VERSION_ATLEAST( 2, 0, 6 )
	if ( SDL_JoystickGetDeviceVendor( index ) == 0x1209 && SDL_JoystickGetDeviceProduct( index ) == 0x4f54 )
		return qtrue;
#endif
	if ( !name )
		return qfalse;
	while ( *list )
	{
		int n = 0;
		while ( *list && *list != ',' )
		{
			if ( n < (int)sizeof( tok ) - 1 )
				tok[n++] = *list;
			list++;
		}
		if ( *list == ',' )
			list++;
		tok[n] = '\0';
		if ( n && Q_stristr( name, tok ) )
			return qtrue;
	}
	return qfalse;
}

static qboolean mouseAvailable = qfalse;
static qboolean mouseActive = qfalse;
// Borderless fullscreen with a menu up: the system cursor is hidden but not
// grabbed, so it can leave the window; its motion still drives the menu cursor.
static qboolean mouseFree = qfalse;


static cvar_t *in_mouse             = NULL;
static cvar_t *in_nograb;

static cvar_t *in_joystick          = NULL;
static cvar_t *in_joystickThreshold = NULL;
static cvar_t *in_joystickNo        = NULL;
static cvar_t *in_joystickUseAnalog = NULL;
static cvar_t *in_controllerCursorSpeed = NULL;

#ifdef USE_CONTROLLER
static cvar_t *in_controllerCurve   = NULL;
static cvar_t *in_controllerLeanMod = NULL;
static cvar_t *in_controllerLookExp = NULL;
static cvar_t *in_controllerLookOuter = NULL;

static void IN_InitControllerCvars( void )
{
	// look response curve: output = ((|stick| - deadzone) / (outer - deadzone)) ^ exp.
	// 1 = linear, 2 = a gentle ramp (fine aim near the centre, full speed at
	// the edge). The old fixed cube was so flat in the middle and so steep at the
	// edge that small stick changes near the rim caused big jumps in turn speed.
	if ( !in_controllerLookExp ) {
		in_controllerLookExp = Cvar_Get( "in_controllerLookExp", "2", CVAR_ARCHIVE );
	}

	// stick travel (0..1) at which look reaches full speed: real sticks and
	// their gates often don't reach 1.0, so full speed shouldn't need it
	if ( !in_controllerLookOuter ) {
		in_controllerLookOuter = Cvar_Get( "in_controllerLookOuter", "0.95", CVAR_ARCHIVE );
	}

	if ( !in_controllerCurve ) {
		in_controllerCurve = Cvar_Get( "in_controllerCurve", "1", CVAR_ARCHIVE );
	}

	if ( !in_controllerLeanMod ) {
		in_controllerLeanMod = Cvar_Get( "in_controllerLeanMod", "3", CVAR_ARCHIVE );
	}
}
#endif

static int vidRestartTime = 0;

static int in_eventTime = 0;

static SDL_Window *SDL_window = NULL;

#define CTRL(a) ((a)-'a'+1)

/*
===============
IN_PrintKey
===============
*/
static void IN_PrintKey( const SDL_Keysym *keysym, keyNum_t key, qboolean down )
{
	if( down )
		Com_Printf( "+ " );
	else
		Com_Printf( "  " );

	Com_Printf( "Scancode: 0x%02x(%s) Sym: 0x%02x(%s)",
			keysym->scancode, SDL_GetScancodeName( keysym->scancode ),
			keysym->sym, SDL_GetKeyName( keysym->sym ) );

	if( keysym->mod & KMOD_LSHIFT )   Com_Printf( " KMOD_LSHIFT" );
	if( keysym->mod & KMOD_RSHIFT )   Com_Printf( " KMOD_RSHIFT" );
	if( keysym->mod & KMOD_LCTRL )    Com_Printf( " KMOD_LCTRL" );
	if( keysym->mod & KMOD_RCTRL )    Com_Printf( " KMOD_RCTRL" );
	if( keysym->mod & KMOD_LALT )     Com_Printf( " KMOD_LALT" );
	if( keysym->mod & KMOD_RALT )     Com_Printf( " KMOD_RALT" );
	if( keysym->mod & KMOD_LGUI )     Com_Printf( " KMOD_LGUI" );
	if( keysym->mod & KMOD_RGUI )     Com_Printf( " KMOD_RGUI" );
	if( keysym->mod & KMOD_NUM )      Com_Printf( " KMOD_NUM" );
	if( keysym->mod & KMOD_CAPS )     Com_Printf( " KMOD_CAPS" );
	if( keysym->mod & KMOD_MODE )     Com_Printf( " KMOD_MODE" );
	if( keysym->mod & KMOD_SCROLL )   Com_Printf( " KMOD_SCROLL" );

	Com_Printf( " Q:0x%02x(%s)\n", key, Key_KeynumToString( key, qtrue ) );
}

#define MAX_CONSOLE_KEYS 16

/*
===============
IN_IsConsoleKey

TODO: If the SDL_Scancode situation improves, use it instead of
      both of these methods
===============
*/
static qboolean IN_IsConsoleKey( keyNum_t key, int character )
{
	typedef struct consoleKey_s
	{
		enum
		{
			QUAKE_KEY,
			CHARACTER
		} type;

		union
		{
			keyNum_t key;
			int character;
		} u;
	} consoleKey_t;

	static consoleKey_t consoleKeys[ MAX_CONSOLE_KEYS ];
	static int numConsoleKeys = 0;
	int i;

	// Only parse the variable when it changes
	if( cl_consoleKeys->modified )
	{
		char *text_p, *token;

		cl_consoleKeys->modified = qfalse;
		text_p = cl_consoleKeys->string;
		numConsoleKeys = 0;

		while( numConsoleKeys < MAX_CONSOLE_KEYS )
		{
			consoleKey_t *c = &consoleKeys[ numConsoleKeys ];
			int charCode = 0;

			token = COM_Parse( &text_p );
			if( !token[ 0 ] )
				break;

			charCode = Com_HexStrToInt( token );

			if( charCode > 0 )
			{
				c->type = CHARACTER;
				c->u.character = charCode;
			}
			else
			{
				c->type = QUAKE_KEY;
				c->u.key = Key_StringToKeynum( token );

				// 0 isn't a key
				if( c->u.key <= 0 )
					continue;
			}

			numConsoleKeys++;
		}
	}

	// If the character is the same as the key, prefer the character
	if( key == character )
		key = 0;

	for( i = 0; i < numConsoleKeys; i++ )
	{
		consoleKey_t *c = &consoleKeys[ i ];

		switch( c->type )
		{
			case QUAKE_KEY:
				if( key && c->u.key == key )
					return qtrue;
				break;

			case CHARACTER:
				if( c->u.character == character )
					return qtrue;
				break;
		}
	}

	return qfalse;
}

/*
===============
IN_TranslateSDLToQ3Key
===============
*/
static keyNum_t IN_TranslateSDLToQ3Key( SDL_Keysym *keysym, qboolean down )
{
	keyNum_t key = 0;

	if( keysym->scancode >= SDL_SCANCODE_1 && keysym->scancode <= SDL_SCANCODE_0 )
	{
		// Always map the number keys as such even if they actually map
		// to other characters (eg, "1" is "&" on an AZERTY keyboard).
		// This is required for SDL before 2.0.6, except on Windows
		// which already had this behavior.
		if( keysym->scancode == SDL_SCANCODE_0 )
			key = '0';
		else
			key = '1' + keysym->scancode - SDL_SCANCODE_1;
	}
	else if( keysym->sym >= SDLK_SPACE && keysym->sym < SDLK_DELETE )
	{
		// These happen to match the ASCII chars
		key = (int)keysym->sym;
	}
	else
	{
		switch( keysym->sym )
		{
			case SDLK_PAGEUP:       key = K_PGUP;          break;
			case SDLK_KP_9:         key = K_KP_PGUP;       break;
			case SDLK_PAGEDOWN:     key = K_PGDN;          break;
			case SDLK_KP_3:         key = K_KP_PGDN;       break;
			case SDLK_KP_7:         key = K_KP_HOME;       break;
			case SDLK_HOME:         key = K_HOME;          break;
			case SDLK_KP_1:         key = K_KP_END;        break;
			case SDLK_END:          key = K_END;           break;
			case SDLK_KP_4:         key = K_KP_LEFTARROW;  break;
			case SDLK_LEFT:         key = K_LEFTARROW;     break;
			case SDLK_KP_6:         key = K_KP_RIGHTARROW; break;
			case SDLK_RIGHT:        key = K_RIGHTARROW;    break;
			case SDLK_KP_2:         key = K_KP_DOWNARROW;  break;
			case SDLK_DOWN:         key = K_DOWNARROW;     break;
			case SDLK_KP_8:         key = K_KP_UPARROW;    break;
			case SDLK_UP:           key = K_UPARROW;       break;
			case SDLK_ESCAPE:       key = K_ESCAPE;        break;
			case SDLK_KP_ENTER:     key = K_KP_ENTER;      break;
			case SDLK_RETURN:       key = K_ENTER;         break;
			case SDLK_TAB:          key = K_TAB;           break;
			case SDLK_F1:           key = K_F1;            break;
			case SDLK_F2:           key = K_F2;            break;
			case SDLK_F3:           key = K_F3;            break;
			case SDLK_F4:           key = K_F4;            break;
			case SDLK_F5:           key = K_F5;            break;
			case SDLK_F6:           key = K_F6;            break;
			case SDLK_F7:           key = K_F7;            break;
			case SDLK_F8:           key = K_F8;            break;
			case SDLK_F9:           key = K_F9;            break;
			case SDLK_F10:          key = K_F10;           break;
			case SDLK_F11:          key = K_F11;           break;
			case SDLK_F12:          key = K_F12;           break;
			case SDLK_F13:          key = K_F13;           break;
			case SDLK_F14:          key = K_F14;           break;
			case SDLK_F15:          key = K_F15;           break;

			case SDLK_BACKSPACE:    key = K_BACKSPACE;     break;
			case SDLK_KP_PERIOD:    key = K_KP_DEL;        break;
			case SDLK_DELETE:       key = K_DEL;           break;
			case SDLK_PAUSE:        key = K_PAUSE;         break;

			case SDLK_LSHIFT:
			case SDLK_RSHIFT:       key = K_SHIFT;         break;

			case SDLK_LCTRL:
			case SDLK_RCTRL:        key = K_CTRL;          break;

#ifdef __APPLE__
			case SDLK_RGUI:
			case SDLK_LGUI:         key = K_COMMAND;       break;
#else
			case SDLK_RGUI:
			case SDLK_LGUI:         key = K_SUPER;         break;
#endif

			case SDLK_RALT:
			case SDLK_LALT:         key = K_ALT;           break;

			case SDLK_KP_5:         key = K_KP_5;          break;
			case SDLK_INSERT:       key = K_INS;           break;
			case SDLK_KP_0:         key = K_KP_INS;        break;
			case SDLK_KP_MULTIPLY:  key = K_KP_STAR;       break;
			case SDLK_KP_PLUS:      key = K_KP_PLUS;       break;
			case SDLK_KP_MINUS:     key = K_KP_MINUS;      break;
			case SDLK_KP_DIVIDE:    key = K_KP_SLASH;      break;

			case SDLK_MODE:         key = K_MODE;          break;
			case SDLK_HELP:         key = K_HELP;          break;
			case SDLK_PRINTSCREEN:  key = K_PRINT;         break;
			case SDLK_SYSREQ:       key = K_SYSREQ;        break;
			case SDLK_MENU:         key = K_MENU;          break;
			case SDLK_APPLICATION:	key = K_MENU;          break;
			case SDLK_POWER:        key = K_POWER;         break;
			case SDLK_UNDO:         key = K_UNDO;          break;
			case SDLK_SCROLLLOCK:   key = K_SCROLLOCK;     break;
			case SDLK_NUMLOCKCLEAR: key = K_KP_NUMLOCK;    break;
			case SDLK_CAPSLOCK:     key = K_CAPSLOCK;      break;

			default:
				if( !( keysym->sym & SDLK_SCANCODE_MASK ) && keysym->scancode <= 95 )
				{
					// Map Unicode characters to 95 world keys using the key's scan code.
					// FIXME: There aren't enough world keys to cover all the scancodes.
					// Maybe create a map of scancode to quake key at start up and on
					// key map change; allocate world key numbers as needed similar
					// to SDL 1.2.
					key = K_WORLD_0 + (int)keysym->scancode;
				}
				break;
		}
	}

	if( in_keyboardDebug->integer )
		IN_PrintKey( keysym, key, down );

	if( IN_IsConsoleKey( key, 0 ) )
	{
		// Console keys can't be bound or generate characters
		key = K_CONSOLE;
	}

	return key;
}

/*
===============
IN_GobbleMotionEvents
===============
*/
static void IN_GobbleMotionEvents( void )
{
	SDL_Event dummy[ 1 ];
	int val = 0;

	// Gobble any mouse motion events
	SDL_PumpEvents( );
	while( ( val = SDL_PeepEvents( dummy, 1, SDL_GETEVENT,
		SDL_MOUSEMOTION, SDL_MOUSEMOTION ) ) > 0 ) { }

	if ( val < 0 )
		Com_Printf( "IN_GobbleMotionEvents failed: %s\n", SDL_GetError( ) );
}

/*
===============
IN_UpdateMenuCursor

While mouseFree, the menus follow the OS pointer exactly.  The pointer is
converted to 640x480 menu units (with the same uniform scale and centring bias
the UI and cgame use for widescreen) and published in cl_menuAbsX/Y; with
cl_menuAbs set, UI_MOUSE_EVENT / CG_MouseEvent place the cursor there and
ignore the deltas, so it can't drift from the pointer.
===============
*/
static void IN_UpdateMenuCursor( qboolean force )
{
	static int lastX = -1, lastY = -1;
	int px, py;
	float sx, sy, bias = 0.0f;

	if( !( SDL_GetWindowFlags( SDL_window ) & SDL_WINDOW_MOUSE_FOCUS ) )
		return;

	SDL_GetMouseState( &px, &py );
	if( !force && px == lastX && py == lastY )
		return;
	lastX = px;
	lastY = py;

	sx = cls.glconfig.vidWidth / 640.0f;
	sy = cls.glconfig.vidHeight / 480.0f;
	if( sx > sy )
	{
		sx = sy;
		bias = 0.5f * ( cls.glconfig.vidWidth - 640.0f * sx );
	}
	if( sx <= 0.0f || sy <= 0.0f )
		return;

	Cvar_SetValue( "cl_menuAbsX", ( px - bias ) / sx );
	Cvar_SetValue( "cl_menuAbsY", py / sy );
	Com_QueueEvent( in_eventTime, SE_MOUSE, 0, 0, 0, NULL );
}

#ifdef __ANDROID__
/*
===============
IN_SetMenuCursorPx

Android: a finger (the Quest controller's trigger on a 2D panel) places the menu cursor at a pixel
position.  Same conversion as IN_UpdateMenuCursor, which reads the OS mouse that touch no longer drives.
===============
*/
static void IN_SetMenuCursorPx( int px, int py )
{
	float sx, sy, bias = 0.0f;

	sx = cls.glconfig.vidWidth / 640.0f;
	sy = cls.glconfig.vidHeight / 480.0f;
	if( sx > sy )
	{
		sx = sy;
		bias = 0.5f * ( cls.glconfig.vidWidth - 640.0f * sx );
	}
	if( sx <= 0.0f || sy <= 0.0f )
		return;

	Cvar_SetValue( "cl_menuAbsX", ( px - bias ) / sx );
	Cvar_SetValue( "cl_menuAbsY", py / sy );
	Com_QueueEvent( in_eventTime, SE_MOUSE, 0, 0, 0, NULL );
}
#endif

/*
===============
IN_MoveMenuCursor

The controller's virtual cursor while mouseFree: the menus only read the absolute position in
cl_menuAbsX/Y then (relative motion is ignored so the cursor cannot drift from the OS pointer), so the
right stick moves that position instead.  Whichever moved last wins: IN_UpdateMenuCursor only takes
the OS pointer again when the pointer itself moves.
===============
*/
static void IN_MoveMenuCursor( int dx, int dy )
{
	float sx, sy, extra = 0.0f, x, y;

	sx = cls.glconfig.vidWidth / 640.0f;
	sy = cls.glconfig.vidHeight / 480.0f;
	if( sx <= 0.0f || sy <= 0.0f )
		return;
	if( sx > sy )
		extra = 0.5f * ( cls.glconfig.vidWidth - 640.0f * sy ) / sy;	// side bars, in menu units

	x = Com_Clamp( -extra, 640.0f + extra, Cvar_VariableValue( "cl_menuAbsX" ) + dx );
	y = Com_Clamp( 0.0f, 480.0f, Cvar_VariableValue( "cl_menuAbsY" ) + dy );
	Cvar_SetValue( "cl_menuAbsX", x );
	Cvar_SetValue( "cl_menuAbsY", y );
	Com_QueueEvent( in_eventTime, SE_MOUSE, 0, 0, 0, NULL );
}

/*
===============
IN_ActivateMouse
===============
*/
static void IN_ActivateMouse( qboolean isFullscreen )
{
	if (!mouseAvailable || !SDL_WasInit( SDL_INIT_VIDEO ) )
		return;

	if( !mouseActive )
	{
#ifdef __EMSCRIPTEN__
		// Relative mouse mode already set. Capture the cursor when possible.
		wasm_capture_mouse();
#else
		SDL_SetRelativeMouseMode( SDL_TRUE );
		SDL_SetWindowGrab( SDL_window, SDL_TRUE );
#endif

		IN_GobbleMotionEvents( );
	}

	// in_nograb makes no sense in fullscreen mode
	if( !isFullscreen )
	{
		if( in_nograb->modified || !mouseActive )
		{
#ifndef __EMSCRIPTEN__
			if( in_nograb->integer ) {
				SDL_SetRelativeMouseMode( SDL_FALSE );
				SDL_SetWindowGrab( SDL_window, SDL_FALSE );
			} else {
				SDL_SetRelativeMouseMode( SDL_TRUE );
				SDL_SetWindowGrab( SDL_window, SDL_TRUE );
			}
#endif

			in_nograb->modified = qfalse;
		}
	}

	mouseActive = qtrue;
}

/*
===============
IN_DeactivateMouse
===============
*/
static void IN_DeactivateMouse( qboolean isFullscreen )
{
	if( !SDL_WasInit( SDL_INIT_VIDEO ) )
		return;

	// Always show the cursor when the mouse is disabled,
	// but not when fullscreen
	if( !isFullscreen )
		SDL_ShowCursor( SDL_TRUE );

	if( !mouseAvailable )
		return;

	if( mouseActive )
	{
		IN_GobbleMotionEvents( );

#ifndef __EMSCRIPTEN__
		SDL_SetWindowGrab( SDL_window, SDL_FALSE );
		SDL_SetRelativeMouseMode( SDL_FALSE );

		// Don't warp the mouse unless the cursor is within the window
		if( SDL_GetWindowFlags( SDL_window ) & SDL_WINDOW_MOUSE_FOCUS )
			SDL_WarpMouseInWindow( SDL_window, cls.glconfig.vidWidth / 2, cls.glconfig.vidHeight / 2 );
#endif

		mouseActive = qfalse;
	}
}

// We translate axes movement into keypresses
static int joy_keys[16] = {
	K_LEFTARROW, K_RIGHTARROW,
	K_UPARROW, K_DOWNARROW,
	K_JOY17, K_JOY18,
	K_JOY19, K_JOY20,
	K_JOY21, K_JOY22,
	K_JOY23, K_JOY24,
	K_JOY25, K_JOY26,
	K_JOY27, K_JOY28
};

// translate hat events into keypresses
// the 4 highest buttons are used for the first hat ...
static int hat_keys[16] = {
	K_JOY29, K_JOY30,
	K_JOY31, K_JOY32,
	K_JOY25, K_JOY26,
	K_JOY27, K_JOY28,
	K_JOY21, K_JOY22,
	K_JOY23, K_JOY24,
	K_JOY17, K_JOY18,
	K_JOY19, K_JOY20
};


struct
{
	qboolean buttons[SDL_CONTROLLER_BUTTON_MAX + 1]; // +1 because old max was 16, current SDL_CONTROLLER_BUTTON_MAX is 15
	unsigned int oldaxes;
	int oldaaxes[MAX_JOYSTICK_AXIS];
	unsigned int oldhats;
} stick_state;


/*
===============
IN_InitJoystick
===============
*/
static void IN_InitJoystick( void )
{
	int i = 0;
	int total = 0;
	int mainNo;
	char buf[16384] = "";

	if (gamepad)
		SDL_GameControllerClose(gamepad);

	if (stick != NULL)
		SDL_JoystickClose(stick);

	if (droneStick != NULL)
		SDL_JoystickClose(droneStick);

	stick = NULL;
	droneStick = NULL;
	droneIndex = -1;
	stickIndex = -1;
	gamepad = NULL;
	memset(&stick_state, '\0', sizeof (stick_state));

	// SDL 2.0.4 requires SDL_INIT_JOYSTICK to be initialized separately from
	// SDL_INIT_GAMECONTROLLER for SDL_JoystickOpen() to work correctly,
	// despite https://wiki.libsdl.org/SDL_Init (retrieved 2016-08-16)
	// indicating SDL_INIT_JOYSTICK should be initialized automatically.
	if (!SDL_WasInit(SDL_INIT_JOYSTICK))
	{
		Com_DPrintf("Calling SDL_Init(SDL_INIT_JOYSTICK)...\n");
		if (SDL_Init(SDL_INIT_JOYSTICK) != 0)
		{
			Com_DPrintf("SDL_Init(SDL_INIT_JOYSTICK) failed: %s\n", SDL_GetError());
			return;
		}
		Com_DPrintf("SDL_Init(SDL_INIT_JOYSTICK) passed.\n");
	}

	if (!SDL_WasInit(SDL_INIT_GAMECONTROLLER))
	{
		Com_DPrintf("Calling SDL_Init(SDL_INIT_GAMECONTROLLER)...\n");
		if (SDL_Init(SDL_INIT_GAMECONTROLLER) != 0)
		{
			Com_DPrintf("SDL_Init(SDL_INIT_GAMECONTROLLER) failed: %s\n", SDL_GetError());
			return;
		}
		Com_DPrintf("SDL_Init(SDL_INIT_GAMECONTROLLER) passed.\n");
	}

	total = SDL_NumJoysticks();
	if ( total )
		Com_Printf("%d possible joysticks\n", total);

	// Print list and build cvar to allow ui to select joystick.
	for (i = 0; i < total; i++)
	{
		Q_strcat(buf, sizeof(buf), SDL_JoystickNameForIndex(i));
		Q_strcat(buf, sizeof(buf), "\n");
	}

	Cvar_Get( "in_availableJoysticks", "", CVAR_ROM );

	// Update cvar on in_restart or controller add/remove.
	Cvar_Set( "in_availableJoysticks", buf );

	// the drone radio, if one is named: opened as a plain raw joystick (flight
	// reads raw axes), independent of the gamepad opened below
	j_drone_device = Cvar_Get( "j_drone_device", DRONE_DEVICE_DEFAULT, CVAR_ARCHIVE );
	for (i = 0; i < total; i++)
	{
		if ( IN_IsDroneDevice( i ) )
		{
			droneStick = SDL_JoystickOpen(i);
			if ( droneStick )
			{
				droneIndex = i;
				Com_Printf( "Drone controller: %s (joystick %d)\n", SDL_JoystickNameForIndex(i), i );
			}
			break;
		}
	}

	if( !in_joystick->integer ) {
		Com_DPrintf( "Joystick is not active.\n" );
		SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
		return;
	}

	in_joystickNo = Cvar_Get( "in_joystickNo", "0", CVAR_ARCHIVE );
	if( in_joystickNo->integer < 0 || in_joystickNo->integer >= total )
		Cvar_Set( "in_joystickNo", "0" );

	in_joystickUseAnalog = Cvar_Get( "in_joystickUseAnalog", "1", CVAR_ARCHIVE );

	// the gamepad is in_joystickNo, unless that is the drone radio: then use
	// the first other device (if any), so plugging in a radio never steals
	// the gamepad's slot
	mainNo = in_joystickNo->integer;
	if ( droneStick && mainNo == droneIndex )
	{
		for (i = 0; i < total; i++)
		{
			if ( i != droneIndex )
				break;
		}
		if ( i >= total )
		{
			Com_Printf( "Only the drone controller is connected; no gamepad\n" );
			return;
		}
		mainNo = i;
	}

	stick = SDL_JoystickOpen( mainNo );

	if (stick == NULL) {
		Com_DPrintf( "No joystick opened: %s\n", SDL_GetError() );
		return;
	}
	stickIndex = mainNo;

#ifdef __EMSCRIPTEN__
	// Emscripten's SDL2 port builds each browser gamepad's GUID from raw
	// bytes of its name string (see EMSCRIPTEN_JoystickGetDeviceGUID in
	// SDL's joystick/emscripten/SDL_sysjoystick.c) rather than any real
	// vendor/product identity. That's not just "no match" - it can
	// actively collide with an unrelated, real entry in SDL's built-in
	// gamecontrollerdb whose GUID happens to start with the same bytes
	// (e.g. a browser reporting a pad's name starting "PowerA..." can
	// land on some other, real "PowerA"-named controller's DB entry that
	// expects a totally different raw shape - a D-pad hat and 6 axes
	// where this device only ever reports 4). SDL always prefers an
	// exact GUID match over a "default" fallback mapping, so a
	// mismatched collision like that silently wins and produces garbage
	// (out-of-range axis reads clamp to a stuck mid-scale value) even
	// though a correct mapping was registered.
	//
	// The fix: register our mapping under this stick's own actual
	// (however synthetic/buggy) GUID, not just under a "default"
	// fallback, so it's an exact match too and can't lose to a
	// coincidental collision. We build it from what SDL_Joystick itself
	// already reports for the shape (axis/button count) rather than
	// assuming everyone matches the plain W3C "Standard Gamepad" layout
	// (4 axes, triggers on buttons 6/7) - some browser/OS/driver
	// combinations instead pass through the raw HID report unmapped (6
	// axes, triggers living at axis slots 2 and 5), which is the same
	// "raw Xbox 360 pad" layout SDL's own gamecontrollerdb hardcodes for
	// native Linux, just not reachable here since that's gated to
	// __LINUX__, not __EMSCRIPTEN__.
	{
		SDL_JoystickGUID guid = SDL_JoystickGetGUID( stick );
		char guidStr[64];
		char fullMapping[512];
		const char *shape = ( SDL_JoystickNumAxes( stick ) >= 6 )
			? "leftx:a0,lefty:a1,lefttrigger:a2,rightx:a3,righty:a4,righttrigger:a5,"
			  "a:b0,b:b1,x:b2,y:b3,leftshoulder:b4,rightshoulder:b5,"
			  "back:b6,start:b7,guide:b8,leftstick:b9,rightstick:b10,"
			  "dpleft:b11,dpright:b12,dpup:b13,dpdown:b14,"
			: "leftx:a0,lefty:a1,rightx:a2,righty:a3,"
			  "a:b0,b:b1,x:b2,y:b3,leftshoulder:b4,rightshoulder:b5,"
			  "lefttrigger:b6,righttrigger:b7,back:b8,start:b9,"
			  "leftstick:b10,rightstick:b11,"
			  "dpup:b12,dpdown:b13,dpleft:b14,dpright:b15,guide:b16,";
		// NOTE: this shape puts a RadioMaster-style radio's throttle axis
		// (raw a2) on the SDL_CONTROLLER_AXIS_TRIGGERLEFT slot, which reads
		// back completely flat through SDL_GameControllerGetAxis in this
		// browser/SDL2 combination (confirmed empirically). That's fine for
		// this file's own purposes - the KEYCATCH_UI menu-cursor block a
		// little below reads SDL_GameController's RIGHTX/RIGHTY directly,
		// and IN_GetRawGamepadAxis (used by drone-sim flight control and
		// its /dronecal calibration) reads the raw SDL_Joystick axis
		// directly - neither depends on the trigger slots working. Do NOT
		// "fix" this by moving such a throttle onto rightx/righty instead:
		// that was tried, and it made the throttle also drag the menu
		// cursor around (and click through menu items) any time a menu had
		// UI focus, since those two slots are what that cursor code reads.

		SDL_JoystickGetGUIDString( guid, guidStr, sizeof( guidStr ) );

		// registered under the stick's own actual GUID: an exact match,
		// so it can't lose to an unrelated built-in DB collision
		Com_sprintf( fullMapping, sizeof( fullMapping ), "%s,Browser Gamepad,%s", guidStr, shape );
		SDL_GameControllerAddMapping( fullMapping );

		// also registered under the literal "default" GUID, as a fallback
		// for a device whose synthesized GUID genuinely matches nothing
		Com_sprintf( fullMapping, sizeof( fullMapping ), "default,Browser Gamepad,%s", shape );
		SDL_GameControllerAddMapping( fullMapping );
	}
#endif

	if (SDL_IsGameController(mainNo))
		gamepad = SDL_GameControllerOpen(mainNo);

	Com_DPrintf( "Joystick %d opened\n", in_joystickNo->integer );
	Com_DPrintf( "Name:       %s\n", SDL_JoystickNameForIndex(in_joystickNo->integer) );
	Com_DPrintf( "Axes:       %d\n", SDL_JoystickNumAxes(stick) );
	Com_DPrintf( "Hats:       %d\n", SDL_JoystickNumHats(stick) );
	Com_DPrintf( "Buttons:    %d\n", SDL_JoystickNumButtons(stick) );
	Com_DPrintf( "Balls:      %d\n", SDL_JoystickNumBalls(stick) );
	Com_DPrintf( "Use Analog: %s\n", in_joystickUseAnalog->integer ? "Yes" : "No" );
	Com_DPrintf( "Is gamepad: %s\n", gamepad ? "Yes" : "No" );

#ifdef USE_CONTROLLER
	IN_InitControllerCvars();
#endif

	SDL_JoystickEventState(SDL_QUERY);
	SDL_GameControllerEventState(SDL_QUERY);
}

/*
===============
IN_ShutdownJoystick
===============
*/
static void IN_ShutdownJoystick( void )
{
	if ( !SDL_WasInit( SDL_INIT_GAMECONTROLLER ) )
		return;

	if ( !SDL_WasInit( SDL_INIT_JOYSTICK ) )
		return;

	if (gamepad)
	{
		SDL_GameControllerClose(gamepad);
		gamepad = NULL;
	}

	if (stick)
	{
		SDL_JoystickClose(stick);
		stick = NULL;
	}

	if (droneStick)
	{
		SDL_JoystickClose(droneStick);
		droneStick = NULL;
		droneIndex = -1;
	}

	SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
	SDL_QuitSubSystem(SDL_INIT_JOYSTICK);
}

/*
===============
IN_CheckJoystick

A controller that is plugged in must work from the start, without "in_restart" (or "exec
controller.cfg", which ends with one).  On Windows SDL can list a controller only a moment after
the joystick subsystem starts (HIDAPI/RawInput devices), or open it first as a plain joystick before
it knows it is a game controller; either way the pad stayed dead until an in_restart.  So while
in_joystick is on and no game controller is open, once a second: open it again when SDL now lists
one we have not opened (or the device we opened has become a game controller), and during the first
10 s after IN_Init, when SDL lists no device at all, restart the joystick subsystem (what in_restart
does) up to 3 times.  Plugging a pad in later is handled by the device-added events.
===============
*/
static void IN_CheckJoystick( void )
{
	static int nextCheck;
	int now, total, others;

	if ( gamepad )
		joyReopens = 0;
	if ( !in_joystick || !in_joystick->integer || gamepad || joyReopens >= 5 )
		return;

	now = Sys_Milliseconds( );
	if ( now - nextCheck < 0 )
		return;
	nextCheck = now + 1000;

	if ( !SDL_WasInit( SDL_INIT_JOYSTICK ) || !SDL_WasInit( SDL_INIT_GAMECONTROLLER ) )
		return;

	total = SDL_NumJoysticks( );
	others = total - ( droneStick ? 1 : 0 );

	if ( ( !stick && others > 0 ) || ( stick && stickIndex >= 0 && stickIndex < total && SDL_IsGameController( stickIndex ) ) )
	{
		// (gives up after 5 tries that open no game controller; a device added or removed, or an
		// in_restart, starts counting again)
		joyReopens++;
		Com_DPrintf( "Controller listed but not open, opening it (%d)\n", joyReopens );
		IN_InitJoystick( );
		return;
	}

#ifndef __EMSCRIPTEN__
	// (a browser lists a pad only after its first button press, so there is nothing to retry there)
	if ( total == 0 && now - joyInitTime < 10000 && joyInitRetries < 3 )
	{
		joyInitRetries++;
		Com_DPrintf( "No controller listed yet, restarting the joystick subsystem (%d)\n", joyInitRetries );
		IN_ShutdownJoystick( );
		IN_InitJoystick( );
	}
#endif
}


static qboolean KeyToAxisAndSign(int keynum, int *outAxis, int *outSign)
{
	char *bind;

	if (!keynum)
		return qfalse;

	bind = Key_GetBinding(keynum);

	if (!bind || *bind != '+')
		return qfalse;

	*outSign = 0;

	if (Q_stricmp(bind, "+forward") == 0)
	{
		*outAxis = j_forward_axis->integer;
		*outSign = j_forward->value > 0.0f ? 1 : -1;
	}
	else if (Q_stricmp(bind, "+back") == 0)
	{
		*outAxis = j_forward_axis->integer;
		*outSign = j_forward->value > 0.0f ? -1 : 1;
	}
	else if (Q_stricmp(bind, "+moveleft") == 0)
	{
		*outAxis = j_side_axis->integer;
		*outSign = j_side->value > 0.0f ? -1 : 1;
	}
	else if (Q_stricmp(bind, "+moveright") == 0)
	{
		*outAxis = j_side_axis->integer;
		*outSign = j_side->value > 0.0f ? 1 : -1;
	}
	else if (Q_stricmp(bind, "+lookup") == 0)
	{
		*outAxis = j_pitch_axis->integer;
		*outSign = j_pitch->value > 0.0f ? -1 : 1;
	}
	else if (Q_stricmp(bind, "+lookdown") == 0)
	{
		*outAxis = j_pitch_axis->integer;
		*outSign = j_pitch->value > 0.0f ? 1 : -1;
	}
	else if (Q_stricmp(bind, "+left") == 0)
	{
		*outAxis = j_yaw_axis->integer;
		*outSign = j_yaw->value > 0.0f ? 1 : -1;
	}
	else if (Q_stricmp(bind, "+right") == 0)
	{
		*outAxis = j_yaw_axis->integer;
		*outSign = j_yaw->value > 0.0f ? -1 : 1;
	}
	else if (Q_stricmp(bind, "+moveup") == 0)
	{
		*outAxis = j_up_axis->integer;
		*outSign = j_up->value > 0.0f ? 1 : -1;
	}
	else if (Q_stricmp(bind, "+movedown") == 0)
	{
		*outAxis = j_up_axis->integer;
		*outSign = j_up->value > 0.0f ? -1 : 1;
	}

	return *outSign != 0;
}

#ifdef __ANDROID__
#include "sdl_xr.h"
#endif

/*
===============
IN_PadButton / IN_PadAxis

The gamepad state the engine reads.  In VR (Android) the Touch controllers stand in for a gamepad.
===============
*/
static int IN_PadButton( int button )
{
#ifdef __ANDROID__
	if( XR_Active( ) )
		return XR_PadButton( button );
#endif
	return SDL_GameControllerGetButton( gamepad, (SDL_GameControllerButton)button );
}

static int IN_PadAxis( int axis )
{
#ifdef __ANDROID__
	if( XR_Active( ) )
	{
		// in menus the laser pointer clicks; the trigger must not also act as the +attack key
		if( mouseFree && ( axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT ) )
			return 0;
		return XR_PadAxis( axis );
	}
#endif
	return SDL_GameControllerGetAxis( gamepad, (SDL_GameControllerAxis)axis );
}

/*
===============
IN_GamepadMove
===============
*/
static void IN_GamepadMove( void )
{
	int i;
	int translatedAxes[MAX_JOYSTICK_AXIS];
	qboolean translatedAxesSet[MAX_JOYSTICK_AXIS];

	SDL_GameControllerUpdate();

	// check buttons
	for (i = 0; i < SDL_CONTROLLER_BUTTON_MAX; i++)
	{
		qboolean pressed = IN_PadButton( SDL_CONTROLLER_BUTTON_A + i );
		if (pressed != stick_state.buttons[i])
		{
			CL_NoteInput( CL_INPUT_PAD );
#if SDL_VERSION_ATLEAST( 2, 0, 14 )
			if ( i >= SDL_CONTROLLER_BUTTON_MISC1 ) {
				Com_QueueEvent(in_eventTime, SE_KEY, K_PAD0_MISC1 + i - SDL_CONTROLLER_BUTTON_MISC1, pressed, 0, NULL);
			} else
#endif
			{
				Com_QueueEvent(in_eventTime, SE_KEY, K_PAD0_A + i, pressed, 0, NULL);
			}
			stick_state.buttons[i] = pressed;
		}
	}

	// Drive a virtual mouse cursor from the right stick while a menu has
	// input focus - Limbo (mod/main/ui_mp/wm_limbo.menu) is really just
	// another ui.qvm menu, so this covers it too, and it's the only way
	// to actually select anything there: Limbo sets cl_bypassMouseInput
	// to bypass every non-mouse key straight to gameplay binds instead of
	// the UI, so D-pad/K_ENTER-style navigation can't reach it, but real
	// mouse motion/clicks still do (see CL_MouseEvent/CL_KeyDownEvent in
	// cl_keys.c and cl_input.c). CL_MouseEvent already branches on
	// Key_GetCatcher() itself - UI_MOUSE_EVENT when KEYCATCH_UI is set,
	// straight into view-angle turning otherwise - so gating on that one
	// check is enough to guarantee this can never be confused with
	// normal look control during actual gameplay.
	// Never while flying the drone: an RC radio's non-centering throttle or
	// off-center sticks land on the RIGHTX/RIGHTY slots and would pin the
	// virtual cursor against a screen edge for as long as the lever sits there.
	if ( ( Key_GetCatcher() & KEYCATCH_UI ) && !CL_VsayMenuOpen() && !( cl.snap.valid && cl.snap.ps.pm_type == PM_DRONE ) )
	{
		float rx = (float)IN_PadAxis( SDL_CONTROLLER_AXIS_RIGHTX ) / 32767.0f;
		float ry = (float)IN_PadAxis( SDL_CONTROLLER_AXIS_RIGHTY ) / 32767.0f;
		float deadzone = 0.20f;
		float mag = sqrtf( rx * rx + ry * ry );

		if ( mag > deadzone )
		{
			// Rescale so movement ramps up from the deadzone edge instead
			// of jumping straight to full speed, and square that ramp
			// (not just scale it linearly) so small tilts move the
			// cursor slowly - fine enough to land on a single row in a
			// scrollable list, or one of Limbo's smaller icons - while
			// a full tilt still crosses the whole screen quickly. A
			// linear ramp was hard to hold steady on anything narrower
			// than a full-width button; this trades a little top-end
			// speed for a lot more control near the middle of the range.
			float scale = ( mag - deadzone ) / ( 1.0f - deadzone );
			float speed = in_controllerCursorSpeed ? in_controllerCursorSpeed->value : 18.0f;
			int dx = (int)( rx / mag * scale * scale * speed );
			int dy = (int)( ry / mag * scale * scale * speed );

			if ( ( dx || dy ) && mouseFree )
				IN_MoveMenuCursor( dx, dy );
			else if ( dx || dy )
				CL_MouseEvent( dx, dy, in_eventTime );
		}
	}

#ifdef USE_CONTROLLER
	int leanButton = 3;
	qboolean leanModifier;

	IN_InitControllerCvars();
	if ( in_controllerLeanMod ) {
		leanButton = Com_Clamp( 0, SDL_CONTROLLER_BUTTON_MAX - 1, in_controllerLeanMod->integer );
	}

	leanModifier = stick_state.buttons[leanButton];
#endif

	// must defer translated axes until all real axes are processed
	// must be done this way to prevent a later mapped axis from zeroing out a previous one
	if (in_joystickUseAnalog->integer)
	{
		for (i = 0; i < MAX_JOYSTICK_AXIS; i++)
		{
			translatedAxes[i] = 0;
			translatedAxesSet[i] = qfalse;
		}
	}

#ifdef USE_CONTROLLER
	// Look (yaw/pitch, right stick) needs its deadzone and curve applied to
	// the X/Y pair as a single 2D vector, not to each axis independently -
	// per-axis shaping (like the rest of this loop still does, and how
	// this used to work for look too) gives a *square* deadzone instead of
	// a circular one, since a diagonal tilt can have each individual axis
	// sitting below threshold while the combined vector is well past it,
	// and cubing X and Y separately then recombining isn't the same curve
	// as cubing the vector's magnitude - it warps the direction of a
	// diagonal tilt away from where the stick is actually pointing. Both
	// distortions land hardest exactly on fine diagonal aim corrections,
	// which is what prompted this. Computed once here, consumed by the
	// yaw/pitch iterations of the loop below instead of their own
	// per-axis f.
	float lookShapedYaw = 0.0f, lookShapedPitch = 0.0f;
	{
		float yawRaw   = (float)IN_PadAxis( SDL_CONTROLLER_AXIS_LEFTX + j_yaw_axis->integer )   / 32767.0f;
		float pitchRaw = (float)IN_PadAxis( SDL_CONTROLLER_AXIS_LEFTX + j_pitch_axis->integer ) / 32767.0f;
		float lookMag = sqrtf( yawRaw * yawRaw + pitchRaw * pitchRaw );

		if ( lookMag > in_joystickThreshold->value )
		{
			float outer = Com_Clamp( in_joystickThreshold->value + 0.05f, 1.0f, in_controllerLookOuter->value );
			float exp = Com_Clamp( 1.0f, 4.0f, in_controllerLookExp->value );
			float scale = ( lookMag - in_joystickThreshold->value ) / ( outer - in_joystickThreshold->value );
			if ( scale > 1.0f )
				scale = 1.0f; // a square physical stick range can report a corner magnitude > 1.0
			scale = powf( scale, exp );
			lookShapedYaw   = ( yawRaw / lookMag ) * scale;
			lookShapedPitch = ( pitchRaw / lookMag ) * scale;
		}
	}
#endif

	// check axes
	for (i = 0; i < SDL_CONTROLLER_AXIS_MAX; i++)
	{
		int axis = IN_PadAxis( SDL_CONTROLLER_AXIS_LEFTX + i );
		int oldAxis = stick_state.oldaaxes[i];

		if ( abs( axis ) > 12000 ) {
			CL_NoteInput( CL_INPUT_PAD );
		}

		// Smoothly ramp from dead zone to maximum value
		float f = ((float)abs(axis) / 32767.0f - in_joystickThreshold->value) / (1.0f - in_joystickThreshold->value);

		if (f < 0.0f)
			f = 0.0f;

#ifdef USE_CONTROLLER
		if (in_controllerCurve->integer >= 1 && i < 4) {
			// Movement (left stick) keeps the existing per-axis quadratic
			// ramp - direction there is more binary and doesn't need the
			// same fine-adjustment range aim does, so no reason to make it
			// feel less snappy. Look (yaw/pitch) is handled as a 2D vector
			// above instead (lookShapedYaw/lookShapedPitch) rather than
			// per-axis here - see that comment for why.
			if ( i != j_yaw_axis->integer && i != j_pitch_axis->integer ) {
				f = f * f;
			}
		}
#endif

#ifdef USE_CONTROLLER
		if ( i == j_yaw_axis->integer ) {
			axis = (int)( 32767 * lookShapedYaw );
		} else if ( i == j_pitch_axis->integer ) {
			axis = (int)( 32767 * lookShapedPitch );
		} else
#endif
		{
			axis = (int)(32767 * ((axis < 0) ? -f : f));
		}

#ifdef USE_CONTROLLER
		if (leanModifier && (i == 4 || i == 5))
		{
			int leanKey = (i == 4) ? K_JOY1 : K_JOY2;
			int dig = (int)(in_joystickThreshold->value * 32767.0f);
			if (axis > dig && oldAxis <= dig)
				Com_QueueEvent(in_eventTime, SE_KEY, leanKey, qtrue, 0, NULL);
			else if (axis <= dig && oldAxis > dig)
				Com_QueueEvent(in_eventTime, SE_KEY, leanKey, qfalse, 0, NULL);
			stick_state.oldaaxes[i] = axis;
			continue;
		}
#endif

		if (axis != oldAxis)
		{
			const int negMap[SDL_CONTROLLER_AXIS_MAX] = { K_PAD0_LEFTSTICK_LEFT,  K_PAD0_LEFTSTICK_UP,   K_PAD0_RIGHTSTICK_LEFT,  K_PAD0_RIGHTSTICK_UP, 0, 0 };
			const int posMap[SDL_CONTROLLER_AXIS_MAX] = { K_PAD0_LEFTSTICK_RIGHT, K_PAD0_LEFTSTICK_DOWN, K_PAD0_RIGHTSTICK_RIGHT, K_PAD0_RIGHTSTICK_DOWN, K_PAD0_LEFTTRIGGER, K_PAD0_RIGHTTRIGGER };

			qboolean posAnalog = qfalse, negAnalog = qfalse;
			int negKey = negMap[i];
			int posKey = posMap[i];

			if (in_joystickUseAnalog->integer)
			{
				int posAxis = 0, posSign = 0, negAxis = 0, negSign = 0;

				// get axes and axes signs for keys if available
				posAnalog = KeyToAxisAndSign(posKey, &posAxis, &posSign);
				negAnalog = KeyToAxisAndSign(negKey, &negAxis, &negSign);

				// positive to negative/neutral -> keyup if axis hasn't yet been set
				if (posAnalog && !translatedAxesSet[posAxis] && oldAxis > 0 && axis <= 0)
				{
					translatedAxes[posAxis] = 0;
					translatedAxesSet[posAxis] = qtrue;
				}

				// negative to positive/neutral -> keyup if axis hasn't yet been set
				if (negAnalog && !translatedAxesSet[negAxis] && oldAxis < 0 && axis >= 0)
				{
					translatedAxes[negAxis] = 0;
					translatedAxesSet[negAxis] = qtrue;
				}

				// negative/neutral to positive -> keydown
				if (posAnalog && axis > 0)
				{
					translatedAxes[posAxis] = axis * posSign;
					translatedAxesSet[posAxis] = qtrue;
				}

				// positive/neutral to negative -> keydown
				if (negAnalog && axis < 0)
				{
					translatedAxes[negAxis] = -axis * negSign;
					translatedAxesSet[negAxis] = qtrue;
				}
			}

			// keyups first so they get overridden by keydowns later

			// positive to negative/neutral -> keyup
			if (!posAnalog && posKey && oldAxis > 0 && axis <= 0)
				Com_QueueEvent(in_eventTime, SE_KEY, posKey, qfalse, 0, NULL);

			// negative to positive/neutral -> keyup
			if (!negAnalog && negKey && oldAxis < 0 && axis >= 0)
				Com_QueueEvent(in_eventTime, SE_KEY, negKey, qfalse, 0, NULL);

			// negative/neutral to positive -> keydown
			if (!posAnalog && posKey && oldAxis <= 0 && axis > 0)
				Com_QueueEvent(in_eventTime, SE_KEY, posKey, qtrue, 0, NULL);

			// positive/neutral to negative -> keydown
			if (!negAnalog && negKey && oldAxis >= 0 && axis < 0)
				Com_QueueEvent(in_eventTime, SE_KEY, negKey, qtrue, 0, NULL);

			stick_state.oldaaxes[i] = axis;
		}
	}

	// set translated axes
	if (in_joystickUseAnalog->integer)
	{
		for (i = 0; i < MAX_JOYSTICK_AXIS; i++)
		{
			if (translatedAxesSet[i])
				Com_QueueEvent(in_eventTime, SE_JOYSTICK_AXIS, i, translatedAxes[i], 0, NULL);
		}
	}
}

/*
===============
IN_GetGamepadDebugState

Raw diagnostic snapshot of the controller pipeline: SDL_Joystick's raw
axis/button values (what the browser/OS actually reported, before any
mapping) and the SDL_GameController-translated trigger/button values
(after mapping). Used by the engine's own SCR_DrawGamepadDebugOverlay
(cl_scrn.c, gated by cl_debugGamepad) so this works identically on the
native desktop client and the WASM build - both go through this same
SDL layer, so there's nothing wasm-specific here.
===============
*/
void IN_GetGamepadDebugState( qboolean *hasStick, qboolean *hasGameController,
	int *numRawAxes, int *rawAxes, int maxRawAxes,
	int *numRawButtons, int *rawButtons, int maxRawButtons,
	int *gcTriggerLeft, int *gcTriggerRight,
	int *gcButtonA, int *gcButtonB, int *gcButtonLeftStickClick,
	char *mapping, int mappingSize,
	char *joyName, int joyNameSize )
{
	int i;

	*hasStick = (qboolean)(stick != NULL);
	*hasGameController = (qboolean)(gamepad != NULL);

	*numRawAxes = stick ? SDL_JoystickNumAxes( stick ) : 0;
	if ( *numRawAxes > maxRawAxes )
		*numRawAxes = maxRawAxes;
	for ( i = 0; i < *numRawAxes; i++ )
		rawAxes[i] = SDL_JoystickGetAxis( stick, i );

	*numRawButtons = stick ? SDL_JoystickNumButtons( stick ) : 0;
	if ( *numRawButtons > maxRawButtons )
		*numRawButtons = maxRawButtons;
	for ( i = 0; i < *numRawButtons; i++ )
		rawButtons[i] = SDL_JoystickGetButton( stick, i );

	*gcTriggerLeft  = gamepad ? SDL_GameControllerGetAxis( gamepad, SDL_CONTROLLER_AXIS_TRIGGERLEFT )  : -1;
	*gcTriggerRight = gamepad ? SDL_GameControllerGetAxis( gamepad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT ) : -1;
	*gcButtonA = gamepad ? SDL_GameControllerGetButton( gamepad, SDL_CONTROLLER_BUTTON_A ) : -1;
	*gcButtonB = gamepad ? SDL_GameControllerGetButton( gamepad, SDL_CONTROLLER_BUTTON_B ) : -1;
	*gcButtonLeftStickClick = gamepad ? SDL_GameControllerGetButton( gamepad, SDL_CONTROLLER_BUTTON_LEFTSTICK ) : -1;

	// the live mapping string actually in effect - ground truth for which
	// GUID/mapping matched (our synthetic "default" one, a real DB entry
	// that happened to match, or none) instead of inferring it
	mapping[0] = '\0';
	if ( gamepad )
	{
		char *m = SDL_GameControllerMapping( gamepad );
		if ( m )
		{
			Q_strncpyz( mapping, m, mappingSize );
			SDL_free( m );
		}
	}

	joyName[0] = '\0';
	if ( stick )
	{
		const char *n = SDL_JoystickName( stick );
		if ( n )
			Q_strncpyz( joyName, n, joyNameSize );
	}
}

/*
===============
IN_GetRawGamepadAxis

Direct raw SDL_Joystick axis readout (0..SDL_JoystickNumAxes-1),
bypassing BOTH cl.joystickAxis[] and the SDL_GameController 6-slot
abstraction entirely.

cl.joystickAxis[] is out because it's populated through IN_GamepadMove's
digital-key translation path (see KeyToAxisAndSign above): slot i's raw
value only ever lands in cl.joystickAxis[N] where N is whatever
j_*_axis cvar the *bound command* for slot i's associated digital key
currently resolves to - i.e. the write target depends on the very cvar
value a caller is usually trying to read out.

SDL_GameControllerGetAxis (the 6-slot LEFTX/LEFTY/RIGHTX/RIGHTY/
TRIGGERLEFT/TRIGGERRIGHT abstraction) is out too, for two reasons found
calibrating a RadioMaster TX15 against this exact code path: (1) the
RIGHTX/RIGHTY slots are ALSO hardcoded elsewhere in this file (the
KEYCATCH_UI virtual-cursor block above) to drive menu cursor movement
whenever a menu has UI focus - assigning a flight control to either of
those slots means moving that control also drags a cursor around any
open menu, which on a persistent HUD panel that holds UI focus meant a
stick push could scrub across and "click" menu items purely as a side
effect; (2) TRIGGERLEFT/TRIGGERRIGHT read back completely flat in this
browser/SDL2 combination regardless of the underlying raw axis's real
movement (confirmed empirically). Going straight to the raw joystick
axis sidesteps both: it's a plain per-device-axis index with no
UI-cursor semantics attached and no trigger-specific handling to be
buggy in the first place.
===============
*/
int IN_GetRawGamepadAxis( int slot )
{
	SDL_Joystick *src = droneStick ? droneStick : stick;

	if ( !src || slot < 0 || slot >= SDL_JoystickNumAxes( src ) )
	{
		return 0;
	}
	return SDL_JoystickGetAxis( src, slot );
}

/*
===============
IN_GetGamepadAnalogButton

Some browser/RC-transmitter combinations report a control (typically a
non-self-centering throttle lever) not as one of navigator.getGamepads()'
axes[] at all, but as an analog buttons[] entry instead - W3C's standard
gamepad mapping expects axes to be spring-centered, so a lever that never
returns to zero can get bucketed as a "trigger" button (with a 0..1
analog .value) instead. Neither SDL_JoystickGetButton (digital
SDL_PRESSED/SDL_RELEASED only) nor SDL_GameControllerGetAxis on a
button-mapped trigger slot (e.g. "lefttrigger:b6") can recover that
analog resolution on Emscripten's bundled SDL2: its joystick backend
(EMSCRIPTEN_JoystickUpdate in SDL_sysjoystick.c) reads
EmscriptenGamepadEvent.analogButton[] from the browser but only ever
forwards the paired .digitalButton[] (a boolean) into SDL's button
state - the analog value is parsed and then silently discarded. So on
WASM, go straight to Emscripten's own emscripten_get_gamepad_status(),
which still has the real analog value, instead of going through SDL at
all for this one signal. Native builds don't have this problem (real
SDL2 backends deliver analog triggers as genuine axes), so this is a
plain digital 0/1 fallback there - it's just for API symmetry, not
expected to matter in practice.
===============
*/
int IN_GetGamepadAnalogButton( int slot )
{
#ifdef __EMSCRIPTEN__
	EmscriptenGamepadEvent gamepadState;

	if ( ( !stick && !droneStick ) || slot < 0 ) {
		return 0;
	}
	if ( emscripten_get_gamepad_status( droneStick ? droneIndex : in_joystickNo->integer, &gamepadState ) != EMSCRIPTEN_RESULT_SUCCESS ) {
		return 0;
	}
	if ( slot >= gamepadState.numButtons ) {
		return 0;
	}
	return (int)( gamepadState.analogButton[slot] * 32767.0 );
#else
	SDL_Joystick *src = droneStick ? droneStick : stick;

	if ( !src || slot < 0 || slot >= SDL_JoystickNumButtons( src ) ) {
		return 0;
	}
	return SDL_JoystickGetButton( src, slot ) ? 32767 : 0;
#endif
}


/*
===============
IN_JoyMove
===============
*/
static void IN_JoyMove( void )
{
	unsigned int axes = 0;
	unsigned int hats = 0;
	int total = 0;
	int i = 0;

	// the drone radio is a separate device: keep its raw state fresh
	// regardless of what the gamepad path below does
	if (droneStick)
		SDL_JoystickUpdate();

	// Drone-only radio: keep the raw SDL_Joystick state fresh for
	// IN_GetRawGamepadAxis (drone flight), but feed nothing else to the engine.
	if (j_drone_only && j_drone_only->integer)
	{
		if (stick)
			SDL_JoystickUpdate();
		return;
	}

#ifdef __ANDROID__
	if( XR_Active( ) )
	{
		float u, v;
		static qboolean trigWas = qfalse;
		qboolean trig = XR_PadAxis( SDL_CONTROLLER_AXIS_TRIGGERRIGHT ) > 16000;

		XR_PollInput( );
		if( mouseFree )
		{
			// the right controller's laser is the menu pointer; the trigger clicks
			if( XR_GetPointer( &u, &v ) )
				IN_SetMenuCursorPx( (int)( u * cls.glconfig.vidWidth ), (int)( v * cls.glconfig.vidHeight ) );
			if( trig != trigWas )
			{
				static qboolean kbPress = qfalse;

				if( trig && cl_vrKeyboard && CL_VRKeyboardClick( Cvar_VariableValue( "cl_menuAbsX" ), Cvar_VariableValue( "cl_menuAbsY" ) ) )
				{
					// a key of the on-screen keyboard: not a click on the menu behind it
					kbPress = qtrue;
					XR_Haptic( 1, 0.2f, 0.03f );
				}
				else if( !trig && kbPress )
					kbPress = qfalse;
				else
					Com_QueueEvent( in_eventTime, SE_KEY, K_MOUSE1, trig, 0, NULL );
			}
		}
		trigWas = trig;
		IN_GamepadMove( );
		return;
	}
#endif
	if (gamepad)
	{
		IN_GamepadMove();
		return;
	}

	if (!stick)
		return;

	SDL_JoystickUpdate();

	// update the ball state.
	total = SDL_JoystickNumBalls(stick);
	if (total > 0)
	{
		int balldx = 0;
		int balldy = 0;
		for (i = 0; i < total; i++)
		{
			int dx = 0;
			int dy = 0;
			SDL_JoystickGetBall(stick, i, &dx, &dy);
			balldx += dx;
			balldy += dy;
		}
		if (balldx || balldy)
		{
			// !!! FIXME: is this good for stick balls, or just mice?
			// Scale like the mouse input...
			if (abs(balldx) > 1)
				balldx *= 2;
			if (abs(balldy) > 1)
				balldy *= 2;
			Com_QueueEvent( in_eventTime, SE_MOUSE, balldx, balldy, 0, NULL );
		}
	}

	// now query the stick buttons...
	total = SDL_JoystickNumButtons(stick);
	if (total > 0)
	{
		if (total > ARRAY_LEN(stick_state.buttons))
			total = ARRAY_LEN(stick_state.buttons);
		for (i = 0; i < total; i++)
		{
			qboolean pressed = (SDL_JoystickGetButton(stick, i) != 0);
			if (pressed != stick_state.buttons[i])
			{
				Com_QueueEvent( in_eventTime, SE_KEY, K_JOY1 + i, pressed, 0, NULL );
				stick_state.buttons[i] = pressed;
			}
		}
	}

	// look at the hats...
	total = SDL_JoystickNumHats(stick);
	if (total > 0)
	{
		if (total > 4) total = 4;
		for (i = 0; i < total; i++)
		{
			((Uint8 *)&hats)[i] = SDL_JoystickGetHat(stick, i);
		}
	}

	// update hat state
	if (hats != stick_state.oldhats)
	{
		for( i = 0; i < 4; i++ ) {
			if( ((Uint8 *)&hats)[i] != ((Uint8 *)&stick_state.oldhats)[i] ) {
				// release event
				switch( ((Uint8 *)&stick_state.oldhats)[i] ) {
					case SDL_HAT_UP:
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 0], qfalse, 0, NULL );
						break;
					case SDL_HAT_RIGHT:
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 1], qfalse, 0, NULL );
						break;
					case SDL_HAT_DOWN:
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 2], qfalse, 0, NULL );
						break;
					case SDL_HAT_LEFT:
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 3], qfalse, 0, NULL );
						break;
					case SDL_HAT_RIGHTUP:
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 0], qfalse, 0, NULL );
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 1], qfalse, 0, NULL );
						break;
					case SDL_HAT_RIGHTDOWN:
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 2], qfalse, 0, NULL );
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 1], qfalse, 0, NULL );
						break;
					case SDL_HAT_LEFTUP:
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 0], qfalse, 0, NULL );
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 3], qfalse, 0, NULL );
						break;
					case SDL_HAT_LEFTDOWN:
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 2], qfalse, 0, NULL );
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 3], qfalse, 0, NULL );
						break;
					default:
						break;
				}
				// press event
				switch( ((Uint8 *)&hats)[i] ) {
					case SDL_HAT_UP:
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 0], qtrue, 0, NULL );
						break;
					case SDL_HAT_RIGHT:
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 1], qtrue, 0, NULL );
						break;
					case SDL_HAT_DOWN:
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 2], qtrue, 0, NULL );
						break;
					case SDL_HAT_LEFT:
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 3], qtrue, 0, NULL );
						break;
					case SDL_HAT_RIGHTUP:
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 0], qtrue, 0, NULL );
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 1], qtrue, 0, NULL );
						break;
					case SDL_HAT_RIGHTDOWN:
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 2], qtrue, 0, NULL );
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 1], qtrue, 0, NULL );
						break;
					case SDL_HAT_LEFTUP:
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 0], qtrue, 0, NULL );
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 3], qtrue, 0, NULL );
						break;
					case SDL_HAT_LEFTDOWN:
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 2], qtrue, 0, NULL );
						Com_QueueEvent( in_eventTime, SE_KEY, hat_keys[4*i + 3], qtrue, 0, NULL );
						break;
					default:
						break;
				}
			}
		}
	}

	// save hat state
	stick_state.oldhats = hats;

	// finally, look at the axes...
	total = SDL_JoystickNumAxes(stick);
	if (total > 0)
	{
		if (in_joystickUseAnalog->integer)
		{
			if (total > MAX_JOYSTICK_AXIS) total = MAX_JOYSTICK_AXIS;
			for (i = 0; i < total; i++)
			{
				Sint16 axis = SDL_JoystickGetAxis(stick, i);
				float f = ( (float) abs(axis) ) / 32767.0f;
				
				if( f < in_joystickThreshold->value ) axis = 0;

				if ( axis != stick_state.oldaaxes[i] )
				{
					Com_QueueEvent( in_eventTime, SE_JOYSTICK_AXIS, i, axis, 0, NULL );
					stick_state.oldaaxes[i] = axis;
				}
			}
		}
		else
		{
			if (total > 16) total = 16;
			for (i = 0; i < total; i++)
			{
				Sint16 axis = SDL_JoystickGetAxis(stick, i);
				float f = ( (float) axis ) / 32767.0f;
				if( f < -in_joystickThreshold->value ) {
					axes |= ( 1 << ( i * 2 ) );
				} else if( f > in_joystickThreshold->value ) {
					axes |= ( 1 << ( ( i * 2 ) + 1 ) );
				}
			}
		}
	}

	/* Time to update axes state based on old vs. new. */
	if (axes != stick_state.oldaxes)
	{
		for( i = 0; i < 16; i++ ) {
			if( ( axes & ( 1 << i ) ) && !( stick_state.oldaxes & ( 1 << i ) ) ) {
				Com_QueueEvent( in_eventTime, SE_KEY, joy_keys[i], qtrue, 0, NULL );
			}

			if( !( axes & ( 1 << i ) ) && ( stick_state.oldaxes & ( 1 << i ) ) ) {
				Com_QueueEvent( in_eventTime, SE_KEY, joy_keys[i], qfalse, 0, NULL );
			}
		}
	}

	/* Save for future generations. */
	stick_state.oldaxes = axes;
}

/*
===============
IN_ProcessEvents
===============
*/
static void IN_ProcessEvents( void )
{
	SDL_Event e;
	keyNum_t key = 0;
	static keyNum_t lastKeyDown = 0;

	if( !SDL_WasInit( SDL_INIT_VIDEO ) )
			return;

	while( SDL_PollEvent( &e ) )
	{
		switch( e.type )
		{
			case SDL_KEYDOWN:
				CL_NoteInput( CL_INPUT_KBM );
				if ( e.key.repeat && Key_GetCatcher( ) == 0 )
					break;

				if( ( key = IN_TranslateSDLToQ3Key( &e.key.keysym, qtrue ) ) )
					Com_QueueEvent( in_eventTime, SE_KEY, key, qtrue, 0, NULL );

				if( key == K_BACKSPACE )
					Com_QueueEvent( in_eventTime, SE_CHAR, CTRL('h'), 0, 0, NULL );
				else if( keys[K_CTRL].down && key >= 'a' && key <= 'z' )
					Com_QueueEvent( in_eventTime, SE_CHAR, CTRL(key), 0, 0, NULL );

				lastKeyDown = key;
				break;

			case SDL_KEYUP:
				if( ( key = IN_TranslateSDLToQ3Key( &e.key.keysym, qfalse ) ) )
					Com_QueueEvent( in_eventTime, SE_KEY, key, qfalse, 0, NULL );

				lastKeyDown = 0;
				break;

			case SDL_TEXTINPUT:
				if( lastKeyDown != K_CONSOLE )
				{
					char *c = e.text.text;

					// Quick and dirty UTF-8 to UTF-32 conversion
					while( *c )
					{
						int utf32 = 0;

						if( ( *c & 0x80 ) == 0 )
							utf32 = *c++;
						else if( ( *c & 0xE0 ) == 0xC0 ) // 110x xxxx
						{
							utf32 |= ( *c++ & 0x1F ) << 6;
							utf32 |= ( *c++ & 0x3F );
						}
						else if( ( *c & 0xF0 ) == 0xE0 ) // 1110 xxxx
						{
							utf32 |= ( *c++ & 0x0F ) << 12;
							utf32 |= ( *c++ & 0x3F ) << 6;
							utf32 |= ( *c++ & 0x3F );
						}
						else if( ( *c & 0xF8 ) == 0xF0 ) // 1111 0xxx
						{
							utf32 |= ( *c++ & 0x07 ) << 18;
							utf32 |= ( *c++ & 0x3F ) << 12;
							utf32 |= ( *c++ & 0x3F ) << 6;
							utf32 |= ( *c++ & 0x3F );
						}
						else
						{
							Com_DPrintf( "Unrecognised UTF-8 lead byte: 0x%x\n", (unsigned int)*c );
							c++;
						}

						if( utf32 != 0 )
						{
							if( IN_IsConsoleKey( 0, utf32 ) )
							{
								Com_QueueEvent( in_eventTime, SE_KEY, K_CONSOLE, qtrue, 0, NULL );
								Com_QueueEvent( in_eventTime, SE_KEY, K_CONSOLE, qfalse, 0, NULL );
							}
							else
								Com_QueueEvent( in_eventTime, SE_CHAR, utf32, 0, 0, NULL );
						}
					}
				}
				break;

#ifdef __ANDROID__
			case SDL_FINGERDOWN:
			case SDL_FINGERMOTION:
			case SDL_FINGERUP:
				CL_NoteInput( CL_INPUT_TOUCH );
				{
					int px = (int)( e.tfinger.x * cls.glconfig.vidWidth );
					int py = (int)( e.tfinger.y * cls.glconfig.vidHeight );

					// Fingers that must not click a menu when they lift: one that pressed a control in the game (the Menu
					// button opens a menu under the finger) and one that pressed the Close button over a menu.
					static SDL_FingerID noClick[8];
					static qboolean noClickSet[8];
					int slot, free = -1;

					for( slot = 0; slot < 8; slot++ )
					{
						if( noClickSet[slot] && noClick[slot] == e.tfinger.fingerId ) break;
						if( !noClickSet[slot] && free < 0 ) free = slot;
					}

					if( CL_TouchPanelOpen( ) )
					{
						// the touch settings panel (cl_touch.c) takes every finger, over a menu or the game
						CL_TouchEvent( e.type == SDL_FINGERDOWN ? 0 : ( e.type == SDL_FINGERMOTION ? 1 : 2 ),
							(int)e.tfinger.fingerId, (float)px, (float)py );
					}
					else if( mouseFree )
					{
						if( e.type == SDL_FINGERDOWN && CL_TouchOverlayHit( (float)px, (float)py ) )
						{
							CL_TouchOverlayPress( );
							if( free >= 0 ) { noClick[free] = e.tfinger.fingerId; noClickSet[free] = qtrue; }
							break;
						}
						if( slot < 8 )
						{
							if( e.type == SDL_FINGERUP ) noClickSet[slot] = qfalse;
							break;
						}
						// menus: touching/dragging only moves the cursor (so you can aim); releasing clicks
						IN_SetMenuCursorPx( px, py );
						if( e.type == SDL_FINGERUP )
						{
							Com_QueueEvent( in_eventTime, SE_KEY, K_MOUSE1, qtrue, 0, NULL );
							Com_QueueEvent( in_eventTime, SE_KEY, K_MOUSE1, qfalse, 0, NULL );
						}
					}
					else
					{
						if( e.type == SDL_FINGERDOWN && free >= 0 && slot == 8 ) { noClick[free] = e.tfinger.fingerId; noClickSet[free] = qtrue; }
						else if( e.type == SDL_FINGERUP && slot < 8 ) noClickSet[slot] = qfalse;
						// in game: the on-screen controls (cl_touch.c): stick, swipe look, buttons
						CL_TouchEvent( e.type == SDL_FINGERDOWN ? 0 : ( e.type == SDL_FINGERMOTION ? 1 : 2 ),
							(int)e.tfinger.fingerId, (float)px, (float)py );
					}
				}
				break;
#endif

			case SDL_MOUSEMOTION:
				if ( e.motion.which != SDL_TOUCH_MOUSEID && ( e.motion.xrel || e.motion.yrel ) ) {
					CL_NoteInput( CL_INPUT_KBM );
				}
				if( mouseActive )
				{
					if( !e.motion.xrel && !e.motion.yrel )
						break;
					Com_QueueEvent( in_eventTime, SE_MOUSE, e.motion.xrel, e.motion.yrel, 0, NULL );
				}
				break;

			case SDL_MOUSEBUTTONDOWN:
			case SDL_MOUSEBUTTONUP:
				if ( e.button.which != SDL_TOUCH_MOUSEID ) {
					CL_NoteInput( CL_INPUT_KBM );
				}
				{
					int b;
					switch( e.button.button )
					{
						case SDL_BUTTON_LEFT:   b = K_MOUSE1;     break;
						case SDL_BUTTON_MIDDLE: b = K_MOUSE3;     break;
						case SDL_BUTTON_RIGHT:  b = K_MOUSE2;     break;
						case SDL_BUTTON_X1:     b = K_MOUSE4;     break;
						case SDL_BUTTON_X2:     b = K_MOUSE5;     break;
						default:                b = K_AUX1 + ( e.button.button - SDL_BUTTON_X2 + 1 ) % 16; break;
					}
					Com_QueueEvent( in_eventTime, SE_KEY, b,
						( e.type == SDL_MOUSEBUTTONDOWN ? qtrue : qfalse ), 0, NULL );
				}
				break;

			case SDL_MOUSEWHEEL:
				if( e.wheel.y > 0 )
				{
					Com_QueueEvent( in_eventTime, SE_KEY, K_MWHEELUP, qtrue, 0, NULL );
					Com_QueueEvent( in_eventTime, SE_KEY, K_MWHEELUP, qfalse, 0, NULL );
				}
				else if( e.wheel.y < 0 )
				{
					Com_QueueEvent( in_eventTime, SE_KEY, K_MWHEELDOWN, qtrue, 0, NULL );
					Com_QueueEvent( in_eventTime, SE_KEY, K_MWHEELDOWN, qfalse, 0, NULL );
				}
				break;

			case SDL_CONTROLLERDEVICEADDED:
			case SDL_CONTROLLERDEVICEREMOVED:
#ifdef __ANDROID__
				// a controller that is plugged in replaces the on-screen controls (a touch brings them back);
				// unplugging the last one brings them back
				CL_NoteInput( e.type == SDL_CONTROLLERDEVICEADDED ? CL_INPUT_PAD : CL_INPUT_TOUCH );
#endif
				joyReopens = 0;
				if (in_joystick->integer)
					IN_InitJoystick();
				break;

			case SDL_JOYDEVICEADDED:
			case SDL_JOYDEVICEREMOVED:
				// a radio isn't an SDL game controller, so it only shows up here
				joyReopens = 0;
				if (in_joystick->integer)
					IN_InitJoystick();
				break;

			case SDL_QUIT:
				Cbuf_ExecuteText(EXEC_NOW, "quit Closed window\n");
				break;

			case SDL_WINDOWEVENT:
				switch( e.window.event )
				{
					case SDL_WINDOWEVENT_RESIZED:
						{
							int width, height;

							width = e.window.data1;
							height = e.window.data2;

#ifdef __EMSCRIPTEN__
							// the page sizes the canvas with CSS; the render size is r_mode and cannot change here
							break;
#endif
							// ignore this event on fullscreen
							if( cls.glconfig.isFullscreen )
							{
								break;
							}

							// check if size actually changed
							if( cls.glconfig.vidWidth == width && cls.glconfig.vidHeight == height )
							{
								break;
							}

							Cvar_SetValue( "r_customwidth", width );
							Cvar_SetValue( "r_customheight", height );
							Cvar_Set( "r_mode", "-1" );

							// Wait until user stops dragging for 1 second, so
							// we aren't constantly recreating the GL context while
							// he tries to drag...
							vidRestartTime = Sys_Milliseconds( ) + 1000;
						}
						break;

					case SDL_WINDOWEVENT_MINIMIZED:    Cvar_SetValue( "com_minimized", 1 ); break;
					case SDL_WINDOWEVENT_RESTORED:
					case SDL_WINDOWEVENT_MAXIMIZED:    Cvar_SetValue( "com_minimized", 0 ); break;
					case SDL_WINDOWEVENT_FOCUS_LOST:   Cvar_SetValue( "com_unfocused", 1 ); break;
					case SDL_WINDOWEVENT_FOCUS_GAINED: Cvar_SetValue( "com_unfocused", 0 ); break;
				}
				break;

			default:
				break;
		}
	}
}

/*
===============
IN_Frame
===============
*/
void IN_Frame( void )
{
	qboolean loading;

	IN_CheckJoystick( );
	IN_JoyMove( );

	// If not DISCONNECTED (main menu) or ACTIVE (in game), we're loading
	loading = ( clc.state != CA_DISCONNECTED && clc.state != CA_ACTIVE );

	// update isFullscreen since it might of changed since the last vid_restart
	cls.glconfig.isFullscreen = Cvar_VariableIntegerValue( "r_fullscreen" ) != 0;

#ifdef __ANDROID__
	Sys_AndroidAccountFrame( );
	{
		// the soft keyboard is only up while something takes typing: a text field in a menu (the ui sets ui_textInput),
		// the console, or the chat line
		static qboolean textInput = qfalse;
		qboolean wantText = ( Cvar_VariableIntegerValue( "ui_textInput" ) && ( Key_GetCatcher( ) & KEYCATCH_UI ) ) ||
			( Key_GetCatcher( ) & ( KEYCATCH_CONSOLE | KEYCATCH_MESSAGE ) );
		if ( wantText != textInput ) {
			textInput = wantText;
			if ( wantText ) {
				// a real-sized box for the text input (the default is one pixel, which the headset's keyboard may not accept)
				SDL_Rect r;
				r.x = cls.glconfig.vidWidth / 4;
				r.y = cls.glconfig.vidHeight / 2;
				r.w = cls.glconfig.vidWidth / 2;
				r.h = 80;
				SDL_SetTextInputRect( &r );
				SDL_StartTextInput( );
			} else SDL_StopTextInput( );
		}
		cl_vrKeyboard = ( wantText && XR_Active( ) && Cvar_Get( "vr_ownKeyboard", "0", CVAR_ARCHIVE )->integer ) ? 1 : 0;		// the headset has no system keyboard: the game draws one
	}
#endif

#ifdef __EMSCRIPTEN__
	// In the browser the menus always follow the real pointer (no pointer lock until a game is
	// on screen), so the page's own buttons - settings, fullscreen - can be clicked from a menu.
#	define MENU_POINTER_FREE 1
#elif defined(__ANDROID__)
	// the app window is always the whole display; menus follow the pointer
#	define MENU_POINTER_FREE 1
#else
#	define MENU_POINTER_FREE ( cls.glconfig.isFullscreen && Cvar_VariableIntegerValue( "r_fullscreen" ) == 2 )
#endif
	// (not for the vsay menu: it passes the mouse through to the game, so the pointer stays locked and
	// the player keeps aiming while it is open)
	if( MENU_POINTER_FREE &&
		( Key_GetCatcher( ) & KEYCATCH_UI ) && !( Key_GetCatcher( ) & KEYCATCH_CONSOLE ) && !CL_VsayMenuOpen( ) &&
		mouseAvailable && ( SDL_GetWindowFlags( SDL_window ) & SDL_WINDOW_INPUT_FOCUS ) )
	{
		// Menu in borderless fullscreen: let the cursor roam
		if( mouseActive )
			IN_DeactivateMouse( qfalse );
		if( !mouseFree )
		{
			SDL_SetRelativeMouseMode( SDL_FALSE );
			SDL_SetWindowGrab( SDL_window, SDL_FALSE );
			SDL_ShowCursor( SDL_FALSE );
			IN_GobbleMotionEvents( );
			mouseFree = qtrue;
			Cvar_SetValue( "cl_menuAbs", 1 );
			IN_UpdateMenuCursor( qtrue );
		}
	}
	else if( mouseFree )
	{
		mouseFree = qfalse;
		Cvar_SetValue( "cl_menuAbs", 0 );
		SDL_ShowCursor( SDL_TRUE );
	}

	if( mouseFree )
	{
		// nothing else to do, the branch below would grab the mouse again
	}
	else if( !cls.glconfig.isFullscreen && ( Key_GetCatcher( ) & KEYCATCH_CONSOLE ) )
	{
		// Console is down in windowed mode
		IN_DeactivateMouse( cls.glconfig.isFullscreen );
	}
	else if( !cls.glconfig.isFullscreen && loading )
	{
		// Loading in windowed mode
		IN_DeactivateMouse( cls.glconfig.isFullscreen );
	}
	else if( !( SDL_GetWindowFlags( SDL_window ) & SDL_WINDOW_INPUT_FOCUS ) )
	{
		// Window not got focus
		IN_DeactivateMouse( cls.glconfig.isFullscreen );
	}
	else
		IN_ActivateMouse( cls.glconfig.isFullscreen );

	IN_ProcessEvents( );

	if( mouseFree )
		IN_UpdateMenuCursor( qfalse );

	// Set event time for next frame to earliest possible time an event could happen
	in_eventTime = Sys_Milliseconds( );

	// In case we had to delay actual restart of video system
	if( ( vidRestartTime != 0 ) && ( vidRestartTime < Sys_Milliseconds( ) ) )
	{
		vidRestartTime = 0;
		Cbuf_AddText( "vid_restart\n" );
	}
}

/*
===============
IN_Init
===============
*/
void IN_Init( void *windowData )
{
	int appState;

	if( !SDL_WasInit( SDL_INIT_VIDEO ) )
	{
		Com_Error( ERR_FATAL, "IN_Init called before SDL_Init( SDL_INIT_VIDEO )" );
		return;
	}

	SDL_window = (SDL_Window *)windowData;

	Com_DPrintf( "\n------- Input Initialization -------\n" );

	in_keyboardDebug = Cvar_Get( "in_keyboardDebug", "0", CVAR_ARCHIVE );

	// mouse variables
	in_mouse = Cvar_Get( "in_mouse", "1", CVAR_ARCHIVE );
	in_nograb = Cvar_Get( "in_nograb", "0", CVAR_ARCHIVE );
	Cvar_Get( "cl_menuAbs", "0", CVAR_TEMP );
	Cvar_Get( "cl_menuAbsX", "0", CVAR_TEMP );
	Cvar_Get( "cl_menuAbsY", "0", CVAR_TEMP );

	in_joystick = Cvar_Get( "in_joystick", "1", CVAR_ARCHIVE|CVAR_LATCH );
	in_joystickThreshold = Cvar_Get( "joy_threshold", "0.10", CVAR_ARCHIVE );
	// pixels/frame of virtual-cursor movement at full right-stick tilt,
	// used only while a menu (including Limbo) has KEYCATCH_UI focus -
	// see the cursor-drive block in IN_GamepadMove
	in_controllerCursorSpeed = Cvar_Get( "in_controllerCursorSpeed", "18", CVAR_ARCHIVE );

#ifdef USE_CONTROLLER
	IN_InitControllerCvars();
	Cvar_Get( "com_controllerSupport", "1", CVAR_ROM );
#endif

#ifndef __ANDROID__
	// on Android this opens the soft keyboard; it should only open for a text field
	SDL_StartTextInput( );
#endif

	mouseAvailable = ( in_mouse->value != 0 );
	IN_DeactivateMouse( Cvar_VariableIntegerValue( "r_fullscreen" ) != 0 );

	appState = SDL_GetWindowFlags( SDL_window );
	Cvar_SetValue( "com_unfocused",	!( appState & SDL_WINDOW_INPUT_FOCUS ) );
	Cvar_SetValue( "com_minimized", appState & SDL_WINDOW_MINIMIZED );

	joyInitTime = Sys_Milliseconds( );
	joyInitRetries = 0;
	joyReopens = 0;
	IN_InitJoystick( );
	Com_DPrintf( "------------------------------------\n" );
}

/*
===============
IN_Shutdown
===============
*/
void IN_Shutdown( void )
{
	SDL_StopTextInput( );

	IN_DeactivateMouse( Cvar_VariableIntegerValue( "r_fullscreen" ) != 0 );
	mouseAvailable = qfalse;

	IN_ShutdownJoystick( );

	SDL_window = NULL;
}

/*
===============
IN_Restart
===============
*/
void IN_Restart( void )
{
	IN_ShutdownJoystick( );
	IN_Init( SDL_window );
}
