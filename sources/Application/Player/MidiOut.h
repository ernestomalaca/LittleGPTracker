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
	// a quién: los aparatos (máquinas, sintes), la superficie de control
	// (Launchpad: sus luces) o todos (el reloj: el Launchpad parpadea con él)
	enum { TO_DEVICES=0, TO_SURFACE=1, TO_ALL=2 } ;
	// manda 'n' bytes (hasta 400: SysEx de las luces) dentro de 'delaySecs'
	static void Send(const unsigned char *b,int n,double delaySecs,int to=TO_DEVICES) ;
	// a una hora exacta (segundos de NowSec): para el reloj, que va parejo
	static void SendAt(const unsigned char *b,int n,double atSecs,int to=TO_DEVICES) ;
	// trk2als: ¿ese puerto es una superficie de control? (Launchpad MK2: su
	// USB 1235:0069 o su nombre; TRK_LP / TRK_LP_OUT para probar)
	static bool IsSurface(const char *path) ;
	static int SurfaceCount() ;   // cuántos puertos de superficie están abiertos para escribir
	static double NowSec() ;
	// el reloj (24 por negra, Start y Stop) sale? (menú: Tempo y MIDI > Reloj MIDI)
	static bool ClockOn() ;
	static void SetClockOn(bool on) ;
} ;

#endif
