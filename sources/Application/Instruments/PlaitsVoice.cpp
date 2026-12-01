#include "PlaitsVoice.h"
#include <string.h>
#include <math.h>
#include "plaits/dsp/voice.h"
#include "plaits/resources.h"

class PlaitsVoiceImpl {
public:
	plaits::Voice voice ;
	char ram[16384] ;
	int engine ;
	int trig ;      // bloques que le quedan al pulso de disparo
	bool gate ;     // la nota sigue apretada (dx: sus operadores sostienen)
	float color ;   // COLOR: cuánto cierra el brillo la envolvente (0 nada)
	float env ;     // la envolvente de volumen ahora (0..1)
	float lp1, lp2, gSm ;   // el filtro del COLOR (dos polos) y su envolvente suavizada
	short left[12] ;        // lo que sobró del último bloque de 12
	int leftN, leftPos ;
	int dxPatch ;           // dx: cuál de los 96
	float dxDet ;           // dx: DESAFINA, en cents (0: una sola voz)
	struct Second { plaits::Voice voice ; char ram[16384] ; } *second ;   // dx: la otra voz, al primer uso
} ;

static const char *names[PlaitsVoice::ENGINES]={
	"analogo","filtro","fase","plegado","fm","formante","armonico","tabla",
	"acordes","enjambre","cuerdas","chip","ruido","particulas","pulsada","campana",
	"dx","acid"
} ;
// el motor de Plaits de cada uno (fuera: 2..4 FM de 6 operadores, 5 terreno,
// 15 voz, 21..23 bombo, tarola y hi-hat)
static const int plaitsEngine[PlaitsVoice::ENGINES]={
	8,0,1,9,10,11,12,13,
	14,16,6,7,17,18,19,20,
	2,    // dx: los tres bancos de 32 (2, 3 y 4) según el patch
	8     // acid: no es de Plaits (AcidVoice); esto nunca suena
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
	{"FUERZA","BRILLO","TIEMPO"},       // dx: qué tan fuerte se toca (la velocidad del DX7), el nivel de sus moduladores, el tiempo de sus envolventes (el patch, en el navegador)
	{"CORTE","RESO","ENV"},             // acid: la 303 (DECAY, ACENTO, SLIDE y ONDA abajo)
} ;

// trk2als: los motores que se ofrecen, en el orden de L / R (la purga: fuera
// filtro, plegado, acordes, enjambre, ruido, particulas, campana, armonico y
// formante y tabla). El número
// guardado en el proyecto sigue siendo el de siempre: un proyecto viejo con
// un motor que se fue sigue sonando igual hasta que se cambie
// (el dx no: es un sinte aparte, sus 96 sonidos están en el navegador)
static const int offered[]={0,17,11,2,4,10,14} ;   // (17: acid, la 303)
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

// dx: los 96 patches (tres bancos de 32 del DX7, como vienen en Plaits): su
// nombre está en el propio patch (10 letras al final de cada uno)
// (los nombres limpios, los mismos de las carpetas del navegador)
static const char *dxNames[96]={
	"solid bass", "mooger low", "leader tape", "morhol tb1", "bass 3", "bill bass",
	"bass 1", "elec bass", "s.bas 27.7", "resonances", "syn-bass 2", "prc synth 1",
	"croma 2", "analog 4", "analog a", "analog 6", "cs 80", "insert 1",
	"spiral", "dx-trott", "gashaus", "ring ding", "papagayo", "wineglass",
	"amytal", "fairlight", "ppg vol.1", "ppg vol.2", "fairlight 3", "vocoder 2",
	"sequence", "bounce 4", "e.piano 1", "fender 1", "wintrhodes", "rs-ep c",
	"mark iii", "clav-e.pno", "syn-clav", "clavinet", "piano 5", "grd piano 1",
	"steinway", "guit acous", "sitar", "koto", "harpsich 1", "clav 3",
	"xylophone", "marimba", "vibe 1", "glokenspl", "bell c", "bells",
	"tub bells", "gong 2", "kettle 6", "mid drm 3", "ori drum 1", "wood 6",
	"latn drm 4", "cimbal", "syndm 25.8", "b.drm-snar", "click 124", "hammond 1",
	"e.organ 3", "60-s organ", "optic 28", "pipes 1", "pipes 3", "pipes 2",
	"jx-33-p", "soundtrack", "ice pad 2", "m1 pads", "carlos 2", "soft touch",
	"planets", "cirrus", "entrix", "mal poly", "textures 6", "etherial 5a",
	"airy", "boron a", "vangelis 1", "strings c", "strings 3", "strings 2",
	"strings 7", "full strings", "syn-orch", "brass 1", "brass 6 bc", "br trumpet"
} ;

const char *PlaitsVoice::DxPatchName(int idx) {
	if (idx<0) idx=0 ;
	if (idx>95) idx=95 ;
	return dxNames[idx] ;
}

PlaitsVoice::PlaitsVoice() {
	impl_=new PlaitsVoiceImpl ;
	stmlib::BufferAllocator alloc(impl_->ram,sizeof(impl_->ram)) ;
	impl_->voice.Init(&alloc) ;
	impl_->engine=-1 ;
	impl_->trig=0 ;
	impl_->gate=false ;
	impl_->color=0 ; impl_->env=1 ;
	impl_->lp1=impl_->lp2=0 ; impl_->gSm=1 ;
	impl_->leftN=impl_->leftPos=0 ;
	impl_->dxPatch=0 ;
	impl_->dxDet=0 ;
	impl_->second=0 ;
}

PlaitsVoice::~PlaitsVoice() { delete impl_->second ; delete impl_ ; }

void PlaitsVoice::SetDxDetune(float cents) { impl_->dxDet=cents<0?0:cents ; }

void PlaitsVoice::SetGate(bool g) { impl_->gate=g ; }
void PlaitsVoice::SetColor(float color,float env) {
	impl_->color=color<0?0:(color>1?1:color) ;
	impl_->env=env ;
}

void PlaitsVoice::SetDxPatch(int idx) { impl_->dxPatch=idx<0?0:(idx>95?95:idx) ; }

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
	int pe=plaitsEngine[engine] ;
	float level=1.0f ;
	if (engine==16) {   // dx: el patch dice el banco y el lugar en él
		int idx=impl_->dxPatch ;
		pe=2+idx/32 ;
		// FUERZA: la velocidad de la nota (de 0.2 a 0.99). Plaits la saca del
		// nivel comprimido (1.3 L / (0.3 + L)); aquí al revés
		float acc=0.2f+0.79f*(harmonics<0?0:(harmonics>1?1:harmonics)) ;
		level=0.3f*acc/(1.3f-acc) ;
		harmonics=(float(idx%32)+0.5f)/32.0f/1.02f ;   // (Plaits lo escala por 1.02)
	}
	p.note=note ;
	p.harmonics=harmonics ;
	p.timbre=timbre ;
	p.morph=morph ;
	p.engine=pe ;
	p.decay=0.5f ;
	p.lpg_colour=0.5f ;
	plaits::Modulations m ;
	memset(&m,0,sizeof(m)) ;
	m.trigger_patched=true ;   // los de golpe esperan su disparo
	m.level_patched=true ;     // el volumen lo pone la envolvente de Chancho
	m.level=level ;
	plaits::Voice::Frame fr[plaits::kMaxBlockSize] ;
	// COLOR (como el low pass gate de Plaits): la envolvente de volumen
	// también cierra el brillo, con un pasabajos de dos polos que va de 20 kHz
	// (envolvente arriba) a ~100 Hz (abajo); COLOR dice cuánto
	const float sr=44100.0f ;
	bool colored=impl_->color>0.001f ;
	// siempre en bloques de 12 (lo que sobra del último se guarda para la
	// siguiente vez): el dx reparte el trabajo entre bloques del mismo tamaño
	// y con un bloque más corto al final de cada búfer sonaba raro
	while (frames>0) {
		if (impl_->leftN>0) {   // lo que sobró del bloque anterior
			int k=impl_->leftN<frames?impl_->leftN:frames ;
			for (int i=0;i<k;i++) { *out=impl_->left[impl_->leftPos++] ; out+=stride ; }
			impl_->leftN-=k ;
			frames-=k ;
			continue ;
		}
		const int n=12 ;
		if (impl_->trig<0) { m.trigger=0.0f ; impl_->trig=40 ; }
		else if (impl_->trig>0) { m.trigger=1.0f ; impl_->trig-- ; }
		else m.trigger=(engine==16 && impl_->gate)?1.0f:0.0f ;   // dx: sostiene mientras la nota sigue
		// dx con DESAFINA: una segunda voz, la mitad arriba y la mitad abajo
		// (lo que cuesta el dx, al doble)
		bool two=(engine==16 && impl_->dxDet>0.5f) ;
		p.note=two?note-impl_->dxDet*0.005f:note ;
		impl_->voice.Render(p,m,fr,n) ;
		if (two) {
			if (!impl_->second) {
				impl_->second=new PlaitsVoiceImpl::Second ;
				stmlib::BufferAllocator a2(impl_->second->ram,sizeof(impl_->second->ram)) ;
				impl_->second->voice.Init(&a2) ;
			}
			plaits::Patch p2=p ;
			p2.note=note+impl_->dxDet*0.005f ;
			plaits::Voice::Frame f2[plaits::kMaxBlockSize] ;
			impl_->second->voice.Render(p2,m,f2,n) ;
			for (int i=0;i<n;i++) fr[i].out=short((int(fr[i].out)+int(f2[i].out))/2) ;
		}
		short blk[12] ;
		if (colored) {
			impl_->gSm+=(impl_->env-impl_->gSm)*0.25f ;
			float g=impl_->gSm<0?0:(impl_->gSm>1?1:impl_->gSm) ;
			float fEnv=100.0f*powf(200.0f,g) ;                          // 100 Hz .. 20 kHz
			float fc=powf(20000.0f,1.0f-impl_->color)*powf(fEnv,impl_->color) ;
			float a=1.0f-expf(-6.2831853f*fc/sr) ;
			for (int i=0;i<n;i++) {
				impl_->lp1+=a*(float(fr[i].out)-impl_->lp1) ;
				impl_->lp2+=a*(impl_->lp1-impl_->lp2) ;
				float y=impl_->lp2 ;
				if (y>32767) y=32767 ;
				if (y<-32768) y=-32768 ;
				blk[i]=short(y) ;
			}
		} else {
			for (int i=0;i<n;i++) blk[i]=fr[i].out ;
			impl_->lp1=impl_->lp2=0 ;
		}
		int k=n<frames?n:frames ;
		for (int i=0;i<k;i++) { *out=blk[i] ; out+=stride ; }
		frames-=k ;
		if (k<n) {   // el resto, para la próxima
			for (int i=k;i<n;i++) impl_->left[i-k]=blk[i] ;
			impl_->leftN=n-k ;
			impl_->leftPos=0 ;
		}
	}
}
