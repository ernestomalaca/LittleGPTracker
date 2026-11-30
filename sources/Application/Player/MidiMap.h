#ifndef _MIDI_MAP_H_
#define _MIDI_MAP_H_

#include <string>

// trk2als: el controlador MIDI para navegar y grabar (Proyecto > Tempo y
// MIDI > Controlador): cada acción se aprende tocando el control (una
// perilla, un botón, un pad o un fader). Vale para todos los proyectos
// (config.xml, MIDIMAP)
class MidiMap {
public:
	enum Action {
		REC, STOP, PLAY, CAPTURE,   // botones
		TRACKS, SCENES,             // perillas (de un paso por vez)
		LAUNCH,                     // botón
		PAD0, PAD1, PAD2, PAD3,     // faders: las 4 direcciones de los pads XY (como las palancas)
		METRO,                      // botón (va al final: config.xml guarda en este orden)
		COUNT
	} ;
	// en la pantalla: botones, perillas, faders
	static int Order(int row) ;   // la acción de ese renglón
	static int RowOf(int action) ;
	static const char *Name(int a) ;
	static bool IsKnob(int a) { return a==TRACKS || a==SCENES ; }
	static bool IsFader(int a) { return a>=PAD0 && a<=PAD3 ; }
	// el control asignado, para la pantalla ("CC 28", "nota 36", "" sin nada)
	static std::string Describe(int a) ;
	static int Count() ;          // cuántas acciones tienen control
	static void Clear(int a) ;
	// aprender: el siguiente control que se toque va a esa acción (-1 = cancelar)
	static void Learn(int a) ;
	static int Learning() ;       // la acción que espera su control, o -1
	// lo que llegó del controlador. 0 = no es de nadie (toca notas como
	// siempre); 1 = es de una acción pero no hace nada (soltar un botón);
	// 2 = 'action' con 'value' (botón: 1; perilla: +1 / -1; fader: 0..127);
	// 3 = se aprendió (la pantalla se redibuja)
	static int Handle(unsigned char status,unsigned char d1,unsigned char d2,int &action,int &value) ;
	static void Load() ;
} ;

#endif
