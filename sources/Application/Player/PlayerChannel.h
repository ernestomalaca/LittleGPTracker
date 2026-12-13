
#ifndef _PLAYER_CHANNEL_H_
#define _PLAYER_CHANNEL_H_

#include <vector>
#include <string.h>
#include "Services/Audio/AudioModule.h"
#include "Application/Instruments/I_Instrument.h"
#include "Application/Mixer/MixBus.h"

class PlayerChannel: public AudioModule {
public:
	PlayerChannel(int index) ;
	virtual ~PlayerChannel() ;
	virtual bool Render(fixed *buffer,int samplecount) ;
	void StartInstrument(I_Instrument *instr,unsigned char note,bool cleanStart) ;
	void StopInstrument() ;
	void ChokeInstrument() ;
	void PreFade(int delay,int len) { if (instr_) instr_->PreFade(index_,delay,len) ; }
	void KillInstrument() { instr_=0 ; prev_=0 ; }   // trk2als: deja de mezclarlo ya (sin cola)
	void StartVoice(I_Instrument *instr,int voice,unsigned char note,int velocity) ;   // trk2als
	void StopVoice(int voice) ;
	I_Instrument *GetInstrument() ;
	void SetMute(bool muted) ;
	bool IsMuted() ;
	void SetMixBus(int i) ;
	// trk2als: la pista que suena aquí (sus FX); tras borrar una pista no es el canal
	void SetFxChain(int t) { fxChain_=t ; }
    void SetVolume(fixed volume);
    void SetHPFMode(unsigned char mode);
    void ApplyHPF(fixed *buffer, int samplecount);
    void SetLPFFreq(unsigned short freq);
    void SetSends(float eco, float rev) { ecoSend_ = eco; revSend_ = rev; }   // trk2als: 0..1
    void Reset();

  private:
	int index_ ;
	int fxChain_ ;
	I_Instrument *instr_ ;
	bool muted_ ;
	float muteGain_ ;
	I_Instrument *prev_ ;              // trk2als: el clip de antes, apagándose
	std::vector<fixed> prevBuf_ ;   // trk2als: mute / solo con fundido (sin click): 1 suena, 0 callado
    fixed volume_;
    float volCur_;   // trk2als: el volumen que suena ahora: va hacia volume_ sin saltos (sin click)
    int busIndex_ ;
	MixBus *mixBus_ ;
    fixed hpfPrevInput_[2];
    fixed hpfPrevOutput_[2];
	fixed hpfAlpha_;
	unsigned char hpfMode_;
    fixed lpfPrevOutput_[2];
    fixed lpfAlpha_;
    unsigned short lpfFreq_;
    float ecoSend_, revSend_;
};

#endif
