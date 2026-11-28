#include "PlaitsVoice.h"
#include <string.h>
#include <math.h>
#include "plaits/dsp/voice.h"

class PlaitsVoiceImpl {
public:
	plaits::Voice voice ;
	char ram[16384] ;
	int engine ;
	int trig ;      // bloques que le quedan al pulso de disparo
} ;

static const char *names[PlaitsVoice::ENGINES]={
	"analogo","filtro","fase","plegado","fm","formante","armonico","tabla",
	"acordes","enjambre","cuerdas","chip","ruido","particulas","pulsada","campana"
} ;
// el motor de Plaits de cada uno (fuera: 2..4 FM de 6 operadores, 5 terreno,
// 15 voz, 21..23 bombo, tarola y hi-hat)
static const int plaitsEngine[PlaitsVoice::ENGINES]={
	8,0,1,9,10,11,12,13,
	14,16,6,7,17,18,19,20
} ;

const char *PlaitsVoice::EngineName(int i) {
	if (i<0) i=0 ;
	if (i>=ENGINES) i=ENGINES-1 ;
	return names[i] ;
}

// analogo: ARMONIA va en 11 pasos (-5..+5): el segundo oscilador al unísono,
// en coro, a la quinta, a la octava, a la octava y quinta o a dos octavas
// (abajo, lo mismo hacia abajo). En Plaits es un barrido de ±24 semitonos
// donde casi todo cae entre intervalos
int PlaitsVoice::AnalogStep(float harmonics) {
	float x=(harmonics*100.0f-50.0f)/10.0f ;
	int k=int(x<0?x-0.5f:x+0.5f) ;
	if (k<-5) k=-5 ;
	if (k>5) k=5 ;
	return k ;
}

const char *PlaitsVoice::AnalogStepName(int k) {
	static const char *n[6]={"unisono","coro","quinta","octava","oct+5a","2 oct"} ;
	if (k<0) k=-k ;
	if (k>5) k=5 ;
	return n[k] ;
}

float PlaitsVoice::AnalogHarmonics(float harmonics) {
	int k=AnalogStep(harmonics) ;
	int a=k<0?-k:k ;
	// la tabla de Plaits es 0, 7, 12, 19, 24 semitonos: el paso i cae justo
	// en su intervalo; el coro, un poquito por encima del unísono (~0.1 st)
	float d=(a==0)?0.0f:(a==1)?0.157f/3.9999f:(a==5)?1.0f:(float(a-1)+1e-4f)/3.9999f ;
	if (k<0) d=-d ;
	return (d+1.025f)/2.05f ;
}

// analogo: en Plaits, la mitad de arriba de TIMBRE es "hard sync" del
// cuadrado hasta 4 octavas (+48 st): un chillido que casi nunca sirve. Aquí
// los primeros 70 son el ancho del pulso (lo de abajo de Plaits) y los
// últimos 30 un sync suave, hasta una octava
float PlaitsVoice::AnalogTimbre(float t) {
	if (t<0) t=0 ;
	if (t>1) t=1 ;
	if (t<=0.7f) return t/0.7f*0.5f ;
	float u=(t-0.7f)/0.3f ;            // 0..1 -> sync de 0 a 12 st
	return 0.5f+sqrtf(u)*0.25f ;       // (Plaits: sync = (p-0.5)^2 * 192 st)
}

PlaitsVoice::PlaitsVoice() {
	impl_=new PlaitsVoiceImpl ;
	stmlib::BufferAllocator alloc(impl_->ram,sizeof(impl_->ram)) ;
	impl_->voice.Init(&alloc) ;
	impl_->engine=-1 ;
	impl_->trig=0 ;
}

PlaitsVoice::~PlaitsVoice() { delete impl_ ; }

void PlaitsVoice::Trigger() { impl_->trig=-1 ; }   // (-1: primero un bloque en bajo, para que vea el flanco)

void PlaitsVoice::Render(float note,int engine,float harmonics,float timbre,float morph,
                         short *out,int frames,int stride) {
	if (engine<0) engine=0 ;
	if (engine>=ENGINES) engine=ENGINES-1 ;
	plaits::Patch p ;
	memset(&p,0,sizeof(p)) ;
	if (engine==0) {
		harmonics=AnalogHarmonics(harmonics) ;
		timbre=AnalogTimbre(timbre) ;
	}
	p.note=note ;
	p.harmonics=harmonics ;
	p.timbre=timbre ;
	p.morph=morph ;
	p.engine=plaitsEngine[engine] ;
	p.decay=0.5f ;
	p.lpg_colour=0.5f ;
	plaits::Modulations m ;
	memset(&m,0,sizeof(m)) ;
	m.trigger_patched=true ;   // los de golpe esperan su disparo
	m.level_patched=true ;     // el volumen lo pone la envolvente de Chancho
	m.level=1.0f ;
	plaits::Voice::Frame fr[plaits::kMaxBlockSize] ;
	while (frames>0) {
		int n=frames>12?12:frames ;
		if (impl_->trig<0) { m.trigger=0.0f ; impl_->trig=40 ; }
		else if (impl_->trig>0) { m.trigger=1.0f ; impl_->trig-- ; }
		else m.trigger=0.0f ;
		impl_->voice.Render(p,m,fr,n) ;
		for (int i=0;i<n;i++) { *out=fr[i].out ; out+=stride ; }
		frames-=n ;
	}
}
