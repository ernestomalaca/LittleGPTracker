// trk2als: ver SDL.h. Lo mínimo que Chancho necesita de SDL, sin SDL.
#include "SDL.h"
#include <mutex>
#include <condition_variable>
#include <thread>
#include <chrono>
#include <functional>
#include <deque>
#include <map>
#include <atomic>
#include <string>
#include <strings.h>

// --- candados (recursivos, como los de SDL), reloj
struct SDL_mutex { std::recursive_mutex m ; } ;
SDL_mutex *SDL_CreateMutex(void) { return new SDL_mutex() ; }
void SDL_DestroyMutex(SDL_mutex *m) { delete m ; }
int SDL_LockMutex(SDL_mutex *m) { if (!m) return -1 ; m->m.lock() ; return 0 ; }
int SDL_TryLockMutex(SDL_mutex *m) { if (!m) return -1 ; return m->m.try_lock() ? 0 : SDL_MUTEX_TIMEDOUT ; }
int SDL_UnlockMutex(SDL_mutex *m) { if (!m) return -1 ; m->m.unlock() ; return 0 ; }
SDL_threadID SDL_ThreadID(void) { return (SDL_threadID)std::hash<std::thread::id>()(std::this_thread::get_id()) ; }
static std::chrono::steady_clock::time_point t0() {
	static const std::chrono::steady_clock::time_point t = std::chrono::steady_clock::now() ;
	return t ;
}
Uint32 SDL_GetTicks(void) {
	using namespace std::chrono ;
	return (Uint32)duration_cast<milliseconds>(steady_clock::now() - t0()).count() ;
}
void SDL_Delay(Uint32 ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)) ; }

// --- arranque
int SDL_Init(Uint32) { t0() ; return 0 ; }
int SDL_InitSubSystem(Uint32) { return 0 ; }
void SDL_Quit(void) {}
const char *SDL_GetError(void) { return "" ; }
int SDL_setenv(const char *n, const char *v, int o) { return setenv(n, v, o) ; }
char *SDL_getenv(const char *n) { return getenv(n) ; }
SDL_bool SDL_SetHint(const char *, const char *) { return SDL_TRUE ; }
int SDL_ShowCursor(int) { return 0 ; }

// --- pantalla en memoria
static SDL_PixelFormat fmt32 = {SDL_PIXELFORMAT_RGB888, 0, 32, 4, {0, 0}, 0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0} ;
struct SDL_Window { SDL_Surface *surface ; } ;
static SDL_Window *theWindow = 0 ;
static std::atomic<unsigned> frames(0) ;

int SDL_GetDisplayMode(int, int, SDL_DisplayMode *m) {
	m->format = SDL_PIXELFORMAT_RGB888 ; m->w = 640 ; m->h = 480 ; m->refresh_rate = 60 ; m->driverdata = 0 ;
	return 0 ;
}
int SDL_GetNumDisplayModes(int) { return 1 ; }
const char *SDL_GetVideoDriver(int) { return "chancho" ; }
SDL_Surface *SDL_CreateRGBSurface(Uint32, int w, int h, int, Uint32, Uint32, Uint32, Uint32) {
	SDL_Surface *s = new SDL_Surface() ;
	memset(s, 0, sizeof(*s)) ;
	s->format = &fmt32 ;
	s->w = w ; s->h = h ; s->pitch = w * 4 ;
	s->pixels = calloc((size_t)w * h, 4) ;
	return s ;
}
void SDL_FreeSurface(SDL_Surface *s) { if (s) { free(s->pixels) ; delete s ; } }
SDL_Window *SDL_CreateWindow(const char *, int, int, int w, int h, Uint32) {
	SDL_Window *win = new SDL_Window() ;
	win->surface = SDL_CreateRGBSurface(0, w, h, 32, 0, 0, 0, 0) ;
	theWindow = win ;
	return win ;
}
int SDL_SetWindowDisplayMode(SDL_Window *, const SDL_DisplayMode *) { return 0 ; }
void SDL_SetWindowIcon(SDL_Window *, SDL_Surface *) {}
SDL_Surface *SDL_GetWindowSurface(SDL_Window *w) { return w ? w->surface : 0 ; }
int SDL_UpdateWindowSurface(SDL_Window *) { frames++ ; return 0 ; }
int SDL_UpdateWindowSurfaceRects(SDL_Window *, const SDL_Rect *, int) { frames++ ; return 0 ; }
int SDL_LockSurface(SDL_Surface *s) { if (s) s->locked++ ; return 0 ; }
void SDL_UnlockSurface(SDL_Surface *s) { if (s && s->locked) s->locked-- ; }

static bool clip(const SDL_Surface *s, SDL_Rect &r) {
	if (r.x < 0) { r.w += r.x ; r.x = 0 ; }
	if (r.y < 0) { r.h += r.y ; r.y = 0 ; }
	if (r.x + r.w > s->w) r.w = s->w - r.x ;
	if (r.y + r.h > s->h) r.h = s->h - r.y ;
	return r.w > 0 && r.h > 0 ;
}
int SDL_FillRect(SDL_Surface *d, const SDL_Rect *rect, Uint32 color) {
	if (!d) return -1 ;
	SDL_Rect r = rect ? *rect : SDL_Rect{0, 0, d->w, d->h} ;
	if (!clip(d, r)) return 0 ;
	for (int y = r.y; y < r.y + r.h; y++) {
		Uint32 *p = (Uint32 *)((Uint8 *)d->pixels + y * d->pitch) + r.x ;
		for (int x = 0; x < r.w; x++) p[x] = color ;
	}
	return 0 ;
}
int SDL_UpperBlit(SDL_Surface *src, const SDL_Rect *srcrect, SDL_Surface *dst, SDL_Rect *dstrect) {
	if (!src || !dst) return -1 ;
	SDL_Rect s = srcrect ? *srcrect : SDL_Rect{0, 0, src->w, src->h} ;
	int dx = dstrect ? dstrect->x : 0, dy = dstrect ? dstrect->y : 0 ;
	for (int y = 0; y < s.h; y++) {
		int sy = s.y + y, ty = dy + y ;
		if (sy < 0 || sy >= src->h || ty < 0 || ty >= dst->h) continue ;
		for (int x = 0; x < s.w; x++) {
			int sx = s.x + x, tx = dx + x ;
			if (sx < 0 || sx >= src->w || tx < 0 || tx >= dst->w) continue ;
			((Uint32 *)((Uint8 *)dst->pixels + ty * dst->pitch))[tx] = ((Uint32 *)((Uint8 *)src->pixels + sy * src->pitch))[sx] ;
		}
	}
	return 0 ;
}
Uint32 SDL_MapRGB(const SDL_PixelFormat *, Uint8 r, Uint8 g, Uint8 b) {
	return 0xFF000000u | ((Uint32)r << 16) | ((Uint32)g << 8) | b ;
}
void SDL_GetRGB(Uint32 p, const SDL_PixelFormat *, Uint8 *r, Uint8 *g, Uint8 *b) {
	*r = (Uint8)(p >> 16) ; *g = (Uint8)(p >> 8) ; *b = (Uint8)p ;
}
SDL_RWops *SDL_RWFromFile(const char *, const char *) { return 0 ; }
SDL_Surface *SDL_LoadBMP_RW(SDL_RWops *, int) { return 0 ; }

SDL_Surface *ChanchoScreen::Surface() { return theWindow ? theWindow->surface : 0 ; }
unsigned ChanchoScreen::Frame() { return frames.load() ; }

// --- teclado: los nombres que usa mapping.xml
static const struct { const char *name ; int code ; } keyNames[] = {
	{"Return", 40}, {"Escape", 41}, {"Backspace", 42}, {"Tab", 43}, {"Space", 44},
	{"Right", 79}, {"Left", 80}, {"Down", 81}, {"Up", 82},
	{"VolumeUp", 128}, {"VolumeDown", 129},
	{"Left Ctrl", 224}, {"Left Shift", 225}, {"Left Alt", 226}, {"Left GUI", 227},
	{"Right Ctrl", 228}, {"Right Shift", 229}, {"Right Alt", 230}, {"Right GUI", 231},
} ;
SDL_Scancode SDL_GetScancodeFromName(const char *n) {
	if (!n || !*n) return SDL_SCANCODE_UNKNOWN ;
	if (!n[1]) {
		char c = n[0] ;
		if (c >= 'a' && c <= 'z') return (SDL_Scancode)(4 + c - 'a') ;
		if (c >= 'A' && c <= 'Z') return (SDL_Scancode)(4 + c - 'A') ;
		if (c >= '1' && c <= '9') return (SDL_Scancode)(30 + c - '1') ;
		if (c == '0') return (SDL_Scancode)39 ;
	}
	for (auto &k : keyNames) if (!strcasecmp(k.name, n)) return (SDL_Scancode)k.code ;
	return SDL_SCANCODE_UNKNOWN ;
}
const char *SDL_GetScancodeName(SDL_Scancode sc) {
	static char one[2][2] = {{0, 0}, {0, 0}} ;
	if (sc >= 4 && sc <= 29) { one[0][0] = (char)('A' + sc - 4) ; return one[0] ; }
	if (sc >= 30 && sc <= 38) { one[1][0] = (char)('1' + sc - 30) ; return one[1] ; }
	if (sc == 39) return "0" ;
	for (auto &k : keyNames) if (k.code == sc) return k.name ;
	return "" ;
}

// --- controles: ninguno
int SDL_NumJoysticks(void) { return 0 ; }
SDL_Joystick *SDL_JoystickOpen(int) { return 0 ; }
int SDL_JoystickNumAxes(SDL_Joystick *) { return 0 ; }
int SDL_JoystickNumButtons(SDL_Joystick *) { return 0 ; }
int SDL_JoystickNumHats(SDL_Joystick *) { return 0 ; }

// --- eventos: una cola
// (en el montón y nunca se destruyen: al cerrar Live, el hilo de Chancho
// sigue esperando eventos mientras se destruye lo estático)
static std::mutex &evLock = *new std::mutex ;
static std::condition_variable &evWait = *new std::condition_variable ;
static std::deque<SDL_Event> &evQueue = *new std::deque<SDL_Event> ;
int SDL_PushEvent(SDL_Event *e) {
	{
		std::lock_guard<std::mutex> g(evLock) ;
		if (evQueue.size() > 4096) return 0 ;
		evQueue.push_back(*e) ;
	}
	evWait.notify_one() ;
	return 1 ;
}
int SDL_WaitEvent(SDL_Event *e) {
	std::unique_lock<std::mutex> g(evLock) ;
	evWait.wait(g, [] { return !evQueue.empty() ; }) ;
	*e = evQueue.front() ;
	evQueue.pop_front() ;
	return 1 ;
}
int SDL_PollEvent(SDL_Event *e) {
	std::lock_guard<std::mutex> g(evLock) ;
	if (evQueue.empty()) return 0 ;
	if (e) { *e = evQueue.front() ; evQueue.pop_front() ; }
	return 1 ;
}
void SDL_PumpEvents(void) {}

// --- timers: un hilo que los va despachando en orden
namespace {
struct Timer { SDL_TimerCallback cb ; void *param ; Uint32 interval ; } ;
// (como los eventos: nunca se destruyen; al salir, Quit para el hilo antes)
std::mutex &tmLock = *new std::mutex ;
std::condition_variable &tmWait = *new std::condition_variable ;
std::multimap<Uint32, int> &tmDue = *new std::multimap<Uint32, int> ;     // cuándo -> id
std::map<int, Timer> &tmAll = *new std::map<int, Timer> ;
int tmNext = 1 ;
bool tmRun = false, tmQuit = false, tmDone = false ;

void tmLoop() {
	std::unique_lock<std::mutex> g(tmLock) ;
	struct Fin { std::unique_lock<std::mutex> &g ; ~Fin() { tmDone = true ; tmWait.notify_all() ; } } fin {g} ;
	while (!tmQuit) {
		if (tmDue.empty()) { tmWait.wait(g) ; continue ; }
		Uint32 now = SDL_GetTicks() ;
		auto it = tmDue.begin() ;
		if ((Sint32)(it->first - now) > 0) {
			tmWait.wait_for(g, std::chrono::milliseconds(it->first - now)) ;
			continue ;
		}
		int id = it->second ;
		tmDue.erase(it) ;
		auto t = tmAll.find(id) ;
		if (t == tmAll.end()) continue ;
		Timer tm = t->second ;
		g.unlock() ;
		Uint32 next = tm.cb(tm.interval, tm.param) ;   // (como SDL: fuera del candado)
		g.lock() ;
		if (tmQuit) break ;
		t = tmAll.find(id) ;
		if (t == tmAll.end()) continue ;
		if (next == 0) { tmAll.erase(t) ; continue ; }
		t->second.interval = next ;
		tmDue.insert(std::make_pair(SDL_GetTicks() + next, id)) ;
	}
}
}

SDL_TimerID SDL_AddTimer(Uint32 interval, SDL_TimerCallback cb, void *param) {
	std::lock_guard<std::mutex> g(tmLock) ;
	if (tmQuit) return 0 ;   // (saliendo: ya no)
	if (!tmRun) {
		tmRun = true ;
		std::thread(tmLoop).detach() ;
	}
	int id = tmNext++ ;
	tmAll[id] = Timer{cb, param, interval} ;
	tmDue.insert(std::make_pair(SDL_GetTicks() + interval, id)) ;
	tmWait.notify_one() ;
	return id ;
}
SDL_bool SDL_RemoveTimer(SDL_TimerID id) {
	std::lock_guard<std::mutex> g(tmLock) ;
	bool had = tmAll.erase(id) > 0 ;
	for (auto it = tmDue.begin(); it != tmDue.end(); ) if (it->second == id) it = tmDue.erase(it) ; else ++it ;
	return had ? SDL_TRUE : SDL_FALSE ;
}
// al salir (Live se cierra): para el hilo de los timers y espera a que
// termine lo que esté haciendo (si no, sigue corriendo mientras se destruye
// lo estático y truena: "Live se cerró inesperadamente")
void ChanchoScreen::Quit() {
	std::unique_lock<std::mutex> g(tmLock) ;
	tmQuit = true ;
	tmWait.notify_all() ;
	if (tmRun) tmWait.wait_for(g, std::chrono::seconds(2), [] { return tmDone ; }) ;
}
