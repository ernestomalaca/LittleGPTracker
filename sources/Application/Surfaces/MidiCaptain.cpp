// trk2als: Paint Audio MIDI Captain STD como compañía de Chancho (ver
// MidiCaptain.h). Lo que hace en Chancho lo pide a SurfaceHost (la Session).

#include "MidiCaptain.h"
#include "Application/Views/ViewData.h"
#include "Application/Views/SongView.h"
#include "Application/Views/MidiCapture.h"
#include "Application/Views/BaseClasses/View.h"
#include "Application/Player/Player.h"
#include "Application/Player/MidiOut.h"
#include "Application/Model/Song.h"
#include "Application/Model/Project.h"
#include "Application/Model/Mixer.h"
#include "System/System/System.h"
#include "System/Console/Trace.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

// los pedales, como los manda la pedalera (nota 0..9 en el canal 16)
enum { P_SCN_UP = 0, P_TRK_L, P_TRK_R, P_UNDO, P_SCENE, P_SCN_DN, P_LAUNCH, P_REC, P_DEL, P_PLAY } ;
static const unsigned long HOLD_MS = 500 ;

MidiCaptain::MidiCaptain() : sentAt_(0) {
	for (int k = 0; k < 10; k++) { down_[k] = 0 ; held_[k] = false ; }
}

// CircuitPython en una Pico: 239a:80f4 (el nombre ALSA suele ser "Pico" o "CircuitPython")
bool MidiCaptain::Matches(const char *usbId, const char *cardId) {
	if (!strncasecmp(usbId, "239a:", 5)) return true ;
	return strcasestr(cardId, "captain") || strcasestr(cardId, "circuitpy") || !strcasecmp(cardId, "Pico") ;
}

static int curTrack(ViewData *vd) { return vd->songX_ ; }
static int curRow(ViewData *vd) { return vd->songY_ + vd->songOffset_ ; }

static unsigned long nowMs() { return System::GetInstance()->GetClock() ; }

bool MidiCaptain::Event(SurfaceHost &h, unsigned char status, unsigned char d1, unsigned char d2) {
	if ((status & 0x0F) != 15) return false ;
	unsigned char t = status & 0xF0 ;
	if (t == 0xB0 && d1 == 1) {   // el pedal de expresión 1: el envío 1 de la pista
		ViewData *vd = h.SurfData() ;
		int c = curTrack(vd) ;
		if (!vd->project_->TrackExists(c)) return false ;
		int v = (d2 * 100 + 63) / 127 ;
		Mixer::GetInstance()->SetSend(Mixer::SEND_ECO, c, v) ;
		char b[40] ;
		snprintf(b, sizeof(b), "envío 1: %d%%", v) ;
		h.SurfSay(b) ;
		h.SurfDirty() ;
		return true ;
	}
	if (d1 > 9) return false ;
	if (t == 0x90 && d2 > 0) {
		down_[d1] = nowMs() ? nowMs() : 1 ;
		held_[d1] = false ;
		press(h, d1) ;
		return true ;
	}
	if (t == 0x80 || t == 0x90) {
		if (!down_[d1]) return false ;
		unsigned long ms = nowMs() - down_[d1] ;
		down_[d1] = 0 ;
		if (!held_[d1]) release(h, d1, ms) ;
		return true ;
	}
	return false ;
}


void MidiCaptain::moveTrack(SurfaceHost &h, int d) {
	ViewData *vd = h.SurfData() ;
	int c = curTrack(vd), row = curRow(vd) ;
	for (int t = c + d; t >= 0 && t < SONG_CHANNEL_COUNT; t += d) {
		if (!vd->project_->TrackExists(t)) continue ;
		h.SurfSetCursor(t, row) ;
		if (!h.SurfArmed(t)) h.SurfArm(t) ;   // la pista elegida, armada
		h.SurfSay(vd->project_->GetTrackName(t)) ;
		return ;
	}
}

void MidiCaptain::moveScene(SurfaceHost &h, int d) {
	ViewData *vd = h.SurfData() ;
	int row = curRow(vd) + d ;
	if (row < 0 || row >= SONG_ROW_COUNT) return ;
	h.SurfSetCursor(curTrack(vd), row) ;
}

// la celda del cursor: su clip entra (en el siguiente compás si ya suena
// algo); vacía, detiene la pista
void MidiCaptain::launch(SurfaceHost &h) {
	ViewData *vd = h.SurfData() ;
	Player *pl = Player::GetInstance() ;
	int c = curTrack(vd), row = curRow(vd) ;
	if (!vd->project_->TrackExists(c)) return ;
	int ci = c + SONG_CHANNEL_COUNT * row ;
	if (vd->song_->data_[ci] != 0xFF) pl->LaunchClip(c, row) ;
	else if (!vd->song_->noStop_[ci]) pl->StopTrack(c, row) ;
}

void MidiCaptain::press(SurfaceHost &h, int k) {
	ViewData *vd = h.SurfData() ;
	switch (k) {
		case P_SCN_UP: moveScene(h, -1) ; break ;
		case P_SCN_DN: moveScene(h, 1) ; break ;
		case P_TRK_L: moveTrack(h, -1) ; break ;
		case P_TRK_R: moveTrack(h, 1) ; break ;
		case P_UNDO: if (!h.SurfUndo(false)) h.SurfSay("nada que deshacer") ; break ;
		case P_SCENE: h.SurfLaunchScene(curRow(vd)) ; break ;   // la escena donde estás
		case P_LAUNCH: launch(h) ; break ;   // (al pisar: sin esperar a soltar)
		case P_REC: {   // como la estrella en la Session: en la celda del cursor
			int c = curTrack(vd) ;
			if (vd->project_->TrackExists(c)) h.SurfRecAt(c, curRow(vd)) ;
			break ;
		}
		default: break ;   // (borrar y play: al sostener o al soltar)
	}
	h.SurfDirty() ;
}

void MidiCaptain::release(SurfaceHost &h, int k, unsigned long ms) {
	if (k == P_PLAY) Player::GetInstance()->Transport() ;
	else if (k == P_DEL) h.SurfSay("borrar: sostén el pedal") ;
	h.SurfDirty() ;
}

void MidiCaptain::hold(SurfaceHost &h, int k) {
	ViewData *vd = h.SurfData() ;
	int c = curTrack(vd), row = curRow(vd) ;
	if (k == P_DEL) {   // el clip de la celda (se deshace)
		if (vd->song_->data_[c + SONG_CHANNEL_COUNT * row] == 0xFF) { h.SurfSay("la celda está vacía") ; return ; }
		h.SurfHistory() ;
		h.SurfCut(c, row) ;
		h.SurfHistoryDone() ;
		h.SurfSay("clip borrado") ;
	}
	h.SurfDirty() ;
}

// el texto para la pantalla: solo ASCII, sin '|'
static std::string clean(const char *s, size_t max) {
	std::string o ;
	for (; s && *s && o.size() < max; s++) {
		unsigned char ch = (unsigned char)*s ;
		if (ch == '|') ch = '/' ;
		if (ch == 0xC3 && s[1]) {   // á é í ó ú ü ñ (y mayúsculas): sin acento
			static const char *from = "\xA1\xA9\xAD\xB3\xBA\xBC\xB1\x81\x89\x8D\x93\x9A\x9C\x91" ;
			static const char *to = "aeiouunAEIOUUN" ;
			const char *p = strchr(from, s[1]) ;
			s++ ;
			o += p ? to[p - from] : '?' ;
			continue ;
		}
		if (ch >= 0x80) { if ((ch & 0xC0) == 0x80) continue ; ch = '?' ; }   // (UTF-8: una sola)
		if (ch < 0x20) ch = ' ' ;
		o += (char)ch ;
	}
	return o ;
}

void MidiCaptain::Tick(SurfaceHost &h) {
	unsigned long now = nowMs() ;
	for (int k = 0; k < 10; k++)
		if (down_[k] && !held_[k] && k == P_DEL && now - down_[k] >= HOLD_MS) {
			held_[k] = true ;
			hold(h, k) ;
		}
	// lo que muestra la pedalera
	ViewData *vd = h.SurfData() ;
	if (!vd || !vd->project_ || !vd->song_) return ;
	Player *pl = Player::GetInstance() ;
	Project *pj = vd->project_ ;
	int c = curTrack(vd), row = curRow(vd) ;
	bool run = pl->IsRunning() ;
	int cell = 0 ;   // 0 vacía, 1 clip, 2 suena, 3 por entrar
	if (c >= 0 && c < SONG_CHANNEL_COUNT && pj->TrackExists(c)) {
		unsigned char d = vd->song_->data_[c + SONG_CHANNEL_COUNT * row] ;
		bool playing = run && pl->IsChannelPlaying(c) && vd->currentPlayChain_[c] != 0xFF && vd->songPlayPos_[c] == row ;
		QueueingMode q = pl->GetQueueingMode(c) ;
		bool queued = run && q != QM_NONE && pl->GetQueuePosition(c) == row && q != QM_PHRASESTOP && q != QM_CHAINSTOP ;
		cell = playing ? 2 : queued ? 3 : d != 0xFF ? 1 : 0 ;
	}
	// grabando (audio o MIDI): 1 esperando, 2 grabando; dónde y cuánto (0..100)
	int rc = -1, rr = -1, rf = 0 ;
	int rec = SongView::AudioRecState(&rc, &rr, &rf) ;
	if (!rec) rec = MidiCapture::RecState(&rc, &rr, &rf) ;
	if (rec != 2) rf = 0 ;
	rec = rec ? (rec == 2 ? 2 : 1) : 0 ;
	int beat = 0 ;
	double songNow = 0, cs = 0 ;
	int clip = 0 ;
	if (run && pl->CapturePos(c, songNow, clip, cs)) beat = int(songNow / 4) % 4 ;
	char b[300] ;
	snprintf(b, sizeof(b), "1|%s|%d|%d|%s|%d|%d|%s|%d|%d|%d",
	         clean(View::projectName_.c_str(), 12).c_str(), pj->GetTempo(), row,
	         clean(pj->TrackExists(c) ? pj->GetTrackName(c) : "", 10).c_str(), cell,
	         rec, clean(rec && rc >= 0 && pj->TrackExists(rc) ? pj->GetTrackName(rc) : "", 10).c_str(),
	         rf / 10, beat, run ? 1 : 0) ;
	std::string s(b) ;
	if (s == sent_ && now - sentAt_ < 2000) return ;   // (cada 2 s de todos modos: por si se reconectó)
	sent_ = s ;
	sentAt_ = now ;
	unsigned char m[320] ;
	static const unsigned char hdr[4] = {0xF0, 0x7D, 0x43, 0x36} ;
	int n = 0 ;
	memcpy(m, hdr, 4) ;
	n = 4 ;
	for (size_t i = 0; i < s.size() && n < 318; i++) m[n++] = (unsigned char)s[i] & 0x7F ;
	m[n++] = 0xF7 ;
	MidiOut::Send(m, n, 0, MidiOut::TO_SURFACE) ;
}
