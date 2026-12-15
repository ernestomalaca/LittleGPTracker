#include "AudioWatch.h"
#include "Application/Instruments/Sticks.h"
#include "MixerService.h"
#include "Application/Player/SyncMaster.h"
#include "SendBus.h"
#include "Application/Audio/DummyAudioOut.h"
#include "Application/Model/Config.h"
#include "Application/Model/Mixer.h"
#include "Application/Model/Project.h"
#include "Services/Audio/Audio.h"
#include "Services/Audio/AudioDriver.h"
#include "Services/Midi/MidiService.h"
#include "System/Console/Trace.h"

MixerService::MixerService() : out_(0), sync_(0), depth_(0), owner_(0), mixed_(0), maxWait_(0), maxWork_(0), isRendering_(false) {
    mode_ = MSRM_PLAYBACK;
    sliceLeft_ = 0;
};

MixerService::~MixerService(){};

/*
 * initializes the mixer service, config changes depending if we're in sequencer or render mode
 */
bool MixerService::Init() {
    // create the output depending on rendering mode
    out_ = 0;
	switch (mode_) {
    case MSRM_STEREO:
    case MSRM_STEMS:
        out_ = new DummyAudioOut();
        break;
    default:
        Audio *audio = Audio::GetInstance();
        out_ = audio->GetFirst();
        break;
	}

	for (int i=0;i<MAX_BUS_COUNT;i++) {
		master_.Insert(bus_[i]);
	}
	master_.Insert(*SendBus::Get());   // trk2als: al final: lo que devuelven los efectos de envío

	bool result = false;
	if (out_) {
		result = out_->Init();
		if (result) {
			out_->Insert(master_);
		}

        initRendering(mode_);
        out_->AddObserver(*MidiService::GetInstance());
	}

	sync_=SDL_CreateMutex();
	NAssert(sync_);

	if (result) {
		Trace::Log("MixerService", "output initialized");
	} else {
		Trace::Log("MixerService", "failed to initialize output");
	}
	return (result);
};

void MixerService::initRendering(MixerServiceRenderMode mode) {
    switch(mode) {
    case MSRM_PLAYBACK:
        break;
    case MSRM_STEREO:
        out_->SetFileRenderer("project:mixdown.wav");
        break;
    case MSRM_STEMS:
        for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
            char buffer[1024];
            sprintf(buffer, "project:channel%d.wav", i);
            bus_[i].SetFileRenderer(buffer);
        }
        break;
    }
}

void MixerService::Close() {
	if (out_) {
    out_->RemoveObserver(*MidiService::GetInstance());
		out_->Close() ;
		out_->Empty() ;
		master_.Empty() ;

		switch(mode_) {
        case MSRM_STEMS:
        case MSRM_STEREO:
            break;
        default:
            break;
        }
    }
   for (int i=0;i<MAX_BUS_COUNT;i++) {
	   bus_[i].Empty() ;
   }
	out_=0 ;
	SDL_DestroyMutex(sync_) ;
	sync_=0 ;
} ;

void MixerService::SetRenderMode(int mode) {
    mode_ = MixerServiceRenderMode(mode);
}

bool MixerService::IsRendering() { return isRendering_; }

bool MixerService::Start() {
    MidiService::GetInstance()->Start();
    if (out_) {
        out_->AddObserver(*this);
        out_->Start();
     }
	return true ;
} ;

void MixerService::Stop() {
	MidiService::GetInstance()->Stop() ;
     if (out_) {
      out_->Stop() ;
      out_->RemoveObserver(*this) ;
     }
}

MixBus *MixerService::GetMixBus(int i) { return &(bus_[i]); }

unsigned int MixerService::GetMasterPeakLevel() const {
    return master_.GetPeakLevel();
}

void MixerService::Update(Observable &o, I_ObservableData *d) {
    AudioDriver::Event *event = (AudioDriver::Event *)d;
    if (event->type_ == AudioDriver::Event::ADET_BUFFERNEEDED) {
        Uint32 a = SDL_GetTicks();
        AudioWatchWaitBegin();
        Lock();
        AudioWatchWaitEnd();
        Uint32 b = SDL_GetTicks();
        int block = out_->BlockSize();
        if (block <= 0) {   // como era: una rebanada (1/6 de paso) por pedido
            MidiService::blockMode_ = false;
            mixed_++;
            chanchoStickAudioTick();   // trk2als: las palancas, una vez por rebanada
            SetChanged();
            NotifyObservers();
            out_->Trigger();
        } else {
            // trk2als: un bloque fijo por pedido (el que pide la salida). La
            // canción avanza de a rebanada: cuando una empieza dentro del
            // bloque, el Player hace lo suyo ahí y se sigue calculando. Lo que
            // se toca en vivo entra en el siguiente bloque (unos ms), no
            // hasta que se acaban las rebanadas ya calculadas
            MidiService::blockMode_ = true;
            MidiService::GetInstance()->AdvancePlayQueue();   // (el MIDI de este bloque)
            SyncMaster *sync = SyncMaster::GetInstance();
            out_->BeginBlock();
            int done = 0;
            while (done < block) {
                bool first = false;
                if (sliceLeft_ <= 0) {
                    mixed_++;
                    chanchoStickAudioTick();
                    SetChanged();
                    NotifyObservers();   // (el Player: la rebanada que empieza)
                    sliceLeft_ = out_->StartSlice();
                    if (sliceLeft_ <= 0) sliceLeft_ = block;
                    first = true;
                }
                int n = block - done < sliceLeft_ ? block - done : sliceLeft_;
                sync->SetSliceStartPart(first);
                out_->RenderPart(done, n);
                sliceLeft_ -= n;
                done += n;
            }
            sync->SetSliceStartPart(true);
            out_->EndBlock();
        }
        Unlock();
        AudioWatchMixDone();
        Uint32 c = SDL_GetTicks();
        // trk2als: para el log: lo más que esperó el candado y lo más que tardó en mezclar
        if (b - a > maxWait_) maxWait_ = b - a;
        if (c - b > maxWork_) maxWork_ = c - b;
    }
}

bool MixerService::Clipped() {
     return out_->Clipped() ;
} ;

void MixerService::SetPregain(int vol) {
    Mixer *mixer = Mixer::GetInstance();

    fixed masterVolume = fp_mul(i2fp(vol), fl2fp(0.01f));

    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
        bus_[i].SetVolume(masterVolume);
  }
};

void MixerService::SetSoftclip(int clip, int gain) {
    out_->SetSoftclip(clip, gain);
}

void MixerService::SetMasterVolume(int attn) { out_->SetMasterVolume(attn); }

int MixerService::GetPlayedBufferPercentage() {
	return out_->GetPlayedBufferPercentage() ;
}

void MixerService::toggleRendering(bool enable) {
    isRendering_ = enable;
    switch (mode_) {
    case MSRM_PLAYBACK:
        initRendering(MSRM_PLAYBACK);
        break;
    case MSRM_STEREO:
        initRendering(MSRM_STEREO);
        out_->EnableRendering(enable);
        break;
    case MSRM_STEMS:
        initRendering(MSRM_STEMS);
        for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
            bus_[i].EnableRendering(enable);
        };
        break;
    }
}

void MixerService::OnPlayerStart() {
	toggleRendering(true) ;
} ;

void MixerService::OnPlayerStop() {
	toggleRendering(false) ;
} ;

void MixerService::Execute(FourCC id,float value) {
     if (value>0.5) {
        Audio *audio=Audio::GetInstance() ;
        int volume=audio->GetMixerVolume() ;
        switch(id) {
           case TRIG_VOLUME_INCREASE:
                if (volume<100) volume+=1 ;
                break ;
           case TRIG_VOLUME_DECREASE:
                if (volume>0) volume-=1 ;
                break ;                       
        } ;
        audio->SetMixerVolume(volume) ;
     } ;
}

AudioOut *MixerService::GetAudioOut() {
	return out_ ;
} ;


void MixerService::Lock() {
	if (!sync_) return ;
	SDL_LockMutex(sync_) ;
	SDL_threadID me = SDL_ThreadID() ;
	if (depth_ > 0 && owner_ == me) depth_++ ;
	else { owner_ = me ; depth_ = 1 ; }
}

// trk2als: un Unlock sin su Lock (de este hilo) se ignora: antes descuadraba
// la cuenta y el candado parecía libre cuando la interfaz lo tenía
void MixerService::Unlock() {
	if (!sync_) return ;
	if (depth_ <= 0 || owner_ != SDL_ThreadID()) {
		static int told = 0 ;
		if (told++ < 3) Trace::Log("AUDIO", "candado: Unlock sin Lock (ignorado)") ;
		return ;
	}
	if (--depth_ == 0) owner_ = 0 ;
	SDL_UnlockMutex(sync_) ;
}

// trk2als: cada botón llega con el mezclador trabado (así venía de LGPT).
// Lo que tarda (leer los samples de un kit) suelta el candado mientras
// espera, para que el audio siga mezclando; si no, se queda sin turno.
int MixerService::ReleaseAll() {
	if (!sync_ || depth_ == 0 || owner_ != SDL_ThreadID()) return 0 ;
	int n = depth_ ;
	for (int i = 0; i < n; i++) Unlock() ;
	return n ;
}

void MixerService::Reacquire(int n) {
	for (int i = 0; i < n; i++) Lock() ;
}

// --- trk2als: AudioWatch ----------------------------------------------------
static volatile Uint32 awLastOut = 0, awLastMix = 0, awWaitSince = 0 ;
static volatile Uint32 awOutGap = 0, awMixGap = 0, awLockWait = 0 ;

// (y por segundo, para la línea [AUDIO] del registro)
static volatile Uint32 secOutGap = 0, secMixGap = 0, secLockWait = 0 ;
void AudioWatchSecond(unsigned &outGap, unsigned &mixGap, unsigned &lockWait) {
	outGap = secOutGap ; mixGap = secMixGap ; lockWait = secLockWait ;
	secOutGap = secMixGap = secLockWait = 0 ;
}

#ifdef __linux__
#include <sys/resource.h>
#include <sched.h>
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
static bool awSlurp(const char *path, char *buf, int size) {
	int fd = ::open(path, O_RDONLY) ;
	if (fd < 0) return false ;
	int n = (int)::read(fd, buf, size - 1) ;
	::close(fd) ;
	if (n <= 0) return false ;
	buf[n] = 0 ;
	return true ;
}
#endif
struct AwEv {
	Uint32 at ; unsigned gap, inside, mixAgo, stageMs ; int mixState, cpu ;
	long kicked, yielded, majflt, minflt ; const char *stage ;
	int empty ;   // 1: no es un hueco, es un vacio (la salida pidio y no habia bloque listo)
} ;
static AwEv awEv[32] ;
static volatile int awEvW = 0, awEvR = 0 ;
static volatile const char *awStage = "arranque" ;
static volatile Uint32 awStageAt = 0, awOutInside = 0, awOutEntry = 0 ;
static volatile int awMixing = 0 ;

void AudioWatchStage(const char *stage) { awStage = stage ; awStageAt = SDL_GetTicks() ; }

void AudioWatchOut() {
	Uint32 now = SDL_GetTicks() ;
	Uint32 gap = awLastOut ? now - awLastOut : 0 ;
	if (gap > secOutGap) secOutGap = gap ;
	if (gap > awOutGap) awOutGap = gap ;
	awLastOut = now ;
	awOutEntry = now ;
#if defined(__linux__) && defined(RUSAGE_THREAD)
	// (lo que le pasó a este hilo desde el pedido anterior)
	static long lk = 0, ly = 0, lmj = 0, lmn = 0 ;
	struct rusage ru ;
	if (getrusage(RUSAGE_THREAD, &ru) == 0) {
		if (gap >= 9 && ((awEvW + 1) & 31) != awEvR) {   // (un bloque son 5.8 ms; con 2 de reserva, 9 ya es estar al filo)
			AwEv &e = awEv[awEvW] ;
			e.empty = 0 ;
			e.at = now ; e.gap = gap ; e.inside = awOutInside ;
			e.mixAgo = awLastMix ? now - awLastMix : 0 ;
			e.mixState = awWaitSince ? 1 : (awMixing ? 2 : 0) ;
			e.cpu = sched_getcpu() ;
			e.kicked = ru.ru_nivcsw - lk ; e.yielded = ru.ru_nvcsw - ly ;
			e.majflt = ru.ru_majflt - lmj ; e.minflt = ru.ru_minflt - lmn ;
			e.stage = (const char *)awStage ; e.stageMs = now - awStageAt ;
			__sync_synchronize() ;
			awEvW = (awEvW + 1) & 31 ;
		}
		lk = ru.ru_nivcsw ; ly = ru.ru_nvcsw ; lmj = ru.ru_majflt ; lmn = ru.ru_minflt ;
	}
#endif
}
void AudioWatchOutEnd() { awOutInside = SDL_GetTicks() - awOutEntry ; }

// trk2als: la salida pidió audio y no había bloque listo (un vacío): se
// anota cuánto llevaba el mezclador sin entregar y en qué andaba, para
// saber si el atraso fue suyo o de la tarjeta de sonido
void AudioWatchEmpty() {
	if (((awEvW + 1) & 31) == awEvR) return ;
	Uint32 now = SDL_GetTicks() ;
	AwEv &e = awEv[awEvW] ;
	e.empty = 1 ;
	e.at = now ; e.gap = now - awOutEntry ; e.inside = 0 ;
	e.mixAgo = awLastMix ? now - awLastMix : 0 ;
	e.mixState = awWaitSince ? 1 : (awMixing ? 2 : 0) ;
	e.cpu = -1 ; e.kicked = e.yielded = e.majflt = e.minflt = 0 ;
	e.stage = (const char *)awStage ; e.stageMs = now - awStageAt ;
	__sync_synchronize() ;
	awEvW = (awEvW + 1) & 31 ;
}

// la pantalla: lo anotado, más cómo andaba el sistema entero en ese rato
void AudioWatchEvents() {
#ifdef __linux__
	static Uint32 lastStat = 0 ;
	static unsigned long long st[8], stPrev[8] ;
	static long pmj = 0 ;
	Uint32 now = SDL_GetTicks() ;
	bool pending = awEvR != awEvW ;
	if (!pending && now - lastStat < 1000) return ;
	unsigned long long cur[8] = {0,0,0,0,0,0,0,0} ;
	char sb[256] ;
	if (awSlurp("/proc/stat", sb, sizeof(sb))) sscanf(sb, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", cur, cur+1, cur+2, cur+3, cur+4, cur+5, cur+6, cur+7) ;
	if (!pending || !lastStat) { for (int i = 0 ; i < 8 ; i++) { stPrev[i] = lastStat ? st[i] : cur[i] ; st[i] = cur[i] ; } lastStat = now ? now : 1 ; if (!pending) return ; }
	struct rusage ru ; long mj = 0 ;
	if (getrusage(RUSAGE_SELF, &ru) == 0) { mj = ru.ru_majflt - pmj ; pmj = ru.ru_majflt ; }
	char fr[64] = "" ; int fl = 0 ;
	for (int c = 0 ; c < 4 ; c++) {
		char path[80] ; snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", c) ;
		long khz = 0 ;
		if (awSlurp(path, sb, sizeof(sb))) khz = atol(sb) ;
		fl += snprintf(fr + fl, sizeof(fr) - fl, "%s%ld", c ? "/" : "", khz / 1000) ;
	}
	while (awEvR != awEvW) {
		AwEv &e = awEv[awEvR] ;
		static const char *ms[3] = {"libre", "esperando candado", "mezclando"} ;
		if (e.empty) {
			fprintf(stderr, "[VACIO] %lu no habia bloque listo | mezclador %s, ultimo bloque hace %u ms | pantalla: %s desde %u ms\n",
			        (unsigned long)e.at, ms[e.mixState], e.mixAgo, e.stage, e.stageMs) ;
			awEvR = (awEvR + 1) & 31 ;
			continue ;
		}
		fprintf(stderr, "[CORTE] %lu hueco %u ms (dentro %u) | salida: nucleo %d, expulsada %ld, cedio %ld, fallas disco %ld mem %ld | mezclador %s, ultimo bloque hace %u ms | pantalla: %s desde %u ms\n",
		        (unsigned long)e.at, e.gap, e.inside, e.cpu, e.kicked, e.yielded, e.majflt, e.minflt, ms[e.mixState], e.mixAgo, e.stage, e.stageMs) ;
		awEvR = (awEvR + 1) & 31 ;
	}
	// centésimas de segundo de los 4 núcleos desde hace 1-2 s: usuario, sistema, esperando disco, interrupciones
	fprintf(stderr, "[CORTE] sistema (desde hace %u ms): usuario %llu sistema %llu libre %llu espera-disco %llu irq %llu | fallas disco del proceso %ld | MHz %s\n",
	        (unsigned)(now - lastStat) + 1000, cur[0] + cur[1] - stPrev[0] - stPrev[1], cur[2] - stPrev[2], cur[3] - stPrev[3], cur[4] - stPrev[4],
	        cur[5] + cur[6] - stPrev[5] - stPrev[6], mj, fr) ;
#endif
}
void AudioWatchWaitBegin() { awWaitSince = SDL_GetTicks() ; }
void AudioWatchWaitEnd() {
	Uint32 w = SDL_GetTicks() - awWaitSince ;
	if (w > awLockWait) awLockWait = w ;
	if (w > secLockWait) secLockWait = w ;
	awWaitSince = 0 ;
	awMixing = 1 ;
}
void AudioWatchMixDone() {
	Uint32 now = SDL_GetTicks() ;
	awMixing = 0 ;
	if (awLastMix && now - awLastMix > awMixGap) awMixGap = now - awLastMix ;
	if (awLastMix && now - awLastMix > secMixGap) secMixGap = now - awLastMix ;
	awLastMix = now ;
}
void AudioWatchReset() { awOutGap = awMixGap = awLockWait = 0 ; }
void AudioWatchTake(unsigned &outGap, unsigned &mixGap, unsigned &lockWait) {
	Uint32 now = SDL_GetTicks() ;
	// lo que va del hueco actual también cuenta
	Uint32 o = awOutGap, m = awMixGap, l = awLockWait ;
	if (awLastOut && now - awLastOut > o) o = now - awLastOut ;
	if (awLastMix && now - awLastMix > m) m = now - awLastMix ;
	Uint32 ws = awWaitSince ;
	if (ws && now - ws > l) l = now - ws ;
	outGap = o ; mixGap = m ; lockWait = l ;
}
