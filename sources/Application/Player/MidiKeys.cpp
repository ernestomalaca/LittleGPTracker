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
#include <strings.h>
#include <time.h>
#include <string>
#include <vector>
#include <deque>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>
#include <sys/ioctl.h>
#include <sound/asequencer.h>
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


// ---- trk2als: los puertos dados de alta ---------------------------------
static pthread_mutex_t pLock = PTHREAD_MUTEX_INITIALIZER ;   // (nunca se pide qLock con éste puesto)
struct PReg { std::string name ; int flags ; bool outOpen ; } ;
static std::vector<PReg> preg_ ;
static bool pLoaded_ = false, pDirty_ = false, oldClock_ = false ;

static volatile bool anySync_ = false ;
static void syncCalc() {   // (con pLock)
	bool on = false ;
	for (size_t k = 0; k < preg_.size(); k++)
		if ((preg_[k].flags & MidiKeys::P_HAS_OUT) && (preg_[k].flags & MidiKeys::P_OUT_SYNC)) on = true ;
	anySync_ = on ;
}
bool MidiKeys::AnySync() { return anySync_ ; }

void MidiKeys::LoadPorts() {
	pthread_mutex_lock(&pLock) ;
	if (!pLoaded_) {
		pLoaded_ = true ;
		const char *c = Config::GetInstance()->GetValue("RELOJMIDI") ;   // (el Sync out de antes)
		oldClock_ = c && !strcasecmp(c,"SALE") ;
		const char *v = Config::GetInstance()->GetValue("MIDIPUERTOS") ;
		std::string all = v ? v : "" ;
		size_t a = 0 ;
		while (a < all.size()) {   // nombre=banderas,nombre=banderas
			size_t b = all.find(',',a) ;
			if (b == std::string::npos) b = all.size() ;
			std::string it = all.substr(a,b-a) ;
			size_t eq = it.find('=') ;
			if (eq != std::string::npos && eq > 0) {
				PReg r ;
				r.name = it.substr(0,eq) ;
				r.flags = atoi(it.c_str()+eq+1) ;
				r.outOpen = false ;
				preg_.push_back(r) ;
			}
			a = b + 1 ;
		}
		syncCalc() ;
	}
	pthread_mutex_unlock(&pLock) ;
}


static PReg *pFind(const std::string &n) {   // (con pLock)
	for (size_t k = 0; k < preg_.size(); k++) if (preg_[k].name == n) return &preg_[k] ;
	return 0 ;
}

void MidiKeys::NotePort(const std::string &name, int has) {
	if (name.empty()) return ;
	pthread_mutex_lock(&pLock) ;
	PReg *r = pFind(name) ;
	if (!r) {
		PReg n ;
		n.name = name ;
		n.flags = 0 ;
		n.outOpen = false ;
		preg_.push_back(n) ;
		r = &preg_.back() ;
		Trace::Log("MIDI","dado de alta: %s",name.c_str()) ;
	}
	int add = has & ~r->flags ;
	if (add & P_HAS_IN) add |= P_IN_PISTA | P_IN_MAPEO ;   // la primera vez: todo prendido
	if (add & P_HAS_OUT) {
		add |= P_OUT_PISTA ;
		if (oldClock_) add |= P_OUT_SYNC ;   // el reloj, como lo tenía el menú de antes (Sync out)
	}
	if (add) { r->flags |= add ; pDirty_ = true ; syncCalc() ; }
	pthread_mutex_unlock(&pLock) ;
}

int MidiKeys::PortFlags(const std::string &name) {
	pthread_mutex_lock(&pLock) ;
	PReg *r = pFind(name) ;
	int f = r ? r->flags : 0 ;
	pthread_mutex_unlock(&pLock) ;
	return f ;
}

void MidiKeys::SetPortFlags(const std::string &name, int flags) {
	pthread_mutex_lock(&pLock) ;
	PReg *r = pFind(name) ;
	if (r && r->flags != flags) { r->flags = flags ; pDirty_ = true ; syncCalc() ; }
	pthread_mutex_unlock(&pLock) ;
}

void MidiKeys::SetOutOpen(const std::string &name, bool open) {
	pthread_mutex_lock(&pLock) ;
	PReg *r = pFind(name) ;
	if (r) r->outOpen = open ;
	pthread_mutex_unlock(&pLock) ;
}

void MidiKeys::SavePorts() {
	pthread_mutex_lock(&pLock) ;
	bool d = pDirty_ ;
	pDirty_ = false ;
	std::string all ;
	for (size_t k = 0; k < preg_.size(); k++) {
		char b[16] ;
		snprintf(b,sizeof(b),"=%d",preg_[k].flags) ;
		if (!all.empty()) all += "," ;
		all += preg_[k].name + b ;
	}
	pthread_mutex_unlock(&pLock) ;
	if (d) Config::GetInstance()->SetPersistent("MIDIPUERTOS",all.c_str()) ;
}

std::string MidiKeys::CardName(const std::string &path) {
	std::string name = "prueba" ;
	int card = -1, d = -1 ;
	if (sscanf(path.c_str(),"/dev/snd/midiC%dD%d",&card,&d) != 2) return name ;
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
	std::string clean ;   // (sin comas ni ; ni = para el config)
	for (size_t i = 0; i < name.size(); i++)
		if (isalnum((unsigned char)name[i]) || name[i] == '_' || name[i] == '-') clean += name[i] ;
	char n[16] ;
	snprintf(n,sizeof(n),"tarjeta%d",card) ;
	return clean.empty() ? std::string(n) : clean ;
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
	LoadPorts() ;   // trk2als: los puertos dados de alta (antes del hilo)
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

static std::vector<std::string> pinned_ ;
static bool isPinned(const std::string &n) {   // (con el candado puesto)
	for (size_t k = 0; k < pinned_.size(); k++) if (pinned_[k] == n) return true ;
	return false ;
}
void MidiKeys::SetPinned(const std::vector<std::string> &names) {
	pthread_mutex_lock(&qLock) ;
	pinned_ = names ;
	pthread_mutex_unlock(&qLock) ;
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

void MidiKeys::Ports(std::vector<Port> &out) {
	out.clear() ;
	std::vector<std::string> now ;
	pthread_mutex_lock(&qLock) ;   // (primero los conectados, luego la lista: nunca los dos candados)
	for (size_t k = 0; k < open_.size(); k++) now.push_back(names_[open_[k]]) ;
	pthread_mutex_unlock(&qLock) ;
	pthread_mutex_lock(&pLock) ;
	for (size_t k = 0; k < preg_.size(); k++) {
		Port p ;
		p.name = preg_[k].name ;
		p.flags = preg_[k].flags ;
		p.outNow = preg_[k].outOpen ;
		p.inNow = false ;
		for (size_t j = 0; j < now.size(); j++) if (now[j] == p.name) p.inNow = true ;
		out.push_back(p) ;
	}
	pthread_mutex_unlock(&pLock) ;
}

bool MidiKeys::ForgetPort(const std::string &name) {
	std::vector<Port> l ;
	Ports(l) ;
	for (size_t k = 0; k < l.size(); k++) if (l[k].name == name && (l[k].inNow || l[k].outNow)) return false ;
	pthread_mutex_lock(&pLock) ;
	for (size_t k = 0; k < preg_.size(); k++)
		if (preg_[k].name == name) { preg_.erase(preg_.begin()+k) ; pDirty_ = true ; break ; }
	syncCalc() ;
	pthread_mutex_unlock(&pLock) ;
	return true ;
}

void MidiKeys::InputNames(std::vector<std::string> &out) {
	out.clear() ;
	pthread_mutex_lock(&pLock) ;
	for (size_t k = 0; k < preg_.size(); k++)
		if ((preg_[k].flags & P_HAS_IN) && (preg_[k].flags & P_IN_PISTA)) out.push_back(preg_[k].name) ;
	pthread_mutex_unlock(&pLock) ;
}

// trk2als: ¿se escucha a ese aparato? (tocar, aprender acciones, o fijado a una pista)
static bool isPinned(const std::string &n) ;
static bool inOk(const std::string &n) {   // (con qLock: PortFlags pide pLock, que va después)
	return (MidiKeys::PortFlags(n) & (MidiKeys::P_IN_PISTA|MidiKeys::P_IN_MAPEO)) || isPinned(n) ;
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
	std::string nm = (dev >= 0 && dev < (int)names_.size() && !surface_[dev]) ? names_[dev] : std::string() ;
	pthread_mutex_unlock(&qLock) ;
	if (!nm.empty()) MidiKeys::NotePort(nm,MidiKeys::P_HAS_IN) ;   // trk2als: se da de alta (ya no hay MIDI in único)
}
static void portClosed(int dev) {
	bool tell = false ;
	pthread_mutex_lock(&qLock) ;
	for (size_t k = 0; k < open_.size(); k++) if (open_[k] == dev) { open_.erase(open_.begin()+k) ; break ; }
	if (dev >= 0 && dev < (int)names_.size()) {
		notice_ = names_[dev] + " desconectado" ;
		// el que tocaba (MIDI in): se callan las notas que dejó sonando
		if (!surface_[dev] && inOk(names_[dev])) {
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

// el índice de un controlador por su nombre (lo apunta si es nuevo)
static unsigned char nameIndex(const std::string &name) {
	pthread_mutex_lock(&qLock) ;
	int k = 0 ;
	while (k < (int)names_.size() && names_[k] != name) k++ ;
	if (k == (int)names_.size() && k < 255) names_.push_back(name) ;
	pthread_mutex_unlock(&qLock) ;
	return (unsigned char)(k < 255 ? k : 254) ;
}

// /dev/snd/midiC2D0 -> /proc/asound/card2/id ("Minilab3")
static unsigned char devIndex(const std::string &path) {
	return nameIndex(MidiKeys::CardName(path)) ;   // (los puertos de un mismo aparato cuentan como uno)
}

// ---- trk2als: controladores por Bluetooth -----------------------------
// Un controlador MIDI por Bluetooth (el Akai LPD8 Wireless) no aparece como
// puerto crudo (/dev/snd/midiC*): el sistema (BlueZ) lo pone en el
// secuenciador de ALSA. Chancho abre /dev/snd/seq (sin librerías, como lo
// demás), se suscribe a los puertos de los programas (los aparatos por cable
// ya llegan por el otro lado: esos son del kernel y aquí se saltan) y lee de
// ahí notas y controles.
struct SeqSrc { int client, port ; unsigned char dev ; bool seen ; } ;

static int seqOpen(int &me, int &port) {
	int fd = open("/dev/snd/seq",O_RDWR|O_NONBLOCK) ;
	if (fd < 0) return -1 ;
	struct snd_seq_client_info ci ;
	memset(&ci,0,sizeof(ci)) ;
	if (ioctl(fd,SNDRV_SEQ_IOCTL_CLIENT_ID,&me) < 0) { close(fd) ; return -1 ; }
	ci.client = me ;
	if (ioctl(fd,SNDRV_SEQ_IOCTL_GET_CLIENT_INFO,&ci) == 0) {
		snprintf(ci.name,sizeof(ci.name),"Chancho 6") ;
		ioctl(fd,SNDRV_SEQ_IOCTL_SET_CLIENT_INFO,&ci) ;
	}
	struct snd_seq_port_info pi ;
	memset(&pi,0,sizeof(pi)) ;
	pi.addr.client = (unsigned char)me ;
	pi.capability = SNDRV_SEQ_PORT_CAP_WRITE|SNDRV_SEQ_PORT_CAP_SUBS_WRITE ;
	pi.type = SNDRV_SEQ_PORT_TYPE_MIDI_GENERIC|SNDRV_SEQ_PORT_TYPE_APPLICATION ;
	pi.midi_channels = 16 ;
	snprintf(pi.name,sizeof(pi.name),"MIDI in") ;
	if (ioctl(fd,SNDRV_SEQ_IOCTL_CREATE_PORT,&pi) < 0) { close(fd) ; return -1 ; }
	port = pi.addr.port ;
	return fd ;
}

// los puertos de programas (Bluetooth) que hay ahora: los nuevos se
// suscriben, los que ya no están se sueltan
static void seqScan(int fd, int me, int port, std::vector<SeqSrc> &src) {
	for (size_t k = 0; k < src.size(); k++) src[k].seen = false ;
	struct snd_seq_client_info ci ;
	memset(&ci,0,sizeof(ci)) ;
	ci.client = -1 ;
	while (ioctl(fd,SNDRV_SEQ_IOCTL_QUERY_NEXT_CLIENT,&ci) == 0) {
		if (ci.client == me || ci.type != USER_CLIENT) continue ;
		struct snd_seq_port_info pi ;
		memset(&pi,0,sizeof(pi)) ;
		pi.addr.client = (unsigned char)ci.client ;
		pi.addr.port = 255 ;   // (el que sigue es el 0)
		while (ioctl(fd,SNDRV_SEQ_IOCTL_QUERY_NEXT_PORT,&pi) == 0) {
			const unsigned int want = SNDRV_SEQ_PORT_CAP_READ|SNDRV_SEQ_PORT_CAP_SUBS_READ ;
			if ((pi.capability & want) != want) continue ;
			bool had = false ;
			for (size_t k = 0; k < src.size(); k++)
				if (src[k].client == pi.addr.client && src[k].port == pi.addr.port) { src[k].seen = true ; had = true ; }
			struct snd_seq_port_subscribe sub ;
			memset(&sub,0,sizeof(sub)) ;
			sub.sender = pi.addr ;
			sub.dest.client = (unsigned char)me ;
			sub.dest.port = (unsigned char)port ;
			if (had) {
				// trk2als: el Bluetooth a veces se cae y vuelve en menos de una
				// vuelta, con el mismo número: el puerto parece el de antes pero
				// la suscripción se perdió y ya no llega nada. Se pide de nuevo
				// en cada vuelta: si sigue viva el sistema la rechaza (ocupado)
				// y no pasa nada; si se había perdido, vuelve
				if (ioctl(fd,SNDRV_SEQ_IOCTL_SUBSCRIBE_PORT,&sub) == 0)
					Trace::Log("MIDI","controlador por Bluetooth: se recuperó la conexión perdida (%d:%d)",(int)pi.addr.client,(int)pi.addr.port) ;
				continue ;
			}
			if (ioctl(fd,SNDRV_SEQ_IOCTL_SUBSCRIBE_PORT,&sub) < 0) continue ;
			std::string clean ;
			for (size_t i = 0; i < sizeof(ci.name) && ci.name[i]; i++)
				if (isalnum((unsigned char)ci.name[i]) || ci.name[i] == '_' || ci.name[i] == '-') clean += ci.name[i] ;
			if (clean.empty()) clean = "bluetooth" ;
			SeqSrc s ;
			s.client = pi.addr.client ; s.port = pi.addr.port ; s.seen = true ;
			s.dev = nameIndex(clean) ;
			bool first = true ;
			for (size_t k = 0; k < src.size(); k++) if (src[k].dev == s.dev) first = false ;
			src.push_back(s) ;
			MidiKeys::NotePort(clean,MidiKeys::P_HAS_IN|MidiKeys::P_BT) ;   // trk2als: (por Bluetooth)
			if (first) portOpened(s.dev) ;
			Trace::Log("MIDI","controlador por Bluetooth: %s (%d:%d)",clean.c_str(),s.client,s.port) ;
		}
	}
	for (size_t k = 0; k < src.size();) {
		if (src[k].seen) { k++ ; continue ; }
		unsigned char dev = src[k].dev ;
		src.erase(src.begin()+k) ;
		bool left = false ;
		for (size_t j = 0; j < src.size(); j++) if (src[j].dev == dev) left = true ;
		if (!left) {
			Trace::Log("MIDI","controlador por Bluetooth desconectado: %s",MidiKeys::DevName(dev).c_str()) ;
			portClosed(dev) ;
		}
	}
}


// ---- trk2als: buscar por Bluetooth ---------------------------------------
static pthread_mutex_t btLock = PTHREAD_MUTEX_INITIALIZER ;
static std::vector<MidiKeys::BtDev> btFound_ ;
static bool btBusy_ = false ;
static unsigned long btUntil_ = 0 ;
static std::string btMsg_ ;
static std::vector<std::string> btQueue_ ;   // los que hay que dar de alta

// una orden de bluetoothctl (con sudo si se puede, y con tope de tiempo):
// lo que respondió. TRK_BTCTL: otro programa, para probar sin Bluetooth
static std::string btRun(const std::string &args, int secs) {
	static int sudo = -1 ;
	if (sudo < 0) sudo = system("sudo -n true >/dev/null 2>&1") == 0 ? 1 : 0 ;
	const char *alt = getenv("TRK_BTCTL") ;
	char t[16] ;
	snprintf(t,sizeof(t),"%d",secs) ;
	// (aquí FILE es el del FileSystem de Chancho: la respuesta va a un
	// archivo y se lee con open/read)
	const char *tmp = "/tmp/chancho-bt.txt" ;
	std::string cmd = std::string("timeout ") + t + " " + (sudo && !alt ? "sudo -n " : "") + (alt ? alt : "bluetoothctl") + " " + args + " >" + tmp + " 2>&1" ;
	std::string out ;
	int r = system(cmd.c_str()) ;
	(void)r ;
	int fd = open(tmp,O_RDONLY) ;
	if (fd < 0) return out ;
	char b[1024] ;
	int n ;
	while ((n = read(fd,b,sizeof(b))) > 0 && out.size() < 65536) out.append(b,n) ;
	close(fd) ;
	return out ;
}

static std::string btField(const std::string &info, const char *key) {   // "Name: SHS-300" -> SHS-300
	size_t k = info.find(key) ;
	if (k == std::string::npos) return "" ;
	k += strlen(key) ;
	size_t e = info.find('\n',k) ;
	std::string v = info.substr(k,e == std::string::npos ? std::string::npos : e-k) ;
	while (!v.empty() && (v[0] == ' ' || v[0] == '\t')) v.erase(0,1) ;
	while (!v.empty() && (v[v.size()-1] == '\r' || v[v.size()-1] == ' ')) v.erase(v.size()-1) ;
	return v ;
}

static bool btIsMidi(const std::string &info) {
	if (info.find("03b80e5a") != std::string::npos) return true ;   // el servicio MIDI por Bluetooth
	std::string n = btField(info,"Name:") ;
	for (size_t i = 0; i < n.size(); i++) n[i] = (char)tolower((unsigned char)n[i]) ;
	static const char *w[] = {"akai","lpd8","lightpad","block","roli","widi","shs","yamaha","sonogenic","midi",0} ;
	for (int i = 0; w[i]; i++) if (n.find(w[i]) != std::string::npos) return true ;
	return false ;
}

static void btLook() {   // lo que ve el Bluetooth ahora: los MIDI, a la lista
	std::string all = btRun("devices",8) ;
	size_t a = 0 ;
	while (a < all.size()) {
		size_t e = all.find('\n',a) ;
		if (e == std::string::npos) e = all.size() ;
		std::string line = all.substr(a,e-a) ;
		a = e + 1 ;
		size_t d = line.find("Device ") ;
		if (d == std::string::npos || line.size() < d + 24) continue ;
		std::string mac = line.substr(d+7,17) ;
		bool had = false ;
		pthread_mutex_lock(&btLock) ;
		for (size_t k = 0; k < btFound_.size(); k++) if (btFound_[k].mac == mac) had = true ;
		pthread_mutex_unlock(&btLock) ;
		if (had) continue ;
		std::string info = btRun("info " + mac,8) ;
		if (!btIsMidi(info)) continue ;
		MidiKeys::BtDev dv ;
		dv.mac = mac ;
		dv.name = btField(info,"Name:") ;
		if (dv.name.empty()) dv.name = mac ;
		dv.state = btField(info,"Trusted:") == "yes" ? MidiKeys::BT_KNOWN : MidiKeys::BT_NEW ;
		pthread_mutex_lock(&btLock) ;
		btFound_.push_back(dv) ;
		pthread_mutex_unlock(&btLock) ;
		Trace::Log("MIDI","bluetooth: encontrado %s (%s)%s",dv.name.c_str(),mac.c_str(),dv.state == MidiKeys::BT_KNOWN ? " ya de confianza" : "") ;
	}
}

static void btSetState(const std::string &mac, int st) {
	pthread_mutex_lock(&btLock) ;
	for (size_t k = 0; k < btFound_.size(); k++) if (btFound_[k].mac == mac) btFound_[k].state = st ;
	pthread_mutex_unlock(&btLock) ;
}

static void *btThread(void *) {
	// el servicio, por si está apagado (sin él, bluetoothctl espera para siempre)
	if (!getenv("TRK_BTCTL")) {
		if (system("command -v bluetoothctl >/dev/null 2>&1") != 0) {
			pthread_mutex_lock(&btLock) ;
			btMsg_ = "esta consola no tiene Bluetooth" ;
			btBusy_ = false ;
			pthread_mutex_unlock(&btLock) ;
			return 0 ;
		}
		if (system("systemctl is-active --quiet bluetooth 2>/dev/null") != 0) {
			Trace::Log("MIDI","bluetooth: el servicio estaba apagado; se prende") ;
			int r = system("sudo -n systemctl start bluetooth >/dev/null 2>&1; sleep 3") ;
			(void)r ;
		}
	}
	btRun("power on",8) ;
	// la búsqueda corre aparte (20 s); mientras, cada 3 s se mira qué hay
	std::string cmd = std::string("timeout 22 ") + (getenv("TRK_BTCTL") ? getenv("TRK_BTCTL") : "bluetoothctl") + " --timeout 20 scan on >/dev/null 2>&1 &" ;
	if (!getenv("TRK_BTCTL") && system("sudo -n true >/dev/null 2>&1") == 0) cmd = "timeout 22 sudo -n bluetoothctl --timeout 20 scan on >/dev/null 2>&1 &" ;
	int r = system(cmd.c_str()) ;
	(void)r ;
	for (;;) {
		btLook() ;
		std::vector<std::string> q ;
		pthread_mutex_lock(&btLock) ;
		q.swap(btQueue_) ;
		bool over = nowMs() > btUntil_ ;
		pthread_mutex_unlock(&btLock) ;
		for (size_t k = 0; k < q.size(); k++) {   // dar de alta (como el guion)
			const std::string &mac = q[k] ;
			Trace::Log("MIDI","bluetooth: dando de alta %s",mac.c_str()) ;
			btRun("pair " + mac,20) ;   // (con el Akai y el keytar falla, y no importa)
			btRun("trust " + mac,8) ;
			btRun("connect " + mac,20) ;
			std::string info = btRun("info " + mac,8) ;
			bool ok = btField(info,"Connected:") == "yes" ;
			btSetState(mac,ok ? MidiKeys::BT_DONE : MidiKeys::BT_FAILED) ;
			Trace::Log("MIDI","bluetooth: %s %s",mac.c_str(),ok ? "conectado y de confianza" : "no se pudo conectar") ;
		}
		pthread_mutex_lock(&btLock) ;
		bool more = !btQueue_.empty() ;
		if (over && !more) { btBusy_ = false ; pthread_mutex_unlock(&btLock) ; break ; }
		pthread_mutex_unlock(&btLock) ;
		usleep(over ? 300000 : 3000000) ;
	}
	return 0 ;
}

void MidiKeys::BtSearch() {
	pthread_mutex_lock(&btLock) ;
	if (btBusy_) { pthread_mutex_unlock(&btLock) ; return ; }
	btBusy_ = true ;
	btFound_.clear() ;
	btQueue_.clear() ;
	btMsg_.clear() ;
	btUntil_ = nowMs() + 21000 ;
	pthread_mutex_unlock(&btLock) ;
	pthread_t t ;
	if (pthread_create(&t,0,btThread,0) == 0) pthread_detach(t) ;
	else { pthread_mutex_lock(&btLock) ; btBusy_ = false ; pthread_mutex_unlock(&btLock) ; }
}

void MidiKeys::BtAdd(const std::string &mac) {
	pthread_mutex_lock(&btLock) ;
	for (size_t k = 0; k < btFound_.size(); k++)
		if (btFound_[k].mac == mac && btFound_[k].state != BT_ADDING) { btFound_[k].state = BT_ADDING ; btQueue_.push_back(mac) ; }
	bool idle = !btBusy_ ;
	if (idle) btBusy_ = true ;
	pthread_mutex_unlock(&btLock) ;
	if (idle) {   // (ya había terminado de buscar: un hilo solo para dar de alta)
		pthread_mutex_lock(&btLock) ;
		btUntil_ = 0 ;
		pthread_mutex_unlock(&btLock) ;
		pthread_t t ;
		if (pthread_create(&t,0,btThread,0) == 0) pthread_detach(t) ;
	}
}

bool MidiKeys::BtStatus(std::vector<BtDev> &out, int &secsLeft, std::string &msg) {
	pthread_mutex_lock(&btLock) ;
	out = btFound_ ;
	unsigned long n = nowMs() ;
	secsLeft = btBusy_ && btUntil_ > n ? int((btUntil_ - n + 999) / 1000) : 0 ;
	msg = btMsg_ ;
	bool busy = btBusy_ ;
	pthread_mutex_unlock(&btLock) ;
	return busy ;
}

void MidiKeys::push(unsigned char status, unsigned char d1, unsigned char d2, unsigned char dev) {
	MidiKeyEvent e ;
	e.status = status ;
	e.d1 = d1 ;
	e.d2 = d2 ;
	e.dev = dev ;
	bool tell = false ;
	// trk2als: (registro) cada segundo con movimiento: cuánto llegó, de quién
	// y cuánto se aceptó; para saber dónde se pierde una nota
	static int gotN = 0, okN = 0 ;
	static time_t logAt = 0 ;
	static std::string logFrom, logIn ;
	bool logNow = false ; int lg = 0, lo = 0 ; std::string lf, li ;
	pthread_mutex_lock(&qLock) ;
	gotN++ ;
	if (dev < names_.size()) logFrom = names_[dev] ;
	if (dev < names_.size() && !surface_[dev] && inOk(names_[dev])) okN++ ;
	if (time(0) != logAt) { logAt = time(0) ; logNow = true ; lg = gotN ; lo = okN ; lf = logFrom ; li = input_ ; gotN = okN = 0 ; }
	if (surface_[dev]) {   // la superficie de control: a su fila
		if (surfQ_.size() < 256) surfQ_.push_back(e) ;
	} else {
	// MIDI in: solo el aparato escogido
	// (y los fijados a una pista)
	if (dev >= names_.size() || !inOk(names_[dev])) {
		pthread_mutex_unlock(&qLock) ;
		if (logNow) Trace::Log("MIDI","llegaron %d de %s, aceptados %d",lg,lf.c_str(),lo) ;
		return ;
	}
	if (queue_.size() < 512) queue_.push_back(e) ;
	}
	if (!told_) { told_ = true ; tell = true ; }
	pthread_mutex_unlock(&qLock) ;
	if (logNow) Trace::Log("MIDI","llegaron %d de %s, aceptados %d",lg,lf.c_str(),lo) ;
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
	std::vector<SeqSrc> seqSrc ;          // los de Bluetooth (secuenciador de ALSA)
	int seqFd = -1, seqMe = -1, seqPort = -1 ;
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
			if (seqFd < 0) seqFd = seqOpen(seqMe,seqPort) ;
			if (seqFd >= 0) seqScan(seqFd,seqMe,seqPort,seqSrc) ;
			if (scanning_) { pthread_mutex_lock(&qLock) ; scanning_ = false ; pthread_mutex_unlock(&qLock) ; }
		}
		if (ports.empty() && seqFd < 0) { usleep(250000) ; continue ; }
		std::vector<struct pollfd> pf(ports.size()+(seqFd >= 0 ? 1 : 0)) ;
		if (seqFd >= 0) {
			pf[ports.size()].fd = seqFd ;
			pf[ports.size()].events = POLLIN ;
			pf[ports.size()].revents = 0 ;
		}
		for (size_t k = 0; k < ports.size(); k++) {
			pf[k].fd = ports[k].fd ;
			pf[k].events = POLLIN ;
			pf[k].revents = 0 ;
		}
		int r = poll(&pf[0],pf.size(),200) ;
		if (r <= 0) continue ;
		if (seqFd >= 0 && (pf[ports.size()].revents & POLLIN)) {   // lo de Bluetooth
			struct snd_seq_event evs[32] ;
			int n = read(seqFd,evs,sizeof(evs)) ;
			int count = n > 0 ? n/(int)sizeof(evs[0]) : 0 ;
			for (int i = 0; i < count; i++) {
				const struct snd_seq_event &ev = evs[i] ;
				// (un sysex trae sus bytes en las casillas que siguen: se saltan)
				if ((ev.flags & SNDRV_SEQ_EVENT_LENGTH_MASK) == SNDRV_SEQ_EVENT_LENGTH_VARIABLE)
					i += (ev.data.ext.len+sizeof(evs[0])-1)/sizeof(evs[0]) ;
				int dev = -1 ;
				for (size_t k = 0; k < seqSrc.size(); k++)
					if (seqSrc[k].client == ev.source.client && seqSrc[k].port == ev.source.port) dev = seqSrc[k].dev ;
				if (dev < 0) continue ;
				{	// trk2als: (registro) los primeros 120 mensajes por Bluetooth de cada
					// sesión, tal cual, para ver qué manda un controlador nuevo
					// (sin las señales de vida, tipo 42, que llegan cada 200 ms, ni
					// las notas, que ya se ven bien: solo lo demás, la rueda, perillas...)
					static int said = 0 ;
					if (said < 120 && ev.type != SNDRV_SEQ_EVENT_SENSING && ev.type != SNDRV_SEQ_EVENT_NOTEON && ev.type != SNDRV_SEQ_EVENT_NOTEOFF) {
						said++ ;
						bool isNote = ev.type == SNDRV_SEQ_EVENT_NOTEON || ev.type == SNDRV_SEQ_EVENT_NOTEOFF ;
						Trace::Log("MIDIBT","%u ms tipo %d canal %d %s %d valor %d",(unsigned)SDL_GetTicks(),(int)ev.type,
						           isNote ? ev.data.note.channel+1 : ev.data.control.channel+1,isNote ? "nota" : "param",
						           isNote ? (int)ev.data.note.note : (int)ev.data.control.param,
						           isNote ? (int)ev.data.note.velocity : (int)ev.data.control.value) ;
					}
				}
				if (ev.type == SNDRV_SEQ_EVENT_NOTEON && ev.data.note.velocity > 0)
					push(0x90 | (ev.data.note.channel & 0x0F),ev.data.note.note & 0x7F,ev.data.note.velocity & 0x7F,(unsigned char)dev) ;
				else if (ev.type == SNDRV_SEQ_EVENT_NOTEON || ev.type == SNDRV_SEQ_EVENT_NOTEOFF)
					push(0x80 | (ev.data.note.channel & 0x0F),ev.data.note.note & 0x7F,0,(unsigned char)dev) ;
				else if (ev.type == SNDRV_SEQ_EVENT_PITCHBEND) {   // (la rueda: -8192..8191 -> dos bytes de 7)
					int u = ev.data.control.value + 8192 ;
					if (u < 0) u = 0 ;
					if (u > 16383) u = 16383 ;
					push(0xE0 | (ev.data.control.channel & 0x0F),u & 0x7F,(u >> 7) & 0x7F,(unsigned char)dev) ;
				}
				else if (ev.type == SNDRV_SEQ_EVENT_CONTROLLER)
					push(0xB0 | (ev.data.control.channel & 0x0F),ev.data.control.param & 0x7F,ev.data.control.value & 0x7F,(unsigned char)dev) ;
			}
		}
		if (seqFd >= 0) pf.pop_back() ;   // (abajo, pf va a la par de ports)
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
					else if (hi == 0x80 || hi == 0x90 || hi == 0xB0 || hi == 0xE0) push(mp.run,mp.buf[0],mp.buf[1],mp.dev) ;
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
void MidiKeys::SetPinned(const std::vector<std::string> &) {}
void MidiKeys::Ports(std::vector<Port> &o) { o.clear() ; }
int MidiKeys::PortFlags(const std::string &) { return 0 ; }
void MidiKeys::SetPortFlags(const std::string &, int) {}
bool MidiKeys::ForgetPort(const std::string &) { return true ; }
void MidiKeys::NotePort(const std::string &, int) {}
void MidiKeys::SetOutOpen(const std::string &, bool) {}
void MidiKeys::InputNames(std::vector<std::string> &o) { o.clear() ; }
void MidiKeys::SavePorts() {}
void MidiKeys::LoadPorts() {}
void MidiKeys::BtSearch() {}
void MidiKeys::BtAdd(const std::string &) {}
bool MidiKeys::BtStatus(std::vector<BtDev> &o, int &s, std::string &m) { o.clear() ; s = 0 ; m = "sin Bluetooth" ; return false ; }
bool MidiKeys::AnySync() { return false ; }
std::string MidiKeys::CardName(const std::string &) { return "" ; }
bool MidiKeys::TakeAutoPick(std::string &) { return false ; }
bool MidiKeys::TakeNotice(std::string &) { return false ; }
bool MidiKeys::PopSurface(MidiKeyEvent &) { return false ; }

#endif
