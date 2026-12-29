// OpenXR (Quest) support, see sdl_xr.c.  Android only; everything is a no-op until XR_Active().
#ifndef SDL_XR_H
#define SDL_XR_H

#ifdef __ANDROID__

// which picture the engine is drawing right now (xr_pass)
#define XR_PASS_NONE   0
#define XR_PASS_MENU   1	// menus only: drawn to the HUD target, shown on a big panel
#define XR_PASS_LEFT   2	// the world, left eye
#define XR_PASS_RIGHT  3	// the world, right eye (the HUD is drawn with this pass)

// one eye's view, in the game's coordinates: axes (forward, left, up) and the offset from the player's
// own view origin (game units), plus the field of view as tangents of the edge angles
typedef struct {
	qboolean valid;
	vec3_t axis[3];
	vec3_t offset;
	float tanL, tanR, tanU, tanD;
} xrEyeView_t;

extern int xr_pass;
extern qboolean xr_flatWorld;		// the 3D world is being drawn onto the flat 4:3 screen (spectating, play of the game)
extern float xr_bodyYaw;
extern xrEyeView_t xr_eye;
extern xrEyeView_t xr_hand;		// the eye being drawn (valid in XR_PASS_LEFT / XR_PASS_RIGHT)
extern vec3_t xr_barrel;		// the direction the weapon's barrel points, in the controller's frame (forward, left, up)

qboolean XR_Init( int *w, int *h );
qboolean XR_Active( void );
void XR_Poll( void );
void XR_FrameBegin( qboolean world );
void XR_FrameEnd( void );
qboolean XR_WorldReady( void );
void XR_PassBegin( int pass );
void XR_PassEnd( void );
void XR_BindTarget( qboolean is2D );
void XR_ApplyAim( float *viewangles, float yawBefore, float deltaYaw, float deltaPitch, qboolean inGame, signed char *forward, signed char *right );
void XR_Recenter( void );
void XR_PollInput( void );
int XR_PadAxis( int sdlAxis );
int XR_PadButton( int sdlButton );
qboolean XR_GetPointer( float *u, float *v );

#endif

#endif
