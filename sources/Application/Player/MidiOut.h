#ifndef _MIDI_OUT_H_
#define _MIDI_OUT_H_

// trk2als: MIDI hacia afuera (una máquina de ritmos, un sinte): por los
// mismos puertos crudos de ALSA por donde entra el controlador
// (/dev/snd/midiC*D*). Un hilo manda cada mensaje a su hora: el reproductor
// calcula antes de que se oiga, así que lo que sale se retrasa lo mismo que
// tarda el audio en salir por la bocina (las dos cosas suenan juntas)
class MidiOut {
public:
	static void Start() ;   // arranca el hilo (una vez)
	// manda 'n' bytes dentro de 'delaySecs' (a todos los puertos)
	static void Send(const unsigned char *b,int n,double delaySecs) ;
	// a una hora exacta (segundos de NowSec): para el reloj, que va parejo
	static void SendAt(const unsigned char *b,int n,double atSecs) ;
	static double NowSec() ;
	// el reloj (24 por negra, Start y Stop) sale? (menú: Tempo y MIDI > Reloj MIDI)
	static bool ClockOn() ;
	static void SetClockOn(bool on) ;
} ;

#endif
