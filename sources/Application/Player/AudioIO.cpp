#include "AudioIO.h"
#include "System/Console/Trace.h"
#include "Application/Model/Config.h"

bool (*AudioOutSwitch)(const char *alsaDev) = 0 ;

// --- la escucha de un recorte (mono, una vez): la suma el audio a la salida
namespace AudioIO {
static const short * volatile pvData_ = 0 ;
static volatile int pvLen_ = 0, pvPos_ = 0 ;
void PreviewPlay(const short *data, int n) {
	pvLen_ = 0 ;
	__sync_synchronize() ;
	pvData_ = data ; pvPos_ = 0 ;
	__sync_synchronize() ;
	pvLen_ = (data && n > 0) ? n : 0 ;
}
void PreviewStop() { pvLen_ = 0 ; __sync_synchronize() ; }
bool PreviewPlaying() { return pvLen_ > 0 && pvPos_ < pvLen_ ; }
int PreviewPos() { return pvPos_ ; }
static void previewMix(short *out, int n, int stride, bool split) {
	int len = pvLen_ ;
	const short *d = pvData_ ;
	if (len <= 0 || !d) return ;
	int pos = pvPos_ ;
	short *r = split ? out + n : out + 1 ;
	for (int i = 0; i < n && pos < len; i++, pos++) {
		int v = d[pos] ;
		int a = out[i * stride] + v, b = r[i * stride] + v ;
		out[i * stride] = (short)(a > 32767 ? 32767 : a < -32768 ? -32768 : a) ;
		r[i * stride] = (short)(b > 32767 ? 32767 : b < -32768 ? -32768 : b) ;
	}
	pvPos_ = pos ;
}
}

#if defined(__linux__)
#include <alsa/asoundlib.h>
#include <pthread.h>
#include <sched.h>
#include <unistd.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <time.h>
#include <fcntl.h>
#include <ctype.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <math.h>

namespace AudioIO {

static pthread_mutex_t lk_ = PTHREAD_MUTEX_INITIALIZER ;
static std::string notice_ ;

static unsigned long nowMs() {
	struct timespec ts ;
	clock_gettime(CLOCK_MONOTONIC, &ts) ;
	return (unsigned long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000 ;
}

static bool exists(const char *path) { return access(path, F_OK) == 0 ; }

static void say(const std::string &s) {
	pthread_mutex_lock(&lk_) ;
	notice_ = s ;
	pthread_mutex_unlock(&lk_) ;
}

void List(std::vector<Dev> &out) {
	out.clear() ;
	// para probar sin consola: TRK_AUDIOIN=un .raw (s16 mono 44100) es la entrada "prueba"
	if (getenv("TRK_AUDIOIN")) {
		Dev d ;
		d.card = 99 ; d.id = "prueba" ; d.name = "prueba" ; d.in = true ; d.out = false ; d.console = false ;
		out.push_back(d) ;
	}
	// (con open/read: fopen aquí es el del sistema de archivos de LGPT)
	int fd = open("/proc/asound/cards", O_RDONLY) ;
	if (fd < 0) return ;
	char all[4096] ;
	int n = read(fd, all, sizeof(all) - 1) ;
	close(fd) ;
	if (n <= 0) return ;
	all[n] = 0 ;
	char *save = 0 ;
	for (char *line = strtok_r(all, "\n", &save); line; line = strtok_r(0, "\n", &save)) {
		int card = -1 ;
		char id[64] ;
		if (sscanf(line, " %d [%63[^] ]", &card, id) != 2) continue ;
		std::string sid = id ;
		std::string low = sid ;
		for (size_t k = 0; k < low.size(); k++) low[k] = (char)tolower(low[k]) ;
		if (low.find("hdmi") != std::string::npos) continue ;   // (HDMI no)
		bool dup = false ;
		for (size_t k = 0; k < out.size(); k++) if (out[k].id == sid) dup = true ;
		if (dup) continue ;
		char p[96] ;
		Dev d ;
		d.card = card ;
		d.id = sid ;
		snprintf(p, sizeof(p), "/proc/asound/card%d/pcm0c", card) ;
		d.in = exists(p) ;
		snprintf(p, sizeof(p), "/proc/asound/card%d/pcm0p", card) ;
		d.out = exists(p) ;
		snprintf(p, sizeof(p), "/proc/asound/card%d/usbid", card) ;
		d.console = !exists(p) ;
		d.name = d.console ? "consola" : sid ;
		if (d.in || d.out) out.push_back(d) ;
	}
}

static bool find(const std::string &id, Dev &d) {
	std::vector<Dev> l ;
	List(l) ;
	for (size_t k = 0; k < l.size(); k++) if (l[k].id == id) { d = l[k] ; return true ; }
	return false ;
}

// los controles que trae una tarjeta (al registro, una vez por nombre): para
// saber si una interfaz USB tiene algo como un loopback que se pueda apagar
static void logControls(int card, const std::string &name) {
	static std::string done ;
	if (done.find("|" + name + "|") != std::string::npos) return ;
	done += "|" + name + "|" ;
	snd_mixer_t *m = 0 ;
	if (snd_mixer_open(&m, 0) < 0) return ;
	char hw[16] ;
	snprintf(hw, sizeof(hw), "hw:%d", card) ;
	if (snd_mixer_attach(m, hw) < 0 || snd_mixer_selem_register(m, 0, 0) < 0 || snd_mixer_load(m) < 0) {
		snd_mixer_close(m) ;
		return ;
	}
	int k = 0 ;
	for (snd_mixer_elem_t *e = snd_mixer_first_elem(m); e; e = snd_mixer_elem_next(e)) {
		const char *en = snd_mixer_selem_get_name(e) ;
		int sw = 0, sw2 = 0 ;
		bool ps = snd_mixer_selem_has_playback_switch(e), cs = snd_mixer_selem_has_capture_switch(e) ;
		if (ps) snd_mixer_selem_get_playback_switch(e, SND_MIXER_SCHN_FRONT_LEFT, &sw) ;
		if (cs) snd_mixer_selem_get_capture_switch(e, SND_MIXER_SCHN_FRONT_LEFT, &sw2) ;
		Trace::Log("AUDIO", "control de %s: '%s'%s%s%s%s%s", name.c_str(), en ? en : "?",
		           snd_mixer_selem_has_playback_volume(e) ? " vol-salida" : "",
		           snd_mixer_selem_has_capture_volume(e) ? " vol-entrada" : "",
		           ps ? (sw ? " salida:on" : " salida:off") : "",
		           cs ? (sw2 ? " entrada:on" : " entrada:off") : "",
		           snd_mixer_selem_is_enumerated(e) ? " (lista)" : "") ;
		k++ ;
	}
	if (!k) Trace::Log("AUDIO", "control de %s: ninguno", name.c_str()) ;
	snd_mixer_close(m) ;
}

// el camino del micrófono del chip de la consola (rk817): apagado si no se usa
static void consoleMic(int card, bool on) {
	snd_mixer_t *m = 0 ;
	if (snd_mixer_open(&m, 0) < 0) return ;
	char hw[16] ;
	snprintf(hw, sizeof(hw), "hw:%d", card) ;
	if (snd_mixer_attach(m, hw) < 0 || snd_mixer_selem_register(m, 0, 0) < 0 || snd_mixer_load(m) < 0) {
		snd_mixer_close(m) ;
		return ;
	}
	snd_mixer_selem_id_t *sid ;
	snd_mixer_selem_id_alloca(&sid) ;
	snd_mixer_selem_id_set_name(sid, "Capture MIC Path") ;
	snd_mixer_elem_t *e = snd_mixer_find_selem(m, sid) ;
	if (e && snd_mixer_selem_is_enumerated(e)) {
		int n = snd_mixer_selem_get_enum_items(e) ;
		const char *want = on ? "Main Mic" : "MIC OFF" ;
		for (int i = 0; i < n; i++) {
			char name[64] ;
			if (snd_mixer_selem_get_enum_item_name(e, i, sizeof(name), name) < 0) continue ;
			if (!strcasecmp(name, want)) { snd_mixer_selem_set_enum_item(e, SND_MIXER_SCHN_MONO, i) ; break ; }
		}
	}
	snd_mixer_close(m) ;
}

// ------------------------------------------------------------------ entrada

static volatile float gainLin_ = 1.0f ;
static volatile bool limOn_ = true ;   // el limitador suave (config LIMITER: YES / NO)   // la digital (con el micro de la consola: 1, la hace el chip)
static volatile int micCard_ = -1 ;       // el micro de la consola abierto (su tarjeta)
static int gainDb_ = 0 ;
static bool gainLoaded_ = false ;

// el chip de la consola: 'ADC PGA Gain' (en la consola, 12 dB es lo de siempre)
static void consolePga(int card, int db) {
	snd_mixer_t *m = 0 ;
	if (snd_mixer_open(&m, 0) < 0) return ;
	char hw[16] ;
	snprintf(hw, sizeof(hw), "hw:%d", card) ;
	if (snd_mixer_attach(m, hw) < 0 || snd_mixer_selem_register(m, 0, 0) < 0 || snd_mixer_load(m) < 0) {
		snd_mixer_close(m) ;
		return ;
	}
	snd_mixer_selem_id_t *sid ;
	snd_mixer_selem_id_alloca(&sid) ;
	snd_mixer_selem_id_set_name(sid, "ADC PGA Gain") ;
	snd_mixer_elem_t *e = snd_mixer_find_selem(m, sid) ;
	if (e && snd_mixer_selem_has_capture_volume(e))
		snd_mixer_selem_set_capture_dB_all(e, (long)db * 100, 0) ;
	else if (e && snd_mixer_selem_has_playback_volume(e))
		snd_mixer_selem_set_playback_dB_all(e, (long)db * 100, 0) ;
	snd_mixer_close(m) ;
}

static void applyGain() {
	int card = micCard_ ;
	if (card >= 0) {   // el micro de la consola: el chip
		consolePga(card, 12 + gainDb_) ;
		gainLin_ = 1.0f ;
	} else gainLin_ = powf(10.0f, gainDb_ / 20.0f) ;
}

// la ganancia es de cada entrada (config AUDIOINGAIN_<nombre>): una caja
// directa (la SINCO) pide +19 dB y el micro de la consola nada. Solo desde la
// pantalla (el hilo de la entrada nada más lee gainDb_)
static std::string gainId_ ;
static void loadGain(const std::string &id) {
	gainLoaded_ = true ;
	gainId_ = id ;
	gainDb_ = 0 ;
	if (id.empty()) return ;
	const char *v = Config::GetInstance()->GetValue(("AUDIOINGAIN_" + id).c_str()) ;
	gainDb_ = v ? atoi(v) : 0 ;
	if (gainDb_ < -24) gainDb_ = -24 ;
	if (gainDb_ > 24) gainDb_ = 24 ;
}

std::string InputId() ;
int InputGain() {
	std::string id = InputId() ;
	if (!gainLoaded_ || id != gainId_) { loadGain(id) ; applyGain() ; }
	return gainDb_ ;
}

void SetInputGain(int db) {
	InputGain() ;
	if (gainId_.empty()) return ;   // (sin entrada no hay a quién)
	if (db < -24) db = -24 ;
	if (db > 24) db = 24 ;
	gainDb_ = db ;
	char b[8] ;
	snprintf(b, sizeof(b), "%d", db) ;
	Config::GetInstance()->SetPersistent(("AUDIOINGAIN_" + gainId_).c_str(), b) ;
	applyGain() ;
}

static float shown_ = 0 ;
float Meter() ;
float MeterLevel() { return shown_ ; }

static std::string inWant_ ;          // la elegida ("" = desactivado)
static int inGen_ = 0 ;               // cambia cada vez que se elige otra
static volatile bool inOn_ = false ;
static volatile bool inGone_ = false ; // (el hilo) se perdió a media lectura
static volatile int peak_ = 0 ;
static short ring_[RING] ;
static volatile unsigned wpos_ = 0 ;
static bool started_ = false ;

static void *capThread(void *) {
	{   // como el audio: que la carga del sistema no la deje sin turno
		struct sched_param sp ;
		memset(&sp, 0, sizeof(sp)) ;
		sp.sched_priority = 65 ;
		if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) == 0)
			Trace::Log("AUDIO", "la entrada en tiempo real (FIFO 65)") ;
	}
	snd_pcm_t *pcm = 0 ;
	int gen = -1, card = -1 ;
	int tries = 0, waits = 0 ;   // (la manera de abrir que toca; segundos sin datos)
	bool gotData = false ;
	bool mic = false ;
	float eL = 0, eR = 0 ;
	const int N = 256 ;
	short buf[N * 2] ;
	for (;;) {
		std::string want ;
		int g ;
		pthread_mutex_lock(&lk_) ;
		want = inWant_ ;
		g = inGen_ ;
		pthread_mutex_unlock(&lk_) ;
		if (g != gen) {   // se eligió otra: se cierra la de antes
			if (pcm) { snd_pcm_close(pcm) ; pcm = 0 ; }
			if (mic) { consoleMic(card, false) ; consolePga(card, 12) ; micCard_ = -1 ; mic = false ; }
			inOn_ = false ;
			gen = g ;
			tries = 0 ;
		}
		if (!pcm) {
			Dev d ;
			if (want.empty() || inGone_ || !find(want, d) || !d.in) {
				inOn_ = false ;
				usleep(150000) ;
				continue ;
			}
			if (d.card == 99 && getenv("TRK_AUDIOIN")) {   // (la de prueba: un archivo, a tiempo real)
				int fd = open(getenv("TRK_AUDIOIN"), O_RDONLY) ;
				if (fd < 0) { usleep(500000) ; continue ; }
				inOn_ = true ;
				Trace::Log("AUDIO", "entrada: prueba (%s)", getenv("TRK_AUDIOIN")) ;
				short mono[N] ;
				for (;;) {
					pthread_mutex_lock(&lk_) ;
					bool same = inGen_ == gen ;
					pthread_mutex_unlock(&lk_) ;
					if (!same) break ;
					int r = read(fd, mono, sizeof(mono)) ;
					if (r < (int)sizeof(mono)) { lseek(fd, 0, SEEK_SET) ; continue ; }
					unsigned w = wpos_ ;
					int pk = 0 ;
					for (int i = 0; i < N; i++) {
						ring_[(w + i) & (RING - 1)] = mono[i] ;
						int v = mono[i] < 0 ? -mono[i] : mono[i] ;
						if (v > pk) pk = v ;
					}
					__sync_synchronize() ;
					wpos_ = w + N ;
					if (pk > peak_) peak_ = pk ;
					usleep(N * 1000000 / 44100) ;
				}
				close(fd) ;
				inOn_ = false ;
				continue ;
			}
			if (d.console) { consoleMic(d.card, true) ; mic = true ; }
			else logControls(d.card, d.id) ;
			card = d.card ;
			char hw[32] ;
			snprintf(hw, sizeof(hw), "plughw:%d,0", d.card) ;
			if (snd_pcm_open(&pcm, hw, SND_PCM_STREAM_CAPTURE, 0) < 0) {
				pcm = 0 ;
				usleep(500000) ;
				continue ;
			}
			// los bloques como los de la salida (SDL: 256 y búfer de 2): en la
			// consola la entrada y la salida comparten el reloj (I2S en TRCM) y
			// con otros tamaños la entrada se quedaba sin datos; si aun así no
			// llegan, se prueba la siguiente manera
			static const int cfgs[3][2] = { {256, 512}, {256, 1024}, {0, 0} } ;
			int ci = tries % 3 ;
			int err ;
			snd_pcm_uframes_t per = 0, bsz = 0 ;
			if (cfgs[ci][0]) {
				snd_pcm_hw_params_t *hp ;
				snd_pcm_hw_params_alloca(&hp) ;
				unsigned rate = 44100 ;
				per = cfgs[ci][0] ;
				bsz = cfgs[ci][1] ;
				err = snd_pcm_hw_params_any(pcm, hp) ;
				if (err >= 0) err = snd_pcm_hw_params_set_access(pcm, hp, SND_PCM_ACCESS_RW_INTERLEAVED) ;
				if (err >= 0) err = snd_pcm_hw_params_set_format(pcm, hp, SND_PCM_FORMAT_S16_LE) ;
				if (err >= 0) err = snd_pcm_hw_params_set_channels(pcm, hp, 2) ;
				if (err >= 0) err = snd_pcm_hw_params_set_rate_near(pcm, hp, &rate, 0) ;
				if (err >= 0) err = snd_pcm_hw_params_set_period_size_near(pcm, hp, &per, 0) ;
				if (err >= 0) err = snd_pcm_hw_params_set_buffer_size_near(pcm, hp, &bsz) ;
				if (err >= 0) err = snd_pcm_hw_params(pcm, hp) ;
				if (err >= 0) err = snd_pcm_prepare(pcm) ;
				if (err >= 0) err = snd_pcm_start(pcm) ;
			} else {
				err = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
				                         2, 44100, 1, 20000) ;
			}
			if (err < 0) {
				Trace::Log("AUDIO", "entrada: no abre así (%d/%d): %s", (int)per, (int)bsz, snd_strerror(err)) ;
				snd_pcm_close(pcm) ;
				pcm = 0 ;
				tries++ ;
				usleep(300000) ;
				continue ;
			}
			waits = 0 ;
			gotData = false ;
			eL = eR = 0 ;
			micCard_ = d.console ? d.card : -1 ;
			applyGain() ;
			inOn_ = true ;
			Trace::Log("AUDIO", "entrada: %s (%s, bloque %d, búfer %d), %+d dB", d.name.c_str(), hw, (int)per, (int)bsz, gainDb_) ;
		}
		// sin datos un segundo: algo no anda; a los dos, se cierra y se prueba otra manera
		if (snd_pcm_wait(pcm, 1000) == 0) {
			if (++waits >= 2) {
				Trace::Log("AUDIO", "entrada: no llegan datos (manera %d), se reabre", tries % 3) ;
				snd_pcm_close(pcm) ;
				pcm = 0 ;
				if (mic) { consoleMic(card, false) ; mic = false ; }
				inOn_ = false ;
				tries++ ;
			}
			continue ;
		}
		waits = 0 ;
		int n = snd_pcm_readi(pcm, buf, N) ;
		if (n < 0) n = snd_pcm_recover(pcm, n, 1) ;
		if (n < 0) {   // se desconectó (o ya no da): queda sin entrada
			Trace::Log("AUDIO", "entrada perdida: %s", snd_strerror(n)) ;
			snd_pcm_close(pcm) ;
			pcm = 0 ;
			if (mic) { consoleMic(card, false) ; consolePga(card, 12) ; micCard_ = -1 ; mic = false ; }
			inOn_ = false ;
			inGone_ = true ;
			continue ;
		}
		if (n == 0) continue ;
		if (!gotData) {
			gotData = true ;
			Trace::Log("AUDIO", "entrada: llegan datos (manera %d)", tries % 3) ;
		}
		// a mono: si un lado está callado (el micro de la consola entra solo
		// por la izquierda; una interfaz con un solo instrumento conectado),
		// el que suena; si no, el promedio
		double sL = 0, sR = 0 ;
		for (int i = 0; i < n; i++) {
			double l = buf[2 * i], r = buf[2 * i + 1] ;
			sL += l * l ;
			sR += r * r ;
		}
		eL = eL * 0.97f + 0.03f * (float)(sL / n) ;
		eR = eR * 0.97f + 0.03f * (float)(sR / n) ;
		int mode = (eL > 30 * eR) ? 1 : (eR > 30 * eL) ? 2 : 0 ;
		unsigned w = wpos_ ;
		int pk = 0 ;
		float gl = gainLin_ ;
		for (int i = 0; i < n; i++) {
			int v = mode == 1 ? buf[2 * i] : mode == 2 ? buf[2 * i + 1] : (buf[2 * i] + buf[2 * i + 1]) / 2 ;
			if (gl != 1.0f) {
				float x = v * gl ;
				// el limitador suave: lo que rebasa el umbral se redondea hacia
				// el máximo (no se recorta); lo de abajo pasa intacto
				const float T = 24576.0f, R = 32767.0f - T ;
				if (limOn_ && (x > T || x < -T)) {
					float a = x < 0 ? -x : x ;
					a = T + R * tanhf((a - T) / R) ;
					x = x < 0 ? -a : a ;
				}
				v = (int)x ;
				if (v > 32767) v = 32767 ;
				if (v < -32768) v = -32768 ;
			}
			ring_[(w + i) & (RING - 1)] = (short)v ;
			if (v < 0) v = -v ;
			if (v > pk) pk = v ;
		}
		__sync_synchronize() ;
		wpos_ = w + n ;
		if (pk > peak_) peak_ = pk ;
	}
	return 0 ;
}

static void loadConfig() {
	const char *v = Config::GetInstance()->GetValue("AUDIOIN") ;
	pthread_mutex_lock(&lk_) ;
	inWant_ = (v && strcasecmp(v, "NO")) ? v : "" ;
	pthread_mutex_unlock(&lk_) ;
	loadGain(inWant_) ;   // (antes de abrirla: que entre ya con la suya)
	Limiter() ;   // (lee si va prendido)
	pthread_mutex_lock(&lk_) ;
	inGen_++ ;
	pthread_mutex_unlock(&lk_) ;
}

void Start() {
	if (started_) return ;
	started_ = true ;
	loadConfig() ;
	pthread_t t ;
	if (pthread_create(&t, 0, capThread, 0) == 0) pthread_detach(t) ;
}

std::string InputId() {
	pthread_mutex_lock(&lk_) ;
	std::string s = inWant_ ;
	pthread_mutex_unlock(&lk_) ;
	return s ;
}

std::string InputName() {
	std::string id = InputId() ;
	if (id.empty()) return "desactivado" ;
	Dev d ;
	if (find(id, d)) return d.console ? "micro consola" : d.name ;
	return id ;
}

void SetInput(const std::string &id) {
	loadGain(id) ;   // (la ganancia de esa entrada, antes de que se abra)
	pthread_mutex_lock(&lk_) ;
	inWant_ = id ;
	inGen_++ ;
	pthread_mutex_unlock(&lk_) ;
	inGone_ = false ;
	Config::GetInstance()->SetPersistent("AUDIOIN", id.empty() ? "NO" : id.c_str()) ;
}

bool InputOn() { return inOn_ ; }

float InputLevel() {
	int p = __sync_lock_test_and_set(&peak_, 0) ;
	return p / 32768.0f ;
}

float Meter() {
	float l = inOn_ ? InputLevel() : 0 ;
	shown_ = l > shown_ ? l : shown_ * 0.8f ;
	if (shown_ < 0.002f) shown_ = 0 ;
	return shown_ ;
}

unsigned InputWritePos() { return wpos_ ; }
short InputAt(unsigned pos) { return ring_[pos & (RING - 1)] ; }

// ------------------------------------------------------------------ monitoreo

static volatile bool monOn_ = false ;
static volatile float monGain_ = 0.355f ;
void SetMonitorGain(float g) { monGain_ = g < 0 ? 0 : g > 4 ? 4 : g ; }

// (se leen una vez: Config::GetValue anota cada lectura en el registro)
static int monMode_ = -1 ;
int MonitorMode() {
	if (monMode_ < 0) {
		const char *v = Config::GetInstance()->GetValue("MONITOR") ;
		monMode_ = !v ? MON_ARMED : !strcasecmp(v, "NO") ? MON_NO : !strcasecmp(v, "ALWAYS") ? MON_ALWAYS : MON_ARMED ;
	}
	return monMode_ ;
}

void SetMonitorMode(int m) {
	monMode_ = (m < 0 || m > 2) ? MON_ARMED : m ;
	Config::GetInstance()->SetPersistent("MONITOR", monMode_ == MON_NO ? "NO" : monMode_ == MON_ALWAYS ? "ALWAYS" : "YES") ;
}

bool MonitorAllowed() { return MonitorMode() != MON_NO ; }

static int limLoaded_ = -1 ;
bool Limiter() {
	if (limLoaded_ < 0) {
		const char *v = Config::GetInstance()->GetValue("LIMITER") ;
		limOn_ = !(v && !strcasecmp(v, "NO")) ;
		limLoaded_ = 1 ;
	}
	return limOn_ ;
}
void SetLimiter(bool on) {
	limOn_ = on ;
	limLoaded_ = 1 ;
	Config::GetInstance()->SetPersistent("LIMITER", on ? "YES" : "NO") ;
}

bool InputIsConsoleMic() { return inOn_ && micCard_ >= 0 ; }

// los audífonos: la ruta de salida del chip ('Playback Path': SPK, HP, SPK_HP...)
static volatile bool hp_ = true ;
static std::string hpPath_ ;
static void readHeadphones() {
	{   // (para saber cómo avisa esta consola de los audífonos: se anota si cambia)
		static std::string lastExt ;
		std::string ext ;
		for (int k = 0; k < 4; k++) {
			char p[64], b[128] ;
			snprintf(p, sizeof(p), "/sys/class/extcon/extcon%d/state", k) ;
			int fd = open(p, O_RDONLY) ;
			if (fd < 0) continue ;
			int n = read(fd, b, sizeof(b) - 1) ;
			close(fd) ;
			if (n > 0) { b[n] = 0 ; for (int i = 0; i < n; i++) if (b[i] == '\n') b[i] = ' ' ; ext += b ; }
		}
		if (ext != lastExt) {
			lastExt = ext ;
			Trace::Log("AUDIO", "extcon: %s", ext.empty() ? "-" : ext.c_str()) ;
		}
	}
	std::vector<Dev> l ;
	List(l) ;
	int card = -1 ;
	for (size_t k = 0; k < l.size(); k++) if (l[k].console) card = l[k].card ;
	if (card < 0) return ;
	snd_mixer_t *m = 0 ;
	if (snd_mixer_open(&m, 0) < 0) return ;
	char hw[16] ;
	snprintf(hw, sizeof(hw), "hw:%d", card) ;
	if (snd_mixer_attach(m, hw) < 0 || snd_mixer_selem_register(m, 0, 0) < 0 || snd_mixer_load(m) < 0) {
		snd_mixer_close(m) ;
		return ;
	}
	snd_mixer_selem_id_t *sid ;
	snd_mixer_selem_id_alloca(&sid) ;
	snd_mixer_selem_id_set_name(sid, "Playback Path") ;
	snd_mixer_elem_t *e = snd_mixer_find_selem(m, sid) ;
	if (e && snd_mixer_selem_is_enumerated(e)) {
		unsigned item = 0 ;
		char name[32] ;
		if (snd_mixer_selem_get_enum_item(e, SND_MIXER_SCHN_MONO, &item) >= 0 &&
		    snd_mixer_selem_get_enum_item_name(e, item, sizeof(name), name) >= 0) {
			std::string p = name ;
			if (p != hpPath_) {
				hpPath_ = p ;
				Trace::Log("AUDIO", "ruta de salida del chip: %s", name) ;
			}
			hp_ = strstr(name, "HP") != 0 ;   // (HP, HP_NO_MIC, SPK_HP...)
		}
	}
	snd_mixer_close(m) ;
}

bool Headphones() { return hp_ ; }
void SetMonitor(bool on) { monOn_ = on ; }

void MonitorMix(short *out, int n, int stride, bool split) {
	static unsigned mpos = 0 ;
	static bool was = false ;
	previewMix(out, n, stride, split) ;
	int gq = int(monGain_ * 32768.0f) ;   // (en Q15)
	if (!monOn_ || !inOn_) { was = false ; return ; }
	unsigned w = wpos_ ;
	unsigned lag = w - mpos ;
	// lo más reciente que se pueda (un bloque y poquito atrás); si se fue
	// muy lejos (o recién se prendió), se vuelve a poner ahí
	if (!was || lag > (unsigned)(3 * n + 512) || lag < (unsigned)n) mpos = w - n - 128 ;
	was = true ;
	short *r = split ? out + n : out + 1 ;
	for (int i = 0; i < n; i++) {
		int v = (ring_[(mpos + i) & (RING - 1)] * gq) >> 15 ;
		int a = out[i * stride] + v, b = r[i * stride] + v ;
		out[i * stride] = (short)(a > 32767 ? 32767 : a < -32768 ? -32768 : a) ;
		r[i * stride] = (short)(b > 32767 ? 32767 : b < -32768 ? -32768 : b) ;
	}
	mpos += n ;
}

// ------------------------------------------------------------------ salida

static int outCard_ = -2 ;      // la que está abierta (-1 = la de la consola / la de siempre; -3 = cerrada)
static std::string outCurId_ ;  // su nombre ("" = la de la consola)

static std::string outWant_ ;
static bool outLoaded_ = false ;
std::string OutputId() {
	if (!outLoaded_) {
		outLoaded_ = true ;
		const char *v = Config::GetInstance()->GetValue("AUDIOOUT") ;
		outWant_ = v ? v : "" ;
	}
	return outWant_ ;
}

bool OutputOff() { return !strcasecmp(OutputId().c_str(), "NO") ; }

std::string OutputName() {
	std::string id = OutputId() ;
	if (!strcasecmp(id.c_str(), "NO")) return "desactivado" ;
	if (id.empty()) return "consola" ;
	return id ;
}

std::string OutputAlsa() {   // (al arrancar, desde el driver)
	std::string id = OutputId() ;
	Dev d ;
	if (!id.empty() && strcasecmp(id.c_str(), "NO") && find(id, d) && d.out && !d.console) {
		outCard_ = d.card ;
		outCurId_ = d.id ;
		char hw[32] ;
		snprintf(hw, sizeof(hw), "plughw:%d,0", d.card) ;
		return hw ;
	}
	outCard_ = -1 ;
	outCurId_ = "" ;
	if (!id.empty() && strcasecmp(id.c_str(), "NO")) {
		// al arrancar no está: se olvida (queda la consola, y así dice el menú);
		// si se conecta después, se elige otra vez en Proyecto > Audio
		say(id + " no está: suena la consola") ;
		Trace::Log("AUDIO", "salida guardada %s no está: queda la consola", id.c_str()) ;
		outWant_ = "" ;
		outLoaded_ = true ;
		Config::GetInstance()->SetPersistent("AUDIOOUT", "") ;
	}
	return "" ;
}

static bool switchTo(int card, const std::string &id) {
	if (!AudioOutSwitch) return false ;
	bool ok ;
	if (card == -3) ok = AudioOutSwitch(0) ;
	else if (card < 0) ok = AudioOutSwitch("") ;
	else {
		char hw[32] ;
		snprintf(hw, sizeof(hw), "plughw:%d,0", card) ;
		ok = AudioOutSwitch(hw) ;
		if (!ok) { AudioOutSwitch("") ; card = -1 ; }   // (no abrió: la de la consola)
	}
	outCard_ = card ;
	outCurId_ = card >= 0 ? id : "" ;
	Trace::Log("AUDIO", "salida: %s", card == -3 ? "desactivada" : card < 0 ? "consola" : id.c_str()) ;
	return ok ;
}

static void applyOutput(bool user) {
	std::string id = OutputId() ;
	if (!strcasecmp(id.c_str(), "NO")) {
		if (outCard_ != -3) switchTo(-3, "") ;
		return ;
	}
	Dev d ;
	bool there = !id.empty() && find(id, d) && d.out && !d.console ;
	if (there) {
		if (outCard_ != d.card || outCurId_ != d.id) {
			bool back = !user && outCard_ < 0 ;   // (volvió)
			switchTo(d.card, d.id) ;
			if (outCard_ == d.card && back) say("suena por " + d.id) ;
		}
		return ;
	}
	if (outCard_ != -1) {   // la de la consola
		bool lost = !user && outCard_ >= 0 ;
		std::string was = outCurId_ ;
		switchTo(-1, "") ;
		if (lost) say(was + " desconectado: suena la consola") ;
		else if (user && !id.empty()) say(id + " no está: suena la consola") ;
	}
}

void SetOutput(const std::string &id) {
	outWant_ = id ;
	outLoaded_ = true ;
	Config::GetInstance()->SetPersistent("AUDIOOUT", id.c_str()) ;
	applyOutput(true) ;
}

void Tick() {
	static unsigned long last = 0 ;
	unsigned long t = nowMs() ;
	if (t - last < 500) return ;
	last = t ;
	if (outCard_ != -2) applyOutput(false) ;   // (-2: el driver aún no abre)
	if (InputIsConsoleMic()) readHeadphones() ;   // (solo importa con el micro de la consola)
	// la entrada: si se fue (o no está), queda sin entrada
	std::string in = InputId() ;
	if (!in.empty()) {
		Dev d ;
		bool there = find(in, d) && d.in ;
		if (inGone_ || !there) {
			std::string nm = there && d.console ? "micro consola" : in ;
			SetInput("") ;
			say(nm + " desconectado: sin entrada") ;
		}
	}
}

bool WriteWav(const std::string &path, const short *data, int frames) {
	int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644) ;
	if (fd < 0) return false ;
	unsigned char h[44] ;
	unsigned bytes = (unsigned)frames * 2 ;
	struct W { static void u32(unsigned char *p, unsigned v) { p[0] = v ; p[1] = v >> 8 ; p[2] = v >> 16 ; p[3] = v >> 24 ; }
	           static void u16(unsigned char *p, unsigned v) { p[0] = v ; p[1] = v >> 8 ; } } ;
	memcpy(h, "RIFF", 4) ; W::u32(h + 4, 36 + bytes) ; memcpy(h + 8, "WAVEfmt ", 8) ;
	W::u32(h + 16, 16) ; W::u16(h + 20, 1) ; W::u16(h + 22, 1) ; W::u32(h + 24, 44100) ;
	W::u32(h + 28, 44100 * 2) ; W::u16(h + 32, 2) ; W::u16(h + 34, 16) ;
	memcpy(h + 36, "data", 4) ; W::u32(h + 40, bytes) ;
	bool ok = write(fd, h, 44) == 44 ;
	const char *p = (const char *)data ;
	size_t left = bytes ;
	while (ok && left > 0) {   // (en orden de la consola: little endian)
		ssize_t n = write(fd, p, left) ;
		if (n <= 0) ok = false ;
		else { p += n ; left -= n ; }
	}
	close(fd) ;
	return ok ;
}

bool FileExists(const std::string &path) { return exists(path.c_str()) ; }
void MakeDir(const std::string &path) { mkdir(path.c_str(), 0755) ; }
void RemoveFile(const std::string &path) { unlink(path.c_str()) ; }

bool TakeNotice(std::string &text) {
	pthread_mutex_lock(&lk_) ;
	bool any = !notice_.empty() ;
	text = notice_ ;
	notice_.clear() ;
	pthread_mutex_unlock(&lk_) ;
	return any ;
}

}

#else   // sin Linux: la salida de siempre, sin entrada

namespace AudioIO {
void List(std::vector<Dev> &out) { out.clear() ; }
void Start() {}
std::string InputId() { return "" ; }
std::string InputName() { return "desactivado" ; }
void SetInput(const std::string &) {}
bool InputOn() { return false ; }
float InputLevel() { return 0 ; }
float Meter() { return 0 ; }
float MeterLevel() { return 0 ; }
int InputGain() { return 0 ; }
void SetInputGain(int) {}
unsigned InputWritePos() { return 0 ; }
short InputAt(unsigned) { return 0 ; }
std::string OutputId() { return "" ; }
std::string OutputName() { return "consola" ; }
void SetOutput(const std::string &) {}
bool OutputOff() { return false ; }
std::string OutputAlsa() { return "" ; }
void Tick() {}
bool TakeNotice(std::string &) { return false ; }
bool WriteWav(const std::string &, const short *, int) { return false ; }
int MonitorMode() { return 0 ; }
void SetMonitorMode(int) {}
bool MonitorAllowed() { return false ; }
bool Limiter() { return true ; }
void SetLimiter(bool) {}
bool InputIsConsoleMic() { return false ; }
bool Headphones() { return true ; }
void SetMonitor(bool) {}
void MonitorMix(short *out, int n, int stride, bool split) { previewMix(out, n, stride, split) ; }
void SetMonitorGain(float) {}
bool FileExists(const std::string &) { return false ; }
void MakeDir(const std::string &) {}
void RemoveFile(const std::string &) {}
}

#endif
