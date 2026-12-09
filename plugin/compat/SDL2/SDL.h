// trk2als: lo de SDL que usa Chancho, para correrlo dentro del plugin de Live
// sin SDL de verdad: la pantalla es memoria (el plugin la copia a su
// ventana), los eventos una cola (el plugin mete las teclas), los timers un
// hilo, y no hay controles ni audio (el sonido lo pide Live al plugin).
// Solo lo que Chancho usa; mismos nombres y números que SDL 2.
#ifndef _CHANCHO_SDL_COMPAT_H_
#define _CHANCHO_SDL_COMPAT_H_

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>   // (SDL.h los trae: el código de Chancho cuenta con ellos)
#include <math.h>
#include <stdarg.h>
#include <ctype.h>
#include <inttypes.h>

typedef uint8_t Uint8 ;
typedef int8_t Sint8 ;
typedef uint16_t Uint16 ;
typedef int16_t Sint16 ;
typedef uint32_t Uint32 ;
typedef int32_t Sint32 ;
typedef uint64_t Uint64 ;
typedef int64_t Sint64 ;

#define SDL_LIL_ENDIAN 1234
#define SDL_BIG_ENDIAN 4321
#define SDL_BYTEORDER SDL_LIL_ENDIAN

// --- candados, reloj
typedef struct SDL_mutex SDL_mutex ;
typedef unsigned long SDL_threadID ;
#define SDL_MUTEX_TIMEDOUT 1
SDL_mutex *SDL_CreateMutex(void) ;
void SDL_DestroyMutex(SDL_mutex *m) ;
int SDL_LockMutex(SDL_mutex *m) ;
int SDL_TryLockMutex(SDL_mutex *m) ;
int SDL_UnlockMutex(SDL_mutex *m) ;
SDL_threadID SDL_ThreadID(void) ;
Uint32 SDL_GetTicks(void) ;
void SDL_Delay(Uint32 ms) ;

// --- arranque
#define SDL_INIT_TIMER 0x00000001u
#define SDL_INIT_AUDIO 0x00000010u
#define SDL_INIT_VIDEO 0x00000020u
#define SDL_INIT_JOYSTICK 0x00000200u
#define SDL_INIT_EVENTS 0x00004000u
int SDL_Init(Uint32 flags) ;
int SDL_InitSubSystem(Uint32 flags) ;
void SDL_Quit(void) ;
const char *SDL_GetError(void) ;
int SDL_setenv(const char *name, const char *value, int overwrite) ;
char *SDL_getenv(const char *name) ;
typedef enum { SDL_FALSE = 0, SDL_TRUE = 1 } SDL_bool ;
SDL_bool SDL_SetHint(const char *name, const char *value) ;
#define SDL_DISABLE 0
#define SDL_ENABLE 1
int SDL_ShowCursor(int toggle) ;

// --- pantalla (en memoria: XRGB de 32 bits)
typedef struct SDL_Rect { int x, y, w, h ; } SDL_Rect ;
typedef struct SDL_PixelFormat {
	Uint32 format ;
	void *palette ;
	Uint8 BitsPerPixel ;
	Uint8 BytesPerPixel ;
	Uint8 padding[2] ;
	Uint32 Rmask, Gmask, Bmask, Amask ;
} SDL_PixelFormat ;
typedef struct SDL_Surface {
	Uint32 flags ;
	SDL_PixelFormat *format ;
	int w, h ;
	int pitch ;
	void *pixels ;
	void *userdata ;
	int locked ;
} SDL_Surface ;
#define SDL_SWSURFACE 0
#define SDL_MUSTLOCK(s) 0
typedef struct SDL_DisplayMode { Uint32 format ; int w, h ; int refresh_rate ; void *driverdata ; } SDL_DisplayMode ;
#define SDL_PIXELFORMAT_RGB888 0x16161804u
#define SDL_BITSPERPIXEL(X) (((X) >> 8) & 0xFF)
typedef struct SDL_Window SDL_Window ;
#define SDL_WINDOWPOS_UNDEFINED 0x1FFF0000u
#define SDL_WINDOW_FULLSCREEN 0x00000001u
#define SDL_WINDOW_SHOWN 0x00000004u

int SDL_GetDisplayMode(int display, int mode, SDL_DisplayMode *m) ;
int SDL_GetNumDisplayModes(int display) ;
const char *SDL_GetVideoDriver(int index) ;
SDL_Window *SDL_CreateWindow(const char *title, int x, int y, int w, int h, Uint32 flags) ;
int SDL_SetWindowDisplayMode(SDL_Window *w, const SDL_DisplayMode *m) ;
void SDL_SetWindowIcon(SDL_Window *w, SDL_Surface *icon) ;
SDL_Surface *SDL_GetWindowSurface(SDL_Window *w) ;
int SDL_UpdateWindowSurface(SDL_Window *w) ;
int SDL_UpdateWindowSurfaceRects(SDL_Window *w, const SDL_Rect *rects, int n) ;
SDL_Surface *SDL_CreateRGBSurface(Uint32 flags, int w, int h, int depth, Uint32 R, Uint32 G, Uint32 B, Uint32 A) ;
void SDL_FreeSurface(SDL_Surface *s) ;
int SDL_LockSurface(SDL_Surface *s) ;
void SDL_UnlockSurface(SDL_Surface *s) ;
int SDL_FillRect(SDL_Surface *dst, const SDL_Rect *rect, Uint32 color) ;
int SDL_UpperBlit(SDL_Surface *src, const SDL_Rect *srcrect, SDL_Surface *dst, SDL_Rect *dstrect) ;
#define SDL_BlitSurface SDL_UpperBlit
Uint32 SDL_MapRGB(const SDL_PixelFormat *f, Uint8 r, Uint8 g, Uint8 b) ;
void SDL_GetRGB(Uint32 pixel, const SDL_PixelFormat *f, Uint8 *r, Uint8 *g, Uint8 *b) ;
typedef struct SDL_RWops SDL_RWops ;
SDL_RWops *SDL_RWFromFile(const char *file, const char *mode) ;
SDL_Surface *SDL_LoadBMP_RW(SDL_RWops *src, int freesrc) ;
#define SDL_LoadBMP(file) SDL_LoadBMP_RW(SDL_RWFromFile(file, "rb"), 1)

// --- teclado (los números de SDL 2: los de USB)
typedef enum {
	SDL_SCANCODE_UNKNOWN = 0,
	SDL_SCANCODE_A = 4, SDL_SCANCODE_J = 13, SDL_SCANCODE_K = 14,
	SDL_SCANCODE_RETURN = 40, SDL_SCANCODE_ESCAPE = 41, SDL_SCANCODE_SPACE = 44,
	SDL_SCANCODE_RIGHT = 79, SDL_SCANCODE_LEFT = 80, SDL_SCANCODE_DOWN = 81, SDL_SCANCODE_UP = 82,
	SDL_SCANCODE_VOLUMEUP = 128, SDL_SCANCODE_VOLUMEDOWN = 129,
	SDL_SCANCODE_LCTRL = 224, SDL_SCANCODE_LSHIFT = 225, SDL_SCANCODE_LALT = 226,
	SDL_SCANCODE_RSHIFT = 229,
	SDL_NUM_SCANCODES = 512
} SDL_Scancode ;
typedef Sint32 SDL_Keycode ;
typedef struct SDL_Keysym { SDL_Scancode scancode ; SDL_Keycode sym ; Uint16 mod ; Uint32 unused ; } SDL_Keysym ;
SDL_Scancode SDL_GetScancodeFromName(const char *name) ;
const char *SDL_GetScancodeName(SDL_Scancode sc) ;

// --- controles: no hay
typedef struct _SDL_Joystick SDL_Joystick ;
int SDL_NumJoysticks(void) ;
SDL_Joystick *SDL_JoystickOpen(int i) ;
int SDL_JoystickNumAxes(SDL_Joystick *j) ;
int SDL_JoystickNumButtons(SDL_Joystick *j) ;
int SDL_JoystickNumHats(SDL_Joystick *j) ;

// --- eventos
#define SDL_RELEASED 0
#define SDL_PRESSED 1
typedef enum {
	SDL_QUIT = 0x100,
	SDL_WINDOWEVENT = 0x200,
	SDL_KEYDOWN = 0x300, SDL_KEYUP,
	SDL_JOYAXISMOTION = 0x600, SDL_JOYBALLMOTION, SDL_JOYHATMOTION, SDL_JOYBUTTONDOWN, SDL_JOYBUTTONUP,
	SDL_USEREVENT = 0x8000
} SDL_EventType ;
enum { SDL_WINDOWEVENT_SHOWN = 1, SDL_WINDOWEVENT_EXPOSED = 3, SDL_WINDOWEVENT_RESIZED = 5, SDL_WINDOWEVENT_SIZE_CHANGED = 6 } ;
typedef struct { Uint32 type, timestamp, windowID ; Uint8 state, repeat, padding2, padding3 ; SDL_Keysym keysym ; } SDL_KeyboardEvent ;
typedef struct { Uint32 type, timestamp, windowID ; Sint32 code ; void *data1 ; void *data2 ; } SDL_UserEvent ;
typedef struct { Uint32 type, timestamp, windowID ; Uint8 event, padding1, padding2, padding3 ; Sint32 data1, data2 ; } SDL_WindowEvent ;
typedef struct { Uint32 type, timestamp ; Sint32 which ; Uint8 axis, padding1, padding2, padding3 ; Sint16 value ; Uint16 padding4 ; } SDL_JoyAxisEvent ;
typedef struct { Uint32 type, timestamp ; Sint32 which ; Uint8 ball, padding1, padding2, padding3 ; Sint16 xrel, yrel ; } SDL_JoyBallEvent ;
typedef struct { Uint32 type, timestamp ; Sint32 which ; Uint8 hat, value, padding1, padding2 ; } SDL_JoyHatEvent ;
typedef struct { Uint32 type, timestamp ; Sint32 which ; Uint8 button, state, padding1, padding2 ; } SDL_JoyButtonEvent ;
typedef struct { Uint32 type, timestamp, windowID, which ; Uint8 button, state, clicks, padding1 ; Sint32 x, y ; } SDL_MouseButtonEvent ;
typedef union SDL_Event {
	Uint32 type ;
	SDL_KeyboardEvent key ;
	SDL_UserEvent user ;
	SDL_WindowEvent window ;
	SDL_JoyAxisEvent jaxis ;
	SDL_JoyBallEvent jball ;
	SDL_JoyHatEvent jhat ;
	SDL_JoyButtonEvent jbutton ;
	SDL_MouseButtonEvent button ;
	Uint8 padding[56] ;
} SDL_Event ;
int SDL_PushEvent(SDL_Event *e) ;
int SDL_WaitEvent(SDL_Event *e) ;
int SDL_PollEvent(SDL_Event *e) ;
void SDL_PumpEvents(void) ;

// --- timers (en su propio hilo, como en SDL)
typedef int SDL_TimerID ;
typedef Uint32 (*SDL_TimerCallback)(Uint32 interval, void *param) ;
SDL_TimerID SDL_AddTimer(Uint32 interval, SDL_TimerCallback cb, void *param) ;
SDL_bool SDL_RemoveTimer(SDL_TimerID id) ;

// --- lo que el plugin le pregunta a la pantalla de mentiras
#ifdef __cplusplus
namespace ChanchoScreen {
	SDL_Surface *Surface() ;          // la de la ventana (0: todavía no hay)
	unsigned Frame() ;                // cuenta cada vez que Chancho termina de dibujar
	void Quit() ;                     // para el hilo de los timers
}
#endif

#endif
