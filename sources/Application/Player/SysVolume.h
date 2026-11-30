#ifndef _SYS_VOLUME_H_
#define _SYS_VOLUME_H_

// trk2als: el volumen de la consola. Chancho toca directo en la tarjeta
// (plughw, para que no haya clicks), así que el "Master" del sistema, que es
// lo que mueven los botones de volumen, no le llega. Aquí los botones mueven
// el "DAC" de la tarjeta (lo que sí suena), en 20 pasos de ~2.5 dB.
class SysVolume {
public:
	enum { LEVELS = 20 } ;
	static void Start() ;           // escucha los botones de volumen (Linux)
	static void Step(int d) ;       // +1 / -1 (también las teclas de volumen de SDL)
	static bool HasKeys() ;         // ya escucha los botones él mismo
	// para avisar en pantalla: true si cambió desde la última vez; el nivel 0..LEVELS
	static bool Changed(int &level) ;
} ;

#endif
