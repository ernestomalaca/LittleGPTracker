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
	// proyecto nuevo / borrar pista: las colas y estados, desde limpio
	static void Reset(int chain) ;
	// lo que pasa ahora (para la pantalla): el pico que salió de ese lugar
	// desde la última vez (0..1) y cuánto agacha / limita (dB, positivo)
	static void Meter(int chain,int slot,float &peak,float &reduceDb) ;

	// automatización: las curvas de los clips mueven una perilla mientras
	// suenan (sin tocar lo guardado en el Mixer; al quitarla vuelve a eso)
	static unsigned int ParamId(int slot,int p) ;            // la FourCC de la perilla
	static bool IsParamId(unsigned int id,int &slot,int &p) ;
	static void SetAuto(int chain,int slot,int p,int v) ;
	static void ClearAuto(int chain,int slot,int p) ;
	static bool GetAuto(int chain,int slot,int p,int &v) ;
	static int Value(int chain,int slot,int p) ;             // lo que suena
} ;

#endif
