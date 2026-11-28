// trk2als: una voz del sinte de Chancho: Plaits, de Mutable Instruments (MIT).
// 16 motores (de los 24 de Plaits: sin percusiones, FM de 6 operadores, voz
// ni terreno); cada uno se maneja con tres macros (ARMONICOS, TIMBRE, MORPH).
#ifndef _PLAITS_VOICE_H_
#define _PLAITS_VOICE_H_

class PlaitsVoiceImpl ;

class PlaitsVoice {
public:
	PlaitsVoice() ;
	~PlaitsVoice() ;
	void Trigger() ;      // nota nueva: los motores de golpe (cuerda, campana, tambores) se excitan
	// nota: en semitonos MIDI (60 = C3 de Chancho), con decimales. Macros 0..1.
	// Deja 'frames' samples mono de 16 bits en out (uno cada 'stride')
	void Render(float note,int engine,float harmonics,float timbre,float morph,
	            short *out,int frames,int stride) ;
	enum { ENGINES=16 } ;
	static const char *EngineName(int i) ;
	// analogo: ARMONIA en pasos musicales (-5..+5) y el nombre de cada uno
	static int AnalogStep(float harmonics) ;
	static const char *AnalogStepName(int k) ;
	static float AnalogHarmonics(float harmonics) ;
	static float AnalogTimbre(float timbre) ;   // sin el sync de 4 octavas
private:
	PlaitsVoiceImpl *impl_ ;
} ;

#endif
