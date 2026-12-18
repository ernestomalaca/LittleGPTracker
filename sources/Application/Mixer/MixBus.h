#ifndef _MIX_BUS_H_
#define _MIX_BUS_H_

#include "Services/Audio/AudioMixer.h"

class MixBus: public AudioMixer {
public:
	MixBus():AudioMixer("bus") {} ;
	virtual ~MixBus() {} ;
} ;

// trk2als: el master: lo de las pistas y los envíos, y luego sus efectos
class MasterBus: public MixBus {
public:
	virtual void PreVolume(fixed *buffer,int samplecount) ;
	virtual int FirstModule(int samplecount) ;   // trk2als: la pista del bombo del DUCK, primero
} ;
#endif
