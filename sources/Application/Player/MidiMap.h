#ifndef _MIDI_MAP_H_
#define _MIDI_MAP_H_

#include <string>

// trk2als: el controlador MIDI para navegar y grabar (Proyecto > Tempo y
// MIDI > Controlador): cada acción se aprende tocando el control (una
// perilla, un botón, un pad o un fader). Vale para todos los proyectos
// (config.xml, MIDIMAP)
class MidiMap {
public:
	// trk2als (16 dic): como Ableton Note, lo de tocar en vivo y nada de
	// navegar: 8 botones y 8 perillas. config.xml guarda en este orden
	enum Action {
		START, STOP, REC, CAPTURE, CLEARCAP, QUANT, UNDO, REDO,   // botones
		PAD0, PAD1, PAD2, PAD3,     // perillas: los pads XY (como las palancas)
		VOL, SEND1, SEND2, FX1,     // perillas: la pista del cursor
		COUNT,
		BUTTONS = 8                 // (los primeros 8 son botones: la columna izquierda)
	} ;
	// en la pantalla: botones a la izquierda, perillas a la derecha
	static int Order(int row) ;   // la acción de ese renglón
	static int RowOf(int action) ;
	static const char *Name(int a) ;
	static bool IsKnob(int) { return false ; }   // (perillas de un paso: ya no hay)
	static bool IsFader(int a) { return a>=PAD0 && a<=FX1 ; }   // valor de 0 a 127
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
