#include "AcidVoice.h"
#include "rosic_Open303.h"
#include <math.h>

class AcidVoiceImpl {
public:
	rosic::Open303 s ;
	int note ;
	float lastCut, lastRes, lastEnv, lastDec, lastAcc, lastSld ;
	int lastWave ;
	AcidVoiceImpl():note(-1),lastCut(-1),lastRes(-1),lastEnv(-1),lastDec(-1),lastAcc(-1),lastSld(-1),lastWave(-1) {
		s.setSampleRate(44100.0) ;
		s.setVolume(-6.0) ;
	}
} ;

AcidVoice::AcidVoice():impl_(new AcidVoiceImpl()) {}
AcidVoice::~AcidVoice() { delete impl_ ; }

void AcidVoice::Set(float cutoff,float reso,float env,float decay,float accent,float slide,int wave) {
	AcidVoiceImpl &v=*impl_ ;
	// los rangos de la 303 (como los del Open303 original), el corte un poco
	// más abierto abajo y arriba para las palancas
	if (cutoff!=v.lastCut) { v.s.setCutoff(200.0*pow(4000.0/200.0,(double)cutoff)) ; v.lastCut=cutoff ; }
	if (reso!=v.lastRes) { v.s.setResonance(100.0*reso) ; v.lastRes=reso ; }
	if (env!=v.lastEnv) { v.s.setEnvMod(100.0*env) ; v.lastEnv=env ; }
	if (decay!=v.lastDec) { v.s.setDecay(200.0*pow(10.0,(double)decay)) ; v.lastDec=decay ; }   // 200..2000 ms
	if (accent!=v.lastAcc) { v.s.setAccent(100.0*accent) ; v.lastAcc=accent ; }
	// (Open303 lo escala por 0.2: 60 ms de la 303 = setSlideTime(300))
	if (slide!=v.lastSld) { v.s.setSlideTime(5.0*(20.0+380.0*slide)) ; v.lastSld=slide ; }   // 20..400 ms
	if (wave!=v.lastWave) { v.s.setWaveform(wave?1.0:0.0) ; v.lastWave=wave ; }
}

void AcidVoice::Trigger(int note,bool accent) { impl_->s.trigger(note,accent) ; impl_->note=note ; }
void AcidVoice::Slide(int note,bool accent) { impl_->s.slide(note,accent) ; impl_->note=note ; }
void AcidVoice::Release() { impl_->s.release() ; impl_->note=-1 ; }
void AcidVoice::Kill() { impl_->s.allNotesOff() ; impl_->note=-1 ; }
int AcidVoice::Note() const { return impl_->note ; }

void AcidVoice::Render(float note,short *out,int frames,int stride) {
	AcidVoiceImpl &v=*impl_ ;
	if (v.note>=0) v.s.setPitchBend(note-v.note) ;
	Hold(out,frames,stride) ;
}

void AcidVoice::Hold(short *out,int frames,int stride) {
	AcidVoiceImpl &v=*impl_ ;
	for (int i=0;i<frames;i++) {
		double x=v.s.getSample() ;
		// la resonancia y el acento pegan fuerte: un limitador suave
		x=0.85*tanh(x/0.85) ;
		int s=int(x*32767.0) ;
		if (s>32767) s=32767 ;
		if (s<-32768) s=-32768 ;
		out[i*stride]=short(s) ;
	}
}
