// trk2als: Chancho entero sin pantalla (SDL "offscreen"): el mismo programa de
// la consola, dibujando en memoria. Para probar la ventana del plugin:
//   headless <pasos>   pasos: k:Tecla (A, Right, shift+Right...)  w:segundos  s:archivo.bmp
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <thread>
#include <string>
#include <vector>
#include <SDL2/SDL.h>
#include "System/Console/Trace.h"
#include "Adapters/LINUX/System/LINUXSystem.h"
#include "Adapters/SDL2/GUI/SDLGUIWindowImp.h"
#include "Application/Application.h"

static void key(SDL_Scancode sc, bool down) {
	SDL_Event e ;
	memset(&e, 0, sizeof(e)) ;
	e.type = down ? SDL_KEYDOWN : SDL_KEYUP ;
	e.key.keysym.scancode = sc ;
	e.key.state = down ? SDL_PRESSED : SDL_RELEASED ;
	SDL_PushEvent(&e) ;
}

static void steps(std::string s) {
	sleep(5) ;
	size_t p = 0 ;
	while (p < s.size()) {
		size_t q = s.find(' ', p) ;
		if (q == std::string::npos) q = s.size() ;
		std::string st = s.substr(p, q - p) ;
		p = q + 1 ;
		if (st.size() < 2) continue ;
		char t = st[0] ;
		std::string v = st.substr(2) ;
		for (auto &ch : v) if (ch == '_') ch = ' ' ;   // ("Left_Shift" = "Left Shift")
		if (t == 'w') usleep((useconds_t)(atof(v.c_str()) * 1e6)) ;
		else if (t == 'k') {
			std::vector<SDL_Scancode> mods ;
			size_t plus ;
			while ((plus = v.find('+')) != std::string::npos) {
				mods.push_back(SDL_GetScancodeFromName(v.substr(0, plus).c_str())) ;
				v = v.substr(plus + 1) ;
			}
			SDL_Scancode sc = SDL_GetScancodeFromName(v.c_str()) ;
			for (auto m : mods) key(m, true) ;
			usleep(60000) ;
			key(sc, true) ;
			usleep(80000) ;
			key(sc, false) ;
			usleep(60000) ;
			for (auto m : mods) key(m, false) ;
			usleep(250000) ;
		} else if (t == 's') {
			SDL_Window *w = SDL_GetWindowFromID(1) ;
			SDL_Surface *sf = w ? SDL_GetWindowSurface(w) : 0 ;
			if (sf) SDL_SaveBMP(sf, v.c_str()) ;
			printf("[HEADLESS] %s %s\n", v.c_str(), sf ? "ok" : "sin superficie") ;
		}
	}
	SDL_Event e ;
	memset(&e, 0, sizeof(e)) ;
	e.type = SDL_QUIT ;
	SDL_PushEvent(&e) ;
	sleep(2) ;
	_exit(0) ;
}

int main(int argc, char *argv[]) {
	setenv("SDL_VIDEODRIVER", "offscreen", 1) ;
	setenv("SDL_AUDIODRIVER", "dummy", 1) ;
	std::string s = argc > 1 ? argv[1] : "" ;
	char *a0[] = {argv[0], 0} ;
	LINUXSystem::Boot(1, a0) ;
	SDLCreateWindowParams params ;
	params.title = "chancho" ;
	params.cacheFonts_ = true ;
	Application::GetInstance()->Init(params) ;
	std::thread t(steps, s) ;
	t.detach() ;
	int rc = LINUXSystem::MainLoop() ;
	_exit(rc) ;
}
void _assert() {}
