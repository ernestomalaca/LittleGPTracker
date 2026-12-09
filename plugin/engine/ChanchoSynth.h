#ifndef _CHANCHO_SYNTH_H_
#define _CHANCHO_SYNTH_H_

// trk2als: el sinte de Chancho fuera de Chancho (para el plugin de Live y
// para probarlo en la nube). Es el mismo código de la consola: un
// SampleInstrument tocado por un PlayerChannel, a 44.1 kHz, de a rebanadas
// (1/24 de negra, como el mezclador de Chancho). Lo que cambia es quién lo
// toca: las notas llegan de fuera (el clip de Live) y el audio sale en float.

#include <string>
#include <vector>

class SampleInstrument ;
class PlayerChannel ;

namespace ChanchoEngine {
	// una vez por proceso: root = la carpeta con presets/ (como la de la consola)
	void Boot(const char *root) ;
	const int RATE = 44100 ;
}

class ChanchoSynth {
public:
	ChanchoSynth() ;   // con su propio instrumento y su lugar (sin Chancho alrededor)
	// tocando el instrumento de una pista de Chancho (el plugin con Chancho
	// adentro: ver world/). No es suyo: no lo borra
	ChanchoSynth(SampleInstrument *instr, int slot) ;
	~ChanchoSynth() ;
	bool Ok() const { return slot_ >= 0 ; }   // (hay 8 lugares, como las pistas de Chancho)
	int Slot() const { return slot_ ; }
	SampleInstrument *Instrument() { return instr_ ; }

	// presets: "Sintes/Cumbia sounds/El espanto" (dentro de root/presets)
	bool LoadPreset(const std::string &name) ;
	bool SavePreset(const std::string &name) ;
	// los presets de sinte que hay (con su carpeta: "Sintes/DX/Bajos/Bajo 1")
	static std::vector<std::string> SynthPresets() ;
	// todo el sonido como texto (para guardarlo en el set de Live) y de vuelta
	std::string State() ;
	void SetState(const std::string &s) ;

	void SetTempo(double bpm) ;
	void SetSongBeats(double beats) ;   // dónde va la canción (los LFO a tempo)

	// como el teclado MIDI en Chancho (Player::LiveNoteOn / LiveNoteOff)
	void NoteOn(int note, int velocity) ;
	void NoteOff(int note) ;
	void AllNotesOff() ;

	// n cuadros a 44.1 kHz, L R intercalados, en float (1.0 = lo más que
	// saca la consola). Lo mismo que sale por la pista en Chancho con el
	// fader de la pista y el master a tope
	void Render(float *out, int n) ;

private:
	int slot_ ;
	bool own_ ;   // (el instrumento y el lugar son suyos)
	SampleInstrument *instr_ ;
	PlayerChannel *channel_ ;
	int liveNote_[4] ;
	unsigned long liveAge_[4], liveClock_ ;
	bool started_ ;      // (la primera nota: "instrumento nuevo")
	double sliceOffset_ ;
	double songBeats_ ;   // dónde va la canción (avanza con lo que suena)
	int sliceLeft_ ;
	int *fbuf_ ;
	int fbufLen_ ;
	void startNote(int voice, int note, int vel) ;
} ;

#endif
