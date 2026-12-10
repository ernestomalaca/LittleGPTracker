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

#include "Application/Instruments/InstrumentPresets.h"
#include "Application/Instruments/SampleInstrument.h"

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
	if (getenv("WT_PRESET") && si) {   // (un sonido, antes de dibujar)
		bool ok = false ;
		ChanchoWorld::RunSync([&] { ok = InstrumentPresets::Load(si, getenv("WT_PRESET")) ; ChanchoWorld::Refresh(track) ; }) ;
		printf("[WORLDTEST] preset %s: %d\n", getenv("WT_PRESET"), ok) ;
	}
	if (getenv("WT_MOD") && si) {   // montos de MOD: "fuente:destino:monto,..."
		std::string m = getenv("WT_MOD") ;
		ChanchoWorld::RunSync([&] {
			size_t i = 0 ;
			while (i < m.size()) {
				int k, d, a, n = 0 ;
				if (sscanf(m.c_str() + i, "%d:%d:%d%n", &k, &d, &a, &n) != 3) break ;
				Variable *v = si->FindVariable(SIP_M_DAMT(k, d)) ;
				if (v) v->SetInt(a) ;
				i += n + 1 ;
			}
			ChanchoWorld::Refresh(track) ;
		}) ;
	}
	ChanchoWorld::Panels p ;
	ChanchoWorld::RunSync([&] { ChanchoWorld::Capture(track, p) ; }, 20000) ;
	save(p, out + "_a") ;
	if (getenv("WT_BOXES")) {
		for (int k = 0; k < p.count; k++) {
			printf("[WORLDTEST] dibujo %d (tipo %d): ", k, p.kind[(size_t)k]) ;
			for (auto &b : p.boxes[(size_t)k]) printf("%s[%d,%d %dx%d d%d p%d fr%.2f] ", b.name.c_str(), b.x, b.y, b.w, b.h, b.dest, b.pal, b.fr) ;
			for (auto &q : p.pads[(size_t)k]) printf("PAD[%d,%d s%d] ", q.x, q.y, q.s) ;
			printf("\n") ;
		}
		printf("[WORLDTEST] mod: ") ;
		for (int q = 0; q < 4; q++) printf("%s/%s ", p.mod.forma[q].c_str(), p.mod.ritmo[q].c_str()) ;
		for (int d = 1; d < 9; d++) printf("%s ", p.mod.dest[d].c_str()) ;
		printf("\n") ;
		uint32_t id = p.boxes[0].size() > 2 ? p.boxes[0][2].id : 0 ;
		ChanchoWorld::RunSync([&] { ChanchoWorld::Nudge(track, 0, id, 4 /*EPBM_RIGHT*/, 3) ; ChanchoWorld::SetModAmount(track, 0, 2, 33) ; ChanchoWorld::Capture(track, p) ; }) ;
		printf("[WORLDTEST] tras empujar: %s fr%.2f, lfo1->2 = %d\n", p.boxes[0][2].name.c_str(), p.boxes[0][2].fr, p.mod.amt[0][2]) ;
	}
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
