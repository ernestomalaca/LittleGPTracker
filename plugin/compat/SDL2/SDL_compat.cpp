// trk2als: ver SDL.h (candados recursivos, como los de SDL)
#include "SDL.h"
#include <mutex>
#include <thread>
#include <chrono>
#include <functional>

struct SDL_mutex { std::recursive_mutex m ; } ;

SDL_mutex *SDL_CreateMutex(void) { return new SDL_mutex() ; }
void SDL_DestroyMutex(SDL_mutex *m) { delete m ; }
int SDL_LockMutex(SDL_mutex *m) { if (!m) return -1 ; m->m.lock() ; return 0 ; }
int SDL_TryLockMutex(SDL_mutex *m) { if (!m) return -1 ; return m->m.try_lock() ? 0 : SDL_MUTEX_TIMEDOUT ; }
int SDL_UnlockMutex(SDL_mutex *m) { if (!m) return -1 ; m->m.unlock() ; return 0 ; }
SDL_threadID SDL_ThreadID(void) { return (SDL_threadID)std::hash<std::thread::id>()(std::this_thread::get_id()) ; }
Uint32 SDL_GetTicks(void) {
	using namespace std::chrono ;
	static const steady_clock::time_point t0 = steady_clock::now() ;
	return (Uint32)duration_cast<milliseconds>(steady_clock::now() - t0).count() ;
}
void SDL_Delay(Uint32 ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)) ; }
