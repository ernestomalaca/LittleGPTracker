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

// el nombre de cada macro según el motor (lo que hace en Plaits), en vez de
// ARMONIA / TIMBRE / MORPH para todos. Ocho letras a lo más (caben en la caja)
static const char *macroNames[PlaitsVoice::ENGINES][3]={
	{"DESAFINA","PULSO","FORMA"},       // analogo
	{"RESO","CORTE","FORMA"},           // filtro
	{"RAZON","DISTORS","ASIMETR"},      // fase
	{"FORMA","PLIEGUE","ASIMETR"},      // plegado
	{"RAZON","INDICE","FEEDBACK"},      // fm
	{"RAZON","FORMANTE","ANCHO"},       // formante
	{"PICOS","CENTRO","FORMA"},         // armonico
	{"BANCO","FILA","COLUMNA"},         // tabla
	{"ACORDE","INVERS","ONDA"},         // acordes
	{"DISPERSA","DENSIDAD","GRANO"},    // enjambre
	{"DESAFINA","CORO","ONDA"},         // cuerdas (sin acordes: voces desafinadas)
	{"DESAFINA","BITS","FORMA"},        // chip (sin arpegio: dos voces y crujido)
	{"FILTRO","RELOJ","RESO"},          // ruido
	{"DISPERSA","DENSIDAD","FILTRO"},   // particulas
	{"MATERIAL","BRILLO","DECAY"},      // pulsada
	{"MATERIAL","BRILLO","DECAY"},      // campana
} ;

// trk2als: los motores que se ofrecen, en el orden de L / R (la purga: fuera
// filtro, plegado, acordes, enjambre, ruido, particulas y campana). El número
// guardado en el proyecto sigue siendo el de siempre: un proyecto viejo con
// un motor que se fue sigue sonando igual hasta que se cambie
static const int offered[]={0,11,2,4,7,6,5,10,14} ;
static const int offeredN=int(sizeof(offered)/sizeof(offered[0])) ;

// chip: FORMA en cuatro escalones (como lo hace el motor)
const char *PlaitsVoice::ChipShapeName(int v) {
	static const char *n[4]={"12%","25%","50%","tri"} ;
	int z=int(v/100.0f*0.995f*4.0f) ;
	if (z<0) z=0 ;
	if (z>3) z=3 ;
	return n[z] ;
}

bool PlaitsVoice::Offered(int engine) {
	for (int i=0;i<offeredN;i++) if (offered[i]==engine) return true ;
	return false ;
}

int PlaitsVoice::NextEngine(int engine,int dir) {
	int at=-1 ;
	for (int i=0;i<offeredN;i++) if (offered[i]==engine) at=i ;
	if (at<0) return offered[0] ;   // uno que ya no se ofrece: al primero
	at=(at+dir+offeredN)%offeredN ;
	return offered[at] ;
}

const char *PlaitsVoice::MacroName(int engine,int which) {
	if (engine<0 || engine>=ENGINES || which<0 || which>2) return "" ;
	return macroNames[engine][which] ;
}

static float squash(float x) { return x*x*(3.0f-2.0f*x) ; }

// analogo: ARMONIA (DESAFINA) es cuánto se separan los dos osciladores, de 0
// a 50 cents (la caja va de 0 a 100: medio cent por paso). En Plaits la
// perilla barre ±24 semitonos por quintas y octavas: casi todo inservible
float PlaitsVoice::AnalogHarmonics(float harmonics) {
	if (harmonics<0) harmonics=0 ;
	if (harmonics>1) harmonics=1 ;
	float st=harmonics*0.5f ;              // semitonos
	// Plaits: st = 7 * squash(squash(f)) en el primer tramo: se despeja f
	float target=st/7.0f, lo=0, hi=1 ;
	for (int i=0;i<24;i++) {
		float m=(lo+hi)*0.5f ;
		if (squash(squash(m))<target) lo=m ; else hi=m ;
	}
	float d=((lo+hi)*0.5f)/3.9999f ;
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
	if (engine==14) harmonics*=0.5f ;   // pulsada: MATERIAL solo hasta la mitad (arriba era inservible)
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
