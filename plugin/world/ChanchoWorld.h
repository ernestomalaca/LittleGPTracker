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
	struct Panels {
		int count = 0, cur = -1 ;
		std::vector<std::vector<uint32_t>> px ;
		unsigned serial = 0 ;   // cambia cada vez que se vuelven a dibujar
	} ;
	const int PW = 640, PH = 448, TOP = 32 ;
	// (en el hilo de Chancho) dibujar todos los de esa pista
	void Capture(int track, Panels &out) ;

	// (en el hilo de Chancho) le cargaron otro sonido a esa pista: que se vea
	void Refresh(int track) ;
	// (en el hilo de Chancho) el cursor al dibujo k de esa pista (un clic)
	void GoDrawing(int track, int k) ;

	// las teclas de la ventana, como las del teclado en Chancho
	void Key(const char *sdlName, bool down) ;
	void Poke() ;   // que Chancho mire su cola ya
}

#endif
