#include "SysVolume.h"
#include "System/Console/Trace.h"

#if defined(__linux__)
#include <pthread.h>
#include <glob.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <vector>
#include <sys/ioctl.h>
#include <linux/input.h>
#include <alsa/asoundlib.h>

static volatile int pending_ = 0 ;      // pasos que faltan aplicar
static volatile int level_ = -1 ;       // el nivel (-1 = aún no se lee)
static volatile int shownSeq_ = 0, seq_ = 0 ;
static volatile bool hasKeys_ = false ;
static int saved_ = -1 ;              // el que quedó la vez pasada (config VOLUMEN)
static pthread_mutex_t lock_ = PTHREAD_MUTEX_INITIALIZER ;

static unsigned long nowMs() {
	struct timespec ts ;
	clock_gettime(CLOCK_MONOTONIC,&ts) ;
	return (unsigned long)ts.tv_sec*1000+ts.tv_nsec/1000000 ;
}

// la tarjeta donde toca Chancho (plughw:N,0); si no, la 0
static int card() {
	const char *d=getenv("AUDIODEV") ;
	int c=0 ;
	if (d && sscanf(d,"plughw:%d",&c)==1) return c ;
	return 0 ;
}

// trk2als: la ganancia de los audífonos (4 posiciones) solo cambia de golpe y
// tronaba arriba del 100 %: se deja fija al máximo desde que abre Chancho y
// todos los niveles (los de arriba también) se hacen con el DAC, en pasitos
// (el tope: 249, un paso abajo del 255: en 255 con la ganancia al máximo se saturaba)
enum { DAC_TOP = 249 } ;
static int rawOf(int l) { int r=l<=0 ? 0 : DAC_TOP-(SysVolume::TOP-l)*6 ; return r<0 ? 0 : (r>255 ? 255 : r) ; }
static int hpOf(int) { return SysVolume::HPGAIN ; }

static int readLevel() {
	char cmd[64] ;
	snprintf(cmd,sizeof(cmd),"amixer -c %d sget DAC 2>/dev/null",card()) ;
	FILE *f=popen(cmd,"r") ;
	if (!f) return -1 ;
	char line[256] ;
	int raw=-1 ;
	while (fgets(line,sizeof(line),f)) {
		// (la línea del canal: "Front Left: Playback 235 [92%] ..."; ojo, "Limits:
		// Playback 0 - 255" también dice Playback y leía 0: silencio)
		const char *p=strstr(line,"Left: Playback ") ;
		if (!p) p=strstr(line,"Mono: Playback ") ;
		int v ;
		if (raw<0 && p && sscanf(strstr(p,"Playback "),"Playback %d",&v)==1) raw=v ;
	}
	pclose(f) ;
	if (raw<0) return -1 ;
	if (raw==0) return 0 ;
	int l=SysVolume::TOP-((DAC_TOP-raw)+3)/6 ;
	return l<1 ? 1 : (l>SysVolume::TOP ? SysVolume::TOP : l) ;
}

// trk2als: el DAC por la API de ALSA (abierto una vez), para moverlo en
// pasitos: de golpe, 6 unidades por nivel tronaba
static snd_mixer_t *mix_=0 ;
static snd_mixer_elem_t *dac_=0 ;
static bool dacOpen() {
	if (dac_) return true ;
	if (mix_) return false ;   // (ya se intentó)
	char name[16] ;
	snprintf(name,sizeof(name),"hw:%d",card()) ;
	if (snd_mixer_open(&mix_,0)<0) { mix_=(snd_mixer_t *)1 ; return false ; }
	if (snd_mixer_attach(mix_,name)<0 || snd_mixer_selem_register(mix_,0,0)<0 || snd_mixer_load(mix_)<0) return false ;
	snd_mixer_selem_id_t *sid ;
	snd_mixer_selem_id_alloca(&sid) ;
	snd_mixer_selem_id_set_index(sid,0) ;
	snd_mixer_selem_id_set_name(sid,"DAC") ;
	dac_=snd_mixer_find_selem(mix_,sid) ;
	Trace::Log("VOLUMEN","pasitos del DAC: %s",dac_?"sí":"no (de golpe, con amixer)") ;
	return dac_!=0 ;
}

// del valor de ahora al nuevo, de una unidad en una unidad (~1 ms cada una)
static bool dacRamp(int to) {
	if (!dacOpen()) return false ;
	long cur=0 ;
	if (snd_mixer_selem_get_playback_volume(dac_,SND_MIXER_SCHN_FRONT_LEFT,&cur)<0) return false ;
	Trace::Log("VOLUMEN","DAC %ld -> %d en pasitos",cur,to) ;
	while (cur!=to) {
		cur+=(to>cur)?1:-1 ;
		if (snd_mixer_selem_set_playback_volume_all(dac_,cur)<0) return false ;
		usleep(1000) ;
	}
	return true ;
}

// pone el nivel 'l' (desde 'old'; -1 = no se sabe: escribe todo)
static void writeLevel(int old,int l) {
	char cmd[96] ;
	int r=0 ;
	if (old<0 || rawOf(l)!=rawOf(old)) {
		if (!dacRamp(rawOf(l))) {   // (sin la API: como antes, de golpe)
			snprintf(cmd,sizeof(cmd),"amixer -q -c %d sset DAC %d >/dev/null 2>&1",card(),rawOf(l)) ;
			r=system(cmd) ;
		}
	}
	if (old<0) {   // (la ganancia de los audífonos: solo la primera vez)
		snprintf(cmd,sizeof(cmd),"amixer -q -c %d sset 'HP Output Gain' %d >/dev/null 2>&1",card(),hpOf(l)) ;
		r=system(cmd) ;
	}
	(void)r ;
}

static void apply() {
	pthread_mutex_lock(&lock_) ;
	int d=pending_ ;
	pending_=0 ;
	pthread_mutex_unlock(&lock_) ;
	if (!d) return ;
	if (level_<0) {
		int l=readLevel() ;
		level_=l<0 ? SysVolume::LEVELS : l ;
	}
	int old=level_ ;
	int l=level_+d ;
	if (l<0) l=0 ;
	if (l>SysVolume::TOP) l=SysVolume::TOP ;
	level_=l ;
	writeLevel(old,l) ;
	seq_++ ;
}

static void *volThread(void *) {
	// los aparatos que tienen las teclas de volumen (en la RG353V, aparte del control)
	std::vector<int> fds ;
	glob_t g ;
	if (glob("/dev/input/event*",0,0,&g)==0) {
		for (size_t i=0;i<g.gl_pathc;i++) {
			int fd=open(g.gl_pathv[i],O_RDONLY|O_NONBLOCK) ;
			if (fd<0) continue ;
			unsigned char bits[KEY_MAX/8+1] ;
			memset(bits,0,sizeof(bits)) ;
			bool vol=ioctl(fd,EVIOCGBIT(EV_KEY,sizeof(bits)),bits)>=0 &&
			         (bits[KEY_VOLUMEUP/8]&(1<<(KEY_VOLUMEUP%8))) ;
			if (vol) { fds.push_back(fd) ; Trace::Log("VOLUMEN","botones en %s",g.gl_pathv[i]) ; }
			else close(fd) ;
		}
		globfree(&g) ;
	}
	hasKeys_=!fds.empty() ;
	{
		// la ganancia de los audífonos, fija al máximo una sola vez (aún en silencio)
		char cmd[96] ;
		snprintf(cmd,sizeof(cmd),"amixer -q -c %d sset 'HP Output Gain' %d >/dev/null 2>&1",card(),(int)SysVolume::HPGAIN) ;
		int rr=system(cmd) ; (void)rr ;
		Trace::Log("VOLUMEN","audífonos: ganancia fija en %d",(int)SysVolume::HPGAIN) ;
		int l=readLevel() ;
		Trace::Log("VOLUMEN","DAC: nivel %d de %d (guardado: %d)",l,SysVolume::LEVELS,saved_) ;
		if (saved_>=0) {   // el de la vez pasada (al abrir no se avisa)
			if (saved_!=l) writeLevel(l,saved_) ;
			level_=saved_ ;
		} else if (l>=0 && level_<0) level_=l ;
	}
	unsigned long nextOk=0 ;
	for (;;) {
		if (fds.empty()) { usleep(30000) ; apply() ; continue ; }
		std::vector<struct pollfd> pf(fds.size()) ;
		for (size_t k=0;k<fds.size();k++) { pf[k].fd=fds[k] ; pf[k].events=POLLIN ; pf[k].revents=0 ; }
		int r=poll(&pf[0],pf.size(),30) ;
		if (r>0) for (size_t k=0;k<fds.size();k++) {
			if (!(pf[k].revents&POLLIN)) continue ;
			struct input_event ev[16] ;
			int n=read(fds[k],ev,sizeof(ev)) ;
			for (int i=0;n>0 && i<n/(int)sizeof(struct input_event);i++) {
				if (ev[i].type!=EV_KEY || (ev[i].code!=KEY_VOLUMEUP && ev[i].code!=KEY_VOLUMEDOWN)) continue ;
				if (ev[i].value==0) continue ;
				unsigned long t=nowMs() ;
				if (ev[i].value==2) {   // sostenido: uno cada 120 ms (después de 1/4 s)
					if (t<nextOk) continue ;
					nextOk=t+120 ;
				} else nextOk=t+250 ;
				pthread_mutex_lock(&lock_) ;
				pending_+=ev[i].code==KEY_VOLUMEUP ? 1 : -1 ;
				pthread_mutex_unlock(&lock_) ;
			}
		}
		apply() ;
	}
	return 0 ;
}

void SysVolume::Start(int saved) {
	static bool started=false ;
	saved_=saved>SysVolume::TOP ? SysVolume::TOP : saved ;
	if (started) return ;
	started=true ;
	pthread_t t ;
	if (pthread_create(&t,0,volThread,0)==0) pthread_detach(t) ;
}

void SysVolume::Step(int d) {
	pthread_mutex_lock(&lock_) ;
	pending_+=d ;
	pthread_mutex_unlock(&lock_) ;
}

bool SysVolume::HasKeys() { return hasKeys_ ; }

bool SysVolume::Changed(int &level) {
	if (seq_==shownSeq_) return false ;
	shownSeq_=seq_ ;
	level=level_ ;
	return true ;
}

#else

void SysVolume::Start(int) {}
void SysVolume::Step(int) {}
bool SysVolume::HasKeys() { return false ; }
bool SysVolume::Changed(int &) { return false ; }

#endif
