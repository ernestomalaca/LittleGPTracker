#include "MidiOut.h"
#include "Application/Surfaces/ControlSurface.h"
#include "Application/Model/Config.h"
#include "MidiKeys.h"
#include "System/Console/Trace.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <vector>

static int clockOn_ = -1 ;   // -1 = aún no se lee del config

// trk2als: el reloj sale si algún puerto dado de alta tiene SYNC (Puertos
// MIDI). Lo pregunta el reproductor: es solo leer una bandera
bool MidiOut::ClockOn() {
	(void)clockOn_ ;
	return MidiKeys::AnySync() ;
}

void MidiOut::SetClockOn(bool on) {
	clockOn_=on ? 1 : 0 ;
	Config::GetInstance()->SetPersistent("RELOJMIDI",on ? "SALE" : "NO") ;
}

#if defined(__linux__)
#include <pthread.h>
#include <glob.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <deque>
#include <vector>
#include <string>

namespace {

struct Msg { unsigned long long due ; unsigned char b[400] ; int n ; int to ; } ;
volatile int surfaces_=0 ;
pthread_mutex_t lock_=PTHREAD_MUTEX_INITIALIZER ;
pthread_cond_t cond_ ;
std::deque<Msg> q_ ;
bool started_=false ;

unsigned long long nowUs() {
	struct timespec ts ;
	clock_gettime(CLOCK_MONOTONIC,&ts) ;
	return (unsigned long long)ts.tv_sec*1000000ULL+ts.tv_nsec/1000 ;
}

struct Port { std::string path ; int fd ; bool surface ; std::string name ; } ;

void *outThread(void *) {
	std::vector<Port> ports ;
	unsigned long long lastScan=0 ;
	pthread_mutex_lock(&lock_) ;
	for (;;) {
		unsigned long long now=nowUs() ;
		if (now-lastScan>1000000ULL || lastScan==0) {   // conectados nuevos
			lastScan=now ;
			pthread_mutex_unlock(&lock_) ;
			std::vector<std::string> found ;
			glob_t g ;
			if (glob("/dev/snd/midiC*D*",0,0,&g)==0) {
				for (size_t i=0;i<g.gl_pathc;i++) found.push_back(g.gl_pathv[i]) ;
				globfree(&g) ;
			}
			// para probar sin aparatos: TRK_MIDI_OUT = una fifo
			if (getenv("TRK_MIDI_OUT")) found.push_back(getenv("TRK_MIDI_OUT")) ;
			if (getenv("TRK_LP_OUT")) found.push_back(getenv("TRK_LP_OUT")) ;
			for (size_t i=0;i<found.size();i++) {
				bool open_=false ;
				for (size_t k=0;k<ports.size();k++) if (ports[k].path==found[i]) open_=true ;
				if (open_) continue ;
				int fd=open(found[i].c_str(),O_WRONLY|O_NONBLOCK) ;
				if (fd<0) continue ;
				Port p ;
				p.path=found[i] ;
				p.fd=fd ;
				p.surface=MidiOut::IsSurface(found[i].c_str()) ;
				p.name=MidiKeys::CardName(found[i]) ;
				if (!p.surface) {   // trk2als: se da de alta (Puertos MIDI)
					MidiKeys::NotePort(p.name,MidiKeys::P_HAS_OUT) ;
					MidiKeys::SetOutOpen(p.name,true) ;
				}
				ports.push_back(p) ;
				Trace::Log("MIDI","salida: %s%s",found[i].c_str(),p.surface?" (Launchpad)":"") ;
			}
			{ int s=0 ; for (size_t k=0;k<ports.size();k++) if (ports[k].surface) s++ ; surfaces_=s ; }
			pthread_mutex_lock(&lock_) ;
			continue ;
		}
		if (q_.empty() || q_.front().due>now) {
			unsigned long long until=q_.empty() ? now+200000ULL : q_.front().due ;
			if (until>now+200000ULL) until=now+200000ULL ;
			// (el reloj de cond_ es CLOCK_MONOTONIC)
			struct timespec ts ;
			ts.tv_sec=until/1000000ULL ;
			ts.tv_nsec=(until%1000000ULL)*1000 ;
			pthread_cond_timedwait(&cond_,&lock_,&ts) ;
			continue ;
		}
		Msg m=q_.front() ;
		q_.pop_front() ;
		pthread_mutex_unlock(&lock_) ;
		for (size_t k=0;k<ports.size();) {
			if ((m.to==MidiOut::TO_DEVICES && ports[k].surface) || (m.to==MidiOut::TO_SURFACE && !ports[k].surface)) { k++ ; continue ; }
			if (!ports[k].surface) {   // trk2als: a cada aparato lo que tiene prendido: el reloj (SYNC) o lo de las pistas (PISTA)
				unsigned char c=m.b[0] ;
				bool clock=c==0xF8 || c==0xFA || c==0xFB || c==0xFC || c==0xF2 ;
				int f=MidiKeys::PortFlags(ports[k].name) ;
				if (!(f&(clock?MidiKeys::P_OUT_SYNC:MidiKeys::P_OUT_PISTA))) { k++ ; continue ; }
			}
			int r=write(ports[k].fd,m.b,m.n) ;
			if (r<0 && errno!=EAGAIN && errno!=EINTR) {   // se desconectó
				Trace::Log("MIDI","salida cerrada: %s",ports[k].path.c_str()) ;
				if (!ports[k].surface) MidiKeys::SetOutOpen(ports[k].name,false) ;
				close(ports[k].fd) ;
				ports.erase(ports.begin()+k) ;
				continue ;
			}
			k++ ;
		}
		{ int s=0 ; for (size_t k=0;k<ports.size();k++) if (ports[k].surface) s++ ; surfaces_=s ; }
		pthread_mutex_lock(&lock_) ;
	}
	return 0 ;
}

}

void MidiOut::Start() {
	if (started_) return ;
	started_=true ;
	pthread_condattr_t a ;
	pthread_condattr_init(&a) ;
	pthread_condattr_setclock(&a,CLOCK_MONOTONIC) ;
	pthread_cond_init(&cond_,&a) ;
	pthread_t t ;
	if (pthread_create(&t,0,outThread,0)==0) pthread_detach(t) ;
}

double MidiOut::NowSec() { return nowUs()/1e6 ; }

void MidiOut::Send(const unsigned char *b,int n,double delaySecs,int to) {
	if (delaySecs<0) delaySecs=0 ;
	SendAt(b,n,NowSec()+delaySecs,to) ;
}

int MidiOut::SurfaceCount() { return surfaces_ ; }

void MidiOut::SendAt(const unsigned char *b,int n,double atSecs,int to) {
	if (!started_ || n<1 || n>(int)sizeof(((Msg *)0)->b)) return ;
	Msg m ;
	m.n=n ;
	m.to=to ;
	memcpy(m.b,b,n) ;
	m.due=atSecs>0 ? (unsigned long long)(atSecs*1e6) : 0 ;
	pthread_mutex_lock(&lock_) ;
	// en orden de hora (el retraso puede cambiar un poco entre mensajes)
	if (q_.size()<1024) {
		std::deque<Msg>::iterator it=q_.end() ;
		while (it!=q_.begin() && (it-1)->due>m.due) --it ;
		q_.insert(it,m) ;
	}
	pthread_cond_signal(&cond_) ;
	pthread_mutex_unlock(&lock_) ;
}

bool MidiOut::IsSurface(const char *path) {
	// trk2als: ¿alguna superficie de control (Application/Surfaces) reconoce
	// el aparato? (su id de USB y su nombre ALSA); la que sí, queda activa
	if (!path) return false ;
	const char *e1=getenv("TRK_LP"), *e2=getenv("TRK_LP_OUT") ;
	if ((e1 && !strcmp(e1,path)) || (e2 && !strcmp(e2,path))) { Surfaces::SetActive(Surfaces::First()) ; return true ; }
	int card=-1, d=-1 ;
	if (sscanf(path,"/dev/snd/midiC%dD%d",&card,&d)!=2) return false ;
	char ids[2][64] ;
	const char *files[2]={"usbid","id"} ;
	for (int k=0;k<2;k++) {
		ids[k][0]=0 ;
		char p[64] ;
		snprintf(p,sizeof(p),"/proc/asound/card%d/%s",card,files[k]) ;
		int fd=open(p,O_RDONLY) ;
		if (fd<0) continue ;
		int n=read(fd,ids[k],sizeof(ids[k])-1) ;
		close(fd) ;
		ids[k][n>0?n:0]=0 ;
		char *nl=strchr(ids[k],'\n') ;
		if (nl) *nl=0 ;
	}
	ControlSurface *s=Surfaces::Find(ids[0],ids[1]) ;
	if (s) Surfaces::SetActive(s) ;
	return s!=0 ;
}

#else

void MidiOut::Start() {}
void MidiOut::Send(const unsigned char *,int,double,int) {}
void MidiOut::SendAt(const unsigned char *,int,double,int) {}
bool MidiOut::IsSurface(const char *) { return false ; }
int MidiOut::SurfaceCount() { return 0 ; }
double MidiOut::NowSec() { return 0 ; }

#endif
