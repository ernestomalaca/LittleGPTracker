// trk2als: los efectos de cada pista (y del master): dos lugares en serie.
// instrumento -> FX 1 -> FX 2 -> volumen -> master (y los envíos)
// Los ajustes viven en el Mixer (el modelo, se guardan con el proyecto);
// aquí está el sonido y lo que dice cada perilla.
#ifndef _INSERT_FX_H_
#define _INSERT_FX_H_

#include "Application/Utils/fixed.h"

class InsertFx {
public:
	enum { NONE=0, FILTRO, EQ, SATURA, DUCK, CRUSH, CHORUS, TYPES } ;
	enum { SLOTS=2, PARAMS=6 } ;
	enum { CHAINS=9, MASTER=8 } ;   // las 8 pistas y el master

	// lo de cada tipo (para las cajas)
	static const char *TypeName(int t) ;
	static int ParamCount(int t) ;
	static const char *ParamName(int t,int p) ;
	static int ParamMin(int t,int p) ;
	static int ParamMax(int t,int p) ;
	static int ParamDefault(int t,int p) ;
	static int ParamStep(int t,int p) ;      // con ← →
	static int ParamBigStep(int t,int p) ;   // con ↑ ↓
	static void ParamText(int t,int p,int v,char *b,int size) ;   // "LP 40%", "1.2kHz"...

	// el audio: la cadena de la pista (0..7) o del master (8), en su lugar
	static void Process(int chain,fixed *buffer,int frames) ;
	// el kit: un golpe que manda al sidechain (0..1: qué tanto agacha)
	static void DuckHit(float amount) ;
	// trk2als: hay un pad que dispara el DUCK (si no, cada DUCK comprime su pista, 4:1)
	static void SetDuckSource(bool on) ;
	// trk2als: el sidechain de verdad: la señal del pad del DUCK (lo pone el kit
	// al sonar ese pad; la pista del kit se calcula primero en cada bloque)
	static void SetDuckTrack(int track) ;
	static int KeyBegin(int frames) ;                         // (el master, al empezar el bloque) -> la pista que va primero
	static void KeyAdd(const fixed *buffer,int frames) ;      // (el kit) lo que suena del pad
	static bool DuckSource() ;
	static void SetDuckLabel(const char *pad, const char *track) ;   // (para la pantalla: "KCK", "KIT")
	static const char *DuckPadLabel() ;
	static const char *DuckTrackLabel() ;
	// proyecto nuevo / borrar pista: las colas y estados, desde limpio
	static void Reset(int chain) ;
	// lo que pasa ahora (para la pantalla): el pico que salió de ese lugar
	// desde la última vez (0..1) y cuánto agacha / limita (dB, positivo)
	static void Meter(int chain,int slot,float &peak,float &reduceDb) ;

	// trk2als: para las gráficas de la pantalla FX (solo de la cadena que se
	// está viendo: Watch(-1) al salir y el audio ya no guarda nada)
	enum { BANDS=12 } ;
	static void Watch(int chain) ;
	static float PeakIn(int chain,int slot) ;                // el pico que entró desde la última vez
	static void Spectrum(int slot,float *bands) ;            // 12 barras (0..1) de lo que sale de ese lugar
	static int DuckSeq() ;                                   // cuenta los golpes del sidechain

	// automatización: las curvas de los clips mueven una perilla mientras
	// suenan (sin tocar lo guardado en el Mixer; al quitarla vuelve a eso)
	static unsigned int ParamId(int slot,int p) ;            // la FourCC de la perilla
	static bool IsParamId(unsigned int id,int &slot,int &p) ;
	static void SetAuto(int chain,int slot,int p,int v) ;
	static void ClearAuto(int chain,int slot,int p) ;
	static bool GetAuto(int chain,int slot,int p,int &v) ;
	static int Value(int chain,int slot,int p) ;             // lo que suena (palanca > curva > Mixer)
	static int BaseValue(int chain,int slot,int p) ;         // sin la palanca (curva > Mixer)
	// las palancas (el audio las pone en cada bloque; el instrumento elegido)
	static void SetStick(int chain,int slot,int p,int v) ;
	static void ClearStick(int chain,int slot,int p) ;
	static bool GetStick(int chain,int slot,int p,int &v) ;
	// trk2als: los envíos de la pista también llevan curvas (w: 0 eco, 1 reverb; 0..100)
	static void SetSendAuto(int chain,int w,int v) ;
	static void ClearSendAuto(int chain,int w) ;
	static bool GetSendAuto(int chain,int w,int &v) ;
	static int SendBase(int chain,int w) ;                   // curva > Mixer
	// ¿es de la pista (FX o envío) y no del instrumento?
	static bool IsTrackParam(unsigned int id) ;
} ;

#endif
