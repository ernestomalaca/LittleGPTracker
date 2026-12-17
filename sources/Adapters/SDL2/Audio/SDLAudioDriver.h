#ifndef _SDL_SOUND_H_
#define _SDL_SOUND_H_

#include "Services/Audio/AudioDriver.h"
#include "System/Process/Process.h"
#include <SDL2/SDL.h>

class SDLAudioDriver;

class SDLAudioDriverThread : public SysThread {
  public:
    SDLAudioDriverThread(SDLAudioDriver *driver);
    virtual ~SDLAudioDriverThread() {};
    virtual bool Execute();
    virtual void RequestTermination();
    void Notify();

  private:
    SDLAudioDriver *driver_;
    SysSemaphore *semaphore_;
};

class SDLAudioDriver : public AudioDriver {
  public:
    SDLAudioDriver(AudioSettings &settings);
    virtual ~SDLAudioDriver();

    // Sound implementation
    virtual bool InitDriver();
    virtual void CloseDriver();
    virtual bool StartDriver();
    virtual void StopDriver();
    virtual int GetPlayedBufferPercentage();
    virtual int GetSampleRate();
    virtual bool Interlaced() { return true; };
    virtual double GetStreamTime();
    // Additional
    void OnChunkDone(Uint8 *stream, int len);
    // trk2als: cambiar de salida en vivo ("" = la de la consola, 0 = cerrar)
    static bool sdlOutSwitch(const char *dev);
    bool switchOutput(const char *dev);
    static SDLAudioDriver *sdlDriver_;
    bool opened_;

  private:
    int fragSize_; // Actual fragsize used by the driver
  public:
    virtual int BlockFrames() { return fragSize_ / 4; }   // trk2als: lo que de verdad pide SDL
    // trk2als: la fila con SUS bufferPos_ / bufferSize_ (las de AudioDriver
    // quedan tapadas por estas y nunca se llenan: la fila salía en millones
    // y Link calculaba con horas de latencia)
    virtual int QueuedFrames();
  protected:
    char *unalignedMain_;
    char *mainBuffer_;
    char *miniBlank_;
    int bufferPos_;
    int bufferSize_;
    int sampleRate_;
    SDLAudioDriverThread *thread_;
    Uint32 startTime_;
};

#endif
