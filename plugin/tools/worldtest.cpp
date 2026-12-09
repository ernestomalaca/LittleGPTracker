// trk2als: prueba de Chancho dentro del plugin, sin el plugin: arranca el
// mundo con una carpeta de Chancho, toma los dibujos del sinte de una pista
// (como la ventana del plugin) y los guarda en PPM; luego aprieta teclas.
//   worldtest <root> <pista> <salida> [teclas...]
#include "../world/ChanchoWorld.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <unistd.h>

static void save(const ChanchoWorld::Panels &p, const std::string &pre) {
	for (int k = 0; k < p.count; k++) {
		std::string f = pre + "_" + std::to_string(k) + (k == p.cur ? "c" : "") + ".ppm" ;
		FILE *o = fopen(f.c_str(), "wb") ;
		fprintf(o, "P6 %d %d 255\n", ChanchoWorld::PW, ChanchoWorld::PH) ;
		for (uint32_t v : p.px[(size_t)k]) {
			unsigned char c[3] = {(unsigned char)(v >> 16), (unsigned char)(v >> 8), (unsigned char)v} ;
			fwrite(c, 1, 3, o) ;
		}
		fclose(o) ;
	}
	printf("[WORLDTEST] %s: %d dibujos, cursor en %d\n", pre.c_str(), p.count, p.cur) ;
}

int main(int argc, char **argv) {
	if (argc < 4) return 1 ;
	int track = atoi(argv[2]) ;
	std::string out = argv[3] ;
	Uint32 tb = SDL_GetTicks() ;
	if (!ChanchoWorld::Start(argv[1])) { printf("[WORLDTEST] no arrancó\n") ; return 1 ; }
	printf("[WORLDTEST] arrancó en %u ms\n", SDL_GetTicks() - tb) ;
	SampleInstrument *si = 0 ;
	ChanchoWorld::RunSync([&] { si = ChanchoWorld::TrackInstrument(track) ; }) ;
	printf("[WORLDTEST] instrumento de la pista %d: %p\n", track, (void *)si) ;
	ChanchoWorld::Panels p ;
	ChanchoWorld::RunSync([&] { ChanchoWorld::Capture(track, p) ; }, 20000) ;
	save(p, out + "_a") ;
	{   // cuánto tarda dibujarlos todos
		Uint32 t0 = SDL_GetTicks() ;
		for (int i = 0; i < 10; i++) ChanchoWorld::RunSync([&] { ChanchoWorld::Capture(track, p) ; }, 20000) ;
		printf("[WORLDTEST] dibujarlos todos: %.1f ms\n", (SDL_GetTicks() - t0) / 10.0) ;
	}
	for (int i = 4; i < argc; i++) {   // teclas: "Down", "z", ...
		ChanchoWorld::Key(argv[i], true) ;
		SDL_Delay(80) ;
		ChanchoWorld::Key(argv[i], false) ;
		SDL_Delay(250) ;
	}
	if (argc > 4) {
		ChanchoWorld::RunSync([&] { ChanchoWorld::Capture(track, p) ; }, 20000) ;
		save(p, out + "_b") ;
	}
	fflush(stdout) ;
	_exit(0) ;
}
