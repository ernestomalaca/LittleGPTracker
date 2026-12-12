#ifndef _MIXER_SERVICE_H_
#define _MIXER_SERVICE_H_

#ifdef SDL2
#include <SDL2/SDL.h>
#else
#include <SDL/SDL.h>
#endif
#include "Application/Commands/CommandDispatcher.h" // Would be better done externally and call an API here
#include "Foundation/Observable.h"
#include "Foundation/T_Singleton.h"
#include "Services/Audio/AudioMixer.h"
#include "Services/Audio/AudioOut.h"
#include "MixBus.h"

enum MixerServiceRenderMode {
    MSRM_PLAYBACK,
    MSRM_STEREO,
    MSRM_STEMS,
};

#define MAX_BUS_COUNT 10

class MixerService: 
      public T_Singleton<MixerService>,
      public Observable,
      public I_Observer,
      public CommandExecuter      
{

public:
	MixerService() ;
	virtual ~MixerService() ;

	bool Init() ;
	void Close() ;

	bool Start() ;
	void Stop() ;

    MixBus *GetMixBus(int i);
    unsigned int GetMasterPeakLevel() const;

    virtual void Update(Observable &o, I_ObservableData *d);

    void OnPlayerStart();
    void OnPlayerStop() ;

	bool Clipped() ;
    void SetPregain(int);
    void SetSoftclip(int, int);
    void SetMasterVolume(int);
    void SetRenderMode(int);
    bool IsRendering();
    int GetPlayedBufferPercentage() ;
	
	virtual void Execute(FourCC id,float value) ;

	AudioOut *GetAudioOut() ;

	void Lock() ;
	void Unlock() ;
	int ReleaseAll() ;        // suelta el candado si es de este hilo (devuelve cuántas veces)
	void Reacquire(int n) ;
	void Debug(int &depth, unsigned long &owner) { depth = depth_ ; owner = (unsigned long)owner_ ; }
	unsigned long BuffersMixed() const { return mixed_ ; }
	// lo más que el audio esperó el candado / tardó en mezclar desde la última vez (ms)
	void TakeMax(unsigned &wait, unsigned &work) { wait = maxWait_ ; work = maxWork_ ; maxWait_ = 0 ; maxWork_ = 0 ; }

protected:
	void toggleRendering(bool enable) ;
private:
	int sliceLeft_ ;   // trk2als: lo que falta de la rebanada (el audio va de a bloques)
  void initRendering(MixerServiceRenderMode);
  AudioOut *out_;
  MasterBus master_;   // trk2als: con sus efectos
  MixBus bus_[MAX_BUS_COUNT];
  MixerServiceRenderMode mode_;
  SDL_mutex *sync_;
  int depth_;
  SDL_threadID owner_;
  volatile unsigned long mixed_;
  volatile unsigned maxWait_, maxWork_;
  bool isRendering_;
} ;
#endif
