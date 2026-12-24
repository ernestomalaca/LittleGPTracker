#ifndef _SYS_VOLUME_H_
#define _SYS_VOLUME_H_

// trk2als: el volumen de la consola. Chancho toca directo en la tarjeta
// (plughw, para que no haya clicks), así que el "Master" del sistema, que es
// lo que mueven los botones de volumen, no le llega. Aquí los botones mueven
// el "DAC" de la tarjeta (lo que sí suena), en 20 pasos de ~2.5 dB, y
// arriba del máximo, la ganancia de los audífonos.
class SysVolume {
public:
	// LEVELS = el DAC al máximo (100%); arriba de eso, EXTRA pasos de la
	// ganancia de los audífonos (HP Output Gain 1..3)
	// trk2als: la ganancia va fija en HPGAIN; arriba del 100 % solo hay
	// EXTRA = 2 pasos (en +3 la salida se saturaba y tronaba)
	enum { LEVELS = 20, EXTRA = 2, TOP = LEVELS + EXTRA, HPGAIN = 3 } ;
	// escucha los botones de volumen (Linux); 'saved' >= 0: el nivel de la vez pasada
	static void Start(int saved=-1) ;
	static void Step(int d) ;       // +1 / -1 (también las teclas de volumen de SDL)
	static bool HasKeys() ;         // ya escucha los botones él mismo
	// para avisar en pantalla: true si cambió desde la última vez; el nivel 0..LEVELS
	static bool Changed(int &level) ;
} ;

#endif
