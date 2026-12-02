#include "HidProbe.h"
#include "System/Console/Trace.h"

#if defined(__linux__)
#include <pthread.h>
#include <glob.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <errno.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <set>
#include <map>

static pthread_mutex_t msgLock = PTHREAD_MUTEX_INITIALIZER ;
static std::string pending ;

static void say(const std::string &m) {
	pthread_mutex_lock(&msgLock) ;
	pending = m ;
	pthread_mutex_unlock(&msgLock) ;
}

bool HidProbe::TakeMessage(std::string &out) {
	pthread_mutex_lock(&msgLock) ;
	bool any = !pending.empty() ;
	if (any) { out = pending ; pending.clear() ; }
	pthread_mutex_unlock(&msgLock) ;
	return any ;
}

static std::string readFile(const std::string &p) {
	int fd = open(p.c_str(), O_RDONLY) ;
	if (fd < 0) return "" ;
	char b[512] ;
	int n = read(fd, b, sizeof(b) - 1) ;
	close(fd) ;
	if (n <= 0) return "" ;
	b[n] = 0 ;
	std::string s(b) ;
	while (!s.empty() && (s[s.size() - 1] == '\n' || s[s.size() - 1] == ' ')) s.erase(s.size() - 1) ;
	return s ;
}

static std::string base(const std::string &p) {
	size_t k = p.rfind('/') ;
	return k == std::string::npos ? p : p.substr(k + 1) ;
}

static std::string linkName(const std::string &p) {
	char b[256] ;
	int n = readlink(p.c_str(), b, sizeof(b) - 1) ;
	if (n <= 0) return "(ninguno)" ;
	b[n] = 0 ;
	return base(b) ;
}

static double nowSec() {
	struct timespec t ;
	clock_gettime(CLOCK_MONOTONIC, &t) ;
	return t.tv_sec + t.tv_nsec / 1e9 ;
}

// los mensajes que manda al tocarlo (20 s): cuántos de cada tipo y los
// primeros distintos en hex
static void listen(int fd, const std::string &node) {
	Trace::Log("HID", "%s: escuchando 20 s (toca pads, botones, la perilla y la tira)", node.c_str()) ;
	say("Mikro: toca pads y botones (20 s)") ;
	std::map<int, int> perId ;
	std::set<std::string> seen ;
	int logged = 0, total = 0 ;
	double end = nowSec() + 20 ;
	while (nowSec() < end) {
		struct pollfd p = {fd, POLLIN, 0} ;
		if (poll(&p, 1, 200) <= 0) continue ;
		unsigned char b[512] ;
		int n = read(fd, b, sizeof(b)) ;
		if (n <= 0) { if (errno != EAGAIN) break ; continue ; }
		total++ ;
		perId[b[0]]++ ;
		char hex[3 * 48 + 1] ;
		int k = 0 ;
		for (int i = 0; i < n && i < 48; i++) k += snprintf(hex + k, sizeof(hex) - k, "%02x ", b[i]) ;
		std::string h(hex, k) ;
		if (logged < 60 && !seen.count(h)) {
			seen.insert(h) ;
			Trace::Log("HID", "  [%d bytes] %s", n, h.c_str()) ;
			logged++ ;
		}
	}
	for (std::map<int, int>::iterator it = perId.begin(); it != perId.end(); ++it)
		Trace::Log("HID", "  tipo 0x%02x: %d mensajes", it->first, it->second) ;
	Trace::Log("HID", "%s: %d mensajes en total", node.c_str(), total) ;
	char m[80] ;
	snprintf(m, sizeof(m), total ? "Mikro: leí %d mensajes (ver log.txt)" : "Mikro: abierto pero no mandó nada", total) ;
	say(m) ;
}

// un aparato de NI: lo que se ve de él
static void probe(const std::string &dev) {
	std::string vid = readFile(dev + "/idVendor"), pid = readFile(dev + "/idProduct") ;
	Trace::Log("HID", "--- aparato de Native Instruments en %s ---", base(dev).c_str()) ;
	Trace::Log("HID", "id %s:%s  \"%s\" / \"%s\"  serie %s  velocidad %s", vid.c_str(), pid.c_str(),
	           readFile(dev + "/manufacturer").c_str(), readFile(dev + "/product").c_str(),
	           readFile(dev + "/serial").c_str(), readFile(dev + "/speed").c_str()) ;
	glob_t g ;
	std::string pat = dev + "/" + base(dev) + ":*" ;
	if (glob(pat.c_str(), 0, 0, &g) == 0) {
		for (size_t i = 0; i < g.gl_pathc; i++) {
			std::string itf = g.gl_pathv[i] ;
			Trace::Log("HID", "  interfaz %s: clase %s sub %s proto %s, driver %s", base(itf).c_str(),
			           readFile(itf + "/bInterfaceClass").c_str(), readFile(itf + "/bInterfaceSubClass").c_str(),
			           readFile(itf + "/bInterfaceProtocol").c_str(), linkName(itf + "/driver").c_str()) ;
		}
		globfree(&g) ;
	}
	Trace::Log("HID", "kernel: %s", readFile("/proc/version").c_str()) ;
	std::string cards = readFile("/proc/asound/cards") ;
	Trace::Log("HID", "tarjetas de sonido/MIDI: %s", cards.empty() ? "(ninguna)" : cards.c_str()) ;
	// los hidraw que son de NI
	bool anyHid = false, opened = false ;
	std::string firstNode ;
	if (glob("/sys/class/hidraw/hidraw*", 0, 0, &g) == 0) {
		for (size_t i = 0; i < g.gl_pathc; i++) {
			std::string h = g.gl_pathv[i], ue = readFile(h + "/device/uevent") ;
			Trace::Log("HID", "%s: %s", base(h).c_str(), ue.c_str()) ;
			for (size_t k = 0; k < ue.size(); k++) if (ue[k] == '\n') ue[k] = ' ' ;
			std::string up = ue ;
			for (size_t k = 0; k < up.size(); k++) up[k] = toupper(up[k]) ;
			if (up.find("000017CC") == std::string::npos) continue ;
			anyHid = true ;
			std::string node = "/dev/" + base(h) ;
			struct stat st ;
			if (stat(node.c_str(), &st) != 0) { Trace::Log("HID", "%s no existe", node.c_str()) ; continue ; }
			Trace::Log("HID", "%s: permisos %o, dueño %d:%d", node.c_str(), st.st_mode & 0777, st.st_uid, st.st_gid) ;
			int fd = open(node.c_str(), O_RDWR | O_NONBLOCK) ;
			if (fd < 0 && errno == EACCES) {   // solo root: el lanzador ya usa sudo sin contraseña (tiempo real)
				std::string cmd = "sudo -n chmod a+rw " + node + " 2>/dev/null" ;
				int rc = system(cmd.c_str()) ;
				Trace::Log("HID", "%s: sin permiso; sudo chmod a+rw: %s", node.c_str(), rc == 0 ? "sí" : "no se pudo") ;
				if (rc == 0) fd = open(node.c_str(), O_RDWR | O_NONBLOCK) ;
			}
			if (fd < 0) {
				Trace::Log("HID", "%s: no abre para leer y escribir (%s)", node.c_str(), strerror(errno)) ;
				fd = open(node.c_str(), O_RDONLY | O_NONBLOCK) ;
				if (fd < 0) { Trace::Log("HID", "%s: tampoco para leer (%s)", node.c_str(), strerror(errno)) ; continue ; }
				Trace::Log("HID", "%s: abre solo para leer (las luces no se podrían)", node.c_str()) ;
			} else Trace::Log("HID", "%s: abre para leer y escribir (luces y pantalla se podrían)", node.c_str()) ;
			if (!opened) { opened = true ; firstNode = node ; listen(fd, node) ; }
			close(fd) ;
		}
		globfree(&g) ;
	} else Trace::Log("HID", "no hay /sys/class/hidraw (el kernel no tiene hidraw)") ;
	if (!anyHid) {
		Trace::Log("HID", "ningún hidraw es de NI") ;
		say("Mikro: conectado, pero sin hidraw (ver log.txt)") ;
	} else if (!opened) say("Mikro: hay hidraw pero no abre (ver log.txt)") ;
	Trace::Log("HID", "--- fin del diagnóstico ---") ;
}

static void *probeThread(void *) {
	std::set<std::string> known ;
	for (;;) {
		glob_t g ;
		std::set<std::string> now ;
		if (glob("/sys/bus/usb/devices/*", 0, 0, &g) == 0) {
			for (size_t i = 0; i < g.gl_pathc; i++) {
				std::string d = g.gl_pathv[i] ;
				if (d.find(':') != std::string::npos) continue ;   // (interfaces)
				if (readFile(d + "/idVendor") != "17cc") continue ;
				now.insert(d) ;
				if (!known.count(d)) {
					say("Mikro: lo veo, revisando... (ver log.txt)") ;
					probe(d) ;
				}
			}
			globfree(&g) ;
		}
		known = now ;
		sleep(2) ;
	}
	return 0 ;
}

void HidProbe::Start() {
	static bool started = false ;
	if (started) return ;
	started = true ;
	pthread_t t ;
	if (pthread_create(&t, 0, probeThread, 0) == 0) pthread_detach(t) ;
}

#else
void HidProbe::Start() {}
bool HidProbe::TakeMessage(std::string &) { return false ; }
#endif
