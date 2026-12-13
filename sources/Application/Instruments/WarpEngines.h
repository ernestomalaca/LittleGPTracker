#ifndef _WARP_ENGINES_H_
#define _WARP_ENGINES_H_
// trk2als: los motores del warp, los dos en el dominio del tiempo (estiran en
// vivo, sin preparar nada):
//   0 = complex: SoundTouch (LGPL, sources/Externals/soundtouch)
//   1 = tonos:   hecho en casa (granos traslapados que buscan dónde empalmar)
// Los dos con la misma cara que tenía el motor de antes (Signalsmith): se les
// da entrada por adelantado (inputLatency) y luego, por bloque, 'nIn' cuadros
// de entrada por 'nOut' de salida. Si alguna vez falta entrada (un cambio de
// tempo brusco), sale silencio y lo debido se descuenta después: nunca se
// corre de tiempo.

#ifndef SOUNDTOUCH_DISABLE_X86_OPTIMIZATIONS
#define SOUNDTOUCH_DISABLE_X86_OPTIMIZATIONS 1
#endif
#include "../../Externals/soundtouch/SoundTouch.h"
#include <vector>
#include <cmath>
#include <cstring>

class WarpEngineST {
	enum { QCAP=65536, CHUNK=512 } ;
public:
	// SoundTouch trabaja a brincos: una tanda (~1 ms en la consola) cada ~65 ms.
	// Con varios loops arrancando en el mismo 1, las tandas caían todas en el
	// mismo bloque (5 loops = bloque tarde). Cada motor guarda una reserva de
	// salida distinta, así cada uno hace su tanda en un bloque diferente
	WarpEngineST():ch_(0),tempo_(1.0),pitch_(1.0),owed_(0),qHead_(0),qLen_(0),ramp_(0) {
		static int count=0 ;
		phase_=(count++%8)*352 ;
	}
	void configure(int ch) {
		ch_=ch ;
		st_.setSampleRate(44100) ;
		st_.setChannels(ch) ;
		tempo_=pitch_=-1.0 ;
		set(1.0,1.0) ;
		buf_.assign(8192*2,0.0f) ;
		q_.assign(size_t(QCAP)*ch,0.0f) ;
		qHead_=qLen_=0 ;
	}
	void set(double tempo,double pitch) {
		if (tempo<0.05) tempo=0.05 ;
		if (pitch<0.05) pitch=0.05 ;
		if (fabs(tempo-tempo_)>tempo_*1e-5) { st_.setTempo(tempo) ; tempo_=tempo ; }
		if (fabs(pitch-pitch_)>pitch_*1e-5) {
			st_.setPitch(pitch) ;
			pitch_=pitch ;
			// sin transponer no hay nada que filtrar: SoundTouch igual le pasaba
			// su filtro de 64 puntos a todo el audio (procesador de balde, y un
			// pico al arrancar cada voz, que traga la entrada por adelantado)
			st_.setSetting(SETTING_USE_AA_FILTER,fabs(pitch-1.0)>1e-4?1:0) ;
		}
	}
	void reset() { st_.clear() ; owed_=0 ; qHead_=qLen_=0 ; ramp_=0 ; }
	// entrada por adelantado: lo que pide para dar el primer cuadro, más una
	// tanda (la salida le sale de a tandas), más holgura para cambios de tempo
	int lookahead() {
		int need=st_.getSetting(SETTING_INITIAL_LATENCY)+st_.getSetting(SETTING_NOMINAL_INPUT_SEQUENCE) ;
		// (el doble de lo justo: aguanta brincos de tempo más grandes sin callarse)
		need+=need+4096+int(phase_*(tempo_>1.0?tempo_:1.0)*1.5) ;
		return need<QCAP-16384?need:QCAP-16384 ;
	}
	// la entrada espera en una cola y se le da a SoundTouch de a poco, lo
	// justo para el bloque: si se le diera toda junta (el adelanto, al
	// arrancar la voz) la procesaría de un jalón y ese bloque llegaría tarde
	void put(float **in,int n) {
		if (qLen_+n>QCAP) { int drop=qLen_+n-QCAP ; if (drop>qLen_) drop=qLen_ ; qHead_+=drop ; qLen_-=drop ; if (n>QCAP) n=QCAP ; }
		if (qHead_+qLen_+n>QCAP) {
			memmove(&q_[0],&q_[size_t(qHead_)*ch_],size_t(qLen_)*ch_*sizeof(float)) ;
			qHead_=0 ;
		}
		float *d=&q_[size_t(qHead_+qLen_)*ch_] ;
		if (ch_>1) for (int i=0;i<n;i++) { d[i*2]=in[0][i] ; d[i*2+1]=in[1][i] ; }
		else memcpy(d,in[0],n*sizeof(float)) ;
		qLen_+=n ;
	}
	void process(float **in,int nIn,float **out,int nOut) {
		if (nIn>0) put(in,nIn) ;
		// la reserva se junta de a poco (al arrancar, todas las voces a la vez:
		// ese bloque tiene que ser barato)
		if (ramp_<phase_) { ramp_+=44 ; if (ramp_>phase_) ramp_=phase_ ; }
		int need=owed_+nOut+ramp_ ;
		while ((int)st_.numSamples()<need && qLen_>0) {
			int m=qLen_<CHUNK?qLen_:CHUNK ;
			st_.putSamples(&q_[size_t(qHead_)*ch_],m) ;
			qHead_+=m ; qLen_-=m ;
		}
		while (owed_>0) {   // lo que quedó debiendo: se tira, para seguir a tiempo
			int m=owed_<8192?owed_:8192 ;
			int g=(int)st_.receiveSamples(&buf_[0],m) ;
			if (g<=0) break ;
			owed_-=g ;
		}
		int done=0 ;
		while (done<nOut && owed_==0) {
			int m=nOut-done<8192?nOut-done:8192 ;
			int g=(int)st_.receiveSamples(&buf_[0],m) ;
			if (g<=0) break ;
			if (ch_>1) for (int i=0;i<g;i++) { out[0][done+i]=buf_[i*2] ; out[1][done+i]=buf_[i*2+1] ; }
			else memcpy(out[0]+done,&buf_[0],g*sizeof(float)) ;
			done+=g ;
		}
		if (done<nOut) {
			owed_+=nOut-done ;
			for (int c=0;c<ch_;c++) memset(out[c]+done,0,(nOut-done)*sizeof(float)) ;
		}
	}
private:
	soundtouch::SoundTouch st_ ;
	int ch_ ;
	double tempo_,pitch_ ;
	int owed_ ;
	std::vector<float> buf_,q_ ;
	int qHead_,qLen_,phase_,ramp_ ;
} ;

class WarpEngineHome {
	enum { W=2048, H=1024, S=512, INCAP=32768, MIDCAP=16384 } ;
public:
	WarpEngineHome():ch_(0),ratio_(1.0),pitch_(1.0) {}
	void configure(int ch) {
		ch_=ch ;
		for (int c=0;c<2;c++) {
			in_[c].assign(c<ch?INCAP:1,0.0f) ;
			mid_[c].assign(c<ch?MIDCAP:1,0.0f) ;
		}
		mono_.assign(INCAP,0.0f) ;
		win_.resize(W) ;
		for (int i=0;i<W;i++) win_[i]=0.5f-0.5f*cosf(6.2831853f*i/W) ;
		reset() ;
	}
	void set(double speed,double pitch) {
		if (pitch<0.05) pitch=0.05 ;
		if (speed<0.01) speed=0.01 ;
		pitch_=pitch ;
		ratio_=speed/pitch ;
	}
	void reset() {
		inLen_=0 ; inBase_=0 ; apos_=0.0 ; prev_=-1 ;
		midDone_=0 ; rpos_=0.0 ; owed_=0.0 ; first_=true ;
		for (int c=0;c<ch_;c++) memset(&mid_[c][0],0,MIDCAP*sizeof(float)) ;
	}
	int lookahead() {
		double l=W+2*S+(3*H+1024*pitch_)*ratio_*1.5+512 ;
		if (l>INCAP-8192) l=INCAP-8192 ;
		return int(l) ;
	}
	void put(float **in,int n) {
		if (inLen_+n>INCAP) {   // (no debería: la entrada vieja se va soltando)
			int drop=inLen_+n-INCAP ;
			if (drop>inLen_) { in[0]+=drop-inLen_ ; if (ch_>1) in[1]+=drop-inLen_ ; n-=drop-inLen_ ; drop=inLen_ ; }
			discard(drop) ;
			if (n>INCAP) n=INCAP ;
		}
		for (int c=0;c<ch_;c++) memcpy(&in_[c][inLen_],in[c],n*sizeof(float)) ;
		if (ch_>1) for (int i=0;i<n;i++) mono_[inLen_+i]=in[0][i]+in[1][i] ;
		else memcpy(&mono_[inLen_],in[0],n*sizeof(float)) ;
		inLen_+=n ;
	}
	void process(float **in,int nIn,float **out,int nOut) {
		if (nIn>0) put(in,nIn) ;
		if (owed_>0.0) {   // lo debido: se salta, para seguir a tiempo
			while (midDone_<rpos_+owed_+2 && grain()) {}
			double can=midDone_-2-rpos_ ;
			if (can>owed_) can=owed_ ;
			if (can>0) { rpos_+=can ; owed_-=can ; }
			if (owed_<1e-6) owed_=0.0 ;
		}
		int done=0 ;
		if (owed_==0.0) {
			for (;done<nOut;done++) {
				while (int(rpos_)+2>midDone_) if (!grain()) goto under ;
				int i0=int(rpos_) ;
				float fr=float(rpos_-i0) ;
				for (int c=0;c<ch_;c++) out[c][done]=mid_[c][i0]*(1.0f-fr)+mid_[c][i0+1]*fr ;
				rpos_+=pitch_ ;
			}
		}
	under:
		if (done<nOut) {
			owed_+=(nOut-done)*pitch_ ;
			for (int c=0;c<ch_;c++) memset(out[c]+done,0,(nOut-done)*sizeof(float)) ;
		}
		// lo ya leído de en medio, fuera
		int used=int(rpos_)-1 ;
		if (used>4096) {
			for (int c=0;c<ch_;c++) memmove(&mid_[c][0],&mid_[c][used],(midDone_+W-used)*sizeof(float)) ;
			midDone_-=used ;
			rpos_-=used ;
		}
	}
private:
	void discard(int n) {
		if (n<=0) return ;
		for (int c=0;c<ch_;c++) memmove(&in_[c][0],&in_[c][n],(inLen_-n)*sizeof(float)) ;
		memmove(&mono_[0],&mono_[n],(inLen_-n)*sizeof(float)) ;
		inLen_-=n ;
		inBase_+=n ;
	}
	// un grano más (H cuadros de en medio); false si falta entrada o lugar
	bool grain() {
		if (midDone_+W+H>MIDCAP) return false ;
		long a=long(apos_) ;
		long end=inBase_+inLen_ ;
		long nat=prev_>=0?prev_+H:-1 ;
		if (a<inBase_) a=inBase_ ;   // (se soltó entrada de más: seguir desde lo que hay)
		if (a+S+W>end) return false ;
		if (nat>=0 && nat+H>end) return false ;
		long best=a ;
		if (nat>=inBase_) {
			// dónde empalma mejor con lo que venía sonando (±12 ms)
			long lo=a-S, hi=a+S ;
			if (lo<inBase_) lo=inBase_ ;
			const float *y=&mono_[nat-inBase_] ;
			float bc=-1e30f ;
			for (long p=lo;p<=hi;p+=2) {
				const float *x=&mono_[p-inBase_] ;
				float c=0.0f ;
				for (int i=0;i<H;i+=4) c+=x[i]*y[i] ;
				if (c>bc) { bc=c ; best=p ; }
			}
		}
		for (int c=0;c<ch_;c++) {
			float *o=&mid_[c][midDone_] ;
			const float *x=&in_[c][best-inBase_] ;
			memset(o+H,0,H*sizeof(float)) ;
			if (first_) for (int i=0;i<H;i++) o[i]=x[i] ;   // (el arranque entra entero, sin fundido)
			else for (int i=0;i<H;i++) o[i]+=x[i]*win_[i] ;
			for (int i=H;i<W;i++) o[i]=x[i]*win_[i] ;
		}
		first_=false ;
		midDone_+=H ;
		prev_=best ;
		apos_+=H*ratio_ ;
		long keep=long(apos_)-S ;
		if (prev_+H<keep) keep=prev_+H ;
		if (keep-inBase_>8192) discard(int(keep-inBase_)) ;
		return true ;
	}
	int ch_ ;
	double ratio_,pitch_ ;
	std::vector<float> in_[2],mono_,mid_[2],win_ ;
	int inLen_ ;
	long inBase_,prev_ ;
	double apos_,rpos_,owed_ ;
	int midDone_ ;
	bool first_ ;
} ;

// la cara del motor de antes, para que el resto del warp no cambie
class WarpEngine {
public:
	WarpEngine():engine_(0),ch_(0),speed_(1.0),pitch_(1.0),speedSet_(false) {}
	void setEngine(int e) { engine_=e ; }
	int engine() const { return engine_ ; }
	void presetDefault(int ch,float,bool=true) { configure(ch) ; }
	void presetCheaper(int ch,float,bool=true) { configure(ch) ; }
	void configure(int ch) {
		ch_=ch ;
		if (engine_==1) home_.configure(ch) ; else st_.configure(ch) ;
		apply() ;
	}
	void setTransposeFactor(float f) { pitch_=f ; apply() ; }
	void setSpeed(double s) { speed_=s ; speedSet_=true ; apply() ; }
	void reset() { if (engine_==1) home_.reset() ; else st_.reset() ; }
	int inputLatency() { return engine_==1?home_.lookahead():st_.lookahead() ; }
	int outputLatency() { return 0 ; }
	void seek(float **in,int n,double rate) {
		speed_=rate ; apply() ;
		float *ii[2]={in[0],in[1]} ;
		if (engine_==1) home_.put(ii,n) ; else st_.put(ii,n) ;
	}
	void process(float **in,int nIn,float **out,int nOut) {
		if (engine_==1) home_.process(in,nIn,out,nOut) ; else st_.process(in,nIn,out,nOut) ;
	}
private:
	void apply() { if (!ch_) return ; if (engine_==1) home_.set(speed_,pitch_) ; else st_.set(speed_,pitch_) ; }
	int engine_,ch_ ;
	double speed_,pitch_ ;
	bool speedSet_ ;
	WarpEngineST st_ ;
	WarpEngineHome home_ ;
} ;

#endif
