// trk2als: los efectos de cada pista y del master (ver InsertFx.h).
// FILTRO usa el filtro de estado variable de stmlib (Mutable Instruments,
// MIT); lo demás son piezas chicas hechas aquí (biquads de RBJ para el EQ,
// un saturador con limitador, el ducking por golpes, el crush y un chorus).
#include "InsertFx.h"
#include "Application/Model/Mixer.h"
#include "Foundation/Types/Types.h"
#include "System/System/System.h"
#include "stmlib/dsp/filter.h"
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <vector>
#include <algorithm>

static const float SR=44100.0f ;
static const float K=1.0f/1073741824.0f ;   // fixed (2^30 a tope) -> float (1 a tope)

// --- lo de las perillas -------------------------------------------------------

struct ParamDef { const char *name ; short min, max, def, step, big ; } ;
static const ParamDef DEFS[InsertFx::TYPES][InsertFx::PARAMS]={
	{ {0} },
	// FILTRO: CORTE -100 (pasa bajos) .. 0 (nada) .. +100 (pasa altos)
	{ {"CORTE",-100,100,0,1,10}, {"RESO",0,100,10,1,10} },
	// EQ (como el Channel EQ)
	{ {"GRAVES",-15,15,0,1,3}, {"MEDIOS",-12,12,0,1,3}, {"FREQ",0,100,50,1,10},
	  {"AGUDOS",-15,15,0,1,3}, {"CORTE 80",0,1,0,1,1}, {"SALIDA",-12,6,0,1,3} },
	// SATURA
	{ {"DRIVE",0,100,30,1,10}, {"TONO",0,100,70,1,10}, {"TECHO",-12,0,-1,1,3}, {"MEZCLA",0,100,100,1,10} },
	// DUCK
	// (RATIO: -1 2:1 · 0 4:1 · +1 10:1; así los proyectos de antes quedan en 4:1)
	{ {"TECHO",-40,0,-12,1,3}, {"ATAQUE",0,50,5,1,5}, {"REGRESO",10,1000,150,10,50},
	  {"RATIO",-1,1,0,1,1}, {"MAKEUP",0,12,0,1,3}, {"CLIPPER",0,1,0,1,1} },
	// CRUSH
	{ {"BITS",2,16,8,1,2}, {"MUESTREO",1,44,11,1,5}, {"MEZCLA",0,100,100,1,10} },
	// CHORUS
	{ {"CANTIDAD",0,100,50,1,10}, {"VELOCIDAD",0,100,30,1,10}, {"MEZCLA",0,100,50,1,10} },
} ;

const char *InsertFx::TypeName(int t) {
	static const char *n[TYPES]={"vacío","FILTRO","EQ","SATURA","DUCK","CRUSH","CHORUS"} ;
	return (t>=0 && t<TYPES)?n[t]:"" ;
}

int InsertFx::ParamCount(int t) {
	if (t<=0 || t>=TYPES) return 0 ;
	int n=0 ;
	while (n<PARAMS && DEFS[t][n].name) n++ ;
	return n ;
}
const char *InsertFx::ParamName(int t,int p) { return (p<ParamCount(t))?DEFS[t][p].name:"" ; }
int InsertFx::ParamMin(int t,int p) { return (p<ParamCount(t))?DEFS[t][p].min:0 ; }
int InsertFx::ParamMax(int t,int p) { return (p<ParamCount(t))?DEFS[t][p].max:0 ; }
int InsertFx::ParamDefault(int t,int p) { return (p<ParamCount(t))?DEFS[t][p].def:0 ; }
int InsertFx::ParamStep(int t,int p) { return (p<ParamCount(t))?DEFS[t][p].step:1 ; }
int InsertFx::ParamBigStep(int t,int p) { return (p<ParamCount(t))?DEFS[t][p].big:1 ; }

static float eqMidHz(int v) { return 120.0f*powf(7500.0f/120.0f,v/100.0f) ; }

void InsertFx::ParamText(int t,int p,int v,char *b,int size) {
	if (t==FILTRO && p==0) {
		if (v==0) snprintf(b,size,"off") ;
		else snprintf(b,size,"%s %d%%",v<0?"LP":"HP",v<0?-v:v) ;
	} else if (t==EQ && p==2) {
		float hz=eqMidHz(v) ;
		if (hz>=1000.0f) snprintf(b,size,"%.1fkHz",hz/1000.0f) ;
		else snprintf(b,size,"%dHz",int(hz+0.5f)) ;
	} else if (t==EQ && p==4) snprintf(b,size,"%s",v?"sí":"no") ;
	else if (t==DUCK && p==3) snprintf(b,size,"%d:1",v<0?2:v>0?10:4) ;
	else if (t==DUCK && p==5) snprintf(b,size,"%s",v?"sí":"no") ;
	else if ((t==EQ && p!=2) || (t==SATURA && p==2) || (t==DUCK && (p==0 || p==4))) snprintf(b,size,"%+ddB",v) ;
	else if (t==DUCK) snprintf(b,size,"%dms",v) ;
	else if (t==CRUSH && p==0) snprintf(b,size,"%d",v) ;
	else if (t==CRUSH && p==1) snprintf(b,size,"%dkHz",v) ;
	else snprintf(b,size,"%d%%",v) ;
}

// --- el sonido -----------------------------------------------------------------

struct Biquad {
	float b0,b1,b2,a1,a2 ;
	float t[5] ;      // trk2als: a dónde van (se llega deslizando: un salto de golpe truena)
	bool first ;
	float z1[2],z2[2] ;
	void clear() { z1[0]=z1[1]=z2[0]=z2[1]=0.0f ; first=true ; }
	void flat() { t[0]=1.0f ; t[1]=t[2]=t[3]=t[4]=0.0f ; if (first) snap() ; }
	void snap() { b0=t[0] ; b1=t[1] ; b2=t[2] ; a1=t[3] ; a2=t[4] ; first=false ; }
	void glide() {
		if (first) { snap() ; return ; }
		b0+=(t[0]-b0)*0.3f ; b1+=(t[1]-b1)*0.3f ; b2+=(t[2]-b2)*0.3f ; a1+=(t[3]-a1)*0.3f ; a2+=(t[4]-a2)*0.3f ;
	}
	void set(float B0,float B1,float B2,float A0,float A1,float A2) {
		float i=1.0f/A0 ; t[0]=B0*i ; t[1]=B1*i ; t[2]=B2*i ; t[3]=A1*i ; t[4]=A2*i ;
	}
	inline float run(float x,int c) {
		float y=b0*x+z1[c] ;
		z1[c]=b1*x-a1*y+z2[c] ;
		z2[c]=b2*x-a2*y ;
		return y ;
	}
	void lowShelf(float f,float db) {
		float A=powf(10.0f,db/40.0f), w=2.0f*float(M_PI)*f/SR, cs=cosf(w), al=sinf(w)/2.0f*sqrtf(2.0f), sa=2.0f*sqrtf(A)*al ;
		set(A*((A+1)-(A-1)*cs+sa),2*A*((A-1)-(A+1)*cs),A*((A+1)-(A-1)*cs-sa),(A+1)+(A-1)*cs+sa,-2*((A-1)+(A+1)*cs),(A+1)+(A-1)*cs-sa) ;
	}
	void highShelf(float f,float db) {
		float A=powf(10.0f,db/40.0f), w=2.0f*float(M_PI)*f/SR, cs=cosf(w), al=sinf(w)/2.0f*sqrtf(2.0f), sa=2.0f*sqrtf(A)*al ;
		set(A*((A+1)+(A-1)*cs+sa),-2*A*((A-1)+(A+1)*cs),A*((A+1)+(A-1)*cs-sa),(A+1)-(A-1)*cs+sa,2*((A-1)-(A+1)*cs),(A+1)-(A-1)*cs-sa) ;
	}
	void peak(float f,float db,float q) {
		float A=powf(10.0f,db/40.0f), w=2.0f*float(M_PI)*f/SR, cs=cosf(w), al=sinf(w)/(2.0f*q) ;
		set(1+al*A,-2*cs,1-al*A,1+al/A,-2*cs,1-al/A) ;
	}
	void highPass(float f) {
		float w=2.0f*float(M_PI)*f/SR, cs=cosf(w), al=sinf(w)/(2.0f*0.7071f) ;
		set((1+cs)/2,-(1+cs),(1+cs)/2,1+al,-2*cs,1-al) ;
	}
} ;

struct Slot {
	int type ;
	short key[InsertFx::PARAMS] ;   // con qué perillas se calcularon los coeficientes
	// FILTRO
	stmlib::Svf svf[2] ;
	float cut ;                     // el CORTE ya suavizado
	// EQ
	Biquad bq[4] ;
	float fade ;                    // trk2als: recién puesto / despertado: entra en ~6 ms (sin click)
	// SATURA
	float lp[2], peakEnv ;
	// DUCK
	int seq ; bool attacking ; float env, target ;
	float cmpEnv, cmpGr ;
	float gS ;                      // trk2als: la ganancia del DUCK, deslizada (~3 ms): mover el TECHO o cambiar de modo no truena           // trk2als: como compresor (sin pad de sidechain): el nivel y lo que baja (dB)
	// CRUSH
	float hold[2], phase ;
	// CHORUS
	float *dl[2] ;                  // trk2als: su memoria ya está apartada (nada se pide a media música)
	bool dlOn ;
	int dw ; float lfo ;
	// la pista volvió a sonar después de un silencio: los filtros, desde limpio
	// (las perillas y el corte se quedan donde estaban)
	void wake() {
		svf[0].Init() ; svf[1].Init() ;
		for (int i=0;i<4;i++) { z(bq[i]) ; }
		lp[0]=lp[1]=0.0f ; peakEnv=0.0f ; cmpEnv=cmpGr=0.0f ;
		hold[0]=hold[1]=0.0f ; phase=1.0f ;
		if (type==InsertFx::CHORUS && dl[0]) for (int c=0;c<2;c++) memset(dl[c],0,4096*sizeof(float)) ;
	}
	static void z(Biquad &b) { b.z1[0]=b.z1[1]=b.z2[0]=b.z2[1]=0.0f ; }
	void reset(int t) {
		type=t ;
		for (int i=0;i<InsertFx::PARAMS;i++) key[i]=-32768 ;
		svf[0].Init() ; svf[1].Init() ;
		cut=0.0f ;
		for (int i=0;i<4;i++) { bq[i].clear() ; bq[i].flat() ; bq[i].snap() ; bq[i].first=true ; }
		fade=0.0f ;
		lp[0]=lp[1]=0.0f ; peakEnv=0.0f ; cmpEnv=cmpGr=0.0f ;
		attacking=false ; env=target=0.0f ; gS=1.0f ;
		hold[0]=hold[1]=0.0f ; phase=1.0f ;
		if (t==InsertFx::CHORUS) {
			if (dl[0]) for (int c=0;c<2;c++) memset(dl[c],0,4096*sizeof(float)) ;
			dlOn=true ;
		} else dlOn=false ;
		dw=0 ; lfo=0.0f ;
	}
} ;

static Slot g_slot[InsertFx::CHAINS][InsertFx::SLOTS] ;
static float g_dlPool[InsertFx::CHAINS][InsertFx::SLOTS][2][4096] ;   // los retardos del chorus, apartados de una vez
static bool g_init=false ;
static volatile int g_duckSeq=0 ;
static volatile float g_peak[InsertFx::CHAINS][InsertFx::SLOTS] ;
static volatile float g_red[InsertFx::CHAINS][InsertFx::SLOTS] ;

void InsertFx::Meter(int chain,int slot,float &peak,float &reduceDb) {
	peak=0 ; reduceDb=0 ;
	if (chain<0 || chain>=CHAINS || slot<0 || slot>=SLOTS) return ;
	peak=g_peak[chain][slot] ; g_peak[chain][slot]=0 ;
	reduceDb=g_red[chain][slot] ;
}
static volatile float g_duckAmt=0.0f ;

// trk2als: lo que la pantalla FX necesita ver (solo de la cadena vigilada)
enum { CAP=2048 } ;
static volatile int g_watch=-1 ;
static float g_cap[InsertFx::SLOTS][CAP] ;
static volatile int g_capW[InsertFx::SLOTS] ;
static volatile float g_peakIn[InsertFx::CHAINS][InsertFx::SLOTS] ;

void InsertFx::Watch(int chain) { g_watch=chain ; }
int InsertFx::DuckSeq() { return g_duckSeq ; }

float InsertFx::PeakIn(int chain,int slot) {
	if (chain<0 || chain>=CHAINS || slot<0 || slot>=SLOTS) return 0 ;
	float v=g_peakIn[chain][slot] ; g_peakIn[chain][slot]=0 ;
	return v ;
}

// doce filtros de banda sobre el último pedacito de sonido (lo hace la
// pantalla, no el audio): nada fino, solo dónde hay sonido y cuánto
void InsertFx::Spectrum(int slot,float *bands) {
	static const float FC[BANDS]={40,70,120,200,350,600,1000,1800,3000,5000,9000,16000} ;
	for (int b=0;b<BANDS;b++) bands[b]=0 ;
	if (slot<0 || slot>=SLOTS) return ;
	static float buf[CAP] ;
	int w=g_capW[slot] ;
	for (int i=0;i<CAP;i++) buf[i]=g_cap[slot][(w+i)%CAP] ;
	for (int b=0;b<BANDS;b++) {
		float w0=2.0f*float(M_PI)*FC[b]/SR, al=sinf(w0)/(2.0f*1.6f), cs=cosf(w0) ;   // (banda de RBJ, Q 1.6)
		float a0=1.0f+al, b0=al/a0, b2=-al/a0, a1=-2.0f*cs/a0, a2=(1.0f-al)/a0 ;
		float x1=0,x2=0,y1=0,y2=0, sum=0 ;
		int from=(FC[b]>=1000)?CAP-512:0 ;   // (arriba basta con menos)
		for (int i=from;i<CAP;i++) {
			float x=buf[i], y=b0*x+b2*x2-a1*y1-a2*y2 ;
			x2=x1 ; x1=x ; y2=y1 ; y1=y ;
			sum+=y*y ;
		}
		float rms=sqrtf(sum/float(CAP-from)) ;
		float db=rms>0.00001f?20.0f*log10f(rms):-100.0f ;
		float v=(db+60.0f)/42.0f ;   // -60..-18 dB -> 0..1
		bands[b]=v<0?0:v>1?1:v ;
	}
}

// trk2als: ¿hay un pad que dispara el DUCK? (si no, los DUCK son compresores)
static volatile bool g_duckSrcOn=false ;
void InsertFx::SetDuckSource(bool on) { g_duckSrcOn=on ; }
bool InsertFx::DuckSource() { return g_duckSrcOn ; }
static char g_duckPad[16]="", g_duckTrack[24]="" ;
void InsertFx::SetDuckLabel(const char *pad,const char *track) {
	snprintf(g_duckPad,sizeof(g_duckPad),"%s",pad?pad:"") ;
	snprintf(g_duckTrack,sizeof(g_duckTrack),"%s",track?track:"") ;
}
const char *InsertFx::DuckPadLabel() { return g_duckPad ; }
const char *InsertFx::DuckTrackLabel() { return g_duckTrack ; }

void InsertFx::DuckHit(float amount) {
	if (amount<=0.0f) return ;
	g_duckAmt=amount>1.0f?1.0f:amount ;
	__sync_synchronize() ;
	g_duckSeq++ ;
}

void InsertFx::Reset(int chain) {
	if (chain<0 || chain>=CHAINS) return ;
	for (int s=0;s<SLOTS;s++) g_slot[chain][s].reset(NONE) ;
}

// trk2als: el CLIPPER del DUCK: igual hasta -6 dB, luego se dobla suave hasta 0 dB
static inline float duckClip(float x) {
	float a=fabsf(x) ;
	if (a<=0.5f) return x ;
	float y=a>=1.5f?1.0f:0.5f+(a-0.5f)-0.5f*(a-0.5f)*(a-0.5f) ;   // (llega a 0 dB plano)
	return x<0?-y:y ;
}

static inline float softSat(float x) {   // como tanh, barato
	if (x>3.0f) return 1.0f ;
	if (x<-3.0f) return -1.0f ;
	float x2=x*x ;
	return x*(27.0f+x2)/(27.0f+9.0f*x2) ;
}

static void runSlot(Slot &s,int type,const short *p,float *L,float *R,int n) {
	if (s.type!=type) { s.reset(type) ; s.seq=g_duckSeq ; }
	switch (type) {
	case InsertFx::FILTRO: {
		float target=p[0] ;
		float q=0.6f+p[1]/100.0f*5.4f ;   // (RESO: Q de 0.6 a 6)
		for (int i=0;i<n;i+=16) {
			s.cut+=(target-s.cut)*0.25f ;   // (sin escalones al moverlo con la palanca)
			if (fabsf(s.cut-target)<0.05f) s.cut=target ;
			int m=(n-i<16)?n-i:16 ;
			float c=s.cut ;
			if (fabsf(c)<0.5f) continue ;   // en medio: nada
			float hz=(c<0)?22000.0f*powf(60.0f/22000.0f,-c/100.0f):20.0f*powf(8000.0f/20.0f,c/100.0f) ;
			float f=hz/SR ;
			if (f>0.45f) f=0.45f ;
			for (int k=0;k<2;k++) s.svf[k].set_f_q<stmlib::FREQUENCY_ACCURATE>(f,q) ;
			if (c<0) {
				for (int j=0;j<m;j++) { L[i+j]=s.svf[0].Process<stmlib::FILTER_MODE_LOW_PASS>(L[i+j]) ; R[i+j]=s.svf[1].Process<stmlib::FILTER_MODE_LOW_PASS>(R[i+j]) ; }
			} else {
				for (int j=0;j<m;j++) { L[i+j]=s.svf[0].Process<stmlib::FILTER_MODE_HIGH_PASS>(L[i+j]) ; R[i+j]=s.svf[1].Process<stmlib::FILTER_MODE_HIGH_PASS>(R[i+j]) ; }
			}
		}
		break ;
	}
	case InsertFx::EQ: {
		if (memcmp(s.key,p,sizeof(short)*6)) {
			memcpy(s.key,p,sizeof(short)*6) ;
			s.bq[0].lowShelf(100.0f,p[0]) ;
			s.bq[1].peak(eqMidHz(p[2]),p[1],0.9f) ;
			s.bq[2].highShelf(8000.0f,p[3]) ;
			if (p[4]) s.bq[3].highPass(80.0f) ; else s.bq[3].flat() ;
		}
		float out=powf(10.0f,p[5]/20.0f) ;
		for (int i=0;i<n;i++) {
			if ((i&31)==0) for (int b=0;b<4;b++) s.bq[b].glide() ;   // (los coeficientes llegan deslizando)
			float l=L[i], r=R[i] ;
			for (int b=0;b<4;b++) { l=s.bq[b].run(l,0) ; r=s.bq[b].run(r,1) ; }
			L[i]=l*out ; R[i]=r*out ;
		}
		break ;
	}
	case InsertFx::SATURA: {
		float g=powf(10.0f,p[0]*0.3f/20.0f) ;            // DRIVE: 0..30 dB
		float make=0.5f/softSat(0.5f*g) ;   // (algo a -6 dB sale casi igual de fuerte)
		float fc=1500.0f*powf(13.0f,p[1]/100.0f) ;       // TONO: 1.5k..20k
		float a=1.0f-expf(-2.0f*float(M_PI)*fc/SR) ;
		bool tone=p[1]<100 ;
		float ceil=powf(10.0f,p[2]/20.0f) ;
		float wet=p[3]/100.0f, dry=1.0f-wet ;
		for (int i=0;i<n;i++) {
			float l=softSat(L[i]*g)*make, r=softSat(R[i]*g)*make ;
			if (tone) { s.lp[0]+=a*(l-s.lp[0]) ; s.lp[1]+=a*(r-s.lp[1]) ; l=s.lp[0] ; r=s.lp[1] ; }
			l=L[i]*dry+l*wet ; r=R[i]*dry+r*wet ;
			// el TECHO: un limitador (sube al instante, baja despacio)
			float pk=fabsf(l)>fabsf(r)?fabsf(l):fabsf(r) ;
			if (pk>s.peakEnv) s.peakEnv=pk ; else s.peakEnv+=(pk-s.peakEnv)*0.0002f ;
			float gain=(s.peakEnv>ceil)?ceil/s.peakEnv:1.0f ;
			L[i]=l*gain ; R[i]=r*gain ;
		}
		break ;
	}
	case InsertFx::DUCK: {
		float atkMs=p[1]>0?p[1]:0.1f ;
		float slope=1.0f-1.0f/float(p[3]<0?2:p[3]>0?10:4) ;   // trk2als: el RATIO (de lo que pasa del TECHO, cuánto se quita)
		float mk=powf(10.0f,p[4]/20.0f) ;                      // el MAKEUP
		bool clip=p[5]!=0 ;                                   // el CLIPPER (suaviza los picos al final)
		const float ks=1.0f-expf(-1.0f/(0.003f*SR)) ;          // (la ganancia se desliza: sin escalones)
		if (!g_duckSrcOn) {
			// trk2als: sin pad de sidechain: un compresor de su propia pista
			// (TECHO = desde dónde comprime, con su RATIO; ATAQUE y REGRESO, los mismos)
			float thr=powf(10.0f,p[0]/20.0f) ;
			float ca=expf(-1.0f/(atkMs*SR/1000.0f)) ;
			float cr=expf(-1.0f/(p[2]*SR/1000.0f)) ;
			float grMax=0.0f ;
			for (int i=0;i<n;i++) {
				float a=fabsf(L[i]), b=fabsf(R[i]), x=a>b?a:b ;
				s.cmpEnv=(x>s.cmpEnv)?x+(s.cmpEnv-x)*ca:x+(s.cmpEnv-x)*cr ;
				float g=1.0f ;
				if (s.cmpEnv>thr) {
					float over=s.cmpEnv/thr ;             // (cuánto pasa del techo)
					g=powf(over,-slope) ;                 // 4:1: de lo que pasa, queda la cuarta parte
				}
				float gr=-20.0f*log10f(g) ;
				g*=mk ;
				s.gS+=(g-s.gS)*ks ;
				L[i]*=s.gS ; R[i]*=s.gS ;
				if (clip) { L[i]=duckClip(L[i]) ; R[i]=duckClip(R[i]) ; }
				if (gr>grMax) grMax=gr ;
			}
			s.cmpGr=grMax ;
			s.env=0.0f ; s.attacking=false ; s.seq=g_duckSeq ;   // (al volver al sidechain, desde quieto)
			break ;
		}
		// trk2als: con sidechain: cada golpe es una señal tan fuerte como su
		// velocidad (127 = 0 dB); lo que pasa del TECHO, el RATIO lo quita.
		// s.env va en dB de lo que agacha
		int seq=g_duckSeq ;
		if (seq!=s.seq) {
			s.seq=seq ;
			float lvl=20.0f*log10f(g_duckAmt>0.001f?g_duckAmt:0.001f) ;
			float d=(lvl-float(p[0]))*slope ; if (d<0) d=0 ;
			s.target=d>s.env?d:s.env ; s.attacking=s.target>0 ;
		}
		float atk=s.target/(atkMs*SR/1000.0f) ;
		float rel=expf(logf(0.01f)/(p[2]*SR/1000.0f)) ;
		for (int i=0;i<n;i++) {
			if (s.attacking) {
				s.env+=atk ;
				if (s.env>=s.target) { s.env=s.target ; s.attacking=false ; }
			} else s.env*=rel ;
			float g=powf(10.0f,-s.env/20.0f)*mk ;
			s.gS+=(g-s.gS)*ks ;
			L[i]*=s.gS ; R[i]*=s.gS ;
			if (clip) { L[i]=duckClip(L[i]) ; R[i]=duckClip(R[i]) ; }
		}
		s.cmpGr=0.0f ;
		break ;
	}
	case InsertFx::CRUSH: {
		float step=2.0f/float(1<<p[0]) ;
		float inc=p[1]*1000.0f/SR ;
		float wet=p[2]/100.0f, dry=1.0f-wet ;
		for (int i=0;i<n;i++) {
			s.phase+=inc ;
			if (s.phase>=1.0f) {
				s.phase-=floorf(s.phase) ;
				s.hold[0]=floorf(L[i]/step+0.5f)*step ;
				s.hold[1]=floorf(R[i]/step+0.5f)*step ;
			}
			L[i]=L[i]*dry+s.hold[0]*wet ; R[i]=R[i]*dry+s.hold[1]*wet ;
		}
		break ;
	}
	case InsertFx::CHORUS: {
		if (!s.dlOn || !s.dl[0]) break ;
		float depth=(0.3f+p[0]/100.0f*7.0f)*SR/1000.0f ;   // CANTIDAD: 0.3..7.3 ms de vaivén
		float hz=0.08f+p[1]/100.0f*4.0f ;                   // VELOCIDAD: 0.08..4 Hz
		float base=12.0f*SR/1000.0f ;
		float wet=p[2]/100.0f, dry=1.0f-wet*0.5f ;
		const int M=4095 ;
		for (int i=0;i<n;i++) {
			s.dl[0][s.dw]=L[i] ; s.dl[1][s.dw]=R[i] ;
			s.lfo+=hz/SR ; if (s.lfo>=1.0f) s.lfo-=1.0f ;
			for (int c=0;c<2;c++) {
				float ph=s.lfo+(c?0.5f:0.0f) ;
				float d=base+depth*(0.5f+0.5f*sinf(2.0f*float(M_PI)*ph)) ;
				float rp=float(s.dw)-d ;
				while (rp<0) rp+=4096.0f ;
				int i0=int(rp) ; float fr=rp-i0 ;
				float v=s.dl[c][i0&M]*(1.0f-fr)+s.dl[c][(i0+1)&M]*fr ;
				if (c==0) L[i]=L[i]*dry+v*wet ; else R[i]=R[i]*dry+v*wet ;
			}
			s.dw=(s.dw+1)&M ;
		}
		break ;
	}
	default: break ;
	}
}

static volatile int g_autoVal[InsertFx::CHAINS][InsertFx::SLOTS][InsertFx::PARAMS] ;
static volatile bool g_autoOn[InsertFx::CHAINS][InsertFx::SLOTS][InsertFx::PARAMS] ;

unsigned int InsertFx::ParamId(int slot,int p) {
	return MAKE_FOURCC('F','X',(char)('0'+slot),(char)('0'+p)) ;
}

bool InsertFx::IsParamId(unsigned int id,int &slot,int &p) {
	for (slot=0;slot<SLOTS;slot++) for (p=0;p<PARAMS;p++) if (id==ParamId(slot,p)) return true ;
	return false ;
}

static bool okIdx(int c,int s,int p) {
	return c>=0 && c<InsertFx::CHAINS && s>=0 && s<InsertFx::SLOTS && p>=0 && p<InsertFx::PARAMS ;
}

void InsertFx::SetAuto(int chain,int slot,int p,int v) {
	if (!okIdx(chain,slot,p)) return ;
	g_autoVal[chain][slot][p]=v ;
	g_autoOn[chain][slot][p]=true ;
}

void InsertFx::ClearAuto(int chain,int slot,int p) {
	if (okIdx(chain,slot,p)) g_autoOn[chain][slot][p]=false ;
}

bool InsertFx::GetAuto(int chain,int slot,int p,int &v) {
	if (!okIdx(chain,slot,p) || !g_autoOn[chain][slot][p]) return false ;
	v=g_autoVal[chain][slot][p] ;
	return true ;
}

static volatile int g_stickVal[InsertFx::CHAINS][InsertFx::SLOTS][InsertFx::PARAMS] ;
static volatile bool g_stickOn[InsertFx::CHAINS][InsertFx::SLOTS][InsertFx::PARAMS] ;
static volatile int g_sendAuto[InsertFx::CHAINS][3] ;      // (2: el volumen de la pista)
static volatile bool g_sendAutoOn[InsertFx::CHAINS][3] ;

int InsertFx::BaseValue(int chain,int slot,int p) {
	int v ;
	if (GetAuto(chain,slot,p,v)) return v ;
	return Mixer::GetInstance()->GetFxPar(chain,slot,p) ;
}

int InsertFx::Value(int chain,int slot,int p) {
	int v ;
	if (GetStick(chain,slot,p,v)) return v ;
	return BaseValue(chain,slot,p) ;
}

void InsertFx::SetStick(int chain,int slot,int p,int v) {
	if (!okIdx(chain,slot,p)) return ;
	g_stickVal[chain][slot][p]=v ;
	g_stickOn[chain][slot][p]=true ;
}

void InsertFx::ClearStick(int chain,int slot,int p) {
	if (okIdx(chain,slot,p)) g_stickOn[chain][slot][p]=false ;
}

bool InsertFx::GetStick(int chain,int slot,int p,int &v) {
	if (!okIdx(chain,slot,p) || !g_stickOn[chain][slot][p]) return false ;
	v=g_stickVal[chain][slot][p] ;
	return true ;
}

void InsertFx::SetSendAuto(int chain,int w,int v) {
	if (chain<0 || chain>=CHAINS || w<0 || w>2) return ;
	g_sendAuto[chain][w]=v ;
	g_sendAutoOn[chain][w]=true ;
}

void InsertFx::ClearSendAuto(int chain,int w) {
	if (chain>=0 && chain<CHAINS && w>=0 && w<3) g_sendAutoOn[chain][w]=false ;
}

bool InsertFx::GetSendAuto(int chain,int w,int &v) {
	if (chain<0 || chain>=CHAINS || w<0 || w>2 || !g_sendAutoOn[chain][w]) return false ;
	v=g_sendAuto[chain][w] ;
	return true ;
}

int InsertFx::SendBase(int chain,int w) {
	int v ;
	if (GetSendAuto(chain,w,v)) return v ;
	if (w==2) return Mixer::GetInstance()->GetChannelVolume(chain) ;
	return Mixer::GetInstance()->GetSend(w,chain) ;
}

bool InsertFx::IsTrackParam(unsigned int id) {
	int s,p ;
	return IsParamId(id,s,p) || id==MAKE_FOURCC('P','S','E','0') || id==MAKE_FOURCC('P','S','E','1') || id==MAKE_FOURCC('P','V','O','L') ;
}

void InsertFx::Process(int chain,fixed *buffer,int frames) {
	if (chain<0 || chain>=CHAINS || frames<=0) return ;
	if (!g_init) { for (int c=0;c<CHAINS;c++) for (int s=0;s<SLOTS;s++) { g_slot[c][s].dl[0]=g_dlPool[c][s][0] ; g_slot[c][s].dl[1]=g_dlPool[c][s][1] ; g_slot[c][s].reset(NONE) ; } g_init=true ; }
	Mixer *mx=Mixer::GetInstance() ;
	int t0=mx->GetFxOff(chain,0)?NONE:mx->GetFxType(chain,0), t1=mx->GetFxOff(chain,1)?NONE:mx->GetFxType(chain,1) ;   // (apagado: como si no estuviera)
	if (t0==NONE && t1==NONE) {   // nada: ni se convierte
		if (g_slot[chain][0].type!=NONE) g_slot[chain][0].reset(NONE) ;
		if (g_slot[chain][1].type!=NONE) g_slot[chain][1].reset(NONE) ;
		return ;
	}
	// trk2als: memoria fija (pedirla a media música podía trabar el audio: los
	// huecos al cambiar de efecto). Bloques más largos se hacen por partes
	enum { MAXF=1024 } ;
	if (frames>MAXF) { Process(chain,buffer,MAXF) ; Process(chain,buffer+2*MAXF,frames-MAXF) ; return ; }
	static float L[MAXF], R[MAXF], DL[MAXF], DR[MAXF] ;
	// trk2als: ¿la cadena llevaba un rato sin pasar sonido? (cuadros de audio, no reloj)
	static unsigned long g_last[CHAINS] ;
	unsigned long nowMs=System::GetInstance()->GetClock() ;
	bool gap=(nowMs-g_last[chain]>60) ;
	g_last[chain]=nowMs ;
	for (int i=0;i<frames;i++) { L[i]=buffer[2*i]*K ; R[i]=buffer[2*i+1]*K ; }
	for (int s=0;s<SLOTS;s++) {
		int t=mx->GetFxOff(chain,s)?NONE:mx->GetFxType(chain,s) ;
		short p[PARAMS] ;
		for (int k=0;k<PARAMS;k++) {   // (siempre en su rango: al cambiar de tipo, un bloque puede leer las de antes)
			int v=Value(chain,s,k), lo=ParamMin(t,k), hi=ParamMax(t,k) ;
			p[k]=(short)(v<lo?lo:v>hi?hi:v) ;
		}
		if (t==NONE) { if (g_slot[chain][s].type!=NONE) g_slot[chain][s].reset(NONE) ; continue ; }
		Slot &sl0=g_slot[chain][s] ;
		if (sl0.type==t && gap) sl0.wake() ;   // (la pista calló un rato: lo que quedó en los filtros ya no sirve y tronaba al volver)
		bool fading=(sl0.type!=t || sl0.fade<1.0f) ;
		if (fading) { memcpy(DL,L,frames*sizeof(float)) ; memcpy(DR,R,frames*sizeof(float)) ; }
		bool watched=(chain==g_watch) ;
		if (watched) {   // (lo que entra, para la pantalla)
			float pi=0 ;
			for (int i=0;i<frames;i++) { float a=fabsf(L[i]), b=fabsf(R[i]) ; if (a>pi) pi=a ; if (b>pi) pi=b ; }
			if (pi>g_peakIn[chain][s]) g_peakIn[chain][s]=pi ;
		}
		runSlot(g_slot[chain][s],t,p,&L[0],&R[0],frames) ;
		if (fading) {   // recién puesto / despertado: de lo limpio a lo procesado en ~6 ms
			float f=sl0.fade ;
			for (int i=0;i<frames;i++) {
				if (f<1.0f) { f+=1.0f/264.0f ; if (f>1.0f) f=1.0f ; }
				L[i]=DL[i]+(L[i]-DL[i])*f ; R[i]=DR[i]+(R[i]-DR[i])*f ;
			}
			sl0.fade=f ;
		}
		if (watched) {   // (lo que sale: un pedacito, para sus barras)
			int w=g_capW[s] ;
			for (int i=0;i<frames;i++) { g_cap[s][w]=(L[i]+R[i])*0.5f ; w=(w+1)%CAP ; }
			g_capW[s]=w ;
		}
		// (para la pantalla: el pico que sale y lo que agacha / limita)
		float pk=0 ;
		for (int i=0;i<frames;i++) { float a=fabsf(L[i]), b=fabsf(R[i]) ; if (a>pk) pk=a ; if (b>pk) pk=b ; }
		if (pk>g_peak[chain][s]) g_peak[chain][s]=pk ;
		Slot &sl=g_slot[chain][s] ;
		float red=0 ;
		if (t==DUCK && !g_duckSrcOn) red=sl.cmpGr ;   // trk2als: (como compresor)
		else if (t==DUCK) red=sl.env ;   // (ya va en dB)
		else if (t==SATURA) { float ce=powf(10.0f,p[2]/20.0f) ; red=(sl.peakEnv>ce)?20.0f*log10f(sl.peakEnv/ce):0.0f ; }
		g_red[chain][s]=red ;
	}
	const float B=1073741824.0f ;
	for (int i=0;i<frames;i++) {
		float l=L[i], r=R[i] ;
		if (l>1.9f) l=1.9f ; if (l<-1.9f) l=-1.9f ;   // (que no se desborde el entero)
		if (r>1.9f) r=1.9f ; if (r<-1.9f) r=-1.9f ;
		buffer[2*i]=fixed(l*B) ; buffer[2*i+1]=fixed(r*B) ;
	}
}
