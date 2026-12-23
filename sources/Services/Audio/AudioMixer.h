#ifndef _AUDIO_MIXER_H_
#define _AUDIO_MIXER_H_

#include "Application/Instruments/WavFileWriter.h"
#include "AudioModule.h"
#include "Foundation/T_SimpleList.h"
#include <string>

struct SoftClipData {
    float alpha;
	float alpha23;
	float alphaInv;
	float gainCmp;
};

class AudioMixer: public AudioModule,public T_SimpleList<AudioModule> {
public:
	AudioMixer(const char *name) ;
	virtual ~AudioMixer() ;
	virtual bool Render(fixed *buffer,int samplecount) ;
	void SetFileRenderer(const char *path) ;
	void EnableRendering(bool enable) ;
	void SetVolume(fixed volume) ;
    unsigned int GetPeakLevel() const { return peakMixerLevel_; }
    unsigned int GetPreMasterVolumePeakLevel() const {
        return preMasterVolumePeakLevel_;
    }
    virtual void SetSoftclip(int clip, int gain);
    virtual void SetMasterVolume(int volume) ;
	virtual bool Clipped() ;
	// trk2als: lo sumado, antes del volumen (el master: sus efectos)
	virtual void PreVolume(fixed *buffer,int samplecount) {}
	// trk2als: cuál de los módulos se calcula primero (-1: en orden). Sumar
	// no depende del orden; el sidechain sí (el bombo, antes que quien lo oye)
	virtual int FirstModule(int samplecount) { return -1 ; }
	
private:
  fixed hardClip(fixed sample);
  fixed softClip(fixed sample);
  bool enableRendering_;
  std::string renderPath_;
  WavFileWriter *writer_;
  fixed volume_;
  std::string name_;
  SoftClipData softClipData_[4];
  int softclip_;
  int softclipGain_;
  int masterVolume_;
  float dampCur_;   // trk2als: el volumen master que suena (va en rampa hacia el nuevo)
  bool clipped_;
  unsigned int peakMixerLevel_;
  unsigned int preMasterVolumePeakLevel_;
};
#endif
