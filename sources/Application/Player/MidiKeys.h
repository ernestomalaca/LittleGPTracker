#ifndef _MIDI_KEYS_H_
#define _MIDI_KEYS_H_

// trk2als: un controlador MIDI por USB (teclado, pads, perillas). Un hilo
// lee los puertos crudos de ALSA (/dev/snd/midiC*D*), sin librerías: los
// abre al conectarlos y los suelta al desconectarlos. Los mensajes van a una
// cola y se le avisa al hilo de la interfaz (como la repetición de botones):
// ahí se tocan, con el mismo cuidado que un botón.
// Los controladores por Bluetooth llegan por el secuenciador de ALSA
// (/dev/snd/seq): el mismo hilo se suscribe a ellos.

#include <string>
#include <vector>

struct MidiKeyEvent {
	unsigned char status, d1, d2 ;   // nota: 0x90 / 0x80 (vel 0 = 0x80); CC: 0xB0
	unsigned char dev ;              // de qué controlador vino (MidiKeys::DevName)
} ;

class MidiKeys {
public:
	static MidiKeys *GetInstance() ;
	void Start() ;                    // arranca el hilo (una vez)
	bool Pop(MidiKeyEvent &e) ;       // lo que llegó, en orden
	// el nombre del controlador (el de ALSA: "Minilab3"), para que el
	// mapeo sepa de cuál vino cada control
	static std::string DevName(int dev) ;
	// trk2als: MIDI in (Proyecto > Tempo y MIDI): solo se escucha a un
	// aparato; lo de los demás (una caja de ritmos que manda notas) se ignora.
	// Se guarda en config.xml (MIDIIN). Sin nada guardado: el primero que se conecte
	static std::string Input() ;
	static void SetInput(const std::string &name) ;   // y lo guarda
	// trk2als: recibir MIDI de: los controladores fijados a una pista. Se
	// escuchan además del MIDI in (cada nota trae de cuál vino)
	static void SetPinned(const std::vector<std::string> &names) ;
	static void Connected(std::vector<std::string> &names) ;   // los que están ahora
	// (cada cuadro) se escogió solo el primero que se conectó: true y su nombre
	static bool TakeAutoPick(std::string &name) ;
	// trk2als: (cada cuadro) se conectó o desconectó algo a media sesión:
	// true y el aviso ("Minilab3 desconectado")
	static bool TakeNotice(std::string &text) ;
	// trk2als: lo que llega de la superficie de control (Launchpad): aparte,
	// sin pasar por MIDI in
	static bool PopSurface(MidiKeyEvent &e) ;
	enum { EVENT_CODE = 0x4D49 } ;
	// en la cola: se desconectó el MIDI in (se callan sus notas)
	enum { GONE = 0xFF } ;    // SDL_USEREVENT: hay MIDI en la cola
	// para el hilo
	void run() ;
private:
	MidiKeys() ;
	void push(unsigned char status, unsigned char d1, unsigned char d2, unsigned char dev) ;
	bool started_ ;
} ;

#endif
