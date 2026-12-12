// trk2als: Native Instruments Maschine Mikro MK3 como superficie de control de
// Chancho (ver MaschineMikroMK3.h y el mockup: mockup_mikro_botones.png y
// mockup_mikro_pads.png). El protocolo (reportes HID) es el que documentó el
// driver libre de r00tman (maschine-mikro-mk3-driver, MIT):
//   - entra 0x01: botones (bytes 1..6, un bit cada uno), perilla (byte 7),
//     tira táctil (byte 10: 1..200; 0 = sin tocar)
//   - entra 0x02: pads, de a tres bytes: pad (0 = arriba a la izquierda),
//     evento | presión alta, presión baja (12 bits)
//   - sale 0x80 + 80 bytes: luces (0..38 botones, 39..54 pads, 55..79 tira)
//   - sale la pantalla (128 x 32, un bit por punto) en dos mitades

#include "MaschineMikroMK3.h"
#include "Application/Views/ViewData.h"
#include "Application/Player/Player.h"
#include "Application/Player/MidiKeys.h"
#include "Services/Audio/AudioDriver.h"
#include "Application/Views/MidiCapture.h"
#include "Application/Views/UIController.h"
#include "Application/Views/ClipView.h"
#include "Application/Views/InstrumentView.h"
#include "Application/Model/Mixer.h"
#include "Application/Model/Scale.h"
#include "Application/Model/Config.h"
#include "Application/Model/Clip.h"
#include "Application/Model/Song.h"
#include "Application/Model/Project.h"
#include "Application/Instruments/InstrumentBank.h"
#include "Foundation/Variables/Variable.h"
#include "Application/Mixer/MixerService.h"
#include "Application/Instruments/SampleInstrument.h"
#include "Application/Instruments/Sticks.h"
#include "Application/Instruments/PlaitsVoice.h"
#include "Application/Instruments/MidiInstrument.h"
#include "UIFramework/BasicDatas/FontConfig.h"
#include "System/System/System.h"
#include "System/Console/Trace.h"
#include <pthread.h>
#include <sched.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <glob.h>
#include <math.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <strings.h>
#include <deque>
#include <string>
#include <vector>
#ifdef SDL2
#include <SDL2/SDL.h>
#endif

/************************************************************
 los botones (su número es el bit del reporte y también su luz)
 ************************************************************/
enum {
	B_MASCHINE = 0, B_STAR, B_BROWSE, B_VOLUME, B_SWING, B_TEMPO, B_PLUGIN, B_SAMPLING,
	B_LEFT, B_RIGHT, B_PITCH, B_MOD, B_PERFORM, B_NOTES, B_GROUP, B_AUTO,
	B_LOCK, B_NOTEREPEAT, B_RESTART, B_ERASE, B_TAP, B_FOLLOW, B_PLAY, B_REC,
	B_STOP, B_SHIFT, B_FIXEDVEL, B_PADMODE, B_KEYBOARD, B_CHORDS, B_STEP, B_SCENE,
	B_PATTERN, B_EVENTS, B_VARIATION, B_DUPLICATE, B_SELECT, B_SOLO, B_MUTE,
	B_ENCPRESS, B_ENCTOUCH, B_COUNT
} ;

// los modos (lo que muestran los 16 pads) y lo que se ve mientras se
// sostiene un botón (Shift, Events, Mute...)
enum { M_CLIPS, M_SCENES, M_TRACKS, M_KIT, M_KEYS, M_STEP, M_MIXER, M_EDIT } ;   // (M_EDIT: PATTERN, editar el clip)
enum { L_CLIPS, L_SCENES, L_TRACKS, L_KIT, L_KEYS, L_STEP, L_MIXER, L_BARS, L_SHIFT, L_EDIT } ;

/************************************************************
 el hilo: abre el aparato, lee sus reportes y los deja en la cola
 ************************************************************/
enum { EV_BTN, EV_ENC, EV_STRIP, EV_PADON, EV_PADOFF, EV_REPEAT, EV_CONN, EV_EARLY } ;
struct MkEv { int type, a, b ; unsigned long t ; } ;

static pthread_mutex_t mkMx = PTHREAD_MUTEX_INITIALIZER ;
// escribir al aparato tarda (USB: varios ms por reporte): lo hace otro hilo,
// con su propio candado, para que ni los pads ni el hilo principal esperen
static pthread_mutex_t mkIoMx = PTHREAD_MUTEX_INITIALIZER ;    // el fd mientras se escribe o se cierra
static pthread_mutex_t mkOutMx = PTHREAD_MUTEX_INITIALIZER ;   // lo pendiente de mandar
static pthread_cond_t mkOutCv = PTHREAD_COND_INITIALIZER ;
static unsigned char mkOutLed[81], mkOutScr[2][265] ;
static bool mkOutLedPend = false, mkOutScrPend = false ;
static int mkFd = -1, mkOutFd = -1 ;   // el aparato (o la fifo de prueba) y, en prueba, adónde va lo que sale
static bool mkTest = false ;
static std::deque<MkEv> mkQ ;
static bool mkTold = false ;           // ya se avisó al hilo principal (un evento SDL por tanda)
static int mkPressure[16] ;            // la presión de cada pad (12 bits), la última
static bool mkRepOn = false ;          // Note Repeat con pads sostenidos: el hilo marca el tiempo
static unsigned long mkRepNext = 0, mkRepMs = 125 ;
static std::string mkThreadMsg ;       // un aviso del hilo (permisos, conectado)

static void mkWake() {
#ifdef SDL2
	SDL_Event ev ;
	memset(&ev, 0, sizeof(ev)) ;
	ev.type = SDL_USEREVENT ;
	ev.user.code = MidiKeys::EVENT_CODE ;   // (AppWindow::DispatchMidi también atiende las superficies)
	SDL_PushEvent(&ev) ;
#endif
}

// (con mkMx tomado)
static void mkPushLocked(int type, int a, int b) {
	if (mkQ.size() < 512) { MkEv e = {type, a, b, System::GetInstance()->GetClock()} ; mkQ.push_back(e) ; }
	if (!mkTold) { mkTold = true ; mkWake() ; }
}

static std::string mkReadFile(const std::string &p) {
	FILE *f = fopen(p.c_str(), "r") ;
	if (!f) return "" ;
	char b[1024] ;
	size_t n = fread(b, 1, sizeof(b) - 1, f) ;
	fclose(f) ;
	b[n] = 0 ;
	return b ;
}

// busca el Mikro entre los hidraw (17cc:1700); si solo root puede abrirlo,
// sudo -n chmod (el lanzador ya usa sudo sin contraseña para el tiempo real)
static int mkOpenDevice(std::string &why) {
	glob_t g ;
	int fd = -1 ;
	why = "" ;
	if (glob("/sys/class/hidraw/hidraw*", 0, 0, &g) != 0) return -1 ;
	for (size_t i = 0; i < g.gl_pathc && fd < 0; i++) {
		std::string h = g.gl_pathv[i] ;
		std::string ue = mkReadFile(h + "/device/uevent") ;
		if (!strcasestr(ue.c_str(), "000017CC:00001700")) continue ;
		std::string node = "/dev/" + h.substr(h.rfind('/') + 1) ;
		fd = open(node.c_str(), O_RDWR) ;
		if (fd < 0 && errno == EACCES) {
			std::string cmd = "sudo -n chmod a+rw " + node + " 2>/dev/null" ;
			int rc = system(cmd.c_str()) ;
			Trace::Log("MIKRO", "%s: sin permiso; sudo chmod a+rw: %s", node.c_str(), rc == 0 ? "sí" : "no se pudo") ;
			fd = open(node.c_str(), O_RDWR) ;
		}
		if (fd < 0) why = "Mikro: no se puede abrir " + node + " (permisos)" ;
		else Trace::Log("MIKRO", "conectado en %s", node.c_str()) ;
	}
	globfree(&g) ;
	return fd ;
}

static unsigned char mkBtnPrev[6] ;
static int mkEncPrev = -1, mkStripPrev = 0 ;
static bool mkPadDownT[16] ;   // (del hilo) qué pads están apretados
// FIXED VEL: la fuerza no importa, así que el golpe suena con la primera
// presión que pase de este umbral (de 4095), sin esperar a que el Mikro
// termine de medir la fuerza y mande su aviso de golpe
static const int MK_EARLY_MIN = 256 ;
static bool mkEarly[16] ;            // ese pad sonó antes del aviso
static unsigned long mkEarlyT[16] ;  // cuándo

// tocar en Kit / Teclado lo hace el hilo que lee, en cuanto llega el golpe:
// el hilo principal puede estar dibujando y atrasaría el sonido (unos ms
// distintos en cada golpe: se siente raro). El hilo principal deja aquí qué
// suena en cada pad (mkFast) y el hilo deja lo que tocó (mkFastSnd)
struct MkFast { bool on ; int ch, note ; I_Instrument *in ; } ;
static MkFast mkFast[16] ;
static bool mkFastFixed = false ;
struct MkFastSnd { int ch, note ; bool preview ; } ;
static MkFastSnd mkFastSnd[16] = {{-1, 0, false}, {-1, 0, false}, {-1, 0, false}, {-1, 0, false}, {-1, 0, false}, {-1, 0, false}, {-1, 0, false}, {-1, 0, false},
                                   {-1, 0, false}, {-1, 0, false}, {-1, 0, false}, {-1, 0, false}, {-1, 0, false}, {-1, 0, false}, {-1, 0, false}, {-1, 0, false}} ;
struct MkFastAct { int idx, ch, note, vel ; I_Instrument *in ; bool on ; } ;

// (con mkMx) ¿hay algún botón sostenido que cambie lo que hacen los pads?
static bool mkFastBlocked() {
	static const int bl[] = {B_SHIFT, B_EVENTS, B_MUTE, B_SOLO, B_SELECT, B_ERASE, B_STOP, B_DUPLICATE,
	                         B_PATTERN, B_SCENE, B_PADMODE, B_KEYBOARD, B_STEP, B_VOLUME} ;
	for (size_t i = 0; i < sizeof(bl) / sizeof(int); i++)
		if ((mkBtnPrev[bl[i] / 8] >> (bl[i] % 8)) & 1) return true ;
	return false ;
}

static volatile int mkQueueAtHit[16] ;   // el audio ya calculado (en muestras) cuando sonó cada golpe
static void mkFastDo(const std::vector<MkFastAct> &acts) {
	Player *player = Player::GetInstance() ;
	for (size_t i = 0; i < acts.size(); i++) {
		const MkFastAct &a = acts[i] ;
		MkFastSnd &s = mkFastSnd[a.idx] ;
		if (a.on) {
			if (AudioDriver *d = AudioDriver::Current()) mkQueueAtHit[a.idx] = d->QueuedFrames() ;
			bool kit = a.in->GetType() == IT_SAMPLE && ((SampleInstrument *)a.in)->IsKit() ;
			s.ch = a.ch ;
			s.note = a.note ;
			// (antes, con la canción parada, el kit iba por la pre-escucha: sin velocity)
			s.preview = false ;
			(void)kit ;
			if (s.preview) player->PreviewNote(a.ch, a.in, a.note) ;   // (toma el candado él solo)
			else {
				MixerService::GetInstance()->Lock() ;
				player->LiveNoteOn(a.ch, a.in, a.note, a.vel) ;
				MixerService::GetInstance()->Unlock() ;
			}
		} else if (s.ch >= 0) {
			if (!s.preview) {
				MixerService::GetInstance()->Lock() ;
				player->LiveNoteOff(s.ch, s.note) ;
				MixerService::GetInstance()->Unlock() ;
			}
			s.ch = -1 ;
		}
	}
}

static void mkParse(const unsigned char *b, int n) {
	std::vector<MkFastAct> acts ;
	pthread_mutex_lock(&mkMx) ;
	if (b[0] == 0x01 && n >= 11) {
		for (int i = 0; i < B_COUNT; i++) {
			bool now = (b[1 + i / 8] >> (i % 8)) & 1, was = (mkBtnPrev[i / 8] >> (i % 8)) & 1 ;
			if (now != was) mkPushLocked(EV_BTN, i, now ? 1 : 0) ;
		}
		memcpy(mkBtnPrev, b + 1, 6) ;
		int e = b[7] ;
		if (mkEncPrev >= 0 && e != mkEncPrev) {
			int d = (e < 16 && mkEncPrev < 16) ? ((e - mkEncPrev + 8) & 15) - 8 : (signed char)(e - mkEncPrev) ;
			if (d) mkPushLocked(EV_ENC, d, 0) ;
		}
		mkEncPrev = e ;
		if (b[10] != mkStripPrev) { mkStripPrev = b[10] ; mkPushLocked(EV_STRIP, b[10], 0) ; }
	} else if (b[0] == 0x02) {
		for (int i = 1; i + 2 < n; i += 3) {
			int idx = b[i], evt = b[i + 1] & 0xF0, val = ((b[i + 1] & 0x0F) << 8) | b[i + 2] ;
			if (i > 1 && idx == 0 && evt == 0 && val == 0) break ;
			if (idx > 15) continue ;
			if (evt == 0x40 || evt == 0x10 || evt == 0x00) mkPressure[idx] = val ;
			if (mkEarly[idx] && (evt == 0x10 || evt == 0x00) && val > 0) {   // el aviso del golpe que ya sonó: cuánto se adelantó
				mkPushLocked(EV_EARLY, idx, int(System::GetInstance()->GetClock() - mkEarlyT[idx])) ;
				mkEarly[idx] = false ;
				continue ;
			}
			bool early = evt == 0x40 && val >= MK_EARLY_MIN && mkFastFixed && !mkPadDownT[idx] && mkFast[idx].on && mkFast[idx].in && !mkFastBlocked() ;
			if (early || ((evt == 0x10 || (evt == 0x00 && val > 0)) && !mkPadDownT[idx])) {
				mkPadDownT[idx] = true ;
				if (early) { mkEarly[idx] = true ; mkEarlyT[idx] = System::GetInstance()->GetClock() ; }
				bool fast = mkFast[idx].on && mkFast[idx].in && !mkFastBlocked() ;
				if (fast) {
					int v = mkFastFixed ? 100 : val >> 5 ;
					MkFastAct a = {idx, mkFast[idx].ch, mkFast[idx].note, v < 1 ? 1 : v > 127 ? 127 : v, mkFast[idx].in, true} ;
					acts.push_back(a) ;
				}
				mkPushLocked(EV_PADON, idx, val | (fast ? 0x10000 : 0)) ;   // (ya sonó: el hilo principal no lo repite)
			} else if (((evt == 0x30 || evt == 0x20) || (evt == 0x40 && val == 0 && mkEarly[idx])) && mkPadDownT[idx]) {
				// (un roce que sonó antes y nunca fue golpe: al volver la presión a 0 se suelta)
				mkPadDownT[idx] = false ;
				mkEarly[idx] = false ;
				mkPressure[idx] = 0 ;
				MkFastAct a = {idx, 0, 0, 0, 0, false} ;
				acts.push_back(a) ;
				mkPushLocked(EV_PADOFF, idx, 0) ;
			}
		}
	}
	pthread_mutex_unlock(&mkMx) ;
	if (!acts.empty()) mkFastDo(acts) ;
}

static void mkCloseLocked() {
	pthread_mutex_lock(&mkIoMx) ;
	if (mkFd >= 0) close(mkFd) ;
	mkFd = -1 ;
	pthread_mutex_unlock(&mkIoMx) ;
	memset(mkBtnPrev, 0, sizeof(mkBtnPrev)) ;
	memset(mkPadDownT, 0, sizeof(mkPadDownT)) ;
	memset(mkEarly, 0, sizeof(mkEarly)) ;
	mkEncPrev = -1 ;
	mkStripPrev = 0 ;
	mkPushLocked(EV_CONN, 0, 0) ;
}

static void *mkThread(void *) {
	const char *tin = getenv("TRK_MIKRO") ;
#if defined(__linux__)
	{   // en tiempo real, debajo del audio (70 y 60): que otra carga no le quite el turno al leer un golpe
		const char *cfg = Config::GetInstance()->GetValue("AUDIORT") ;
		if (!(cfg && !strcmp(cfg, "NO"))) {
			struct sched_param sp ;
			memset(&sp, 0, sizeof(sp)) ;
			sp.sched_priority = 50 ;
			int r = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) ;
			Trace::Log("MIKRO", r == 0 ? "lector en tiempo real (FIFO 50)" : "lector sin tiempo real (error %d)", r) ;
		}
	}
#endif
	std::string lastWhy ;
	unsigned char buf[64] ;
	for (;;) {
		if (mkFd < 0) {
			int fd = -1 ;
			std::string why ;
			if (tin) {
				fd = open(tin, O_RDWR) ;   // (una fifo: O_RDWR para que no se acabe al cerrarla quien escribe)
				const char *to = getenv("TRK_MIKRO_OUT") ;
				if (fd >= 0 && to && mkOutFd < 0) mkOutFd = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0644) ;
			} else fd = mkOpenDevice(why) ;
			if (fd < 0) {
				if (!why.empty() && why != lastWhy) {
					pthread_mutex_lock(&mkMx) ;
					mkThreadMsg = why ;
					mkPushLocked(EV_CONN, 0, 0) ;
					pthread_mutex_unlock(&mkMx) ;
				}
				lastWhy = why ;
				usleep(2000000) ;
				continue ;
			}
			lastWhy = "" ;
			pthread_mutex_lock(&mkMx) ;
			pthread_mutex_lock(&mkIoMx) ;
			mkFd = fd ;
			mkTest = tin != 0 ;
			pthread_mutex_unlock(&mkIoMx) ;
			mkPushLocked(EV_CONN, 1, 0) ;
			pthread_mutex_unlock(&mkMx) ;
		}
		struct pollfd p ;
		p.fd = mkFd ;
		p.events = POLLIN ;
		p.revents = 0 ;
		int r = poll(&p, 1, mkRepOn ? 2 : 50) ;
		if (r > 0) {
			if (!mkTest && (p.revents & (POLLERR | POLLHUP | POLLNVAL))) {
				pthread_mutex_lock(&mkMx) ;
				Trace::Log("MIKRO", "desconectado") ;
				mkCloseLocked() ;
				pthread_mutex_unlock(&mkMx) ;
				continue ;
			}
			int n = read(mkFd, buf, sizeof(buf)) ;
			if (n <= 0) {
				if (!mkTest && !(n < 0 && (errno == EINTR || errno == EAGAIN))) {
					pthread_mutex_lock(&mkMx) ;
					Trace::Log("MIKRO", "desconectado (%s)", n < 0 ? strerror(errno) : "fin") ;
					mkCloseLocked() ;
					pthread_mutex_unlock(&mkMx) ;
				} else usleep(1000) ;
				continue ;
			}
			mkParse(buf, n) ;
		}
		// Note Repeat: el tiempo lo lleva el hilo; las notas, el hilo principal
		pthread_mutex_lock(&mkMx) ;
		if (mkRepOn) {
			unsigned long now = System::GetInstance()->GetClock() ;
			if (now >= mkRepNext) {
				mkRepNext += mkRepMs ;
				if (mkRepNext <= now) mkRepNext = now + mkRepMs ;
				mkPushLocked(EV_REPEAT, 0, 0) ;
			}
		}
		pthread_mutex_unlock(&mkMx) ;
	}
	return 0 ;
}

static void mkWriteIo(const unsigned char *b, int n) {
	pthread_mutex_lock(&mkIoMx) ;
	int fd = mkTest ? mkOutFd : mkFd ;
	if (fd >= 0) {
		int w = write(fd, b, n) ;
		(void)w ;
	}
	pthread_mutex_unlock(&mkIoMx) ;
}

// solo lo último: si las luces cambian tres veces mientras se escribe, va la tercera
static void *mkWriter(void *) {
	unsigned char led[81], scr[2][265] ;
	for (;;) {
		pthread_mutex_lock(&mkOutMx) ;
		while (!mkOutLedPend && !mkOutScrPend) pthread_cond_wait(&mkOutCv, &mkOutMx) ;
		bool l = mkOutLedPend, sc = mkOutScrPend ;
		if (l) memcpy(led, mkOutLed, sizeof(led)) ;
		if (sc) memcpy(scr, mkOutScr, sizeof(scr)) ;
		mkOutLedPend = mkOutScrPend = false ;
		pthread_mutex_unlock(&mkOutMx) ;
		if (l) mkWriteIo(led, sizeof(led)) ;   // (las luces primero: son las que se notan)
		if (sc) { mkWriteIo(scr[0], sizeof(scr[0])) ; mkWriteIo(scr[1], sizeof(scr[1])) ; }
	}
	return 0 ;
}

static void mkSendLed(const unsigned char *rep) {
	pthread_mutex_lock(&mkOutMx) ;
	memcpy(mkOutLed, rep, sizeof(mkOutLed)) ;
	mkOutLedPend = true ;
	pthread_cond_signal(&mkOutCv) ;
	pthread_mutex_unlock(&mkOutMx) ;
}
static void mkSendScreen(const unsigned char *hiRep, const unsigned char *loRep) {
	pthread_mutex_lock(&mkOutMx) ;
	memcpy(mkOutScr[0], hiRep, 265) ;
	memcpy(mkOutScr[1], loRep, 265) ;
	mkOutScrPend = true ;
	pthread_cond_signal(&mkOutCv) ;
	pthread_mutex_unlock(&mkOutMx) ;
}

/************************************************************
 lo de Chancho (hilo principal)
 ************************************************************/
static SurfaceHost *H = 0 ;
static ViewData *VD = 0 ;
static const unsigned char (*TC)[3] = 0 ;

static bool mkConn = false ;
static int mkMode = M_CLIPS ;
static bool mkDown[B_COUNT] ;
static bool mkModUsed[B_COUNT] ;     // Mute / Solo / Select / Stop / Erase / Duplicate: se usaron con un pad
struct MkHold { int btn, prev ; unsigned long t ; bool used ; } ;
static MkHold mkHold = {-1, 0, 0, false} ;
// Kit: el editor del pad (clic de la perilla), una cosa por pantalla y en grande
static bool mkEd = false ;           // editando el pad elegido
static int mkEdParam = 0 ;           // 0 volumen .. 6 final
static bool mkEdVal = false ;        // false: la perilla elige el parámetro; true: cambia su valor
// PATTERN
static bool mkEditConfirm = false ;   // Shift + ERASE: borrar el compás espera el clic de la perilla
static bool mkEditGrab = false ;      // la nota (o lo marcado) enganchada: la perilla la mueve
static bool mkEncTurned = false ;     // se giró con el clic sostenido (marcar), no es un clic
static bool mkHeaders = false ;      // Session: ★ lleva el cursor de Chancho a las cabeceras (perilla, clic, círculo)
static bool mkPeek = false ;         // Pasos: PAD MODE sostenido muestra el kit para elegir el pad
static bool mkPeekUsed = false ;
static unsigned long mkPeekT = 0 ;
static int mkChokeGrp = 1 ;          // Shift + MUTE: el grupo de choke (se queda el último)
static std::string mkBigA, mkBigB ;  // la pantalla grande un instante (el pad, lo que cambió)
static unsigned long mkBigUntil = 0 ;
static int mkCol = 0, mkRow = 0 ;    // Clips: la esquina del cuadro de 4 x 4 (pista, fila)
static int mkSceneRow = 0 ;          // Escenas: la primera de las 16
static int mkPad[SONG_CHANNEL_COUNT] ;      // kit: el pad elegido de cada pista
static int mkPage[SONG_CHANNEL_COUNT] ;     // pasos: el compás que se ve
static int mkKbBase[SONG_CHANNEL_COUNT] = {-1, -1, -1, -1, -1, -1, -1, -1} ;   // teclado: el grado del pad 1
static int mkNote[SONG_CHANNEL_COUNT] = {-1, -1, -1, -1, -1, -1, -1, -1} ;     // pasos (melódico): la nota
static int mkFocusCell = -1 ;        // la última celda con la que se hizo algo
static int mkDupSrc = -1 ;           // Duplicate: el clip de origen
static bool mkFixedVel = false ;
static bool mkNameColors = false ;   // Kit: colores por el nombre del pad (PAD MODE otra vez)
static int mkRepPrev = -1 ;          // Note Repeat llevó a Kit / Teclado desde este modo
static bool mkRepHeld = false, mkRepPin = false ;
static int mkRepRate = 3 ;           // 1/4, 1/8, 1/8T, 1/16, 1/16T, 1/32
static const char *mkRateName[6] = {"1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32"} ;
static const int mkRateDiv[6] = {1, 2, 3, 4, 6, 8} ;
static int mkStripVal = 0 ;
static std::string mkMsg ;
static unsigned long mkMsgT = 0 ;
static bool mkFollow = true ;
static int mkScreenView = VT_SONG, mkWantView = -1 ;
static std::vector<ClipNote> mkCopy ;
static bool mkCopied = false ;
// lo que suena por cada pad (para soltarlo) y con qué se apretó (para soltar igual)
struct MkSound { int ch, note ; bool preview, thread ; } ;   // thread: lo tocó el hilo (él lo suelta)
static MkSound mkSnd[16] ;
static int mkPressL[16] ;            // el modo (L_*) con que se apretó cada pad
static bool mkPadHeld[16] ;
// pasos sostenidos (Pasos): se quitan al soltar si no se les movió nada
struct MkStep { int step, pitch ; bool wasOn ; } ;
static std::vector<MkStep> mkHeldSt ;
// Pasos: los pasos que tocaste se quedan elegidos (aunque los sueltes) para
// cambiarles la velocity o el nudge con la perilla; el clic cambia entre los
// dos, el círculo los suelta
static std::vector<MkStep> mkStepSel ;
static bool mkStepSelOn = false ;
static bool mkSelFresh = false ;   // SELECT recién apretado: el primer paso que toques reemplaza la elección
enum { SP_NOTE, SP_VEL, SP_NUDGE } ;
static int mkStepParam = SP_VEL ;   // qué cambia la perilla: la nota (melódico), la velocity o el nudge
static void mkStepSelect() {
	if (mkHeldSt.size() == 1) { mkStepSel = mkHeldSt ; mkStepParam = SP_VEL ; }
	else mkStepSel.push_back(mkHeldSt.back()) ;
	mkStepSelOn = true ;
}
static bool mkStepMod = false ;
static int mkBarHeld = -1, mkBarKey = -1 ;
// luces y pantalla: lo último que se mandó
static unsigned char mkLed[80], mkLedSent[80] ;
static bool mkLedValid = false ;
static unsigned char mkScr[512], mkScrSent[512] ;
static bool mkScrValid = false ;

// "CORTO|largo": la pantallita del Mikro (8 letras) dice lo corto y la de
// Chancho lo largo. Los dos se arman con los mismos datos desde el primero:
// lo corto usa los primeros (%.0s se salta un texto). Sin '|', los dos
// iguales; con lo largo vacío ("CORTO|"), Chancho no dice nada
static void say(const char *fmt, ...) {
	char s[160], b[160] ;
	const char *bar = strchr(fmt, '|') ;
	va_list ap ;
	va_start(ap, fmt) ;
	if (bar) {
		std::string sf(fmt, bar - fmt) ;
		va_list aq ;
		va_copy(aq, ap) ;
		vsnprintf(s, sizeof(s), sf.c_str(), aq) ;
		va_end(aq) ;
		vsnprintf(b, sizeof(b), bar + 1, ap) ;
	} else {
		vsnprintf(b, sizeof(b), fmt, ap) ;
		snprintf(s, sizeof(s), "%s", b) ;
	}
	va_end(ap) ;
	mkMsg = s ;
	mkMsgT = System::GetInstance()->GetClock() ;
	if (H && b[0]) H->SurfSay(b) ;
}

static Project *P() { return VD ? VD->project_ : 0 ; }
static int mkTrack() {
	int c = VD->songX_ ;
	return (c >= 0 && c < SONG_CHANNEL_COUNT) ? c : 0 ;
}
static int mkCurRow() { return VD->songY_ + VD->songOffset_ ; }
// el cuadro de 4 x 4 no pasa de la última pista que existe
static int mkColMax() {
	Project *p = P() ;
	int n = 0 ;
	for (int t = 0; t < SONG_CHANNEL_COUNT; t++) if (p && p->TrackExists(t)) n = t + 1 ;
	return n > 4 ? n - 4 : 0 ;
}
static void mkMoveRows(int d) {   // el cuadro hacia arriba / abajo (la pantalla de Chancho lo sigue)
	H->SurfShowCursor(false) ;   // (el cursor de Chancho es de la cruceta)
	mkRow += d ;
	if (mkRow < 0) mkRow = 0 ;
	if (mkRow > SONG_ROW_COUNT - 4) mkRow = SONG_ROW_COUNT - 4 ;
	if (mkRow < VD->songOffset_ || mkRow + 3 >= VD->songOffset_ + 8) {
		int off = mkRow < VD->songOffset_ ? mkRow : mkRow + 4 - 8 ;
		if (off < 0) off = 0 ;
		H->SurfScroll(off < H->SurfMaxOffset() ? off : H->SurfMaxOffset()) ;
	}
}

static SampleInstrument *mkKit(int c) {
	Project *p = P() ;
	if (!p || c < 0 || !p->TrackExists(c)) return 0 ;
	int owner = p->GetTrackInstrument(c) ;
	if (owner < 0 || owner >= MAX_SAMPLEINSTRUMENT_COUNT) return 0 ;
	I_Instrument *in = p->GetInstrumentBank()->GetInstrument(owner) ;
	if (!in || in->GetType() != IT_SAMPLE) return 0 ;
	SampleInstrument *si = (SampleInstrument *)in ;
	return si->IsKit() ? si : 0 ;
}

static I_Instrument *mkMel(int c) {
	Project *p = P() ;
	if (!p || c < 0 || !p->TrackExists(c) || H->SurfIsAudio(c) || mkKit(c)) return 0 ;
	int owner = p->GetTrackInstrument(c) ;
	// (proyectos viejos, sin instrumento de pista: el 0, como hace el Player)
	return p->GetInstrumentBank()->GetInstrument(owner >= 0 ? owner : 0) ;
}
// una pista que solo manda MIDI afuera
static bool mkMidiOut(int c) {
	I_Instrument *mi = mkMel(c) ;
	return mi && mi->GetType() == IT_MIDI ;
}
// PAD MODE en una pista MIDI afuera: 16 notas seguidas (de entrada C1 = 36,
// el mapa de batería de casi todas las cajas de ritmos); ◀ ▶: de 16 en 16
static int mkMidiBase[SONG_CHANNEL_COUNT] = {36, 36, 36, 36, 36, 36, 36, 36} ;

// la escala del proyecto: grados
static int mkDeg(int pitch) {
	Project *p = P() ;
	int d = 0 ;
	for (int q = 0; q < pitch; q++) if (InScale(p->GetScale(), p->GetScaleRoot(), q)) d++ ;
	return d ;
}
static int mkFromDeg(int d) {
	Project *p = P() ;
	if (d < 0) return -1 ;
	for (int q = 0; q <= 127; q++)
		if (InScale(p->GetScale(), p->GetScaleRoot(), q)) { if (d == 0) return q ; d-- ; }
	return -1 ;
}
static int mkDegOct() {
	Project *p = P() ;
	int n = 0 ;
	for (int q = 0; q < 12; q++) if (InScale(p->GetScale(), p->GetScaleRoot(), q)) n++ ;
	return n > 0 ? n : 12 ;
}
static std::string mkNoteName(int pitch) {   // "C3" (C3 = 60)
	static const char *n[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"} ;
	if (pitch < 0) return "-" ;
	char b[12] ;
	snprintf(b, sizeof(b), "%s%d", n[pitch % 12], pitch / 12 - 2) ;
	return b ;
}
static int mkKbBaseOf(int c) {
	if (mkKbBase[c] < 0) mkKbBase[c] = mkDeg(48 + ((P()->GetScaleRoot() % 12) + 12) % 12) ;   // la raíz cerca del C2
	return mkKbBase[c] ;
}
// Teclado por cuartas, como el Push: cada fila sube 3 grados (una cuarta; la
// última nota de una fila se repite al empezar la siguiente). Con la escala
// en Off, por terceras mayores (4 semitonos): con 4 columnas, por cuartas
// faltaría una nota en cada fila
static int mkRowStep() { return P() && P()->GetScale() <= 0 ? 4 : 3 ; }
static int mkKeySpan() { return 3 * mkRowStep() + 3 ; }   // del pad 1 al 16, en grados
static int mkKeyPitch(int c, int n) {   // n: 1..16, el 1 abajo a la izquierda
	return mkFromDeg(mkKbBaseOf(c) + ((n - 1) / 4) * mkRowStep() + (n - 1) % 4) ;
}
static int mkMelNote(int c) {   // pasos (melódico): la última nota del teclado (de entrada: la raíz)
	if (mkNote[c] < 0) mkNote[c] = mkFromDeg(mkKbBaseOf(c)) ;
	return mkNote[c] ;
}

// la celda con la que se trabaja: la última que se tocó en esa pista; si no,
// la que suena; si no, la fila del cursor
static int mkCell(int c) {
	Project *p = P() ;
	if (!p || !p->TrackExists(c)) return -1 ;
	if (mkFocusCell >= 0 && mkFocusCell % SONG_CHANNEL_COUNT == c) return mkFocusCell ;
	Player *player = Player::GetInstance() ;
	if (player->IsRunning() && player->IsChannelPlaying(c) && VD->currentPlayChain_[c] != 0xFF) {
		int row = VD->songPlayPos_[c] ;
		if (row >= 0 && row < SONG_ROW_COUNT && VD->song_->data_[c + SONG_CHANNEL_COUNT * row] == VD->currentPlayChain_[c])
			return c + SONG_CHANNEL_COUNT * row ;
	}
	return c + SONG_CHANNEL_COUNT * mkCurRow() ;
}
static Clip *mkClip(int c, unsigned char *idOut = 0) {
	int cell = mkCell(c) ;
	unsigned char id = cell >= 0 ? VD->song_->data_[cell] : 0xFF ;
	if (idOut) *idOut = id ;
	return (id != 0xFF && !H->SurfIsAudio(c)) ? &VD->song_->clips_->Get(id) : 0 ;
}
static Clip *mkMake(int c, int pagesAtLeast) {
	int cell = mkCell(c) ;
	if (cell < 0 || H->SurfIsAudio(c)) return 0 ;
	unsigned char id = VD->song_->data_[cell] ;
	if (id == 0xFF) {
		int nid = H->SurfNewClip(c, cell / SONG_CHANNEL_COUNT) ;
		if (nid < 0) return 0 ;
		id = (unsigned char)nid ;
		mkFocusCell = cell ;
	}
	Clip &clip = VD->song_->clips_->Get(id) ;
	if (pagesAtLeast > clip.pages) {
		MixerService::GetInstance()->Lock() ;
		clip.pages = pagesAtLeast > CLIP_MAX_PAGES ? CLIP_MAX_PAGES : pagesAtLeast ;
		MixerService::GetInstance()->Unlock() ;
	}
	return &clip ;
}
static int mkPlayStep(int c, unsigned char id) {
	Player *player = Player::GetInstance() ;
	if (!player->IsRunning() || !player->IsChannelPlaying(c) || VD->currentPlayChain_[c] != id) return -1 ;
	return VD->chainPlayPos_[c] * 16 + VD->phrasePlayPos_[c] ;
}
static int mkFindNote(Clip *clip, int step, int pitch) {
	if (!clip) return -1 ;
	for (size_t i = 0; i < clip->notes.size(); i++)
		if (clip->notes[i].start == step && clip->notes[i].pitch == pitch) return int(i) ;
	return -1 ;
}
static int mkCoverNote(Clip *clip, int step, int pitch) {
	if (!clip) return -1 ;
	for (size_t i = 0; i < clip->notes.size(); i++) {
		const ClipNote &n = clip->notes[i] ;
		if (n.pitch == pitch && step >= n.start && step < n.start + n.len) return int(i) ;
	}
	return -1 ;
}
static int mkStepPitch(int c) {   // la altura de los pasos: el pad del kit o la nota
	if (SampleInstrument *kit = mkKit(c)) return kit->KitBase() + mkPad[c] ;
	return mkMelNote(c) ;
}

/************************************************************
 la pantalla de Chancho sigue al Mikro (FOLLOW lo prende y apaga)
 ************************************************************/
static void mkShowView(ViewType vt) {
	if (vt == mkScreenView && vt != VT_CLIP) return ;
	mkWantView = vt ;
	H->SurfShowView(vt) ;
}
static void mkScreenFocus(int c) {   // el clip en pantalla: el pad / la nota y el compás
	if (mkScreenView != VT_CLIP || VD->songX_ != c) return ;
	VD->kitPitchCh_ = c ;
	VD->kitPitch_ = mkStepPitch(c) ;
	VD->kitStep_ = mkPage[c] * 16 ;
}
static void mkShowScreen() {
	if (!mkConn || !P()) return ;
	if (!mkFollow && mkMode != M_EDIT) return ;   // (PATTERN siempre: se edita viendo el clip)
	ViewType vt = VT_SONG ;
	if (mkMode == M_MIXER) vt = VT_MIXER ;
	else if (mkMode == M_KIT || mkMode == M_KEYS || mkMode == M_STEP || mkMode == M_EDIT) {
		int c = mkTrack() ;
		int cell = mkCell(c) ;
		unsigned char id = cell >= 0 ? VD->song_->data_[cell] : 0xFF ;
		if (id == 0xFF && mkMode == M_EDIT) say("SIN CLIP|No hay clip: elígelo con SELECT + pad") ;
		// (PATTERN: cualquier clip de notas, aunque la pista no tenga instrumento propio: MIDI afuera, proyectos viejos)
		bool notes = mkKit(c) || mkMel(c) || (mkMode == M_EDIT && !H->SurfIsAudio(c)) ;
		if (id != 0xFF && notes) {
			H->SurfSetCursor(c, cell / SONG_CHANNEL_COUNT) ;
			VD->currentChain_ = id ;
			VD->chainRow_ = 0 ;
			int keep = mkScreenView ;
			mkScreenView = VT_CLIP ;
			mkScreenFocus(c) ;
			mkScreenView = keep ;
			vt = VT_CLIP ;
		}
	}
	mkShowView(vt) ;
}

static const char *mkModeName(int m) {
	switch (m) {
	case M_CLIPS: return "Session" ;
	case M_SCENES: return "Escenas" ;
	case M_TRACKS: return "Pistas" ;
	case M_KIT: return "Kit" ;
	case M_KEYS: return "Teclado" ;
	case M_STEP: return "Pasos" ;
	case M_EDIT: return "Pattern" ;
	default: return "Mixer" ;
	}
}

static void mkSetMode(int m) {
	if (m == mkMode) return ;
	bool fromSession = mkMode == M_CLIPS || mkMode == M_SCENES || mkMode == M_MIXER ;
	mkMode = m ;
	mkHeldSt.clear() ;
	mkDupSrc = -1 ;
	mkEd = false ;   // (el editor es del modo: el pad en Kit, el instrumento en Teclado)
	if (m != M_EDIT) mkEditGrab = false ;
	if (mkHeaders && m != M_CLIPS && m != M_SCENES) { H->SurfHeaders(3) ; mkHeaders = false ; }
	mkPeek = false ;
	mkStepSelOn = false ;
	// el cuadro (Session y Mixer comparten el mismo): donde está el cursor,
	// solo al llegar de otro modo (entre Clips, Escenas y Mixer se queda
	// donde estaba: las escenas son de donde estás)
	if ((m == M_CLIPS || m == M_SCENES || m == M_MIXER) && !fromSession) {
		int c = mkTrack() ;
		if (c < mkCol || c >= mkCol + 4) mkCol = c > mkColMax() ? mkColMax() : c ;
		int r = mkCurRow() ;
		if (r < mkRow || r >= mkRow + 4) mkRow = r ;
	}
	mkShowScreen() ;
	{   // (en la pantalla de Chancho; la del Mikro ya lo dice arriba)
		char t[48] ;
		snprintf(t, sizeof(t), "Mikro: %s", mkModeName(m)) ;
		if (H) H->SurfSay(t) ;
	}
}

// lo que muestran los pads ahora (los botones sostenidos mandan)
static int mkLayout() {
	if (mkDown[B_SHIFT] && mkMode == M_TRACKS) return L_TRACKS ;   // (Shift + pad vacío: pista nueva)
	if (mkPeek && mkMode == M_STEP) return L_KIT ;   // (asomarse al kit desde Pasos)
	if (mkDown[B_SHIFT] && mkMode == M_KIT) return L_KIT ;   // (en Kit, Shift no es editar: eso es de los clips)
	if (mkMode == M_EDIT) return mkDown[B_EVENTS] ? L_BARS : L_EDIT ;   // PATTERN: los pads son las herramientas impresas (EVENTS: los compases)
	// (Shift ya no cambia los pads: la edición está en PATTERN)
	if (mkDown[B_EVENTS]) return L_BARS ;
	bool ms = mkDown[B_MUTE] || mkDown[B_SOLO] || mkDown[B_SELECT] ;
	if (mkMode == M_KIT && (ms || mkDown[B_ERASE])) return L_KIT ;
	if (mkMode == M_STEP && mkDown[B_ERASE]) return L_STEP ;
	// en la Session los pads siguen siendo los clips aunque sostengas MUTE, SOLO,
	// SELECT, STOP... (las pistas, con las cabeceras)
	if (mkMode == M_CLIPS) return L_CLIPS ;
	if (mkMode == M_SCENES) return L_SCENES ;
	if (mkMode == M_MIXER) return L_MIXER ;
	if (mkMode == M_STEP) return L_STEP ;   // (en Pasos los pads siguen siendo los pasos: MUTE + paso lo desactiva)
	if (mkMode == M_KEYS) return L_KEYS ;   // (en Teclado tampoco: sin las cajitas de las pistas)
	if (ms || mkDown[B_STOP]) return L_TRACKS ;
	switch (mkMode) {
	case M_CLIPS: return L_CLIPS ;
	case M_SCENES: return L_SCENES ;
	case M_TRACKS: return L_TRACKS ;
	case M_KIT: return L_KIT ;
	case M_KEYS: return L_KEYS ;
	case M_STEP: return L_STEP ;
	default: return L_MIXER ;
	}
}

/************************************************************
 tocar
 ************************************************************/
static int mkVelOf(int val12) {
	if (mkFixedVel) return 100 ;
	int v = val12 >> 5 ;
	return v < 1 ? 1 : v > 127 ? 127 : v ;
}

static bool mkKitHist = false ;     // Kit: el gesto de perilla ya guardó su deshacer
static bool mkPlayed = false ;      // el golpe que se atiende ya lo tocó el hilo
static unsigned long mkEvT = 0 ;     // cuándo llegó (para capturar con su tiempo)
static void mkSoundOff(int idx) {
	MkSound &s = mkSnd[idx] ;
	if (s.ch < 0) return ;
	if (!s.preview && !s.thread) {
		MixerService::GetInstance()->Lock() ;
		Player::GetInstance()->LiveNoteOff(s.ch, s.note) ;
		MixerService::GetInstance()->Unlock() ;
	}
	int rc ;
	MidiCapture::Note(MidiCapture::RecState(&rc) ? rc : s.ch, s.note, 0, s.thread ? mkEvT : 0) ;
	s.ch = -1 ;
}

// que suene mientras se sostiene el pad (kit parado: el golpe entero); para
// capturar (NOTES / R2) y grabar va a donde va el teclado MIDI
static void mkSoundOn(int idx, int c, I_Instrument *in, int note, int vel, bool capture = true) {
	Player *player = Player::GetInstance() ;
	mkSoundOff(idx) ;
	if (!in) return ;
	MkSound &s = mkSnd[idx] ;
	s.ch = c ;
	s.note = note ;
	s.preview = false ;   // (también parada: con velocity; antes el kit parado sonaba siempre a tope)
	s.thread = mkPlayed ;
	if (mkPlayed) {}
	else if (s.preview) player->PreviewNote(c, in, note) ;
	else {
		MixerService::GetInstance()->Lock() ;
		player->LiveNoteOn(c, in, note, vel) ;
		MixerService::GetInstance()->Unlock() ;
	}
	if (capture) {
		int rc ;
		MidiCapture::Note(MidiCapture::RecState(&rc) ? rc : c, note, vel, mkPlayed ? mkEvT : 0) ;
	}
}

// Note Repeat: los pads que se sostienen en Kit / Teclado vuelven a sonar
static bool mkRepActive() { return mkRepHeld || mkRepPin ; }
static void mkRepUpdate() {
	bool any = false ;
	for (int i = 0; i < 16; i++) if (mkSnd[i].ch >= 0 && (mkPressL[i] == L_KIT || mkPressL[i] == L_KEYS)) any = true ;
	Project *p = P() ;
	int tempo = p ? p->GetTempo() : 120 ;
	if (tempo < 20) tempo = 20 ;
	unsigned long ms = 60000UL / tempo / mkRateDiv[mkRepRate] ;
	pthread_mutex_lock(&mkMx) ;
	bool on = mkRepActive() && any ;
	if (on && !mkRepOn) mkRepNext = System::GetInstance()->GetClock() + ms ;
	mkRepOn = on ;
	mkRepMs = ms ;
	pthread_mutex_unlock(&mkMx) ;
}
static void mkRepFire() {
	if (!mkRepActive()) return ;
	for (int i = 0; i < 16; i++) {
		MkSound s = mkSnd[i] ;
		if (s.ch < 0 || !(mkPressL[i] == L_KIT || mkPressL[i] == L_KEYS)) continue ;
		Project *p = P() ;
		I_Instrument *in = mkKit(s.ch) ? (I_Instrument *)mkKit(s.ch) : mkMel(s.ch) ;
		(void)p ;
		pthread_mutex_lock(&mkMx) ;
		int pr = mkPressure[i] ;
		pthread_mutex_unlock(&mkMx) ;
		mkSoundOn(i, s.ch, in, s.note, mkVelOf(pr > 0 ? pr : 2048)) ;
	}
}

/************************************************************
 pasos y compases (Pasos y Events)
 ************************************************************/
// la pre-escucha de un paso (Pasos melódico, con la canción parada): suena un
// momento y se suelta sola (Tick)
static int mkAudCh = -1 ;
static std::vector<int> mkAudNotes ;
static unsigned long mkAudOff = 0 ;
static void mkAudStop() {
	if (mkAudCh < 0) return ;
	MixerService::GetInstance()->Lock() ;
	for (size_t k = 0; k < mkAudNotes.size(); k++) Player::GetInstance()->LiveNoteOff(mkAudCh, mkAudNotes[k]) ;
	MixerService::GetInstance()->Unlock() ;
	mkAudCh = -1 ;
	mkAudNotes.clear() ;
}
static void mkAudition(int c, const std::vector<int> &notes) {
	Player *player = Player::GetInstance() ;
	if (!View::AuditionOn() || player->IsRunning()) return ;
	I_Instrument *in = mkMel(c) ;
	if (!in || notes.empty()) return ;
	mkAudStop() ;
	MixerService::GetInstance()->Lock() ;
	for (size_t k = 0; k < notes.size(); k++) player->LiveNoteOn(c, in, notes[k], 100) ;
	MixerService::GetInstance()->Unlock() ;
	mkAudCh = c ;
	mkAudNotes = notes ;
	mkAudOff = System::GetInstance()->GetClock() + 300 ;
}

// Pasos melódico: se ven todos los pasos con nota (de la altura que sea); el
// que tocas queda elegido con todas sus notas (un acorde) y la perilla les
// cambia la nota por la escala (clic: VEL, NUDGE, otra vez NOTA)
static void mkStepNotesAt(Clip *clip, int st, std::vector<int> &out) {   // las que empiezan ahí; si no, las que lo cubren
	out.clear() ;
	if (!clip) return ;
	for (size_t i = 0; i < clip->notes.size(); i++) if (clip->notes[i].start == st) out.push_back(int(i)) ;
	if (!out.empty()) return ;
	for (size_t i = 0; i < clip->notes.size(); i++) {
		const ClipNote &n = clip->notes[i] ;
		if (st > n.start && st < n.start + n.len) out.push_back(int(i)) ;
	}
}
static void mkStepPressMel(int c, int st) {
	Clip *clip = mkClip(c) ;
	if (mkDown[B_SOLO] || mkDown[B_STOP]) return ;   // (en Pasos no hacen nada con un paso)
	std::vector<int> at ;
	mkStepNotesAt(clip, st, at) ;
	if (mkDown[B_SELECT]) {   // SELECT + paso: queda elegido (sin agregar ni borrar); la perilla le cambia la nota
		mkModUsed[B_SELECT] = true ;
		if (at.empty()) { say("VACIO|Paso %d vacío", st % 16 + 1) ; return ; }
		std::vector<MkStep> add ;
		for (size_t k = 0; k < at.size(); k++) {
			MkStep h = {clip->notes[at[k]].start, clip->notes[at[k]].pitch, true} ;
			add.push_back(h) ;
		}
		if (mkSelFresh || !mkStepSelOn) { mkStepSel = add ; mkStepParam = SP_NOTE ; }
		else mkStepSel.insert(mkStepSel.end(), add.begin(), add.end()) ;
		mkSelFresh = false ;
		mkStepSelOn = true ;
		return ;
	}
	if (mkDown[B_MUTE] || mkDown[B_ERASE]) {   // MUTE: desactivar / activar; ERASE: quitar (todas las notas del paso)
		bool er = mkDown[B_ERASE] ;
		mkModUsed[er ? B_ERASE : B_MUTE] = true ;
		if (at.empty()) return ;
		H->SurfHistory() ;
		MixerService::GetInstance()->Lock() ;
		bool off = !clip->notes[at[0]].off ;
		for (size_t k = at.size(); k-- > 0;) {
			if (er) clip->notes.erase(clip->notes.begin() + at[k]) ;
			else clip->notes[at[k]].off = off ;
		}
		MixerService::GetInstance()->Unlock() ;
		H->SurfHistoryDone() ;
		if (er) say("BORR P%d|Borrado: paso %d (compás %d)", st % 16 + 1, st / 16 + 1) ;
		else say(off ? "P%d OFF|Paso %d desactivado" : "P%d ON|Paso %d activado", st % 16 + 1) ;
		return ;
	}
	if (clip) {   // otro paso sostenido antes: sus notas llegan hasta aquí
		bool did = false ;
		int len = 1 ;
		for (size_t k = 0; k < mkHeldSt.size(); k++) {
			const MkStep &h = mkHeldSt[k] ;
			if (st <= h.step) continue ;
			int hi = mkFindNote(clip, h.step, h.pitch) ;
			if (hi < 0) continue ;
			len = st - h.step + 1 ;
			for (size_t i = 0; i < clip->notes.size(); i++)
				if (clip->notes[i].pitch == h.pitch && clip->notes[i].start > h.step && clip->notes[i].start - h.step < len)
					len = clip->notes[i].start - h.step ;
			if (h.step + len > clip->Steps()) len = clip->Steps() - h.step ;
			if (!did) { H->SurfHistory() ; MixerService::GetInstance()->Lock() ; did = true ; }
			clip->notes[hi].len = len < 1 ? 1 : len ;
		}
		if (did) {
			MixerService::GetInstance()->Unlock() ;
			H->SurfHistoryDone() ;
			mkStepMod = true ;
			say("LARGO %d|Largo: %d paso%s", len, len == 1 ? "" : "s") ;
			return ;
		}
	}
	bool fresh = mkHeldSt.empty() ;
	std::vector<MkStep> add ;
	if (!at.empty()) {   // ya tiene notas: se eligen (y se quitan al soltar si no se les movió nada)
		for (size_t k = 0; k < at.size(); k++) {
			const ClipNote &n = clip->notes[at[k]] ;
			MkStep h = {n.start, n.pitch, n.start == st} ;
			add.push_back(h) ;
		}
	} else {   // vacío: una nota nueva, la última del Teclado (o la última que le cambiaste)
		int pitch = mkMelNote(c) ;
		H->SurfHistory() ;
		clip = mkMake(c, st / 16 + 1) ;
		if (!clip) { H->SurfHistoryDone() ; return ; }
		ClipNote n ;
		n.start = st ;
		n.pitch = pitch ;
		n.vel = 100 ;
		MixerService::GetInstance()->Lock() ;
		size_t pos = 0 ;
		while (pos < clip->notes.size() && clip->notes[pos].start <= st) pos++ ;
		clip->notes.insert(clip->notes.begin() + pos, n) ;
		MixerService::GetInstance()->Unlock() ;
		H->SurfHistoryDone() ;
		say("%s P%d|%s en el paso %d (compás %d)", mkNoteName(pitch).c_str(), st % 16 + 1, st / 16 + 1) ;
		MkStep h = {st, pitch, false} ;
		add.push_back(h) ;
		mkAudition(c, std::vector<int>(1, pitch)) ;
	}
	for (size_t k = 0; k < add.size(); k++) mkHeldSt.push_back(add[k]) ;
	if (fresh) { mkStepMod = false ; mkStepSel = add ; mkStepParam = SP_NOTE ; }
	else mkStepSel.insert(mkStepSel.end(), add.begin(), add.end()) ;
	mkStepSelOn = true ;
	mkShowScreen() ;
}
static void mkStepReleaseMel(int c, int st) {
	Clip *clip = mkClip(c) ;
	std::vector<MkStep> gone ;
	for (size_t i = mkHeldSt.size(); i-- > 0;) {
		const MkStep &h = mkHeldSt[i] ;
		bool mine = h.step == st ;
		if (!mine && clip) {
			int hi = mkFindNote(clip, h.step, h.pitch) ;
			mine = hi >= 0 && st > h.step && st < h.step + clip->notes[hi].len ;
		}
		if (!mine) continue ;
		if (h.wasOn && !mkStepMod && h.step == st) gone.push_back(h) ;
		mkHeldSt.erase(mkHeldSt.begin() + i) ;
	}
	if (!gone.empty() && clip) {
		H->SurfHistory() ;
		MixerService::GetInstance()->Lock() ;
		for (size_t k = 0; k < gone.size(); k++) {
			int ni = mkFindNote(clip, gone[k].step, gone[k].pitch) ;
			if (ni >= 0) clip->notes.erase(clip->notes.begin() + ni) ;
		}
		MixerService::GetInstance()->Unlock() ;
		H->SurfHistoryDone() ;
		say("BORR P%d|Borrado: paso %d (compás %d)", st % 16 + 1, st / 16 + 1) ;
	}
	if (mkHeldSt.empty()) mkStepMod = false ;
}

static void mkStepPress(int c, int st) {
	if (mkMel(c)) { mkStepPressMel(c, st) ; return ; }
	int pitch = mkStepPitch(c) ;
	bool mel = mkMel(c) != 0 ;
	I_Instrument *in = mel ? mkMel(c) : (I_Instrument *)mkKit(c) ;
	if (!in) { say("SIN INST|Esta pista no tiene instrumento MIDI") ; return ; }
	Clip *clip = mkClip(c) ;
	if (mkDown[B_SELECT]) {   // SELECT + paso: queda elegido (sin agregar ni borrar)
		mkModUsed[B_SELECT] = true ;
		int ni = mkFindNote(clip, st, pitch) ;
		if (ni < 0) { say("VACIO|Paso %d vacío", st % 16 + 1) ; return ; }
		MkStep h = {st, pitch, true} ;
		if (mkSelFresh || !mkStepSelOn) { mkStepSel.assign(1, h) ; mkStepParam = SP_VEL ; }
		else mkStepSel.push_back(h) ;
		mkSelFresh = false ;
		mkStepSelOn = true ;
		return ;
	}
	if (mkDown[B_SOLO] || mkDown[B_STOP]) return ;   // (en Pasos no hacen nada con un paso)
	if (mkDown[B_MUTE]) {   // MUTE + paso: desactivarlo (se queda pero no suena); otra vez, activarlo
		mkModUsed[B_MUTE] = true ;
		int ni = mkFindNote(clip, st, pitch) ;
		if (ni < 0) ni = mel ? mkCoverNote(clip, st, pitch) : -1 ;
		if (ni < 0) return ;
		H->SurfHistory() ;
		MixerService::GetInstance()->Lock() ;
		clip->notes[ni].off = !clip->notes[ni].off ;
		bool off = clip->notes[ni].off ;
		MixerService::GetInstance()->Unlock() ;
		H->SurfHistoryDone() ;
		say(off ? "P%d OFF|Paso %d desactivado" : "P%d ON|Paso %d activado", st % 16 + 1) ;
		return ;
	}
	if (mkDown[B_ERASE]) {   // Erase + paso: se quita
		int ni = mkFindNote(clip, st, pitch) ;
		if (ni < 0) ni = mel ? mkCoverNote(clip, st, pitch) : -1 ;
		if (ni < 0) return ;
		H->SurfHistory() ;
		MixerService::GetInstance()->Lock() ;
		clip->notes.erase(clip->notes.begin() + ni) ;
		MixerService::GetInstance()->Unlock() ;
		H->SurfHistoryDone() ;
		mkModUsed[B_ERASE] = true ;
		say("BORR P%d|Borrado: paso %d (compás %d)", st % 16 + 1, st / 16 + 1) ;
		return ;
	}
	int ni = mkFindNote(clip, st, pitch) ;
	int ci = (ni < 0 && mel) ? mkCoverNote(clip, st, pitch) : ni ;
	if (mel && clip) {   // otra nota sostenida antes: su largo llega hasta aquí
		for (size_t k = 0; k < mkHeldSt.size(); k++) {
			const MkStep &h = mkHeldSt[k] ;
			if (h.pitch != pitch || st <= h.step) continue ;
			int hi = mkFindNote(clip, h.step, pitch) ;
			if (hi < 0) continue ;
			int len = st - h.step + 1 ;
			for (size_t i = 0; i < clip->notes.size(); i++)
				if (clip->notes[i].pitch == pitch && clip->notes[i].start > h.step && clip->notes[i].start - h.step < len)
					len = clip->notes[i].start - h.step ;
			if (h.step + len > clip->Steps()) len = clip->Steps() - h.step ;
			H->SurfHistory() ;
			MixerService::GetInstance()->Lock() ;
			clip->notes[hi].len = len < 1 ? 1 : len ;
			MixerService::GetInstance()->Unlock() ;
			H->SurfHistoryDone() ;
			mkStepMod = true ;
			say("LARGO %d|Largo: %d paso%s", len, len == 1 ? "" : "s") ;
			return ;
		}
	}
	if (ni >= 0 || ci >= 0) {   // ya está: se quita al soltar (si no se le movió nada)
		MkStep h = {ni >= 0 ? st : clip->notes[ci].start, pitch, ni >= 0} ;
		mkHeldSt.push_back(h) ;
		if (mkHeldSt.size() == 1) mkStepMod = false ;
		mkStepSelect() ;
		return ;
	}
	int busy = 0 ;
	if (clip)
		for (size_t i = 0; i < clip->notes.size(); i++)
			if (st >= clip->notes[i].start && st < clip->notes[i].start + clip->notes[i].len) busy++ ;
	if (busy >= VOICE_COUNT) { say("MAX 4|Máximo 4 notas a la vez") ; return ; }
	H->SurfHistory() ;
	clip = mkMake(c, st / 16 + 1) ;
	if (!clip) { H->SurfHistoryDone() ; return ; }
	ClipNote n ;
	n.start = st ;
	n.pitch = pitch ;
	n.vel = 100 ;
	MixerService::GetInstance()->Lock() ;
	size_t at = 0 ;
	while (at < clip->notes.size() && clip->notes[at].start <= st) at++ ;
	clip->notes.insert(clip->notes.begin() + at, n) ;
	MixerService::GetInstance()->Unlock() ;
	H->SurfHistoryDone() ;
	if (mel) say("%s P%d|%s en el paso %d (compás %d)", mkNoteName(pitch).c_str(), st % 16 + 1, st / 16 + 1) ;
	else say("GOLPE %d|Golpe en el paso %d (compás %d)", st % 16 + 1, st / 16 + 1) ;
	MkStep h = {st, pitch, false} ;
	mkHeldSt.push_back(h) ;
	if (mkHeldSt.size() == 1) mkStepMod = false ;
	mkStepSelect() ;
	mkShowScreen() ;
}

static void mkStepRelease(int c, int st) {
	if (mkMel(c)) { mkStepReleaseMel(c, st) ; return ; }
	int pitch = mkStepPitch(c) ;
	Clip *clip = mkClip(c) ;
	for (size_t i = 0; i < mkHeldSt.size(); i++) {
		const MkStep &h = mkHeldSt[i] ;
		if (h.pitch != pitch) continue ;
		int cov = mkCoverNote(clip, st, pitch) ;
		bool mine = h.step == st || (cov >= 0 && cov == mkFindNote(clip, h.step, pitch)) ;
		if (!mine) continue ;
		bool remove = h.wasOn && !mkStepMod && h.step == st ;
		mkHeldSt.erase(mkHeldSt.begin() + i) ;
		if (remove) {
			int ni = mkFindNote(clip, st, pitch) ;
			if (ni >= 0) {
				H->SurfHistory() ;
				MixerService::GetInstance()->Lock() ;
				clip->notes.erase(clip->notes.begin() + ni) ;
				MixerService::GetInstance()->Unlock() ;
				H->SurfHistoryDone() ;
				say("BORR P%d|Borrado: paso %d (compás %d)", st % 16 + 1, st / 16 + 1) ;
			}
		}
		break ;
	}
	if (mkHeldSt.empty()) mkStepMod = false ;
}

// las notas sobre las que actúan Shift + pad y la tira: las de los pasos
// sostenidos; si no hay, todas las del clip
static std::vector<int> mkTargets(Clip *clip) {
	std::vector<int> v ;
	if (!clip) return v ;
	if (!mkHeldSt.empty() || (mkStepSelOn && mkMode == M_STEP)) {   // los sostenidos, o los elegidos en Pasos
		const std::vector<MkStep> &src = mkHeldSt.empty() ? mkStepSel : mkHeldSt ;
		for (size_t k = 0; k < src.size(); k++) {
			int ni = mkFindNote(clip, src[k].step, src[k].pitch) ;
			if (ni >= 0) v.push_back(ni) ;
		}
		return v ;
	}
	for (size_t i = 0; i < clip->notes.size(); i++) v.push_back(int(i)) ;
	return v ;
}

static void mkSetVel(int vel, bool relative) {
	int c = mkTrack() ;
	Clip *clip = mkClip(c) ;
	std::vector<int> t = mkTargets(clip) ;
	if (t.empty()) return ;
	H->SurfHistory() ;
	int last = 0 ;
	MixerService::GetInstance()->Lock() ;
	for (size_t k = 0; k < t.size(); k++) {
		int v = relative ? clip->notes[t[k]].vel + vel : vel ;
		clip->notes[t[k]].vel = last = v < 1 ? 1 : v > 127 ? 127 : v ;
	}
	MixerService::GetInstance()->Unlock() ;
	H->SurfHistoryDone() ;
	mkStepMod = true ;
	say("VEL %d|Velocity %d", last) ;
}

static void mkStepNudge(int d) {   // 1/24 de paso; la elección se va con las notas
	int c = mkTrack() ;
	Clip *clip = mkClip(c) ;
	std::vector<int> t = mkTargets(clip) ;
	if (t.empty()) return ;
	int total = clip->pages * 16 * 24 ;
	H->SurfHistory() ;
	MixerService::GetInstance()->Lock() ;
	std::vector<MkStep> moved ;
	for (size_t k = 0; k < t.size(); k++) {
		ClipNote &n = clip->notes[t[k]] ;
		int pos = n.start * 24 + n.tick + d ;
		if (pos < 0) pos = 0 ;
		if (pos > total - n.len * 24) pos = total - n.len * 24 ;
		n.start = pos / 24 ;
		n.tick = pos % 24 ;
		MkStep h = {n.start, n.pitch, true} ;
		moved.push_back(h) ;
	}
	for (size_t a = 1; a < clip->notes.size(); a++)   // (ordenadas por inicio)
		for (size_t b = a; b > 0 && clip->notes[b].start < clip->notes[b - 1].start; b--) std::swap(clip->notes[b], clip->notes[b - 1]) ;
	MixerService::GetInstance()->Unlock() ;
	H->SurfHistoryDone() ;
	mkStepMod = true ;
	if (mkHeldSt.empty()) mkStepSel = moved ;
	else for (size_t k = 0; k < mkHeldSt.size() && k < moved.size(); k++) mkHeldSt[k].step = moved[k].step ;
}

// Pasos melódico: la nota de los pasos elegidos, por la escala (un acorde, junto)
static void mkStepNote(int d) {
	int c = mkTrack() ;
	Clip *clip = mkClip(c) ;
	std::vector<int> t = mkTargets(clip) ;
	if (t.empty()) return ;
	std::vector<int> np(t.size()), op(t.size()), os(t.size()) ;
	for (size_t k = 0; k < t.size(); k++) {
		op[k] = clip->notes[t[k]].pitch ;
		os[k] = clip->notes[t[k]].start ;
		np[k] = mkFromDeg(mkDeg(op[k]) + d) ;
		if (np[k] < 0 || np[k] > 127) return ;   // (la orilla)
	}
	for (size_t k = 0; k < t.size(); k++)   // (no se encima con otra nota del mismo paso que se queda)
		for (size_t i = 0; i < clip->notes.size(); i++) {
			bool moving = false ;
			for (size_t j = 0; j < t.size(); j++) if (t[j] == int(i)) moving = true ;
			if (!moving && clip->notes[i].start == os[k] && clip->notes[i].pitch == np[k]) return ;
		}
	H->SurfHistory() ;
	MixerService::GetInstance()->Lock() ;
	for (size_t k = 0; k < t.size(); k++) clip->notes[t[k]].pitch = np[k] ;
	MixerService::GetInstance()->Unlock() ;
	H->SurfHistoryDone() ;
	std::vector<MkStep> *lists[2] = {&mkHeldSt, &mkStepSel} ;   // la elección se va con las notas
	for (int L2 = 0; L2 < 2; L2++)
		for (size_t e = 0; e < lists[L2]->size(); e++) {
			MkStep &h = (*lists[L2])[e] ;
			for (size_t k = 0; k < t.size(); k++)
				if (h.step == os[k] && h.pitch == op[k]) { h.pitch = np[k] ; break ; }
		}
	mkStepMod = true ;
	mkNote[c] = np[0] ;   // (los pasos nuevos empiezan en esta nota)
	mkAudition(c, np) ;
	say("%s|Nota: %s", mkNoteName(np[0]).c_str(), mkNoteName(np[0]).c_str()) ;
}

static void mkBarPress(int c, int b, int key) {
	unsigned long now = System::GetInstance()->GetClock() ;
	Clip *clip = mkClip(c) ;
	int pages = clip ? clip->pages : 0 ;
	if (H->SurfIsAudio(c) || !(mkKit(c) || mkMel(c))) { say("ES AUDIO|Los compases son de los clips MIDI") ; return ; }
	if (mkBarHeld >= 0 && mkBarHeld != b) {   // el rango
		int a = mkBarHeld < b ? mkBarHeld : b, z = mkBarHeld < b ? b : mkBarHeld ;
		H->SurfHistory() ;
		clip = mkMake(c, z + 1) ;
		if (clip) {
			MixerService::GetInstance()->Lock() ;
			clip->loopStart = a ;
			clip->loopEnd = z ;
			MixerService::GetInstance()->Unlock() ;
			mkPage[c] = a ;
			if (mkMode == M_EDIT) H->SurfClip(ClipView::SO_GOPAGE, a) ;
			say("LOOP %d-%d|Loop: compases %d a %d", a + 1, z + 1) ;
		}
		H->SurfHistoryDone() ;
		return ;
	}
	// un toque: ese compás, con candado (suena solo él); el mismo otra vez:
	// sin candado (suena todo el clip). Uno apagado: el clip se alarga hasta ahí
	mkBarHeld = b ;
	mkBarKey = key ;
	(void)now ;
	H->SurfHistory() ;
	if (b >= pages) {
		clip = mkMake(c, b + 1) ;
		if (clip) say("MIDE %d|El clip ahora mide %d compases", b + 1) ;
	}
	if (clip) {
		MixerService::GetInstance()->Lock() ;
		bool only = clip->loopStart == b && clip->loopEnd == b ;
		clip->loopStart = only ? -1 : b ;
		clip->loopEnd = only ? -1 : b ;
		MixerService::GetInstance()->Unlock() ;
		if (b < pages) say(only ? "SIN LOCK|Sin candado: suena todo el clip" : "LOCK %d|Candado: compás %d", b + 1) ;
	}
	H->SurfHistoryDone() ;
	mkPage[c] = b ;
	if (mkMode == M_EDIT) H->SurfClip(ClipView::SO_GOPAGE, b) ;   // (PATTERN: la vista del clip va ahí)
	else mkScreenFocus(c) ;
}

/************************************************************
 Shift + pad: editar (mismas posiciones que el script de Elton47)
 ************************************************************/
static void mkShiftPad(int n) {   // n: 1..16, el 1 abajo a la izquierda
	int c = mkTrack() ;
	if (n == 1 || n == 2) {
		mkHeldSt.clear() ;
		if (!H->SurfUndo(n == 2)) say(n == 2 ? "NADA|Nada que rehacer" : "NADA|Nada que deshacer") ;
		else say(n == 2 ? "REHACER|" : "DESHACER|") ;
		return ;
	}
	if (n == 10 && mkHeldSt.empty() && mkMode == M_CLIPS) {   // en Clips: el clip
		int cell = mkCell(c) ;
		unsigned char d = cell >= 0 ? VD->song_->data_[cell] : 0xFF ;
		if (d == 0xFF) { say("SIN CLIP|No hay clip") ; return ; }
		bool off = H->SurfToggleCellOff(c, cell / SONG_CHANNEL_COUNT) ;
		say(off ? "%s OFF|Clip %s desactivado (no suena)" : "%s ON|Clip %s activado", H->SurfClipLabel(c, d).c_str()) ;
		return ;
	}
	Clip *clip = mkClip(c) ;
	if (n == 12) {   // pegar
		if (!mkCopied) { say("NADA|Nada que pegar") ; return ; }
		H->SurfHistory() ;
		int maxEnd = 0 ;
		for (size_t i = 0; i < mkCopy.size(); i++) if (mkCopy[i].start + 1 > maxEnd) maxEnd = mkCopy[i].start + 1 ;
		clip = mkMake(c, (maxEnd + 15) / 16) ;
		if (!clip) { H->SurfHistoryDone() ; return ; }
		int added = 0 ;
		MixerService::GetInstance()->Lock() ;
		for (size_t i = 0; i < mkCopy.size(); i++) {
			if (mkFindNote(clip, mkCopy[i].start, mkCopy[i].pitch) >= 0) continue ;
			size_t at = 0 ;
			while (at < clip->notes.size() && clip->notes[at].start <= mkCopy[i].start) at++ ;
			clip->notes.insert(clip->notes.begin() + at, mkCopy[i]) ;
			added++ ;
		}
		MixerService::GetInstance()->Unlock() ;
		H->SurfHistoryDone() ;
		say("PEGA %d|Pegadas %d notas", added) ;
		return ;
	}
	std::vector<int> t = mkTargets(clip) ;
	if (t.empty()) { say("0 NOTAS|No hay notas") ; return ; }
	const char *what = mkHeldSt.empty() ? "todo el clip" : "lo sostenido" ;
	if (n == 11) {   // copiar
		mkCopy.clear() ;
		for (size_t k = 0; k < t.size(); k++) mkCopy.push_back(clip->notes[t[k]]) ;
		mkCopied = true ;
		mkStepMod = true ;
		say("COPIA %d|Copiadas %d notas (%s)", int(t.size()), what) ;
		return ;
	}
	H->SurfHistory() ;
	MixerService::GetInstance()->Lock() ;
	const char *m = 0 ;
	int steps = clip->Steps() > 0 ? clip->Steps() : 16 ;
	switch (n) {
	case 5: case 6:   // cuantizar (50 %): el nudge hacia la rejilla
		for (size_t k = 0; k < t.size(); k++) clip->notes[t[k]].tick = n == 5 ? 0 : clip->notes[t[k]].tick / 2 ;
		m = n == 5 ? "Cuantizado" : "Cuantizado 50 %" ;
		break ;
	case 7: case 8:   // nudge: un paso
		for (size_t k = 0; k < t.size(); k++) {
			ClipNote &nt = clip->notes[t[k]] ;
			nt.start = ((nt.start + (n == 7 ? -1 : 1)) % steps + steps) % steps ;
		}
		m = n == 7 ? "Un paso antes" : "Un paso después" ;
		break ;
	case 9: {   // borrar (de atrás para adelante)
		std::vector<int> s = t ;
		for (size_t a = 0; a < s.size(); a++)
			for (size_t b = a + 1; b < s.size(); b++) if (s[b] > s[a]) { int x = s[a] ; s[a] = s[b] ; s[b] = x ; }
		for (size_t k = 0; k < s.size(); k++) clip->notes.erase(clip->notes.begin() + s[k]) ;
		mkHeldSt.clear() ;
		m = "Notas borradas" ;
		break ;
	}
	case 10: {   // activar / desactivar: si alguna suena, todas se desactivan
		bool anyOn = false ;
		for (size_t k = 0; k < t.size(); k++) anyOn |= !clip->notes[t[k]].off ;
		for (size_t k = 0; k < t.size(); k++) clip->notes[t[k]].off = anyOn ;
		m = anyOn ? "Notas desactivadas (no suenan)" : "Notas activadas" ;
		break ;
	}
	case 13: case 14: case 15: case 16: {   // transponer
		int d = n == 13 ? -1 : n == 14 ? 1 : n == 15 ? -12 : 12 ;
		for (size_t k = 0; k < t.size(); k++) {
			int p = clip->notes[t[k]].pitch + d ;
			clip->notes[t[k]].pitch = p < 0 ? 0 : p > 127 ? 127 : p ;
		}
		for (size_t k = 0; k < mkHeldSt.size(); k++) mkHeldSt[k].pitch += d ;
		m = n == 13 ? "Un semitono abajo" : n == 14 ? "Un semitono arriba" : n == 15 ? "Una octava abajo" : "Una octava arriba" ;
		break ;
	}
	default: break ;
	}
	// (el nudge y transponer pueden desordenar: por inicio otra vez)
	for (size_t a = 1; a < clip->notes.size(); a++)
		for (size_t b = a; b > 0 && clip->notes[b].start < clip->notes[b - 1].start; b--) {
			ClipNote x = clip->notes[b] ;
			clip->notes[b] = clip->notes[b - 1] ;
			clip->notes[b - 1] = x ;
		}
	MixerService::GetInstance()->Unlock() ;
	H->SurfHistoryDone() ;
	mkStepMod = true ;
	if (m) say("%s|%s (%s)", m, what) ;
	else say("LIBRE|Shift + pad %d: libre", n) ;
}

/************************************************************
 los pads
 ************************************************************/
static void mkTracksPad(int t) {
	Project *p = P() ;
	Player *player = Player::GetInstance() ;
	if (t >= SONG_CHANNEL_COUNT) return ;
	if (!p->TrackExists(t)) {
		if (mkDown[B_SHIFT]) {   // Shift + pad vacío: pista nueva (Chancho abre el navegador de sonidos)
			mkShowView(VT_SONG) ;
			H->SurfNewTrack() ;
			say("NUEVA|Pista nueva: elige su sonido en la pantalla") ;
		}
		return ;
	}
	const char *nm = p->GetTrackName(t) ;
	if (mkDown[B_ERASE]) {   // borrar la pista: no se deshace, así que se confirma en la pantalla
		mkModUsed[B_ERASE] = true ;
		mkShowView(VT_SONG) ;
		H->SurfAskDeleteTrack(t) ;
		say("BORRAR?|¿Borrar %s? Confirma en la pantalla", nm) ;
		return ;
	}
	if (mkDown[B_DUPLICATE]) {
		mkModUsed[B_DUPLICATE] = true ;
		say("AUN NO|Duplicar una pista: todavía no") ;
		return ;
	}
	if (mkDown[B_MUTE]) {
		UIController::GetInstance()->ToggleMute(t, t) ;
		say(player->IsChannelMuted(t) ? "MUTE %s|Mute: %s" : "SUENA %s|Suena: %s", nm) ;
	} else if (mkDown[B_SOLO]) {
		H->SurfSolo(t) ;
		say(H->SurfSoloed(t) ? "SOLO %s|Solo: %s" : "SIN SOLO|Solo quitado", nm) ;
	} else if (mkDown[B_SELECT]) {
		H->SurfArm(t) ;
		say(H->SurfArmed(t) ? "ARM %s|Rec arm: %s" : "DESARM %s|Desarmada: %s", nm) ;
	} else if (mkDown[B_STOP]) {
		player->StopTrack(t) ;
		say("STOP %s|Stop: %s", nm) ;
	} else {
		H->SurfSetCursor(t, mkCurRow()) ;
		H->SurfShowCursor(false) ;
		if (mkFocusCell % SONG_CHANNEL_COUNT != t) mkFocusCell = -1 ;
		mkHeldSt.clear() ;
		say("%d %s|Pista %d: %s", t + 1, nm) ;
	}
	for (int b = B_SELECT; b <= B_MUTE; b++) if (mkDown[b]) mkModUsed[b] = true ;
	if (mkDown[B_STOP]) mkModUsed[B_STOP] = true ;
}

static void mkClipsPad(int c, int row) {
	Project *p = P() ;
	Player *player = Player::GetInstance() ;
	if (c >= SONG_CHANNEL_COUNT || row >= SONG_ROW_COUNT || !p->TrackExists(c)) return ;
	int ci = c + SONG_CHANNEL_COUNT * row ;
	Song *song = VD->song_ ;
	unsigned char d = song->data_[ci] ;
	if (mkDown[B_SELECT]) {   // elegirlo sin lanzarlo (Kit, Teclado y Pasos abren ese)
		mkModUsed[B_SELECT] = true ;
		mkFocusCell = ci ;
		H->SurfSetCursor(c, row) ;
		H->SurfShowCursor(true) ;   // elegir un clip con el Mikro sí mueve (y muestra) el cursor
		if (d == 0xFF) say("VACIA|Elegida la celda vacía (Pasos crea ahí el clip)") ;
		else say("CLIP %s|Elegido el clip %s", H->SurfClipLabel(c, d).c_str()) ;
		return ;
	}
	if (mkDown[B_STOP]) {
		mkModUsed[B_STOP] = true ;
		player->StopTrack(c) ;
		say("STOP %s|Stop: %s", p->GetTrackName(c)) ;
		return ;
	}
	if (mkDown[B_MUTE]) {   // MUTE + clip: desactivarlo (no suena) u otra vez activarlo
		mkModUsed[B_MUTE] = true ;
		if (d == 0xFF) return ;
		bool off = H->SurfToggleCellOff(c, row) ;
		say(off ? "%s OFF|Clip %s desactivado" : "%s ON|Clip %s activado", H->SurfClipLabel(c, d).c_str()) ;
		return ;
	}
	if (mkDown[B_SOLO]) {   // SOLO + clip: solo de su pista
		mkModUsed[B_SOLO] = true ;
		H->SurfSolo(c) ;
		say(H->SurfSoloed(c) ? "SOLO %s|Solo: %s" : "SIN SOLO|Solo quitado", p->GetTrackName(c)) ;
		return ;
	}
	if (mkDown[B_ERASE]) {   // cortar (queda para pegar con Duplicate)
		mkModUsed[B_ERASE] = true ;
		if (d == 0xFF) return ;
		H->SurfHistory() ;
		H->SurfCut(c, row) ;
		if (mkFocusCell == ci) mkFocusCell = -1 ;
		H->SurfHistoryDone() ;
		say("CORTADO|Clip cortado (Duplicate + celda: pegarlo)") ;
		return ;
	}
	if (mkDown[B_DUPLICATE]) {   // origen y destino; sin origen: pegar lo cortado
		mkModUsed[B_DUPLICATE] = true ;
		if (mkDupSrc < 0 && d != 0xFF) {
			mkDupSrc = ci ;
			mkFocusCell = ci ;
			say("DONDE?|Toca dónde duplicarlo") ;
			return ;
		}
		if (mkDupSrc == ci) return ;
		if (mkDupSrc >= 0 && song->data_[mkDupSrc] == 0xFF) { mkDupSrc = -1 ; return ; }
		H->SurfHistory() ;
		int skipped = 0 ;
		int n = H->SurfPaste(c, row, mkDupSrc, skipped) ;
		if (n > 0) mkFocusCell = ci ;
		if (n == 0) say(skipped ? "NO CABE|No cabe ahí (audio y MIDI no se mezclan)" : "NADA|Nada que pegar") ;
		else say(mkDupSrc >= 0 ? "LISTO|Clip duplicado" : "PEGADO|Clip pegado") ;
		H->SurfHistoryDone() ;
		return ;
	}
	{   // grabar: la celda que graba (o espera) otra vez; una vacía de la pista armada
		int rc = -1, rr = -1 ;
		int rs = MidiCapture::RecState(&rc, &rr) ;
		if ((rs && rc == c && rr == row) || (!rs && H->SurfArmed(c) && d == 0xFF)) {
			H->SurfRecAt(c, row) ;
			mkFocusCell = ci ;
			return ;
		}
	}
	if (d != 0xFF) {
		player->LaunchClip(c, row) ;
		mkFocusCell = ci ;
		const std::string &nm = song->GetClipName(d) ;
		if (nm.empty()) say("LANZA %s|Lanza el clip %s en %s", H->SurfClipLabel(c, d).c_str(), p->GetTrackName(c)) ;
		else say("%s|Lanza %s en %s", nm.c_str(), p->GetTrackName(c)) ;
	} else if (!song->noStop_[ci]) {
		player->StopTrack(c, row) ;
		say("STOP %s|Stop: %s", p->GetTrackName(c)) ;
	}
}

static const float mkDb[5] = {-100.0f, -24.0f, -12.0f, -6.0f, 0.0f} ;
static int mkLevel(int c) {
	int v = Mixer::GetInstance()->GetChannelVolume(c) ;
	if (v <= 0) return 0 ;
	float db = 20.0f * log10f(v / 255.0f) ;
	int best = 1 ;
	for (int l = 2; l <= 4; l++) if (fabsf(db - mkDb[l]) < fabsf(db - mkDb[best])) best = l ;
	return best ;
}

static void mkVolStep(int c, int d) {   // el volumen de una pista, de a 1 dB
	Project *p = P() ;
	if (!p->TrackExists(c)) return ;
	Mixer *m = Mixer::GetInstance() ;
	int v = m->GetChannelVolume(c) ;
	float db = v > 0 ? 20.0f * log10f(v / 255.0f) : -60.0f ;
	db += d ;
	if (db > 0) db = 0 ;
	int nv = db <= -60.0f ? 0 : int(255.0f * powf(10.0f, db / 20.0f) + 0.5f) ;
	m->SetChannelVolume(c, nv) ;
	if (nv == 0) say("%.0sVOL OFF|Volumen %s: apagado", p->GetTrackName(c)) ;
	else say("%.0s%d DB|Volumen %s: %d dB", p->GetTrackName(c), int(floorf(db + 0.5f))) ;
}

static void mkBig(const char *a, const std::string &b, int ms) {
	mkBigA = a ;
	mkBigB = b ;
	mkBigUntil = System::GetInstance()->GetClock() + ms ;
}
static int mkClampI(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v ; }
static bool mkFine = false ;   // Kit: con Shift, el inicio y el largo van de 1 en 1 (si no, de 5 en 5)
static const char *mkEdNames[7] = {"VOL", "AFINA", "PAN", "DECAY", "CHOKE", "INICIO", "LARGO"} ;
static std::string mkEdValue(const PadParams &pp, int i) {
	char t[24] ;
	switch (i) {
	case 0: snprintf(t, sizeof(t), pp.gain ? "%+d DB" : "0 DB", pp.gain) ; break ;
	case 1: snprintf(t, sizeof(t), pp.tune ? "%+d ST" : "0 ST", pp.tune) ; break ;
	case 2:
		if (pp.pan == 0) strcpy(t, "CENTRO") ;
		else snprintf(t, sizeof(t), "%s %d", pp.pan < 0 ? "IZQ" : "DER", pp.pan < 0 ? -pp.pan : pp.pan) ;
		break ;
	case 3:
		if (pp.decay <= 0) strcpy(t, "COMPLETO") ;
		else snprintf(t, sizeof(t), "%d MS", pp.decay) ;
		break ;
	case 4:
		if (pp.choke <= 0) strcpy(t, "NINGUNO") ;
		else snprintf(t, sizeof(t), "GRUPO %d", pp.choke) ;
		break ;
	case 5: snprintf(t, sizeof(t), "%d %%", pp.start) ; break ;
	default: snprintf(t, sizeof(t), "%d %%", pp.end) ; break ;
	}
	return t ;
}
static void mkEdStep(PadParams &pp, int i, int d) {
	switch (i) {
	case 0: pp.gain = mkClampI(pp.gain + d, -36, 12) ; break ;
	case 1: pp.tune = mkClampI(pp.tune + d, -24, 24) ; break ;
	case 2: pp.pan = mkClampI(pp.pan + d * 5, -50, 50) ; break ;
	case 3: {   // más fino abajo, más rápido arriba (hasta 5 s, como en Chancho)
		int st = pp.decay < 200 ? 10 : pp.decay < 1000 ? 50 : 100 ;
		pp.decay = mkClampI(pp.decay + d * st, 0, 5000) ;
		break ;
	}
	case 4: pp.choke = mkClampI(pp.choke + d, 0, 4) ; break ;
	case 5:
		pp.start = mkClampI(pp.start + d * (mkFine ? 1 : 5), 0, 99) ;
		if (pp.end <= pp.start) pp.end = pp.start + 1 ;
		break ;
	default:
		pp.end = mkClampI(pp.end + d * (mkFine ? 1 : 5), 1, 100) ;
		if (pp.start >= pp.end) pp.start = pp.end - 1 ;
		break ;
	}
}
// un parámetro de un pad: un deshacer por gesto, la pantalla grande y la pre-escucha
static void mkPadParam(int c, int pd, int i, int d) {
	SampleInstrument *kit = mkKit(c) ;
	if (!kit) return ;
	int note = kit->KitBase() + pd ;
	static unsigned long lastT = 0 ;
	unsigned long now = System::GetInstance()->GetClock() ;
	if (!mkKitHist || now - lastT > 1000) { H->SurfHistory() ; H->SurfHistoryInstr(c) ; mkKitHist = true ; }   // (una pausa: otro deshacer)
	lastT = now ;
	PadParams pp = kit->GetPad(note) ;
	mkEdStep(pp, i, d) ;
	MixerService::GetInstance()->Lock() ;   // (el audio lee los pads)
	kit->SetPad(note, pp) ;
	MixerService::GetInstance()->Unlock() ;
	H->SurfHistoryDone() ;
	if (!(mkEd && mkEdVal && mkEdParam == i)) mkBig(mkEdNames[i], mkEdValue(pp, i), 1500) ;   // (en el editor ya se ve)
	if (View::AuditionOn() && kit->KitHasPad(note)) mkSoundOn((3 - pd / 4) * 4 + pd % 4, c, kit, note, 100, false) ;
}
static void mkPadNameFlash(int c) {   // al entrar al editor o cambiar de pad: cuál es, un instante
	SampleInstrument *kit = mkKit(c) ;
	if (!kit) return ;
	char a[16] ;
	snprintf(a, sizeof(a), "PAD %d", mkPad[c] + 1) ;
	std::string n = kit->PadName(kit->KitBase() + mkPad[c]) ;
	for (size_t i = 0; i < n.size(); i++) n[i] = toupper((unsigned char)n[i]) ;
	mkBig(a, n.empty() ? "(VACIO)" : n, 900) ;
}

/************************************************************
 los parámetros del instrumento (sinte, sampler, MIDI afuera), como los
 del pad en Kit: la perilla sola, VOL; ◀ + perilla, el inicio (sampler:
 INICIO, sinte: ATK); ▶ + perilla, el final (LARGO, REL); PITCH + perilla,
 TRANSP; Shift: fino. El clic abre el editor: uno por pantalla, en el
 mismo orden que la pantalla de Chancho
 ************************************************************/
enum { PK_NUM, PK_PCT, PK_DB, PK_MS, PK_ST, PK_CT, PK_HZ, PK_ENG, PK_LIST, PK_CH, PK_MVOL, PK_TICK, PK_GR } ;
struct MkPar { const char *name ; FourCC id ; int lo, hi, kind ; } ;
static const MkPar mkPCorte = {"CORTE", SIP_S_FHZ, 30, 22000, PK_HZ} ;
static const MkPar mkPReso = {"RESO", SIP_S_FQ, 0, 100, PK_PCT} ;
static const MkPar mkPVol = {"VOL", SIP_S_VOL, -36, 6, PK_DB} ;
// PITCH + perilla: el TRANSP en grados de la escala del proyecto (con la escala en Off, semitonos)
static const MkPar mkPTrDeg = {"TRANSP", SIP_S_TRDEG, -28, 28, PK_GR} ;
static const MkPar mkPAdsr[4] = {{"ATK", SIP_S_ATK, 0, 5000, PK_MS}, {"DEC", SIP_S_DEC, 0, 10000, PK_MS},
                                 {"SUS", SIP_S_SUS, -60, 0, PK_DB}, {"REL", SIP_S_REL, 0, 10000, PK_MS}} ;
static const MkPar mkPMacro[4] = {{"MOTOR", SIP_S_SENG, 0, PlaitsVoice::ENGINES - 1, PK_ENG}, {"ARMON", SIP_S_SHARM, 0, 100, PK_NUM},
                                  {"TIMBRE", SIP_S_STIMB, 0, 100, PK_NUM}, {"MORPH", SIP_S_SMORPH, 0, 100, PK_NUM}} ;
static const MkPar mkPDx[4] = {{"FUERZA", SIP_S_SHARM, 0, 100, PK_NUM}, {"BRILLO", SIP_S_STIMB, 0, 100, PK_NUM},
                               {"TIEMPO", SIP_S_SMORPH, 0, 100, PK_NUM}, {"DESAFINA", SIP_S_SDET, 0, 100, PK_NUM}} ;
static const MkPar mkPAcid[4] = {{"DECAY", SIP_S_ADEC, 0, 100, PK_NUM}, {"ACENTO", SIP_S_AACC, 0, 100, PK_NUM},
                                 {"SLIDE", SIP_S_ASLD, 0, 100, PK_NUM}, {"ONDA", SIP_S_AWAV, 0, 1, PK_LIST}} ;
static const MkPar mkPSamp[4] = {{"INICIO", SIP_S_START, 0, 99, PK_PCT}, {"LARGO", SIP_S_END, 1, 100, PK_PCT},
                                 {"TRANSP", SIP_S_TRANSP, -48, 48, PK_ST}, {"AFINA", SIP_S_DETUNE, -50, 50, PK_CT}} ;
static const MkPar mkPMidi[3] = {{"CANAL", MIP_CHANNEL, 0, 15, PK_CH}, {"VOL", MIP_VOLUME, 0, 255, PK_MVOL},
                                 {"LARGO", MIP_NOTELENGTH, 0, 255, PK_TICK}} ;

// el instrumento de la pista (no un kit: ese tiene sus pads)
static I_Instrument *mkInParOwner(int c) { return mkKit(c) ? 0 : mkMel(c) ; }
static std::vector<const MkPar *> mkParList(I_Instrument *in) {
	std::vector<const MkPar *> l ;
	if (!in) return l ;
	if (in->GetType() == IT_MIDI) {
		for (int i = 0; i < 3; i++) l.push_back(&mkPMidi[i]) ;
	} else {
		SampleInstrument *si = (SampleInstrument *)in ;
		int k ;
		if (si->IsSynthMode()) {
			int eng = si->GetSimpler(SIP_S_SENG) ;
			if (eng == 16) for (k = 0; k < 4; k++) l.push_back(&mkPDx[k]) ;
			else for (k = 0; k < 4; k++) l.push_back(&mkPMacro[k]) ;
			if (eng == PlaitsVoice::ACID) for (k = 0; k < 4; k++) l.push_back(&mkPAcid[k]) ;
			else for (k = 0; k < 4; k++) l.push_back(&mkPAdsr[k]) ;
			if (eng != 16) { l.push_back(&mkPCorte) ; l.push_back(&mkPReso) ; }
		} else {
			if (si->IsZoned()) { l.push_back(&mkPSamp[2]) ; l.push_back(&mkPSamp[3]) ; }
			else for (k = 0; k < 4; k++) l.push_back(&mkPSamp[k]) ;
			if (!si->IsZoned() && si->GetSimpler(SIP_S_MODE) == SM_CLASSIC) for (k = 0; k < 4; k++) l.push_back(&mkPAdsr[k]) ;
			l.push_back(&mkPCorte) ;
			l.push_back(&mkPReso) ;
		}
		l.push_back(&mkPVol) ;
	}
	std::vector<const MkPar *> ok ;   // (solo los que el instrumento tiene)
	for (size_t i = 0; i < l.size(); i++) if (in->FindVariable(l[i]->id)) ok.push_back(l[i]) ;
	return ok ;
}
static const MkPar *mkParNamed(I_Instrument *in, const char *a, const char *b = 0) {
	std::vector<const MkPar *> l = mkParList(in) ;
	for (size_t i = 0; i < l.size(); i++) if (!strcmp(l[i]->name, a)) return l[i] ;
	if (b) for (size_t i = 0; i < l.size(); i++) if (!strcmp(l[i]->name, b)) return l[i] ;
	return 0 ;
}
static std::string mkParText(const MkPar *m, int x, Variable *v) {   // (v: para las listas)
	char t[32] ;
	switch (m->kind) {
	case PK_PCT: snprintf(t, sizeof(t), "%d %%", x) ; break ;
	case PK_DB: snprintf(t, sizeof(t), x ? "%+d DB" : "0 DB", x) ; break ;
	case PK_MS:
		if (x < 1000) snprintf(t, sizeof(t), "%d MS", x) ;
		else snprintf(t, sizeof(t), "%d.%d S", x / 1000, (x % 1000) / 100) ;
		break ;
	case PK_ST: snprintf(t, sizeof(t), x ? "%+d ST" : "0 ST", x) ; break ;
	case PK_CT: snprintf(t, sizeof(t), x ? "%+d CT" : "0 CT", x) ; break ;
	case PK_HZ:
		if (x >= 10000) snprintf(t, sizeof(t), "%d KHZ", (x + 500) / 1000) ;
		else if (x >= 1000) snprintf(t, sizeof(t), "%d.%d KHZ", x / 1000, (x % 1000) / 100) ;
		else snprintf(t, sizeof(t), "%d HZ", x) ;
		break ;
	case PK_ENG: snprintf(t, sizeof(t), "%s", PlaitsVoice::EngineName(x)) ; break ;
	case PK_LIST:
		if (m->id == (FourCC)SIP_S_AWAV) snprintf(t, sizeof(t), "%s", x ? "CUADRADA" : "SIERRA") ;
		else snprintf(t, sizeof(t), "%s", v ? v->GetString() : "-") ;
		break ;
	case PK_CH: snprintf(t, sizeof(t), "%d", x + 1) ; break ;
	case PK_MVOL: snprintf(t, sizeof(t), "%d", (x + 1) / 2) ; break ;
	case PK_TICK: if (x == 0) strcpy(t, "SIN FIN") ; else snprintf(t, sizeof(t), "%d", x) ; break ;
	case PK_GR: {   // grados de la escala (Off: semitonos)
		bool off = P() && P()->GetScale() <= 0 ;
		if (x == 0) snprintf(t, sizeof(t), off ? "0 ST" : "0 GR") ;
		else snprintf(t, sizeof(t), off ? "%+d ST" : "%+d GR", x) ;
		break ;
	}
	default: snprintf(t, sizeof(t), "%d", x) ; break ;
	}
	for (char *q = t; *q; q++) *q = toupper((unsigned char)*q) ;
	return t ;
}
static std::string mkParValue(I_Instrument *in, const MkPar *m) {
	Variable *v = in->FindVariable(m->id) ;
	if (!v) return "-" ;
	return mkParText(m, v->GetInt(), v) ;
}
// cualquiera de las listas, por su variable (para nombrar lo que mueve la tira)
static const MkPar *mkParById(FourCC id) {
	static const MkPar *all[] = {&mkPCorte, &mkPReso, &mkPVol, &mkPTrDeg,
		&mkPAdsr[0], &mkPAdsr[1], &mkPAdsr[2], &mkPAdsr[3], &mkPMacro[0], &mkPMacro[1], &mkPMacro[2], &mkPMacro[3],
		&mkPDx[3], &mkPAcid[0], &mkPAcid[1], &mkPAcid[2], &mkPAcid[3],
		&mkPSamp[0], &mkPSamp[1], &mkPSamp[2], &mkPSamp[3]} ;
	for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) if (all[i]->id == id) return all[i] ;
	return 0 ;
}
// la tira (la palanca izquierda de Chancho, eje X): en grande, qué mueve y
// cómo va (si mueve varias cosas: la primera y cuántas más)
static unsigned long mkStickUntil = 0 ;
static std::string mkStickA, mkStickB ;
static void mkStickShow() {
	int c = mkTrack() ;
	I_Instrument *in = mkKit(c) ? (I_Instrument *)mkKit(c) : mkMel(c) ;
	mkStickUntil = System::GetInstance()->GetClock() + 1200 ;
	if (!in || in->GetType() != IT_SAMPLE) { mkStickA = "TIRA" ; mkStickB = "ES MIDI" ; return ; }
	SampleInstrument *si = (SampleInstrument *)in ;
	const SampleInstrument::StickMap *mp = 0 ;
	int n = si->StickMaps(mp), first = -1, cnt = 0 ;
	for (int i = 0; i < n; i++) if (mp[i].axis == 0) { if (first < 0) first = i ; cnt++ ; }
	if (first < 0) { mkStickA = "TIRA" ; mkStickB = "SIN MAPA" ; return ; }
	FourCC id = mp[first].id ;
	std::string nm = InstrumentView::StickNameOf(si, id) ;
	if (nm.empty()) { char t[5] = {char(id & 0xFF), char((id >> 8) & 0xFF), char((id >> 16) & 0xFF), char((id >> 24) & 0xFF), 0} ; nm = t ; }
	for (size_t i = 0; i < nm.size(); i++) nm[i] = toupper((unsigned char)nm[i]) ;
	if (cnt > 1) { char t[8] ; snprintf(t, sizeof(t), " +%d", cnt - 1) ; nm = nm.substr(0, 8 - strlen(t)) + t ; }
	int val = SampleInstrument::StickValue(mp[first], si->StickBase(id), chanchoStick[0]) ;
	const MkPar *m = mkParById(id) ;
	char t[16] ;
	snprintf(t, sizeof(t), "%d", val) ;
	mkStickA = nm ;
	mkStickB = m ? mkParText(m, val, 0) : std::string(t) ;
}
static int mkParStep(const MkPar *m, int x, int d, bool fine) {
	switch (m->kind) {
	case PK_NUM: case PK_PCT: case PK_CT: return x + d * (fine ? 1 : 5) ;
	case PK_MS: {   // más fino abajo, más rápido arriba
		int st = x < 200 ? 10 : x < 1000 ? 50 : 100 ;
		if (fine) st = st / 10 ;
		return x + d * st ;
	}
	case PK_HZ: {   // de 2 semitonos (fino: un cuarto)
		float f = powf(2.0f, (fine ? 0.25f : 2.0f) / 12.0f) ;
		int n = int(x * powf(f, float(d)) + 0.5f) ;
		if (n == x) n += d > 0 ? 1 : -1 ;
		return n ;
	}
	case PK_ENG: {
		for (int k = 0; k < (d < 0 ? -d : d); k++) x = PlaitsVoice::NextEngine(x, d > 0 ? 1 : -1) ;
		return x ;
	}
	case PK_MVOL: return x + d * (fine ? 2 : 8) ;
	default: return x + d ;
	}
}
// cambia un parámetro: un deshacer por gesto (una pausa: otro) y la pantalla grande
static void mkInParam(int c, const MkPar *m, int d) {
	I_Instrument *in = mkInParOwner(c) ;
	if (!in || !m) return ;
	Variable *v = in->FindVariable(m->id) ;
	if (!v) return ;
	static unsigned long lastT = 0 ;
	unsigned long now = System::GetInstance()->GetClock() ;
	if (!mkKitHist || now - lastT > 1000) { H->SurfHistory() ; H->SurfHistoryInstr(c) ; mkKitHist = true ; }
	lastT = now ;
	int was = v->GetInt() ;
	int x = mkClampI(mkParStep(m, was, d, mkFine), m->lo, m->hi) ;
	MixerService::GetInstance()->Lock() ;
	v->SetInt(x) ;
	if (m->kind == PK_ENG && (was == 16) != (x == 16)) {   // al llegar al dx su FUERZA empieza en 80 (como en Chancho)
		Variable *h = in->FindVariable(SIP_S_SHARM) ;
		if (h) h->SetInt(x == 16 ? 80 : (x == 0 || x == 10 || x == 11) ? 0 : 50) ;
	}
	MixerService::GetInstance()->Unlock() ;
	H->SurfHistoryDone() ;
	bool shown = mkEd && mkEdVal ;
	if (shown) {
		std::vector<const MkPar *> l = mkParList(in) ;
		shown = mkEdParam < int(l.size()) && l[mkEdParam] == m ;
	}
	if (!shown) mkBig(m->name, mkParValue(in, m), 1500) ;
	if (m->kind == PK_ENG) mkEdParam = mkClampI(mkEdParam, 0, int(mkParList(in).size()) - 1) ;   // (el dx y el acid traen otra lista)
}
// ¿la perilla de Kit / Teclado va a los parámetros del instrumento? (no un kit)
static bool mkInParMode(int c) {
	if (!mkInParOwner(c)) return false ;
	return mkMode == M_KEYS || (mkMode == M_KIT && mkMidiOut(c)) ;
}

/************************************************************
 PATTERN: editar el clip en la pantalla de Chancho (como el Push 3). Los
 pads hacen lo que traen impreso; la perilla va de nota en nota
 ************************************************************/
// lo que trae impreso cada pad (el número de Maschine): la operación y su dato
static const int mkEditOp[17][2] = {
	{-1, 0},
	{ClipView::SO_UNDO, 0}, {ClipView::SO_REDO, 0}, {-1, 0}, {-1, 0},          // Undo, Redo, (Step Undo, Step Redo: apagados)
	{ClipView::SO_QUANT, 100}, {ClipView::SO_QUANT, 50}, {ClipView::SO_NUDGE, -1}, {ClipView::SO_NUDGE, 1},
	{ClipView::SO_CLEAR, 0}, {ClipView::SO_CLEARAUTO, 0}, {ClipView::SO_COPY, 0}, {ClipView::SO_PASTE, 0},
	{ClipView::SO_SEMI, -1}, {ClipView::SO_SEMI, 1}, {ClipView::SO_OCT, -1}, {ClipView::SO_OCT, 1}
} ;
static int mkEditDo(int op, int arg) {   // -1: Chancho no está mostrando el clip
	int r = H->SurfClip(op, arg) ;
	if (r < 0) { mkShowScreen() ; r = H->SurfClip(op, arg) ; }
	if (r < 0) say("SIN CLIP|No hay clip: elígelo con SELECT + pad") ;
	return r ;
}

// Teclado y PAD MODE en MIDI afuera, con un botón sostenido (los pads no
// suenan): SELECT elige la nota (la de Pasos), ERASE la borra del clip;
// MUTE, SOLO, STOP: nada. true: ya se atendió
static bool mkMelPadMod(int c, int note) {
	if (mkDown[B_SELECT]) {
		mkModUsed[B_SELECT] = true ;
		if (!mkKit(c)) mkNote[c] = note ;
		say("%s|Elegida la nota %s (Pasos la usa)", mkNoteName(note).c_str(), mkNoteName(note).c_str()) ;
		return true ;
	}
	if (mkDown[B_ERASE]) {
		mkModUsed[B_ERASE] = true ;
		Clip *clip = mkClip(c) ;
		if (!clip) { say("SIN CLIP|No hay clip") ; return true ; }
		H->SurfHistory() ;
		int gone = 0 ;
		MixerService::GetInstance()->Lock() ;
		for (size_t i = clip->notes.size(); i-- > 0;)
			if (clip->notes[i].pitch == note) { clip->notes.erase(clip->notes.begin() + i) ; gone++ ; }
		MixerService::GetInstance()->Unlock() ;
		H->SurfHistoryDone() ;
		say("BORRA %d|Borradas %d notas %s", gone, mkNoteName(note).c_str()) ;
		return true ;
	}
	return mkDown[B_MUTE] || mkDown[B_SOLO] || mkDown[B_STOP] ;
}

static void mkPadDown(int idx, int val) {
	Project *p = P() ;
	int r = idx / 4, k = idx % 4, n = (3 - r) * 4 + k + 1 ;   // n: el número de Maschine (1 abajo a la izquierda)
	int L = mkLayout() ;
	mkPressL[idx] = L ;
	mkPadHeld[idx] = true ;
	if (mkHold.btn >= 0) mkHold.used = true ;
	int c = mkTrack() ;
	switch (L) {
	case L_SHIFT: mkShiftPad(n) ; break ;
	case L_EDIT:
		mkEditConfirm = false ;
		if (mkEditOp[n][0] >= 0) mkEditDo(mkEditOp[n][0], mkEditOp[n][1]) ;
		break ;
	case L_BARS: mkBarPress(c, idx, idx) ; break ;
	case L_TRACKS: mkTracksPad(n - 1) ; break ;
	case L_CLIPS: mkClipsPad(mkCol + k, mkRow + r) ; break ;
	case L_SCENES: {
		if (k > 0) { mkClipsPad(mkCol + k, mkRow + r) ; break ; }   // (las otras columnas: los clips, como en PATTERN)
		int row = mkRow + r ;
		if (row >= SONG_ROW_COUNT) break ;
		if (mkDown[B_MUTE] || mkDown[B_SOLO] || mkDown[B_SELECT] || mkDown[B_STOP]) break ;   // (no lanzar la escena por accidente)
		Song *song = VD->song_ ;
		if (mkDown[B_ERASE]) {   // la fila completa fuera (se deshace con Shift + 1)
			mkModUsed[B_ERASE] = true ;
			H->SurfHistory() ;
			MixerService::GetInstance()->Lock() ;
			for (int t = 0; t < SONG_CHANNEL_COUNT; t++) song->data_[t + SONG_CHANNEL_COUNT * row] = 0xFF ;
			MixerService::GetInstance()->Unlock() ;
			H->SurfHistoryDone() ;
			if (mkFocusCell >= 0 && mkFocusCell / SONG_CHANNEL_COUNT == row) mkFocusCell = -1 ;
			say("BORR F%02X|Fila %02X borrada", row) ;
			break ;
		}
		if (mkDown[B_DUPLICATE]) {   // a la primera fila vacía de abajo
			mkModUsed[B_DUPLICATE] = true ;
			int to = -1 ;
			for (int r = row + 1; r < SONG_ROW_COUNT && to < 0; r++) {
				bool empty = true ;
				for (int t = 0; t < SONG_CHANNEL_COUNT && empty; t++) empty = song->data_[t + SONG_CHANNEL_COUNT * r] == 0xFF ;
				if (empty) to = r ;
			}
			if (to < 0) { say("NO CABE|No hay fila vacía abajo") ; break ; }
			H->SurfHistory() ;
			int n = 0, skipped = 0 ;
			for (int t = 0; t < SONG_CHANNEL_COUNT; t++)
				if (song->data_[t + SONG_CHANNEL_COUNT * row] != 0xFF) n += H->SurfPaste(t, to, t + SONG_CHANNEL_COUNT * row, skipped) ;
			H->SurfHistoryDone() ;
			if (n == 0) say("VACIA|La fila %02X está vacía", row) ;
			else say("F%02X>F%02X|Fila %02X duplicada en la %02X", row, to) ;
			break ;
		}
		H->SurfLaunchScene(row) ;
		say("ESC %02X|Escena %02X", row) ;
		break ;
	}
	case L_MIXER: {
		int t = mkCol + k ;
		if (t >= SONG_CHANNEL_COUNT || !p->TrackExists(t)) break ;
		if (mkDown[B_MUTE] || mkDown[B_SOLO] || mkDown[B_SELECT] || mkDown[B_STOP]) break ;   // (en la Mixer, mute y solo van con las cabeceras)
		int l = 4 - r ;
		if (l == 1 && mkLevel(t) == 1) l = 0 ;   // el de abajo otra vez: apagado
		Mixer::GetInstance()->SetChannelVolume(t, l <= 0 ? 0 : l >= 4 ? 255 : int(255.0f * powf(10.0f, mkDb[l] / 20.0f) + 0.5f)) ;
		if (l == 0) say("%.0sVOL OFF|Volumen %s: apagado", p->GetTrackName(t)) ;
		else say("%.0s%d DB|Volumen %s: %d dB", p->GetTrackName(t), int(mkDb[l])) ;
		break ;
	}
	case L_KIT: {
		SampleInstrument *kit = mkKit(c) ;
		if (!kit && mkMidiOut(c)) {   // MIDI afuera: 16 notas seguidas
			int note = mkMidiBase[c] + n - 1 ;
			if (note > 127) break ;
			if (mkPeek) { mkPeekUsed = true ; mkNote[c] = note ; mkHeldSt.clear() ; mkBig("PASOS", mkNoteName(note), 900) ; break ; }
			if (mkMelPadMod(c, note)) break ;
			mkNote[c] = note ;
			mkSoundOn(idx, c, mkMel(c), note, mkVelOf(val)) ;
			break ;
		}
		if (!kit) { say("SIN KIT|Esta pista no tiene kit (Teclado: KEYBOARD)") ; break ; }
		if (mkPeek) {   // desde Pasos: este pad es el que se secuencia (sin sonar); al soltar PAD MODE, sus pasos
			mkPeekUsed = true ;
			mkPad[c] = n - 1 ;
			mkHeldSt.clear() ;
			mkPadNameFlash(c) ;
			break ;
		}
		int pd = n - 1, note = kit->KitBase() + pd ;
		std::string pn = kit->PadName(note) ;
		if (pn.empty()) pn = "(vacío)" ;
		if (mkDown[B_SHIFT] && mkDown[B_MUTE]) {   // choke: el pad entra al grupo elegido (otra vez: sale)
			mkModUsed[B_MUTE] = mkModUsed[B_SHIFT] = true ;
			H->SurfHistory() ;
			H->SurfHistoryInstr(c) ;
			PadParams pp = kit->GetPad(note) ;
			pp.choke = pp.choke == mkChokeGrp ? 0 : mkChokeGrp ;
			MixerService::GetInstance()->Lock() ;
			kit->SetPad(note, pp) ;
			MixerService::GetInstance()->Unlock() ;
			H->SurfHistoryDone() ;
			say(pp.choke ? "%.0sGRUPO %d|%s: grupo %d" : "NO CHOKE|%s: sin choke", pn.c_str(), mkChokeGrp) ;
			break ;
		}
		if (mkDown[B_MUTE]) {
			mkModUsed[B_MUTE] = true ;
			H->SurfHistory() ;
			H->SurfHistoryInstr(c) ;
			PadParams pp = kit->GetPad(note) ;
			pp.mute = pp.mute ? 0 : 1 ;
			kit->SetPad(note, pp) ;
			H->SurfHistoryDone() ;
			mkPad[c] = pd ;
			say(pp.mute ? "P%d OFF|Pad %d silenciado: %s" : "P%d ON|Pad %d con sonido: %s", pd + 1, pn.c_str()) ;
			break ;
		}
		if (mkDown[B_SOLO]) {   // solo de ese pad (otra vez: se quita); no se guarda
			mkModUsed[B_SOLO] = true ;
			kit->kitSolo_ = kit->kitSolo_ == note ? -1 : note ;
			mkPad[c] = pd ;
			say(kit->kitSolo_ >= 0 ? "SOLO P%d|Solo del pad %d: %s" : "SIN SOLO|Solo quitado", pd + 1, pn.c_str()) ;
			break ;
		}
		if (mkDown[B_ERASE]) {   // sus notas fuera del clip
			mkModUsed[B_ERASE] = true ;
			Clip *clip = mkClip(c) ;
			if (!clip) break ;
			H->SurfHistory() ;
			int gone = 0 ;
			MixerService::GetInstance()->Lock() ;
			for (size_t i = clip->notes.size(); i-- > 0;)
				if (clip->notes[i].pitch == note) { clip->notes.erase(clip->notes.begin() + i) ; gone++ ; }
			MixerService::GetInstance()->Unlock() ;
			H->SurfHistoryDone() ;
			say("BORRA %d|Borradas %d notas de %s", gone, pn.c_str()) ;
			break ;
		}
		if (mkEd && mkPad[c] != pd) { mkPad[c] = pd ; mkPadNameFlash(c) ; }
		mkPad[c] = pd ;
		mkHeldSt.clear() ;
		mkScreenFocus(c) ;
		if (mkDown[B_SELECT]) { mkModUsed[B_SELECT] = true ; say("PAD %d|Elegido el pad %d: %s", pd + 1, pn.c_str()) ; break ; }
		mkSoundOn(idx, c, kit, note, mkVelOf(val)) ;   // (sin aviso: el Mikro ya muestra el pad)
		break ;
	}
	case L_KEYS: {
		I_Instrument *in = mkMel(c) ;
		if (!in) { in = mkKit(c) ; if (!in) { say("SIN INST|Esta pista no tiene instrumento MIDI") ; break ; } }
		int pitch = mkKeyPitch(c, n) ;
		if (pitch < 0) break ;
		if (mkMelPadMod(c, pitch)) break ;
		if (!mkKit(c)) mkNote[c] = pitch ;
		mkSoundOn(idx, c, in, pitch, mkVelOf(val)) ;
		break ;
	}
	case L_STEP: {
		if (!mkKit(c) && !mkMel(c)) { say("SIN INST|Esta pista no tiene instrumento MIDI") ; break ; }
		Clip *clip = mkClip(c) ;
		int pages = clip ? clip->pages : 1 ;
		if (mkPage[c] >= (pages > 0 ? pages : 1)) mkPage[c] = 0 ;
		mkStepPress(c, mkPage[c] * 16 + idx) ;
		break ;
	}
	}
	for (int b = 0; b < B_COUNT; b++)
		if (mkDown[b] && (b == B_MUTE || b == B_SOLO || b == B_SELECT || b == B_STOP || b == B_ERASE || b == B_DUPLICATE)) mkModUsed[b] = true ;
	mkRepUpdate() ;
}

static void mkPadUp(int idx) {
	mkPadHeld[idx] = false ;
	mkKitHist = false ;
	mkSoundOff(idx) ;
	int L = mkPressL[idx] ;
	if (L == L_STEP) mkStepRelease(mkTrack(), mkPage[mkTrack()] * 16 + idx) ;
	if (idx == mkBarKey) { mkBarHeld = -1 ; mkBarKey = -1 ; }
	mkRepUpdate() ;
}

/************************************************************
 los botones
 ************************************************************/
static int mkModeOf(int b) {
	switch (b) {
	case B_PATTERN: return M_EDIT ;
	case B_SCENE: return M_CLIPS ;   // (otra vez: las escenas)
	// (GROUP ya no es modo: las pistas se eligen con las cabeceras; queda libre)
	case B_PADMODE: return M_KIT ;
	case B_KEYBOARD: return M_KEYS ;
	case B_STEP: return M_STEP ;
	case B_VOLUME: return M_MIXER ;
	default: return -1 ;
	}
}

// ¿ese modo (0 Kit, 1 Teclado, 2 Chords, 3 Pasos) sirve para la pista? Un kit:
// Kit y Pasos; un instrumento con notas: todos menos Kit; una pista que solo
// manda MIDI afuera: todos; una de audio: ninguno
static bool mkModeOk(int k, int c) {
	I_Instrument *mi = mkMel(c) ;
	bool kit = mkKit(c) != 0, out = mi && mi->GetType() == IT_MIDI, mel = mi && !out ;
	bool ok[4] = {kit || out, mel || out, mel || out, kit || mel || out} ;
	return k >= 0 && k < 4 && ok[k] ;
}

// Shift + DUPLICATE (como Double Loop del Push): el clip mide el doble y su
// contenido se repite (notas y automatización)
static void mkDouble(int c) {
	unsigned char id ;
	Clip *clip = mkClip(c, &id) ;
	if (!clip) { say(H->SurfIsAudio(c) ? "ES AUDIO|Doblar: solo clips MIDI" : "SIN CLIP|No hay clip") ; return ; }
	int pages = clip->pages > 0 ? clip->pages : 1 ;
	if (pages * 2 > CLIP_MAX_PAGES) { say("MAX %d|Ya no cabe: máximo %d compases", CLIP_MAX_PAGES) ; return ; }
	H->SurfHistory() ;
	MixerService::GetInstance()->Lock() ;
	int steps = pages * CLIP_STEPS_PER_PAGE ;
	size_t n = clip->notes.size() ;
	for (size_t i = 0; i < n; i++) {
		ClipNote x = clip->notes[i] ;
		x.start += steps ;
		clip->notes.push_back(x) ;
	}
	int ticks = steps * CLIP_TICKS ;
	for (size_t l = 0; l < clip->lanes.size(); l++) {
		std::vector<AutoPoint> &pt = clip->lanes[l].points ;
		size_t m = pt.size() ;
		for (size_t k = 0; k < m; k++) if (pt[k].pos < ticks) pt.push_back(AutoPoint(pt[k].pos + ticks, pt[k].value, pt[k].ramp, pt[k].inv)) ;
		clip->lanes[l].Sort() ;
	}
	clip->pages = pages * 2 ;
	MixerService::GetInstance()->Unlock() ;
	H->SurfHistoryDone() ;
	say("MIDE %d|Clip doblado: %d compases", pages * 2) ;
}

static void mkTransportPlay(bool restart) {
	Player *player = Player::GetInstance() ;
	int c = mkTrack() ;
	int cell = mkCell(c) ;
	unsigned char id = cell >= 0 ? VD->song_->data_[cell] : 0xFF ;
	int row = cell >= 0 ? cell / SONG_CHANNEL_COUNT : 0 ;
	if (player->IsRunning()) {
		if (!restart) { say("YA SUENA|Ya suena (Shift + Play o Restart: desde el inicio)") ; return ; }
		player->Transport() ;   // se detiene y vuelve a arrancar: los clips desde su inicio
	}
	player->TransportWith(id != 0xFF ? c : -1, row) ;
	say(restart ? "INICIO|Play desde el inicio" : "Play") ;
}

// PATTERN: los botones que ahí hacen otra cosa (true: ya se atendió)
static bool mkEditButton(int b, bool down, unsigned long now) {
	(void)now ;
	if (!down) {
		switch (b) {
		case B_LOCK: mkEditDo(ClipView::SO_LOCK, 0) ; return true ;   // LOCK: el candado en el compás donde estás
		case B_ENCPRESS:   // un clic (sin girar): engancha / suelta
			if (mkEncTurned || mkModUsed[B_ENCPRESS]) return true ;
			if (!mkEditGrab) {
				int cnt = mkEditDo(ClipView::SO_COUNT, 0) ;
				if (cnt < 0) return true ;
				if (cnt == 0 && H->SurfClip(ClipView::SO_CURPITCH, 0) < 0) { say("SIN NOTA|No hay nota aquí") ; return true ; }
				mkEditGrab = true ;
				say(cnt > 1 ? "GIRA|Enganchadas: gira para moverlas" : "GIRA|Enganchada: gira para moverla") ;
			} else { mkEditGrab = false ; say("Suelta") ; }
			return true ;
		case B_VOLUME: if (!mkModUsed[B_VOLUME]) mkSetMode(M_MIXER) ; return true ;          // VOLUME solo: a la Mixer
		case B_NOTEREPEAT: case B_GROUP: case B_DUPLICATE: case B_ERASE: case B_SELECT: return true ;   // (SELECT: no arma la pista aquí)
		default: return false ;
		}
	}
	if (b != B_ENCPRESS) mkEditConfirm = false ;
	switch (b) {
	case B_LEFT: case B_RIGHT:   // el compás de al lado (sin candado); Shift: deshacer / rehacer
		if (mkDown[B_SHIFT]) { mkModUsed[B_SHIFT] = true ; mkEditGrab = false ; mkEditDo(b == B_LEFT ? ClipView::SO_UNDO : ClipView::SO_REDO, 0) ; return true ; }
		mkEditDo(ClipView::SO_PAGE, b == B_LEFT ? -1 : 1) ;
		return true ;
	case B_DUPLICATE:
		mkModUsed[B_DUPLICATE] = true ;
		if (mkDown[B_SHIFT]) { mkModUsed[B_SHIFT] = true ; mkEditDo(ClipView::SO_DUPPAGE, 0) ; }
		else mkEditDo(ClipView::SO_DUPNOTE, 0) ;
		return true ;
	case B_ERASE:
		mkModUsed[B_ERASE] = true ;
		if (mkDown[B_SHIFT]) { mkModUsed[B_SHIFT] = true ; mkEditConfirm = true ; say("CLIC: SI|Clic de la perilla: borrar el compás") ; }
		else { mkEditGrab = false ; mkEditDo(ClipView::SO_CLEAR, 0) ; }
		return true ;
	case B_ENCPRESS:   // (al soltar: engancha; sostenido y girando: marca)
		mkEncTurned = false ;
		mkModUsed[B_ENCPRESS] = false ;
		if (mkEditConfirm) { mkEditConfirm = false ; mkModUsed[B_ENCPRESS] = true ; mkEditDo(ClipView::SO_DELPAGE, 0) ; }
		else if (mkDown[B_SELECT]) {   // SELECT + clic: esta nota entra (o sale) de lo marcado, sin tocar las de en medio
			mkModUsed[B_ENCPRESS] = mkModUsed[B_SELECT] = true ;
			int n = mkEditDo(ClipView::SO_MARK, 0) ;
			if (n >= 0) say(n == 1 ? "1 NOTA|1 nota marcada" : "%d NOTAS|%d notas marcadas", n) ;
		}
		return true ;
	case B_MASCHINE: mkEditGrab = false ; mkEditDo(ClipView::SO_UNMARK, 0) ; say("NADA SEL|Nada seleccionado") ; return true ;   // el círculo: sin marcas ni cursor (y suelta)
	case B_LOCK: return true ;
	case B_VOLUME: case B_NOTEREPEAT: case B_GROUP: case B_SELECT: mkModUsed[b] = false ; return true ;   // (se sostienen con la perilla)
	default: return false ;
	}
}

static void mkButton(int b, bool down) {
	Project *p = P() ;
	Player *player = Player::GetInstance() ;
	unsigned long now = System::GetInstance()->GetClock() ;
	if (b < 0 || b >= B_COUNT) return ;
	mkDown[b] = down ;
	int c = mkTrack() ;
	if (down && (b == B_ENCPRESS || b == B_MASCHINE) && H->SurfModal(0, b == B_ENCPRESS, b == B_MASCHINE)) {   // la ventanita: clic acepta, círculo cancela
		mkModUsed[b] = true ;
		mkEncTurned = true ;   // (al soltar el clic no engancha nada)
		return ;
	}
	if (!down && b == B_ENCPRESS && mkModUsed[B_ENCPRESS] && mkEncTurned) return ;
	if (down && b == B_TAP && mkDown[B_SELECT]) {   // SELECT + TAP: la pre-escucha sí / no (en todos lados, como L2)
		mkModUsed[b] = mkModUsed[B_SELECT] = true ;
		View::SetAuditionOn(!View::AuditionOn()) ;
		say(View::AuditionOn() ? "PRE ON|Pre-escucha prendida" : "PRE OFF|Pre-escucha apagada") ;
		return ;
	}
	if (mkHeaders && !H->SurfHeaders(4)) mkHeaders = false ;
	if (down && (mkMode == M_CLIPS || mkMode == M_SCENES)) {   // Session: las cabeceras de Chancho y el navegador
		if (b == B_STAR) {   // ★: a las cabeceras (otra vez: de regreso a los clips)
			mkModUsed[b] = true ;
			mkShowView(VT_SONG) ;
			if (mkHeaders) { H->SurfHeaders(3) ; mkHeaders = false ; }
			else { H->SurfHeaders(0) ; mkHeaders = true ; }
			return ;
		}
		if (b == B_BROWSE) {   // la lupa: el navegador de sonidos de la pista elegida
			mkModUsed[b] = true ;
			mkShowView(VT_SONG) ;
			H->SurfHeaders(5) ;
			return ;
		}
		if (mkHeaders && b == B_ENCPRESS) { mkModUsed[b] = true ; mkEncTurned = true ; H->SurfHeaders(2) ; return ; }   // clic = A
		if (mkHeaders && b == B_MASCHINE) { mkModUsed[b] = true ; H->SurfHeaders(3) ; mkHeaders = false ; return ; }     // círculo = B: salir
	}
	if (mkMode == M_EDIT && mkEditButton(b, down, now)) return ;
	if (!down) {   // soltar
		if (b == B_PADMODE && mkPeek) {   // Pasos: si elegiste un pad, regresa a sus pasos; un toque solo: a Kit
			mkPeek = false ;
			if (!mkPeekUsed && now - mkPeekT < 400) mkSetMode(M_KIT) ;
			return ;
		}
		if (b == mkHold.btn) {   // el toque de primera: usado o largo, regresa
			if (mkHold.used || now - mkHold.t >= 400) mkSetMode(mkHold.prev) ;
			mkHold.btn = -1 ;
		}
		if (b == B_NOTEREPEAT) {
			mkRepHeld = false ;
			if (!mkRepActive() && mkRepPrev >= 0) { int m2 = mkRepPrev ; mkRepPrev = -1 ; mkSetMode(m2) ; }
			mkRepUpdate() ;
		}
		if (b == B_DUPLICATE) mkDupSrc = -1 ;
		if (b == B_PITCH || b == B_LEFT || b == B_RIGHT) mkKitHist = false ;
		if (b == B_EVENTS) { mkBarHeld = mkBarKey = -1 ; }
		if (!mkModUsed[b] && !mkDown[B_SHIFT]) {   // solos, sin pad: a la pista elegida
			const char *nm = p->TrackExists(c) ? p->GetTrackName(c) : "" ;
			switch (b) {
			// MUTE y SOLO solos no hacen nada: van con una cabecera o un pad
			case B_SELECT:
				if (mkMode == M_STEP) break ;   // (en Pasos, SELECT no arma la pista)
				H->SurfArm(c) ;
				say(H->SurfArmed(c) ? "ARM %s|Rec arm: %s" : "DESARM %s|Desarmada: %s", nm) ;
				break ;
			case B_STOP:
				if (player->IsRunning()) { player->Transport() ; say("Stop") ; }
				break ;
			case B_LEFT: case B_RIGHT: {   // Teclado: una octava abajo / arriba; PAD MODE en MIDI: 16 notas
				int d = b == B_LEFT ? -1 : 1 ;
				if (mkMode == M_KIT && !mkKit(c) && mkMidiOut(c)) {
					mkMidiBase[c] = mkClampI(mkMidiBase[c] + d * 16, 0, 112) ;
					say("DESDE %s|PAD MODE: desde %s", mkNoteName(mkMidiBase[c]).c_str(), mkNoteName(mkMidiBase[c]).c_str()) ;
				} else if (mkMode == M_KEYS && (mkMel(c) || mkKit(c))) {
					int nb = mkKbBaseOf(c) + d * mkDegOct() ;
					if (mkFromDeg(nb) >= 0 && mkFromDeg(nb + mkKeySpan()) >= 0) mkKbBase[c] = nb ;
					say("DESDE %s|Teclado: desde %s", mkNoteName(mkFromDeg(mkKbBase[c])).c_str(), mkNoteName(mkFromDeg(mkKbBase[c])).c_str()) ;
				}
				break ;
			}
			case B_ERASE:      // solo: el clip enfocado fuera (queda para pegar; se deshace)
			case B_DUPLICATE: {   // solo: el clip enfocado a la siguiente fila vacía de abajo
				if (mkMode == M_SCENES || mkMode == M_TRACKS || mkMode == M_MIXER) { say(b == B_ERASE ? "+ PAD|ERASE + pad" : "+ PAD|DUPLICATE + pad") ; break ; }
				int cell = mkCell(c) ;
				unsigned char d = cell >= 0 ? VD->song_->data_[cell] : 0xFF ;
				if (d == 0xFF) { say("SIN CLIP|No hay clip") ; break ; }
				int row = cell / SONG_CHANNEL_COUNT ;
				if (b == B_ERASE) {
					H->SurfHistory() ;
					H->SurfCut(c, row) ;
					H->SurfHistoryDone() ;
					mkFocusCell = -1 ;
					say("BORRADO|Clip borrado (Shift + izquierda: deshacer)") ;
					break ;
				}
				int to = -1 ;
				for (int r = row + 1; r < SONG_ROW_COUNT && to < 0; r++) if (VD->song_->data_[c + SONG_CHANNEL_COUNT * r] == 0xFF) to = r ;
				if (to < 0) { say("NO CABE|No hay lugar abajo") ; break ; }
				H->SurfHistory() ;
				int skipped = 0 ;
				if (H->SurfPaste(c, to, cell, skipped) > 0) {
					mkFocusCell = c + SONG_CHANNEL_COUNT * to ;
					say("EN F%02X|Clip duplicado en la fila %02X", to) ;
				}
				H->SurfHistoryDone() ;
				break ;
			}
			default: break ;
			}
		}
		return ;
	}
	// apretar
	if (mkHold.btn >= 0 && b != mkHold.btn) mkHold.used = true ;
	mkModUsed[b] = false ;
	if (b == B_SELECT) mkSelFresh = true ;
	// PAD MODE, KEYBOARD, CHORDS y STEP: las cabeceras de las 4 columnas que se
	// ven (como los botones de pista del Push). Solos eligen la pista; con
	// MUTE / SOLO / SELECT / STOP / ERASE sostenido, eso en la pista. Sus
	// funciones de siempre (Kit, Teclado, Pasos) van con Shift
	int head = b == B_PADMODE ? 0 : b == B_KEYBOARD ? 1 : b == B_CHORDS ? 2 : b == B_STEP ? 3 : -1 ;
	if (head >= 0) {
		// en Kit, Teclado y Pasos las cabeceras son los modos (sin Shift); en la
		// Session y la Mixer eligen la pista (los modos, con Shift)
		bool inst = mkMode == M_KIT || mkMode == M_KEYS || mkMode == M_STEP ;
		if (!mkDown[B_SHIFT] && !inst) {
			if (mkHold.btn >= 0) mkHold.used = true ;
			mkTracksPad(mkCol + head) ;
			if (mkMode == M_EDIT) mkShowScreen() ;   // (PATTERN: el clip de esa pista)
			return ;
		}
		if (mkDown[B_SHIFT]) mkModUsed[B_SHIFT] = true ;
		if (!mkModeOk(head, c)) { say("NO APLICA|No aplica a esta pista") ; return ; }
		if (b == B_PADMODE && mkMode == M_STEP && !mkDown[B_SHIFT] && (mkKit(c) || mkMidiOut(c))) {   // sostener: el kit para elegir el pad (al soltar, regresa)
			mkPeek = true ;
			mkPeekUsed = false ;
			mkPeekT = now ;
			return ;
		}
		if (b == B_CHORDS) { say("AUN NO|CHORDS: todavía no") ; return ; }
		int m2 = mkModeOf(b) ;
		mkRepPrev = -1 ;
		mkHold.btn = -1 ;
		if (m2 == mkMode && m2 == M_KIT && mkDown[B_SHIFT]) {   // Shift + PAD MODE otra vez: colores por nombre
			mkNameColors = !mkNameColors ;
			say(mkNameColors ? "COL PAD|Kit: colores por el nombre del pad" : "COL PIST|Kit: el color de la pista") ;
			return ;
		}
		mkSetMode(m2) ;
		return ;
	}
	int m = mkModeOf(b) ;
	if (m >= 0) {
		mkRepPrev = -1 ;   // (cambiaste de modo a mano: Note Repeat ya no regresa)
		if (mkDown[B_SHIFT]) { mkHold.btn = -1 ; mkSetMode(m) ; return ; }   // Shift + modo: se queda
		if (m == M_CLIPS && mkMode == M_CLIPS) { mkSetMode(M_SCENES) ; return ; }   // SCENE otra vez: las escenas (y otra: se quitan)
		if (m == mkMode) {
			if (m == M_KIT) {
				mkNameColors = !mkNameColors ;
				say(mkNameColors ? "COL PAD|Kit: colores por el nombre del pad" : "COL PIST|Kit: el color de la pista") ;
			}
			return ;
		}
		MkHold h = {b, mkMode, now, false} ;
		mkHold = h ;
		mkSetMode(m) ;
		return ;
	}
	switch (b) {
	case B_DUPLICATE:
		if (mkDown[B_SHIFT]) { mkModUsed[B_DUPLICATE] = true ; mkDouble(c) ; }   // Shift + DUPLICATE: doblar el clip
		break ;
	case B_SHIFT: case B_EVENTS: case B_SELECT: case B_SOLO: case B_ERASE: case B_TEMPO: case B_SWING:
		break ;   // se sostienen
	case B_MUTE:
		if (mkDown[B_SHIFT] && mkMode == M_KIT) { mkModUsed[B_MUTE] = mkModUsed[B_SHIFT] = true ; break ; }   // Kit: Shift + MUTE es el choke
		if (mkDown[B_SHIFT]) {   // Shift + Mute: todas suenan, sin solo
			mkModUsed[B_MUTE] = true ;
			for (int t = 0; t < SONG_CHANNEL_COUNT; t++) {
				if (H->SurfSoloed(t)) H->SurfSolo(t) ;
				if (p->TrackExists(t) && player->IsChannelMuted(t)) UIController::GetInstance()->ToggleMute(t, t) ;
			}
			say("TODAS ON|Todas las pistas suenan (sin mute ni solo)") ;
		}
		break ;
	case B_STOP:
		if (mkDown[B_SHIFT]) { mkModUsed[B_STOP] = true ; player->StopAllClips() ; say("STOP TODO|Stop: todos los clips (el reloj sigue)") ; }
		break ;

	case B_LEFT: case B_RIGHT: {   // la pista anterior / siguiente
		int d = b == B_LEFT ? -1 : 1 ;
		if (mkDown[B_SHIFT]) {   // Shift + ◀ ▶: deshacer / rehacer (en todos lados)
			mkModUsed[B_SHIFT] = true ;
			mkModUsed[b] = true ;
			if (!H->SurfUndo(b == B_RIGHT)) say(b == B_RIGHT ? "NADA|Nada que rehacer" : "NADA|Nada que deshacer") ;
			else say(b == B_RIGHT ? "REHACER|" : "DESHACER|") ;
			break ;
		}
		// Kit y Teclado: ◀ / ▶ se sostienen con la perilla (el inicio / el
		// final); en Teclado (y PAD MODE en MIDI) un toque solo, al soltar: la octava
		if (mkMode == M_KIT || mkMode == M_KEYS) break ;
		if (mkMode == M_STEP) {   // Pasos: el clip de arriba / de abajo de la misma pista
			int cell = mkCell(c) ;
			int row = cell >= 0 ? cell / SONG_CHANNEL_COUNT : mkCurRow() ;
			for (int r = row + d; r >= 0 && r < SONG_ROW_COUNT; r += d) {
				unsigned char id = VD->song_->data_[c + SONG_CHANNEL_COUNT * r] ;
				if (id == 0xFF) continue ;
				mkFocusCell = c + SONG_CHANNEL_COUNT * r ;
				H->SurfSetCursor(c, r) ;
				H->SurfShowCursor(false) ;
				mkPage[c] = 0 ;
				mkHeldSt.clear() ;
				say("%s F%02X|Clip %s  F%02X", H->SurfClipLabel(c, id).c_str(), r) ;
				mkShowScreen() ;
				return ;
			}
			say(d < 0 ? "TOPE|No hay clips arriba" : "TOPE|No hay clips abajo") ;
			break ;
		}
		if (mkMode == M_CLIPS || mkMode == M_SCENES || mkMode == M_MIXER) {   // en la Session y la Mixer: solo el cuadro (la pista la eligen las cabeceras)
			int col = mkCol + d, mx = mkColMax() ;
			if (col < 0) col = 0 ;
			if (col > mx) col = mx ;
			H->SurfShowCursor(false) ;
			if (col != mkCol) { mkCol = col ; mkShowScreen() ; }
			break ;
		}
		for (int t = c + d; t >= 0 && t < SONG_CHANNEL_COUNT; t += d)
			if (p->TrackExists(t)) {
				H->SurfSetCursor(t, mkCurRow()) ;
				H->SurfShowCursor(false) ;
				mkFocusCell = -1 ;
				mkHeldSt.clear() ;
				if (t < mkCol) mkCol = t ;
				if (t >= mkCol + 4) mkCol = t - 3 ;
				say("%d %s|Pista %d: %s", t + 1, p->GetTrackName(t)) ;
				mkShowScreen() ;
				break ;
			}
		break ;
	}
	case B_ENCPRESS:   // el clic de la perilla, en la Session: la escena de la fila de arriba del cuadro
		if (mkMode == M_STEP) {   // Pasos: con pasos elegidos, cambia entre velocity y nudge
			if (mkStepSelOn) {   // melódico: NOTA, VEL, NUDGE; kit: VEL, NUDGE
				if (mkMel(c)) mkStepParam = mkStepParam == SP_NOTE ? SP_VEL : mkStepParam == SP_VEL ? SP_NUDGE : SP_NOTE ;
				else mkStepParam = mkStepParam == SP_NUDGE ? SP_VEL : SP_NUDGE ;
			}
			break ;
		}
		if (mkMode == M_KIT && mkKit(c)) {   // en Kit: el editor del pad elegido (otro clic: elegir / cambiar el valor)
			mkKitHist = false ;
			if (!mkEd) { mkEd = true ; mkEdVal = false ; mkPadNameFlash(c) ; }
			else mkEdVal = !mkEdVal ;
			break ;
		}
		if (mkInParMode(c)) {   // Teclado (y PAD MODE en MIDI): el editor del instrumento
			mkKitHist = false ;
			mkBigUntil = 0 ;
			if (!mkEd) { mkEd = true ; mkEdVal = false ; mkEdParam = 0 ; }
			else mkEdVal = !mkEdVal ;
			break ;
		}
		if ((mkMode == M_CLIPS || mkMode == M_SCENES) && mkRow < SONG_ROW_COUNT) {
			H->SurfLaunchScene(mkRow) ;
			say("ESC %02X|Escena %02X", mkRow) ;
		}
		break ;
	case B_GROUP: say("LIBRE|GROUP: libre por ahora") ; break ;
	case B_LOCK:   // Pasos: el candado en el compás que ves (otra vez: suena todo el clip)
		if (mkMode == M_STEP) {
			Clip *clip = mkClip(c) ;
			if (!clip || clip->pages <= 0) { say("SIN CLIP|No hay clip") ; break ; }
			int pg = mkPage[c] < clip->pages ? mkPage[c] : 0 ;
			H->SurfHistory() ;
			MixerService::GetInstance()->Lock() ;
			bool only = clip->loopStart == pg && clip->loopEnd == pg ;
			clip->loopStart = only ? -1 : pg ;
			clip->loopEnd = only ? -1 : pg ;
			MixerService::GetInstance()->Unlock() ;
			H->SurfHistoryDone() ;
			say(only ? "SIN LOCK|Sin candado: suena todo el clip" : "LOCK %d|Candado: compás %d", pg + 1) ;
		}
		break ;
	case B_MASCHINE:   // salir del editor del pad (Pasos: soltar los pasos elegidos)
		if (mkMode == M_STEP) { mkStepSelOn = false ; mkStepSel.clear() ; break ; }
		if (mkEd) { mkEd = false ; mkKitHist = false ; mkBigUntil = 0 ; }
		break ;
	case B_PLAY: mkTransportPlay(mkDown[B_SHIFT]) ; break ;
	case B_RESTART: mkTransportPlay(true) ; break ;
	case B_REC: {   // grabar en la celda (la pista armada); otra vez: termina / cancela
		int rc = -1, rr = -1 ;
		if (MidiCapture::RecState(&rc, &rr)) { H->SurfRecAt(rc, rr) ; break ; }
		int cell = mkCell(c) ;
		if (cell < 0) break ;
		mkFocusCell = cell ;
		H->SurfRecAt(c, cell / SONG_CHANNEL_COUNT) ;
		break ;
	}
	case B_TAP:
		if (mkDown[B_SHIFT]) {
			Variable *v = p->FindVariable(VAR_METRONOME) ;
			if (v) { v->SetInt(v->GetInt() ? 0 : 1) ; say(v->GetInt() ? "MET ON|Metrónomo prendido" : "MET OFF|Metrónomo apagado") ; }
		} else {
			// el tempo cambia desde el tercer toque parejo; si no suena, arranca ahí
			if (p->OnTempoTap()) {
				if (!player->IsRunning()) mkTransportPlay(false) ;
				say("%d BPM|Tempo: %d", p->GetTempo()) ;
			} else say("SIGUE|Tap: sigue tocando a tempo") ;
		}
		break ;
	case B_FOLLOW:
		mkFollow = !mkFollow ;
		say(mkFollow ? "SIGUE SI|La pantalla sigue al Mikro" : "SIGUE NO|La pantalla ya no sigue al Mikro") ;
		if (mkFollow) mkShowScreen() ;
		break ;
	case B_NOTES:
		if (mkDown[B_SHIFT]) {   // Shift + NOTES: olvidar lo tocado (la captura empieza de nuevo)
			mkModUsed[B_SHIFT] = true ;
			say(MidiCapture::Forget(c) ? "BORRADA|Captura borrada" : "NADA|No había nada que capturar") ;
			if (H) H->SurfDirty() ;
			break ;
		}
		H->SurfCapture() ;
		if (mkMode == M_EDIT) { mkFocusCell = -1 ; mkEditGrab = false ; H->SurfClip(ClipView::SO_UNMARK, 0) ; mkShowScreen() ; }   // (PATTERN: al clip recién capturado, sin marcas)
		break ;
	case B_PERFORM: mkShowView(VT_SONG) ; break ;
	case B_PLUGIN: {
		int owner = p->GetTrackInstrument(c) ;
		if (owner < 0) { say("SIN INST|Esta pista no tiene instrumento") ; break ; }
		VD->currentInstrument_ = owner ;
		mkShowView(VT_INSTRUMENT) ;
		break ;
	}
	case B_FIXEDVEL:
		if (mkDown[B_SHIFT]) { mkSetVel(100, false) ; break ; }
		mkFixedVel = !mkFixedVel ;
		say(mkFixedVel ? "VEL FIJA|Velocity fija: 100" : "VEL GOLPE|Velocity: la fuerza del golpe") ;
		break ;
	case B_NOTEREPEAT: {
		if (mkDown[B_SHIFT]) { mkRepPin = !mkRepPin ; say(mkRepPin ? "NR %s|Note Repeat fijo: %s" : "NR OFF|Note Repeat apagado", mkRateName[mkRepRate]) ; }
		else { mkRepHeld = true ; say("NR %s|Note Repeat: %s (la tira cambia la velocidad)", mkRateName[mkRepRate]) ; }
		// como en el script: si no estás en Kit / Teclado, te lleva (y al soltar, regresa)
		if (mkRepActive() && mkMode != M_KIT && mkMode != M_KEYS && (mkKit(c) || mkMel(c))) {
			mkRepPrev = mkMode ;
			int keepPrev = mkRepPrev ;
			mkSetMode(mkKit(c) ? M_KIT : M_KEYS) ;
			mkRepPrev = keepPrev ;
		}
		if (!mkRepActive() && mkRepPrev >= 0) { int m2 = mkRepPrev ; mkRepPrev = -1 ; mkSetMode(m2) ; }
		mkRepUpdate() ;
		break ;
	}
	case B_AUTO: {   // grabar automatización: lo mismo que Y + Start en el instrumento
		int owner = p->GetTrackInstrument(c) ;
		if (owner < 0 || H->SurfIsAudio(c)) { say("SIN INST|Esta pista no tiene instrumento") ; break ; }
		VD->currentInstrument_ = owner ;
		mkShowView(VT_INSTRUMENT) ;
		H->SurfAutoRec() ;
		break ;
	}
	default: break ;
	}
}

static void mkEncoder(int d) {
	Project *p = P() ;
	int c = mkTrack() ;
	if (H->SurfModal(d > 0 ? 1 : -1, false, false)) return ;   // una ventanita abierta en Chancho: la perilla elige
	if (mkHeaders && !H->SurfHeaders(4)) mkHeaders = false ;   // (la consola ya salió de las cabeceras)
	if (mkHeaders) {   // las cabeceras: de pista en pista (y al '+')
		for (int k = 0; k < (d < 0 ? -d : d); k++) H->SurfHeaders(d > 0 ? 1 : -1) ;
		return ;
	}
	if (mkMode == M_EDIT) {   // PATTERN: de nota en nota (Shift: marcándolas); VOLUME: velocity; NOTE REPEAT: largo; GROUP: rampa
		mkEditConfirm = false ;
		if (mkDown[B_VOLUME]) { mkModUsed[B_VOLUME] = true ; mkEditDo(ClipView::SO_VEL, d * 4) ; return ; }
		if (mkDown[B_NOTEREPEAT]) { mkModUsed[B_NOTEREPEAT] = true ; mkEditDo(ClipView::SO_DIV, d) ; return ; }
		if (mkDown[B_GROUP]) { mkModUsed[B_GROUP] = true ; mkEditDo(ClipView::SO_RAMP, d) ; return ; }
		if (mkDown[B_SHIFT]) { mkModUsed[B_SHIFT] = true ; mkEditDo(ClipView::SO_LEN, d) ; return ; }
		if (mkEditGrab && !mkDown[B_ENCPRESS]) { mkEditDo(ClipView::SO_MOVE, d) ; return ; }   // enganchada: se mueve
		int op = mkDown[B_ENCPRESS] ? ClipView::SO_NEXTMARK : ClipView::SO_NEXT ;   // con el clic sostenido: marcando
		if (mkDown[B_ENCPRESS]) mkEncTurned = true ;
		for (int k = 0; k < (d < 0 ? -d : d); k++) if (mkEditDo(op, d > 0 ? 1 : -1) < 0) break ;
		return ;
	}
	if (mkDown[B_KEYBOARD] && mkDown[B_SHIFT]) {   // Shift + KEYBOARD + perilla: la raíz (y el Teclado se queda)
		if (mkHold.btn == B_KEYBOARD) mkHold.btn = -1 ;
		mkModUsed[B_SHIFT] = true ;
		Variable *v = p->FindVariable(VAR_SCALEROOT) ;
		if (!v) return ;
		int r = ((v->GetInt() + d) % 12 + 12) % 12 ;
		v->SetInt(r) ;
		for (int t = 0; t < SONG_CHANNEL_COUNT; t++) mkKbBase[t] = -1 ;
		static const char *nn[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"} ;
		say("RAIZ %s|Raíz: %s", nn[r]) ;
		return ;
	}
	if (mkDown[B_KEYBOARD] && (mkMode == M_KEYS || mkMode == M_STEP)) {   // KEYBOARD + perilla: la escala
		if (mkHold.btn == B_KEYBOARD) mkHold.btn = -1 ;
		mkModUsed[B_KEYBOARD] = true ;
		Variable *v = p->FindVariable(VAR_SCALE) ;
		if (!v) return ;
		int s = ((v->GetInt() + d) % scaleCount + scaleCount) % scaleCount ;
		v->SetInt(s) ;
		for (int t = 0; t < SONG_CHANNEL_COUNT; t++) mkKbBase[t] = -1 ;
		say("%s|Escala: %s", scaleNames[s]) ;
		return ;
	}
	bool other = mkDown[B_TEMPO] || mkDown[B_SWING] || mkDown[B_VOLUME] ;   // (esos mandan en todos lados)
	// sinte, sampler o MIDI afuera (Teclado; PAD MODE en MIDI): como el Kit,
	// sobre el instrumento: sola, VOL; ◀ el inicio, ▶ el final, PITCH el
	// TRANSP (MIDI: mueve las notas de los pads); en el editor, el parámetro o su valor
	if (!other && mkInParMode(c)) {
		I_Instrument *in = mkInParOwner(c) ;
		mkFine = mkDown[B_SHIFT] ;
		if (mkFine) mkModUsed[B_SHIFT] = true ;
		if (mkDown[B_PITCH]) {
			mkModUsed[B_PITCH] = true ;
			if (in->GetType() != IT_MIDI) { mkInParam(c, &mkPTrDeg, d) ; return ; }
			if (mkMode == M_KIT) {
				mkMidiBase[c] = mkClampI(mkMidiBase[c] + d, 0, 112) ;
				say("DESDE %s|PAD MODE: desde %s", mkNoteName(mkMidiBase[c]).c_str(), mkNoteName(mkMidiBase[c]).c_str()) ;
			} else {
				int nb = mkKbBaseOf(c) + d ;
				if (mkFromDeg(nb) >= 0 && mkFromDeg(nb + mkKeySpan()) >= 0) mkKbBase[c] = nb ;
				say("DESDE %s|Teclado: desde %s", mkNoteName(mkFromDeg(mkKbBase[c])).c_str(), mkNoteName(mkFromDeg(mkKbBase[c])).c_str()) ;
			}
			return ;
		}
		if (mkDown[B_LEFT]) { mkModUsed[B_LEFT] = true ; mkInParam(c, mkParNamed(in, "INICIO", "ATK"), d) ; return ; }
		if (mkDown[B_RIGHT]) {
			mkModUsed[B_RIGHT] = true ;
			const MkPar *m = mkParNamed(in, "LARGO", "REL") ;
			mkInParam(c, m ? m : mkParNamed(in, "DECAY"), d) ;
			return ;
		}
		if (mkEd) {
			std::vector<const MkPar *> l = mkParList(in) ;
			if (l.empty()) return ;
			mkEdParam = mkClampI(mkEdParam, 0, int(l.size()) - 1) ;
			if (mkEdVal) mkInParam(c, l[mkEdParam], d) ;
			else { mkEdParam = mkClampI(mkEdParam + d, 0, int(l.size()) - 1) ; mkKitHist = false ; }
			return ;
		}
		mkInParam(c, mkParNamed(in, "VOL"), d) ;
		return ;
	}
	// Kit, siempre sobre el último pad que tocaste: la perilla sola, su
	// volumen; PITCH + perilla, la afinación; ◀ + perilla, el inicio; ▶ +
	// perilla, el largo; Shift + MUTE + perilla, el grupo de choke; en el
	// editor (clic de la perilla), el parámetro o su valor
	if (!other && mkMode == M_KIT && mkKit(c)) {
		if (mkDown[B_SHIFT] && mkDown[B_MUTE]) {
			mkModUsed[B_MUTE] = mkModUsed[B_SHIFT] = true ;
			mkChokeGrp = mkClampI(mkChokeGrp + d, 1, 4) ;
			return ;
		}
		// (Shift: fino; se aprieta después de ◀ / ▶, porque Shift + ◀ ▶ deshace)
		mkFine = mkDown[B_SHIFT] ;
		if (mkFine) mkModUsed[B_SHIFT] = true ;
		if (mkDown[B_PITCH]) { mkModUsed[B_PITCH] = true ; mkPadParam(c, mkPad[c], 1, d) ; return ; }
		if (mkDown[B_LEFT]) { mkModUsed[B_LEFT] = true ; mkPadParam(c, mkPad[c], 5, d) ; return ; }
		if (mkDown[B_RIGHT]) { mkModUsed[B_RIGHT] = true ; mkPadParam(c, mkPad[c], 6, d) ; return ; }
		if (mkEd) {
			if (mkEdVal) mkPadParam(c, mkPad[c], mkEdParam, d) ;
			else { mkEdParam = mkClampI(mkEdParam + d, 0, 6) ; mkKitHist = false ; }
			return ;
		}
		mkPadParam(c, mkPad[c], 0, d) ;
		return ;
	}
	// sostener una cabecera + perilla, en la Session y la Mixer: el volumen de
	// esa pista (en Kit, Teclado y Pasos queda libre: la velocity, más adelante)
	if (!mkDown[B_SHIFT] && (mkMode == M_CLIPS || mkMode == M_SCENES || mkMode == M_MIXER)) {
		static const int hb[4] = {B_PADMODE, B_KEYBOARD, B_CHORDS, B_STEP} ;
		for (int k = 0; k < 4; k++)
			if (mkDown[hb[k]]) { mkVolStep(mkCol + k, d) ; return ; }
	}
	if (mkHold.btn >= 0) mkHold.used = true ;
	if (mkDown[B_TEMPO]) {
		Variable *v = p->FindVariable(VAR_TEMPO) ;
		int t = v->GetInt() + d * (mkDown[B_SHIFT] ? 10 : 1) ;
		v->SetInt(t < 20 ? 20 : t > 999 ? 999 : t) ;
		say("%d BPM|Tempo: %d", v->GetInt()) ;
		return ;
	}
	if (mkDown[B_SWING]) {
		Variable *v = p->FindVariable(VAR_SWING) ;
		int s = v->GetInt() + d ;
		v->SetInt(s < 50 ? 50 : s > 75 ? 75 : s) ;
		say("SWING %d|Swing: %d", v->GetInt()) ;
		return ;
	}
	if (mkDown[B_VOLUME]) { mkVolStep(c, d) ; return ; }   // el volumen de la pista elegida, de a 1 dB
	int L = mkLayout() ;
	if (L == L_STEP && (!mkHeldSt.empty() || mkStepSelOn)) {   // los pasos elegidos: velocity o nudge (el clic cambia)
		if (mkStepParam == SP_NUDGE) mkStepNudge(d) ;
		else if (mkStepParam == SP_NOTE && mkMel(c)) {   // (Shift: de octava en octava)
			if (mkDown[B_SHIFT]) mkModUsed[B_SHIFT] = true ;
			mkStepNote(mkDown[B_SHIFT] ? d * mkDegOct() : d) ;
		}
		else mkSetVel(d * 4, true) ;
		return ;
	}
	switch (L) {
	case L_CLIPS:   // la perilla: arriba / abajo por las filas (las pistas, con ◀ ▶)
		mkMoveRows(d) ;
		say("F%02X-%02X|Filas %02X a %02X", mkRow, mkRow + 3) ;
		break ;
	case L_SCENES:
		mkMoveRows(d) ;
		say("F%02X-%02X|Filas %02X a %02X", mkRow, mkRow + 3) ;
		break ;
	case L_MIXER:   // la Mixer: el volumen de la pista elegida (o de la cabecera que sostienes: la elige)
		mkVolStep(c, d) ;
		break ;
	case L_KEYS: {
		if (mkDown[B_SHIFT]) break ;
		int n = mkDegOct(), b = mkKbBaseOf(c) + (d > 0 ? n : -n) ;
		if (mkFromDeg(b) >= 0 && mkFromDeg(b + mkKeySpan()) >= 0) mkKbBase[c] = b ;
		say("DESDE %s|Teclado: desde %s", mkNoteName(mkFromDeg(mkKbBase[c])).c_str()) ;
		break ;
	}
	case L_STEP: {
		Clip *clip = mkClip(c) ;
		int pages = clip && clip->pages > 0 ? clip->pages : 1 ;
		int pg = mkPage[c] + (d > 0 ? 1 : -1) ;
		if (pg < 0) pg = 0 ;
		if (pg > pages - 1) pg = pages - 1 ;
		mkPage[c] = pg ;
		mkHeldSt.clear() ;
		mkScreenFocus(c) ;
		say("COMP %d/%d|Compás %d de %d", pg + 1, pages) ;
		break ;
	}
	default: break ;
	}
	if (mkDown[B_SHIFT] && (L == L_SHIFT)) {   // Shift + perilla: en Clips, las filas; en Teclado, la escala
		if (mkMode == M_CLIPS || mkMode == M_SCENES) {   // Shift + perilla: de 4 en 4 filas
			mkMoveRows(d * 4) ;
			say("F%02X-%02X|Filas %02X a %02X", mkRow, mkRow + 3) ;
		} else if (mkMode == M_KEYS) {
			Variable *v = p->FindVariable(VAR_SCALE) ;
			int s = ((v->GetInt() + d) % scaleCount + scaleCount) % scaleCount ;
			v->SetInt(s) ;
			mkKbBase[c] = -1 ;
			say("%s|Escala: %s", scaleNames[s]) ;
		}
	}
}

static void mkStrip(int v) {
	mkStripVal = v ;
	int c = mkTrack() ;
	if (mkLayout() == L_STEP && !mkHeldSt.empty()) {
		if (v > 0) mkSetVel(1 + (v - 1) * 126 / 199, false) ;
		return ;
	}
	if (mkRepActive()) {
		if (v <= 0) return ;
		int r = (v - 1) * 6 / 200 ;
		if (r != mkRepRate) { mkRepRate = r ; say("NR %s|Note Repeat: %s", mkRateName[r]) ; mkRepUpdate() ; }
		return ;
	}
	(void)c ;
	// la palanca (izquierda, X): como un Kaoss, al soltar regresa al centro
	chanchoStick[0] = v <= 0 ? 0.0f : (v - 100.5f) / 99.5f ;
	mkStickShow() ;
}

/************************************************************
 luces
 ************************************************************/
// los 17 colores del Mikro: el más cercano (por tono; sin color: blanco)
static int mkHue(int r, int g, int b) {
	int mx = r > g ? (r > b ? r : b) : (g > b ? g : b) ;
	int mn = r < g ? (r < b ? r : b) : (g < b ? g : b) ;
	if (mx < 16) return 0 ;
	if (mx - mn < mx / 4) return 17 ;   // casi gris: blanco
	float h ;
	float dd = float(mx - mn) ;
	if (mx == r) h = 60.0f * fmodf((g - b) / dd, 6.0f) ;
	else if (mx == g) h = 60.0f * ((b - r) / dd + 2.0f) ;
	else h = 60.0f * ((r - g) / dd + 4.0f) ;
	if (h < 0) h += 360.0f ;
	static const float hues[16] = {0, 22, 33, 45, 58, 80, 120, 150, 180, 200, 230, 255, 270, 290, 310, 335} ;
	int best = 0 ;
	float bd = 999.0f ;
	for (int i = 0; i < 16; i++) {
		float d = fabsf(h - hues[i]) ;
		if (d > 180.0f) d = 360.0f - d ;
		if (d < bd) { bd = d ; best = i ; }
	}
	return best + 1 ;
}
enum { DIM = 0, NORMAL = 2, BRIGHT = 3 } ;
static unsigned char mkPadVal(int color, int lvl) { return color <= 0 ? 0 : (unsigned char)((color << 2) | lvl) ; }
static unsigned char mkTrackPad(int t, int lvl) {
	int tci = P()->GetTrackColor(t) ;
	return mkPadVal(mkHue(TC[tci][0], TC[tci][1], TC[tci][2]), lvl) ;
}
static const int C_RED = 1, C_ORANGE = 2, C_YELLOW = 5, C_GREEN = 7, C_CYAN = 9, C_BLUE = 11, C_WHITE = 17 ;
static void mkPadLed(int idx, unsigned char v) { mkLed[39 + idx] = v ; }

// Kit: el color por el nombre del pad (como el script: "Kick" en rojo); 0 = sin pista
static int mkNameHue(const std::string &name) {
	std::string n ;
	for (size_t i = 0; i < name.size(); i++) n += char(tolower((unsigned char)name[i])) ;
	struct { const char *k ; int c ; } t[] = {
		{"kick", 1}, {"bombo", 1}, {"bd", 1}, {"808", 1},
		{"snare", 4}, {"tarola", 4}, {"caja", 4}, {"sd", 4},
		{"clap", 5}, {"palma", 5},
		{"rim", 2}, {"side", 2},
		{"open", 10}, {"oh", 10},
		{"hat", 9}, {"hh", 9}, {"hihat", 9},
		{"tom", 13},
		{"crash", 11}, {"ride", 11}, {"cym", 11}, {"plato", 11},
		{"perc", 7}, {"conga", 7}, {"bongo", 7}, {"shak", 7}, {"tamb", 7}, {"cow", 7}, {"clav", 7}, {"guiro", 7},
	} ;
	for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
		if (n.find(t[i].k) != std::string::npos) {
			if (t[i].c == 9 && (n.find("open") != std::string::npos || n.find(" o") != std::string::npos)) return 10 ;
			return t[i].c ;
		}
	return 0 ;
}

static void mkLights() {
	Project *p = P() ;
	Player *player = Player::GetInstance() ;
	memset(mkLed, 0, sizeof(mkLed)) ;
	bool blink = H->SurfBlink() ;
	int c = mkTrack() ;
	int L = mkLayout() ;
	// los botones: los modos (el que está, brilla), lo sostenido, transporte
	const unsigned char OFF = 0, BD = 0x7c, BN = 0x7e, BB = 0x7f ;
	mkLed[B_PATTERN] = mkMode == M_EDIT ? BB : BD ;
	mkLed[B_SCENE] = mkMode == M_CLIPS || mkMode == M_SCENES ? BB : BD ;
	mkLed[B_VOLUME] = mkMode == M_MIXER ? BB : BD ;
	mkLed[B_GROUP] = mkMode == M_EDIT ? BD : OFF ;   // (en PATTERN: GROUP + perilla, la rampa)
	{   // las cabeceras (PAD MODE, KEYBOARD, CHORDS, STEP): apagadas; con Shift,
		// los modos que sirven para la pista elegida: un kit, PAD MODE y STEP;
		// un instrumento con notas, todos menos PAD MODE; una pista que solo
		// manda MIDI afuera, todos; una de audio, ninguno. El que está, brilla más
		static const int hb[4] = {B_PADMODE, B_KEYBOARD, B_CHORDS, B_STEP} ;
		// (en Kit, Teclado y Pasos se quedan encendidos sin Shift: ahí son los modos)
		bool show = mkDown[B_SHIFT] || mkMode == M_KIT || mkMode == M_KEYS || mkMode == M_STEP ;
		for (int k = 0; k < 4; k++)
			mkLed[hb[k]] = !show || !mkModeOk(k, c) ? 0 : (mkModeOf(hb[k]) == mkMode ? BB : BN) ;
	}
	int holdBtns[] = {B_SHIFT, B_EVENTS, B_SELECT, B_SOLO, B_MUTE, B_ERASE, B_DUPLICATE, B_STOP, B_TEMPO, B_SWING} ;
	for (size_t i = 0; i < sizeof(holdBtns) / sizeof(int); i++) mkLed[holdBtns[i]] = mkDown[holdBtns[i]] ? BB : BD ;
	mkLed[B_PLAY] = player->IsRunning() ? BB : BD ;
	mkLed[B_RESTART] = BD ;
	{
		int rs = MidiCapture::RecState() ;
		mkLed[B_REC] = rs == 2 ? BB : rs == 1 ? (blink ? BB : BD) : BD ;
	}
	mkLed[B_TAP] = BD ;
	mkLed[B_FOLLOW] = mkFollow ? BN : BD ;
	mkLed[B_NOTES] = MidiCapture::LastNoteMs() ? BB : BD ;
	mkLed[B_NOTEREPEAT] = mkRepPin ? (blink ? BB : BN) : mkRepHeld ? BB : BD ;
	mkLed[B_FIXEDVEL] = mkFixedVel ? BB : BD ;
	{
		int ar = player->AutoRecState() ;
		mkLed[B_AUTO] = ar == 2 ? BB : ar == 1 ? (blink ? BB : BD) : BD ;
	}
	mkLed[B_PERFORM] = mkLed[B_PLUGIN] = BD ;
	mkLed[B_LEFT] = mkLed[B_RIGHT] = BD ;
	if (mkMode == M_CLIPS || mkMode == M_SCENES || mkMode == M_MIXER) {   // se encienden si el cuadro se puede mover para ese lado
		mkLed[B_LEFT] = mkCol > 0 ? BB : BD ;
		mkLed[B_RIGHT] = mkCol < mkColMax() ? BB : BD ;
	}
	(void)OFF ;
	// los pads
	switch (L) {
	case L_EDIT: {   // por grupos: deshacer (blanco), cuantizar (verde), nudge (azul), borrar (rojo), copiar (cian), transponer (amarillo / naranja)
		static const int col[17] = {0, C_WHITE, C_WHITE, 0, 0, C_GREEN, C_GREEN, C_BLUE, C_BLUE, C_RED, C_RED, C_CYAN, C_CYAN, C_YELLOW, C_YELLOW, C_ORANGE, C_ORANGE} ;
		int hasAuto = H->SurfClip(ClipView::SO_HASAUTO, 0) ;
		for (int n = 1; n <= 16; n++) {
			int idx = (3 - (n - 1) / 4) * 4 + (n - 1) % 4 ;
			int cc = col[n] ;
			if (n == 10 && hasAuto <= 0) cc = 0 ;   // Clear Auto: solo si hay automatización
			mkPadLed(idx, mkPadVal(cc, mkPadHeld[idx] ? BRIGHT : NORMAL)) ;
		}
		break ;
	}
	case L_SHIFT: {
		static const int col[17] = {0, C_WHITE, C_WHITE, 0, 0, 10, 10, 10, 10, C_RED, C_ORANGE, 10, 10, C_GREEN, C_GREEN, C_GREEN, C_GREEN} ;
		for (int n = 1; n <= 16; n++) {
			int idx = (3 - (n - 1) / 4) * 4 + (n - 1) % 4 ;
			int cc = col[n] ;
			if (n == 12 && !mkCopied) cc = 0 ;
			int lv = NORMAL ;
			if (n == 1 || n == 2) lv = H->SurfCanUndo(n == 2) ? BRIGHT : DIM ;   // brillan solo si se puede
			mkPadLed(idx, mkPadVal(cc, lv)) ;
		}
		break ;
	}
	case L_TRACKS:
		for (int t = 0; t < SONG_CHANNEL_COUNT && t < 16; t++) {
			if (!p->TrackExists(t)) {   // con Shift: dónde cabe una pista nueva
				if (mkDown[B_SHIFT]) mkPadLed((3 - t / 4) * 4 + t % 4, mkPadVal(C_WHITE, blink ? NORMAL : DIM)) ;
				continue ;
			}
			int idx = (3 - t / 4) * 4 + t % 4 ;
			unsigned char v = mkTrackPad(t, t == c ? BRIGHT : DIM) ;
			if (player->IsChannelMuted(t)) v = mkPadVal(C_WHITE, DIM) ;
			if (mkDown[B_SOLO] && H->SurfSoloed(t)) v = mkPadVal(C_BLUE, BRIGHT) ;
			if (mkDown[B_SELECT] && H->SurfArmed(t)) v = mkPadVal(C_RED, BRIGHT) ;
			if (mkDown[B_STOP] && player->IsRunning() && player->IsChannelPlaying(t)) v = mkPadVal(C_RED, blink ? BRIGHT : NORMAL) ;
			mkPadLed(idx, v) ;
		}
		break ;
	case L_CLIPS: case L_SCENES: {
		int recCh = -1, recRow = -1 ;
		int recState = MidiCapture::RecState(&recCh, &recRow) ;
		for (int r = 0; r < 4; r++)
			for (int k = 0; k < 4; k++) {
				int t = mkCol + k, row = mkRow + r ;
				if (L == L_SCENES && k == 0) {   // Escenas: la columna de la izquierda lanza la fila completa
					if (row >= SONG_ROW_COUNT) continue ;
					bool has = false, play = false ;
					for (int u = 0; u < SONG_CHANNEL_COUNT; u++) {
						if (!p->TrackExists(u)) continue ;
						if (VD->song_->data_[u + SONG_CHANNEL_COUNT * row] != 0xFF) has = true ;
						if (player->IsRunning() && player->IsChannelPlaying(u) && VD->songPlayPos_[u] == row && VD->currentPlayChain_[u] != 0xFF) play = true ;
					}
					mkPadLed(r * 4, mkPadVal(C_GREEN, play ? (blink ? BRIGHT : NORMAL) : has ? NORMAL : DIM)) ;   // (las escenas, en verde; la que suena parpadea)
					continue ;
				}
				if (t >= SONG_CHANNEL_COUNT || row >= SONG_ROW_COUNT || !p->TrackExists(t)) continue ;
				unsigned char d = VD->song_->data_[t + SONG_CHANNEL_COUNT * row] ;
				bool playing = player->IsRunning() && player->IsChannelPlaying(t) && VD->currentPlayChain_[t] != 0xFF && VD->songPlayPos_[t] == row ;
				QueueingMode q = player->GetQueueingMode(t) ;
				bool queued = player->IsRunning() && q != QM_NONE && player->GetQueuePosition(t) == row && q != QM_PHRASESTOP && q != QM_CHAINSTOP ;
				// la pista en mute (o callada por el solo de otra): al mínimo; en
				// solo: brillante, y sus celdas vacías también en su color
				bool muted = player->IsChannelMuted(t), solo = H->SurfSoloed(t) ;
				int lvl = solo ? BRIGHT : muted ? DIM : NORMAL ;
				unsigned char v = 0 ;
				if (d != 0xFF) v = H->SurfCellOff(t, d) ? mkPadVal(C_WHITE, DIM) : mkTrackPad(t, lvl) ;
				else if (H->SurfArmed(t)) v = mkPadVal(C_RED, DIM) ;
				else if (solo) v = mkTrackPad(t, DIM) ;
				if (playing) v = mkPadVal(C_GREEN, muted ? DIM : BRIGHT) ;
				else if (queued) v = blink ? mkPadVal(C_GREEN, BRIGHT) : v ;
				if (recState && t == recCh && row == recRow) v = (recState == 2 || blink) ? mkPadVal(C_RED, BRIGHT) : mkPadVal(C_RED, DIM) ;
				if (mkDupSrc == t + SONG_CHANNEL_COUNT * row) v = blink ? mkPadVal(C_WHITE, BRIGHT) : mkPadVal(C_WHITE, DIM) ;
				mkPadLed(r * 4 + k, v) ;
			}
		break ;
	}
	case L_MIXER:
		for (int k = 0; k < 4; k++) {
			int t = mkCol + k ;
			if (t >= SONG_CHANNEL_COUNT || !p->TrackExists(t)) continue ;
			int lv = mkLevel(t) ;
			int lvl = H->SurfSoloed(t) ? BRIGHT : player->IsChannelMuted(t) ? DIM : NORMAL ;   // (como en la Session)
			for (int l = 1; l <= lv; l++) mkPadLed((4 - l) * 4 + k, mkTrackPad(t, lvl)) ;
		}
		break ;
	case L_KIT: {
		SampleInstrument *kit = mkKit(c) ;
		if (!kit && mkMidiOut(c)) {   // MIDI afuera: las 16 notas (los C un poco más), la última en blanco
			unsigned char mid ;
			Clip *mclip = mkClip(c, &mid) ;
			int mplay = mclip ? mkPlayStep(c, mid) : -1 ;
			for (int pd = 0; pd < 16; pd++) {
				int idx = (3 - pd / 4) * 4 + pd % 4, note = mkMidiBase[c] + pd ;
				if (note > 127) { mkPadLed(idx, 0) ; continue ; }
				unsigned char v = mkTrackPad(c, note % 12 == 0 ? NORMAL : DIM) ;
				bool hit = false ;
				if (mclip && mplay >= 0)
					for (size_t i = 0; i < mclip->notes.size() && !hit; i++)
						hit = mclip->notes[i].start == mplay && mclip->notes[i].pitch == note && !mclip->notes[i].off ;
				if (hit) v = mkPadVal(C_YELLOW, BRIGHT) ;
				if (note == mkNote[c]) v = hit ? mkPadVal(C_GREEN, BRIGHT) : mkPadVal(C_WHITE, BRIGHT) ;
				mkPadLed(idx, v) ;
			}
			break ;
		}
		if (!kit) break ;
		int base = kit->KitBase() ;
		unsigned char id ;
		Clip *clip = mkClip(c, &id) ;
		int play = clip ? mkPlayStep(c, id) : -1 ;
		for (int pd = 0; pd < 16; pd++) {
			int idx = (3 - pd / 4) * 4 + pd % 4 ;
			bool has = kit->KitHasPad(base + pd) ;
			bool hit = false ;
			if (clip && play >= 0)
				for (size_t i = 0; i < clip->notes.size() && !hit; i++)
					hit = clip->notes[i].start == play && clip->notes[i].pitch == base + pd && !clip->notes[i].off ;
			int nh = mkNameColors && has ? mkNameHue(kit->PadName(base + pd)) : 0 ;
			// como las pistas en la Session: en mute al mínimo, en solo brillante
			bool muted = kit->KitPadMuted(base + pd), solo = kit->kitSolo_ == base + pd ;
			int lvl = solo ? BRIGHT : muted ? DIM : NORMAL ;
			unsigned char v = has ? (nh ? mkPadVal(nh, lvl) : mkTrackPad(c, lvl)) : 0 ;
			if (muted) {}
			else if (mkPadHeld[idx]) v = nh ? mkPadVal(nh, BRIGHT) : mkTrackPad(c, BRIGHT) ;
			else if (hit) v = mkPadVal(C_YELLOW, BRIGHT) ;   // (lo que suena del clip, en amarillo, como el script)
			if (pd == mkPad[c]) v = muted ? mkPadVal(C_WHITE, DIM) : hit ? mkPadVal(C_GREEN, BRIGHT) : mkPadVal(C_WHITE, BRIGHT) ;
			if (mkDown[B_SHIFT] && mkDown[B_MUTE] && has) {   // choke: el grupo elegido, cian; otro grupo, cian tenue; sin grupo, blanco tenue
				int ch = kit->GetPad(base + pd).choke ;
				v = ch == mkChokeGrp ? mkPadVal(C_CYAN, BRIGHT) : ch ? mkPadVal(C_CYAN, DIM) : mkPadVal(C_WHITE, DIM) ;
			}
			mkPadLed(idx, v) ;
		}
		break ;
	}
	case L_KEYS: {
		int root = ((p->GetScaleRoot() % 12) + 12) % 12 ;
		unsigned char kid ;
		Clip *kclip = mkClip(c, &kid) ;
		int kplay = kclip ? mkPlayStep(c, kid) : -1 ;
		bool held[128] = {false} ;   // las notas que estás apretando (como el Push: en todos los pads donde están, verdes)
		for (int n = 1; n <= 16; n++) {
			int hp = mkKeyPitch(c, n) ;
			if (hp >= 0 && mkPadHeld[(3 - (n - 1) / 4) * 4 + (n - 1) % 4]) held[hp] = true ;
		}
		for (int n = 1; n <= 16; n++) {
			int idx = (3 - (n - 1) / 4) * 4 + (n - 1) % 4 ;
			int pitch = mkKeyPitch(c, n) ;
			if (pitch < 0) continue ;
			bool isRoot = ((pitch - root) % 12 + 12) % 12 == 0 ;
			// la fundamental del color de la pista; las demás, blancas
			unsigned char v = isRoot ? mkTrackPad(c, NORMAL) : mkPadVal(C_WHITE, DIM) ;
			bool sounding = false ;   // una nota del clip que está sonando
			if (kclip && kplay >= 0)
				for (size_t i = 0; i < kclip->notes.size() && !sounding; i++) {
					const ClipNote &x = kclip->notes[i] ;
					sounding = x.pitch == pitch && !x.off && kplay >= x.start && kplay < x.start + (x.len > 0 ? x.len : 1) ;
				}
			if (sounding) v = mkPadVal(C_YELLOW, BRIGHT) ;
			// la última nota que tocaste (o la que aprietas): su mismo color, brillante (sonando en el clip: verde)
			bool last = pitch == mkNote[c] && !mkKit(c) ;
			if (last) v = sounding ? mkPadVal(C_GREEN, BRIGHT) : isRoot ? mkTrackPad(c, BRIGHT) : mkPadVal(C_WHITE, BRIGHT) ;
			if (held[pitch]) v = mkPadVal(C_GREEN, BRIGHT) ;
			mkPadLed(idx, v) ;
		}
		break ;
	}
	case L_STEP: {
		if (!mkKit(c) && !mkMel(c)) break ;
		unsigned char id ;
		Clip *clip = mkClip(c, &id) ;
		int pages = clip ? clip->pages : 1 ;
		if (mkPage[c] >= (pages > 0 ? pages : 1)) mkPage[c] = 0 ;
		int play = clip ? mkPlayStep(c, id) : -1 ;
		int pitch = mkStepPitch(c) ;
		bool mel = mkMel(c) != 0 ;
		if (mel) {   // melódico: todos los pasos con nota (los elegidos, brillantes); lo que sigue sonando, tenue del color de la pista
			for (int i = 0; i < 16; i++) {
				int st = mkPage[c] * 16 + i ;
				bool any = false, on = false, cov = false, sel = false ;
				if (clip)
					for (size_t k = 0; k < clip->notes.size(); k++) {
						const ClipNote &n = clip->notes[k] ;
						if (n.start == st) { any = true ; if (!n.off) on = true ; }
						else if (st > n.start && st < n.start + n.len && !n.off) cov = true ;
					}
				const std::vector<MkStep> &sl = !mkHeldSt.empty() ? mkHeldSt : mkStepSel ;
				if (!mkHeldSt.empty() || mkStepSelOn)
					for (size_t k = 0; k < sl.size(); k++) if (sl[k].step == st) sel = true ;
				unsigned char v = 0 ;
				if (any) v = !on ? mkTrackPad(c, DIM) : mkPadVal(C_WHITE, sel ? BRIGHT : DIM) ;
				else if (cov) v = mkTrackPad(c, DIM) ;
				if (st == play) v = (on || cov) ? mkPadVal(C_GREEN, BRIGHT) : mkPadVal(C_GREEN, DIM) ;
				mkPadLed(i, v) ;
			}
			break ;
		}
		for (int i = 0; i < 16; i++) {
			int st = mkPage[c] * 16 + i ;
			int ni = mkFindNote(clip, st, pitch), ci = (ni < 0 && mel) ? mkCoverNote(clip, st, pitch) : ni ;
			unsigned char v = 0 ;
			if (ni >= 0) v = clip->notes[ni].off ? mkPadVal(C_WHITE, DIM) : mkPadVal(C_WHITE, clip->notes[ni].vel > 80 ? BRIGHT : NORMAL) ;
			else if (ci >= 0) v = clip->notes[ci].off ? 0 : mkTrackPad(c, DIM) ;   // sigue sonando
			if (st == play) v = (ci >= 0 && !clip->notes[ci].off) ? mkPadVal(C_GREEN, BRIGHT) : mkPadVal(C_GREEN, DIM) ;
			mkPadLed(i, v) ;
		}
		break ;
	}
	case L_BARS: {
		unsigned char id ;
		Clip *clip = mkClip(c, &id) ;
		int pages = clip ? clip->pages : 0 ;
		int play = clip ? mkPlayStep(c, id) : -1 ;
		int ls = 0, le = pages - 1 ;
		if (clip && clip->loopStart >= 0) { ls = clip->loopStart ; le = clip->loopEnd ; }
		// el que ves, brillante; los del loop (lo que suena), normal; los demás del clip, tenues; el que suena, verde
		int cur = mkMode == M_EDIT ? H->SurfClip(ClipView::SO_PAGE_NOW, 0) : mkPage[c] ;
		for (int b = 0; b < 16; b++) {
			unsigned char v = 0 ;
			if (play >= 0 && play / 16 == b) v = mkPadVal(C_GREEN, BRIGHT) ;
			else if (b < pages) v = mkPadVal(C_WHITE, b == cur ? BRIGHT : (b >= ls && b <= le) ? NORMAL : DIM) ;
			mkPadLed(b, v) ;
		}
		break ;
	}
	}
	// la tira: la palanca (desde el centro), la velocidad del repeat o la velocity
	if (mkRepActive() && !(L == L_STEP && !mkHeldSt.empty())) {
		for (int i = 0; i < 25; i++) mkLed[55 + i] = (i * 6 / 25 == mkRepRate) ? BB : BD ;
	} else if (L == L_STEP && !mkHeldSt.empty()) {
		Clip *clip = mkClip(c) ;
		int ni = clip ? mkFindNote(clip, mkHeldSt.back().step, mkHeldSt.back().pitch) : -1 ;
		int vel = ni >= 0 ? clip->notes[ni].vel : 0 ;
		int n = vel * 25 / 127 ;
		for (int i = 0; i < 25; i++) mkLed[55 + i] = i < n ? BN : 0 ;
	} else {
		float x = chanchoStick[0] ;
		int pos = int((x + 1.0f) * 12.0f + 0.5f), mid = 12 ;
		for (int i = 0; i < 25; i++) {
			bool on = (i >= mid && i <= pos) || (i <= mid && i >= pos) ;
			mkLed[55 + i] = i == mid ? BD : on ? BN : 0 ;
		}
	}
	if (!mkLedValid || memcmp(mkLed, mkLedSent, sizeof(mkLed))) {
		unsigned char rep[81] ;
		rep[0] = 0x80 ;
		memcpy(rep + 1, mkLed, 80) ;
		mkSendLed(rep) ;
		memcpy(mkLedSent, mkLed, sizeof(mkLed)) ;
		mkLedValid = true ;
	}
}

/************************************************************
 la pantallita (128 x 32): la letra de Chancho (8 x 8) al doble, 2 renglones de 8
 ************************************************************/
static void mkPix(int x, int y, bool on) {
	if (x < 0 || x >= 128 || y < 0 || y >= 32) return ;
	unsigned char &b = mkScr[(y / 8) * 128 + x] ;
	if (on) b &= ~(1 << (y % 8)) ;
	else b |= (1 << (y % 8)) ;
}
// sin acentos (la letra tiene 128): á -> a, ñ -> n, ◀ -> <, ▶ -> >
static std::string mkAscii(const std::string &s) {
	std::string o ;
	for (size_t i = 0; i < s.size();) {
		unsigned char ch = s[i] ;
		if (ch < 0x80) { o += char(ch) ; i++ ; continue ; }
		unsigned cp = 0 ;
		int n = 0 ;
		if ((ch & 0xE0) == 0xC0) { cp = ch & 0x1F ; n = 1 ; }
		else if ((ch & 0xF0) == 0xE0) { cp = ch & 0x0F ; n = 2 ; }
		else if ((ch & 0xF8) == 0xF0) { cp = ch & 0x07 ; n = 3 ; }
		i++ ;
		for (int k = 0; k < n && i < s.size(); k++, i++) cp = (cp << 6) | (s[i] & 0x3F) ;
		switch (cp) {
		case 0xE1: case 0xC1: o += cp == 0xE1 ? 'a' : 'A' ; break ;
		case 0xE9: case 0xC9: o += cp == 0xE9 ? 'e' : 'E' ; break ;
		case 0xED: case 0xCD: o += cp == 0xED ? 'i' : 'I' ; break ;
		case 0xF3: case 0xD3: o += cp == 0xF3 ? 'o' : 'O' ; break ;
		case 0xFA: case 0xDA: case 0xFC: case 0xDC: o += (cp == 0xFA || cp == 0xFC) ? 'u' : 'U' ; break ;
		case 0xF1: o += 'n' ; break ;
		case 0xD1: o += 'N' ; break ;
		case 0x25C0: o += '<' ; break ;
		case 0x25B6: o += '>' ; break ;
		case 0xB7: o += '.' ; break ;
		case 0x2192: o += '>' ; break ;
		case 0xBF: case 0xA1: break ;
		default: o += '?' ; break ;
		}
	}
	return o ;
}

// al doble (16 x 16 cada letra): 8 letras por renglón, 2 renglones
static void mkBigText(int row, const std::string &s, bool inv) {
	std::string a = mkAscii(s) ;
	for (int y = 0; y < 16; y++) for (int x = 0; x < 128; x++) mkPix(x, row * 16 + y, inv) ;
	for (size_t i = 0; i < a.size() && i < 8; i++) {
		int ch = (unsigned char)a[i] ;
		if (ch >= 128) ch = '?' ;
		for (int y = 0; y < 16; y++)
			for (int x = 0; x < 16; x++) {
				bool ink = font[ch * 8 + x / 2 + (y / 2) * FONT_WIDTH] == 0 ;
				mkPix(int(i) * 16 + x, row * 16 + y, inv ? !ink : ink) ;
			}
	}
}
// Kit: el choke, lo que acaba de cambiar o el editor, en grande (true: ya se dibujó)
static bool mkBigScreen() {
	if (mkStickUntil && System::GetInstance()->GetClock() < mkStickUntil) {   // la tira: qué mueve y cómo va
		mkBigText(0, mkStickA, true) ;
		mkBigText(1, mkStickB, false) ;
		return true ;
	}
	mkStickUntil = 0 ;
	if (mkMode == M_STEP && mkStepSelOn) {   // los pasos elegidos: VEL o NUDGE, en grande
		Clip *clip = mkClip(mkTrack()) ;
		std::vector<int> t = mkTargets(clip) ;
		if (t.empty()) { mkStepSelOn = false ; return false ; }
		const ClipNote &n = clip->notes[t[0]] ;
		char v[16] ;
		if (mkStepParam == SP_NOTE) snprintf(v, sizeof(v), "%s", mkNoteName(n.pitch).c_str()) ;
		else if (mkStepParam == SP_VEL) snprintf(v, sizeof(v), "%d", n.vel) ;
		else if (n.tick == 0) snprintf(v, sizeof(v), "0") ;
		else snprintf(v, sizeof(v), "+%d/24", n.tick) ;
		mkBigText(0, mkStepParam == SP_NOTE ? "NOTA" : mkStepParam == SP_VEL ? "VEL" : "NUDGE", true) ;
		mkBigText(1, v, false) ;
		return true ;
	}
	if (mkInParMode(mkTrack())) {   // sinte, sampler, MIDI: lo que cambió o el editor
		if (mkBigUntil && System::GetInstance()->GetClock() < mkBigUntil) {
			mkBigText(0, mkBigA, !mkEd || !mkEdVal) ;
			mkBigText(1, mkBigB, mkEd && mkEdVal) ;
			return true ;
		}
		mkBigUntil = 0 ;
		if (!mkEd) return false ;
		I_Instrument *in = mkInParOwner(mkTrack()) ;
		std::vector<const MkPar *> l = mkParList(in) ;
		if (l.empty()) return false ;
		mkEdParam = mkClampI(mkEdParam, 0, int(l.size()) - 1) ;
		mkBigText(0, l[mkEdParam]->name, !mkEdVal) ;
		mkBigText(1, mkParValue(in, l[mkEdParam]), mkEdVal) ;
		return true ;
	}
	if (mkMode != M_KIT && mkMode != M_STEP) return false ;
	if (mkMode == M_STEP) {   // (en Pasos solo el destello: qué pad se secuencia)
		if (mkBigUntil && System::GetInstance()->GetClock() < mkBigUntil) {
			mkBigText(0, mkBigA, true) ;
			mkBigText(1, mkBigB, false) ;
			return true ;
		}
		mkBigUntil = 0 ;
		return false ;
	}
	if (!mkKit(mkTrack())) return false ;
	if (mkDown[B_SHIFT] && mkDown[B_MUTE]) {
		char t[16] ;
		snprintf(t, sizeof(t), "GRUPO %d", mkChokeGrp) ;
		mkBigText(0, "CHOKE", true) ;
		mkBigText(1, t, false) ;
		return true ;
	}
	if (mkBigUntil && System::GetInstance()->GetClock() < mkBigUntil) {
		mkBigText(0, mkBigA, !mkEd || !mkEdVal) ;
		mkBigText(1, mkBigB, mkEd && mkEdVal) ;
		return true ;
	}
	mkBigUntil = 0 ;
	if (!mkEd) return false ;
	SampleInstrument *kit = mkKit(mkTrack()) ;
	PadParams pp = kit->GetPad(kit->KitBase() + mkPad[mkTrack()]) ;
	mkBigText(0, mkEdNames[mkEdParam], !mkEdVal) ;
	mkBigText(1, mkEdValue(pp, mkEdParam), mkEdVal) ;
	return true ;
}

static std::string mkUpper(std::string s) {
	for (size_t i = 0; i < s.size(); i++) s[i] = toupper((unsigned char)s[i]) ;
	return s ;
}
// la pantallita, toda en grande (8 letras por renglón): arriba (invertido)
// el modo; abajo dónde estás, o lo último que se hizo con una función
// (corre si no cabe)
static void mkScreenDraw() {
	Player *player = Player::GetInstance() ;
	int c = mkTrack() ;
	int L = mkLayout() ;
	char b[64] ;
	std::string title ;
	switch (L) {
	case L_SHIFT: title = "EDITAR" ; break ;
	case L_EDIT: title = mkEditConfirm ? "BORRAR?" : mkEditGrab ? "MOVER" : "PATTERN" ; break ;
	case L_BARS: title = "COMPAS" ; break ;
	case L_TRACKS:
		title = mkDown[B_MUTE] ? "MUTE" : mkDown[B_SOLO] ? "SOLO" : mkDown[B_SELECT] ? "ARMAR" : mkDown[B_STOP] ? "STOP" : "PISTAS" ;
		break ;
	case L_CLIPS: if (mkHeaders) { title = "PISTAS" ; break ; }
		title = mkDown[B_ERASE] ? "CORTAR" : mkDown[B_DUPLICATE] ? "DUPLICA" : mkDown[B_SELECT] ? "ELEGIR" : mkDown[B_MUTE] ? "MUTE" : mkDown[B_SOLO] ? "SOLO" : "SESSION" ; break ;
	case L_SCENES: title = "ESCENAS" ; break ;
	case L_KIT: title = mkPeek ? "ELEGIR" : (!mkKit(c) && mkMidiOut(c)) ? "PADS" : "KIT" ; break ;
	case L_KEYS: title = "TECLADO" ; break ;
	case L_STEP: title = "PASOS" ; break ;
	default: title = "MIXER" ; break ;
	}
	{   // a la derecha: > si suena, R si graba
		int rs = MidiCapture::RecState() ;
		const char *st = rs ? "R" : player->IsRunning() ? ">" : "" ;
		if (*st) { title = title.substr(0, 6) ; title.resize(7, ' ') ; title += st ; }
	}
	mkBigText(0, title, true) ;
	// abajo: lo último que se hizo (unos segundos; si no cabe, corre)
	unsigned long now = System::GetInstance()->GetClock() ;
	std::string m = mkUpper(mkAscii(mkMsg)) ;
	int extra = int(m.size()) - 8 ;
	unsigned long dur = 1500 + (extra > 0 ? extra * 150 + 800 : 0) ;
	if (!m.empty() && now - mkMsgT < dur) {
		if (extra > 0) {
			int sh = now - mkMsgT < 800 ? 0 : int((now - mkMsgT - 800) / 150) ;
			if (sh > extra) sh = extra ;
			m = m.substr(sh, 8) ;
		}
		mkBigText(1, m, false) ;
		return ;
	}
	if (mkRepActive()) { snprintf(b, sizeof(b), "NR %s", mkRateName[mkRepRate]) ; mkBigText(1, b, false) ; return ; }
	// si no: dónde estás
	b[0] = 0 ;
	switch (L) {
	case L_CLIPS:
		if (mkHeaders) {   // la pista donde está el cursor de las cabeceras, o el '+'
			int x = VD->songX_ ;
			if (P()->TrackExists(x)) snprintf(b, sizeof(b), "%d %s", x + 1, P()->GetTrackName(x)) ;
			else snprintf(b, sizeof(b), "+ NUEVA") ;
			break ;
		}
		snprintf(b, sizeof(b), "P%d-%d F%02X", mkCol + 1, mkCol + 4, mkRow) ;
		break ;
	case L_SCENES: snprintf(b, sizeof(b), "F%02X-%02X", mkRow, mkRow + 3) ; break ;
	case L_MIXER: snprintf(b, sizeof(b), "P%d-%d", mkCol + 1, mkCol + 4) ; break ;
	case L_KIT: case L_TRACKS:   // la pista (PAD MODE en MIDI: el canal y la nota)
		if (L == L_KIT && !mkKit(c) && mkMidiOut(c)) {
			Variable *ch = mkMel(c)->FindVariable(MIP_CHANNEL) ;
			int nt = mkNote[c] >= 0 ? mkNote[c] : mkMidiBase[c] ;
			snprintf(b, sizeof(b), "CH%d %s", ch ? ch->GetInt() + 1 : 1, mkNoteName(nt).c_str()) ;
			break ;
		}
		if (P()->TrackExists(c)) snprintf(b, sizeof(b), "%d %s", c + 1, P()->GetTrackName(c)) ;
		break ;
	case L_STEP: case L_BARS: {   // el pad o la nota, y el compás
		Clip *clip = mkClip(c) ;
		int pages = clip && clip->pages > 0 ? clip->pages : 1 ;
		std::string what ;
		if (SampleInstrument *kit = mkKit(c)) {
			what = kit->PadName(kit->KitBase() + mkPad[c]) ;
			if (what.empty()) { char t[16] ; snprintf(t, sizeof(t), "PAD%d", mkPad[c] + 1) ; what = t ; }
		} else if (mkMel(c)) what = mkNoteName(mkMelNote(c)) ;
		char pg[32] ;
		snprintf(pg, sizeof(pg), " %d/%d", mkPage[c] + 1, pages) ;
		int room = 8 - int(strlen(pg)) ;
		if (int(what.size()) > room) what = what.substr(0, room) ;
		snprintf(b, sizeof(b), "%s%s", what.c_str(), pg) ;
		break ;
	}
	case L_KEYS:   // la última nota (MIDI: con su canal); sin tocar aún: desde dónde empieza
		if (mkMidiOut(c)) {
			Variable *ch = mkMel(c)->FindVariable(MIP_CHANNEL) ;
			int nt = mkNote[c] >= 0 ? mkNote[c] : mkFromDeg(mkKbBaseOf(c)) ;
			snprintf(b, sizeof(b), "CH%d %s", ch ? ch->GetInt() + 1 : 1, mkNoteName(nt).c_str()) ;
		} else if (mkMel(c) && mkNote[c] >= 0) snprintf(b, sizeof(b), "%s", mkNoteName(mkNote[c]).c_str()) ;
		else if (mkKit(c) || mkMel(c)) snprintf(b, sizeof(b), "DESDE %s", mkNoteName(mkFromDeg(mkKbBaseOf(c))).c_str()) ;
		break ;
	case L_SHIFT: snprintf(b, sizeof(b), "1 DESHAC") ; break ;
	case L_EDIT: {   // cuántas marcadas, o la nota del cursor y el compás
		if (mkEditConfirm) { snprintf(b, sizeof(b), "CLIC: SI") ; break ; }
		int cnt = H->SurfClip(ClipView::SO_COUNT, 0) ;
		if (cnt < 0) { snprintf(b, sizeof(b), "SIN CLIP") ; break ; }
		if (cnt > 0) { snprintf(b, sizeof(b), "%d NOTA%s", cnt, cnt == 1 ? "" : "S") ; break ; }
		int pg = H->SurfClip(ClipView::SO_PAGE_NOW, 0), pgs = H->SurfClip(ClipView::SO_PAGES, 0) ;
		int pitch = H->SurfClip(ClipView::SO_CURPITCH, 0) ;
		if (pitch == -2) { snprintf(b, sizeof(b), "NADA SEL") ; break ; }   // (el círculo: lo que edites va a todo el clip)
		std::string nm ;
		if (pitch >= 0) {
			SampleInstrument *kit = mkKit(c) ;
			nm = kit ? kit->PadName(pitch) : mkNoteName(pitch) ;
		}
		char pgt[32] ;
		snprintf(pgt, sizeof(pgt), " %d/%d", pg + 1, pgs > 0 ? pgs : 1) ;
		int room = 8 - int(strlen(pgt)) ;
		if (nm.empty()) nm = "COMP" ;
		if (int(nm.size()) > room) nm = nm.substr(0, room) ;
		snprintf(b, sizeof(b), "%s%s", nm.c_str(), pgt) ;
		break ;
	}
	default: break ;
	}
	mkBigText(1, mkUpper(b), false) ;
}

static void mkScreen() {
	memset(mkScr, 0xFF, sizeof(mkScr)) ;
	if (!mkBigScreen()) mkScreenDraw() ;
	if (!mkScrValid || memcmp(mkScr, mkScrSent, sizeof(mkScr))) {
		static const unsigned char hi[9] = {0xE0, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x02, 0x00} ;
		static const unsigned char lo[9] = {0xE0, 0x00, 0x00, 0x02, 0x00, 0x80, 0x00, 0x02, 0x00} ;
		unsigned char a[9 + 256], b2[9 + 256] ;
		memcpy(a, hi, 9) ;
		memcpy(a + 9, mkScr, 256) ;
		memcpy(b2, lo, 9) ;
		memcpy(b2 + 9, mkScr + 256, 256) ;
		mkSendScreen(a, b2) ;
		memcpy(mkScrSent, mkScr, sizeof(mkScr)) ;
		mkScrValid = true ;
	}
}

// lo que el hilo puede tocar solo: Kit y Teclado, sin nada sostenido
static void mkFastUpdate() {
	MkFast f[16] ;
	memset(f, 0, sizeof(f)) ;
	if (mkConn && VD && VD->project_) {
		int c = mkTrack() ;
		int L = mkLayout() ;
		if (L == L_KIT && !mkKit(c) && mkMidiOut(c) && !mkPeek) {
			for (int pd = 0; pd < 16; pd++) {
				if (mkMidiBase[c] + pd > 127) continue ;
				MkFast &x = f[(3 - pd / 4) * 4 + pd % 4] ;
				x.on = true ; x.ch = c ; x.note = mkMidiBase[c] + pd ; x.in = mkMel(c) ;
			}
		} else if (L == L_KIT) {
			if (SampleInstrument *kit = mkKit(c))
				for (int pd = 0; pd < 16; pd++) {
					MkFast &x = f[(3 - pd / 4) * 4 + pd % 4] ;
					x.on = true ; x.ch = c ; x.note = kit->KitBase() + pd ; x.in = kit ;
				}
		} else if (L == L_KEYS) {
			I_Instrument *in = mkMel(c) ;
			if (!in) in = mkKit(c) ;
			if (in)
				for (int n = 1; n <= 16; n++) {
					int pitch = mkKeyPitch(c, n) ;
					if (pitch < 0) continue ;
					MkFast &x = f[(3 - (n - 1) / 4) * 4 + (n - 1) % 4] ;
					x.on = true ; x.ch = c ; x.note = pitch ; x.in = in ;
				}
		}
	}
	pthread_mutex_lock(&mkMx) ;
	memcpy(mkFast, f, sizeof(f)) ;
	mkFastFixed = mkFixedVel ;
	pthread_mutex_unlock(&mkMx) ;
}

static void mkReset() {
	memset(mkDown, 0, sizeof(mkDown)) ;
	memset(mkPadHeld, 0, sizeof(mkPadHeld)) ;
	for (int i = 0; i < 16; i++) { mkSnd[i].ch = -1 ; mkSnd[i].thread = false ; mkPressL[i] = -1 ; }
	mkHold.btn = -1 ;
	mkHeldSt.clear() ;
	mkRepHeld = false ;
	mkLedValid = mkScrValid = false ;
	chanchoStick[0] = 0 ;
	mkStripVal = 0 ;
}

/************************************************************
 la clase
 ************************************************************/
extern bool g_chanchoHost ;   // (InstrumentView.cpp: Chancho corre dentro del plugin)

void MaschineMikroMK3::Start() {
	static bool started = false ;
	if (started || g_chanchoHost) return ;   // (en el plugin, no: sus hilos se quedaban corriendo al cerrar Live)
	started = true ;
	for (int i = 0; i < 16; i++) mkSnd[i].ch = -1 ;
	const char *v = Config::GetInstance()->GetValue("LPSCREEN") ;   // "LP + pantalla": también para el Mikro
	mkFollow = !(v && !strcasecmp(v, "NO")) ;
	pthread_t th ;
	if (pthread_create(&th, 0, mkThread, 0) == 0) pthread_detach(th) ;
	if (pthread_create(&th, 0, mkWriter, 0) == 0) pthread_detach(th) ;
}

bool MaschineMikroMK3::Connected() { return mkConn ; }

bool MaschineMikroMK3::Poll(SurfaceHost &host) {
	H = &host ;
	VD = host.SurfData() ;
	TC = host.SurfTrackColors() ;
	std::deque<MkEv> q ;
	std::string tmsg ;
	pthread_mutex_lock(&mkMx) ;
	q.swap(mkQ) ;
	mkTold = false ;
	tmsg.swap(mkThreadMsg) ;
	bool conn = mkFd >= 0 ;
	pthread_mutex_unlock(&mkMx) ;
	bool changed = false, mkLeds = false ;
	if (conn != mkConn) {
		mkConn = conn ;
		mkReset() ;
		changed = true ;
		if (conn) { say("MIKRO OK|Maschine Mikro MK3 conectado") ; mkShowScreen() ; }
		else say("|Maschine Mikro MK3 desconectado") ;
	}
	if (!tmsg.empty()) { say("%s", tmsg.c_str()) ; changed = true ; }
	if (!VD || !VD->project_ || !mkConn) return changed ;
	static int latLogged = 0 ;
	for (size_t i = 0; i < q.size(); i++) {
		const MkEv &e = q[i] ;
		// tocar un pad en Kit / Teclado solo suena (y se ve en el Mikro): sin
		// redibujar la pantalla de Chancho, que tarda y atrasaría el siguiente golpe
		bool quiet = false ;
		int padBefore = mkPad[mkTrack()] ;
		if (e.type == EV_PADON) {
			int L = mkLayout() ;
			quiet = (L == L_KIT || L == L_KEYS) && !mkDown[B_MUTE] && !mkDown[B_SOLO] && !mkDown[B_SELECT] && !mkDown[B_ERASE] ;
			unsigned long late = System::GetInstance()->GetClock() - e.t ;
			if (latLogged < 10 || (late >= 8 && latLogged < 300)) {   // (para revisar en log.txt: del USB al sonido)
				latLogged++ ;
				Trace::Log("MIKRO", "pad %d: %lu ms desde que llegó (%d en la tanda)%s", e.a, late, int(q.size()), (e.b & 0x10000) ? " - ya había sonado" : "") ;
			}
			if (e.b & 0x10000) {   // lo que había por delante en el audio: lo que tarda en oírse (más el bloque del aparato)
				static int qLogged = 0 ;
				if (qLogged++ < 300) Trace::Log("MIKRO", "pad %d: audio por delante %d muestras (%.1f ms)", e.a, mkQueueAtHit[e.a], mkQueueAtHit[e.a] / 44.1) ;
			}
		} else if (e.type == EV_PADOFF) quiet = mkPressL[e.a] == L_KIT || mkPressL[e.a] == L_KEYS ;
		mkEvT = e.t ;
		switch (e.type) {
		case EV_BTN: mkButton(e.a, e.b != 0) ; break ;
		case EV_ENC: mkEncoder(e.a) ; break ;
		case EV_STRIP: mkStrip(e.a) ; break ;
		case EV_PADON:
			mkPlayed = (e.b & 0x10000) != 0 ;
			mkPadDown(e.a, e.b & 0xFFFF) ;
			mkPlayed = false ;
			break ;
		case EV_PADOFF: mkPadUp(e.a) ; break ;
		case EV_REPEAT: mkRepFire() ; break ;
		case EV_EARLY: {
			static int earlyLogged = 0 ;
			if (earlyLogged++ < 300) Trace::Log("MIKRO", "pad %d: sonó %d ms antes del aviso del Mikro (FIXED VEL)", e.a, e.b) ;
			continue ;
		}
		default: break ;
		}
		if (e.type == EV_REPEAT || (quiet && mkPad[mkTrack()] == padBefore)) { mkLeds = true ; continue ; }
		changed = true ;
	}
	if (changed) H->SurfDirty() ;
	if (changed || mkLeds) { mkLights() ; mkScreen() ; }
	mkFastUpdate() ;
	return changed ;
}

void MaschineMikroMK3::Tick(SurfaceHost &host) {
	Poll(host) ;
	if (mkAudCh >= 0 && (long)(System::GetInstance()->GetClock() - mkAudOff) >= 0) mkAudStop() ;
	if (!mkConn || !VD || !VD->project_) return ;
	mkRepUpdate() ;
	mkLights() ;
	mkScreen() ;
	mkFastUpdate() ;
}

void MaschineMikroMK3::ScreenChanged(SurfaceHost &host, ViewType vt) {
	H = &host ;
	VD = host.SurfData() ;
	TC = host.SurfTrackColors() ;
	mkScreenView = vt ;
	if (int(vt) == mkWantView) { mkWantView = -1 ; return ; }
	if (!mkFollow || !mkConn || !VD || !VD->project_) return ;
	int c = VD->songX_ ;
	int m = mkMode ;
	if (vt == VT_SONG && (m == M_KIT || m == M_KEYS || m == M_STEP || m == M_MIXER)) m = M_CLIPS ;
	else if (vt == VT_MIXER) m = M_MIXER ;
	else if (vt == VT_CLIP && m != M_KIT && m != M_KEYS && m != M_STEP && c >= 0 && c < SONG_CHANNEL_COUNT) {
		if (mkKit(c)) m = M_KIT ;
		else if (mkMel(c)) m = M_KEYS ;
		mkFocusCell = c + SONG_CHANNEL_COUNT * (VD->songY_ + VD->songOffset_) ;
	}
	if (m != mkMode) {
		mkMode = m ;
		mkHeldSt.clear() ;
		mkHold.btn = -1 ;
	}
}

void MaschineMikroMK3::ProjectChanged() {   // otro proyecto: el Mikro empieza como al conectarse
	pthread_mutex_lock(&mkMx) ;
	memset(mkFast, 0, sizeof(mkFast)) ;   // (el hilo ya no toca instrumentos del proyecto que se va)
	pthread_mutex_unlock(&mkMx) ;
	mkMode = M_CLIPS ;
	mkCol = mkRow = 0 ;
	mkFocusCell = mkDupSrc = mkRepPrev = -1 ;
	mkHold.btn = -1 ;
	mkHeldSt.clear() ;
	for (int t = 0; t < SONG_CHANNEL_COUNT; t++) { mkPad[t] = 0 ; mkPage[t] = 0 ; mkKbBase[t] = -1 ; mkNote[t] = -1 ; }
}

int MaschineMikroMK3::MixBox() {   // la Mixer de Chancho marca las 4 pistas de los pads
	return mkConn && mkMode == M_MIXER ? mkCol : -1 ;
}

int MaschineMikroMK3::Ring(SurfaceHost &host, int &cell) {
	H = &host ;
	VD = host.SurfData() ;
	if (!mkConn || !VD || !VD->project_) return 0 ;
	int L = mkLayout() ;
	// sostener MUTE / SOLO / SELECT / STOP no marca las cabeceras en la pantalla
	// de Chancho (solo el modo Pistas las marca)
	if (L == L_TRACKS && mkMode != M_TRACKS)
		L = mkMode == M_KIT ? L_KIT : mkMode == M_KEYS ? L_KEYS : mkMode == M_STEP ? L_STEP : L_MIXER ;
	switch (L) {
	case L_CLIPS: case L_SCENES: cell = mkCol + SONG_CHANNEL_COUNT * mkRow ; return 4 ;
	case L_MIXER: cell = mkCol + SONG_CHANNEL_COUNT * mkRow ; return 4 ;   // (el mismo cuadro que la Session)
	case L_TRACKS: return 2 ;
	case L_KIT: case L_KEYS: case L_STEP: case L_BARS: case L_EDIT:
		cell = mkCell(mkTrack()) ;
		return cell >= 0 ? 3 : 0 ;
	default: return 0 ;
	}
}
