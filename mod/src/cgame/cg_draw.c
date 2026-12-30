// cg_draw.c -- draw all of the graphical elements during
// active (after loading) gameplay

#include "cg_local.h"
#include "../ui/ui_shared.h"

//cs: team based overlay window colors
vec4_t axisRectFill      = { 0.5f,  0.25f, 0.25f, 0.25f };
vec4_t alliesRectFill    = { 0.25f, 0.25f, 0.5f,  0.25f };
vec4_t spectatorRectFill = { 0.25f, 0.5f,  0.25f, 0.25f };

//cs: right aligned overlays; fps, local time, etc
#define RAO_X 560
#define RAO_H TINYCHAR_HEIGHT+3
#define RAO_W 74
#define RAO_O 125 // offset from team overlay

//----(SA) added to make it easier to raise/lower our statsubar by only changing one thing
#define STATUSBARHEIGHT 452
//----(SA) end

extern displayContextDef_t cgDC;
menuDef_t *menuScoreboard = NULL;

int sortedTeamPlayers[TEAM_MAXOVERLAY];
int numSortedTeamPlayers;

char systemChat[256];
char teamChat1[256];
char teamChat2[256];

// NERVE - SMF
void Controls_GetKeyAssignment( char *command, int *twokeys );
char* BindingFromName( const char *cvar );
void Controls_GetConfig( void );
// -NERVE - SMF

static const char *CG_WasmSafeBinding( const char *command, const char *fallback ) {
	const char *binding = BindingFromName( command );

#ifdef __EMSCRIPTEN__
	if ( !binding || !binding[0] || !Q_stricmp( binding, "???" ) ) {
		return fallback;
	}
#endif

	return binding;
}

////////////////////////
////////////////////////
////// new hud stuff
///////////////////////
///////////////////////

int CG_Text_Width_Ext( const char *text, float scale, int limit, fontInfo_t* font ) {
	glyphInfo_t *glyph;
	const char *s = text;
	float out, useScale = scale * font->glyphScale;
	
	out = 0;
	if( text ) {
		int len = strlen( text );
		int count = 0;

		if (limit > 0 && len > limit) {
			len = limit;
		}

		while (s && *s && count < len) {
			if ( Q_IsColorString(s) ) {
				s += 2;
				continue;
			} else {
				glyph = &font->glyphs[(unsigned char)*s];
				out += glyph->xSkip;
				s++;
				count++;
			}
		}
	}

	return out * useScale;
}

int CG_Text_Height_Ext( const char *text, float scale, int limit, fontInfo_t* font ) {
	float max;
	glyphInfo_t *glyph;
	float useScale;
	const char *s = text;

	useScale = scale * font->glyphScale;
	max = 0;
	if (text) {
		int len = strlen( text );
		int count = 0;

		if (limit > 0 && len > limit) {
			len = limit;
		}

		while (s && *s && count < len) {
			if ( Q_IsColorString(s) ) {
				s += 2;
				continue;
			} else {
				glyph = &font->glyphs[(unsigned char)*s];

				if (max < glyph->height) {
					max = glyph->height;
				}

				s++;
				count++;
			}
		}
	}
	return max * useScale;
}

int CG_Text_Width( const char *text, float scale, int limit ) {
	float out;
	glyphInfo_t *glyph;
	float useScale;
	const char *s = text;
	fontInfo_t *font = &cgDC.Assets.textFont;

	if ( scale <= cg_smallFont.value ) {
		font = &cgDC.Assets.smallFont;
	} else if ( scale > cg_bigFont.value ) {
		font = &cgDC.Assets.bigFont;
	}

	useScale = scale * font->glyphScale;
	out = 0;
	if ( text ) {
		int len = strlen( text );
		int count = 0;

		if ( limit > 0 && len > limit ) {
			len = limit;
		}

		while ( s && *s && count < len ) {
			if ( Q_IsColorString( s ) ) {
				s += 2;
				continue;
			} else {
				glyph = &font->glyphs[(int)*s];
				out += glyph->xSkip;
				s++;
				count++;
			}
		}
	}
	return out * useScale;
}

int CG_Text_Height( const char *text, float scale, int limit ) {
	float max;
	glyphInfo_t *glyph;
	float useScale;
	const char *s = text;
	fontInfo_t *font = &cgDC.Assets.textFont;
	if ( scale <= cg_smallFont.value ) {
		font = &cgDC.Assets.smallFont;
	} else if ( scale > cg_bigFont.value ) {
		font = &cgDC.Assets.bigFont;
	}
	useScale = scale * font->glyphScale;
	max = 0;

	if ( text ) {
		int len = strlen( text );
		int count = 0;

		if ( limit > 0 && len > limit ) {
			len = limit;
		}

		while ( s && *s && count < len )
		{
			if ( Q_IsColorString( s ) ) {
				s += 2;
				continue;
			} else {
				glyph = &font->glyphs[(int)*s];
				if ( max < glyph->height ) {
					max = glyph->height;
				}

				s++;
				count++;
			}
		}
	}
	return max * useScale;
}

void CG_Text_PaintChar( float x, float y, float width, float height, float scale, float s, float t, float s2, float t2, qhandle_t hShader ) {
	float w, h;
#ifdef __EMSCRIPTEN__
	if ( width <= 0.0f ) {
		width = 8.0f;
	}
	if ( height <= 0.0f ) {
		height = 16.0f;
	}
#endif
	w = width * scale;
	h = height * scale;
	CG_AdjustFrom640( &x, &y, &w, &h );
	trap_R_DrawStretchPic( x, y, w, h, s, t, s2, t2, hShader );
}

void CG_Text_Paint( float x, float y, float scale, vec4_t color, const char *text, float adjust, int limit, int style ) {
	vec4_t newColor;
	glyphInfo_t *glyph;
	float useScale;
	fontInfo_t *font = &cgDC.Assets.textFont;

	if ( scale <= cg_smallFont.value ) {
		font = &cgDC.Assets.smallFont;
	} else if ( scale > cg_bigFont.value ) {
		font = &cgDC.Assets.bigFont;
	}

	useScale = scale * font->glyphScale;
	color[3] *= cg_hudAlpha.value;  // (SA) adjust for cg_hudalpha

	if ( text ) {
		int len = strlen( text );
		int count = 0;
		const char *s = text;
		trap_R_SetColor( color );
		memcpy( &newColor[0], &color[0], sizeof( vec4_t ) );

		if ( limit > 0 && len > limit ) {
			len = limit;
		}

		while ( s && *s && count < len ) {
			glyph = &font->glyphs[(int)*s];
			if ( Q_IsColorString( s ) ) {
				memcpy( newColor, g_color_table[ColorIndex( *( s + 1 ) )], sizeof( newColor ) );
				newColor[3] = color[3];
				trap_R_SetColor( newColor );
				s += 2;
				continue;
			} else
			{
				float yadj = useScale * glyph->top;
				if ( style == ITEM_TEXTSTYLE_SHADOWED || style == ITEM_TEXTSTYLE_SHADOWEDMORE ) {
					int ofs = style == ITEM_TEXTSTYLE_SHADOWED ? 1 : 2;
					colorBlack[3] = newColor[3];
					trap_R_SetColor( colorBlack );
					CG_Text_PaintChar( x + ofs, y - yadj + ofs,
									   glyph->imageWidth,
									   glyph->imageHeight,
									   useScale,
									   glyph->s,
									   glyph->t,
									   glyph->s2,
									   glyph->t2,
									   glyph->glyph );
					colorBlack[3] = 1.0;
					trap_R_SetColor( newColor );
				}

				CG_Text_PaintChar( x, y - yadj,
								   glyph->imageWidth,
								   glyph->imageHeight,
								   useScale,
								   glyph->s,
								   glyph->t,
								   glyph->s2,
								   glyph->t2,
								   glyph->glyph );
				x += ( glyph->xSkip * useScale ) + adjust;
				s++;
				count++;
			}
		}

		trap_R_SetColor( NULL );
	}
}

void CG_Text_PaintChar_Ext(float x, float y, float w, float h, float scalex, float scaley, float s, float t, float s2, float t2, qhandle_t hShader) {
#ifdef __EMSCRIPTEN__
	if ( w <= 0.0f ) {
		w = 8.0f;
	}
	if ( h <= 0.0f ) {
		h = 16.0f;
	}
#endif
	w *= scalex;
	h *= scaley;
	CG_AdjustFrom640( &x, &y, &w, &h );
	trap_R_DrawStretchPic( x, y, w, h, s, t, s2, t2, hShader );
}

void CG_Text_Paint_Ext( float x, float y, float scalex, float scaley, vec4_t color, const char *text, float adjust, int limit, int style, fontInfo_t* font ) {
	int len, count;
	vec4_t newColor;
	glyphInfo_t *glyph;

	scalex *= font->glyphScale;
	scaley *= font->glyphScale;

	if (text) {
		const char *s = text;
		trap_R_SetColor( color );
		memcpy(&newColor[0], &color[0], sizeof(vec4_t));
		len = strlen(text);
		if (limit > 0 && len > limit) {
			len = limit;
		}
		count = 0;
		while (s && *s && count < len) {
			glyph = &font->glyphs[(unsigned char)*s];
			if ( Q_IsColorString( s ) ) {
				if( *(s+1) == COLOR_NULL ) {
					memcpy( newColor, color, sizeof(newColor) );
				} else {
					memcpy( newColor, g_color_table[ColorIndex(*(s+1))], sizeof( newColor ) );
					newColor[3] = color[3];
				}
				trap_R_SetColor( newColor );
				s += 2;
				continue;
			} else {
				float yadj = scaley * glyph->top;
				if (style == ITEM_TEXTSTYLE_SHADOWED || style == ITEM_TEXTSTYLE_SHADOWEDMORE) {
					int ofs = style == ITEM_TEXTSTYLE_SHADOWED ? 1 : 2;
					colorBlack[3] = newColor[3];
					trap_R_SetColor( colorBlack );
					CG_Text_PaintChar_Ext(x + (glyph->pitch * scalex) + ofs, y - yadj + ofs, glyph->imageWidth, glyph->imageHeight, scalex, scaley, glyph->s, glyph->t, glyph->s2, glyph->t2, glyph->glyph);
					colorBlack[3] = 1.0;
					trap_R_SetColor( newColor );
				}
				CG_Text_PaintChar_Ext(x + (/*glyph->pitch **/ scalex), y - yadj, glyph->imageWidth, glyph->imageHeight, scalex, scaley, glyph->s, glyph->t, glyph->s2, glyph->t2, glyph->glyph);
				x += (glyph->xSkip * scalex) + adjust;
				s++;
				count++;
			}
		}
		trap_R_SetColor( NULL );
	}
}

// NERVE - SMF - added back in
int CG_DrawFieldWidth( int x, int y, int width, int value, int charWidth, int charHeight ) {
	char num[16], *ptr;
	int l;
	int totalwidth = 0;

	if ( width < 1 ) {
		return 0;
	}

	// draw number string
	if ( width > 5 ) {
		width = 5;
	}

	switch ( width ) {
	case 1:
		value = value > 9 ? 9 : value;
		value = value < 0 ? 0 : value;
		break;
	case 2:
		value = value > 99 ? 99 : value;
		value = value < -9 ? -9 : value;
		break;
	case 3:
		value = value > 999 ? 999 : value;
		value = value < -99 ? -99 : value;
		break;
	case 4:
		value = value > 9999 ? 9999 : value;
		value = value < -999 ? -999 : value;
		break;
	}

	Com_sprintf( num, sizeof( num ), "%i", value );
	l = strlen( num );
	if ( l > width ) {
		l = width;
	}

	ptr = num;
	while ( *ptr && l )
	{
		totalwidth += charWidth;
		ptr++;
		l--;
	}

	return totalwidth;
}

int CG_DrawField( int x, int y, int width, int value, int charWidth, int charHeight, qboolean dodrawpic, qboolean leftAlign ) {
	char num[16], *ptr;
	int l;
	int frame;
	int startx;

	if ( width < 1 ) {
		return 0;
	}

	// draw number string
	if ( width > 5 ) {
		width = 5;
	}

	switch ( width ) {
	case 1:
		value = value > 9 ? 9 : value;
		value = value < 0 ? 0 : value;
		break;
	case 2:
		value = value > 99 ? 99 : value;
		value = value < -9 ? -9 : value;
		break;
	case 3:
		value = value > 999 ? 999 : value;
		value = value < -99 ? -99 : value;
		break;
	case 4:
		value = value > 9999 ? 9999 : value;
		value = value < -999 ? -999 : value;
		break;
	}

	Com_sprintf( num, sizeof( num ), "%i", value );
	l = strlen( num );
	if ( l > width ) {
		l = width;
	}

	// NERVE - SMF
	if ( !leftAlign ) {
		x -= 2 + charWidth * ( l );
	}

	startx = x;

	ptr = num;
	while ( *ptr && l )
	{
		if ( *ptr == '-' ) {
			frame = STAT_MINUS;
		} else {
			frame = *ptr - '0';
		}

		if ( dodrawpic ) {
			CG_DrawPic( x,y, charWidth, charHeight, cgs.media.numberShaders[frame] );
		}
		x += charWidth;
		ptr++;
		l--;
	}

	return startx;
}
// -NERVE - SMF

/*
================
CG_Draw3DModel

================
*/
void CG_Draw3DModel( float x, float y, float w, float h, qhandle_t model, qhandle_t skin, vec3_t origin, vec3_t angles ) {
	refdef_t refdef;
	refEntity_t ent;

	if ( !cg_draw3dIcons.integer || !cg_drawIcons.integer ) {
		return;
	}

	CG_AdjustFrom640( &x, &y, &w, &h );

	memset( &refdef, 0, sizeof( refdef ) );

	memset( &ent, 0, sizeof( ent ) );
	AnglesToAxis( angles, ent.axis );
	VectorCopy( origin, ent.origin );
	ent.hModel = model;
	ent.customSkin = skin;
	ent.renderfx = RF_NOSHADOW;     // no stencil shadows

	refdef.rdflags = RDF_NOWORLDMODEL;

	AxisClear( refdef.viewaxis );

	refdef.fov_x = 30;
	refdef.fov_y = 30;

	refdef.x = x;
	refdef.y = y;
	refdef.width = w;
	refdef.height = h;

	refdef.time = cg.time;

	trap_R_ClearScene();
	trap_R_AddRefEntityToScene( &ent );
	trap_R_RenderScene( &refdef );
}

/*
================
CG_DrawHead

Used for both the status bar and the scoreboard
================
*/
void CG_DrawHead( float x, float y, float w, float h, int clientNum, vec3_t headAngles ) {
	clientInfo_t    *ci;
	ci = &cgs.clientinfo[ clientNum ];

	if ( cg_draw3dIcons.integer ) {
		float len;
		clipHandle_t cm = ci->headModel;
		vec3_t origin;
		vec3_t mins, maxs;

		if ( !cm ) {
			return;
		}

		// offset the origin y and z to center the head
		trap_R_ModelBounds( cm, mins, maxs );

		origin[2] = -0.5 * ( mins[2] + maxs[2] );
		origin[1] = 0.5 * ( mins[1] + maxs[1] );

		// calculate distance so the head nearly fills the box
		// assume heads are taller than wide
		len = 0.7 * ( maxs[2] - mins[2] );
		origin[0] = len / 0.268;    // len / tan( fov/2 )

		// allow per-model tweaking
		VectorAdd( origin, ci->modelInfo->headOffset, origin );

		CG_Draw3DModel( x, y, w, h, ci->headModel, ci->headSkin, origin, headAngles );
	}

	// if they are deferred, draw a cross out
	if ( ci->deferred ) {
		CG_DrawPic( x, y, w, h, cgs.media.deferShader );
	}
}

/*
================
CG_DrawFlagModel

Used for both the status bar and the scoreboard
================
*/
void CG_DrawFlagModel( float x, float y, float w, float h, int team ) {
	qhandle_t cm;
	float len;
	vec3_t origin, angles;
	vec3_t mins, maxs;

	VectorClear( angles );

	cm = cgs.media.redFlagModel;

	// offset the origin y and z to center the flag
	trap_R_ModelBounds( cm, mins, maxs );

	origin[2] = -0.5 * ( mins[2] + maxs[2] );
	origin[1] = 0.5 * ( mins[1] + maxs[1] );

	// calculate distance so the flag nearly fills the box
	// assume heads are taller than wide
	len = 0.5 * ( maxs[2] - mins[2] );
	origin[0] = len / 0.268;    // len / tan( fov/2 )

	angles[YAW] = 60 * sin( cg.time / 2000.0 );;

	CG_Draw3DModel( x, y, w, h,
					team == TEAM_RED ? cgs.media.redFlagModel : cgs.media.blueFlagModel,
					0, origin, angles );
}


/*
==============
CG_DrawKeyModel
==============
*/
void CG_DrawKeyModel( int keynum, float x, float y, float w, float h, int fadetime ) {
	qhandle_t cm;
	float len;
	vec3_t origin, angles;
	vec3_t mins, maxs;

	VectorClear( angles );

	cm = cg_items[keynum].models[0];

	// offset the origin y and z to center the model
	trap_R_ModelBounds( cm, mins, maxs );

	origin[2] = -0.5 * ( mins[2] + maxs[2] );
	origin[1] = 0.5 * ( mins[1] + maxs[1] );

	len = 0.75 * ( maxs[2] - mins[2] );
	origin[0] = len / 0.268;    // len / tan( fov/2 )

	angles[YAW] = 30 * sin( cg.time / 2000.0 );;

	CG_Draw3DModel( x, y, w, h, cg_items[keynum].models[0], 0, origin, angles );
}

/*
================
CG_DrawTeamBackground

================
*/
void CG_DrawTeamBackground( int x, int y, int w, int h, float alpha, int team ) {
	vec4_t hcolor;

	hcolor[3] = alpha;
	if ( team == TEAM_RED ) {
		hcolor[0] = 1;
		hcolor[1] = 0;
		hcolor[2] = 0;
	} else if ( team == TEAM_BLUE ) {
		hcolor[0] = 0;
		hcolor[1] = 0;
		hcolor[2] = 1;
	} else {
		return;
	}
	trap_R_SetColor( hcolor );
	CG_DrawPic( x, y, w, h, cgs.media.teamStatusBar );
	trap_R_SetColor( NULL );
}

/*
===========================================================================================

  UPPER RIGHT CORNER

===========================================================================================
*/

#define UPPERRIGHT_X 500

/*
==================
CG_RightOverlayText
==================
*/
void CG_DrawRightOverlayText( int y, const char *s, float alpha ) {
	//CG_DrawSmallString( RAO_X,y,s,cg_hudAlpha.value );
	CG_DrawTinyString( RAO_X,y+2,s,cg_hudAlpha.value );
}

/*
==================
CG_DrawSnapshot
==================
*/
static float CG_DrawSnapshot( float y ) {
	char        *s;
	int w;

	s = va( "time:%i snap:%i cmd:%i", cg.snap->serverTime,
			cg.latestSnapshotNum, cgs.serverCommandSequence );
	w = CG_S4ndFont_StrWidth( s, BIGCHAR_WIDTH, BIGCHAR_HEIGHT );

	CG_DrawBigString( UPPERRIGHT_X - w, y + 2, s, 1.0F );

	return y + BIGCHAR_HEIGHT + 4;
}

static float CG_DrawLocalTime( float y ) {
	qtime_t q;
	char        *hour;
	char        *min;
	char        *sec;
	char        *s;
	vec4_t hcolor;

	trap_RealTime( &q );

	if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_RED ) {
		VectorFourCopy( axisRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	} else if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_BLUE ) {
		VectorFourCopy( alliesRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	} else {
		VectorFourCopy( spectatorRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	}

	CG_FillRect( RAO_X,y,RAO_W,RAO_H,hcolor );
	VectorSet( hcolor, 0.4f, 0.4f, 0.4f );
	CG_DrawRect( RAO_X - 1, y, RAO_W + 2, RAO_H, 1, hcolor );

	if ( q.tm_hour < 10 ) {
		hour = va( " %i", q.tm_hour );
	} else {
		hour = va( "%i", q.tm_hour );
	}

	if ( q.tm_min < 10 ) {
		min = va( "0%i", q.tm_min );
	} else {
		min = va( "%i", q.tm_min );
	}

	if ( q.tm_sec < 10 ) {
		sec = va( "0%i", q.tm_sec );
	} else {
		sec = va( "%i", q.tm_sec );
	}

	s = va( "%s:%s.%s", hour, min, sec );

	CG_DrawRightOverlayText( y,s,cg_hudAlpha.value );

	return y + RAO_H;
}

static float CG_DrawPing( float y ) {
	int curPing     = cg.snap->ping;
	char        *s;
	vec4_t hcolor;

	if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_RED ) {
		VectorFourCopy( axisRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	} else if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_BLUE ) {
		VectorFourCopy( alliesRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	} else {
		VectorFourCopy( spectatorRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	}

	s = va( "ping %d", curPing < 999 ? curPing : 999 );

	CG_FillRect( RAO_X,y,RAO_W,RAO_H,hcolor );
	VectorSet( hcolor, 0.4f, 0.4f, 0.4f );
	CG_DrawRect( RAO_X - 1, y, RAO_W + 2, RAO_H, 1, hcolor );

	CG_DrawRightOverlayText( y,s,cg_hudAlpha.value );

	return y + RAO_H;
}

static float CG_DrawKillCount( float y ) {
	char        *s;
	vec4_t hcolor;
	int spree;

	spree = cg.snap->ps.persistant[PERS_KILLSPREE];

	if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_RED ) {
		VectorFourCopy( axisRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	} else if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_BLUE ) {
		VectorFourCopy( alliesRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	} else {
		VectorFourCopy( spectatorRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	}

	CG_FillRect( RAO_X,y,RAO_W,RAO_H,hcolor );
	VectorSet( hcolor, 0.4f, 0.4f, 0.4f );
	CG_DrawRect( RAO_X - 1, y, RAO_W + 2, RAO_H, 1, hcolor );

	if ( cg_drawKillCount.integer == 1 ) {
		s = va( "k: %d", cg.snap->ps.persistant[PERS_KILLS] );
	} else {
		s = va( "s: %d", spree );
	}

	CG_DrawRightOverlayText( y,s,cg_hudAlpha.value );

	return y + RAO_H;
}

/*
==================
CG_DrawFPS
==================
*/
#define FPS_FRAMES  4
static float CG_DrawFPS( float y ) {
	char        *s;
	static int previousTimes[FPS_FRAMES];
	static int index;
	static int previous;
	int t, frameTime;
	vec4_t hcolor;

	// don't use serverTime, because that will be drifting to
	// correct for internet lag changes, timescales, timedemos, etc
	t = trap_Milliseconds();
	frameTime = t - previous;
	previous = t;

	if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_RED ) {
		VectorFourCopy( axisRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	} else if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_BLUE ) {
		VectorFourCopy( alliesRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	} else {
		VectorFourCopy( spectatorRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	}

	previousTimes[index % FPS_FRAMES] = frameTime;
	index++;
	if ( index > FPS_FRAMES ) {
		// average multiple frames together to smooth changes out a bit
		int fps;
		int i;
		int total = 0;
		for ( i = 0 ; i < FPS_FRAMES ; i++ ) {
			total += previousTimes[i];
		}
		if ( !total ) {
			total = 1;
		}
		fps = 1000 * FPS_FRAMES / total;

		s = va( "%i fps", fps );

		CG_DrawRightOverlayText( y,s,cg_hudAlpha.value );
	}

	CG_FillRect( RAO_X,y,RAO_W,RAO_H,hcolor );
	VectorSet( hcolor, 0.4f, 0.4f, 0.4f );
	CG_DrawRect( RAO_X - 1, y, RAO_W + 2, RAO_H, 1, hcolor );

	return y + RAO_H;
}

/*
==================
CG_DrawSpeedometer
==================
cs: modified chrukers code snippets from splash damage forums
*/
#define SPEED_US_TO_KPH 15.58f
#define SPEED_US_TO_MPH 23.44f
static float CG_DrawSpeedometer( float y ) {
	char        *s;
	vec_t speed;
	vec4_t hcolor;

	speed = VectorLength( cg.predictedPlayerState.velocity );

	switch ( cg_drawSpeedometer.integer ) {
	default:
	case 1:         // Miles per hour
		s = va( "%.1f mph", ( speed / SPEED_US_TO_MPH ) );
		break;
	case 2:         // Kilometers per hour
		s = va( "%.1f kph", ( speed / SPEED_US_TO_KPH ) );
		break;
	case 3:         // Units per second
		s = va( "%.1f ups", speed );
		break;
	}

	if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_RED ) {
		VectorFourCopy( axisRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	} else if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_BLUE ) {
		VectorFourCopy( alliesRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	} else {
		VectorFourCopy( spectatorRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	}

	CG_FillRect( RAO_X,y,RAO_W,RAO_H,hcolor );
	VectorSet( hcolor, 0.4f, 0.4f, 0.4f );
	CG_DrawRect( RAO_X - 1, y, RAO_W + 2, RAO_H, 1, hcolor );

	CG_DrawRightOverlayText( y,s,cg_hudAlpha.value );

	return y + RAO_H;
}

/*
=================
CG_DrawTimer
=================
*/
static float CG_DrawTimer( float y ) {
	char        *s;
	int w;
	int mins, seconds, tens, lseconds = 0, ltens = 0;
	int msec, limbo;

	if ( cgs.clientinfo[cg.snap->ps.clientNum].team == TEAM_RED ) {
		limbo = ( ( cg_redlimbotime.integer - ( ( cgs.aReinfOffset[TEAM_RED] + cg.time - cgs.levelStartTime ) % cg_redlimbotime.integer ) ) + 1000 );
	} else if ( cgs.clientinfo[cg.snap->ps.clientNum].team == TEAM_BLUE ) {
		limbo = ( ( cg_bluelimbotime.integer - ( ( cgs.aReinfOffset[TEAM_BLUE] + cg.time - cgs.levelStartTime ) % cg_bluelimbotime.integer ) ) + 1000 );
	} else { // no team (spectator mode)
		limbo = 0;
	}

	if ( limbo ) {
		int lmins = 0;
		lseconds = limbo / 1000;
		lmins = lseconds / 60;
		lseconds -= lmins * 60;
		ltens = lseconds / 10;
		lseconds -= ltens * 10;
	}

	// NERVE - SMF - draw time remaining in multiplayer
	if ( cgs.gametype >= GT_WOLF ) {
		msec = ( cgs.timelimit * 60.f * 1000.f ) - ( cg.time - cgs.levelStartTime );
	} else {
		msec = cg.time - cgs.levelStartTime;
	}
	// -NERVE - SMF

	seconds = msec / 1000;
	mins = seconds / 60;
	seconds -= mins * 60;
	tens = seconds / 10;
	seconds -= tens * 10;

	if ( msec < 0 ) {
		s = va( "Sudden Death ^1:%i%i", ltens, lseconds );
	} else {
		s = va( "%i:%i%i ^1:%i%i", mins, tens, seconds, ltens, lseconds );
	}

	w = CG_S4ndFont_StrWidth( s, BIGCHAR_WIDTH, BIGCHAR_HEIGHT );

	CG_DrawBigString( UPPERRIGHT_X - w, y + 2, s, 1.0F );

	return y + BIGCHAR_HEIGHT + 4;
}


/*
=================
CG_DrawTeamOverlay
=================
*/

int maxCharsBeforeOverlay;

// set in CG_ParseTeamInfo
int sortedTeamPlayers[TEAM_MAXOVERLAY];
int numSortedTeamPlayers;

#define TEAM_OVERLAY_MAXNAME_WIDTH  16
#define TEAM_OVERLAY_MAXLOCATION_WIDTH  20

static float CG_DrawTeamOverlay( float y ) {
	int x, w, h, xx;
	int i, len;
	const char *p;
	vec4_t hcolor;
	int pwidth, lwidth;
	int plyrs;
	float cwf;       // effective character advance (the cell width unless cg_s4ndfont narrows it)
	char st[16];
	clientInfo_t *ci;
	// NERVE - SMF
	char classType[2] = { 0, 0 };
	int val;
	vec4_t deathcolor, damagecolor;      // JPW NERVE
	float       *pcolor;
	qboolean forceColor;
	// -NERVE - SMF

	deathcolor[0] = 1;
	deathcolor[1] = 0;
	deathcolor[2] = 0;
	deathcolor[3] = cg_hudAlpha.value;
	damagecolor[0] = 1;
	damagecolor[1] = 1;
	damagecolor[2] = 0;
	damagecolor[3] = cg_hudAlpha.value;
	maxCharsBeforeOverlay = 80;
	cwf = CG_S4ndFont_Advance( TINYCHAR_WIDTH, TINYCHAR_HEIGHT );

	if ( !cg_drawTeamOverlay.integer ) {
		return y;
	}

	if ( cg.snap->ps.persistant[PERS_TEAM] != TEAM_RED &&
		 cg.snap->ps.persistant[PERS_TEAM] != TEAM_BLUE ) {
		return y; // Not on any team

	}
	plyrs = 0;

	// max player name width
	pwidth = 0;
	for ( i = 0; i < numSortedTeamPlayers; i++ ) {
		ci = cgs.clientinfo + sortedTeamPlayers[i];
		if ( ci->infoValid && ci->team == cg.snap->ps.persistant[PERS_TEAM] ) {
			plyrs++;
			len = CG_DrawStrlen( ci->name );
			if ( len > pwidth ) {
				pwidth = len;
			}
		}
	}

	if ( !plyrs ) {
		return y;
	}

	if ( pwidth > TEAM_OVERLAY_MAXNAME_WIDTH ) {
		pwidth = TEAM_OVERLAY_MAXNAME_WIDTH;
	}

	// max location name width
	lwidth = 0;
	if ( cg_drawTeamOverlay.integer > 1 ) {
		for ( i = 0; i < numSortedTeamPlayers; i++ ) {
			ci = cgs.clientinfo + sortedTeamPlayers[i];
			if ( ci->infoValid &&
				 ci->team == cg.snap->ps.persistant[PERS_TEAM] &&
				 CG_ConfigString( CS_LOCATIONS + ci->location ) ) {
				len = CG_DrawStrlen( CG_TranslateString( CG_ConfigString( CS_LOCATIONS + ci->location ) ) );
				if ( len > lwidth ) {
					lwidth = len;
				}
			}
		}
	}

	if ( lwidth > TEAM_OVERLAY_MAXLOCATION_WIDTH ) {
		lwidth = TEAM_OVERLAY_MAXLOCATION_WIDTH;
	}

	if ( cg_drawTeamOverlay.integer > 1 ) {
		w = ( pwidth + lwidth + 3 + 7 ) * cwf; // JPW NERVE was +4+7
	} else {
		w = ( pwidth + lwidth + 8 ) * cwf; // JPW NERVE was +4+7

	}
	x = 640 - w - 4; // JPW was -32
	h = plyrs * TINYCHAR_HEIGHT;

	// DHM - Nerve :: Set the max characters that can be printed before the left edge
	maxCharsBeforeOverlay = ( x / cwf ) - 1;

	if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_RED ) {
		VectorFourCopy( axisRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	} else { // if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_BLUE )
		VectorFourCopy( alliesRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	}

	CG_FillRect( x,y,w,h,hcolor );
	VectorSet( hcolor, 0.4f, 0.4f, 0.4f );
	hcolor[3] = cg_hudAlpha.value;
	CG_DrawRect( x - 1, y, w + 2, h + 2, 1, hcolor );


	for ( i = 0; i < numSortedTeamPlayers; i++ ) {
		ci = cgs.clientinfo + sortedTeamPlayers[i];
		if ( ci->infoValid && ci->team == cg.snap->ps.persistant[PERS_TEAM] ) {
			// NERVE - SMF
			// determine class type
			val = cg_entities[ ci->clientNum ].currentState.teamNum;
			if ( val == 0 ) {
				classType[0] = 'S';
			} else if ( val == 1 ) {
				classType[0] = 'M';
			} else if ( val == 2 ) {
				classType[0] = 'E';
			} else if ( val == 3 ) {
				classType[0] = 'L';
			} else {
				classType[0] = 'S';
			}

			Com_sprintf( st, sizeof( st ), "%s", CG_TranslateString( classType ) );

			xx = x + cwf;

			hcolor[0] = hcolor[1] = 1.0;
			hcolor[2] = 0.0;
			hcolor[3] = cg_hudAlpha.value;

			CG_DrawStringExt( xx, y,
							  st, hcolor, qtrue, qfalse,
							  TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 1 );

			hcolor[0] = hcolor[1] = hcolor[2] = 1.0;
			hcolor[3] = cg_hudAlpha.value;

			xx = x + 3 * cwf;

			// JPW NERVE
			if ( ci->health > 80 ) {
				pcolor = hcolor;
				forceColor = qfalse;
			} else if ( ci->health > 0 ) {
				pcolor = damagecolor;
				forceColor = qfalse;
			} else
			{
				pcolor = deathcolor;
				forceColor = qtrue;
			}
			// jpw

			CG_DrawStringExt( xx, y,
							  va( "%s^7",ci->name ), pcolor, forceColor, qfalse,
							  TINYCHAR_WIDTH, TINYCHAR_HEIGHT, TEAM_OVERLAY_MAXNAME_WIDTH );

			if ( lwidth ) {
				p = CG_ConfigString( CS_LOCATIONS + ci->location );
				if ( !p || !*p ) {
					p = "unknown";
				}
				p = CG_TranslateString( p );
				len = CG_DrawStrlen( p );
				if ( len > lwidth ) {
					len = lwidth;
				}

				xx = x + cwf * 5 + cwf * pwidth +
					 ( ( lwidth / 2 - len / 2 ) * cwf );
				CG_DrawStringExt( xx, y,
								  p, hcolor, qfalse, qfalse, TINYCHAR_WIDTH, TINYCHAR_HEIGHT,
								  TEAM_OVERLAY_MAXLOCATION_WIDTH );
			}

			Com_sprintf( st, sizeof( st ), "%3i", ci->health ); // JPW NERVE pulled class stuff since it's at top now

			if ( cg_drawTeamOverlay.integer > 1 ) {
				xx = x + cwf * 6 + cwf * pwidth + cwf * lwidth;
			} else {
				xx = x + cwf * 4 + cwf * pwidth + cwf * lwidth;
			}

			CG_DrawStringExt( xx, y,
							  st, pcolor, qfalse, qfalse,
							  TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 3 );

			y += TINYCHAR_HEIGHT;
		}
	}

	return y;
}

/*
===============================================================================

LAGOMETER

===============================================================================
*/

#define LAG_SAMPLES     128


typedef struct {
	int frameSamples[LAG_SAMPLES];
	int frameCount;
	int snapshotFlags[LAG_SAMPLES];
	int snapshotSamples[LAG_SAMPLES];
	int snapshotCount;
} lagometer_t;

lagometer_t lagometer;

/*
==============
CG_AddLagometerFrameInfo

Adds the current interpolate / extrapolate bar for this frame
==============
*/
void CG_AddLagometerFrameInfo( void ) {
	int offset;

	offset = cg.time - cg.latestSnapshotTime;
	lagometer.frameSamples[ lagometer.frameCount & ( LAG_SAMPLES - 1 ) ] = offset;
	lagometer.frameCount++;
}

/*
==============
CG_AddLagometerSnapshotInfo

Each time a snapshot is received, log its ping time and
the number of snapshots that were dropped before it.

Pass NULL for a dropped packet.
==============
*/
void CG_AddLagometerSnapshotInfo( snapshot_t *snap ) {
	// dropped packet
	if ( !snap ) {
		lagometer.snapshotSamples[ lagometer.snapshotCount & ( LAG_SAMPLES - 1 ) ] = -1;
		lagometer.snapshotCount++;
		return;
	}

	// add this snapshot's info
	lagometer.snapshotSamples[ lagometer.snapshotCount & ( LAG_SAMPLES - 1 ) ] = snap->ping;
	lagometer.snapshotFlags[ lagometer.snapshotCount & ( LAG_SAMPLES - 1 ) ] = snap->snapFlags;
	lagometer.snapshotCount++;
}

/*
==============
CG_DrawDisconnect

Should we draw something differnet for long lag vs no packets?
==============
*/
static void CG_DrawDisconnect( void ) {
	float x, y;
	int cmdNum;
	usercmd_t cmd;
	const char      *s;
	int w;          // bk010215 - FIXME char message[1024];

	if ( cg.inReplay ) {
		return;
	}

	// draw the phone jack if we are completely past our buffers
	cmdNum = trap_GetCurrentCmdNumber() - CMD_BACKUP + 1;
	trap_GetUserCmd( cmdNum, &cmd );
	if ( cmd.serverTime <= cg.snap->ps.commandTime
		 || cmd.serverTime > cg.time ) { // special check for map_restart // bk 0102165 - FIXME
		return;
	}

	// also add text in center of screen
	s = CG_TranslateString( "Connection Interrupted" ); // bk 010215 - FIXME
	w = CG_S4ndFont_StrWidth( s, BIGCHAR_WIDTH, BIGCHAR_HEIGHT );
	CG_DrawBigString( 320 - w / 2, 100, s, 1.0F );

	// blink the icon
	if ( ( cg.time >> 9 ) & 1 ) {
		return;
	}

	x = 640 - 72;
	y = 480 - 52;

	CG_DrawPic( x, y, 48, 48, trap_R_RegisterShader( "gfx/2d/net.tga" ) );
}


#define MAX_LAGOMETER_PING  900
#define MAX_LAGOMETER_RANGE 300

/*
==============
CG_DrawLagometer
==============
*/
static float CG_DrawLagometer( float y ) {
	int a, i;
	float v;
	float ax, ay, aw, ah, mid, range;
	int color;
	float vscale;
	vec4_t hcolor;

	if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_RED ) {
		VectorFourCopy( axisRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	} else if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_BLUE ) {
		VectorFourCopy( alliesRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	} else {
		VectorFourCopy( spectatorRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	}

	trap_R_SetColor( NULL );

	ax = RAO_X;
	ay = y;
	aw = RAO_W;
	ah = RAO_W;
	CG_AdjustFrom640( &ax, &ay, &aw, &ah );

	CG_FillRect( RAO_X,y,RAO_W,RAO_W,hcolor );
	VectorSet( hcolor, 0.4f, 0.4f, 0.4f );
	CG_DrawRect( RAO_X - 1, y, RAO_W + 2, RAO_W + 2, 1, hcolor );

	color = -1;
	range = ah / 3;
	mid = ay + range;

	vscale = range / MAX_LAGOMETER_RANGE;

	// draw the frame interpoalte / extrapolate graph
	for ( a = 0 ; a < aw ; a++ ) {
		i = ( lagometer.frameCount - 1 - (int)( (float)a * LAG_SAMPLES / aw ) ) & ( LAG_SAMPLES - 1 );
		v = lagometer.frameSamples[i];
		v *= vscale;
		if ( v > 0 ) {
			if ( color != 1 ) {
				color = 1;
				trap_R_SetColor( g_color_table[ColorIndex( COLOR_YELLOW )] );
			}
			if ( v > range ) {
				v = range;
			}
			trap_R_DrawStretchPic( ax + aw - a, mid - v, 1, v, 0, 0, 0, 0, cgs.media.whiteShader );
		} else if ( v < 0 ) {
			if ( color != 2 ) {
				color = 2;
				trap_R_SetColor( g_color_table[ColorIndex( COLOR_BLUE )] );
			}
			v = -v;
			if ( v > range ) {
				v = range;
			}
			trap_R_DrawStretchPic( ax + aw - a, mid, 1, v, 0, 0, 0, 0, cgs.media.whiteShader );
		}
	}

	// draw the snapshot latency / drop graph
	range = ah / 2;
	vscale = range / MAX_LAGOMETER_PING;

	for ( a = 0 ; a < aw ; a++ ) {
		i = ( lagometer.snapshotCount - 1 - (int)( (float)a * LAG_SAMPLES / aw ) ) & ( LAG_SAMPLES - 1 );
		v = lagometer.snapshotSamples[i];
		if ( v > 0 ) {
			if ( lagometer.snapshotFlags[i] & SNAPFLAG_RATE_DELAYED ) {
				if ( color != 5 ) {
					color = 5;  // YELLOW for rate delay
					trap_R_SetColor( g_color_table[ColorIndex( COLOR_YELLOW )] );
				}
			} else {
				if ( color != 3 ) {
					color = 3;
					trap_R_SetColor( g_color_table[ColorIndex( COLOR_GREEN )] );
				}
			}
			v = v * vscale;
			if ( v > range ) {
				v = range;
			}
			trap_R_DrawStretchPic( ax + aw - a, ay + ah - v, 1, v, 0, 0, 0, 0, cgs.media.whiteShader );
		} else if ( v < 0 ) {
			if ( color != 4 ) {
				color = 4;      // RED for dropped snapshots
				trap_R_SetColor( g_color_table[ColorIndex( COLOR_RED )] );
			}
			trap_R_DrawStretchPic( ax + aw - a, ay + ah - range, 1, range, 0, 0, 0, 0, cgs.media.whiteShader );
		}
	}

	trap_R_SetColor( NULL );

	if ( cg_nopredict.integer || cg_synchronousClients.integer ) {
		CG_DrawBigString( ax, ay, "snc", 1.0 );
	}

	CG_DrawDisconnect();
	return y + ah;
}

/*
=====================
CG_DrawDroneStickBox

One square in the drone-stick debug readout: a crosshair plus a dot
at (nx, ny), each in [-1, 1], showing where that virtual stick
currently sits.
=====================
*/
static void CG_DrawDroneStickBox( float x, float y, float size, float nx, float ny,
								   const float *bg, const float *border, const float *cross, const float *dot ) {
	float half = size * 0.5f;
	float cx = x + half;
	float cy = y + half;
	float dotSize = 6.0f;

	CG_FillRect( x, y, size, size, bg );
	CG_DrawRect( x, y, size, size, 1, border );

	CG_FillRect( x, cy - 0.5f, size, 1, cross );
	CG_FillRect( cx - 0.5f, y, 1, size, cross );

	CG_FillRect( cx + nx * ( half - dotSize * 0.5f ) - dotSize * 0.5f,
				 cy + ny * ( half - dotSize * 0.5f ) - dotSize * 0.5f,
				 dotSize, dotSize, dot );
}

/*
=====================
CG_DrawDroneStickDebug

Visualizes the two virtual sticks driving /dronesim (left box = yaw +
throttle, right box = roll + pitch) as boxes with a dot showing the
raw axis position - lets you confirm which physical stick/channel on
unusual hardware (e.g. an RC transmitter used as a joystick) is
actually feeding which control. Reads the same j_side_axis/
j_forward_axis/j_yaw_axis/j_pitch_axis cvars CL_DroneJoystickMove
uses, so it always reflects the current axis routing. Shown
automatically while flying the drone - no cvar needed.
=====================
*/
static float DroneCvar( const char *name ) {
	char b[32];
	trap_Cvar_VariableStringBuffer( name, b, sizeof( b ) );
	return (float)atof( b );
}

static float DroneSgn( float v ) {
	return v < 0 ? -1.0f : 1.0f;
}

static void CG_DrawDroneStickDebug( void ) {
	char buf[16];
	int sideAxis, forwardAxis, yawAxis, pitchAxis;
	int forwardIsButton;
	float forwardButtonMin, forwardButtonMax;
	float leftX, leftY, rightX, rightY;
	float boxSize = 64.0f;
	float gap = 16.0f;
	float centerX = 320.0f;
	float boxY = 480.0f - boxSize - 28.0f;
	float leftBoxX = centerX - boxSize - gap * 0.5f;
	float rightBoxX = centerX + gap * 0.5f;
	vec4_t bg = { 0.0f, 0.0f, 0.0f, 0.45f };
	vec4_t border = { 0.6f, 0.6f, 0.6f, 0.9f };
	vec4_t cross = { 0.35f, 0.35f, 0.35f, 0.9f };
	vec4_t dot = { 0.1f, 1.0f, 0.2f, 1.0f };

	trap_Cvar_VariableStringBuffer( "j_drone_yaw_axis", buf, sizeof( buf ) );
	sideAxis = atoi( buf );
	trap_Cvar_VariableStringBuffer( "j_drone_throttle_axis", buf, sizeof( buf ) );
	forwardAxis = atoi( buf );
	trap_Cvar_VariableStringBuffer( "j_drone_throttle_isbutton", buf, sizeof( buf ) );
	forwardIsButton = atoi( buf );
	trap_Cvar_VariableStringBuffer( "j_drone_throttle_btn_min", buf, sizeof( buf ) );
	forwardButtonMin = (float)atof( buf );
	trap_Cvar_VariableStringBuffer( "j_drone_throttle_btn_max", buf, sizeof( buf ) );
	forwardButtonMax = (float)atof( buf );
	trap_Cvar_VariableStringBuffer( "j_drone_roll_axis", buf, sizeof( buf ) );
	yawAxis = atoi( buf );
	trap_Cvar_VariableStringBuffer( "j_drone_pitch_axis", buf, sizeof( buf ) );
	pitchAxis = atoi( buf );

	// Show the EFFECTIVE command, after the j_drone_* signs, so each dot
	// moves the way the stick is physically pushed: right = right, up =
	// forward/more throttle (screen y grows downward, hence the negations).
	// yaw: viewangle YAW grows leftward, so yaw's cvar sign is already
	// negative for "stick right turns right"
	leftX = Com_Clamp( -1.0f, 1.0f, -DroneSgn( DroneCvar( "j_drone_yaw" ) )
							* trap_GetJoystickAxis( sideAxis ) / 32767.0f );
	if ( forwardIsButton ) {
		float raw = trap_GetJoystickButtonAnalog( forwardAxis ) / 32767.0f;
		float span = forwardButtonMax - forwardButtonMin;
		leftY = ( span > 0.01f ) ? Com_Clamp( 0.0f, 1.0f, ( raw - forwardButtonMin ) / span ) : raw;
	} else {
		leftY = Com_Clamp( 0.0f, 1.0f, ( trap_GetJoystickAxis( forwardAxis ) / 32767.0f + 1.0f ) * 0.5f );
	}
	if ( DroneCvar( "j_drone_throttle" ) < 0 ) {
		leftY = 1.0f - leftY;
	}
	leftY = -( leftY * 2.0f - 1.0f );   // lever 0..1 -> dot bottom..top
	rightX = Com_Clamp( -1.0f, 1.0f, DroneSgn( DroneCvar( "j_drone_roll" ) )
							* trap_GetJoystickAxis( yawAxis ) / 32767.0f );
	// viewangle PITCH positive = nose down = stick forward = dot up
	rightY = Com_Clamp( -1.0f, 1.0f, -DroneSgn( DroneCvar( "j_drone_pitch" ) )
							* trap_GetJoystickAxis( pitchAxis ) / 32767.0f );

	CG_DrawStringExt( (int)leftBoxX,  (int)( boxY - 12 ), "YAW/THR",     colorWhite, qtrue, qtrue, 8, 10, 0 );
	CG_DrawStringExt( (int)rightBoxX, (int)( boxY - 12 ), "ROLL/PITCH",  colorWhite, qtrue, qtrue, 8, 10, 0 );

	// attitude readout (predicted state = what the camera actually uses), plus
	// forward-vector Z so the flip through vertical can be checked numerically
	{
		vec3_t fwd;
		AngleVectors( cg.predictedPlayerState.viewangles, fwd, NULL, NULL );
		CG_DrawStringExt( (int)leftBoxX, (int)( boxY - 24 ),
			va( "P%4.0f Y%4.0f R%4.0f  fz %.2f", cg.predictedPlayerState.viewangles[PITCH],
				cg.predictedPlayerState.viewangles[YAW], cg.predictedPlayerState.viewangles[ROLL], fwd[2] ),
			colorWhite, qtrue, qtrue, 8, 10, 0 );
	}

	CG_DrawDroneStickBox( leftBoxX,  boxY, boxSize, leftX,  leftY,  bg, border, cross, dot );
	CG_DrawDroneStickBox( rightBoxX, boxY, boxSize, rightX, rightY, bg, border, cross, dot );
}

/*
=====================
Drone stick calibration ("/dronecal")

Auto-detects which raw gamepad axis (0-5, the SDL_GameControllerAxis
slots) drives each of the four drone controls, by watching
trap_GetJoystickAxis() directly rather than asking the player to type
axis numbers into console - unusual hardware (an RC transmitter used
as a joystick) routinely needs axis reassignment, and on at least one
such device something outside this code (browser/OS gamepad-to-focus
behavior, still unexplained) was observed repeatedly overwriting
manually-typed console cvar changes, making manual entry unreliable.
Reading the raw axis values sidesteps that entirely.
=====================
*/
typedef enum {
	DRONECAL_INACTIVE,
	DRONECAL_YAW,       // left stick horizontal
	DRONECAL_THROTTLE,  // left stick throttle
	DRONECAL_ROLL,      // right stick horizontal
	DRONECAL_PITCH,     // right stick vertical
	DRONECAL_DONE
} droneCalState_t;

#define DRONECAL_MAX_BUTTONS 16

static droneCalState_t droneCalState = DRONECAL_INACTIVE;
static int droneCalStepStartTime;
static float droneCalRangeMin[6];
static float droneCalRangeMax[6];
static qboolean droneCalUsedSlot[6];
// only sampled/considered during DRONECAL_THROTTLE - see CG_DroneCalRunStep.
// a non-self-centering RC throttle lever routinely gets exposed by the
// browser as an analog gamepad BUTTON rather than a joystick axis (W3C's
// standard mapping expects axes to be spring-centered), so throttle is
// the one control worth checking both namespaces for.
static float droneCalButtonRangeMin[DRONECAL_MAX_BUTTONS];
static float droneCalButtonRangeMax[DRONECAL_MAX_BUTTONS];
static int droneCalResult[4];  // side, forward, yaw, pitch - filled in as each step locks in
static qboolean droneCalThrottleIsButton;
static int droneCalDoneTime;

static const char *droneCalPrompts[] = {
	NULL,
	"Move the LEFT stick LEFT / RIGHT repeatedly",
	"Move the LEFT stick THROTTLE up / down repeatedly",
	"Move the RIGHT stick LEFT / RIGHT repeatedly",
	"Move the RIGHT stick UP / DOWN repeatedly",
};

void CG_DroneCal_f( void ) {
	int i;

	droneCalState = DRONECAL_YAW;
	droneCalStepStartTime = cg.time;
	for ( i = 0; i < 6; i++ ) {
		droneCalRangeMin[i] = 999.0f;
		droneCalRangeMax[i] = -999.0f;
		droneCalUsedSlot[i] = qfalse;
	}
	for ( i = 0; i < DRONECAL_MAX_BUTTONS; i++ ) {
		droneCalButtonRangeMin[i] = 999.0f;
		droneCalButtonRangeMax[i] = -999.0f;
	}
	droneCalThrottleIsButton = qfalse;
	CG_Printf( "Drone stick calibration started - follow the on-screen prompts.\n" );
}

static void CG_DroneCalAdvanceStep( qboolean isButton, int detectedSlot ) {
	int i;

	if ( !isButton ) {
		droneCalUsedSlot[detectedSlot] = qtrue;
	}
	switch ( droneCalState ) {
	case DRONECAL_YAW:      droneCalResult[0] = detectedSlot; trap_Cvar_Set( "j_drone_yaw_axis",    va( "%d", detectedSlot ) ); break;
	case DRONECAL_THROTTLE:
		droneCalResult[1] = detectedSlot;
		droneCalThrottleIsButton = isButton;
		trap_Cvar_Set( "j_drone_throttle_axis",           va( "%d", detectedSlot ) );
		trap_Cvar_Set( "j_drone_throttle_isbutton",  isButton ? "1" : "0" );
		if ( isButton ) {
			// some browsers' standard-gamepad-mapping trigger synthesis
			// only exercises part of a raw HID axis's 0..1 output range -
			// record what was actually observed so runtime reads can be
			// rescaled back out to the full range (see
			// CL_DroneThrottleValue in cl_input.c)
			trap_Cvar_Set( "j_drone_throttle_btn_min", va( "%f", droneCalButtonRangeMin[detectedSlot] ) );
			trap_Cvar_Set( "j_drone_throttle_btn_max", va( "%f", droneCalButtonRangeMax[detectedSlot] ) );
		}
		break;
	case DRONECAL_ROLL:     droneCalResult[2] = detectedSlot; trap_Cvar_Set( "j_drone_roll_axis",      va( "%d", detectedSlot ) ); break;
	case DRONECAL_PITCH:    droneCalResult[3] = detectedSlot; trap_Cvar_Set( "j_drone_pitch_axis",    va( "%d", detectedSlot ) ); break;
	default: break;
	}

	droneCalState++;
	droneCalStepStartTime = cg.time;
	for ( i = 0; i < 6; i++ ) {
		droneCalRangeMin[i] = 999.0f;
		droneCalRangeMax[i] = -999.0f;
	}
	for ( i = 0; i < DRONECAL_MAX_BUTTONS; i++ ) {
		droneCalButtonRangeMin[i] = 999.0f;
		droneCalButtonRangeMax[i] = -999.0f;
	}

	if ( droneCalState == DRONECAL_DONE ) {
		droneCalDoneTime = cg.time;
		CG_Printf( "Drone stick calibration complete: j_drone_yaw_axis=%d j_drone_throttle_axis=%d%s j_drone_roll_axis=%d j_drone_pitch_axis=%d\n",
			droneCalResult[0], droneCalResult[1], droneCalThrottleIsButton ? " (button)" : "", droneCalResult[2], droneCalResult[3] );
	}
}

#define DRONECAL_MIN_SPAN    0.35f  // -1..1 normalized; how far an axis must swing to count as "moved"
#define DRONECAL_LOCK_DELAY  1500   // ms of sampling before locking in whichever axis is winning
#define DRONECAL_STEP_TIMEOUT 15000 // ms with no clear winner before restarting the same step

static void CG_DroneCalRunStep( void ) {
	int i;
	float v, span, bestSpan;
	int bestSlot;
	qboolean bestIsButton;
	char buf[64];

	if ( droneCalState == DRONECAL_INACTIVE ) {
		return;
	}

	if ( droneCalState == DRONECAL_DONE ) {
		if ( cg.time - droneCalDoneTime < 4000 ) {
			CG_DrawStringExt( 200, 200, "Calibration complete!", colorGreen, qtrue, qtrue, 12, 16, 0 );
			Com_sprintf( buf, sizeof( buf ), "side=%d  forward=%d  yaw=%d  pitch=%d",
				droneCalResult[0], droneCalResult[1], droneCalResult[2], droneCalResult[3] );
			CG_DrawStringExt( 200, 224, buf, colorWhite, qtrue, qtrue, 8, 10, 0 );
		} else {
			droneCalState = DRONECAL_INACTIVE;
		}
		return;
	}

	for ( i = 0; i < 6; i++ ) {
		v = trap_GetJoystickAxis( i ) / 32767.0f;
		if ( v < droneCalRangeMin[i] ) droneCalRangeMin[i] = v;
		if ( v > droneCalRangeMax[i] ) droneCalRangeMax[i] = v;
	}
	// throttle alone also gets checked against analog gamepad BUTTONS, not
	// just axes - see droneCalButtonRangeMin's comment above
	if ( droneCalState == DRONECAL_THROTTLE ) {
		for ( i = 0; i < DRONECAL_MAX_BUTTONS; i++ ) {
			v = trap_GetJoystickButtonAnalog( i ) / 32767.0f;
			if ( v < droneCalButtonRangeMin[i] ) droneCalButtonRangeMin[i] = v;
			if ( v > droneCalButtonRangeMax[i] ) droneCalButtonRangeMax[i] = v;
		}
	}

	CG_DrawStringExt( 140, 200, droneCalPrompts[droneCalState], colorYellow, qtrue, qtrue, 10, 14, 0 );

	{
		char diag[128];
		int p = 0;
		for ( i = 0; i < 6; i++ ) {
			span = droneCalRangeMax[i] - droneCalRangeMin[i];
			p += Com_sprintf( diag + p, sizeof( diag ) - p, "%s%d:%.2f",
				droneCalUsedSlot[i] ? "*" : "", i, span );
			if ( i < 5 ) {
				diag[p++] = ' ';
				diag[p] = '\0';
			}
		}
		CG_DrawStringExt( 140, 218, diag, colorWhite, qtrue, qtrue, 6, 8, 0 );

		if ( droneCalState == DRONECAL_THROTTLE ) {
			char bdiag[160];
			int bp = Com_sprintf( bdiag, sizeof( bdiag ), "buttons: " );
			for ( i = 0; i < DRONECAL_MAX_BUTTONS; i++ ) {
				span = droneCalButtonRangeMax[i] - droneCalButtonRangeMin[i];
				bp += Com_sprintf( bdiag + bp, sizeof( bdiag ) - bp, "%d:%.2f ", i, span );
			}
			CG_DrawStringExt( 140, 230, bdiag, colorWhite, qtrue, qtrue, 6, 8, 0 );
		}
	}

	if ( cg.time - droneCalStepStartTime > DRONECAL_STEP_TIMEOUT ) {
		CG_DrawStringExt( 140, 220, "No clear movement detected - keep trying!", colorRed, qtrue, qtrue, 8, 10, 0 );
		droneCalStepStartTime = cg.time;
		for ( i = 0; i < 6; i++ ) {
			droneCalRangeMin[i] = 999.0f;
			droneCalRangeMax[i] = -999.0f;
		}
		for ( i = 0; i < DRONECAL_MAX_BUTTONS; i++ ) {
			droneCalButtonRangeMin[i] = 999.0f;
			droneCalButtonRangeMax[i] = -999.0f;
		}
		return;
	}

	bestSlot = -1;
	bestIsButton = qfalse;
	bestSpan = DRONECAL_MIN_SPAN;
	for ( i = 0; i < 6; i++ ) {
		if ( droneCalUsedSlot[i] ) continue;
		span = droneCalRangeMax[i] - droneCalRangeMin[i];
		if ( span > bestSpan ) {
			bestSpan = span;
			bestSlot = i;
			bestIsButton = qfalse;
		}
	}
	if ( droneCalState == DRONECAL_THROTTLE ) {
		for ( i = 0; i < DRONECAL_MAX_BUTTONS; i++ ) {
			span = droneCalButtonRangeMax[i] - droneCalButtonRangeMin[i];
			if ( span > bestSpan ) {
				bestSpan = span;
				bestSlot = i;
				bestIsButton = qtrue;
			}
		}
	}

	if ( bestSlot >= 0 && cg.time - droneCalStepStartTime > DRONECAL_LOCK_DELAY ) {
		CG_DroneCalAdvanceStep( bestIsButton, bestSlot );
	}
}

/*
=====================
CG_DrawUpperRight

=====================
*/
static void CG_DrawUpperRight( void ) {
	float y;
	int offset = RAO_O;

	y = 0; // JPW NERVE move team overlay below obits, even with timer on left

	if ( cgs.gametype >= GT_TEAM ) {
		y = CG_DrawTeamOverlay( y );
	}

	if ( cg_drawSnapshot.integer ) {
		y = CG_DrawSnapshot( y );
	}

	if ( cg_drawFPS.integer ) {
		offset = CG_DrawFPS( offset );
	}

	if ( cg_drawPing.integer ) {
		offset = CG_DrawPing( offset  );
	}

	if ( cg_drawSpeedometer.integer ) {
		offset = CG_DrawSpeedometer( offset );
	}

	if ( cg_drawKillCount.integer ) {
		offset = CG_DrawKillCount( offset );
	}

	if ( cg_drawLocalTime.integer ) {
		offset = CG_DrawLocalTime( offset );
	}

	if ( cg_drawTimer.integer ) {
		y = CG_DrawTimer( y );
	}

	if ( cg_lagometer.integer ) {
		offset = CG_DrawLagometer( offset );
	}

// (SA) disabling drawattacker for the time being
//	if ( cg_drawAttacker.integer ) {
//		y = CG_DrawAttacker( y );
//	}
//----(SA)	end
}

/*
===========================================================================================

  LOWER RIGHT CORNER

===========================================================================================
*/

/*
=================
CG_DrawTeamInfo
=================
*/
static void CG_DrawTeamInfo( void ) {
	vec4_t hcolor;
	int chatHeight;

#define CHATLOC_Y 385 // bottom end
#define CHATLOC_X 0

	if ( cg_teamChatHeight.integer < TEAMCHAT_HEIGHT ) {
		chatHeight = cg_teamChatHeight.integer;
	} else {
		chatHeight = TEAMCHAT_HEIGHT;
	}
	if ( chatHeight <= 0 ) {
		return; // disabled

	}
	if ( cgs.teamLastChatPos != cgs.teamChatPos ) {
		int w, i, len;
		float alphapercent;
		if ( cg.time - cgs.teamChatMsgTimes[cgs.teamLastChatPos % chatHeight] > cg_teamChatTime.integer ) {
			cgs.teamLastChatPos++;
		}

		w = 0;

		for ( i = cgs.teamLastChatPos; i < cgs.teamChatPos; i++ ) {
			len = CG_DrawStrlen( cgs.teamChatMsgs[i % chatHeight] );
			if ( len > w ) {
				w = len;
			}
		}
		w *= TINYCHAR_WIDTH;
		w += TINYCHAR_WIDTH * 2;

// JPW NERVE rewritten to support first pass at fading chat messages
		for ( i = cgs.teamChatPos - 1; i >= cgs.teamLastChatPos; i-- ) {
			alphapercent = 1.0f - ( cg.time - cgs.teamChatMsgTimes[i % chatHeight] ) / (float)( cg_teamChatTime.integer );
			if ( alphapercent > 1.0f ) {
				alphapercent = 1.0f;
			} else if ( alphapercent < 0.f ) {
				alphapercent = 0.f;
			}

			if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_RED ) {
				hcolor[0] = 1;
				hcolor[1] = 0;
				hcolor[2] = 0;
			} else if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_BLUE ) {
				hcolor[0] = 0;
				hcolor[1] = 0;
				hcolor[2] = 1;
			} else {
				hcolor[0] = 0;
				hcolor[1] = 1;
				hcolor[2] = 0;
			}

			hcolor[3] = 0.33f * alphapercent;

			trap_R_SetColor( hcolor );
			CG_DrawPic( CHATLOC_X, CHATLOC_Y - ( cgs.teamChatPos - i ) * TINYCHAR_HEIGHT, 640, TINYCHAR_HEIGHT, cgs.media.teamStatusBar );

			hcolor[0] = hcolor[1] = hcolor[2] = 1.0;
			hcolor[3] = alphapercent;
			trap_R_SetColor( hcolor );

			CG_DrawStringExt( CHATLOC_X + TINYCHAR_WIDTH,
							  CHATLOC_Y - ( cgs.teamChatPos - i ) * TINYCHAR_HEIGHT,
							  cgs.teamChatMsgs[i % chatHeight], hcolor, qfalse, qfalse,
							  TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 0 );
		}
	}
}

//----(SA)	modified
/*
===================
CG_DrawPickupItem
===================
*/
static void CG_DrawPickupItem( void ) {
	int value;
	float   *fadeColor;
	char pickupText[256];
	float color[4];
	const char *s;

	value = cg.itemPickup;
	if ( value ) {
		fadeColor = CG_FadeColor( cg.itemPickupTime, 3000 );
		if ( fadeColor ) {
			CG_RegisterItemVisuals( value );

			//----(SA)	so we don't pick up all sorts of items and have it print "0 <itemname>"
			if ( bg_itemlist[ value ].giType == IT_AMMO || bg_itemlist[ value ].giType == IT_HEALTH || bg_itemlist[value].giType == IT_POWERUP ) {
				// multi-stage items and grenade packs (the amount depends on what you already carry) show no count
				if ( bg_itemlist[ value ].world_model[2] ||
					 bg_itemlist[ value ].giTag == WP_GRENADE_LAUNCHER || bg_itemlist[ value ].giTag == WP_GRENADE_PINEAPPLE ) {
					// FIXME: print the correct amount for multi-stage
					Com_sprintf( pickupText, sizeof( pickupText ), "%s", bg_itemlist[ value ].pickup_name );
				} else {
					Com_sprintf( pickupText, sizeof( pickupText ), "%i  %s", bg_itemlist[ value ].gameskillnumber[( cg_gameSkill.integer ) - 1], bg_itemlist[ value ].pickup_name );
				}
			} else {
				if ( !Q_stricmp( "Blue Flag", bg_itemlist[ value ].pickup_name ) ) {
					Com_sprintf( pickupText, sizeof( pickupText ), "%s", "Objective" );
				} else {
					Com_sprintf( pickupText, sizeof( pickupText ), "%s", bg_itemlist[ value ].pickup_name );
				}
			}

			s = CG_TranslateString( pickupText );

			color[0] = color[1] = color[2] = 1.0;
			color[3] = fadeColor[0];
			CG_DrawStringExt2( 34, 388, s, color, qfalse, qtrue, 10, 10, 0 ); // JPW NERVE moved per atvi req

			trap_R_SetColor( NULL );
		}
	}
}
//----(SA)	end

/*
=================
CG_DrawNotify
=================
*/
#define NOTIFYLOC_Y 42 // bottom end
#define NOTIFYLOC_X 0

static void CG_DrawNotify( void ) {
	vec4_t hcolor;
	int chatHeight;
	char var[MAX_TOKEN_CHARS];
	float notifytime = 1.0f;

	trap_Cvar_VariableStringBuffer( "con_notifytime", var, sizeof( var ) );
	notifytime = atof( var ) * 1000;

	if ( notifytime <= 100.f ) {
		notifytime = 100.0f;
	}

	chatHeight = NOTIFY_HEIGHT;

	if ( cgs.notifyLastPos != cgs.notifyPos ) {
		int w, i, len;
		float alphapercent;
		if ( cg.time - cgs.notifyMsgTimes[cgs.notifyLastPos % chatHeight] > notifytime ) {
			cgs.notifyLastPos++;
		}

		w = 0;

		for ( i = cgs.notifyLastPos; i < cgs.notifyPos; i++ ) {
			len = CG_DrawStrlen( cgs.notifyMsgs[i % chatHeight] );
			if ( len > w ) {
				w = len;
			}
		}
		w *= TINYCHAR_WIDTH;
		w += TINYCHAR_WIDTH * 2;

		if ( maxCharsBeforeOverlay <= 0 ) {
			maxCharsBeforeOverlay = 80;
		}

		for ( i = cgs.notifyPos - 1; i >= cgs.notifyLastPos; i-- ) {
			alphapercent = 1.0f - ( ( cg.time - cgs.notifyMsgTimes[i % chatHeight] ) / notifytime );
			if ( alphapercent > 0.5f ) {
				alphapercent = 1.0f;
			} else {
				alphapercent *= 2;
			}

			if ( alphapercent < 0.f ) {
				alphapercent = 0.f;
			}

			hcolor[0] = hcolor[1] = hcolor[2] = 1.0;
			hcolor[3] = alphapercent;
			trap_R_SetColor( hcolor );

			CG_DrawStringExt( NOTIFYLOC_X + TINYCHAR_WIDTH,
							  NOTIFYLOC_Y - ( cgs.notifyPos - i ) * TINYCHAR_HEIGHT,
							  cgs.notifyMsgs[i % chatHeight], hcolor, qfalse, qfalse,
							  TINYCHAR_WIDTH, TINYCHAR_HEIGHT, maxCharsBeforeOverlay );
		}
	}
}

/*
===============================================================================

CENTER PRINTING

===============================================================================
*/


/*
==============
CG_CenterPrint

Called for important messages that should stay in the center of the screen
for a few moments
==============
*/
#define CP_LINEWIDTH 55         // NERVE - SMF

void CG_CenterPrint( const char *str, int y, int charWidth ) {
	char    *s;
	int i, len;                         // NERVE - SMF
	qboolean neednewline = qfalse;      // NERVE - SMF
	int priority = 0;

	// NERVE - SMF - don't draw if this print message is less important
	if ( cg.centerPrintTime && priority < cg.centerPrintPriority ) {
		return;
	}

	Q_strncpyz( cg.centerPrint, str, sizeof( cg.centerPrint ) );
	cg.centerPrintPriority = priority;  // NERVE - SMF

	// NERVE - SMF - turn spaces into newlines, if we've run over the linewidth
	len = strlen( cg.centerPrint );
	for ( i = 0; i < len; i++ ) {

		// NOTE: subtract a few chars here so long words still get displayed properly
		if ( i % ( CP_LINEWIDTH - 20 ) == 0 && i > 0 ) {
			neednewline = qtrue;
		}
		if ( cg.centerPrint[i] == ' ' && neednewline ) {
			cg.centerPrint[i] = '\n';
			neednewline = qfalse;
		}
	}
	// -NERVE - SMF

	cg.centerPrintTime = cg.time;
	cg.centerPrintY = y;
	cg.centerPrintCharWidth = charWidth;

	// count the number of lines for centering
	cg.centerPrintLines = 1;
	s = cg.centerPrint;
	while ( *s ) {
		if ( *s == '\n' ) {
			cg.centerPrintLines++;
		}
		s++;
	}
}

// NERVE - SMF
/*
==============
CG_PriorityCenterPrint

Called for important messages that should stay in the center of the screen
for a few moments
==============
*/
void CG_PriorityCenterPrint( const char *str, int y, int charWidth, int priority ) {
	char    *s;
	int i, len;                         // NERVE - SMF
	qboolean neednewline = qfalse;      // NERVE - SMF

	// NERVE - SMF - don't draw if this print message is less important
	if ( cg.centerPrintTime && priority < cg.centerPrintPriority ) {
		return;
	}

	Q_strncpyz( cg.centerPrint, str, sizeof( cg.centerPrint ) );
	cg.centerPrintPriority = priority;  // NERVE - SMF

	// NERVE - SMF - turn spaces into newlines, if we've run over the linewidth
	len = strlen( cg.centerPrint );
	for ( i = 0; i < len; i++ ) {

		// NOTE: subtract a few chars here so long words still get displayed properly
		if ( i % ( CP_LINEWIDTH - 20 ) == 0 && i > 0 ) {
			neednewline = qtrue;
		}
		if ( cg.centerPrint[i] == ' ' && neednewline ) {
			cg.centerPrint[i] = '\n';
			neednewline = qfalse;
		}
	}
	// -NERVE - SMF

	cg.centerPrintTime = cg.time + 2000;
	cg.centerPrintY = y;
	cg.centerPrintCharWidth = charWidth;

	// count the number of lines for centering
	cg.centerPrintLines = 1;
	s = cg.centerPrint;
	while ( *s ) {
		if ( *s == '\n' ) {
			cg.centerPrintLines++;
		}
		s++;
	}
}
// -NERVE - SMF

/*
===================
CG_DrawCenterString
===================
*/
static void CG_DrawCenterString( void ) {
	char    *start;
	int l;
	int x, y, w;
	float   *color;

	if ( !cg.centerPrintTime ) {
		return;
	}

	color = CG_FadeColor( cg.centerPrintTime, 1000 * cg_centertime.value );
	if ( !color ) {
		cg.centerPrintTime = 0;
		cg.centerPrintPriority = 0;
		return;
	}

	trap_R_SetColor( color );

	start = cg.centerPrint;

	y = cg.centerPrintY - cg.centerPrintLines * BIGCHAR_HEIGHT / 2;

	while ( 1 ) {
		char linebuffer[1024];

		for ( l = 0; l < CP_LINEWIDTH; l++ ) {          // NERVE - SMF - added CP_LINEWIDTH
			if ( !start[l] || start[l] == '\n' ) {
				break;
			}
			linebuffer[l] = start[l];
		}
		linebuffer[l] = 0;

		w = CG_S4ndFont_StrWidth( linebuffer, cg.centerPrintCharWidth, (int)( cg.centerPrintCharWidth * 1.5 ) );

		x = ( SCREEN_WIDTH - w ) / 2;

		CG_DrawStringExt( x, y, linebuffer, color, qfalse, qtrue,
						  cg.centerPrintCharWidth, (int)( cg.centerPrintCharWidth * 1.5 ), 0 );

		y += cg.centerPrintCharWidth * 1.5;

		while ( *start && ( *start != '\n' ) ) {
			start++;
		}
		if ( !*start ) {
			break;
		}
		start++;
	}

	trap_R_SetColor( NULL );
}

/*
================================================================================

CROSSHAIRS

================================================================================
*/

/*
==============
CG_DrawWeapReticle
==============
*/
static void CG_DrawWeapReticle( void ) {
	qboolean snooper, sniper;
	vec4_t color = {0, 0, 0, 1};

	// DHM - Nerve :: So that we will draw reticle
	if ( cgs.gametype >= GT_WOLF && ( ( cg.snap->ps.pm_flags & PMF_FOLLOW ) || cg.demoPlayback ) ) {
		sniper = (qboolean)( cg.snap->ps.weapon == WP_SNIPERRIFLE );
		snooper = (qboolean)( cg.snap->ps.weapon == WP_SNOOPERSCOPE );
	} else {
		sniper = (qboolean)( cg.weaponSelect == WP_SNIPERRIFLE );
		snooper = (qboolean)( cg.weaponSelect == WP_SNOOPERSCOPE );
	}

	if ( sniper ) {
		if ( cg_reticles.integer ) {

			// The rest of this mask (side bars + circular scope image) is
			// built out of 640x480-virtual-space rects, so on 16:9 it now
			// pillarboxes to a centered 4:3 box instead of stretching -
			// but nothing was ever drawn behind it, so the raw 3D world
			// showed through in the real letterbox margins instead of
			// black. Only fill those margins, not the whole screen -
			// CG_FillRectFullscreen would blot out the pillarboxed 4:3
			// interior too, hiding the hairlines (and reticleShaderSimple
			// itself, on builds - like this demo pak - missing that
			// asset, where the interior would otherwise still be showing
			// the raw 3D world, not the black CG_FillRectFullscreen had
			// been drawing over everything, hairlines included).
			CG_FillLetterboxBars( color );

			// sides
			CG_FillRect( 0, 0, 80, 480, color );
			CG_FillRect( 560, 0, 80, 480, color );

			// center
			if ( cgs.media.reticleShaderSimple ) {
				CG_DrawPic( 80, 0, 480, 480, cgs.media.reticleShaderSimple );
			}

			// hairs
			CG_FillRect( 84, 239, 177, 2, color );   // left
			CG_FillRect( 320, 242, 1, 58, color );   // center top
			CG_FillRect( 319, 300, 2, 178, color );  // center bot
			CG_FillRect( 380, 239, 177, 2, color );  // right
		}
	} else if ( snooper ) {
		if ( cg_reticles.integer ) {

			// Same reasoning as the sniper scope above.
			CG_FillLetterboxBars( color );

			// sides
			CG_FillRect( 0, 0, 80, 480, color );
			CG_FillRect( 560, 0, 80, 480, color );

			// center

//----(SA)	added
			// DM didn't like how bright it gets
			{
				vec4_t hcolor = {0.7, .8, 0.7, 0}; // greenish
				float brt;

				brt = cg_reticleBrightness.value;
				Com_Clamp( 0.0f, 1.0f, brt );
				hcolor[0] *= brt;
				hcolor[1] *= brt;
				hcolor[2] *= brt;
				trap_R_SetColor( hcolor );
			}
//----(SA)	end

			if ( cgs.media.snooperShaderSimple ) {
				CG_DrawPic( 80, 0, 480, 480, cgs.media.snooperShaderSimple );
			}

			// hairs

			CG_FillRect( 310, 120, 20, 1, color );   //					-----
			CG_FillRect( 300, 160, 40, 1, color );   //				-------------
			CG_FillRect( 310, 200, 20, 1, color );   //					-----

			CG_FillRect( 140, 239, 360, 2, color );  // horiz ---------------------------

			CG_FillRect( 310, 280, 20, 1, color );   //					-----
			CG_FillRect( 300, 320, 40, 1, color );   //				-------------
			CG_FillRect( 310, 360, 20, 1, color );   //					-----



			CG_FillRect( 400, 220, 1, 40, color );   // l

			CG_FillRect( 319, 60, 2, 360, color );   // vert

			CG_FillRect( 240, 220, 1, 40, color );   // r
		}
	}
}

/*
==============
CG_DrawBinocReticle
==============
*/
static void CG_DrawBinocReticle( void ) {
	if ( cg_reticles.integer && cg_reticleType.integer == 1 ) {
		// an alternative.  This gives nice sharp lines at the expense of a few extra polys
		// cs: the other alternative had no registered shader
		vec4_t color;
		color[0] = color[1] = color[2] = 0;
		color[3] = 1;

		// Same reasoning as CG_DrawWeapReticle's sniper/snooper scopes -
		// binocShaderSimple below is a 640x480-virtual-space mask that now
		// pillarboxes instead of stretching, so the real letterbox
		// margins need to be black or the raw 3D world shows through
		// there - only the margins though, not the whole screen, so the
		// mask image itself (drawn next) isn't covered up too.
		CG_FillLetterboxBars( color );

		if ( cgs.media.binocShaderSimple ) {
			CG_DrawPic( 0, 0, 640, 480, cgs.media.binocShaderSimple );
		}

		CG_FillRect( 146, 239, 348, 1, color );

		CG_FillRect( 188, 234, 1, 13, color );   // ll
		CG_FillRect( 234, 226, 1, 29, color );   // l
		CG_FillRect( 274, 234, 1, 13, color );   // lr
		CG_FillRect( 320, 213, 1, 55, color );   // center
		CG_FillRect( 360, 234, 1, 13, color );   // rl
		CG_FillRect( 406, 226, 1, 29, color );   // r
		CG_FillRect( 452, 234, 1, 13, color );   // rr
	}
}

void CG_FinishWeaponChange( int lastweap, int newweap ); // JPW NERVE


/*
=================
CG_DrawCrosshair
=================
*/
static void CG_DrawCrosshair( void ) {
	float w, h;
	qhandle_t hShader;
	float x, y;
	int weapnum;                // DHM - Nerve

	if ( cg.renderingThirdPerson ) {
		return;
	}

	// VR: the player aims with the weapon in hand; the scope and binoculars have their own lens
	if ( CG_VRHeld() ) {
		return;
	}

	// DHM - Nerve :: show reticle in limbo and spectator
	if ( cgs.gametype >= GT_WOLF && ( ( cg.snap->ps.pm_flags & PMF_FOLLOW ) || cg.demoPlayback ) ) {
		weapnum = cg.snap->ps.weapon;
	} else {
		weapnum = cg.weaponSelect;
	}

	switch ( weapnum ) {

	// weapons that get no reticle
	case WP_NONE:       // no weapon, no crosshair
		if ( cg.zoomedBinoc ) {
			CG_DrawBinocReticle();
		}

		if ( cg.snap->ps.persistant[PERS_TEAM] != TEAM_SPECTATOR ) {
			return;
		}
		break;

	// special reticle for weapon
	case WP_SNIPERRIFLE:
		if ( !( cg.snap->ps.eFlags & EF_MG42_ACTIVE ) ) {

			// JPW NERVE -- don't let players run with rifles -- speed 80 == crouch, 128 == walk, 256 == run
			if ( VectorLength( cg.snap->ps.velocity ) > 127.0f ) {
				if ( cg.snap->ps.weapon == WP_SNIPERRIFLE ) {
					CG_FinishWeaponChange( WP_SNIPERRIFLE, WP_MAUSER );
				}
				if ( cg.snap->ps.weapon == WP_SNOOPERSCOPE ) {
					CG_FinishWeaponChange( WP_SNOOPERSCOPE, WP_GARAND );
				}
			}
			// jpw

			CG_DrawWeapReticle();
			return;
		}
		break;
	default:
		break;
	}

	// using binoculars
	if ( cg.zoomedBinoc ) {
		CG_DrawBinocReticle();
		return;
	}

	if ( cg_drawCrosshair.integer < 0 ) { //----(SA)	moved down so it doesn't keep the scoped weaps from drawing reticles
		return;
	}

	if ( cg.snap->ps.leanf ) { // no crosshair while leaning
		return;
	}

	// VR (the engine sets vr_active): the player aims with the weapon in their hand, no crosshair
	{
		char vr[8];
		trap_Cvar_VariableStringBuffer( "vr_active", vr, sizeof( vr ) );
		if ( vr[0] == '1' ) {
			return;
		}
	}


	// set color based on health
	if ( cg_crosshairHealth.integer ) {
		vec4_t hcolor;

		CG_ColorForHealth( hcolor );
		trap_R_SetColor( hcolor );
	} else {
		trap_R_SetColor( cg.xhairColor );
	}

	w = h = cg_crosshairSize.value;

	// RF, crosshair size represents aim spread
	//S4NDM4NN - Crosshair pulsing option
	if ( cg_crosshairPulse.integer ) {
		float f = (float)cg.snap->ps.aimSpreadScale / 255.0;
		w *= ( 1 + f * 2.0 );
		h *= ( 1 + f * 2.0 );
	}

	x = cg_crosshairX.integer;
	y = cg_crosshairY.integer;
	CG_AdjustFrom640( &x, &y, &w, &h );

	hShader = cgs.media.crosshairShader[ cg_drawCrosshair.integer % NUM_CROSSHAIRS ];

	// NERVE - SMF - modified, fixes crosshair offset in shifted/scaled 3d views
	if ( cg.limboMenu ) { // JPW NERVE
		trap_R_DrawStretchPic( x /*+ cg.refdef.x*/ + 0.5 * ( cg.refdef.width - w ),
							   y /*+ cg.refdef.y*/ + 0.5 * ( cg.refdef.height - h ),
							   w, h, 0, 0, 1, 1, hShader );
	} else {
		// x came from CG_AdjustFrom640 above, which is written for
		// absolute screen positions and now folds cgs.screenXBias into
		// x - but cg_crosshairX is a small user offset (0 by default),
		// not a position, so that bias would otherwise land here as a
		// phantom sideways shift even with no offset set. Subtract it
		// back out so an unset cg_crosshairX still centers on true
		// screen center instead of the old, now letterboxed, virtual
		// center.
		trap_R_DrawStretchPic( x - cgs.screenXBias + 0.5 * ( cgs.glconfig.vidWidth - w ), // JPW NERVE for scaled-down main windows
							   y + 0.5 * ( cgs.glconfig.vidHeight - h ),
							   w, h, 0, 0, 1, 1, hShader );
	}
	// NERVE - SMF
	if ( cg.crosshairShaderAlt[ cg_drawCrosshair.integer % NUM_CROSSHAIRS ] ) {
		w = h = cg_crosshairSize.value;
		x = cg_crosshairX.integer;
		y = cg_crosshairY.integer;
		CG_AdjustFrom640( &x, &y, &w, &h );

		if ( !cg_crosshairHealth.integer ) {
			trap_R_SetColor( cg.xhairColorAlt );
		}


		if ( cg.limboMenu ) { // JPW NERVE
			trap_R_DrawStretchPic( x + 0.5 * ( cg.refdef.width - w ), y + 0.5 * ( cg.refdef.height - h ),
								   w, h, 0, 0, 1, 1, cg.crosshairShaderAlt[ cg_drawCrosshair.integer % NUM_CROSSHAIRS ] );
		} else {
			// Same screenXBias correction as the primary crosshair above.
			trap_R_DrawStretchPic( x - cgs.screenXBias + 0.5 * ( cgs.glconfig.vidWidth - w ), y + 0.5 * ( cgs.glconfig.vidHeight - h ), // JPW NERVE fix for small main windows (dunno why people still do this, but it's supported)
								   w, h, 0, 0, 1, 1, cg.crosshairShaderAlt[ cg_drawCrosshair.integer % NUM_CROSSHAIRS ] );
		}
	}
	// -NERVE - SMF
}



/*
=================
CG_ScanForCrosshairEntity
=================
*/
static void CG_ScanForCrosshairEntity( void ) {
	trace_t trace;
	vec3_t start, end;
	int content;

	VectorCopy( cg.refdef.vieworg, start );
	VectorMA( start, 8192, cg.refdef.viewaxis[0], end );    //----(SA)	changed from 8192

	CG_Trace( &trace, start, vec3_origin, vec3_origin, end,
			  cg.snap->ps.clientNum, CONTENTS_SOLID | CONTENTS_BODY | CONTENTS_ITEM );

	if ( trace.entityNum >= MAX_CLIENTS ) {
		return;
	}

	// if the player is in fog, don't show it
	content = trap_CM_PointContents( trace.endpos, 0 );
	if ( content & CONTENTS_FOG ) {
		return;
	}

	// if the player is invisible, don't show it
	if ( cg_entities[ trace.entityNum ].currentState.powerups & ( 1 << PW_INVIS ) ) {
		return;
	}

	// update the fade timer
	cg.crosshairClientNum = trace.entityNum;
	cg.crosshairClientTime = cg.time;
	if ( cg.crosshairClientNum != cg.identifyClientNum && cg.crosshairClientNum != ENTITYNUM_WORLD ) {
		cg.identifyClientRequest = cg.crosshairClientNum;
	}
}

/*
==============
CG_DrawDynamiteStatus
==============
*/
static void CG_DrawDynamiteStatus( void ) {
	float color[4];
	char        *name;
	int timeleft;
	float w;

	if ( cg.snap->ps.weapon != WP_DYNAMITE && cg.snap->ps.weapon != WP_DYNAMITE2 ) {
		return;
	}

	if ( cg.snap->ps.grenadeTimeLeft <= 0 ) {
		return;
	}

	timeleft = cg.snap->ps.grenadeTimeLeft;
	color[0] = color[3] = 1.0f;

	// fade red as it pulses past seconds
	color[1] = color[2] = 1.0f - ( (float)( timeleft % 1000 ) * 0.001f );

	if ( timeleft < 300 ) {        // fade up the text
		color[3] = (float)timeleft / 300.0f;
	}

	trap_R_SetColor( color );

	timeleft *= 5;
	timeleft -= ( timeleft % 5000 );
	timeleft += 5000;
	timeleft /= 1000;

	name = va( "Timer: 30" );
	w = CG_S4ndFont_StrWidth( name, BIGCHAR_WIDTH, BIGCHAR_HEIGHT );

	color[3] *= cg_hudAlpha.value;
	CG_DrawBigStringColor( 320 - w / 2, 170, name, color );

	trap_R_SetColor( NULL );
}


#define CH_KNIFE_DIST       48  // from g_weapon.c
#define CH_LADDER_DIST      100
#define CH_WATER_DIST       100
#define CH_BREAKABLE_DIST   64
#define CH_DOOR_DIST        96

#define CH_DIST             100 //128		// use the largest value from above

/*
==============
CG_CheckForCursorHints
    concept in progress...
==============
*/
void CG_CheckForCursorHints( void ) {
	trace_t trace;
	vec3_t start, end;
	centity_t   *tracent;
	float dist;


	if ( cg.renderingThirdPerson ) {
		return;
	}

	if ( cg.snap->ps.serverCursorHint ) {  // server is dictating a cursor hint, use it.
		cg.cursorHintTime = cg.time;
		cg.cursorHintFade = 500;    // fade out time
		cg.cursorHintIcon = cg.snap->ps.serverCursorHint;
		cg.cursorHintValue = cg.snap->ps.serverCursorHintVal;
		return;
	}


	// From here on it's client-side cursor hints.  So if the server isn't sending that info (as an option)
	// then it falls into here and you can get basic cursorhint info if you want, but not the detailed info
	// the server sends.

	// the trace
	VectorCopy( cg.refdef.vieworg, start );
	VectorMA( start, CH_DIST, cg.refdef.viewaxis[0], end );

	CG_Trace( &trace, start, vec3_origin, vec3_origin, end, cg.snap->ps.clientNum, MASK_PLAYERSOLID );

	if ( trace.fraction == 1 ) {
		return;
	}

	dist = trace.fraction * CH_DIST;

	tracent = &cg_entities[ trace.entityNum ];

	//
	// world
	//
	if ( trace.entityNum == ENTITYNUM_WORLD ) {
		// if looking into water, warn if you don't have a breather
		if ( ( trace.contents & CONTENTS_WATER ) && !( cg.snap->ps.powerups[PW_BREATHER] ) ) {
			if ( dist <= CH_WATER_DIST ) {
				cg.cursorHintIcon = HINT_WATER;
				cg.cursorHintTime = cg.time;
				cg.cursorHintFade = 500;
			}
		}
		// ladder
		else if ( ( trace.surfaceFlags & SURF_LADDER ) && !( cg.snap->ps.pm_flags & PMF_LADDER ) ) {
			if ( dist <= CH_LADDER_DIST ) {
				cg.cursorHintIcon = HINT_LADDER;
				cg.cursorHintTime = cg.time;
				cg.cursorHintFade = 500;
			}
		}
	}
	//
	// people
	//
	else if ( trace.entityNum < MAX_CLIENTS ) {

		// knife
		if ( trace.entityNum < MAX_CLIENTS && ( cg.snap->ps.weapon == WP_KNIFE || cg.snap->ps.weapon == WP_KNIFE2 ) ) {
			if ( dist <= CH_KNIFE_DIST ) {
				vec3_t pforward, eforward;
				AngleVectors( cg.snap->ps.viewangles,   pforward, NULL, NULL );
				AngleVectors( tracent->lerpAngles,      eforward, NULL, NULL );

				if ( DotProduct( eforward, pforward ) > 0.9f ) {   // from behind
					cg.cursorHintIcon = HINT_KNIFE;
					cg.cursorHintTime = cg.time;
					cg.cursorHintFade = 100;
				}
			}
		}
	}
	//
	// other entities
	//
	else {
		if ( tracent->currentState.dmgFlags ) {
			switch ( tracent->currentState.dmgFlags ) {
			case HINT_DOOR:
				if ( dist < CH_DOOR_DIST ) {
					cg.cursorHintIcon = HINT_DOOR;
					cg.cursorHintTime = cg.time;
					cg.cursorHintFade = 500;
				}
				break;
			case HINT_MG42:
				if ( dist < CH_DOOR_DIST && !( cg.snap->ps.eFlags & EF_MG42_ACTIVE ) ) {
					cg.cursorHintIcon = HINT_ACTIVATE;
					cg.cursorHintTime = cg.time;
					cg.cursorHintFade = 500;
				}
				break;
			}
		} else {
			if ( tracent->currentState.eType == ET_EXPLOSIVE ) {
				if ( ( dist < CH_BREAKABLE_DIST ) && ( cg.cursorHintIcon != HINT_FORCENONE ) ) { // JPW NERVE so we don't get breakables in trigger_objective_info fields for wrong team (see code chunk in g_main.c)
					cg.cursorHintIcon = HINT_BREAKABLE;
					cg.cursorHintTime = cg.time;
					cg.cursorHintFade = 500;
				}
			}
		}
	}
}


/*
=====================
CG_DrawCrosshairNames
=====================
*/
static void CG_DrawCrosshairNames( void ) {
	float       *color;
	char        *name;
	float w;
	// NERVE - SMF
	const char  *s, *playerClass;
	int playerHealth, val;
	vec4_t c;
	// -NERVE - SMF

	if ( cg_drawCrosshair.integer < 0 ) {
		return;
	}
	if ( !cg_drawCrosshairNames.integer ) {
		return;
	}
	if ( cg.renderingThirdPerson ) {
		return;
	}

	// NERVE - SMF - we don't want to do this in warmup
	if ( cgs.gamestate != GS_PLAYING && cgs.gametype == GT_WOLF_STOPWATCH ) {
		return;
	}

	// scan the known entities to see if the crosshair is sighted on one
	CG_ScanForCrosshairEntity();

	// draw the name of the player being looked at
	color = CG_FadeColor( cg.crosshairClientTime, 1000 );

	if ( !color ) {
		trap_R_SetColor( NULL );
		return;
	}

	// NERVE - SMF
	if ( cg.crosshairClientNum > MAX_CLIENTS ) {
		return;
	}

	// we only want to see players on our team
	if ( cgs.clientinfo[cg.snap->ps.clientNum].team != TEAM_SPECTATOR
		 && cgs.clientinfo[ cg.crosshairClientNum ].team != cgs.clientinfo[cg.snap->ps.clientNum].team ) {
		return;
	}

	// determine player class
	val = cg_entities[ cg.crosshairClientNum ].currentState.teamNum;
	if ( val == 0 ) {
		playerClass = "S";
	} else if ( val == 1 ) {
		playerClass = "M";
	} else if ( val == 2 ) {
		playerClass = "E";
	} else if ( val == 3 ) {
		playerClass = "L";
	} else {
		playerClass = "";
	}

	name = cgs.clientinfo[ cg.crosshairClientNum ].name;

	s = va( "[%s] %s", CG_TranslateString( playerClass ), name );
	if ( !s ) {
		return;
	}
	w = CG_S4ndFont_StrWidth( s, SMALLCHAR_WIDTH, SMALLCHAR_HEIGHT );

	// draw the name and class

	if ( cg_drawCrosshairNames.integer == 1 ) {
		CG_DrawSmallStringColor( 320 - w / 2, 170, s, color );
	} else
	{
		CG_DrawStringExt( 320 - w / 2, 170, s, color, qfalse, qtrue,
						  MEDCHAR_WIDTH, MEDCHAR_HEIGHT, 0 );
	}

	// draw the health bar
	playerHealth = cg.identifyClientHealth;

	if ( cg.crosshairClientNum == cg.identifyClientNum ) {
		float barFrac = (float)playerHealth / 100;

		if ( barFrac > 1.0 ) {
			barFrac = 1.0;
		} else if ( barFrac < 0 ) {
			barFrac = 0;
		}

		c[0] = 1.0f;
		c[1] = c[2] = barFrac;
		c[3] = 0.25 + barFrac * 0.5 * color[3];

		CG_FilledBar( 320 - w / 2, 190, 110, 10, c, NULL, NULL, barFrac, 16 );
	}
	// -NERVE - SMF

	trap_R_SetColor( NULL );
}

//==============================================================================

/*
=================
CG_DrawSpectator
=================
*/
static void CG_DrawSpectator( void ) {
	CG_DrawBigString( 320 - 9 * 8, 440, CG_TranslateString( "SPECTATOR" ), 1.0F );
	if ( cgs.gametype == GT_TEAM || cgs.gametype == GT_CTF ) {
		CG_DrawBigString( 320 - 25 * 8, 460, "use the TEAM menu to play", 1.0F );
	}
}

/*
=================
CG_DrawVote
=================
*/
static void CG_DrawVote( void ) {
	char    *s;
	char str1[32], str2[32];
	float color[4] = { 1, 1, 0, 1 };
	int sec;

	if ( cgs.complaintEndTime > cg.time ) {

		if ( cgs.complaintClient == -1 ) {
			s = "Your complaint has been filed";
			CG_DrawStringExt( 8, 200, CG_TranslateString( s ), color, qtrue, qfalse, TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 80 );
			return;
		}
		if ( cgs.complaintClient == -2 ) {
			s = "Complaint dismissed";
			CG_DrawStringExt( 8, 200, CG_TranslateString( s ), color, qtrue, qfalse, TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 80 );
			return;
		}
		if ( cgs.complaintClient == -3 ) {
			s = "Server Host cannot be complained against";
			CG_DrawStringExt( 8, 200, CG_TranslateString( s ), color, qtrue, qfalse, TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 80 );
			return;
		}
		if ( cgs.complaintClient == -4 ) {
			s = "You were team-killed by the Server Host";
			CG_DrawStringExt( 8, 200, CG_TranslateString( s ), color, qtrue, qfalse, TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 80 );
			return;
		}

		Q_strncpyz( str1, CG_WasmSafeBinding( "vote yes", "vote yes" ), 32 );
		Q_strncpyz( str2, CG_WasmSafeBinding( "vote no", "vote no" ), 32 );

		s = va( CG_TranslateString( "File complaint against %s for team-killing?" ), cgs.clientinfo[cgs.complaintClient].name );
		CG_DrawStringExt( 8, 200, s, color, qtrue, qfalse, TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 80 );

		s = va( CG_TranslateString( "Press '%s' for YES, or '%s' for No" ), str1, str2 );
		CG_DrawStringExt( 8, 214, s, color, qtrue, qfalse, TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 80 );
		return;
	}

	if ( !cgs.voteTime ) {
		return;
	}

	Q_strncpyz( str1, CG_WasmSafeBinding( "vote yes", "vote yes" ), 32 );
	Q_strncpyz( str2, CG_WasmSafeBinding( "vote no", "vote no" ), 32 );

	// play a talk beep whenever it is modified
	if ( cgs.voteModified ) {
		cgs.voteModified = qfalse;
		trap_S_StartLocalSound( cgs.media.talkSound, CHAN_LOCAL_SOUND );
	}

	sec = ( VOTE_TIME - ( cg.time - cgs.voteTime ) ) / 1000;
	if ( sec < 0 ) {
		sec = 0;
	}

	if ( !( cg.snap->ps.eFlags & EF_VOTED ) ) {
		s = va( CG_TranslateString( "VOTE(%i):%s" ), sec, cgs.voteString );
		CG_DrawStringExt( 8, 200, s, color, qtrue, qfalse, TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 60 );

		s = va( CG_TranslateString( "YES(%s):%i, NO(%s):%i" ), str1, cgs.voteYes, str2, cgs.voteNo );
		CG_DrawStringExt( 8, 214, s, color, qtrue, qfalse, TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 60 );
	} else {
		s = va( CG_TranslateString( "Y:%i, N:%i" ), cgs.voteYes, cgs.voteNo );
		CG_DrawStringExt( 8, 214, s, color, qtrue, qfalse, TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 20 );
	}
}

/*
=================
CG_DrawIntermission
=================
*/
static void CG_DrawReplayBanner( void );
void CG_DrawReplayStatus( void );
float CG_ReplayHudLeft( void );

/*
=================
CG_ReplayGrenadeClicks

The HUD clicks off the seconds while a grenade is primed (from the weapon icon, which a replay doesn't draw).
The server sets grenadeTimeLeft on the viewer for the priming that came before a thrown grenade.
=================
*/
static void CG_ReplayGrenadeClicks( void ) {
	static int last;
	int left = cg.snap->ps.grenadeTimeLeft;

	if ( left > 0 ) {
		if ( ( last % 1000 ) < ( left % 1000 ) ) {
			switch ( left / 1000 ) {
			case 3: trap_S_StartLocalSound( cgs.media.grenadePulseSound4, CHAN_LOCAL_SOUND ); break;
			case 2: trap_S_StartLocalSound( cgs.media.grenadePulseSound3, CHAN_LOCAL_SOUND ); break;
			case 1: trap_S_StartLocalSound( cgs.media.grenadePulseSound2, CHAN_LOCAL_SOUND ); break;
			case 0: trap_S_StartLocalSound( cgs.media.grenadePulseSound1, CHAN_LOCAL_SOUND ); break;
			}
		}
		last = left;
	} else {
		last = 0;
	}
}

/*
=================
CG_DrawReplayObjective

The replay shows no HUD, so a player carrying the objective is shown with the game's own objective icon
above the name banner.  The carried flag is part of the target's recorded entity state.
=================
*/
static void CG_DrawReplayObjective( void ) {
	vec4_t white = { 1.f, 1.f, 1.f, 1.f };
	int num = cg.replayClientNum;

	if ( num < 0 || num >= MAX_CLIENTS ) {
		return;
	}
	if ( !( cg_entities[num].currentState.powerups & ( ( 1 << PW_REDFLAG ) | ( 1 << PW_BLUEFLAG ) ) ) ) {
		return;
	}

	trap_R_SetColor( white );
	CG_DrawPic( CG_ReplayHudLeft() - 4, 340, 56, 56, cgs.media.objectiveIcon );
	trap_R_SetColor( NULL );
}

/* "PLAY OF THE GAME", or "HIGHLIGHT" when the replay server is playing a player's highlight. */
static const char *CG_ReplayKindLabel( void ) {
	char kind[16];

	trap_Cvar_VariableStringBuffer( "g_replayKind", kind, sizeof( kind ) );
	return !Q_stricmp( kind, "highlight" ) ? "HIGHLIGHT" : "PLAY OF THE GAME";
}

/*
=================
CG_DrawReplaySplash

On a replay server (the browser's play-of-the-game player) the scoreboard before and after the
clip is just noise, so show the wolf emblem full screen instead, like the exported video does.
=================
*/
static void CG_DrawReplaySplash( void ) {
	vec4_t black = { 0.02f, 0.025f, 0.03f, 1.f };
	vec4_t white = { 1.f, 1.f, 1.f, 1.f };
	vec4_t gold = { 0.78f, 0.64f, 0.29f, 1.f };
	const char *name = NULL;
	char line[MAX_STRING_CHARS];
	int x;

	// the whole window, including any letterbox bars
	trap_R_SetColor( black );
	trap_R_DrawStretchPic( 0, 0, cgs.glconfig.vidWidth, cgs.glconfig.vidHeight, 0, 0, 0, 0, cgs.media.whiteShader );

	trap_R_SetColor( NULL );
	CG_DrawPic( 320 - 210, 125, 420, 149, cgs.media.replayLogo );     /* the S4NDMoD26 mark, 1024x365 */

	x = 320 - ( CG_S4ndFont_StrWidth( "S4NDMoD26", BIGCHAR_WIDTH, BIGCHAR_HEIGHT ) ) / 2;
	CG_DrawBigStringColor( x, 330, "S4NDMoD26", white );

	if ( cg.replayClientNum >= 0 && cg.replayClientNum < MAX_CLIENTS && cgs.clientinfo[cg.replayClientNum].infoValid ) {
		name = cgs.clientinfo[cg.replayClientNum].name;
	}
	if ( cg.replayPhase == REPLAY_PHASE_COUNTDOWN && cg.replayCountdownEndTime > cg.time ) {
		Com_sprintf( line, sizeof( line ), "%s IN %d", CG_ReplayKindLabel(), ( cg.replayCountdownEndTime - cg.time + 999 ) / 1000 );
	} else if ( name ) {
		Com_sprintf( line, sizeof( line ), "%s: %s", CG_ReplayKindLabel(), name );
	} else {
		Com_sprintf( line, sizeof( line ), "%s", CG_ReplayKindLabel() );
	}
	x = 320 - ( CG_S4ndFont_StrWidth( line, SMALLCHAR_WIDTH, SMALLCHAR_HEIGHT ) ) / 2;
	CG_DrawStringExt( x, 372, line, gold, qfalse, qtrue, SMALLCHAR_WIDTH, SMALLCHAR_HEIGHT, 0 );
}

static qboolean CG_ReplayServerMode( void ) {
	char buf[MAX_QPATH];

	trap_Cvar_VariableStringBuffer( "g_replayLoadFile", buf, sizeof( buf ) );
	return buf[0] != '\0';
}

/*
=================
CG_DrawReplayCountdownLine

End-of-round countdown to the play of the game, drawn over the scoreboard: a small gold line in the gap between
the victory art (it ends at y=146) and the team panels (they start at y=155), with the same star the scoreboard
puts beside the player's name.  Nothing is covered.
=================
*/
static void CG_DrawReplayCountdownLine( void ) {
	vec4_t gold = { 0.95f, 0.76f, 0.31f, 1.f };
	char line[MAX_STRING_CHARS];
	float w;
	int x, remaining;

	if ( cg.replayPhase != REPLAY_PHASE_COUNTDOWN || cg.replayCountdownEndTime <= cg.time ) {
		return;
	}
	remaining = ( cg.replayCountdownEndTime - cg.time + 999 ) / 1000;
	Com_sprintf( line, sizeof( line ), "%s IN %d", CG_ReplayKindLabel(), remaining );
	w = CG_S4ndFont_StrWidth( line, 7, 7 );
	x = 320 - ( w + 9 ) / 2;

	trap_R_SetColor( NULL );
	CG_DrawPic( x, 146, 7, 7, cgs.media.replayStar );
	CG_DrawStringExt( x + 9, 146, line, gold, qfalse, qtrue, 7, 7, 0 );     /* 7 high: the gap is about 7 units */
}

static void CG_DrawIntermission( void ) {
	cg.scoreFadeTime = cg.time;
	if ( cg.inReplay && cg.replayPhase == REPLAY_PHASE_PLAYBACK ) {
		CG_DrawReplayBanner();
		CG_DrawReplayObjective();
		CG_ReplayGrenadeClicks();
		CG_DrawCenterString();
		if ( cg_drawNotifyText.integer ) {
			CG_DrawNotify();
		}
		return;
	}
	if ( CG_ReplayServerMode() ) {
		CG_DrawReplaySplash();
		return;
	}
	CG_DrawScoreboard();
	CG_DrawReplayCountdownLine();
}

/*
=================
CG_ActivateLimboMenu

NERVE - SMF
=================
*/
static void CG_ActivateLimboMenu( void ) {
	// ATVI Wolfenstein Misc #339
	// track when the UI would disable limbo, that leaves us in an inconsistent latch state
	// the inconsistent state is a good thing most of the time, except when game sends us back to free fly
	// that had the bad effect of triggering limbo again
	static qboolean ui_disable = qfalse;
	// track when we see cgame conditions change and need to emit a new limbo console command
	static qboolean latch = qfalse;
	qboolean test;
	char buf[32];

	if ( cgs.gametype < GT_WOLF ) {
		return;
	}

	// Never leave the team-select / limbo menu up over a replay.  On a replay server (the browser
	// plays POTG clips on its own local server) the viewer is a spectator, which would otherwise
	// pop it open and shrink the 3D view into the limbo window.
	if ( cg.replayPhase == REPLAY_PHASE_COUNTDOWN || cg.replayPhase == REPLAY_PHASE_PLAYBACK || cg.inReplay ) {
		trap_Cvar_VariableStringBuffer( "ui_limboMode", buf, sizeof( buf ) );
		if ( atoi( buf ) || latch ) {
			trap_SendConsoleCommand( "CloseLimboMenu\n" );
			latch = qfalse;
		}
		cg.limboMenu = qfalse;
		return;
	}

	// a test to detect when UI closes the limbo
	trap_Cvar_VariableStringBuffer( "ui_limboMode", buf, sizeof( buf ) );
	if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_SPECTATOR && atoi( buf ) == 0 && latch == 1 ) {
		ui_disable = qtrue;
	}

	// should we open the limbo menu
	if ( cg.snap->ps.pm_type == PM_INTERMISSION ) {
		test = qfalse;
	} else {
		test = cg.snap->ps.pm_flags & PMF_LIMBO || cg.snap->ps.persistant[PERS_TEAM] == TEAM_SPECTATOR || cg.warmup;
	}

	// auto open/close limbo mode
	if ( cg_popupLimboMenu.integer ) {
		// we don't want to trigger limbo in this very particular case
		if ( ui_disable && cg.snap->ps.persistant[PERS_TEAM] == TEAM_SPECTATOR && test && !latch ) {
			// ATVI Wolfenstein Misc #413
			// we manually update this, otherwise there's a chance team selections won't work
			trap_Cvar_Set( "mp_currentTeam", "2" );
			latch = 1;
			ui_disable = qfalse;
		}
		if ( test && !latch ) {
			trap_SendConsoleCommand( "OpenLimboMenu\n" );
			latch = qtrue;
			ui_disable = qfalse;
		} else if ( !test && latch ) {
			trap_SendConsoleCommand( "CloseLimboMenu\n" );
			latch = qfalse;
		}
	}

	if ( atoi( buf ) ) {
		cg.limboMenu = qtrue;
	} else {
		cg.limboMenu = qfalse;
	}
}

/*
=================
CG_DrawSpectatorMessage
=================
*/
static void CG_DrawSpectatorMessage( void ) {
	float color[4] = { 1, 1, 1, 1 };
	const char *str, *str2;
	float x, y;
	char buf[32];

	if ( cgs.gametype < GT_WOLF ) {
		return;
	}

	if ( !cg_descriptiveText.integer ) {
		return;
	}

	if ( !( cg.snap->ps.pm_flags & PMF_LIMBO || cg.snap->ps.persistant[PERS_TEAM] == TEAM_SPECTATOR ) ) {
		return;
	}

	trap_Cvar_VariableStringBuffer( "ui_limboMode", buf, sizeof( buf ) );
	if ( atoi( buf ) ) {
		return;
	}

	Controls_GetConfig();

	x = 80;
	y = 408;

	str2 = CG_WasmSafeBinding( "OpenLimboMenu", "ESCAPE" );
	str = va( CG_TranslateString( "- Press %s to open Limbo Menu" ), str2 );
	CG_DrawStringExt( x, y, str, color, qtrue, 0, TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 0 );
	y += TINYCHAR_HEIGHT;

	str2 = CG_WasmSafeBinding( "mp_QuickMessage", "V" );
	str = va( CG_TranslateString( "- Press %s to open quick message menu" ), str2 );
	CG_DrawStringExt( x, y, str, color, qtrue, 0, TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 0 );
	y += TINYCHAR_HEIGHT;

	str2 = CG_WasmSafeBinding( "+attack", "MOUSE1" );
	str = va( CG_TranslateString( "- Press %s to follow next player" ), str2 );
	CG_DrawStringExt( x, y, str, color, qtrue, 0, TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 0 );
	y += TINYCHAR_HEIGHT;
}

/*
=================
CG_DrawLimboMessage
=================
*/

#define INFOTEXT_STARTX 150

static void CG_DrawLimboMessage( void ) {
	float color[4] = { 1, 1, 1, 1 };
	const char *str;
	playerState_t *ps;
	//int w;

	if ( cgs.gametype < GT_WOLF ) {
		return;
	}

	ps = &cg.snap->ps;

	if ( ps->stats[STAT_HEALTH] > 0 ) {
		return;
	}

	if ( cg.snap->ps.pm_flags & PMF_LIMBO || cgs.clientinfo[cg.clientNum].team == TEAM_SPECTATOR ) {
		return;
	}

	color[3] *= cg_hudAlpha.value;

	if ( cg_descriptiveText.integer ) {
		str = CG_TranslateString( "You are wounded and waiting for a medic." );
		CG_DrawTinyStringColor( INFOTEXT_STARTX, 66, str, color );

		str = CG_TranslateString( "Press JUMP to go into reinforcement queue." );
		CG_DrawTinyStringColor( INFOTEXT_STARTX, 76, str, color );
	}

	// JPW NERVE
	if ( cg.snap->ps.persistant[PERS_RESPAWNS_LEFT] == 0 ) {
		str = CG_TranslateString( "No more reinforcements this round." );
	} else if ( cgs.clientinfo[cg.snap->ps.clientNum].team == TEAM_RED ) {
		str = va( CG_TranslateString( "Reinforcements deploy in %d seconds." ),
				  (int)( 1 + (float)( ( cg_redlimbotime.integer - ( ( cgs.aReinfOffset[TEAM_RED] + cg.time - cgs.levelStartTime ) % cg_redlimbotime.integer ) ) ) * 0.001f ) );
	} else {
		str = va( CG_TranslateString( "Reinforcements deploy in %d seconds." ),
				  (int)( 1 + (float)( ( cg_bluelimbotime.integer - ( ( cgs.aReinfOffset[TEAM_BLUE] + cg.time - cgs.levelStartTime ) % cg_bluelimbotime.integer ) ) ) * 0.001f ) );
	}

	CG_DrawTinyStringColor( INFOTEXT_STARTX, 86, str, color );
	// jpw

	trap_R_SetColor( NULL );
}
// -NERVE - SMF

/*
=================
CG_DrawFollow
=================
*/
static qboolean CG_DrawFollow( void ) {
	vec4_t color;
	const char  *name;
	char deploytime[128];        // JPW NERVE

	if ( !( cg.snap->ps.pm_flags & PMF_FOLLOW ) ) {
		return qfalse;
	}

	color[0] = 1;
	color[1] = 1;
	color[2] = 1;
	color[3] = 1;

	// JPW NERVE -- if in limbo, show different follow message
	if ( cg.snap->ps.pm_flags & PMF_LIMBO ) {
		color[1] = 0.0;
		color[2] = 0.0;
			if ( cg.snap->ps.persistant[PERS_RESPAWNS_LEFT] == 0 ) {
				Com_sprintf( deploytime, sizeof( deploytime ), "%s", CG_TranslateString( "No more deployments this round" ) );
			} else if ( cgs.clientinfo[cg.snap->ps.clientNum].team == TEAM_RED ) {
				Com_sprintf( deploytime, sizeof( deploytime ), CG_TranslateString( "Deploying in %d seconds" ),
						 (int)( 1 + (float)( ( cg_redlimbotime.integer - ( ( cgs.aReinfOffset[TEAM_RED] + cg.time - cgs.levelStartTime ) % cg_redlimbotime.integer ) ) ) * 0.001f ) );
			} else {
				Com_sprintf( deploytime, sizeof( deploytime ), CG_TranslateString( "Deploying in %d seconds" ),
						 (int)( 1 + (float)( ( cg_bluelimbotime.integer - ( ( cgs.aReinfOffset[TEAM_BLUE] + cg.time - cgs.levelStartTime ) % cg_bluelimbotime.integer ) ) ) * 0.001f ) );
			}

		CG_DrawStringExt( INFOTEXT_STARTX, 66, deploytime, color, qtrue, qfalse, TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 80 );

		// DHM - Nerve :: Don't display if you're following yourself
		if ( cg.snap->ps.clientNum != cg.clientNum ) {
				Com_sprintf( deploytime, sizeof( deploytime ), "(%s %s)", CG_TranslateString( "Following" ), cgs.clientinfo[ cg.snap->ps.clientNum ].name );
			CG_DrawStringExt( INFOTEXT_STARTX, 76, deploytime, color, qtrue, qfalse, TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 80 );
		}
	} else {
		// jpw
		CG_DrawTinyString( INFOTEXT_STARTX, 66, CG_TranslateString( "following" ), 1.0F );

		name = cgs.clientinfo[ cg.snap->ps.clientNum ].name;

		CG_DrawStringExt( INFOTEXT_STARTX + 81, 66, name, color, qtrue, qtrue, TINYCHAR_WIDTH, TINYCHAR_HEIGHT, 0 );
	} // JPW NERVE
	return qtrue;
}


/*
=================
CG_DrawWarmup
=================
*/
static void CG_DrawWarmup( void ) {
	int w;
	int sec;
	int cw;
	const char  *s, *s1, *s2;

	sec = cg.warmup;
	if ( !sec ) {
		if ( cgs.gamestate == GS_WAITING_FOR_PLAYERS ) {
			cw = 10;

			s = CG_TranslateString( "Game Stopped - Waiting for more players" );

			w = CG_DrawStrlen( s );
			CG_DrawStringExt( 320 - (int)( w * CG_S4ndFont_Advance( 12, 18 ) / 2 ), 120, s, colorWhite, qfalse, qtrue, 12, 18, 0 );


			s1 = va( CG_TranslateString( "Waiting for %i players" ), cgs.minclients );
			s2 = CG_TranslateString( "or call a vote to start match" );

			w = CG_DrawStrlen( s1 );
			CG_DrawStringExt( 320 - (int)( w * CG_S4ndFont_Advance( cw, (int)( cw * 1.5 ) ) / 2 ), 160, s1, colorWhite,
							  qfalse, qtrue, cw, (int)( cw * 1.5 ), 0 );

			w = CG_DrawStrlen( s2 );
			CG_DrawStringExt( 320 - (int)( w * CG_S4ndFont_Advance( cw, (int)( cw * 1.5 ) ) / 2 ), 180, s2, colorWhite,
							  qfalse, qtrue, cw, (int)( cw * 1.5 ), 0 );

			return;
		}

		return;
	}

	sec = ( sec - cg.time ) / 1000;
	if ( sec < 0 ) {
		sec = 0;
	}

	if ( cgs.gametype == GT_WOLF_STOPWATCH ) {
		s = va( "%s %i", CG_TranslateString( "(WARMUP) Match begins in:" ), sec + 1 );
	} else {
		s = va( "%s %i", CG_TranslateString( "(WARMUP) Match begins in:" ), sec + 1 );
	}

	if ( cg_announcer.integer && sec == 4 && cg.warmupCount < 1 ) {
		//abuse cg.warmupCount since its not really used anywhere
		cg.warmupCount++;
		trap_S_StartLocalSound( cgs.media.countPrepareSound, CHAN_ANNOUNCER );
	}

	w = CG_DrawStrlen( s );
	CG_DrawStringExt( 320 - (int)( w * CG_S4ndFont_Advance( 12, 18 ) / 2 ), 120, s, colorWhite, qfalse, qtrue, 12, 18, 0 );

	// NERVE - SMF - stopwatch stuff
	s1 = "";
	s2 = "";

	if ( cgs.gametype == GT_WOLF_STOPWATCH ) {
		const char  *cs;
		int defender;

		s = va( "%s %i", CG_TranslateString( "Stopwatch Round" ), cgs.currentRound + 1 );

		cs = CG_ConfigString( CS_MULTI_INFO );
		defender = atoi( Info_ValueForKey( cs, "defender" ) );

		if ( !defender ) {
			if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_RED ) {
				if ( cgs.currentRound == 1 ) {
					s1 = "You have been switched to the Axis team";
					s2 = "Keep the Allies from beating the clock!";
				} else {
					s1 = "You are on the Axis team";
				}
			} else if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_BLUE ) {
				if ( cgs.currentRound == 1 ) {
					s1 = "You have been switched to the Allied team";
					s2 = "Try to beat the clock!";
				} else {
					s1 = "You are on the Allied team";
				}
			}
		} else {
			if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_RED ) {
				if ( cgs.currentRound == 1 ) {
					s1 = "You have been switched to the Axis team";
					s2 = "Try to beat the clock!";
				} else {
					s1 = "You are on the Axis team";
				}
			} else if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_BLUE ) {
				if ( cgs.currentRound == 1 ) {
					s1 = "You have been switched to the Allied team";
					s2 = "Keep the Axis from beating the clock!";
				} else {
					s1 = "You are on the Allied team";
				}
			}
		}

		if ( strlen( s1 ) ) {
			s1 = CG_TranslateString( s1 );
		}

		if ( strlen( s2 ) ) {
			s2 = CG_TranslateString( s2 );
		}

		cw = 10;

		w = CG_DrawStrlen( s );
		CG_DrawStringExt( 320 - (int)( w * CG_S4ndFont_Advance( cw, (int)( cw * 1.5 ) ) / 2 ), 140, s, colorWhite,
						  qfalse, qtrue, cw, (int)( cw * 1.5 ), 0 );

		w = CG_DrawStrlen( s1 );
		CG_DrawStringExt( 320 - (int)( w * CG_S4ndFont_Advance( cw, (int)( cw * 1.5 ) ) / 2 ), 160, s1, colorWhite,
						  qfalse, qtrue, cw, (int)( cw * 1.5 ), 0 );

		w = CG_DrawStrlen( s2 );
		CG_DrawStringExt( 320 - (int)( w * CG_S4ndFont_Advance( cw, (int)( cw * 1.5 ) ) / 2 ), 180, s2, colorWhite,
						  qfalse, qtrue, cw, (int)( cw * 1.5 ), 0 );
	}
}

//==================================================================================

/*
=================
CG_DrawFlashFade
=================
*/
static void CG_DrawFlashFade( void ) {
	static int lastTime;
	vec4_t col;

	if ( cgs.fadeStartTime + cgs.fadeDuration < cg.time ) {
		cgs.fadeAlphaCurrent = cgs.fadeAlpha;
	} else if ( cgs.fadeAlphaCurrent != cgs.fadeAlpha ) {
		int time;
		int elapsed = ( time = trap_Milliseconds() ) - lastTime;  // we need to use trap_Milliseconds() here since the cg.time gets modified upon reloading
		lastTime = time;
		if ( elapsed < 500 && elapsed > 0 ) {
			if ( cgs.fadeAlphaCurrent > cgs.fadeAlpha ) {
				cgs.fadeAlphaCurrent -= ( (float)elapsed / (float)cgs.fadeDuration );
				if ( cgs.fadeAlphaCurrent < cgs.fadeAlpha ) {
					cgs.fadeAlphaCurrent = cgs.fadeAlpha;
				}
			} else {
				cgs.fadeAlphaCurrent += ( (float)elapsed / (float)cgs.fadeDuration );
				if ( cgs.fadeAlphaCurrent > cgs.fadeAlpha ) {
					cgs.fadeAlphaCurrent = cgs.fadeAlpha;
				}
			}
		}
	}
	// now draw the fade
	if ( cgs.fadeAlphaCurrent > 0.0 ) {
		VectorClear( col );
		col[3] = cgs.fadeAlphaCurrent;
		CG_FillRectFullscreen( col );
	}
}

/*
==============
CG_DrawFlashZoomTransition
    hide the snap transition from regular view to/from zoomed

  FIXME: TODO: use cg_fade?
==============
*/
static void CG_DrawFlashZoomTransition( void ) {
	vec4_t color;
	float frac;
	int fadeTime;

	if ( !cg.snap ) {
		return;
	}

	if ( cg.snap->ps.eFlags & EF_MG42_ACTIVE ) {   // don't draw when on mg_42
		// keep the timer fresh so when you remove yourself from the mg42, it'll fade
		cg.zoomTime = cg.time;
		return;
	}

	fadeTime = 400;
	frac = cg.time - cg.zoomTime;

	if ( frac < fadeTime ) {
		frac = frac / (float)fadeTime;

		if ( cg.weaponSelect == WP_SNOOPERSCOPE ) {
			Vector4Set( color, 0.7f, 0.6f, 0.7f, 1.0f - frac );
		} else {
			Vector4Set( color, 0, 0, 0, 1.0f - frac );
		}

		CG_FillRectFullscreen( color );
	}
}

/*
=================
CG_DrawFlashDamage
=================
*/
static void CG_DrawFlashDamage( void ) {
	vec4_t col;

	if ( !cg.snap ) {
		return;
	}

	if ( cg.v_dmg_time > cg.time ) {
		float redFlash = fabs( cg.v_dmg_pitch * ( ( cg.v_dmg_time - cg.time ) / DAMAGE_TIME ) );

		// blend the entire screen red
		if ( redFlash > 5 ) {
			redFlash = 5;
		}

		VectorSet( col, 0.2, 0, 0 );
		col[3] =  0.7 * ( redFlash / 5.0 ) * ( ( cg_bloodFlash.value > 1.0 ) ? 1.0 :
											   ( cg_bloodFlash.value < 0.0 ) ? 0.0 :
											   cg_bloodFlash.value );

		CG_FillRectFullscreen( col );
	}
}


/*
=================
CG_DrawFlashFire
=================
*/
static void CG_DrawFlashFire( void ) {
	vec4_t col = {1,1,1,1};
	float alpha;

	if ( !cg.snap ) {
		return;
	}

	if ( cg.renderingThirdPerson ) {
		return;
	}

	if ( !cg.snap->ps.onFireStart ) {
		cg.v_noFireTime = cg.time;
		return;
	}

	alpha = (float)( ( FIRE_FLASH_TIME - 1000 ) - ( cg.time - cg.snap->ps.onFireStart ) ) / ( FIRE_FLASH_TIME - 1000 );
	if ( alpha > 0 ) {
		float max, f;
		if ( alpha >= 1.0 ) {
			alpha = 1.0;
		}

		// fade in?
		f = (float)( cg.time - cg.v_noFireTime ) / FIRE_FLASH_FADEIN_TIME;
		if ( f >= 0.0 && f < 1.0 ) {
			alpha = f;
		}

		max = 0.5 + 0.5 * sin( (float)( ( cg.time / 10 ) % 1000 ) / 1000.0 );
		if ( alpha > max ) {
			alpha = max;
		}
		col[0] = alpha;
		col[1] = alpha;
		col[2] = alpha;
		col[3] = alpha;
		trap_R_SetColor( col );
		CG_DrawPicFullscreen( cgs.media.viewFlashFire[( cg.time / 50 ) % 16] );
		trap_R_SetColor( NULL );

		trap_S_AddLoopingSound( cg.snap->ps.clientNum, cg.snap->ps.origin, vec3_origin, cgs.media.flameSound, (int)( 255.0 * alpha ) );
		trap_S_AddLoopingSound( cg.snap->ps.clientNum, cg.snap->ps.origin, vec3_origin, cgs.media.flameCrackSound, (int)( 255.0 * alpha ) );
	} else {
		cg.v_noFireTime = cg.time;
	}
}

/*
==============
CG_DrawFlashBlendBehindHUD
    screen flash stuff drawn first (on top of world, behind HUD)
==============
*/
static void CG_DrawFlashBlendBehindHUD( void ) {
	CG_DrawFlashZoomTransition();
}


/*
=================
CG_DrawFlashBlend
    screen flash stuff drawn last (on top of everything)
=================
*/
static void CG_DrawFlashBlend( void ) {
	CG_DrawFlashFire();
	CG_DrawFlashDamage();
	CG_DrawFlashFade();
}

// NERVE - SMF
/*
=================
CG_DrawObjectiveInfo
=================
*/
#define OID_LEFT    10
#define OID_TOP     360

void CG_ObjectivePrint( const char *str, int charWidth ) {
	char    *s;
	int i, len;                         // NERVE - SMF
	qboolean neednewline = qfalse;      // NERVE - SMF

	s = CG_TranslateString( str );

	Q_strncpyz( cg.oidPrint, s, sizeof( cg.oidPrint ) );

	// NERVE - SMF - turn spaces into newlines, if we've run over the linewidth
	len = strlen( cg.oidPrint );
	for ( i = 0; i < len; i++ ) {

		// NOTE: subtract a few chars here so long words still get displayed properly
		if ( i % ( CP_LINEWIDTH - 20 ) == 0 && i > 0 ) {
			neednewline = qtrue;
		}
		if ( cg.oidPrint[i] == ' ' && neednewline ) {
			cg.oidPrint[i] = '\n';
			neednewline = qfalse;
		}
	}
	// -NERVE - SMF

	cg.oidPrintTime = cg.time;
	cg.oidPrintY = OID_TOP;
	cg.oidPrintCharWidth = charWidth;

	// count the number of lines for oiding
	cg.oidPrintLines = 1;
	s = cg.oidPrint;
	while ( *s ) {
		if ( *s == '\n' ) {
			cg.oidPrintLines++;
		}
		s++;
	}
}

static void CG_DrawObjectiveInfo( void ) {
	char    *start;
	int l;
	int x, y, w;
	int x1, y1, x2, y2;
	float   *color;
	vec4_t backColor;
	backColor[0] = 0.2f;
	backColor[1] = 0.2f;
	backColor[2] = 0.2f;
	backColor[2] = cg_hudAlpha.value;

	if ( !cg.oidPrintTime ) {
		return;
	}

	color = CG_FadeColor( cg.oidPrintTime, 250 );
	if ( !color ) {
		cg.oidPrintTime = 0;
		return;
	}

	trap_R_SetColor( color );

	start = cg.oidPrint;

// JPW NERVE
	y = 415 - cg.oidPrintLines * BIGCHAR_HEIGHT / 2;

	x1 = 319;
	y1 = y - 2;
	x2 = 321;
// jpw

	// first just find the bounding rect
	while ( 1 ) {
		char linebuffer[1024];

		for ( l = 0; l < CP_LINEWIDTH; l++ ) {
			if ( !start[l] || start[l] == '\n' ) {
				break;
			}
			linebuffer[l] = start[l];
		}
		linebuffer[l] = 0;

		w = CG_S4ndFont_StrWidth( linebuffer, cg.oidPrintCharWidth, (int)( cg.oidPrintCharWidth * 1.5 ) ) + 10;
// JPW NERVE
		if ( 320 - w / 2 < x1 ) {
			x1 = 320 - w / 2;
			x2 = 320 + w / 2;
		}

		x = 320 - w / 2;
// jpw
		y += cg.oidPrintCharWidth * 1.5;

		while ( *start && ( *start != '\n' ) ) {
			start++;
		}
		if ( !*start ) {
			break;
		}
		start++;
	}

	x2 = x2 + 4;
	y2 = y - cg.oidPrintCharWidth * 1.5 + 4;

	VectorCopy( color, backColor );
	backColor[3] = 0.5 * color[3];
	trap_R_SetColor( backColor );

	CG_DrawPic( x1, y1, x2 - x1, y2 - y1, cgs.media.teamStatusBar );

	VectorSet( backColor, 0, 0, 0 );
	CG_DrawRect( x1, y1, x2 - x1, y2 - y1, 1, backColor );

	trap_R_SetColor( color );

	// do the actual drawing
	start = cg.oidPrint;
	y = 415 - cg.oidPrintLines * BIGCHAR_HEIGHT / 2; // JPW NERVE

	while ( 1 ) {
		char linebuffer[1024];

		for ( l = 0; l < CP_LINEWIDTH; l++ ) {
			if ( !start[l] || start[l] == '\n' ) {
				break;
			}
			linebuffer[l] = start[l];
		}
		linebuffer[l] = 0;

		w = CG_S4ndFont_StrWidth( linebuffer, cg.oidPrintCharWidth, (int)( cg.oidPrintCharWidth * 1.5 ) );
		if ( x1 + w > x2 ) {
			x2 = x1 + w;
		}

		x = 320 - w / 2; // JPW NERVE

		CG_DrawStringExt( x, y, linebuffer, color, qfalse, qtrue,
						  cg.oidPrintCharWidth, (int)( cg.oidPrintCharWidth * 1.5 ), 0 );

		y += cg.oidPrintCharWidth * 1.5;

		while ( *start && ( *start != '\n' ) ) {
			start++;
		}
		if ( !*start ) {
			break;
		}
		start++;
	}

	trap_R_SetColor( NULL );
}

void CG_DrawDeathmatchScore() {
	char    *s;
	float x = 5, y = 66, w = TINYCHAR_WIDTH, h = TINYCHAR_HEIGHT;
	vec4_t hcolor;
	vec4_t vecRed      =   {1, 0, 0, 0.75};
	vec4_t vecBlue     =   {0, 0, 1, 0.75};
	vec4_t vecYellow   =   {1, 1, 0, 0.75};

	// background color
	if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_RED ) {
		VectorFourCopy( axisRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	} else {
		VectorFourCopy( alliesRectFill, hcolor );
		hcolor[3] *= cg_hudAlpha.value;
	}

	// fraglimit
	s = va( "fraglimit: %d", cg_fraglimit.integer );
	w *= CG_DrawStrlen( s );
	CG_FillRect( x,y,w,h,hcolor );
	CG_DrawRect( x - 1, y, w + 2, h, 1, hcolor );
	CG_DrawTinyStringColor( x,y,s,vecYellow );

	// axis score
	y += h;
	w *= 0.5;
	s = "axis";
	CG_FillRect( x,y,w,h,hcolor );
	CG_DrawRect( x - 1, y, w + 2, h, 1, hcolor );
	CG_DrawTinyStringColor( x + ( ( w - ( CG_S4ndFont_StrWidth( s, TINYCHAR_WIDTH, TINYCHAR_HEIGHT ) ) ) * 0.5 ),y,s,vecRed );
	s = va( "%d", cgs.scores1 );
	CG_FillRect( x,y + h,w,SMALLCHAR_HEIGHT,hcolor );
	CG_DrawRect( x - 1, y + h, w + 2, SMALLCHAR_HEIGHT, 1, hcolor );
	CG_DrawSmallStringColor( x + ( ( w - ( CG_S4ndFont_StrWidth( s, SMALLCHAR_WIDTH, SMALLCHAR_HEIGHT ) ) ) * 0.5 ),y + h,s,vecRed );

	// allied score
	x += w;
	s = "allies";
	CG_FillRect( x,y,w,h,hcolor );
	CG_DrawRect( x - 1, y, w + 2, h, 1, hcolor );
	CG_DrawTinyStringColor( x + ( ( w - ( CG_S4ndFont_StrWidth( s, TINYCHAR_WIDTH, TINYCHAR_HEIGHT ) ) ) * 0.5 ),y,s,vecBlue );
	s = va( "%d", cgs.scores2 );
	CG_FillRect( x,y + h,w,SMALLCHAR_HEIGHT,hcolor );
	CG_DrawRect( x - 1, y + h, w + 2, SMALLCHAR_HEIGHT, 1, hcolor );
	CG_DrawSmallStringColor( x + ( ( w - ( CG_S4ndFont_StrWidth( s, SMALLCHAR_WIDTH, SMALLCHAR_HEIGHT ) ) ) * 0.5 ),y + h,s,vecBlue );
}

void CG_DrawObjectiveIcons() {
	if ( cg_deathmatch.integer ) {
		CG_DrawDeathmatchScore();
		return;
	} else
	{
		float x, y, w, h, fade; // JPW NERVE
		float startColor[4];
		const char *s, *buf;
		char teamstr[32];
		vec4_t hcolor = { 0.2f, 0.2f, 0.2f, 1.f };
		int msec, mins, seconds, tens; // JPW NERVE
		int limbo, lseconds = 0, ltens = 0;

		if ( cgs.clientinfo[cg.snap->ps.clientNum].team == TEAM_RED ) {
			limbo = cg_redlimbotime.integer - ( ( cgs.aReinfOffset[TEAM_RED] + cg.time - cgs.levelStartTime ) % cg_redlimbotime.integer ) + 1000;
		} else if ( cgs.clientinfo[cg.snap->ps.clientNum].team == TEAM_BLUE ) {
			limbo = cg_bluelimbotime.integer - ( ( cgs.aReinfOffset[TEAM_BLUE] + cg.time - cgs.levelStartTime ) % cg_bluelimbotime.integer ) + 1000;
		} else { // no team (spectator mode)
			limbo = 0;
		}

		if ( limbo ) {
			int lmins = 0;
			lseconds = limbo / 1000;
			lmins = lseconds / 60;
			lseconds -= lmins * 60;
			ltens = lseconds / 10;
			lseconds -= ltens * 10;
		}

		// JPW NERVE added round timer
		y = 48;
		x = 5;
		msec = ( cgs.timelimit * 60.f * 1000.f ) - ( cg.time - cgs.levelStartTime );

		seconds = msec / 1000;
		mins = seconds / 60;
		seconds -= mins * 60;
		tens = seconds / 10;
		seconds -= tens * 10;
		if ( msec < 0 ) {
			fade = /*fabs(sin(cg.time * 0.002)) **/ cg_hudAlpha.value;
			s = va( "respawn ^1:%i%i", ltens, lseconds );
		} else {
			s = va( "%i:%i%i ^1:%i%i", mins, tens, seconds, ltens, lseconds ); // float cast to line up with reinforce time
			fade = cg_hudAlpha.value;
		}

		//quad: spawntimer
		seconds = msec / 1000;
		if ( cg_spawnTimer_set.integer != -1 && cg_spawnTimer_period.integer > 0 ) {
			s = va( "%s ^5:%d", s, cg_spawnTimer_period.integer + ( seconds - cg_spawnTimer_set.integer ) % cg_spawnTimer_period.integer );
		}

		CG_DrawSmallString( x,y,s,fade );

		// jpw

		x = 5;
		y = 68;
		w = 24;
		h = 14;

		// draw the stopwatch
		if ( cgs.gametype == GT_WOLF_STOPWATCH && cg_drawStopwatchSprite.integer && !cg_deathmatch.integer ) {
			if ( cgs.currentRound == 0 ) {
				CG_DrawPic( 3, y, 30, 30, trap_R_RegisterShader( "sprites/stopwatch1.tga" ) );
			} else {
				CG_DrawPic( 3, y, 30, 30, trap_R_RegisterShader( "sprites/stopwatch2.tga" ) );
			}
			y += 34;
		}

		// determine character's team
		if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_RED ) {
			strcpy( teamstr, "axis_desc" );
		} else {
			strcpy( teamstr, "allied_desc" );
		}

		s = CG_ConfigString( CS_MULTI_INFO );
		buf = Info_ValueForKey( s, "numobjectives" );

		if ( buf && atoi( buf ) ) {
			int i, xx, status;
			int num = atoi( buf );

			VectorSet( hcolor, 0.3f, 0.3f, 0.3f );
			hcolor[3] = 0.7f * cg_hudAlpha.value; // JPW NERVE
			CG_DrawRect( x - 1, y - 1, w + 2, ( h + 4 ) * num - 4 + 2, 1, hcolor );

			VectorSet( hcolor, 1.0f, 1.0f, 1.0f );
			hcolor[3] = 0.2f * cg_hudAlpha.value; // JPW NERVE
			trap_R_SetColor( hcolor );
			CG_DrawPic( x, y, w, ( h + 4 ) * num - 4, cgs.media.teamStatusBar );
			trap_R_SetColor( NULL );

			for ( i = 0; i < num; i++ ) {
				s = CG_ConfigString( CS_MULTI_OBJECTIVE1 + i );
				buf = Info_ValueForKey( s, teamstr );

				xx = x;

				hcolor[0] = 0.25f;
				hcolor[1] = 0.38f;
				hcolor[2] = 0.38f;
				hcolor[3] = 0.5f * cg_hudAlpha.value; // JPW NERVE
				trap_R_SetColor( hcolor );
				CG_DrawPic( xx, y, w, h, cgs.media.teamStatusBar );
				trap_R_SetColor( NULL );

				// draw text
				VectorSet( hcolor, 1.f, 1.f, 1.f );
				hcolor[3] = cg_hudAlpha.value; // JPW NERVE

				// draw status flags
				s = CG_ConfigString( CS_MULTI_OBJ1_STATUS + i );
				status = atoi( Info_ValueForKey( s, "status" ) );

				VectorSet( hcolor, 1, 1, 1 );
				hcolor[3] = 0.7f * cg_hudAlpha.value; // JPW NERVE
				trap_R_SetColor( hcolor );

				if ( status == 0 ) {
					CG_DrawPic( xx, y, w, h, trap_R_RegisterShaderNoMip( "ui_mp/assets/ger_flag.tga" ) );
				} else if ( status == 1 ) {
					CG_DrawPic( xx, y, w, h, trap_R_RegisterShaderNoMip( "ui_mp/assets/usa_flag.tga" ) );
				}

				VectorSet( hcolor, 0.2f, 0.2f, 0.2f );
				hcolor[3] = cg_hudAlpha.value; // JPW NERVE
				trap_R_SetColor( hcolor );

				y += h + 4;
			}
		}

		// JPW NERVE compute & draw hold bar
		if ( cgs.gametype == GT_WOLF_CPH ) {
			float captureHoldFract = 0.5;
			int barheight = y - 72; // (68+4)

			if ( cg.snap->ps.stats[STAT_CAPTUREHOLD_RED] || cg.snap->ps.stats[STAT_CAPTUREHOLD_BLUE] ) {
				captureHoldFract = (float)cg.snap->ps.stats[STAT_CAPTUREHOLD_RED] /
								   (float)( cg.snap->ps.stats[STAT_CAPTUREHOLD_RED] + cg.snap->ps.stats[STAT_CAPTUREHOLD_BLUE] );
			}

			startColor[0] = 1;
			startColor[1] = 1;
			startColor[2] = 1;
			startColor[3] = 1;

			if ( captureHoldFract > 0.5 ) {
				startColor[3] = cg_hudAlpha.value;
			} else {
				startColor[3] = cg_hudAlpha.value * ( ( captureHoldFract ) + 0.15 );
			}

			trap_R_SetColor( startColor );
			CG_DrawPic( 32,68,5,barheight * captureHoldFract,cgs.media.redColorBar );

			if ( captureHoldFract < 0.5 ) {
				startColor[3] = cg_hudAlpha.value;
			} else {
				startColor[3] = cg_hudAlpha.value * ( 0.15 + ( 1.0f - captureHoldFract ) );
			}

			trap_R_SetColor( startColor );
			CG_DrawPic( 32,68 + barheight * captureHoldFract,5,barheight - barheight * captureHoldFract,cgs.media.blueColorBar );
		}
		// jpw

		// draw treasure icon if we have the flag
		y += 4;

		VectorSet( hcolor, 1, 1, 1 );
		hcolor[3] = cg_hudAlpha.value;
		trap_R_SetColor( hcolor );
		if ( cgs.clientinfo[cg.snap->ps.clientNum].powerups & ( 1 << PW_REDFLAG ) ||
			 cgs.clientinfo[cg.snap->ps.clientNum].powerups & ( 1 << PW_BLUEFLAG ) ) {
			CG_DrawPic( -7, y, 48, 48, cgs.media.objectiveIcon );
			y += 50;
		}
	}
}
// -NERVE - SMF

//==================================================================================


void CG_DrawTimedMenus() {
	if ( cg.voiceTime ) {
		int t = cg.time - cg.voiceTime;
		if ( t > 2500 ) {
			Menus_CloseByName( "voiceMenu" );
			trap_Cvar_Set( "cl_conXOffset", "0" );
			cg.voiceTime = 0;
		}
	}
}

/*
=================
CG_Fade
=================
*/
void CG_Fade( int r, int g, int b, int a, float time ) {
	if ( time <= 0 ) {  // do instantly
		cg.fadeRate = 1;
		cg.fadeTime = cg.time - 1;  // set cg.fadeTime behind cg.time so it will start out 'done'
	} else {
		cg.fadeRate = 1.0f / time;
		cg.fadeTime = cg.time + time;
	}

	cg.fadeColor2[ 0 ] = ( float )r / 255.0f;
	cg.fadeColor2[ 1 ] = ( float )g / 255.0f;
	cg.fadeColor2[ 2 ] = ( float )b / 255.0f;
	cg.fadeColor2[ 3 ] = ( float )a / 255.0f;
}

/*
=================
CG_ScreenFade
=================
*/
static void CG_ScreenFade( void ) {
	int msec;
	vec4_t color;

	if ( !cg.fadeRate ) {
		return;
	}

	msec = cg.fadeTime - cg.time;
	if ( msec <= 0 ) {
		cg.fadeColor1[ 0 ] = cg.fadeColor2[ 0 ];
		cg.fadeColor1[ 1 ] = cg.fadeColor2[ 1 ];
		cg.fadeColor1[ 2 ] = cg.fadeColor2[ 2 ];
		cg.fadeColor1[ 3 ] = cg.fadeColor2[ 3 ];

		if ( !cg.fadeColor1[ 3 ] ) {
			cg.fadeRate = 0;
			return;
		}

		CG_FillRectFullscreen( cg.fadeColor1 );

	} else {
		int i;
		float t = ( float )msec * cg.fadeRate;
		float invt = 1.0f - t;

		for ( i = 0; i < 4; i++ ) {
			color[ i ] = cg.fadeColor1[ i ] * t + cg.fadeColor2[ i ] * invt;
		}

		if ( color[ 3 ] ) {
			CG_FillRectFullscreen( color );
		}
	}
}

// JPW NERVE
void CG_Draw2D2( void ) {
	vec4_t hcolor;

	VectorSet( hcolor, 1.f,1.f,1.f );
	hcolor[3] = cg_hudAlpha.value;
	trap_R_SetColor( hcolor );

	CG_DrawPic( 0,480, 640, -70, cgs.media.hud1Shader );

	if ( !( cg.snap->ps.eFlags & EF_MG42_ACTIVE ) ) {
		qhandle_t weapon;

		switch ( cg.snap->ps.weapon ) {
		case WP_COLT:
		case WP_LUGER:
			weapon = cgs.media.hud2Shader;
			break;
		case WP_KNIFE:
			weapon = cgs.media.hud5Shader;
			break;
		case WP_VENOM:
			weapon = cgs.media.hud4Shader;
			break;
		default:
			weapon = cgs.media.hud3Shader;
		}
		CG_DrawPic( 220,410, 200,-200,weapon );
	}
}
// jpw

/*
=================
CG_DrawCompassIcon

NERVE - SMF
=================
*/
void CG_DrawCompassIcon( int x, int y, int w, int h, vec3_t origin, vec3_t dest, qhandle_t shader ) {
	float angle, pi2 = M_PI * 2;
	vec3_t v1, angles;
	float len;

	VectorCopy( dest, v1 );
	VectorSubtract( origin, v1, v1 );
	len = VectorLength( v1 );
	VectorNormalize( v1 );
	vectoangles( v1, angles );

	if ( v1[0] == 0 && v1[1] == 0 && v1[2] == 0 ) {
		return;
	}

	angles[YAW] = AngleSubtract( cg.snap->ps.viewangles[YAW], angles[YAW] );

	angle = ( ( angles[YAW] + 180.f ) / 360.f - ( 0.50 / 2.f ) ) * pi2;

	w /= 2;
	h /= 2;

	x += w;
	y += h;

	w = sqrt( ( w * w ) + ( h * h ) ) / 3.f * 2.f * 0.9f;

	x = x + ( cos( angle ) * w );
	y = y + ( sin( angle ) * w );

	len = 1 - min( 1.f, len / 2000.f );

	CG_DrawPic( x - ( 14 * len + 4 ) / 2, y - ( 14 * len + 4 ) / 2, 14 * len + 4, 14 * len + 4, shader );
}

/*
=================
CG_DrawCompass

NERVE - SMF
=================
*/
static void CG_DrawCompass( void ) {
	float basex = 290, basey = 420;
	float basew = 60, baseh = 60;
	snapshot_t  *snap;
	vec4_t hcolor;
	float angle;
	int i;

	if ( cgs.gametype < GT_WOLF ) {
		return;
	}

	if ( cg.snap->ps.pm_flags & PMF_LIMBO || cg.snap->ps.persistant[PERS_TEAM] == TEAM_SPECTATOR ) {
		return;
	}

	angle = ( cg.snap->ps.viewangles[YAW] + 180.f ) / 360.f - ( 0.25 / 2.f );

	VectorSet( hcolor, 1.f,1.f,1.f );
	hcolor[3] = cg_hudAlpha.value;
	trap_R_SetColor( hcolor );

	CG_DrawRotatedPic( basex, basey, basew, baseh, trap_R_RegisterShader( "gfx/2d/compass2.tga" ), angle );
	CG_DrawPic( basex, basey, basew, baseh, trap_R_RegisterShader( "gfx/2d/compass.tga" ) );

	// draw voice chats
	for ( i = 0; i < MAX_CLIENTS; i++ ) {
		centity_t *cent = &cg_entities[i];

		if ( cg.snap->ps.clientNum == i || !cgs.clientinfo[i].infoValid || cg.snap->ps.persistant[PERS_TEAM] != cgs.clientinfo[i].team ) {
			continue;
		}

		// also draw revive icons if cent is dead and player is a medic
		if ( cent->voiceChatSpriteTime < cg.time ) {
			continue;
		}

		if ( cgs.clientinfo[i].health <= 0 ) {
			// reset
			cent->voiceChatSpriteTime = cg.time;
			continue;
		}

		CG_DrawCompassIcon( basex, basey, basew, baseh, cg.snap->ps.origin, cent->lerpOrigin, cent->voiceChatSprite );
	}

	// draw explosives if an engineer
	if ( cg.snap->ps.stats[ STAT_PLAYER_CLASS ] == PC_ENGINEER ) {
		if ( cg.nextSnap && !cg.nextFrameTeleport && !cg.thisFrameTeleport ) {
			snap = cg.nextSnap;
		} else {
			snap = cg.snap;
		}

		for ( i = 0; i < snap->numEntities; i++ ) {
			centity_t *cent = &cg_entities[ snap->entities[ i ].number ];

			if ( cent->currentState.eType != ET_EXPLOSIVE_INDICATOR ) {
				continue;
			}

			if ( cent->currentState.teamNum == 1 && cg.snap->ps.persistant[PERS_TEAM] == TEAM_RED ) {
				continue;
			} else if ( cent->currentState.teamNum == 2 && cg.snap->ps.persistant[PERS_TEAM] == TEAM_BLUE ) {
				continue;
			}

			CG_DrawCompassIcon( basex, basey, basew, baseh, cg.snap->ps.origin, cent->lerpOrigin, trap_R_RegisterShader( "sprites/destroy.tga" ) );
		}
	}

	// draw revive medic icons
	if ( cg.snap->ps.stats[ STAT_PLAYER_CLASS ] == PC_MEDIC ) {
		if ( cg.nextSnap && !cg.nextFrameTeleport && !cg.thisFrameTeleport ) {
			snap = cg.nextSnap;
		} else {
			snap = cg.snap;
		}

		for ( i = 0; i < snap->numEntities; i++ ) {
			entityState_t *ent = &snap->entities[i];

			if ( ent->eType != ET_PLAYER ) {
				continue;
			}

			if ( ( ent->eFlags & EF_DEAD ) && ent->number == ent->clientNum ) {
				if ( !cgs.clientinfo[ent->clientNum].infoValid || cg.snap->ps.persistant[PERS_TEAM] != cgs.clientinfo[ent->clientNum].team ) {
					continue;
				}

				CG_DrawCompassIcon( basex, basey, basew, baseh, cg.snap->ps.origin, ent->pos.trBase, cgs.media.medicReviveShader );
			}
		}
	}
}
// -NERVE - SMF

static void CG_DrawReplayBanner( void ) {
	vec4_t color = { 1.f, 1.f, 1.f, 1.f };
	const char *name = "Replay";

	if ( cg.replayClientNum >= 0 && cg.replayClientNum < MAX_CLIENTS &&
		 cgs.clientinfo[cg.replayClientNum].infoValid ) {
		name = cgs.clientinfo[cg.replayClientNum].name;
	}

	/* While the clip plays: the player's name large at the bottom left, with a small label above it
	 * ("PLAY OF THE GAME", or "HIGHLIGHT" when the server says this clip is one).  Out of the way of
	 * the action, and no countdown. */
	{
		vec4_t gold = { 0.86f, 0.70f, 0.32f, 1.f };
		const char *label = CG_ReplayKindLabel();
		int len = CG_DrawStrlen( name );
		int charW = 24, charH = 32;

		if ( len > 0 && len * charW > 400 ) {                 /* long names shrink to fit */
			charW = 400 / len;
			charH = charW * 4 / 3;
		}
		CG_DrawStringExt( CG_ReplayHudLeft(), 480 - 24 - charH, name, color, qfalse, qtrue, charW, charH, 0 );
		CG_DrawStringExt( CG_ReplayHudLeft() + 2, 480 - 24 - charH - SMALLCHAR_HEIGHT - 2, label, gold, qtrue, qtrue,
						  SMALLCHAR_WIDTH, SMALLCHAR_HEIGHT, 0 );
	}

	CG_DrawReplayStatus();
}

/*
=================
CG_Draw2D
=================
*/
void CG_DrawOnScreenText(void);
static void CG_Draw2D( void ) {
	// if we are taking a levelshot for the menu, don't draw anything
	if ( cg.levelShot ) {
		return;
	}

	if ( cg_draw2D.integer == 0 ) {
		return;
	}

	CG_ScreenFade();

	if ( cg.cameraMode ) { //----(SA)	no 2d when in camera view
		return;
	}

	if ( cg.snap->ps.pm_type == PM_INTERMISSION ) {
		CG_DrawIntermission();
		return;
	}

	CG_DrawFlashBlendBehindHUD();

	if (cg_omnibotdrawing.integer) {
	    CG_DrawOnScreenText();
	}

	if ( cg.replayPhase == REPLAY_PHASE_PLAYBACK && cg.inReplay ) {
		CG_ReplayGrenadeClicks();
		CG_DrawCrosshair();         // includes scope/sniper reticle via CG_DrawWeapReticle
		// the name banner and the objective icon go on top of the scope / binocular overlay, not under it
		CG_DrawReplayBanner();
		CG_DrawReplayObjective();
		CG_DrawCenterString();
		if ( cg_drawNotifyText.integer ) {
			CG_DrawNotify();
		}
		return;
	}

#ifndef PRE_RELEASE_DEMO
	if ( cg_uselessNostalgia.integer ) {
		CG_DrawCrosshair();
		CG_Draw2D2();
		return;
	}
#endif

	if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_SPECTATOR ) {
		CG_DrawSpectator();
		CG_DrawCrosshair();
		CG_DrawCrosshairNames();

		// NERVE - SMF - we need to do this for spectators as well
		if ( cgs.gametype >= GT_TEAM ) {
			CG_DrawTeamInfo();
		}
	} else
	{
		// don't draw any status if dead
		if ( cg.snap->ps.stats[STAT_HEALTH] > 0 || ( cg.snap->ps.pm_flags & PMF_FOLLOW ) ) {
			CG_DrawCrosshair();
			CG_DrawDynamiteStatus();
			CG_DrawCrosshairNames();
			CG_DrawPickupItem();
		}

		if ( cgs.gametype >= GT_TEAM ) {
			CG_DrawTeamInfo();
		}

		if ( cg_drawStatus.integer ) {
			Menu_PaintAll();
			CG_DrawTimedMenus();
		}
	}

	CG_DrawVote();

	if ( !cg_paused.integer ) {
		CG_DrawUpperRight();
	}

	if ( cg.predictedPlayerState.pm_type == PM_DRONE ) {
		CG_DrawDroneStickDebug();
	}

	CG_DroneCalRunStep();

	// don't draw center string if scoreboard is up
	if ( !CG_DrawScoreboard() ) {
		CG_DrawCenterString();
		CG_DrawFollow();
		CG_DrawWarmup();

		if ( cg_drawNotifyText.integer ) {
			CG_DrawNotify();
		}

		// NERVE - SMF
		if ( cg_drawCompass.integer ) {
			CG_DrawCompass();
		}

		CG_DrawObjectiveInfo();
		CG_DrawObjectiveIcons();
		CG_DrawSpectatorMessage();
		CG_DrawLimboMessage();
		// -NERVE - SMF
	}

	// Ridah, draw flash blends now
	CG_DrawFlashBlend();
}

// NERVE - SMF
void CG_StartShakeCamera( float p ) {
	cg.cameraShakeScale = p;

	cg.cameraShakeLength = 1000 * ( p * p );
	cg.cameraShakeTime = cg.time + cg.cameraShakeLength;
	cg.cameraShakePhase = crandom() * M_PI; // start chain in random dir
}

void CG_ShakeCamera() {
	float x, val;

	if ( cg.time > cg.cameraShakeTime ) {
		cg.cameraShakeScale = 0; // JPW NERVE all pending explosions resolved, so reset shakescale
		return;
	}

	// JPW NERVE starts at 1, approaches 0 over time
	x = ( cg.cameraShakeTime - cg.time ) / cg.cameraShakeLength;

	// up/down
	val = sin( M_PI * 8 * x + cg.cameraShakePhase ) * x * 18.0f * cg.cameraShakeScale;
	cg.refdefViewAngles[0] += val;

	// left/right
	val = sin( M_PI * 15 * x + cg.cameraShakePhase ) * x * 16.0f * cg.cameraShakeScale;
	cg.refdefViewAngles[1] += val;

	AnglesToAxis( cg.refdefViewAngles, cg.refdef.viewaxis );
}
// -NERVE - SMF

/*
=====================
CG_DrawActive

Perform all drawing needed to completely fill the screen
=====================
*/
void CG_DrawActive( stereoFrame_t stereoView ) {
	float separation;
	vec3_t baseOrg;

	// optionally draw the info screen instead
	if ( !cg.snap ) {
		CG_DrawInformation();
		return;
	}

	// optionally draw the tournement scoreboard instead
	if ( cg.snap->ps.persistant[PERS_TEAM] == TEAM_SPECTATOR &&
		 ( cg.snap->ps.pm_flags & PMF_SCOREBOARD ) ) {
		CG_DrawTourneyScoreboard();
		return;
	}

	switch ( stereoView ) {
	case STEREO_CENTER:
		separation = 0;
		break;
	case STEREO_LEFT:
		separation = -cg_stereoSeparation.value / 2;
		break;
	case STEREO_RIGHT:
		separation = cg_stereoSeparation.value / 2;
		break;
	default:
		separation = 0;
		CG_Error( "CG_DrawActive: Undefined stereoView" );
	}


	// clear around the rendered view if sized down
	CG_TileClear();

	// offset vieworg appropriately if we're doing stereo separation
	VectorCopy( cg.refdef.vieworg, baseOrg );
	if ( separation != 0 ) {
		VectorMA( cg.refdef.vieworg, -separation, cg.refdef.viewaxis[1], cg.refdef.vieworg );
	}

	cg.refdef.glfog.registered = 0; // make sure it doesn't use fog from another scene

	// NERVE - SMF - activate limbo menu and draw small 3d window
	CG_ActivateLimboMenu();

	if ( cg.limboMenu ) {
		float x, y, w, h;
		x = LIMBO_3D_X;
		y = LIMBO_3D_Y;
		w = LIMBO_3D_W;
		h = LIMBO_3D_H;

		cg.refdef.width = 0;
		CG_AdjustFrom640( &x, &y, &w, &h );

		cg.refdef.x = x;
		cg.refdef.y = y;
		cg.refdef.width = w;
		cg.refdef.height = h;
	}
	// -NERVE - SMF

	CG_ShakeCamera();       // NERVE - SMF

	// The engine's aim-assist debug overlay projects world points to the screen.
	// The snapshot's view angles lack everything cgame adds on top (weapon and
	// damage kick, roll, zoom sway, explosion camera shake), so when hit the boxes
	// slid off the players. Give it the exact view being rendered (only while that
	// debug is on).
	{
		char dbg[8];

		trap_Cvar_VariableStringBuffer( "cl_controllerAimAssistDebug", dbg, sizeof( dbg ) );
		if ( dbg[0] && dbg[0] != '0' ) {
			trap_Cvar_Set( "cg_debugView", va( "%f %f %f %f %f %f", cg.refdef.vieworg[0], cg.refdef.vieworg[1], cg.refdef.vieworg[2],
				cg.refdefViewAngles[0], cg.refdefViewAngles[1], cg.refdefViewAngles[2] ) );
		}
	}

	CG_VRRenderScope();     // VR: the view down the scope, drawn into the lens before the real one
	trap_R_RenderScene( &cg.refdef );

	// restore original viewpoint if running stereo
	if ( separation != 0 ) {
		VectorCopy( baseOrg, cg.refdef.vieworg );
	}

	// draw status bar and other floating elements
	CG_Draw2D();
	CG_DrawWStats();        // after everything else, also during the intermission scoreboard and replays
}

#define MAX_WORLDTEXT 64
#define MAX_TEXTLENGTH 256 // fix for 3d waypoint text
#define MAX_RENDERDIST 2500

typedef struct onsText_s 
{
	struct onsText_s *next;
	int			endtime;
	int			duration;
	int			color;
	char		text[MAX_TEXTLENGTH];
	vec3_t		origin;
} onsText_t;

static onsText_t WorldText[MAX_WORLDTEXT];
static onsText_t * freeworldtext;			// List of world text
static onsText_t * activeworldtext;			// List of world text

void CG_InitWorldText( void ) {
	int i;

	memset( &WorldText, 0, sizeof(WorldText) );
	for( i = 0; i < MAX_WORLDTEXT - 1; i++ ) {
		WorldText[i].next = &WorldText[i+1];
	}

	freeworldtext = &WorldText[0];
	activeworldtext = NULL;
}
/*
================
CG_WorldToScreen
================
*/
qboolean CG_WorldToScreen(vec3_t point, float *x, float *y)
{
	vec3_t          trans;
	float           xc, yc;
	float           px, py;
	float           z;

	px = tan(cg.refdef.fov_x * M_PI / 360.0);
	py = tan(cg.refdef.fov_y * M_PI / 360.0);

	VectorSubtract(point, cg.refdef.vieworg, trans);

	xc = 640.0f / 2.0f;
	yc = 480.0f / 2.0f;

	z = DotProduct(trans, cg.refdef.viewaxis[0]);
	if(z <= 0.001f)
		return qfalse;

	if(x)
		*x = xc - DotProduct(trans, cg.refdef.viewaxis[1]) * xc / (z * px);

	if(y)
		*y = yc - DotProduct(trans, cg.refdef.viewaxis[2]) * yc / (z * py);

	return qtrue;
}

qboolean CG_AddOnScreenText( const char *text, vec3_t origin, int _color, float duration )
{
	onsText_t *worldtext = freeworldtext;
	if (!worldtext) return qfalse;

	freeworldtext = worldtext->next;
	worldtext->next=activeworldtext;
	activeworldtext=worldtext;

	/*With persistance, it doesn't make sense to cull it
	if(!CG_WorldToScreen(origin, &x, &y)) {
		activeworldtext=worldtext->next;
		worldtext->next=freeworldtext;
		freeworldtext=worldtext;
		return qfalse;
	}*/

	VectorCopy(origin, worldtext->origin);
	/*worldtext->x = x;
	worldtext->y = y;*/
	worldtext->endtime = 0;
	worldtext->duration = (int)((float)duration * 1000.f);
	worldtext->color = _color;
	Q_strncpyz(worldtext->text,text,MAX_TEXTLENGTH);
	return qtrue;
}

void CG_DrawOnScreenText(void) {
	onsText_t *worldtext;
	onsText_t * * whereworldtext;
	//trace_t	tr;
	const float fTxtScale = 0.17f;
	float x,y;
	union 
	{
		char		m_RGBA[4];
		int			m_RGBAi;
	} ColorUnion;
	ColorUnion.m_RGBAi = 0xFFFFFFFF;

	/* Render/Move the world text */
	worldtext = activeworldtext;
	whereworldtext=&activeworldtext;

	while( worldtext ) 
	{
		/* Check for expiration */
		if(worldtext->endtime < cg.time) 
		{
			if(!worldtext->endtime){
				worldtext->endtime = cg.time + worldtext->duration;
			}
			else{
				/* Clear up this world text */
				*whereworldtext=worldtext->next;
				worldtext->next=freeworldtext;
				freeworldtext=worldtext;
				worldtext=*whereworldtext;
				continue;
			}
		}

		if( CG_WorldToScreen(worldtext->origin, &x, &y) && (cg_omnibotdrawing.integer == 2 && !PointVisible(worldtext->origin) ? qfalse : qtrue) && DistanceSquared(cg.refdef.vieworg, worldtext->origin) < MAX_RENDERDIST * MAX_RENDERDIST )
		{
			//CG_Trace(&tr, cg.refdef.vieworg, NULL, NULL, worldtext->origin, -1, CONTENTS_SOLID);

			///* Check for in a solid */
			//if(tr.fraction < 1.0f) 
			//{
			//	/* Clear up this world text */
			//	*whereworldtext=worldtext->next;
			//	worldtext->next=freeworldtext;
			//	freeworldtext=worldtext;
			//	worldtext=*whereworldtext;
			//	continue;
			//}

			ColorUnion.m_RGBAi = worldtext->color;

			//FIXME - use correct function for each game, and handle new lines as well.
			//FIXME - need to make the text follow around instead of creating a new paint each time...

				{
					char temp[1024];
					char *line;
					char *newline;
					int heightOffset = 0;
					vec4_t v4Color;
					fontInfo_t *font = &cgDC.Assets.bigFont;

					v4Color[0] = (float)ColorUnion.m_RGBA[0] / 255.f;
					v4Color[1] = (float)ColorUnion.m_RGBA[1] / 255.f;
					v4Color[2] = (float)ColorUnion.m_RGBA[2] / 255.f;
					v4Color[3] = (float)ColorUnion.m_RGBA[3] / 255.f;

					Q_strncpyz( temp, worldtext->text, sizeof( temp ) );
					line = temp;

					while ( line && *line ) {
						int width;
						int height;

						newline = strchr( line, '\n' );
						if ( newline ) {
							*newline = '\0';
						}

						width = CG_Text_Width_Ext( line, fTxtScale, 0, font );
						height = CG_Text_Height_Ext( line, fTxtScale, 0, font );

						CG_Text_Paint_Ext(
							x - ( width * 0.5 ),
							y + heightOffset,
							fTxtScale,
							fTxtScale,
							v4Color,
							line,
							0, 0,
							ITEM_TEXTSTYLE_NORMAL,
							font );

						heightOffset += height * 1.5;
						line = newline ? newline + 1 : 0;
					}
				}
		}		

		/*CG_Text_Paint(worldtext->x, worldtext->y, fTxtScale, colorWhite, worldtext->text, 
			0, 0, ITEM_TEXTSTYLE_NORMAL);*/
		trap_R_SetColor(NULL);

		whereworldtext=&worldtext->next;
		worldtext = worldtext->next;
	}
}


