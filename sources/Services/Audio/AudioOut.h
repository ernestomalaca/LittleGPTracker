#ifndef _AUDIO_OUT_H_
#define _AUDIO_OUT_H_

#include "AudioMixer.h"
#include "Foundation/Observable.h"
#include "Application/Instruments/WavFileWriter.h"

class AudioDriver ;

#define MIX_BUFFER_SIZE 40000

class AudioOut: public AudioMixer,public Observable {
public:
   AudioOut() ;
   virtual ~AudioOut() ;
   virtual bool Init()=0 ;
   virtual void Close()=0 ;
   virtual bool Start()=0 ;
   virtual void Stop()=0 ;

   virtual void SetMasterVolume(int volume) = 0;

   virtual void Trigger()=0 ;

   // trk2als: el audio de a bloques fijos (lo que pide la salida), no de a
   // rebanada (1/6 de paso, que depende del tempo): así lo que se toca en vivo
   // entra en el siguiente bloque y no hasta 2 rebanadas después. La rebanada
   // sigue siendo el reloj de la canción. 0 = este AudioOut no lo hace
   virtual int BlockSize() { return 0 ; }
   virtual void BeginBlock() {}
   virtual int StartSlice() { return 0 ; }          // cuántas muestras dura la rebanada que empieza
   virtual void RenderPart(int offset,int n) {}
   virtual void EndBlock() {}

   virtual int GetPlayedBufferPercentage()=0 ;

	virtual std::string GetAudioAPI()=0 ;
	virtual std::string GetAudioDevice()=0 ;
	virtual int GetAudioBufferSize()=0 ;
	virtual int GetAudioRequestedBufferSize()=0 ;
	virtual int GetAudioPreBufferCount()=0 ;

	virtual double GetStreamTime() =0 ;
protected:

	// write here the part that gets the float sample size
	// and computes accumulated integer count

   int getPlaySampleCount() ;
   int nextSliceCount() ;   // (igual, sin contarlas como calculadas: eso lo hace RenderPart)

private:
	float sampleOffset_ ;

} ;
#endif
