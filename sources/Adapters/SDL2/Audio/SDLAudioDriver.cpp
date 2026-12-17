#include "SDLAudioDriver.h"
#ifdef __linux__
#include <glob.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#endif
#include "Services/Midi/MidiService.h"
#include "Services/Time/TimeService.h"
#include "System/Console/Trace.h"
#include "System/System/System.h"
#include "Application/Model/Config.h"
#include "Application/Mixer/AudioWatch.h"
#include "Application/Player/AudioIO.h"
#include <string.h>
#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <errno.h>
#endif

// trk2als: los hilos del audio en tiempo real (SCHED_FIFO), para que copiar
// samples a la tarjeta u otra carga del sistema no los deje sin turno (se
// oían huecos). Si el sistema no lo permite, sigue como antes.
// config.xml: <AUDIORT value="NO"/> lo apaga
static void audioRealtime(const char *who, int prio) {
#if defined(__linux__)
    const char *cfg = Config::GetInstance()->GetValue("AUDIORT");
    if (cfg && !strcmp(cfg, "NO")) return;
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = prio;
    int r = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    if (r == 0) Trace::Log("AUDIO", "%s en tiempo real (FIFO %d)", who, prio);
    else Trace::Log("AUDIO", "%s sin tiempo real (error %d)", who, r);
#endif
}

// trk2als: todo el programa (y sus bibliotecas) en la memoria, fijo: si
// Linux sacaba de la RAM un pedazo de código y el audio lo necesitaba,
// esperaba a la tarjeta SD (unos 140 ms cuando la tarjeta está ocupada, p. ej.
// copiando archivos por la red) y el audio tronaba. Solo lo que ya está
// cargado (MCL_CURRENT): lo que se cargue después (samples) es memoria normal,
// que sin swap nunca sale. Necesita permiso (el lanzador lo pide con prlimit);
// sin él, todo sigue como antes. config.xml: <MEMLOCK value="NO"/> lo apaga
// trk2als (8 dic): con MCL_CURRENT a secas, mlockall tocaba TODA la memoria
// ya pedida (samples del proyecto, búferes reservados) para meterla en la
// RAM: con VILLERA el audio tardó 19 s en arrancar. Con MCL_ONFAULT solo se
// fija lo que ya está en la RAM (y lo demás al usarse), sin tocar nada. Una
// sola vez: al abrir otro proyecto no hace falta repetirlo
#ifndef MCL_ONFAULT
#define MCL_ONFAULT 4
#endif
static void lockMemory() {
#if defined(__linux__)
    static bool done = false;
    if (done) return;
    done = true;
    const char *cfg = Config::GetInstance()->GetValue("MEMLOCK");
    if (cfg && !strcmp(cfg, "NO")) return;
    unsigned long t0 = SDL_GetTicks();
    int r = mlockall(MCL_CURRENT | MCL_ONFAULT);
    bool onfault = r == 0;
    if (r != 0 && errno == EINVAL) r = mlockall(MCL_CURRENT);   // (kernel viejo)
    if (r == 0) Trace::Log("AUDIO", "memoria fijada%s en %lu ms (el audio no espera a la tarjeta)",
                           onfault ? " (al usarse)" : "", (unsigned long)(SDL_GetTicks() - t0));
    else Trace::Log("AUDIO", "memoria sin fijar (error %d)", errno);
#endif
}

void sdl_callback(void *userdata, Uint8 *stream, int len) {
    static __thread bool rt = false;   // (por hilo: al cambiar de salida, SDL hace otro)
    if (!rt) { rt = true; audioRealtime("la salida de audio", 70); }
    AudioWatchOut();
    SDLAudioDriver *sound = (SDLAudioDriver *)userdata;
    sound->OnChunkDone(stream, len);
    AudioWatchOutEnd();
};

SDLAudioDriverThread::SDLAudioDriverThread(SDLAudioDriver *driver) {
    // Uncap the semaphore to prevent dropped requests during long OS stalls.
    semaphore_ = SysSemaphore::Create(0, 1024);
    driver_ = driver;
};

bool SDLAudioDriverThread::Execute() {
    audioRealtime("el mezclador", 60);
    while (!shouldTerminate()) {
        semaphore_->Wait();
        driver_->OnNewBufferNeeded();
    };
    SysSemaphore *semaphore = semaphore_;
    semaphore_ = 0;
    delete semaphore;
    return true;
};

void SDLAudioDriverThread::Notify() {
    if (semaphore_) {
        semaphore_->Post();
    }
};

void SDLAudioDriverThread::RequestTermination() {
    SysThread::RequestTermination();
    // post to be sure we're not locked
    semaphore_->Post();
    // Wait for thread to finish
    SDL_Delay(10);
}

//-------------------------------------------------------------------------------------------------

SDLAudioDriver::SDLAudioDriver(AudioSettings &settings)
    : AudioDriver(settings), unalignedMain_(0), miniBlank_(0) {
    isPlaying_ = false;
    thread_ = 0;
    opened_ = false;
}

SDLAudioDriver::~SDLAudioDriver() {}

struct SDL_AudioSpec input;
struct SDL_AudioSpec returned;

// trk2als: cambiar de salida en vivo (Proyecto > Audio, o se desconectó la
// interfaz). "" = la de la consola (la de siempre), 0 = cerrarla
SDLAudioDriver *SDLAudioDriver::sdlDriver_ = 0;
bool SDLAudioDriver::sdlOutSwitch(const char *dev) {
    return sdlDriver_ ? sdlDriver_->switchOutput(dev) : false;
}

bool SDLAudioDriver::switchOutput(const char *dev) {
    if (opened_) {
        SDL_PauseAudio(1);   // (espera a que termine el bloque que suena)
        SDL_CloseAudio();
        opened_ = false;
    }
    if (!dev) return true;   // desactivada: nada suena ni avanza
    int ret = -1;
#ifdef __linux__
    if (*dev) {
        SDL_setenv("AUDIODEV", dev, 1);
        ret = SDL_OpenAudio(&input, &returned);
        Trace::Log("AUDIO", "cambio a %s: %s", dev, ret == 0 ? "bien" : SDL_GetError());
    }
    if (ret != 0) {   // la de la consola: la primera tarjeta que suene
        glob_t g;
        if (glob("/proc/asound/card*/pcm0p", 0, 0, &g) == 0) {
            for (size_t i = 0; i < g.gl_pathc && ret != 0; i++) {
                int card = -1;
                if (sscanf(g.gl_pathv[i], "/proc/asound/card%d/", &card) != 1) continue;
                char usb[64];
                snprintf(usb, sizeof(usb), "/proc/asound/card%d/usbid", card);
                if (access(usb, F_OK) == 0) continue;   // (las USB no)
                char d[32];
                snprintf(d, sizeof(d), "plughw:%d,0", card);
                SDL_setenv("AUDIODEV", d, 1);
                ret = SDL_OpenAudio(&input, &returned);
                Trace::Log("AUDIO", "cambio a %s: %s", d, ret == 0 ? "bien" : SDL_GetError());
            }
            globfree(&g);
        }
    }
#endif
    if (ret != 0) {
        unsetenv("AUDIODEV");
        ret = SDL_OpenAudio(&input, &returned);
    }
    if (ret != 0) {
        Trace::Error("AUDIO", "sin salida: %s", SDL_GetError());
        return false;
    }
    opened_ = true;
    if ((int)returned.size > fragSize_) {   // (otro tamaño de bloque: más lugar)
        Trace::Log("AUDIO", "bloque de %d (antes %d)", returned.size, fragSize_);
        char *m = (char *)SYS_MALLOC(returned.size + SOUND_BUFFER_MAX);
        char *b = (char *)malloc(returned.size);
        if (m && b) {
            memset(b, 0, returned.size);
            SYS_FREE(unalignedMain_);
            free(miniBlank_);
            unalignedMain_ = m;
            mainBuffer_ = m;
            miniBlank_ = b;
        }
    }
    fragSize_ = returned.size;
    bufferPos_ = 0;
    bufferSize_ = 0;
    SDL_PauseAudio(0);
    return true;
}

bool SDLAudioDriver::InitDriver() {

    // set sound
    input.freq = settings_.sampleRate_;
    input.format = AUDIO_S16SYS;
    input.channels = 2;
    input.callback = sdl_callback;
    input.samples = settings_.bufferSize_;
    input.userdata = this;

    SDL_SetHint("SDL_APP_NAME", "LittleGPTracker");
    SDL_SetHint("SDL_AUDIO_DEVICE_APP_NAME", "LittleGPTracker");

    // On my machine this wasn't working.
    // SDL_AudioDeviceID deviceId =
    // SDL_OpenAudioDevice(NULL,0,&input,&returned,0); The above may return 0
    // meaning an error or success.
    int ret = -1;
    sdlDriver_ = this;
    AudioOutSwitch = sdlOutSwitch;
#ifdef __linux__
    {   // trk2als: la salida elegida en Proyecto > Audio (si está conectada)
        std::string want = AudioIO::OutputAlsa();
        if (!want.empty()) {
            SDL_setenv("AUDIODEV", want.c_str(), 1);
            ret = SDL_OpenAudio(&input, &returned);
            Trace::Log("AUDIO", "salida elegida %s: %s", want.c_str(), ret == 0 ? "bien" : SDL_GetError());
            if (ret != 0) unsetenv("AUDIODEV");
        }
    }
    // trk2als: con latencia baja o media, la tarjeta directo: la salida por
    // defecto del sistema (dmix) impone bloques de 1024 y con poca reserva
    // hace clicks. Si no se puede (otro programa la usa), la de siempre
    if (ret != 0 && settings_.bufferSize_ < 1024 && !SDL_getenv("AUDIODEV")) {
        glob_t g;
        if (glob("/proc/asound/card*/pcm0p", 0, 0, &g) == 0) {
            for (size_t i = 0; i < g.gl_pathc && ret != 0; i++) {
                int card = -1;
                if (sscanf(g.gl_pathv[i], "/proc/asound/card%d/", &card) != 1) continue;
                char dev[32];
                snprintf(dev, sizeof(dev), "plughw:%d,0", card);
                SDL_setenv("AUDIODEV", dev, 1);
                ret = SDL_OpenAudio(&input, &returned);
                Trace::Log("AUDIO", "directo %s: %s", dev, ret == 0 ? "bien" : SDL_GetError());
            }
            globfree(&g);
        }
        if (ret != 0) unsetenv("AUDIODEV");
    }
#endif
    if (ret != 0) ret = SDL_OpenAudio(&input, &returned);
#ifdef __linux__
    // trk2als: un aparato USB que se anuncia como tarjeta de sonido (un
    // teclado MIDI como el MiniLab) puede volverse la salida por defecto sin
    // tener salida de audio. Si falla, la primera tarjeta que sí suena
    if (ret != 0) {
        Trace::Log("AUDIO", "salida por defecto: %s; se busca otra", SDL_GetError());
        glob_t g;
        if (glob("/proc/asound/card*/pcm0p", 0, 0, &g) == 0) {
            for (size_t i = 0; i < g.gl_pathc && ret != 0; i++) {
                int card = -1;
                if (sscanf(g.gl_pathv[i], "/proc/asound/card%d/", &card) != 1) continue;
                char dev[32];
                snprintf(dev, sizeof(dev), "plughw:%d,0", card);
                SDL_setenv("AUDIODEV", dev, 1);
                ret = SDL_OpenAudio(&input, &returned);
                Trace::Log("AUDIO", "probando %s: %s", dev, ret == 0 ? "bien" : SDL_GetError());
            }
            globfree(&g);
        }
    }
#endif
    if (ret != 0) {
        Trace::Error("AUDIO", "Couldn't open sdl audio: %s", SDL_GetError());
        return false;
    }
    opened_ = true;
    const char *driverName = SDL_GetCurrentAudioDriver();

    fragSize_ = returned.size;
    sampleRate_ = returned.freq;
    // Allocates a rotating sound buffer
    unalignedMain_ = (char *)SYS_MALLOC(fragSize_ + SOUND_BUFFER_MAX);
    // Make sure the buffer is aligned
#ifdef _64BIT
    mainBuffer_ = (char *)unalignedMain_;
#else
    mainBuffer_ = (char *)((((int)unalignedMain_) + 1) & (0xFFFFFFFC));
#endif

    Trace::Log("AUDIO", "%s successfully opened with %d samples %d", driverName,
               fragSize_ / 4, returned.freq);

    // Create mini blank buffer in case of underruns

    miniBlank_ = (char *)malloc(fragSize_);
    SYS_MEMSET(miniBlank_, 0, fragSize_);

    return true;
};

void SDLAudioDriver::CloseDriver() {

    if (miniBlank_) {
        SYS_FREE(miniBlank_);
        miniBlank_ = 0;
    }

    if (unalignedMain_) {
        SYS_FREE(unalignedMain_);
        unalignedMain_ = 0;
    };
    if (opened_) SDL_CloseAudio();
    opened_ = false;
    AudioOutSwitch = 0;
};

bool SDLAudioDriver::StartDriver() {

    thread_ = new SDLAudioDriverThread(this);
    thread_->Start();

    short blank[4000];
    SYS_MEMSET(blank, 0, 4000);
    bufferPos_ = 0;
    bufferSize_ = 0;

    for (int i = 0; i < settings_.preBufferCount_; i++) {
        AddBuffer((short *)miniBlank_, fragSize_ / 4);
        MidiService::GetInstance()->AdvancePlayQueue();
    }
    if (settings_.preBufferCount_ == 0) {
        thread_->Notify();
    }

    SDL_PauseAudio(0);
    startTime_ = SDL_GetTicks();
    lockMemory();   // trk2als: ya con ALSA y todo lo del audio cargado

    return 1;
};

void SDLAudioDriver::StopDriver() {
    if (thread_) {
        thread_->RequestTermination();
        SysThread *thread = thread_;
        thread_ = 0;
        SDL_PauseAudio(1);
        delete thread;
    };
};

int SDLAudioDriver::QueuedFrames() {
    int bytes = 0;
    int p = poolPlayPosition_;
    for (int i = 0; i < SOUND_BUFFER_COUNT; i++) {
        char *b = pool_[p].buffer_;
        if (!b) break;
        bytes += pool_[p].size_;
        p = (p + 1) % SOUND_BUFFER_COUNT;
    }
    int rest = bufferSize_ - bufferPos_;
    if (rest > 0) bytes += rest;
    return bytes / 4;
}

double SDLAudioDriver::GetStreamTime() {
    return (SDL_GetTicks() - startTime_) / 1000.0;
}

void SDLAudioDriver::OnChunkDone(Uint8 *stream, int len) {

    // Look if we have enough data in main buffer

    while (bufferSize_ - bufferPos_ < len) {

        // First move remaining bytes at the front
        memmove(mainBuffer_, mainBuffer_ + bufferPos_,
                bufferSize_ - bufferPos_);

        // then get next queued buffer and copy data from it

        if (pool_[poolPlayPosition_].buffer_ == 0) {
            if (isPlaying_) { underruns_++; AudioWatchEmpty(); }   // trk2als: se anota (Link lo compensa)
            // trk2als: la consola se atrasó y no hay audio listo: suena un
            // poco de silencio, pero NO se avanza ni se pide un bloque de más
            // (antes sí, y cada tropiezo dejaba el audio un pedazo más atrasado
            // para siempre, y luego desbordaba la fila). El bloque que falta
            // sigue en camino y entra en cuanto esté
            SYS_MEMCPY(mainBuffer_ + bufferSize_ - bufferPos_, miniBlank_,
                       fragSize_);
            bufferSize_ = bufferSize_ - bufferPos_ + fragSize_;
            bufferPos_ = 0;
            onAudioBufferTick();
            MidiService::GetInstance()->Flush();
            continue;
        } else {

            memcpy(mainBuffer_ + bufferSize_ - bufferPos_,
                   pool_[poolPlayPosition_].buffer_,
                   pool_[poolPlayPosition_].size_);

            // Adapt buffer variables

            bufferSize_ =
                bufferSize_ - bufferPos_ + pool_[poolPlayPosition_].size_;
            bufferPos_ = 0;

            SYS_FREE(pool_[poolPlayPosition_].buffer_);

            pool_[poolPlayPosition_].buffer_ = 0;
        }
        // Tick the engine and flush MIDI for every logical audio block
        // processed. This ensures consistent timing for application logic and
        // MIDI output, even during underruns where silence is played.
        onAudioBufferTick();
        MidiService::GetInstance()->Flush();

        // Advance poolPlayPosition_ and notify the thread after consuming
        // a logical chunk, regardless of whether it was real data or silence.
        poolPlayPosition_ = (poolPlayPosition_ + 1) % SOUND_BUFFER_COUNT;
        if (thread_) {
            thread_->Notify();
        }
    }
    // Now dump audio to the device

    SYS_MEMCPY(stream, (short *)(mainBuffer_ + bufferPos_), len);
    bufferPos_ += len;
}

int SDLAudioDriver::GetPlayedBufferPercentage() {
    //	return
    // 100-(bufferSize_-bufferPos_-fragSize_)*100/(bufferSize_-fragSize_) ;
    return 0;
};

int SDLAudioDriver::GetSampleRate() {
    if (sampleRate_ == 0) {
        Trace::Error(
            "AUDIO",
            "Sample rate requested before audio driver is initialised!");
    }
    return sampleRate_;
};
