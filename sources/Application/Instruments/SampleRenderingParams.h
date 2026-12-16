
#ifndef _SAMPLE_RENDER_PARAMS_H_
#define _SAMPLE_RENDER_PARAMS_H_

#include "Foundation/Types/Types.h"
#include "SRPUpdaters.h"
#include <vector>

enum FeedbackMode {
	FB_NONE,
	FB_ADD,
	FB_SUB
} ;

struct renderParams {

	void *sampleBuffer_ ; // wavdata
	int channelCount_ ;

	int krateCount_ ;   // K-rate counter
    float position_;    // Position in the sample stream
    int rendFirst_;     // position of the first sample (can be either start or loop depending on the mode)
    int rendLoopStart_ ;// Loop start position
    int rendLoopEnd_ ;  // Loop end position
    
	fixed baseSpeed_ ;  // The base speed with respect to current note
    fixed speed_ ;      // speed at which we currently travel the stream
    // trk2als: últimos valores del instrumento aplicados a esta voz, para que
    // los cambios en la pantalla del instrumento suenen mientras la voz suena
    int liveVol_, livePan_, liveCut_, liveRes_, liveCrush_, liveDrive_ ;
    int liveDs_, liveAtt_, liveFbTun_, liveFbMix_ ;
    bool forceSync_ ;   // trk2als: esta voz toca en looper sync porque es una pista de audio
    float syncTickSamples_ ; // trk2als: duración del tick con la que se calculó el looper sync (0 = no aplica)
    bool complexPrimed_ ;    // trk2als: el time-stretch de esta voz ya arrancó
    double beatPos_ ;
    bool beatEnded_ ;        // trk2als: beats en el Sampler sin loop: llegó al final        // trk2als: warp beats: dónde va la rejilla (cuadros del sample, con fracción)
    int complexPos_ ;        // trk2als: siguiente cuadro del sample que se le da al time-stretch
    double complexAcc_ ;
    int complexFirst_ ;      // trk2als: primer cuadro que se le dio al time-stretch     // trk2als: fracción de cuadro pendiente
    int complexLatency_ ;    // trk2als: cuadros que el time-stretch va adelantado
    int warpMode_ ;          // trk2als: warp con el que suena la voz (el cambio espera al inicio del loop)
    bool justWrapped_ ;      // trk2als: el loop acaba de volver al principio
    void *warpCache_ ;       // trk2als: complex ya estirado que lee esta voz (WarpCache), o 0
    int cacheIdx_ ;          // trk2als: cuadro de salida siguiente en warpCache_
    double cacheFrac_ ;      // trk2als: fracción (leyendo el pre-render a otra velocidad)
    // trk2als: el pre-render de otro tempo sin cambiar el tono (loops tonales):
    // dos granos que se cruzan, cada uno a velocidad 1 (WSOLA)
    void *olaCache_ ;        // el pre-render de los granos (0 = empezar de nuevo)
    int olaT_ ;              // edad del grano nuevo (0..OLA_H)
    double olaNew_, olaOld_ ;   // dónde empezó cada grano en el pre-render
    double warpReqSpeed_ ;   // trk2als: el tempo nuevo se pide cuando se queda quieto
    unsigned long warpReqAt_ ;
    // trk2als: clip de audio en complex que espera su pre-render en silencio
    // (sin estirar en tiempo real) y entra en un 1, en fase
    bool warpFresh_ ;        // todavía no ha sonado nada en complex
    int warpWaited_ ;        // cuadros de salida esperados
    unsigned long warpWaitSince_ ;
    int warpFadeIn_ ;        // cuadros de entrada suave que faltan
    // trk2als: sampler estilo Simpler (pistas MIDI)
    bool simpler_ ;          // la voz usa los parámetros del Sampler
    int simplerLoop_ ;       // loop mode efectivo (ONESHOT o LOOP)
    int filterMix_ ;         // tipo de filtro (lp/bp/hp como mezcla de LGPT)
    int envStage_ ;          // 0 ataque, 1 decay, 2 sustain, 3 release, 4 fin
    float envLevel_ ;        // 0..1
    float envReleaseFrom_ ;  // nivel al soltar
    int envClock_ ;          // muestras dentro de la etapa
    bool gate_ ;             // false: la nota suena completa aunque se suelte
    float synthNote_ ;       // trk2als: sinte: la nota (con transposición y desafinación)
    bool synthTrig_ ;        // sinte: nota nueva, hay que dispararlo
    bool acidSlide_ ;        // trk2als: acid: la nota nueva se encimó con la anterior (se desliza)
    bool acidHeld_ ;         // trk2als: acid: la 303 tiene la nota (falta soltarla)
    int acidDelay_ ;         // trk2als: acid: muestras que faltan para disparar la nota (nudge), con la anterior sonando
    int acidRampLeft_ ;      // trk2als: acid: la envolvente sube al nivel entero en rampa (muestras que faltan)
    float acidRampFrom_ ;    // ... desde este nivel
    float modEnvMs_ ;        // trk2als: MOD: ms desde que empezó la nota (ENV 2)
    float modVel_ ;          // la velocity de la nota (0..1)
    float modMacro_[3] ;     // lo que se les suma a las macros (0..1)
    float modNote_ ;         // semitonos
    float liveBendF_ ;       // trk2als: rueda / vibrato del teclado ya aplicados a la velocidad (1 = nada)
    float modCut_ ;          // octavas
    float modRes_ ;          // resonancia (0..1)
    float modPan_ ;          // -1..1
    float modGain_, modGainPrev_ ; // volumen (0..1), con su rampa por bloque
    bool modFilt_ ;          // algo mueve el corte o la resonancia: el filtro no se apaga
    unsigned long stopSlice_, stopMs_ ;   // trk2als: cuándo se soltó (la primera vez desde que empezó)
    int stopsSinceStart_ ;   // trk2als: cuántas veces se soltó la nota desde que empezó (glide: solo si seguía apretada)
    bool auditionTail_ ;     // trk2als: escucha del final (fade out): sin el fade in
    fixed glideFrom_ ;       // velocidad de la nota anterior
    int glideLeft_, glideLen_ ; // muestras de glide que faltan / totales
    int declickIn_ ;         // trk2als: clip de audio: muestras del fade de entrada (-1 = no)
    int declickOut_, declickOutLen_ ; // fade de salida en curso
    int declickDelay_ ;      // trk2als: muestras antes de que empiece ese fade (el que termina justo en el compás)
    bool audioClip_ ;        // la voz es un clip de audio con 'fade: on'
    float toEnd_ ;           // trk2als: muestras de salida hasta el final de la región, al empezar el bloque
    float chokeMs_ ;         // trk2als: >0 = release corto (STOP 10 ms, nota cortada 4 ms)
    float padDecay_ ;        // trk2als: kit: largo del golpe en muestras (0 = completo)
    int padClock_ ;          // muestras desde que empezó el golpe
    int padChoke_ ;          // grupo de choke del pad (0 = ninguno)
    int startDelay_ ;        // trk2als: muestras de silencio antes de empezar (subdivisiones exactas)
    float svfIc1_[2], svfIc2_[2] ; // trk2als: estado del filtro del Sampler
    float svfG_, svfK_ ;     // coeficientes del bloque
    float svfHzS_ ;          // el corte suavizado (0: tomar el de la nota)
    float svfHz_, svfSt_ ;   // corte base (con key tracking) y semitonos de la envolvente
    int svfType_ ;
    int svfCur_, svfPrev_ ;  // lo que suena y lo de antes (0 LP, 1 BP, 2 HP, 3 sin filtro; -1 nota nueva)
    int svfXf_ ;             // muestras que faltan del fundido entre los dos (sin click)
    int fenvStage_ ;         // trk2als: envolvente del filtro (0..4 como la de volumen)
    float fenvLevel_, fenvReleaseFrom_ ;
    int fenvClock_ ;           // 0 LP, 1 BP, 2 HP; -1 sin filtro            // trk2als: STOP: release corto
    int warpEngine_ ;        // trk2als: 0 = complex (SoundTouch), 1 = tonos
    int sWarp_ ;             // trk2als: warp del Sampler con el que arrancó la nota
    float warpTranspose_ ;   // trk2als: transposición del time-stretch (factor)
    float glideFromT_ ;      // trk2als: transposición de la que parte el glide con warp
    int sLive_[5] ;          // últimos valores aplicados (vol, pan, tipo, freq, res)
	fixed baseVolume_ ;  // Base volume the instrument was triggered with
	fixed volume_ ;     // Current volume
	bool reverse_ ;     // true if we we go backwards in stream

	bool retrig_ ;       // true if we're retriggering
	int retrigLoop_ ;   // number of ticks before retrig
	int retrigCount_ ;  // current tick countdown before retrig
	int retrigOffset_ ; // offset in ticks after retrig
    int printFx_;       // Impulse response-based printable reverb

    bool finished_; // the instrument has cut off

    fixed baseFCut_;
    fixed baseFRes_ ;

	fixed cutoff_ ; // filter cutoff
	fixed reso_ ;   // filter reso

	fixed baseFbTun_ ;
	fixed baseFbMix_ ;

	fixed fbTun_ ;
	fixed fbMix_ ;
	
	int feedbackIn_ ;  // Position in ring buffer where start of feedback is
	int feedbackOut_ ; // Position in ring buffer where we 'pick' the samples
	FeedbackMode feedbackMode_ ;
	unsigned char crush_ ; // crush
	unsigned char drive_ ; // crush drive
	fixed attenuate_ ; // filter attenuate

	unsigned char downsample_ ; // downsampling

	fixed basePan_ ; // panning
	fixed pan_ ;

	std::vector<I_SRPUpdater *> updaters_ ;
	std::vector<I_SRPUpdater *> activeUpdaters_ ;

	VolumeRamp volumeRamp_ ;
	Panner panner_ ;
	FCRamp cutRamp_ ;
	FRRamp resRamp_ ;
	FBMixRamp fbMixRamp_ ;
	FBTunRamp fbTunRamp_ ;
	LinSpeedRamp speedRamp_ ;
	LogSpeedRamp legato_ ;
	LogSpeedRamp pfin_ ;
	Arp arp_ ;

	bool couldClick_ ;

	char midiNote_ ;  // Current midi note
} ;
#endif
