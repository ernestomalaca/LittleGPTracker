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
	void Trigger() ;   // nota nueva: los motores de golpe (cuerda, campana, tambores) se excitan
	void SetGate(bool g) ;    // la nota sigue apretada (el dx sostiene sus operadores)
	// COLOR 0..1 y la envolvente de volumen de ahora (0..1): cierra el brillo con ella
	void SetColor(float color,float env) ;
	void SetDxPatch(int idx) ;   // dx: cuál de los 96 (su primera macro es FUERZA)
	void SetDxDetune(float cents) ;   // dx: DESAFINA (dos voces, la mitad arriba y la mitad abajo)
	// nota: en semitonos MIDI (60 = C3 de Chancho), con decimales. Macros 0..1.
	// Deja 'frames' samples mono de 16 bits en out (uno cada 'stride')
	void Render(float note,int engine,float harmonics,float timbre,float morph,
	            short *out,int frames,int stride) ;
	enum { ENGINES=18, ACID=17 } ;   // trk2als: acid = la 303 (AcidVoice, no Plaits)
	static const char *EngineName(int i) ;
	// el nombre de la macro 0 (ARMONIA), 1 (TIMBRE) o 2 (MORPH) en ese motor
	static const char *MacroName(int engine,int which) ;
	// los que se ofrecen (L / R los recorren en su orden)
	static bool Offered(int engine) ;
	static const char *ChipShapeName(int v) ;   // chip: "12%", "25%", "50%", "tri"
	static int NextEngine(int engine,int dir) ;
	// analogo: ARMONIA es la desafinación entre los dos osciladores (0..50 ct)
	static float AnalogHarmonics(float harmonics) ;
	static float AnalogTimbre(float timbre) ;   // sin el sync de 4 octavas
	// dx: el nombre de un patch (0..95)
	static const char *DxPatchName(int idx) ;
private:
	PlaitsVoiceImpl *impl_ ;
} ;

#endif
