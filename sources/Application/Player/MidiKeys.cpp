#include "MidiKeys.h"
#include "System/Console/Trace.h"
#include "Application/Model/Config.h"
#include "MidiOut.h"

#if defined(__linux__)
#include <pthread.h>
#include <glob.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <time.h>
#include <string>
#include <vector>
#include <deque>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>
#ifdef SDL2
#include <SDL2/SDL.h>
#endif

static pthread_mutex_t qLock = PTHREAD_MUTEX_INITIALIZER ;
static std::deque<MidiKeyEvent> queue_ ;
static bool told_ = false ;   // ya hay un aviso pendiente para la interfaz
static void loadInput() ;

static unsigned long nowMs() {
	struct timespec ts ;
	clock_gettime(CLOCK_MONOTONIC,&ts) ;
	return (unsigned long)ts.tv_sec*1000+ts.tv_nsec/1000000 ;
}

MidiKeys *MidiKeys::GetInstance() {
	static MidiKeys k ;
	return &k ;
}

MidiKeys::MidiKeys() : started_(false) {}

static void *midiThread(void *) {
	MidiKeys::GetInstance()->run() ;
	return 0 ;
}

void MidiKeys::Start() {
	if (started_) return ;
	started_ = true ;
	pthread_mutex_lock(&qLock) ;
	loadInput() ;   // (antes del hilo: él no lee config.xml)
	pthread_mutex_unlock(&qLock) ;
	pthread_t t ;
	if (pthread_create(&t,0,midiThread,0)==0) pthread_detach(t) ;
}

// los nombres de los controladores que se han conectado (solo crece)
static std::vector<std::string> names_ ;
static std::vector<int> open_ ;          // los que están conectados ahora (índices)
static bool surface_[256] ;              // ese aparato es una superficie de control (Launchpad)
static std::deque<MidiKeyEvent> surfQ_ ; // lo que llega de ella
static std::string input_ ;              // MIDI in: de cuál se escucha ("" = aún nadie)
static bool inputLoaded_ = false, autoPick_ = false ;
// trk2als: lo que se conectó o desconectó a media sesión (para el aviso);
// la primera vuelta del hilo (lo que ya estaba al arrancar) no avisa
static std::string notice_ ;
static bool scanning_ = true ;

static void loadInput() {   // (con qLock)
	if (inputLoaded_) return ;
	inputLoaded_ = true ;
	const char *v = Config::GetInstance()->GetValue("MIDIIN") ;
	input_ = v ? v : "" ;
}

std::string MidiKeys::Input() {
	pthread_mutex_lock(&qLock) ;
	loadInput() ;
	std::string s = input_ ;
	pthread_mutex_unlock(&qLock) ;
	return s ;
}

void MidiKeys::SetInput(const std::string &name) {
	pthread_mutex_lock(&qLock) ;
	inputLoaded_ = true ;
	input_ = name ;
	autoPick_ = false ;
	pthread_mutex_unlock(&qLock) ;
	Config::GetInstance()->SetPersistent("MIDIIN",name.c_str()) ;
}

void MidiKeys::Connected(std::vector<std::string> &names) {
	names.clear() ;
	pthread_mutex_lock(&qLock) ;
	for (size_t k = 0; k < open_.size(); k++) {
		if (surface_[open_[k]]) continue ;   // (el Launchpad no es MIDI in)
		const std::string &n = names_[open_[k]] ;
		bool dup = false ;
		for (size_t j = 0; j < names.size(); j++) if (names[j] == n) dup = true ;
		if (!dup) names.push_back(n) ;
	}
	pthread_mutex_unlock(&qLock) ;
}

bool MidiKeys::TakeNotice(std::string &text) {
	pthread_mutex_lock(&qLock) ;
	bool any = !notice_.empty() ;
	text = notice_ ;
	notice_.clear() ;
	pthread_mutex_unlock(&qLock) ;
	return any ;
}

bool MidiKeys::TakeAutoPick(std::string &name) {
	pthread_mutex_lock(&qLock) ;
	bool any = autoPick_ ;
	autoPick_ = false ;
	name = input_ ;
	pthread_mutex_unlock(&qLock) ;
	if (any) Config::GetInstance()->SetPersistent("MIDIIN",name.c_str()) ;
	return any ;
}

// el hilo: se conectó / desconectó un puerto
static void portOpened(int dev) {
	pthread_mutex_lock(&qLock) ;
	open_.push_back(dev) ;
	if (!scanning_ && dev >= 0 && dev < (int)names_.size()) notice_ = names_[dev] + " conectado" ;
	if (input_.empty() && dev >= 0 && dev < (int)names_.size() && !surface_[dev]) { input_ = names_[dev] ; autoPick_ = true ; }
	pthread_mutex_unlock(&qLock) ;
}
static void portClosed(int dev) {
	bool tell = false ;
	pthread_mutex_lock(&qLock) ;
	for (size_t k = 0; k < open_.size(); k++) if (open_[k] == dev) { open_.erase(open_.begin()+k) ; break ; }
	if (dev >= 0 && dev < (int)names_.size()) {
		notice_ = names_[dev] + " desconectado" ;
		// el que tocaba (MIDI in): se callan las notas que dejó sonando
		if (!surface_[dev] && names_[dev] == input_) {
			MidiKeyEvent e ;
			e.status = MidiKeys::GONE ; e.d1 = e.d2 = 0 ; e.dev = (unsigned char)dev ;
			queue_.push_back(e) ;
			if (!told_) { told_ = true ; tell = true ; }
		}
	}
	pthread_mutex_unlock(&qLock) ;
#ifdef SDL2
	if (tell) {
		SDL_Event ev ;
		memset(&ev,0,sizeof(ev)) ;
		ev.type = SDL_USEREVENT ;
		ev.user.code = MidiKeys::EVENT_CODE ;
		SDL_PushEvent(&ev) ;
	}
#endif
}

std::string MidiKeys::DevName(int dev) {
	pthread_mutex_lock(&qLock) ;
	std::string out = (dev >= 0 && dev < (int)names_.size()) ? names_[dev] : "" ;
	pthread_mutex_unlock(&qLock) ;
	return out ;
}

// /dev/snd/midiC2D0 -> /proc/asound/card2/id ("Minilab3")
static unsigned char devIndex(const std::string &path) {
	std::string name = "prueba" ;
	int card = -1, d = -1 ;
	if (sscanf(path.c_str(),"/dev/snd/midiC%dD%d",&card,&d) == 2) {
		char p[64] ;
		snprintf(p,sizeof(p),"/proc/asound/card%d/id",card) ;
		name.clear() ;
		int fd = open(p,O_RDONLY) ;   // (fopen aquí es el del FileSystem)
		if (fd >= 0) {
			char b[64] = {0} ;
			int n = read(fd,b,sizeof(b)-1) ;
			if (n > 0) name.assign(b,n) ;
			close(fd) ;
		}
		std::string clean ;   // (sin comas ni ; para el config)
		for (size_t i = 0; i < name.size(); i++)
			if (isalnum((unsigned char)name[i]) || name[i] == '_' || name[i] == '-') clean += name[i] ;
		char n[16] ;
		snprintf(n,sizeof(n),"tarjeta%d",card) ;
		name = clean.empty() ? std::string(n) : clean ;
		// (los puertos de un mismo aparato cuentan como uno)
	}
	pthread_mutex_lock(&qLock) ;
	int k = 0 ;
	while (k < (int)names_.size() && names_[k] != name) k++ ;
	if (k == (int)names_.size() && k < 255) names_.push_back(name) ;
	pthread_mutex_unlock(&qLock) ;
	return (unsigned char)(k < 255 ? k : 254) ;
}

void MidiKeys::push(unsigned char status, unsigned char d1, unsigned char d2, unsigned char dev) {
	MidiKeyEvent e ;
	e.status = status ;
	e.d1 = d1 ;
	e.d2 = d2 ;
	e.dev = dev ;
	bool tell = false ;
	pthread_mutex_lock(&qLock) ;
	if (surface_[dev]) {   // la superficie de control: a su fila
		if (surfQ_.size() < 256) surfQ_.push_back(e) ;
	} else {
	// MIDI in: solo el aparato escogido
	if (dev >= names_.size() || names_[dev] != input_) { pthread_mutex_unlock(&qLock) ; return ; }
	if (queue_.size() < 512) queue_.push_back(e) ;
	}
	if (!told_) { told_ = true ; tell = true ; }
	pthread_mutex_unlock(&qLock) ;
#ifdef SDL2
	if (tell) {
		SDL_Event ev ;
		memset(&ev,0,sizeof(ev)) ;
		ev.type = SDL_USEREVENT ;
		ev.user.code = EVENT_CODE ;
		SDL_PushEvent(&ev) ;
	}
#endif
}

bool MidiKeys::Pop(MidiKeyEvent &e) {
	pthread_mutex_lock(&qLock) ;
	bool any = !queue_.empty() ;
	if (any) { e = queue_.front() ; queue_.pop_front() ; }
	else if (surfQ_.empty()) told_ = false ;   // vacías: el próximo mensaje vuelve a avisar
	pthread_mutex_unlock(&qLock) ;
	return any ;
}

bool MidiKeys::PopSurface(MidiKeyEvent &e) {
	pthread_mutex_lock(&qLock) ;
	bool any = !surfQ_.empty() ;
	if (any) { e = surfQ_.front() ; surfQ_.pop_front() ; }
	else if (queue_.empty()) told_ = false ;
	pthread_mutex_unlock(&qLock) ;
	return any ;
}

struct MidiPort {
	std::string path ;
	int fd ;
	unsigned char dev ;
	unsigned char run ;   // running status
	unsigned char buf[2] ;
	int need, have ;
	bool sysex ;
} ;

void MidiKeys::run() {
	std::vector<MidiPort> ports ;
	unsigned long lastScan = 0 ;
	for (;;) {
		unsigned long now = nowMs() ;
		if (lastScan == 0 || now - lastScan > 1000) {   // conectados nuevos
			lastScan = now ;
			glob_t g ;
			std::vector<std::string> found ;
			if (glob("/dev/snd/midiC*D*",0,0,&g) == 0)
				for (size_t i = 0; i < g.gl_pathc; i++) found.push_back(g.gl_pathv[i]) ;
			globfree(&g) ;
			// para probar sin controlador: TRK_MIDI_DEV=una fifo con bytes MIDI
			if (getenv("TRK_MIDI_DEV")) found.push_back(getenv("TRK_MIDI_DEV")) ;
			{
				for (size_t i = 0; i < found.size(); i++) {
					std::string p = found[i] ;
					bool open_ = false ;
					for (size_t k = 0; k < ports.size(); k++) if (ports[k].path == p) open_ = true ;
					if (open_) continue ;
					int fd = open(p.c_str(),O_RDONLY|O_NONBLOCK) ;
					if (fd < 0) continue ;
					MidiPort mp ;
					mp.path = p ;
					mp.fd = fd ;
					mp.dev = devIndex(p) ;
					{
						bool s = MidiOut::IsSurface(p.c_str()) ;
						pthread_mutex_lock(&qLock) ;
						surface_[mp.dev] = s ;
						pthread_mutex_unlock(&qLock) ;
					}
					mp.run = 0 ;
					mp.need = mp.have = 0 ;
					mp.sysex = false ;
					ports.push_back(mp) ;
					portOpened(mp.dev) ;
					Trace::Log("MIDI","controlador conectado: %s (%s)",p.c_str(),DevName(mp.dev).c_str()) ;
				}
			}
			if (scanning_) { pthread_mutex_lock(&qLock) ; scanning_ = false ; pthread_mutex_unlock(&qLock) ; }
		}
		if (ports.empty()) { usleep(250000) ; continue ; }
		std::vector<struct pollfd> pf(ports.size()) ;
		for (size_t k = 0; k < ports.size(); k++) {
			pf[k].fd = ports[k].fd ;
			pf[k].events = POLLIN ;
			pf[k].revents = 0 ;
		}
		int r = poll(&pf[0],pf.size(),200) ;
		if (r <= 0) continue ;
		for (size_t k = 0; k < ports.size();) {
			MidiPort &mp = ports[k] ;
			bool drop = (pf[k].revents & (POLLERR|POLLHUP|POLLNVAL)) != 0 ;
			if (!drop && (pf[k].revents & POLLIN)) {
				unsigned char b[256] ;
				int n = read(mp.fd,b,sizeof(b)) ;
				if (n < 0 && errno != EAGAIN && errno != EINTR) drop = true ;
				if (n == 0) drop = true ;
				for (int i = 0; i < n; i++) {
					unsigned char c = b[i] ;
					if (c >= 0xF8) continue ;                       // reloj y demás: nada
					if (c == 0xF0) { mp.sysex = true ; continue ; }
					if (c == 0xF7) { mp.sysex = false ; continue ; }
					if (c & 0x80) {
						mp.sysex = false ;
						if (c >= 0xF0) { mp.run = 0 ; continue ; }  // otros de sistema
						mp.run = c ;
						mp.have = 0 ;
						unsigned char hi = c & 0xF0 ;
						mp.need = (hi == 0xC0 || hi == 0xD0) ? 1 : 2 ;
						continue ;
					}
					if (mp.sysex || !mp.run) continue ;
					mp.buf[mp.have++] = c ;
					if (mp.have < mp.need) continue ;
					mp.have = 0 ;
					unsigned char hi = mp.run & 0xF0 ;
					if (hi == 0x90 && mp.buf[1] == 0) push(0x80 | (mp.run & 0x0F),mp.buf[0],0,mp.dev) ;
					else if (hi == 0x80 || hi == 0x90 || hi == 0xB0) push(mp.run,mp.buf[0],mp.buf[1],mp.dev) ;
				}
			}
			if (drop) {
				Trace::Log("MIDI","controlador desconectado: %s",mp.path.c_str()) ;
				close(mp.fd) ;
				portClosed(mp.dev) ;
				ports.erase(ports.begin()+k) ;
				pf.erase(pf.begin()+k) ;
				continue ;
			}
			k++ ;
		}
	}
}

#else   // sin Linux: no hay controladores

MidiKeys *MidiKeys::GetInstance() { static MidiKeys k ; return &k ; }
MidiKeys::MidiKeys() : started_(false) {}
void MidiKeys::Start() {}
bool MidiKeys::Pop(MidiKeyEvent &) { return false ; }
void MidiKeys::run() {}
void MidiKeys::push(unsigned char,unsigned char,unsigned char,unsigned char) {}
std::string MidiKeys::DevName(int) { return "" ; }
std::string MidiKeys::Input() { return "" ; }
void MidiKeys::SetInput(const std::string &) {}
void MidiKeys::Connected(std::vector<std::string> &n) { n.clear() ; }
bool MidiKeys::TakeAutoPick(std::string &) { return false ; }
bool MidiKeys::TakeNotice(std::string &) { return false ; }
bool MidiKeys::PopSurface(MidiKeyEvent &) { return false ; }

#endif
