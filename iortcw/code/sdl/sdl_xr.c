/*
===========================================================================
sdl_xr.c - OpenXR (Meta Quest) support for the Android client.

How a frame works in VR:

  * In the world, the engine renders the 3D view twice (left eye, then right eye) into per-eye
    swapchain images, with the head pose and the per-eye field of view from the headset.  The 2D
    parts (HUD, text) are drawn into a separate "HUD" swapchain that is shown on a panel locked in
    front of the head.
  * In menus (and with no map loaded) only the HUD target is drawn, shown on a big panel floating
    in front of you; the right controller's laser is the mouse pointer.
  * Head turns are fed into the player's view angles, so you aim where you look.

The game keeps using the SDL window's EGL context; the OpenXR session is bound to it.  Everything
here is optional: if the runtime or session cannot be created, XR_Active() stays false and the game
carries on as an ordinary flat app.
===========================================================================
*/

#ifdef __ANDROID__

#include "../qcommon/q_shared.h"
#include "../qcommon/qcommon.h"

#include <SDL.h>
#include <jni.h>
#include <math.h>
#include <string.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include "sdl_xr.h"

#define XRLOG( ... ) do { char b_[512]; Com_sprintf( b_, sizeof( b_ ), __VA_ARGS__ ); \
	__android_log_write( ANDROID_LOG_INFO, "s4ndmod", b_ ); } while( 0 )

#define XRCHECK( call ) do { XrResult r_ = ( call ); if( XR_FAILED( r_ ) ) { \
	XRLOG( "[xr] %s failed (%d)", #call, (int)r_ ); goto fail; } } while( 0 )

// menu panel (4:3, drawn on a quad).  The engine renders the 640x480 menu to a square target and the
// panel's 4:3 shape stretches it back to the right proportions.
#define MENU_DIST    2.2f
#define MENU_WIDTH   3.6f
#define MENU_HEIGHT  2.7f
// the in-game HUD panel, locked to the head
#define HUD_DIST     1.6f
#define HUD_WIDTH    1.6f
#define HUD_HEIGHT   1.2f

#define GLES_FUNCS \
	F( void, GenFramebuffers, ( GLsizei, GLuint * ) ) \
	F( void, BindFramebuffer, ( GLenum, GLuint ) ) \
	F( void, FramebufferTexture2D, ( GLenum, GLenum, GLenum, GLuint, GLint ) ) \
	F( void, GenRenderbuffers, ( GLsizei, GLuint * ) ) \
	F( void, BindRenderbuffer, ( GLenum, GLuint ) ) \
	F( void, RenderbufferStorage, ( GLenum, GLenum, GLsizei, GLsizei ) ) \
	F( void, FramebufferRenderbuffer, ( GLenum, GLenum, GLenum, GLuint ) ) \
	F( GLenum, CheckFramebufferStatus, ( GLenum ) ) \
	F( void, Viewport, ( GLint, GLint, GLsizei, GLsizei ) ) \
	F( void, Scissor, ( GLint, GLint, GLsizei, GLsizei ) ) \
	F( void, ClearColor, ( GLfloat, GLfloat, GLfloat, GLfloat ) ) \
	F( void, Clear, ( GLbitfield ) ) \
	F( void, ColorMask, ( GLboolean, GLboolean, GLboolean, GLboolean ) ) \
	F( void, ReadPixels, ( GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void * ) ) \
	F( GLenum, GetError, ( void ) )

// Raw GLES entry points: the framebuffer plumbing and the few state calls around it bypass gl4es, whose
// own state tracking only ever sees the engine's calls.  The engine sets everything it needs again at
// the start of each view (viewport, scissor, clear colour), so nothing the engine relies on is disturbed.
static struct {
#define F( r, n, a ) r ( *n ) a;
	GLES_FUNCS
#undef F
} gles;

typedef struct {
	XrSwapchain sc;
	XrSwapchainImageOpenGLESKHR *img;
	uint32_t n;
	GLuint *fbo;
	qboolean acquired;
	uint32_t idx;
	const char *name;
} target_t;

static XrInstance xrInst = XR_NULL_HANDLE;
static XrSession xrSess = XR_NULL_HANDLE;
static XrSystemId xrSys;
static XrSpace xrLocal = XR_NULL_HANDLE;
static XrSpace xrHeadSpace = XR_NULL_HANDLE;
static target_t tgtEye[2], tgtHud;
static GLuint depthRb;
static int eyeW, eyeH;

static qboolean xrTried;       // XR_Init ran (once)
static qboolean xrReady;       // instance + session exist
static qboolean xrRunning;     // session is between begin/end
static XrTime xrLastTime;
static qboolean frameOpen, frameRender, frameWorld;

// where the headset says the eyes and head are (tracking space)
static XrView xrViews[2];
static qboolean viewsValid;
static qboolean refSet;
static float refPos[3];
static float headYaw, headPitch;
static float headPosT[3];			// the head in tracking space
static qboolean headPosValid;
static int xrEvents;			// XR_EVT_* waiting for the client
static qboolean headValid;

// exported to the renderer and client
int xr_pass;
qboolean xr_flatWorld;
float xr_bodyYaw;
xrEyeView_t xr_eye;
xrEyeView_t xr_hand;			// the right controller (the weapon hand), relative to the player's eye origin
xrEyeView_t xr_offhand;			// the left controller
int xr_twoHanded;
int xr_reloadable;
int xr_currentBank;
int xr_loadHold;
float xr_loadProgress;
float xr_muzzleDist = 18.0f;
qboolean xr_gripped;
vec3_t xr_barrel = { 1, 0, 0 };	// the barrel's direction in the controller's frame: the game takes it from the weapon model's flash tag
static xrEyeView_t eyes[2];

static const char *eglProc( const char *name ) { return (const char *)eglGetProcAddress( name ); }

static XrPath xrPath( const char *s )
{
	XrPath p = XR_NULL_PATH;
	xrStringToPath( xrInst, s, &p );
	return p;
}

// ---------------------------------------------------------------------------------------------
// input actions
// ---------------------------------------------------------------------------------------------

static XrActionSet inSet;
static XrAction actTrigger, actSqueeze, actThumb, actThumbClick, actA, actB, actX, actY, actMenu, actAim, actHaptic;
static XrPath handPath[2];
static XrSpace aimSpace[2];

static struct {
	float trigger[2], squeeze[2], thumb[2][2];
	qboolean thumbClick[2], a, b, x, y, menu;
	qboolean aimValid[2];
	XrPosef aim[2];
} pad;

static XrAction makeAction( XrActionType type, const char *name, const char *loc, int nHands )
{
	XrActionCreateInfo ci = { XR_TYPE_ACTION_CREATE_INFO };
	XrAction a = XR_NULL_HANDLE;

	ci.actionType = type;
	Q_strncpyz( ci.actionName, name, sizeof( ci.actionName ) );
	Q_strncpyz( ci.localizedActionName, loc, sizeof( ci.localizedActionName ) );
	ci.countSubactionPaths = nHands;
	ci.subactionPaths = nHands ? handPath : NULL;
	if( XR_FAILED( xrCreateAction( inSet, &ci, &a ) ) )
		return XR_NULL_HANDLE;
	return a;
}

static qboolean setupInput( void )
{
	XrActionSetCreateInfo sci = { XR_TYPE_ACTION_SET_CREATE_INFO };
	XrActionSuggestedBinding b[32];
	XrInteractionProfileSuggestedBinding sb = { XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING };
	XrSessionActionSetsAttachInfo ai = { XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO };
	int n = 0, h;
	static const char *hand[2] = { "/user/hand/left", "/user/hand/right" };
	char buf[96];

	handPath[0] = xrPath( hand[0] );
	handPath[1] = xrPath( hand[1] );

	Q_strncpyz( sci.actionSetName, "gameplay", sizeof( sci.actionSetName ) );
	Q_strncpyz( sci.localizedActionSetName, "Gameplay", sizeof( sci.localizedActionSetName ) );
	XRCHECK( xrCreateActionSet( xrInst, &sci, &inSet ) );

	actTrigger    = makeAction( XR_ACTION_TYPE_FLOAT_INPUT,   "trigger",     "Trigger", 2 );
	actSqueeze    = makeAction( XR_ACTION_TYPE_FLOAT_INPUT,   "squeeze",     "Grip", 2 );
	actThumb      = makeAction( XR_ACTION_TYPE_VECTOR2F_INPUT, "thumbstick", "Thumbstick", 2 );
	actThumbClick = makeAction( XR_ACTION_TYPE_BOOLEAN_INPUT, "thumbclick",  "Thumbstick click", 2 );
	actA          = makeAction( XR_ACTION_TYPE_BOOLEAN_INPUT, "button_a",    "A", 0 );
	actB          = makeAction( XR_ACTION_TYPE_BOOLEAN_INPUT, "button_b",    "B", 0 );
	actX          = makeAction( XR_ACTION_TYPE_BOOLEAN_INPUT, "button_x",    "X", 0 );
	actY          = makeAction( XR_ACTION_TYPE_BOOLEAN_INPUT, "button_y",    "Y", 0 );
	actMenu       = makeAction( XR_ACTION_TYPE_BOOLEAN_INPUT, "menu",        "Menu", 0 );
	actAim        = makeAction( XR_ACTION_TYPE_POSE_INPUT,    "aim",         "Aim pose", 2 );
	actHaptic     = makeAction( XR_ACTION_TYPE_VIBRATION_OUTPUT, "haptic",   "Haptic", 2 );

#define BIND( act, path ) do { b[n].action = act; b[n].binding = xrPath( path ); n++; } while( 0 )
	for( h = 0; h < 2; h++ )
	{
		Com_sprintf( buf, sizeof( buf ), "%s/input/trigger/value", hand[h] );     BIND( actTrigger, buf );
		Com_sprintf( buf, sizeof( buf ), "%s/input/squeeze/value", hand[h] );     BIND( actSqueeze, buf );
		Com_sprintf( buf, sizeof( buf ), "%s/input/thumbstick", hand[h] );        BIND( actThumb, buf );
		Com_sprintf( buf, sizeof( buf ), "%s/input/thumbstick/click", hand[h] );  BIND( actThumbClick, buf );
		Com_sprintf( buf, sizeof( buf ), "%s/input/aim/pose", hand[h] );          BIND( actAim, buf );
		Com_sprintf( buf, sizeof( buf ), "%s/output/haptic", hand[h] );           BIND( actHaptic, buf );
	}
	BIND( actX, "/user/hand/left/input/x/click" );
	BIND( actY, "/user/hand/left/input/y/click" );
	BIND( actMenu, "/user/hand/left/input/menu/click" );
	BIND( actA, "/user/hand/right/input/a/click" );
	BIND( actB, "/user/hand/right/input/b/click" );
#undef BIND

	sb.interactionProfile = xrPath( "/interaction_profiles/oculus/touch_controller" );
	sb.suggestedBindings = b;
	sb.countSuggestedBindings = n;
	XRCHECK( xrSuggestInteractionProfileBindings( xrInst, &sb ) );

	ai.countActionSets = 1;
	ai.actionSets = &inSet;
	XRCHECK( xrAttachSessionActionSets( xrSess, &ai ) );

	for( h = 0; h < 2; h++ )
	{
		XrActionSpaceCreateInfo si = { XR_TYPE_ACTION_SPACE_CREATE_INFO };
		si.action = actAim;
		si.subactionPath = handPath[h];
		si.poseInActionSpace.orientation.w = 1.0f;
		XRCHECK( xrCreateActionSpace( xrSess, &si, &aimSpace[h] ) );
	}
	return qtrue;

fail:
	return qfalse;
}

// ---------------------------------------------------------------------------------------------
// swapchains and render targets
// ---------------------------------------------------------------------------------------------

static qboolean makeTarget( target_t *t, int64_t fmt, int w, int h )
{
	XrSwapchainCreateInfo swi = { XR_TYPE_SWAPCHAIN_CREATE_INFO };
	uint32_t i;

	swi.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
	swi.format = fmt;
	swi.sampleCount = 1;
	swi.width = w;
	swi.height = h;
	swi.faceCount = 1;
	swi.arraySize = 1;
	swi.mipCount = 1;
	XRCHECK( xrCreateSwapchain( xrSess, &swi, &t->sc ) );
	XRCHECK( xrEnumerateSwapchainImages( t->sc, 0, &t->n, NULL ) );
	t->img = (XrSwapchainImageOpenGLESKHR *)Z_Malloc( t->n * sizeof( *t->img ) );
	t->fbo = (GLuint *)Z_Malloc( t->n * sizeof( *t->fbo ) );
	for( i = 0; i < t->n; i++ )
		t->img[i].type = XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR;
	XRCHECK( xrEnumerateSwapchainImages( t->sc, t->n, &t->n, (XrSwapchainImageBaseHeader *)t->img ) );

	for( i = 0; i < t->n; i++ )
	{
		gles.GenFramebuffers( 1, &t->fbo[i] );
		gles.BindFramebuffer( GL_FRAMEBUFFER, t->fbo[i] );
		gles.FramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->img[i].image, 0 );
		gles.FramebufferRenderbuffer( GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depthRb );
		if( gles.CheckFramebufferStatus( GL_FRAMEBUFFER ) != GL_FRAMEBUFFER_COMPLETE )
		{
			XRLOG( "[xr] framebuffer %u incomplete", i );
			goto fail;
		}
	}
	gles.BindFramebuffer( GL_FRAMEBUFFER, 0 );
	return qtrue;

fail:
	return qfalse;
}

static void releaseTarget( target_t *t );

static qboolean acquireTarget( target_t *t )
{
	XrSwapchainImageAcquireInfo ai = { XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
	XrSwapchainImageWaitInfo wi = { XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
	XrResult r1, r2 = XR_SUCCESS;
	static int logged;

	t->acquired = qfalse;
	wi.timeout = XR_INFINITE_DURATION;
	r1 = xrAcquireSwapchainImage( t->sc, &ai, &t->idx );
	if( XR_SUCCEEDED( r1 ) )
	{
		r2 = xrWaitSwapchainImage( t->sc, &wi );
		t->acquired = qtrue;			// acquired: it has to be released even if the wait failed
		if( XR_FAILED( r2 ) || r2 == XR_TIMEOUT_EXPIRED )
		{
			if( logged++ < 20 )
				XRLOG( "[xr] %s: wait failed (%d), image %u", t->name, (int)r2, t->idx );
			releaseTarget( t );
			return qfalse;
		}
		return qtrue;
	}
	if( logged++ < 20 )
		XRLOG( "[xr] %s: acquire failed (%d)", t->name, (int)r1 );
	return qfalse;
}

static void releaseTarget( target_t *t )
{
	XrSwapchainImageReleaseInfo ri = { XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
	if( t->acquired )
		xrReleaseSwapchainImage( t->sc, &ri );
	t->acquired = qfalse;
}

static void destroyAll( void )
{
	int i;
	for( i = 0; i < 2; i++ )
		if( tgtEye[i].sc ) xrDestroySwapchain( tgtEye[i].sc );
	if( tgtHud.sc ) xrDestroySwapchain( tgtHud.sc );
	if( xrHeadSpace ) xrDestroySpace( xrHeadSpace );
	if( xrLocal ) xrDestroySpace( xrLocal );
	if( xrSess ) xrDestroySession( xrSess );
	if( xrInst ) xrDestroyInstance( xrInst );
	memset( tgtEye, 0, sizeof( tgtEye ) );
	memset( &tgtHud, 0, sizeof( tgtHud ) );
	xrHeadSpace = xrLocal = XR_NULL_HANDLE;
	xrSess = XR_NULL_HANDLE;
	xrInst = XR_NULL_HANDLE;
	xrReady = xrRunning = qfalse;
}

/*
==================
XR_Init

Called once the GL context exists.  Sets *w / *h to the size of the render target (the engine then
renders at that size).  Returns qfalse when VR is not available.
==================
*/
qboolean XR_Init( int *w, int *h )
{
	PFN_xrInitializeLoaderKHR initLoader = NULL;
	PFN_xrGetOpenGLESGraphicsRequirementsKHR getReq = NULL;
	XrLoaderInitInfoAndroidKHR li = { XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR };
	XrInstanceCreateInfoAndroidKHR ica = { XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR };
	XrInstanceCreateInfo ici = { XR_TYPE_INSTANCE_CREATE_INFO };
	const char *exts[] = { XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME, XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME };
	XrSystemGetInfo sgi = { XR_TYPE_SYSTEM_GET_INFO };
	XrGraphicsRequirementsOpenGLESKHR req = { XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR };
	XrGraphicsBindingOpenGLESAndroidKHR gb = { XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR };
	XrSessionCreateInfo sci = { XR_TYPE_SESSION_CREATE_INFO };
	XrReferenceSpaceCreateInfo rsi = { XR_TYPE_REFERENCE_SPACE_CREATE_INFO };
	XrViewConfigurationView vcv[2];
	JNIEnv *env;
	JavaVM *vm = NULL;
	EGLDisplay dpy;
	EGLContext ctx;
	EGLint cfgId = 0, nCfg = 0;
	EGLint cfgAttr[3];
	EGLConfig cfg = NULL;
	uint32_t i, nFormats = 0, nViews = 0;
	int64_t *formats = NULL;
	int64_t fmt = 0;
	XrSystemProperties sp = { XR_TYPE_SYSTEM_PROPERTIES };
	float scale;

	if( xrTried )
		return xrReady;
	xrTried = qtrue;

	if( !Cvar_Get( "vr_enable", "1", CVAR_ARCHIVE )->integer )
	{
		XRLOG( "[xr] vr_enable 0: staying a flat app" );
		return qfalse;
	}

	env = (JNIEnv *)SDL_AndroidGetJNIEnv();
	if( !env || ( *env )->GetJavaVM( env, &vm ) != 0 || !vm )
		return qfalse;

	xrGetInstanceProcAddr( XR_NULL_HANDLE, "xrInitializeLoaderKHR", (PFN_xrVoidFunction *)&initLoader );
	if( !initLoader )
	{
		XRLOG( "[xr] no OpenXR loader entry point" );
		return qfalse;
	}
	li.applicationVM = vm;
	li.applicationContext = (jobject)SDL_AndroidGetActivity();
	if( XR_FAILED( initLoader( (XrLoaderInitInfoBaseHeaderKHR *)&li ) ) )
	{
		XRLOG( "[xr] loader init failed" );
		return qfalse;
	}

	ica.applicationVM = vm;
	ica.applicationActivity = (jobject)SDL_AndroidGetActivity();
	ici.next = &ica;
	Q_strncpyz( ici.applicationInfo.applicationName, "S4NDMoD", sizeof( ici.applicationInfo.applicationName ) );
	Q_strncpyz( ici.applicationInfo.engineName, "iortcw", sizeof( ici.applicationInfo.engineName ) );
	ici.applicationInfo.applicationVersion = 1;
	ici.applicationInfo.engineVersion = 1;
	ici.applicationInfo.apiVersion = XR_API_VERSION_1_0;
	ici.enabledExtensionCount = 2;
	ici.enabledExtensionNames = exts;
	XRCHECK( xrCreateInstance( &ici, &xrInst ) );

	sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
	XRCHECK( xrGetSystem( xrInst, &sgi, &xrSys ) );
	xrGetSystemProperties( xrInst, xrSys, &sp );
	XRLOG( "[xr] system: %s", sp.systemName );

	xrGetInstanceProcAddr( xrInst, "xrGetOpenGLESGraphicsRequirementsKHR", (PFN_xrVoidFunction *)&getReq );
	if( !getReq )
		goto fail;
	XRCHECK( getReq( xrInst, xrSys, &req ) );

	// the SDL window's context: the session is bound to it
	dpy = eglGetCurrentDisplay();
	ctx = eglGetCurrentContext();
	if( dpy == EGL_NO_DISPLAY || ctx == EGL_NO_CONTEXT )
	{
		XRLOG( "[xr] no current EGL context" );
		goto fail;
	}
	eglQueryContext( dpy, ctx, EGL_CONFIG_ID, &cfgId );
	cfgAttr[0] = EGL_CONFIG_ID;
	cfgAttr[1] = cfgId;
	cfgAttr[2] = EGL_NONE;
	if( !eglChooseConfig( dpy, cfgAttr, &cfg, 1, &nCfg ) || nCfg < 1 )
	{
		XRLOG( "[xr] could not find the EGL config" );
		goto fail;
	}
	gb.display = dpy;
	gb.config = cfg;
	gb.context = ctx;
	sci.next = &gb;
	sci.systemId = xrSys;
	XRCHECK( xrCreateSession( xrInst, &sci, &xrSess ) );

	rsi.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
	rsi.poseInReferenceSpace.orientation.w = 1.0f;
	XRCHECK( xrCreateReferenceSpace( xrSess, &rsi, &xrLocal ) );
	rsi.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
	XRCHECK( xrCreateReferenceSpace( xrSess, &rsi, &xrHeadSpace ) );

	// the render size: what the headset recommends, scaled down for the GPU
	for( i = 0; i < 2; i++ )
	{
		vcv[i].type = XR_TYPE_VIEW_CONFIGURATION_VIEW;
		vcv[i].next = NULL;
	}
	XRCHECK( xrEnumerateViewConfigurationViews( xrInst, xrSys, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &nViews, vcv ) );
	scale = Cvar_Get( "vr_renderScale", "0.75", CVAR_ARCHIVE )->value;
	if( scale < 0.3f ) scale = 0.3f;
	if( scale > 1.5f ) scale = 1.5f;
	eyeW = ( (int)( vcv[0].recommendedImageRectWidth * scale ) ) & ~1;
	eyeH = ( (int)( vcv[0].recommendedImageRectHeight * scale ) ) & ~1;

	XRCHECK( xrEnumerateSwapchainFormats( xrSess, 0, &nFormats, NULL ) );
	formats = (int64_t *)Z_Malloc( nFormats * sizeof( *formats ) );
	XRCHECK( xrEnumerateSwapchainFormats( xrSess, nFormats, &nFormats, formats ) );
	for( i = 0; i < nFormats; i++ )
		if( formats[i] == GL_RGBA8 ) fmt = formats[i];
	if( !fmt && nFormats )
		fmt = formats[0];
	Z_Free( formats );

#define F( r, n, a ) gles.n = (r ( * ) a)eglProc( "gl" #n );
	GLES_FUNCS
#undef F
	if( !gles.GenFramebuffers || !gles.BindFramebuffer || !gles.FramebufferTexture2D || !gles.GenRenderbuffers ||
		!gles.BindRenderbuffer || !gles.RenderbufferStorage || !gles.FramebufferRenderbuffer || !gles.CheckFramebufferStatus ||
		!gles.Viewport || !gles.Scissor || !gles.ClearColor || !gles.Clear || !gles.ColorMask || !gles.ReadPixels || !gles.GetError )
	{
		XRLOG( "[xr] GLES entry points missing" );
		goto fail;
	}

	// one depth+stencil buffer shared by every target (they are drawn one after the other)
	gles.GenRenderbuffers( 1, &depthRb );
	gles.BindRenderbuffer( GL_RENDERBUFFER, depthRb );
	gles.RenderbufferStorage( GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, eyeW, eyeH );
	gles.BindRenderbuffer( GL_RENDERBUFFER, 0 );

	tgtEye[0].name = "eyeL";
	tgtEye[1].name = "eyeR";
	tgtHud.name = "hud";
	if( !makeTarget( &tgtEye[0], fmt, eyeW, eyeH ) || !makeTarget( &tgtEye[1], fmt, eyeW, eyeH ) ||
		!makeTarget( &tgtHud, fmt, eyeW, eyeH ) )
		goto fail;

	if( !setupInput() )
		goto fail;

	Cvar_Get( "vr_gunx", "0", CVAR_ARCHIVE );
	Cvar_Get( "vr_guny", "0", CVAR_ARCHIVE );
	Cvar_Get( "vr_gunz", "0", CVAR_ARCHIVE );

	*w = eyeW;
	*h = eyeH;
	xrReady = qtrue;
	XRLOG( "[xr] ready: %dx%d per eye, %u swapchain images", eyeW, eyeH, tgtHud.n );
	return qtrue;

fail:
	destroyAll();
	XRLOG( "[xr] unavailable, staying a flat app" );
	return qfalse;
}

qboolean XR_Active( void )
{
	return xrReady && xrRunning;
}

static void pollEvents( void )
{
	XrEventDataBuffer ev;

	for( ;; )
	{
		ev.type = XR_TYPE_EVENT_DATA_BUFFER;
		ev.next = NULL;
		if( xrPollEvent( xrInst, &ev ) != XR_SUCCESS )
			break;

		if( ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED )
		{
			const XrEventDataSessionStateChanged *e = (const XrEventDataSessionStateChanged *)&ev;
			XRLOG( "[xr] session state %d", (int)e->state );

			switch( e->state )
			{
				case XR_SESSION_STATE_READY:
				{
					XrSessionBeginInfo bi = { XR_TYPE_SESSION_BEGIN_INFO };
					bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
					if( XR_SUCCEEDED( xrBeginSession( xrSess, &bi ) ) )
						xrRunning = qtrue;
					break;
				}
				case XR_SESSION_STATE_STOPPING:
					xrEndSession( xrSess );
					xrRunning = qfalse;
					break;
				case XR_SESSION_STATE_EXITING:
				case XR_SESSION_STATE_LOSS_PENDING:
					xrRunning = qfalse;
					Cbuf_ExecuteText( EXEC_APPEND, "quit\n" );
					break;
				default:
					break;
			}
		}
	}
}

// ---------------------------------------------------------------------------------------------
// head and eye poses, in the game's coordinates
//
// OpenXR: x right, y up, -z forward (metres).  Quake: x forward, y left, z up (units).
// ---------------------------------------------------------------------------------------------

static void quatAxes( const XrQuaternionf *q, float r[3][3] )
{
	// r[0] = rotated right (1,0,0), r[1] = rotated up (0,1,0), r[2] = rotated back (0,0,1)
	float x = q->x, y = q->y, z = q->z, w = q->w;

	r[0][0] = 1 - 2 * ( y * y + z * z );  r[0][1] = 2 * ( x * y + w * z );      r[0][2] = 2 * ( x * z - w * y );
	r[1][0] = 2 * ( x * y - w * z );      r[1][1] = 1 - 2 * ( x * x + z * z );  r[1][2] = 2 * ( y * z + w * x );
	r[2][0] = 2 * ( x * z + w * y );      r[2][1] = 2 * ( y * z - w * x );      r[2][2] = 1 - 2 * ( x * x + y * y );
}

static void toGame( const float v[3], vec3_t out )
{
	out[0] = -v[2];
	out[1] = -v[0];
	out[2] = v[1];
}

static void gripCorrect( XrPosef *r, const XrPosef *l );

static void computePose( const XrPosef *pose, xrEyeView_t *e, float bodyYaw )
{
	float r[3][3], neg[3], f[3];
	vec3_t fwd, left, up, p;
	float sy = sin( DEG2RAD( bodyYaw ) ), cy = cos( DEG2RAD( bodyYaw ) );
	float unitsPerMeter = Cvar_Get( "vr_unitsPerMeter", "37", CVAR_ARCHIVE )->value;
	float pos[3];
	int i;

	quatAxes( &pose->orientation, r );

	f[0] = -r[2][0]; f[1] = -r[2][1]; f[2] = -r[2][2];
	toGame( f, fwd );
	neg[0] = -r[0][0]; neg[1] = -r[0][1]; neg[2] = -r[0][2];
	toGame( neg, left );
	toGame( r[1], up );

	pos[0] = pose->position.x - refPos[0];
	pos[1] = pose->position.y - refPos[1];
	pos[2] = pose->position.z - refPos[2];
	toGame( pos, p );
	VectorScale( p, unitsPerMeter, p );

	// spin the tracking space by the body's yaw
#define ROT( a ) do { float x_ = (a)[0], y_ = (a)[1]; (a)[0] = x_ * cy - y_ * sy; (a)[1] = x_ * sy + y_ * cy; } while( 0 )
	ROT( fwd ); ROT( left ); ROT( up ); ROT( p );
#undef ROT

	for( i = 0; i < 3; i++ )
	{
		e->axis[0][i] = fwd[i];
		e->axis[1][i] = left[i];
		e->axis[2][i] = up[i];
		e->offset[i] = p[i];
	}
	e->valid = qtrue;
}

static void computeEye( const XrView *v, xrEyeView_t *e, float bodyYaw )
{
	computePose( &v->pose, e, bodyYaw );
	e->tanL = tan( v->fov.angleLeft );
	e->tanR = tan( v->fov.angleRight );
	e->tanU = tan( v->fov.angleUp );
	e->tanD = tan( v->fov.angleDown );
}

/*
==================
XR_Poll

Once per frame, before anything else: the session state (it only starts once the headset says so).
==================
*/
void XR_Poll( void )
{
	if( xrReady )
		pollEvents();
}

/*
==================
XR_FrameBegin

Start of an engine frame: run the XR frame loop's wait/begin, read the head and eye poses and get
the render targets.  world = the 3D view is going to be drawn (as opposed to just the menu).
==================
*/
void XR_FrameBegin( qboolean world )
{
	XrFrameState fs = { XR_TYPE_FRAME_STATE };
	XrFrameBeginInfo bi = { XR_TYPE_FRAME_BEGIN_INFO };
	XrViewState vs = { XR_TYPE_VIEW_STATE };
	XrViewLocateInfo vli = { XR_TYPE_VIEW_LOCATE_INFO };
	XrSpaceLocation hl = { XR_TYPE_SPACE_LOCATION };
	uint32_t n = 0;

	frameOpen = qfalse;
	if( !xrReady )
		return;

	{
		// "vr_active" tells cgame the stereo world is up (crosshair off, weapon held in the hand); a flat
		// screen (spectating, play of the game) and menus play as the normal 2D game
		static int lastActive = -1;
		int now = ( XR_Active() && world ) ? 1 : 0;
		if( now != lastActive )
		{
			Cvar_Set( "vr_active", now ? "1" : "0" );
			lastActive = now;
		}
	}
	pollEvents();
	if( !xrRunning )
		return;

	if( XR_FAILED( xrWaitFrame( xrSess, NULL, &fs ) ) )
		return;
	xrLastTime = fs.predictedDisplayTime;
	if( XR_FAILED( xrBeginFrame( xrSess, &bi ) ) )
		return;
	frameOpen = qtrue;
	frameRender = fs.shouldRender ? qtrue : qfalse;
	frameWorld = world;
	viewsValid = qfalse;

	if( !frameRender )
		return;

	// head
	headValid = qfalse;
	if( XR_SUCCEEDED( xrLocateSpace( xrHeadSpace, xrLocal, xrLastTime, &hl ) ) &&
		( hl.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT ) &&
		( hl.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT ) )
	{
		float r[3][3], f[3];
		vec3_t g;

		quatAxes( &hl.pose.orientation, r );
		f[0] = -r[2][0]; f[1] = -r[2][1]; f[2] = -r[2][2];
		toGame( f, g );
		headYaw = RAD2DEG( atan2( g[1], g[0] ) );
		headPitch = -RAD2DEG( asin( Com_Clamp( -1.0f, 1.0f, g[2] ) ) );
		headValid = qtrue;
		headPosT[0] = hl.pose.position.x;
		headPosT[1] = hl.pose.position.y;
		headPosT[2] = hl.pose.position.z;
		headPosValid = qtrue;

		if( !refSet )
		{
			refPos[0] = hl.pose.position.x;
			refPos[1] = hl.pose.position.y;
			refPos[2] = hl.pose.position.z;
			refSet = qtrue;
		}
	}

	// eyes
	for( n = 0; n < 2; n++ )
		xrViews[n].type = XR_TYPE_VIEW;
	vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
	vli.displayTime = xrLastTime;
	vli.space = xrLocal;
	if( XR_SUCCEEDED( xrLocateViews( xrSess, &vli, &vs, 2, &n, xrViews ) ) && n == 2 &&
		( vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT ) &&
		( vs.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT ) )
	{
		viewsValid = qtrue;
		computeEye( &xrViews[0], &eyes[0], xr_bodyYaw );
		computeEye( &xrViews[1], &eyes[1], xr_bodyYaw );
	}

	// the weapon hand
	xr_hand.valid = qfalse;
	xr_offhand.valid = qfalse;
	{
		XrSpaceLocation al = { XR_TYPE_SPACE_LOCATION }, ll = { XR_TYPE_SPACE_LOCATION };
		qboolean rv = XR_SUCCEEDED( xrLocateSpace( aimSpace[1], xrLocal, xrLastTime, &al ) ) &&
			( al.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT ) &&
			( al.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT );
		qboolean lv = XR_SUCCEEDED( xrLocateSpace( aimSpace[0], xrLocal, xrLastTime, &ll ) ) &&
			( ll.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT ) &&
			( ll.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT );

		if( lv )
			computePose( &ll.pose, &xr_offhand, xr_bodyYaw );
		if( rv )
		{
			// held with both hands: the weapon is drawn along the line between them
			if( lv && xr_gripped )
				gripCorrect( &al.pose, &ll.pose );
			computePose( &al.pose, &xr_hand, xr_bodyYaw );
		}
	}

	acquireTarget( &tgtHud );
	if( world )
	{
		acquireTarget( &tgtEye[0] );
		acquireTarget( &tgtEye[1] );
	}

	// the HUD starts out empty each frame
	if( tgtHud.acquired )
	{
		gles.BindFramebuffer( GL_FRAMEBUFFER, tgtHud.fbo[tgtHud.idx] );
		gles.ColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
		gles.Viewport( 0, 0, eyeW, eyeH );
		gles.Scissor( 0, 0, eyeW, eyeH );
		gles.ClearColor( 0, 0, 0, 0 );
		gles.Clear( GL_COLOR_BUFFER_BIT );
		gles.ClearColor( 0, 0, 0, 1 );		// what the engine expects it to be
	}
}

/*
==================
XR_PassBegin / XR_PassEnd

Around one SCR_DrawScreenField: which picture the engine is drawing.
==================
*/
void XR_PassBegin( int pass )
{
	xr_pass = pass;
	Cvar_Set( "vr_pass", ( pass == XR_PASS_LEFT ) ? "0" : ( pass == XR_PASS_RIGHT ) ? "1" : "2" );	// cgame draws the scope's view in the left pass only
	if( pass == XR_PASS_LEFT || pass == XR_PASS_RIGHT )
		xr_eye = eyes[pass == XR_PASS_RIGHT];
	XR_BindTarget( qfalse );
}

void XR_PassEnd( void )
{
	if( frameOpen )
		gles.ColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	xr_pass = XR_PASS_NONE;
}

/*
==================
XR_BindTarget

Called by the renderer's backend when it starts the 3D view (is2D false) or the 2D drawing (true).
==================
*/
void XR_BindTarget( qboolean is2D )
{
	int eye;
	qboolean toHud, writeColor = qtrue;

	if( xr_pass == XR_PASS_NONE || !frameOpen )
		return;

	eye = ( xr_pass == XR_PASS_RIGHT );
	toHud = ( xr_pass == XR_PASS_MENU ) || ( is2D && xr_pass == XR_PASS_RIGHT );
	if( is2D && xr_pass == XR_PASS_LEFT )
		writeColor = qfalse;			// the HUD is drawn once, with the right eye's pass

	if( toHud )
	{
		if( !tgtHud.acquired )
			return;
		gles.BindFramebuffer( GL_FRAMEBUFFER, tgtHud.fbo[tgtHud.idx] );
	}
	else
	{
		if( !tgtEye[eye].acquired )
		{
			// no eye image (the headset is not ready): draw nowhere visible
			if( !tgtHud.acquired )
				return;
			gles.BindFramebuffer( GL_FRAMEBUFFER, tgtHud.fbo[tgtHud.idx] );
			writeColor = qfalse;
		}
		else
			gles.BindFramebuffer( GL_FRAMEBUFFER, tgtEye[eye].fbo[tgtEye[eye].idx] );
	}
	gles.ColorMask( writeColor, writeColor, writeColor, writeColor );
}

/*
==================
XR_FrameEnd

Hand the finished pictures to the compositor.
==================
*/
void XR_FrameEnd( void )
{
	XrFrameEndInfo ei = { XR_TYPE_FRAME_END_INFO };
	XrCompositionLayerProjection proj = { XR_TYPE_COMPOSITION_LAYER_PROJECTION };
	XrCompositionLayerProjectionView pv[2];
	XrCompositionLayerQuad quad = { XR_TYPE_COMPOSITION_LAYER_QUAD };
	const XrCompositionLayerBaseHeader *layers[2];
	int count = 0, i;
	qboolean hudOk, eyesOk;

	if( !frameOpen )
		return;
	frameOpen = qfalse;

	gles.BindFramebuffer( GL_FRAMEBUFFER, 0 );
	gles.ColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );

	hudOk = tgtHud.acquired;
	{
		// diagnostics, once a second: what was drawn into each target
		static int frames;
		static int lastWorld;
		lastWorld += frameWorld;
		if( !Cvar_VariableIntegerValue( "vr_debug" ) )
			frames = lastWorld = 0;		// off: no read-back of the targets, no log
		else if( ++frames >= 90 )
		{
			unsigned char px[3][4] = { { 0 } };
			int k;
			for( k = 0; k < 2; k++ )
				if( tgtEye[k].acquired )
				{
					gles.BindFramebuffer( GL_FRAMEBUFFER, tgtEye[k].fbo[tgtEye[k].idx] );
					gles.ReadPixels( eyeW / 2, eyeH / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px[k] );
				}
			if( tgtHud.acquired )
			{
				gles.BindFramebuffer( GL_FRAMEBUFFER, tgtHud.fbo[tgtHud.idx] );
				gles.ReadPixels( eyeW / 2, eyeH / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px[2] );
			}
			XRLOG( "[xr] diag: world=%d views=%d render=%d eyes=%d/%d hud=%d  centre L=%d,%d,%d,%d R=%d,%d,%d,%d HUD=%d,%d,%d,%d err=0x%x bodyYaw=%.0f",
				lastWorld, viewsValid, frameRender, tgtEye[0].acquired, tgtEye[1].acquired, tgtHud.acquired,
				px[0][0], px[0][1], px[0][2], px[0][3], px[1][0], px[1][1], px[1][2], px[1][3], px[2][0], px[2][1], px[2][2], px[2][3],
				gles.GetError(), xr_bodyYaw );
			frames = lastWorld = 0;
		}
	}
	eyesOk = frameWorld && viewsValid && frameRender && tgtEye[0].acquired && tgtEye[1].acquired;

	releaseTarget( &tgtEye[0] );
	releaseTarget( &tgtEye[1] );
	releaseTarget( &tgtHud );

	if( eyesOk )
	{
		for( i = 0; i < 2; i++ )
		{
			memset( &pv[i], 0, sizeof( pv[i] ) );
			pv[i].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
			pv[i].pose = xrViews[i].pose;
			pv[i].fov = xrViews[i].fov;
			pv[i].subImage.swapchain = tgtEye[i].sc;
			pv[i].subImage.imageRect.extent.width = eyeW;
			pv[i].subImage.imageRect.extent.height = eyeH;
		}
		proj.space = xrLocal;
		proj.viewCount = 2;
		proj.views = pv;
		layers[count++] = (const XrCompositionLayerBaseHeader *)&proj;
	}

	if( frameRender && hudOk )
	{
		quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
		quad.subImage.swapchain = tgtHud.sc;
		quad.subImage.imageRect.extent.width = eyeW;
		quad.subImage.imageRect.extent.height = eyeH;
		quad.pose.orientation.w = 1.0f;
		if( eyesOk )
		{
			// in the world: a small panel locked to the head, blended over the picture
			quad.space = xrHeadSpace;
			quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
			quad.pose.position.z = -HUD_DIST;
			quad.size.width = HUD_WIDTH;
			quad.size.height = HUD_HEIGHT;
		}
		else
		{
			// menus: a big panel hanging in the room
			quad.space = xrLocal;
			quad.layerFlags = 0;
			quad.pose.position.z = -MENU_DIST;
			quad.size.width = MENU_WIDTH;
			quad.size.height = MENU_HEIGHT;
		}
		layers[count++] = (const XrCompositionLayerBaseHeader *)&quad;
	}

	ei.displayTime = xrLastTime;
	ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
	ei.layerCount = count;
	ei.layers = count ? layers : NULL;
	xrEndFrame( xrSess, &ei );
}

/*
==================
XR_WorldReady

True when this frame can draw the 3D view per eye.
==================
*/
qboolean XR_WorldReady( void )
{
	return frameOpen && viewsValid && frameWorld && tgtEye[0].acquired && tgtEye[1].acquired;
}

static qboolean binocRaised;	// the left hand is up at the eyes with the grip held: the binoculars are up

/*
==================
XR_ApplyAim

Called while the player's command is made.  The player aims with the right controller: the view angles
(what the server fires along) become the controller's direction, and the body is turned by the
sticks/mouse.  Walking goes the way the head faces.

  viewangles   the command's view angles (in: the player's input has been added)
  yawBefore    their yaw before this frame's input
  deltaYaw     the server's delta angle (view = command + delta)
  forward/right  the walking command, turned to the head's direction
==================
*/
void XR_ApplyAim( float *viewangles, float yawBefore, float deltaYaw, float deltaPitch, qboolean inGame, signed char *forward, signed char *right )
{
	static qboolean bodyInit;
	static float bodyWorld, lastDelta;
	float aimYaw, aimPitch, stick, a, c, sn, f, r;
	int k;
	vec3_t g;
	float rr[3][3], fv[3];

	if( !inGame )
		bodyInit = qfalse;
	if( !XR_Active() || !inGame || !headValid || !pad.aimValid[1] )
		return;

	// where the barrel points, in tracking space: the controller's own axes (forward is -Z, left is -X, up is +Y),
	// weighted by the barrel's direction in the controller's frame (straight ahead unless the weapon model says otherwise)
	quatAxes( &pad.aim[1].orientation, rr );
	for( k = 0; k < 3; k++ )
		fv[k] = xr_barrel[0] * -rr[2][k] + xr_barrel[1] * -rr[0][k] + xr_barrel[2] * rr[1][k];
	toGame( fv, g );
	aimYaw = RAD2DEG( atan2( g[1], g[0] ) );
	aimPitch = -RAD2DEG( asin( Com_Clamp( -1.0f, 1.0f, g[2] ) ) );
	if( binocRaised )
	{
		// the binoculars look the way the head does (as real ones do, whatever angle the hand is held at), and a fire
		// mission ("fire for effect": the trigger while zoomed) lands where they look
		aimYaw = headYaw;
		aimPitch = headPitch;
	}

	stick = AngleSubtract( viewangles[YAW], yawBefore );
	if( !bodyInit )
	{
		// start facing the way the player already is
		bodyWorld = viewangles[YAW] + deltaYaw - headYaw;
		lastDelta = deltaYaw;
		bodyInit = qtrue;
		stick = 0;
	}
	bodyWorld += stick + AngleSubtract( deltaYaw, lastDelta );
	lastDelta = deltaYaw;

	viewangles[YAW] = AngleNormalize180( bodyWorld + aimYaw - deltaYaw );
	viewangles[PITCH] = AngleNormalize180( aimPitch - deltaPitch );
	xr_bodyYaw = bodyWorld;

	// walk the way the head faces: the command is relative to the aim direction
	a = DEG2RAD( headYaw - aimYaw );
	c = cos( a );
	sn = sin( a );
	f = *forward;
	r = *right;
	*forward = (signed char)Com_Clamp( -127.0f, 127.0f, f * c + r * sn );
	*right = (signed char)Com_Clamp( -127.0f, 127.0f, -f * sn + r * c );
}

void XR_Recenter( void )
{
	refSet = qfalse;
}

// ---------------------------------------------------------------------------------------------
// controllers
// ---------------------------------------------------------------------------------------------

static float getFloat( XrAction a, int hand )
{
	XrActionStateGetInfo gi = { XR_TYPE_ACTION_STATE_GET_INFO };
	XrActionStateFloat st = { XR_TYPE_ACTION_STATE_FLOAT };
	gi.action = a;
	gi.subactionPath = handPath[hand];
	if( XR_SUCCEEDED( xrGetActionStateFloat( xrSess, &gi, &st ) ) && st.isActive )
		return st.currentState;
	return 0.0f;
}

static qboolean getBool( XrAction a, int hand )
{
	XrActionStateGetInfo gi = { XR_TYPE_ACTION_STATE_GET_INFO };
	XrActionStateBoolean st = { XR_TYPE_ACTION_STATE_BOOLEAN };
	gi.action = a;
	gi.subactionPath = hand >= 0 ? handPath[hand] : XR_NULL_PATH;
	if( XR_SUCCEEDED( xrGetActionStateBoolean( xrSess, &gi, &st ) ) && st.isActive )
		return st.currentState ? qtrue : qfalse;
	return qfalse;
}


// ---------------------------------------------------------------------------------------------
// two-handed weapons
//
// A weapon that takes both hands is held by squeezing the left grip with the left hand on the
// weapon's fore end (anywhere between the right hand and just past the muzzle).  While held, the
// line from the right hand to the left hand is where the weapon points, which is far steadier than
// one wrist, and the weapon is drawn along it.  vr_twohand: 0 = off, 1 = steadies the aim when held,
// 2 = the weapon will not fire unless it is held with both hands.
// ---------------------------------------------------------------------------------------------

static void quatMul( const XrQuaternionf *a, const XrQuaternionf *b, XrQuaternionf *o )
{
	o->w = a->w * b->w - a->x * b->x - a->y * b->y - a->z * b->z;
	o->x = a->w * b->x + a->x * b->w + a->y * b->z - a->z * b->y;
	o->y = a->w * b->y - a->x * b->z + a->y * b->w + a->z * b->x;
	o->z = a->w * b->z + a->x * b->y - a->y * b->x + a->z * b->w;
}

// where the barrel points, in tracking space, for a controller orientation
static void barrelTracking( const XrQuaternionf *q, float out[3] )
{
	float rr[3][3];
	int k;

	quatAxes( q, rr );
	for( k = 0; k < 3; k++ )
		out[k] = xr_barrel[0] * -rr[2][k] + xr_barrel[1] * -rr[0][k] + xr_barrel[2] * rr[1][k];
}

static float vec3Len( const float v[3] ) { return sqrtf( v[0] * v[0] + v[1] * v[1] + v[2] * v[2] ); }

// turn the right controller's pose so the barrel lies along the line from the right hand to the left
static void gripCorrect( XrPosef *r, const XrPosef *l )
{
	float b[3], d[3], c[3], w, n;
	XrQuaternionf q, o;

	barrelTracking( &r->orientation, b );
	d[0] = l->position.x - r->position.x;
	d[1] = l->position.y - r->position.y;
	d[2] = l->position.z - r->position.z;
	n = vec3Len( d );
	if( n < 0.10f || vec3Len( b ) < 0.5f )
		return;				// hands on top of each other: the line means nothing
	d[0] /= n; d[1] /= n; d[2] /= n;
	n = vec3Len( b );
	b[0] /= n; b[1] /= n; b[2] /= n;

	c[0] = b[1] * d[2] - b[2] * d[1];
	c[1] = b[2] * d[0] - b[0] * d[2];
	c[2] = b[0] * d[1] - b[1] * d[0];
	w = 1.0f + b[0] * d[0] + b[1] * d[1] + b[2] * d[2];
	if( w < 0.0001f )
		return;				// pointing exactly backwards: leave it
	q.x = c[0]; q.y = c[1]; q.z = c[2]; q.w = w;
	n = sqrtf( q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w );
	q.x /= n; q.y /= n; q.z /= n; q.w /= n;
	quatMul( &q, &r->orientation, &o );
	r->orientation = o;
}

void XR_Haptic( int hand, float amplitude, float seconds )
{
	XrHapticVibration v = { XR_TYPE_HAPTIC_VIBRATION };
	XrHapticActionInfo hi = { XR_TYPE_HAPTIC_ACTION_INFO };

	if( !XR_Active() || actHaptic == XR_NULL_HANDLE || hand < 0 || hand > 1 )
		return;
	v.amplitude = amplitude;
	v.duration = (XrDuration)( seconds * 1000000000.0 );
	v.frequency = XR_FREQUENCY_UNSPECIFIED;
	hi.action = actHaptic;
	hi.subactionPath = handPath[hand];
	xrApplyHapticFeedback( xrSess, &hi, (const XrHapticBaseHeader *)&v );
}

float XR_Squeeze( int hand )
{
	return ( hand >= 0 && hand <= 1 ) ? pad.squeeze[hand] : 0.0f;
}

qboolean XR_FireBlocked( void )
{
	// (with the binoculars up in the left hand the weapon hand's trigger is the fire mission, held two-handed weapon or not)
	return ( xr_twoHanded && !xr_gripped && !binocRaised && Cvar_Get( "vr_twohand", "2", CVAR_ARCHIVE )->integer >= 2 ) ? qtrue : qfalse;
}

// once per frame, after the controllers are read: grab / let go, and turn the right pose onto the grip line
static void updateGrip( void )
{
	static float lastSqueeze, lastTrigger;
	float rel[3], b[3], n, t, dist, sep, perp[3], L, radius, upm;
	qboolean was = xr_gripped;
	int mode = Cvar_Get( "vr_twohand", "2", CVAR_ARCHIVE )->integer;
	float sq = pad.squeeze[0];

	if( !xr_twoHanded || mode <= 0 || !pad.aimValid[0] || !pad.aimValid[1] )
	{
		xr_gripped = qfalse;
		if( was && xr_twoHanded )
			XR_Haptic( 0, 0.2f, 0.05f );
		lastSqueeze = sq;
		lastTrigger = pad.trigger[1];
		return;
	}

	upm = Cvar_Get( "vr_unitsPerMeter", "37", CVAR_ARCHIVE )->value;
	if( upm < 1.0f )
		upm = 37.0f;
	L = Com_Clamp( 0.30f, 1.0f, xr_muzzleDist / upm );
	radius = Cvar_Get( "vr_gripRadius", "0.14", CVAR_ARCHIVE )->value;

	rel[0] = pad.aim[0].position.x - pad.aim[1].position.x;
	rel[1] = pad.aim[0].position.y - pad.aim[1].position.y;
	rel[2] = pad.aim[0].position.z - pad.aim[1].position.z;
	sep = vec3Len( rel );
	barrelTracking( &pad.aim[1].orientation, b );
	n = vec3Len( b );
	if( n > 0.0001f ) { b[0] /= n; b[1] /= n; b[2] /= n; }
	t = rel[0] * b[0] + rel[1] * b[1] + rel[2] * b[2];
	perp[0] = rel[0] - b[0] * t; perp[1] = rel[1] - b[1] * t; perp[2] = rel[2] - b[2] * t;
	dist = vec3Len( perp );

	if( !xr_gripped )
	{
		// a grab has to start on the weapon: the grip goes down while the hand is there
		if( sq >= 0.6f && lastSqueeze < 0.6f && t > 0.10f && t < L + 0.10f && dist < radius )
		{
			xr_gripped = qtrue;
			XR_Haptic( 0, 0.6f, 0.06f );
			XR_Haptic( 1, 0.3f, 0.04f );
		}
	}
	else if( sq < 0.35f || sep > 1.0f )
	{
		xr_gripped = qfalse;
		XR_Haptic( 0, 0.25f, 0.05f );
	}

	// a trigger pulled on a weapon that is not held properly: a short click on the hand, so it is clear why nothing fired
	if( !xr_gripped && mode >= 2 && pad.trigger[1] > 0.7f && lastTrigger <= 0.7f )
		XR_Haptic( 1, 0.15f, 0.03f );

	lastSqueeze = sq;
	lastTrigger = pad.trigger[1];

	if( xr_gripped )
		gripCorrect( &pad.aim[1], &pad.aim[0] );
}


// ---------------------------------------------------------------------------------------------
// holsters and the magazine pouch
//
// Places on the body, fixed to the head's heading (they turn with the player, and a crouch carries them
// down).  One weapon is out at a time: a grab with the right hand (the right grip going down with the hand
// inside a holster) takes that weapon, and what was in the hand goes back to its holster.
//
//   right hip     pistol                     left hip      knife
//   over the right shoulder  primary         left chest    grenades
//   right chest   syringe / pliers / smoke   belt, right   dynamite / medkit / ammo
//
// The magazine: the left hand moves down from the weapon (about 20 to 55 cm below the right hand), the grip goes down to
// take it, and it is pushed into the weapon with that hand.
// The client picks the events up: XR_TakeBank, XR_TakeEvents.
// ---------------------------------------------------------------------------------------------


static int xrBankEvent;
static int holsterZoneNow = -1;		// the holster the right hand is in, -1 = none

int XR_TakeEvents( void )
{
	int e = xrEvents;

	xrEvents = 0;
	return e;
}

int XR_TakeBank( void )
{
	int e = xrBankEvent;

	xrBankEvent = 0;
	return e;
}

// a hand relative to the head, along the head's heading: forward, left, up (metres)
static qboolean handInHeadFrame( int hand, float out[3] )
{
	float rel[3], c, s;
	vec3_t g;

	if( !headPosValid || !pad.aimValid[hand] )
		return qfalse;
	rel[0] = pad.aim[hand].position.x - headPosT[0];
	rel[1] = pad.aim[hand].position.y - headPosT[1];
	rel[2] = pad.aim[hand].position.z - headPosT[2];
	toGame( rel, g );
	c = cos( DEG2RAD( headYaw ) );
	s = sin( DEG2RAD( headYaw ) );
	out[0] = g[0] * c + g[1] * s;
	out[1] = -g[0] * s + g[1] * c;
	out[2] = g[2];
	return qtrue;
}

// how far into a zone (a sphere) the point is: below 1 = inside
static float zoneFill( const float p[3], float fwd, float left, float up, float radius )
{
	float d[3];

	d[0] = p[0] - fwd; d[1] = p[1] - left; d[2] = p[2] - up;
	return vec3Len( d ) / radius;
}

// the holsters, in the head's frame (forward, left, up, radius in metres), and the weapon bank each takes
static const struct { float fwd, left, up, r; int bank; const char *name; } holster[] = {
	{  0.00f, -0.26f, -0.72f, 0.20f, 2, "pistol" },
	{  0.00f,  0.26f, -0.72f, 0.20f, 1, "knife" },
	{ -0.16f, -0.22f, -0.08f, 0.22f, 3, "primary" },
	{  0.14f,  0.20f, -0.30f, 0.14f, 4, "grenades" },
	{  0.14f, -0.20f, -0.30f, 0.14f, 5, "special" },
	{  0.16f, -0.08f, -0.52f, 0.14f, 6, "special 2" },
	{  0.15f,  0.10f, -0.50f, 0.10f, 7, "magazines" },	// only drawn: the magazine is taken from below the weapon
};
#define NUM_HOLSTERS ( (int)( sizeof( holster ) / sizeof( holster[0] ) ) )

static qboolean magHeld;		// the left hand is carrying a magazine to the weapon
qboolean xr_gunRaised;			// the weapon hand is up at the eye, pointing the way the head looks: aiming down it

// where the left hand takes a magazine: beside and a little below the weapon hand (head frame: forward, left, up, in
// metres), well clear of the belt and the packs on the hip
#define MAG_FWD  -0.02f
#define MAG_LEFT  0.22f
#define MAG_UP   -0.20f
#define MAG_R     0.17f
static int loadStart, lastPulse;	// when the held magazine went into the weapon (ms), when the last buzz was felt

static void updatePouches( void )
{
	static float lastSqL, lastSqR;
	static int lastZone = -1;
	float sqL = pad.squeeze[0], sqR = pad.squeeze[1], p[3], scale;
	qboolean risingL = ( sqL >= 0.6f && lastSqL < 0.6f ) ? qtrue : qfalse;
	qboolean risingR = ( sqR >= 0.6f && lastSqR < 0.6f ) ? qtrue : qfalse;
	int i;

	lastSqL = sqL;
	lastSqR = sqR;
	if( !pad.aimValid[0] || !pad.aimValid[1] )
	{
		magHeld = qfalse;
		lastZone = -1;
		xr_gunRaised = qfalse;
		binocRaised = qfalse;
		return;
	}
	scale = Cvar_Get( "vr_pouchScale", "1", CVAR_ARCHIVE )->value;
	if( scale < 0.3f )
		scale = 0.3f;

	// the right hand: a holster
	if( handInHeadFrame( 1, p ) )
	{
		int zone = -1;
		float best = 1.0f;

		for( i = 0; i < NUM_HOLSTERS; i++ )
		{
			float f;

			if( holster[i].bank > 6 )
				continue;
			f = zoneFill( p, holster[i].fwd, holster[i].left, holster[i].up, holster[i].r * scale );

			if( f < best )
			{
				best = f;
				zone = i;
			}
		}
		// a short tick when the hand reaches a holster, so it can be found without looking
		if( zone != lastZone && zone >= 0 && sqR < 0.3f )
			XR_Haptic( 1, 0.12f, 0.02f );
		lastZone = zone;
		holsterZoneNow = zone;

		{
			// the weapon brought up to the eye and pointed ahead: aiming (a scoped rifle then raises its scope)
			// ... measured along the gaze, whichever way the head is tilted: aiming down a slope the eye line points down, and
			// the hand that comes up to the eye is down with it
			float yaw = DEG2RAD( headYaw + xr_bodyYaw ), pit = DEG2RAD( headPitch );
			float gx = cos( pit ) * cos( yaw ), gy = cos( pit ) * sin( yaw ), gz = -sin( pit );	// the gaze, in the world
			float lg[3] = { cos( pit ), 0.0f, -sin( pit ) };										// the gaze, in the head-yaw frame of p
			float along = p[0] * lg[0] + p[1] * lg[1] + p[2] * lg[2];
			float off[3] = { p[0] - along * lg[0], p[1] - along * lg[1], p[2] - along * lg[2] };
			float lateral = sqrtf( off[0] * off[0] + off[1] * off[1] + off[2] * off[2] );

			xr_gunRaised = ( along > 0.0f && along < 0.6f && lateral < 0.3f &&
							 xr_hand.axis[0][0] * gx + xr_hand.axis[0][1] * gy + xr_hand.axis[0][2] * gz > 0.7f ) ? qtrue : qfalse;
		}

		if( risingR && zone >= 0 && pad.trigger[1] < 0.3f )
		{
			if( Cvar_VariableIntegerValue( "vr_debug" ) )
				Com_Printf( "[xr] holster grab: %s (fwd=%.2f left=%.2f up=%.2f)\n", holster[zone].name, p[0], p[1], p[2] );
			xrBankEvent = holster[zone].bank;
		}
	}
	else
	{
		lastZone = -1;
		holsterZoneNow = -1;
		xr_gunRaised = qfalse;
	}

	// the left hand brought up to the eyes with the grip held: the binoculars
	{
		float pl[3];

		binocRaised = qfalse;
		if( !xr_gripped && !magHeld && sqL >= 0.6f && handInHeadFrame( 0, pl ) )
		{
			float d[3];

			d[0] = pl[0] - 0.18f; d[1] = pl[1]; d[2] = pl[2];
			if( vec3Len( d ) < 0.17f )
				binocRaised = qtrue;
		}
	}

	// the left hand: the magazine pouch, and the magazine
	if( xr_gripped )
	{
		magHeld = qfalse;
		loadStart = 0;
		xr_loadProgress = 0;
		return;
	}
	if( magHeld )
	{
		float rel[3], b[3], n, t, dist, upm = Cvar_Get( "vr_unitsPerMeter", "37", CVAR_ARCHIVE )->value;

		if( sqL < 0.35f || !xr_reloadable )
		{
			magHeld = qfalse;				// dropped it
			xr_loadProgress = 0;
			XR_Haptic( 0, 0.2f, 0.04f );
			return;
		}
		if( upm < 1.0f )
			upm = 37.0f;
		rel[0] = pad.aim[0].position.x - pad.aim[1].position.x;
		rel[1] = pad.aim[0].position.y - pad.aim[1].position.y;
		rel[2] = pad.aim[0].position.z - pad.aim[1].position.z;
		barrelTracking( &pad.aim[1].orientation, b );
		n = vec3Len( b );
		if( n > 0.0001f ) { b[0] /= n; b[1] /= n; b[2] /= n; }
		t = rel[0] * b[0] + rel[1] * b[1] + rel[2] * b[2];
		{
			float perp[3] = { rel[0] - b[0] * t, rel[1] - b[1] * t, rel[2] - b[2] * t };
			dist = vec3Len( perp );
		}
		// pushed into the weapon: the hand is on it, just behind the right hand to a hand's length in front
		if( t > -0.08f && t < 0.24f && dist < 0.10f )
		{
			int now = Sys_Milliseconds();

			if( xr_loadHold > 0 )
			{
				// a weapon that takes time to load (the Venom's belt): the magazine has to be kept in place until it is done
				if( !loadStart )
				{
					loadStart = now;
					lastPulse = now;
					XR_Haptic( 0, 0.5f, 0.05f );
				}
				xr_loadProgress = Com_Clamp( 0.0f, 1.0f, (float)( now - loadStart ) / (float)xr_loadHold );
				if( now - lastPulse >= 200 )
				{
					lastPulse = now;
					XR_Haptic( 0, 0.15f + 0.25f * xr_loadProgress, 0.03f );
				}
				if( xr_loadProgress < 1.0f )
					return;
			}
			loadStart = 0;
			xr_loadProgress = 0;
			magHeld = qfalse;
			xrEvents |= XR_EVT_RELOAD;
			XR_Haptic( 0, 0.9f, 0.08f );
			XR_Haptic( 1, 0.9f, 0.08f );
		}
		else
		{
			// taken out of the weapon part way: it starts again
			loadStart = 0;
			xr_loadProgress = 0;
		}
		return;
	}

	if( xr_reloadable )
	{
		static qboolean wasInZone;
		float pr[3], pl[3], dist = 9.0f;
		qboolean inZone = qfalse;

		if( handInHeadFrame( 1, pr ) && handInHeadFrame( 0, pl ) )
		{
			float d[3];

			d[0] = pl[0] - pr[0] - MAG_FWD;
			d[1] = pl[1] - pr[1] - MAG_LEFT;
			d[2] = pl[2] - pr[2] - MAG_UP;
			dist = vec3Len( d );
			inZone = ( dist < MAG_R * scale ) ? qtrue : qfalse;
		}

		// a tick as the hand comes down into place, so the magazine can be found without looking
		if( inZone && !wasInZone && sqL < 0.3f )
			XR_Haptic( 0, 0.12f, 0.02f );
		wasInZone = inZone;

		if( risingL && inZone )
		{
			if( Cvar_VariableIntegerValue( "vr_debug" ) )
				Com_Printf( "[xr] magazine grab: %.2f m from the magazine spot\n", dist );
			magHeld = qtrue;
			XR_Haptic( 0, 0.5f, 0.05f );
		}
	}
}


// ---------------------------------------------------------------------------------------------
// throwing the weapon down
//
// Deliberate, so it cannot happen in a fight: the primary weapon is in hand, the right grip has been held for
// 0.6 seconds away from every holster with the trigger untouched and the left hand off the weapon (a buzz says
// it is ready), and then the hand is thrown down fast: at least 28 cm in a quarter of a second, mostly straight down.
// The server decides what can be dropped (the primary weapons only).  vr_dropGesture 0 turns it off.
// ---------------------------------------------------------------------------------------------

#define DROP_HIST 24

static void updateDrop( void )
{
	static struct { int t; float p[3]; } hist[DROP_HIST];
	static int n, count, holdSince, armedAt;
	static qboolean armed, spent;
	int now = Sys_Milliseconds(), i;
	qboolean ok;

	if( !pad.aimValid[1] )
	{
		count = 0;
		holdSince = 0;
		armed = qfalse;
		return;
	}
	hist[n % DROP_HIST].t = now;
	hist[n % DROP_HIST].p[0] = pad.aim[1].position.x;
	hist[n % DROP_HIST].p[1] = pad.aim[1].position.y;
	hist[n % DROP_HIST].p[2] = pad.aim[1].position.z;
	n++;
	if( count < DROP_HIST )
		count++;

	if( pad.squeeze[1] < 0.35f )
		spent = qfalse;
	ok = Cvar_Get( "vr_dropGesture", "1", CVAR_ARCHIVE )->integer && xr_currentBank == 3 && pad.squeeze[1] >= 0.6f &&
		pad.trigger[1] < 0.2f && !xr_gripped && pad.squeeze[0] < 0.3f && holsterZoneNow < 0 && !spent;
	if( !ok )
	{
		holdSince = 0;
		armed = qfalse;
		return;
	}
	if( !holdSince )
		holdSince = now;
	if( !armed )
	{
		if( now - holdSince >= 600 )
		{
			armed = qtrue;
			armedAt = now;
			XR_Haptic( 1, 0.35f, 0.05f );
			if( Cvar_VariableIntegerValue( "vr_debug" ) )
				Com_Printf( "[xr] drop armed\n" );
		}
		return;
	}
	if( now - armedAt > 2500 )
	{
		armed = qfalse;				// took too long: let go and take hold again
		spent = qtrue;
		return;
	}

	{
		float cur[3], bestV = 0, bestDy = 0;
		qboolean thrown = qfalse;

		cur[0] = hist[( n - 1 ) % DROP_HIST].p[0];
		cur[1] = hist[( n - 1 ) % DROP_HIST].p[1];
		cur[2] = hist[( n - 1 ) % DROP_HIST].p[2];
		for( i = 1; i < count; i++ )
		{
			int j = ( ( n - 1 - i ) % DROP_HIST + DROP_HIST ) % DROP_HIST;
			int dt = hist[( n - 1 ) % DROP_HIST].t - hist[j].t;
			float d[3], fall, dist;

			if( dt > 250 )
				break;
			d[0] = hist[j].p[0] - cur[0];
			d[1] = hist[j].p[1] - cur[1];		// tracking space: y is up, so a positive d[1] is a fall
			d[2] = hist[j].p[2] - cur[2];
			fall = d[1];
			dist = vec3Len( d );
			if( dt >= 40 && fall > bestDy )
			{
				bestDy = fall;
				bestV = fall / ( dt / 1000.0f );
			}
			// any span that falls 28 cm, at 2.5 m/s or more, mostly straight down
			if( dt >= 40 && fall >= 0.28f && fall / ( dt / 1000.0f ) >= 2.5f && fall >= 0.6f * dist )
			{
				thrown = qtrue;
				bestDy = fall;
				bestV = fall / ( dt / 1000.0f );
				break;
			}
		}
		if( thrown )
		{
			xrEvents |= XR_EVT_DROP;
			XR_Haptic( 1, 0.8f, 0.08f );
			armed = qfalse;
			spent = qtrue;
			if( Cvar_VariableIntegerValue( "vr_debug" ) )
				Com_Printf( "[xr] drop gesture: fell %.2f m, %.1f m/s\n", bestDy, bestV );
		}
	}
}

qboolean XR_GetOverlay( float *headYawWorld, vec3_t left, vec3_t right, vec3_t gunFwd, vec3_t gunUp, vec3_t ghost, vec3_t leftFwd,
						int *leftState, int *optic, float hol[XR_NUM_HOLSTERS][5] )
{
	float upm = Cvar_Get( "vr_unitsPerMeter", "37", CVAR_ARCHIVE )->value, scale = Cvar_Get( "vr_pouchScale", "1", CVAR_ARCHIVE )->value;
	float sy = sin( DEG2RAD( xr_bodyYaw ) ), cy = cos( DEG2RAD( xr_bodyYaw ) );
	float hy = sin( DEG2RAD( headYaw ) ), hc = cos( DEG2RAD( headYaw ) );
	float rel[3];
	vec3_t head;
	int i;

	if( !XR_Active() || !headPosValid || !xr_hand.valid || !xr_offhand.valid )
		return qfalse;
	if( upm < 1.0f )
		upm = 37.0f;
	if( scale < 0.3f )
		scale = 0.3f;

	rel[0] = headPosT[0] - refPos[0];
	rel[1] = headPosT[1] - refPos[1];
	rel[2] = headPosT[2] - refPos[2];
	toGame( rel, head );
	VectorScale( head, upm, head );

	for( i = 0; i < NUM_HOLSTERS; i++ )
	{
		float x = holster[i].fwd * hc - holster[i].left * hy;		// along the head's heading: forward, left
		float y = holster[i].fwd * hy + holster[i].left * hc;
		float px = head[0] + x * upm, py = head[1] + y * upm;

		hol[i][0] = px * cy - py * sy;						// spin the tracking space by the body's yaw
		hol[i][1] = px * sy + py * cy;
		hol[i][2] = head[2] + holster[i].up * upm;
		hol[i][3] = holster[i].r * scale * upm;
		hol[i][4] = holster[i].bank;
	}
	*headYawWorld = AngleNormalize180( headYaw + xr_bodyYaw );
	VectorCopy( xr_offhand.offset, left );
	VectorCopy( xr_hand.offset, right );
	VectorCopy( xr_hand.axis[0], gunFwd );
	VectorCopy( xr_hand.axis[2], gunUp );
	VectorCopy( xr_offhand.axis[0], leftFwd );
	if( binocRaised )
	{
		// the binoculars look the way the head does: that is the direction cgame draws and views them along
		float w = DEG2RAD( *headYawWorld ), p = DEG2RAD( headPitch );

		leftFwd[0] = cos( p ) * cos( w );
		leftFwd[1] = cos( p ) * sin( w );
		leftFwd[2] = -sin( p );
	}
	{
		// the magazine spot, beside and below the weapon hand
		float x = MAG_FWD * hc - MAG_LEFT * hy, y = MAG_FWD * hy + MAG_LEFT * hc;
		float px = x * upm, py = y * upm;

		ghost[0] = right[0] + px * cy - py * sy;
		ghost[1] = right[1] + px * sy + py * cy;
		ghost[2] = right[2] + MAG_UP * upm;
	}
	*optic = binocRaised ? 1 : 0;
	*leftState = magHeld ? 3 : ( xr_gripped ? 2 : ( pad.squeeze[0] >= 0.6f ? 1 : 0 ) );
	return qtrue;
}

/*
==================
XR_PollInput

Once per frame: read the controllers.
==================
*/
void XR_PollInput( void )
{
	XrActiveActionSet as;
	XrActionsSyncInfo si = { XR_TYPE_ACTIONS_SYNC_INFO };
	int h;

	if( !XR_Active() )
		return;

	as.actionSet = inSet;
	as.subactionPath = XR_NULL_PATH;
	si.countActiveActionSets = 1;
	si.activeActionSets = &as;
	if( XR_FAILED( xrSyncActions( xrSess, &si ) ) )
	{
		memset( &pad, 0, sizeof( pad ) );
		return;
	}

	for( h = 0; h < 2; h++ )
	{
		XrActionStateGetInfo gi = { XR_TYPE_ACTION_STATE_GET_INFO };
		XrActionStateVector2f v = { XR_TYPE_ACTION_STATE_VECTOR2F };
		XrSpaceLocation loc = { XR_TYPE_SPACE_LOCATION };

		pad.trigger[h] = getFloat( actTrigger, h );
		pad.squeeze[h] = getFloat( actSqueeze, h );
		pad.thumbClick[h] = getBool( actThumbClick, h );

		gi.action = actThumb;
		gi.subactionPath = handPath[h];
		pad.thumb[h][0] = pad.thumb[h][1] = 0.0f;
		if( XR_SUCCEEDED( xrGetActionStateVector2f( xrSess, &gi, &v ) ) && v.isActive )
		{
			pad.thumb[h][0] = v.currentState.x;
			pad.thumb[h][1] = v.currentState.y;
		}

		pad.aimValid[h] = qfalse;
		if( XR_SUCCEEDED( xrLocateSpace( aimSpace[h], xrLocal, xrLastTime, &loc ) ) &&
			( loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT ) &&
			( loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT ) )
		{
			pad.aim[h] = loc.pose;
			pad.aimValid[h] = qtrue;
		}
	}
	updateGrip();
	updatePouches();
	updateDrop();
	pad.a = getBool( actA, -1 );
	pad.b = getBool( actB, -1 );
	pad.x = getBool( actX, -1 );
	pad.y = getBool( actY, -1 );
	pad.menu = getBool( actMenu, -1 );
}

static int toAxis( float v )
{
	if( v > 1.0f ) v = 1.0f;
	if( v < -1.0f ) v = -1.0f;
	return (int)( v * 32767.0f );
}

// SDL_CONTROLLER_AXIS_* order: LEFTX, LEFTY, RIGHTX, RIGHTY, TRIGGERLEFT, TRIGGERRIGHT.  SDL has +y = down.
int XR_PadAxis( int sdlAxis )
{
	switch( sdlAxis )
	{
		case 0: return toAxis( pad.thumb[0][0] );
		case 1: return toAxis( -pad.thumb[0][1] );
		case 2: return toAxis( pad.thumb[1][0] );
		case 3: return toAxis( -pad.thumb[1][1] );
		case 4: return toAxis( pad.trigger[0] );
		case 5: return XR_FireBlocked() ? 0 : toAxis( pad.trigger[1] );
	}
	return 0;
}

// SDL_CONTROLLER_BUTTON_* order: A, B, X, Y, BACK, GUIDE, START, LEFTSTICK, RIGHTSTICK, LEFTSHOULDER, RIGHTSHOULDER, DPAD...
int XR_PadButton( int sdlButton )
{
	switch( sdlButton )
	{
		case 0: return pad.a;
		case 1: return pad.b;
		case 2: return pad.thumbClick[1];		// reload, for anyone who cannot do the gesture: the right stick click
		case 3: return pad.y;
		case 6: return pad.menu;
		case 7: return pad.thumbClick[0];
		case 9: return 0;		// the grips pick weapons off the body and hold them (holsters, pouches), they do not cycle weapons
		case 10: return 0;
		case 11: return pad.x;	// D-pad up is "use" (revive, push, open): the left X button
		case 12: return binocRaised ? 1 : 0;	// D-pad down is the zoom key: the binoculars, raised to the eyes
	}
	return 0;
}

/*
==================
XR_GetPointer

Where the right controller's laser meets the menu panel, as 0..1 across and down.
==================
*/
qboolean XR_GetPointer( float *u, float *v )
{
	const XrPosef *p;
	float qx, qy, qz, qw, dx, dy, dz, t, hx, hy;

	if( !XR_Active() || !pad.aimValid[1] )
		return qfalse;

	p = &pad.aim[1];
	qx = p->orientation.x; qy = p->orientation.y; qz = p->orientation.z; qw = p->orientation.w;

	// forward is -Z: rotate (0,0,-1) by the quaternion
	dx = -2.0f * ( qx * qz + qw * qy );
	dy = -2.0f * ( qy * qz - qw * qx );
	dz = -( 1.0f - 2.0f * ( qx * qx + qy * qy ) );

	if( dz > -0.0001f )
		return qfalse;
	t = ( -MENU_DIST - p->position.z ) / dz;
	if( t < 0.0f )
		return qfalse;

	hx = p->position.x + dx * t;
	hy = p->position.y + dy * t;
	*u = hx / MENU_WIDTH + 0.5f;
	*v = 0.5f - hy / MENU_HEIGHT;
	if( *u < 0.0f || *u > 1.0f || *v < 0.0f || *v > 1.0f )
		return qfalse;
	return qtrue;
}

#endif // __ANDROID__
