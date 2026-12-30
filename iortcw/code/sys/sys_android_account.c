/*
 * Signing in to s4ndmod.com from the Android app, and linking this phone's player key to the account.
 *
 * The flow is the launcher's: ask the site for a sign-in, open its approval page in the browser, wait for the player to
 * approve, then link the player key (the Ed25519 key in identity.dat that the game signs its server logins with).  The
 * web requests are made by the app's Java side (S4ndAccount.java: the engine has no TLS); this file is what Java
 * cannot do:
 *   - sign and derive the public key (the game's own Ed25519, so the key is handled by exactly one implementation),
 *   - hand the progress text back, which the main thread copies into ui_acctStatus (Sys_AndroidAccountFrame),
 *   - start the flow from a console command.
 *
 * Included by sys_main.c (Android only).  bg_ed25519.c comes from mod/src/game (tools/local/build_android.sh copies it
 * into code/game).
 */

#include <jni.h>
#include "../game/bg_ed25519.c"

static char acctStatus[256];
static volatile int acctDirty;
static char acctUser[64], acctKey[64];   // who this phone is linked as (blank: nobody), and its public player key
static volatile int acctInfoDirty;

JNIEXPORT __attribute__( ( visibility( "default" ) ) ) void JNICALL
Java_com_s4ndmod_client_S4ndAccount_nativeStatus( JNIEnv *env, jclass cls, jstring text ) {
	const char *s = ( *env )->GetStringUTFChars( env, text, NULL );

	if ( s ) {
		Q_strncpyz( acctStatus, s, sizeof( acctStatus ) );
		( *env )->ReleaseStringUTFChars( env, text, s );
		acctDirty = 1;
	}
}

JNIEXPORT __attribute__( ( visibility( "default" ) ) ) void JNICALL
Java_com_s4ndmod_client_S4ndAccount_nativeInfo( JNIEnv *env, jclass cls, jstring user, jstring key ) {
	const char *u = ( *env )->GetStringUTFChars( env, user, NULL );
	const char *k = ( *env )->GetStringUTFChars( env, key, NULL );

	Q_strncpyz( acctUser, u ? u : "", sizeof( acctUser ) );
	Q_strncpyz( acctKey, k ? k : "", sizeof( acctKey ) );
	if ( u ) ( *env )->ReleaseStringUTFChars( env, user, u );
	if ( k ) ( *env )->ReleaseStringUTFChars( env, key, k );
	acctInfoDirty = 1;
}

JNIEXPORT __attribute__( ( visibility( "default" ) ) ) jbyteArray JNICALL
Java_com_s4ndmod_client_S4ndAccount_nativeSign( JNIEnv *env, jclass cls, jbyteArray seed, jbyteArray msg ) {
	unsigned char sig[64];
	jbyteArray out;
	jsize sl = ( *env )->GetArrayLength( env, seed ), ml = ( *env )->GetArrayLength( env, msg );
	jbyte *sp, *mp;

	if ( sl != 32 || ml < 0 || ml > 4096 ) {
		return NULL;
	}
	sp = ( *env )->GetByteArrayElements( env, seed, NULL );
	mp = ( *env )->GetByteArrayElements( env, msg, NULL );
	BG_Ed25519Sign( sig, (const unsigned char *)mp, ml, (const unsigned char *)sp );
	( *env )->ReleaseByteArrayElements( env, seed, sp, JNI_ABORT );
	( *env )->ReleaseByteArrayElements( env, msg, mp, JNI_ABORT );
	out = ( *env )->NewByteArray( env, 64 );
	( *env )->SetByteArrayRegion( env, out, 0, 64, (const jbyte *)sig );
	return out;
}

JNIEXPORT __attribute__( ( visibility( "default" ) ) ) jbyteArray JNICALL
Java_com_s4ndmod_client_S4ndAccount_nativePublic( JNIEnv *env, jclass cls, jbyteArray seed ) {
	unsigned char pk[32];
	jbyteArray out;
	jbyte *sp;

	if ( ( *env )->GetArrayLength( env, seed ) != 32 ) {
		return NULL;
	}
	sp = ( *env )->GetByteArrayElements( env, seed, NULL );
	BG_Ed25519PublicKey( pk, (const unsigned char *)sp );
	( *env )->ReleaseByteArrayElements( env, seed, sp, JNI_ABORT );
	out = ( *env )->NewByteArray( env, 32 );
	( *env )->SetByteArrayRegion( env, out, 0, 32, (const jbyte *)pk );
	return out;
}

/*
=================
Sys_AndroidAccountStart

Starts the sign-in flow (a background thread in the app); the console command "accountlogin" and the account menu call it.
=================
*/
void Sys_AndroidAccountStart( void ) {
	JNIEnv *env = (JNIEnv *)SDL_AndroidGetJNIEnv();
	jobject activity = (jobject)SDL_AndroidGetActivity();
	jclass cls;
	jmethodID m;

	if ( !env || !activity ) {
		return;
	}
	cls = ( *env )->GetObjectClass( env, activity );
	m = ( *env )->GetMethodID( env, cls, "accountSignIn", "()V" );
	if ( m ) {
		( *env )->CallVoidMethod( env, activity, m );
	}
	( *env )->DeleteLocalRef( env, cls );
	( *env )->DeleteLocalRef( env, activity );
}

/*
=================
Sys_AndroidUpdatePrompt

A server needs a newer build than this app: the app says so and offers the store page (S4ndUpdate.showServerPrompt).
=================
*/
void Sys_AndroidUpdatePrompt( int needed ) {
	JNIEnv *env = (JNIEnv *)SDL_AndroidGetJNIEnv();
	jobject activity = (jobject)SDL_AndroidGetActivity();
	jclass cls;
	jmethodID m;

	if ( !env || !activity ) {
		return;
	}
	cls = ( *env )->GetObjectClass( env, activity );
	m = ( *env )->GetMethodID( env, cls, "showUpdatePrompt", "(I)V" );
	if ( m ) {
		( *env )->CallVoidMethod( env, activity, m, (jint)needed );
	}
	( *env )->DeleteLocalRef( env, cls );
	( *env )->DeleteLocalRef( env, activity );
}

/*
=================
Sys_AndroidImportRetail

The main menu's UPGRADE button: the app opens its folder picker to import the player's retail files, then restarts the game.
=================
*/
void Sys_AndroidImportRetail( void ) {
	JNIEnv *env = (JNIEnv *)SDL_AndroidGetJNIEnv();
	jobject activity = (jobject)SDL_AndroidGetActivity();
	jclass cls;
	jmethodID m;

	if ( !env || !activity ) {
		return;
	}
	cls = ( *env )->GetObjectClass( env, activity );
	m = ( *env )->GetMethodID( env, cls, "importRetail", "()V" );
	if ( m ) {
		( *env )->CallVoidMethod( env, activity, m );
	}
	( *env )->DeleteLocalRef( env, cls );
	( *env )->DeleteLocalRef( env, activity );
}

/*
=================
Sys_AndroidAccountFrame

Every frame: the progress text from the app's thread goes into ui_acctStatus, where the account menu shows it.
=================
*/
void Sys_AndroidAccountFrame( void ) {
	if ( acctDirty ) {
		acctDirty = 0;
		Cvar_Set( "ui_acctStatus", acctStatus );
	}
	if ( acctInfoDirty ) {
		acctInfoDirty = 0;
		Cvar_Set( "ui_acctUser", acctUser );
		Cvar_Set( "ui_acctKey", acctKey );
		Cvar_Set( "ui_acctLine", acctUser[0] ? va( "Signed in as %s", acctUser ) : "Not signed in" );
	}
}
