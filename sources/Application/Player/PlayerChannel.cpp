
#include "Application/Instruments/Sticks.h"
#include "Application/Instruments/SampleInstrument.h"
#include "PlayerChannel.h"
#include "Application/Mixer/MixerService.h"
#include "Application/Mixer/SendBus.h"
#include "Application/Mixer/InsertFx.h"
#include "Application/Model/Mixer.h"
#include "Application/Player/SyncMaster.h"
#include "Application/Utils/fixed.h"
#include <math.h>

PlayerChannel::PlayerChannel(int index) {             
    index_=index ;
    fxChain_=index ;
    instr_=0 ;
    prev_=0 ;
    muted_=false ;
    muteGain_=1.0f ;
	mixBus_=0 ;
	busIndex_=-1 ;
    volume_ = i2fp(1);
    volCur_ = 1.0f;
    hpfPrevInput_[0] = hpfPrevInput_[1] = i2fp(0);
    hpfPrevOutput_[0] = hpfPrevOutput_[1] = i2fp(0);
    hpfAlpha_ = i2fp(0);
    hpfMode_ = 0;
    lpfPrevOutput_[0] = lpfPrevOutput_[1] = i2fp(0);
    lpfAlpha_ = i2fp(0);
    lpfFreq_ = 0;
    ecoSend_ = revSend_ = 0.0f;
}

PlayerChannel::~PlayerChannel() {
}

void PlayerChannel::StartInstrument(I_Instrument *instr,unsigned char note,bool trigger) {
   I_Instrument *old=instr_ ;
   if (instr_) {
      StopInstrument() ;
      // trk2als: otro clip (otro instrumento): el de antes sigue sonando hasta
      // terminar su fade de salida, mezclado aparte
      if (instr_ && old!=instr) prev_=old ;
   }
   /* The note will not trigger if it is out the keymap or, in the case of a
      MIDI instrument, if the channel is muted. */
   if (instr->Start(index_,note, trigger | (muted_ << 1))) {
	   instr_=instr ;
   } else {
	   instr_=(old==instr) ? instr : 0 ;
   }
   // trk2als: (la nota no sonó pero es el mismo instrumento: lo que ya sonaba
   // sigue, p. ej. los otros golpes de un kit; antes se callaba toda la pista)
} ;

// trk2als: una nota de acorde (voz 1..3) en el mismo instrumento del canal
void PlayerChannel::StartVoice(I_Instrument *instr,int voice,unsigned char note,int velocity) {
   if (instr_ && instr_!=instr) {
      StopInstrument() ;
      instr_=0 ;
   }
   if (instr->StartVoice(index_,voice,note,velocity,1|(muted_<<1))) {
      instr_=instr ;
   }
}

void PlayerChannel::StopVoice(int voice) {
   if (instr_) instr_->StopVoice(index_,voice) ;
}

// trk2als: STOP: las voces que siguen sonando solas (one-shot, colas) se callan
void PlayerChannel::ChokeInstrument() {
     if (instr_) instr_->Choke(index_) ;
} ;

void PlayerChannel::StopInstrument() {
     if (instr_) {
       instr_->Stop(index_) ;
       // trk2als: si la voz tiene cola (release), se sigue mezclando
       if (instr_->Releasing(index_)) return ;
     }
     instr_=0 ;
} ;

bool PlayerChannel::Render(fixed *buffer,int samplecount) {
   if (instr_ || prev_) {
     bool tableSlice=SyncMaster::GetInstance()->TableSlice() && SyncMaster::GetInstance()->SliceStartPart() ;
     // trk2als: mute / solo con un fundido de ~8 ms (antes cortaba en seco: click)
     bool silent = muted_ && muteGain_ <= 0.0f ;
     bool status = instr_ ? instr_->Render(index_, buffer, samplecount,
                                           tableSlice | (silent << 1)) : false ;
     // trk2als: el clip anterior se termina de apagar (su fade de salida)
     // aunque ya haya entrado otro: si no, se cortaba en seco (click)
     if (prev_) {
         if (!prev_->Releasing(index_)) prev_ = 0 ;
         else {
             if ((int)prevBuf_.size() < samplecount * 2) prevBuf_.resize(samplecount * 2) ;
             bool p = prev_->Render(index_, &prevBuf_[0], samplecount, tableSlice | (silent << 1)) ;
             if (p) {
                 if (!status) memcpy(buffer, &prevBuf_[0], samplecount * 2 * sizeof(fixed)) ;
                 else for (int i = 0; i < samplecount * 2; i++) buffer[i] += prevBuf_[i] ;
                 status = true ;
             }
         }
     }
     if (status && !silent) {
         // Apply HPF if enabled
         if (hpfMode_ != 0) {
             for (int n = 0; n < samplecount; n++) {
                 int idx = n * 2;
                 fixed in_l = buffer[idx];
                 fixed in_r = buffer[idx + 1];
                 fixed out_l =
                     fp_mul(hpfAlpha_, fp_add(hpfPrevOutput_[0],
                                              fp_sub(in_l, hpfPrevInput_[0])));
                 fixed out_r =
                     fp_mul(hpfAlpha_, fp_add(hpfPrevOutput_[1],
                                              fp_sub(in_r, hpfPrevInput_[1])));
                 buffer[idx] = out_l;
                 buffer[idx + 1] = out_r;
                 hpfPrevInput_[0] = in_l;
                 hpfPrevInput_[1] = in_r;
                 hpfPrevOutput_[0] = out_l;
                 hpfPrevOutput_[1] = out_r;
             }
         }

         // Apply LPF if enabled
         if (lpfFreq_ != 0) {
             fixed one_minus_alpha = fp_sub(i2fp(1), lpfAlpha_);
             for (int n = 0; n < samplecount; n++) {
                 int idx = n * 2;
                 fixed in_l = buffer[idx];
                 fixed in_r = buffer[idx + 1];
                 fixed out_l = fp_add(fp_mul(lpfAlpha_, in_l),
                                      fp_mul(one_minus_alpha, lpfPrevOutput_[0]));
                 fixed out_r = fp_add(fp_mul(lpfAlpha_, in_r),
                                      fp_mul(one_minus_alpha, lpfPrevOutput_[1]));
                 buffer[idx] = out_l;
                 buffer[idx + 1] = out_r;
                 lpfPrevOutput_[0] = out_l;
                 lpfPrevOutput_[1] = out_r;
             }
         }

         // trk2als: los efectos de la pista (FX 1 -> FX 2), antes del volumen
         // (las palancas del instrumento elegido también mueven sus perillas)
         if (instr_ && chanchoStickTarget && instr_->GetType() == IT_SAMPLE &&
             (void *)(SampleInstrument *)instr_ == chanchoStickTarget) {
             float s4[4] = {chanchoStickSm[0], chanchoStickSm[1], chanchoStickSm[2], chanchoStickSm[3]} ;
             ((SampleInstrument *)instr_)->StickTrackApply(fxChain_, s4) ;
         } else {
             for (int a = 0; a < InsertFx::SLOTS; a++)
                 for (int b = 0; b < InsertFx::PARAMS; b++) InsertFx::ClearStick(fxChain_, a, b) ;
         }
         InsertFx::Process(fxChain_, buffer, samplecount);

         // Apply per-channel volume
         // trk2als: si cambió, en rampa a lo largo de este bloque (un salto
         // de volumen de golpe se oye como click)
         {
             float target = fp2fl(volume_);
             if (volCur_ != target) {
                 float step = (target - volCur_) / (samplecount > 0 ? samplecount : 1);
                 for (int n = 0; n < samplecount; n++) {
                     fixed g = fl2fp(volCur_ + step * (n + 1));
                     buffer[2 * n] = fp_mul(buffer[2 * n], g);
                     buffer[2 * n + 1] = fp_mul(buffer[2 * n + 1], g);
                 }
                 volCur_ = target;
             } else if (volume_ != i2fp(1)) {
                 for (int i = 0; i < samplecount * 2; i++) {
                     buffer[i] = fp_mul(buffer[i], volume_);
                 }
             }
         }
         // trk2als: el fundido del mute / solo
         float target = muted_ ? 0.0f : 1.0f ;
         if (muteGain_ != 1.0f || target != 1.0f) {
             const float step = 1.0f / 352.0f ;
             for (int n = 0; n < samplecount; n++) {
                 if (muteGain_ < target) { muteGain_ += step ; if (muteGain_ > target) muteGain_ = target ; }
                 else if (muteGain_ > target) { muteGain_ -= step ; if (muteGain_ < target) muteGain_ = target ; }
                 fixed g = fl2fp(muteGain_) ;
                 buffer[2 * n] = fp_mul(buffer[2 * n], g) ;
                 buffer[2 * n + 1] = fp_mul(buffer[2 * n + 1], g) ;
             }
         }
     }
     if (silent) muteGain_ = 0.0f ;
     // trk2als: lo que esta pista manda a los efectos (ya con su volumen y su mute)
     // trk2als: las palancas también mueven los envíos de la pista del instrumento seleccionado
     float eco = ecoSend_, rev = revSend_ ;
     if (instr_ && chanchoStickTarget && instr_->GetType() == IT_SAMPLE &&
         (void *)(SampleInstrument *)instr_ == chanchoStickTarget) {
         SampleInstrument *si = (SampleInstrument *)instr_ ;
         float s[4] = {chanchoStickSm[0], chanchoStickSm[1], chanchoStickSm[2], chanchoStickSm[3]} ;
         eco = si->StickSend(0, eco, s) ;
         rev = si->StickSend(1, rev, s) ;
     }
     if (status && !silent && (eco > 0.0f || rev > 0.0f))
         SendBus::Get()->Add(buffer, samplecount, eco, rev) ;
     return (status && !silent);
   } else {
       return false;
   }
} ;

I_Instrument *PlayerChannel::GetInstrument() {
   return instr_ ;
} ;

void PlayerChannel::SetMute(bool muted) {
     muted_=muted ;
     if (!instr_) muteGain_=muted?0.0f:1.0f ;   // sin nada sonando: sin fundido
}

bool PlayerChannel::IsMuted() { return muted_; }

void PlayerChannel::SetVolume(fixed volume) { volume_ = volume; };

void PlayerChannel::SetHPFMode(unsigned char mode) {
    if (hpfMode_ == mode)
        return;
    hpfMode_ = mode;
    // reset state
    hpfPrevInput_[0] = hpfPrevInput_[1] = i2fp(0);
    hpfPrevOutput_[0] = hpfPrevOutput_[1] = i2fp(0);
    if (hpfMode_ == 0) {
        hpfAlpha_ = i2fp(0);
        return;
    }
    // compute alpha for one-pole HPF: alpha = RC/(RC+dt), RC=1/(2*pi*fc),
    // dt=1/fs
    float fc = (hpfMode_ == 1) ? 20.0f : 90.0f;
    float fs = 44100.0f;
    const float PI = 3.14159265358979323846f;
    float RC = 1.0f / (2.0f * PI * fc);
    float dt = 1.0f / fs;
    float alpha = RC / (RC + dt);
    hpfAlpha_ = fl2fp(alpha);
}

void PlayerChannel::SetLPFFreq(unsigned short freq) {
    if (lpfFreq_ == freq)
        return;
    lpfFreq_ = freq;
    lpfPrevOutput_[0] = lpfPrevOutput_[1] = i2fp(0);
    if (lpfFreq_ == 0) {
        lpfAlpha_ = i2fp(0);
        return;
    }
    // compute alpha for one-pole LPF: alpha = dt/(RC+dt), RC=1/(2*pi*fc),
    // dt=1/fs
    float fc = (float)lpfFreq_;
    float fs = 44100.0f;
    const float PI = 3.14159265358979323846f;
    float RC = 1.0f / (2.0f * PI * fc);
    float dt = 1.0f / fs;
    float alpha = dt / (RC + dt);
    lpfAlpha_ = fl2fp(alpha);
}

void PlayerChannel::SetMixBus(int i) {

	if (i==busIndex_) return ;

	if (mixBus_) {
		mixBus_->Remove(*this) ;
	}
    busIndex_ = i;
    mixBus_=MixerService::GetInstance()->GetMixBus(i) ;
	if (mixBus_) {
		mixBus_->Insert(*this) ;
	}
} ;

void PlayerChannel::Reset() {
    if (mixBus_) {
        mixBus_->Remove(*this) ;
    }
    // trk2als: al cerrar el proyecto sus instrumentos se borran; una voz que
    // seguía en su cola (release) no puede quedar apuntando a uno de ellos
    instr_=0 ;
    prev_=0 ;
    muted_=false ;
    muteGain_=1.0f ;
  busIndex_=-1 ;
  hpfPrevInput_[0]=hpfPrevInput_[1]=i2fp(0);
  hpfPrevOutput_[0]=hpfPrevOutput_[1]=i2fp(0);
  hpfAlpha_ = i2fp(0);
  hpfMode_ = 0;
  lpfPrevOutput_[0] = lpfPrevOutput_[1] = i2fp(0);
  lpfAlpha_ = i2fp(0);
  lpfFreq_ = 0;
};
