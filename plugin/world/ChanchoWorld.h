#ifndef _CHANCHO_WORLD_H_
#define _CHANCHO_WORLD_H_

// trk2als: Chancho entero dentro del plugin de Live (uno por proceso: todas
// las pistas de Live con Chancho Sinte son pistas de este Chancho). Corre en
// su propio hilo, dibuja en memoria (compat/SDL2) y no suena por su cuenta:
// cada pista de Live pide su sonido con ChanchoSynth, tocando el instrumento
// de su pista aquí. Así lo que se edita en la ventana es lo que suena.

#include <functional>
#include <string>
#include <vector>
#include <stdint.h>

class SampleInstrument ;

namespace ChanchoWorld {
	// arrancar (la primera vez; espera a que el proyecto esté abierto).
	// root: la carpeta de Chancho (presets/, temas/, fuentes/, config.xml)
	bool Start(const std::string &root, int waitMs = 15000) ;
	bool Ready() ;

	// algo en el hilo de Chancho (todo lo que toca la interfaz o el proyecto)
	void Run(std::function<void()> f) ;
	bool RunSync(std::function<void()> f, int waitMs = 5000) ;

	// (en el hilo de Chancho) la pista existe y tiene su instrumento: cuál es
	SampleInstrument *TrackInstrument(int track) ;

	// la ventana: los dibujos del sinte de una pista, cada uno de 640 x 448
	// (la pantalla sin la barra de arriba), XRGB. cur: el que tiene el cursor
	// cada caja de un dibujo, para el mouse (en coordenadas de 640 x 448)
	struct Box {
		int x = 0, y = 0, w = 0, h = 0 ;
		uint32_t id = 0 ;      // la variable (0: solo se lee)
		std::string name ;
		int bx = 0, by = 0, bw = 0 ;   // su rayita
		float fr = -1 ;        // dónde va (0..1), -1 sin rayita
		int dest = -1 ;        // qué destino de MOD es (1..8), -1 ninguno
		bool pal = false ;     // una palanca la puede mover
		int min = 0, max = 0, step = 1, val = 0 ;
		bool log = false ;     // (la frecuencia: sus flechas van por octavas)
	} ;
	struct Pad { int x = 0, y = 0, s = 0, yTop = 0, yLen = 0, xLen = 0 ; } ;   // (yTop, yLen: el nombre del eje Y, de lado; xLen: el del X)
	// el FILTRO: dónde corta (cx, cy: el punto) y las variables que mueve
	struct Filt { int X = 0, Y = 0, W = 0, H = 0, cx = 0, cy = 0 ; uint32_t hz = 0, q = 0 ; } ;
	// una envolvente: sus tres puntos (attack, decay / sustain, release)
	struct Env { int X = 0, W = 0, top = 0, hh = 0 ; float msPerPx = 1 ; int nx[3] = {}, ny[3] = {} ; bool filt = false ; uint32_t id[4] = {} ;
	                int zx[3] = {}, zw[3] = {}, zmax[3] = {} ; } ;   // (cada punto, su tramo: de 0 a su máximo, en log)
	// MOD: las cuatro fuentes (LFO 1, LFO 2, ENV 2, VEL) y sus 8 destinos
	struct Mod {
		std::string forma[4], ritmo[4] ;
		std::string dest[9] ;  // 1..8
		int amt[4][9] = {} ;
		float onda[4][64] = {} ;   // su forma (-1..1), como la dibuja Chancho
	} ;
	// PALANCAS: un renglón (i: cuál mapeo), su circulito (ax: su centro) y sus
	// dos valores (desde: lo, lw; hasta: hi, hw), en coordenadas de 640 x 448
	struct PalRow { int x = 0, y = 0, w = 0, h = 0, i = 0, ax = 0, lo = 0, lw = 0, hi = 0, hw = 0 ; std::string name ; } ;
	struct Panels {
		int count = 0, cur = -1 ;
		std::vector<std::vector<PalRow>> pal ;
		std::vector<std::vector<uint32_t>> px ;
		std::vector<std::vector<Box>> boxes ;
		std::vector<std::vector<Pad>> pads ;
		std::vector<std::vector<Env>> envs ;
		std::vector<std::vector<Filt>> filts ;
		struct ModGeom { int X = 0, Y = 0, W = 0, H = 0, nw = 0, hh = 0, cw = 0, y0 = 0, rh = 0 ; bool ok = false ; } ;
		std::vector<ModGeom> modGeom ;   // (en el dibujo de MOD)
		std::vector<int> kind ;   // 5 MOD, 6 PALANCAS (los de drawColumn)
		Mod mod ;
		bool synth = false ;
		uint32_t bg = 0xF4F3EF, fg = 0x141414 ;   // los colores del tema (fondo y tinta)
		unsigned serial = 0 ;   // cambia cada vez que se vuelven a dibujar
	} ;
	const int PW = 640, PH = 448, TOP = 32 ;
	// (en el hilo de Chancho) dibujar todos los de esa pista
	void Capture(int track, Panels &out) ;

	// (en el hilo de Chancho) le cargaron otro sonido a esa pista: que se vea
	void Refresh(int track) ;
	// (en el hilo de Chancho) el cursor al dibujo k de esa pista (un clic)
	void GoDrawing(int track, int k) ;

	// (en el hilo de Chancho) lo que hace el mouse del plugin
	// como A + flecha en la caja id del dibujo k (mask: EPBM_*), n veces
	void Nudge(int track, int k, uint32_t id, int mask, int n) ;
	void SetModAmount(int track, int src, int dest, int amt) ;
	void StepMod(int track, int src, bool rate, int d) ;   // la forma o el ritmo de una fuente
	void ModSelect(int track, int k, int src, int dest) ;
	void SetTheme(const std::string &name) ;   // un tema de Documentos/Chancho/temas (como en Proyecto)
	std::string Theme() ;   // en MOD: qué fuente (y destino) editan las cajas
	void SetVar(int track, uint32_t id, int v) ;   // (con el rango de su caja)
	int GetVar(int track, uint32_t id) ;
	void ResetVar(int track, uint32_t id) ;   // a su valor por defecto (como B + A en la consola)
	// una palanca (eje 0 izq X, 1 izq Y, 2 der X, 3 der Y) a la caja id; false si ya mueve 3
	bool AddStick(int track, int axis, uint32_t id) ;
	// (en el hilo de Chancho) PALANCAS, en el dibujo k: elegir el renglón i (sus
	// cajas abajo), su eje al siguiente (-1: esa palanca ya mueve 3), el desde /
	// hasta del elegido al extremo, invertirlo, quitar el renglón i
	void PalSelect(int track, int k, int i) ;
	int PalAxis(int track, int k, int i) ;
	void PalEdge(int track, int k, bool hi) ;
	void PalInvert(int track, int k) ;
	void PalRemove(int track, int k, int i) ;
	int PalBox(uint32_t id) ;   // 0 EJE, 1 DESDE, 2 HASTA, 3 INVIERTE (-1: otra caja)

	// una palanca empujada con el mouse (eje 0..3, -1..1; 0 la suelta), en esa pista
	void Stick(int track, int axis, float v) ;
	float StickNow(int axis) ;
	int StickMode() ;   // 0 regresan, 1 se quedan (como en Proyecto)
	// las variables que ve Live (ids de Chancho), todas a la vez
	void GetVars(int track, const std::vector<uint32_t> &ids, std::vector<int> &out) ;
	// los parámetros que Live puede automatizar: los mismos que se automatizan
	// en Chancho (InstrumentView::automatable) que tiene el sinte, más las 4
	// palancas (id 0, axis 0..3). Nombres fijos: las macros son "Macro 1..3"
	struct LiveParam { uint32_t id ; int axis ; const char *key, *name, *unit ; int min, max ; bool log ; } ;
	const std::vector<LiveParam> &LiveParams() ;
	// (en el hilo de Chancho) cómo se llaman ahora las 3 macros del motor de esa pista (y cuál es el motor)
	int MacroNames(int track, std::string out[3]) ;

	// las teclas de la ventana, como las del teclado en Chancho
	void Key(const char *sdlName, bool down) ;
	void Poke() ;   // que Chancho mire su cola ya
}

#endif
