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
extern xrEyeView_t xr_offhand;	// the left controller, relative to the player's eye origin (valid when tracked)
extern int xr_twoHanded;		// set by the client each frame: the weapon in hand takes both hands (0 = no / not in play)
extern float xr_muzzleDist;		// set by the client each frame: how far the muzzle is in front of the right hand (game units)
extern qboolean xr_gripped;		// the left hand is holding the weapon's fore end
extern int xr_reloadable;		// set by the client each frame: the weapon in hand takes a magazine
extern int xr_loadHold;			// set by the client each frame: how long (ms) a magazine has to be held in the weapon to load it, 0 = just push it in
extern float xr_loadProgress;	// 0 = not loading, else how far (0..1) the held magazine has loaded
extern qboolean xr_gunRaised;		// the weapon hand is up at the eye, pointing ahead
extern int xr_currentBank;		// set by the client each frame: the weapon bank (1..6) of the weapon in hand, 0 = none
#define XR_EVT_RELOAD  2		// a magazine from the pouch was brought to the weapon
#define XR_EVT_DROP    4		// the weapon was thrown down on purpose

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
void XR_Haptic( int hand, float amplitude, float seconds );
float XR_Squeeze( int hand );
int XR_TakeEvents( void );
int XR_TakeBank( void );
qboolean XR_FireBlocked( void );
#define XR_NUM_HOLSTERS 7		// the six weapon holsters, and the magazines on the belt (bank 7)
// the hands and holsters for the overlay, relative to the player's eye origin in world axes (game units).
// hol[i] = x, y, z, radius, weapon bank.  Returns false when the hands are not tracked.
qboolean XR_GetOverlay( float *headYawWorld, vec3_t left, vec3_t right, vec3_t gunFwd, vec3_t gunUp, vec3_t ghost, vec3_t leftFwd,
						int *leftState, int *optic, float hol[XR_NUM_HOLSTERS][5] );

#endif

#endif
