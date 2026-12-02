// trk2als: Novation Launchpad MK2 como superficie de control de Chancho (ver
// ControlSurface.h). Lo que hace en Chancho lo pide a SurfaceHost (la Session).

#include "LaunchpadMK2.h"
#include "Application/Views/ViewData.h"
#include "Application/Player/Player.h"
#include "Application/Player/MidiOut.h"
#include "Application/Views/MidiCapture.h"
#include "Application/Views/UIController.h"
#include "Application/Model/Mixer.h"
#include "Application/Model/Scale.h"
#include "Application/Model/Config.h"
#include "Application/Model/Clip.h"
#include "Application/Model/Song.h"
#include "Application/Model/Project.h"
#include "Application/Mixer/MixerService.h"
#include "Application/Instruments/SampleInstrument.h"
#include "Application/Instruments/Sticks.h"
#include "System/System/System.h"
#include <math.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <strings.h>
#include <vector>
#include <string>

// el MK2: su id de USB (Novation 1235:0069) o su nombre ALSA
bool LaunchpadMK2::Matches(const char *usbId, const char *cardId) {
    if (!strncasecmp(usbId, "1235:0069", 9)) return true;
    return strcasestr(cardId, "launchpad") || !strncasecmp(cardId, "MK2", 3);
}

static int lpSurf_ = 0;   // trk2als: Launchpads conectados (sus luces: al final del archivo)
static int lpMode_ = 0;   // 0 = Session, 1 = Mixer, 2 = User 1 (secuenciador)
static int lpSub_ = 0;    // en la Mixer: 0 volumen, 1 eco, 2 rev, 3 stop, 4 mute, 5 solo, 6 rec arm
static int lpScreenView_ = VT_SONG;   // la pantalla que se ve (ver LaunchpadFollowView)
static bool lpScreenOn();
static SampleInstrument *lpKit(Project *project, int c);
static int lpBarColor(Clip *clip, int b, bool shown, int play, int tr, int tg, int tb);
static int lpDeg(Project *p, int pitch);
static std::string hex2(int v);
static bool lpShift_ = false;      // User 2 sostenido: Shift (en todos los modos)
static bool lpLeftHeld_ = false, lpRightHeld_ = false;   // Session: ◀ + clip = cortar; ▶ = pegar / duplicar
static int lpDupSrc_ = -1;        // ▶ sostenido: el clip que se duplica (celda)
// "toque de primera" (como el Push): un botón de modo que se mantiene y se usa
// regresa al soltarlo a donde estaba; tocado y soltado, se queda
struct LpHold { int btn, prev; unsigned long t; bool used; };
static LpHold lpHoldMode_ = {-1, 0, 0, false}, lpHoldSub_ = {-1, 0, 0, false};

static int lpSent_[112];   // lo que tiene cada luz (r<<12 | g<<6 | b; -1 = no se sabe)

static int lpRGB(int r, int g, int b) {
    r = r < 0 ? 0 : r > 63 ? 63 : r; g = g < 0 ? 0 : g > 63 ? 63 : g; b = b < 0 ? 0 : b > 63 ? 63 : b;
    return (r << 12) | (g << 6) | b;
}

static void lpSysex(const unsigned char *body, int n) {
    unsigned char m[400];
    static const unsigned char hdr[6] = {0xF0, 0x00, 0x20, 0x29, 0x02, 0x18};
    if (n + 7 > (int)sizeof(m)) return;
    memcpy(m, hdr, 6);
    memcpy(m + 6, body, n);
    m[6 + n] = 0xF7;
    MidiOut::Send(m, 7 + n, 0, MidiOut::TO_SURFACE);
}

// trk2als: Mixer del Launchpad. Abajo, siempre, una fila por función (cada
// columna es una pista): Stop, Mute, Solo y Rec arm. Arriba (4 filas), lo que
// diga el redondo: Volumen / Eco / Rev = un fader de 4 pads por pista; Pan =
// dos pads XY de 4x4 (las palancas de la pista enfocada)
static const float lpDb_[5] = {-100.0f, -24.0f, -12.0f, -6.0f, 0.0f};
static const char *lpSubName_[4] = {"volumen", "palancas XY", "eco", "rev"};
static const int lpSubLed_[4] = {89, 79, 69, 59};   // los redondos de arriba
static const int LP_STOPALL = 49;                  // los de abajo: Stop (todo) y la etiqueta de cada fila
static std::vector<int> lpXYHeld_[2];              // los pads XY sostenidos (0..15) de cada palanca

static int lpLevel(int sub, int c) {   // cuántos pads prendidos (0..4)
    Mixer *m = Mixer::GetInstance();
    if (sub == 0) {
        int v = m->GetChannelVolume(c);
        if (v <= 0) return 0;
        float db = 20.0f * log10f(v / 255.0f);
        int best = 1;
        for (int l = 2; l <= 4; l++)
            if (fabsf(db - lpDb_[l]) < fabsf(db - lpDb_[best])) best = l;
        return best;
    }
    int v = m->GetSend(sub == 2 ? Mixer::SEND_ECO : Mixer::SEND_REV, c);
    if (v <= 0) return 0;
    int l = (v * 4 + 50) / 100;
    return l < 1 ? 1 : l > 4 ? 4 : l;
}

static void lpSetLevel(int sub, int c, int l) {
    Mixer *m = Mixer::GetInstance();
    if (sub == 0) m->SetChannelVolume(c, l <= 0 ? 0 : l >= 4 ? 255 : int(255.0f * powf(10.0f, lpDb_[l] / 20.0f) + 0.5f));
    else m->SetSend(sub == 2 ? Mixer::SEND_ECO : Mixer::SEND_REV, c, l * 25);
}

// la palanca h va al pad sostenido más reciente (o al centro si no hay)
static void lpXYApply(int h) {
    if (lpXYHeld_[h].empty()) {
        chanchoStick[2 * h] = 0;
        chanchoStick[2 * h + 1] = 0;
        return;
    }
    int pd = lpXYHeld_[h].back();
    static const float pos[4] = {-1.0f, -0.4f, 0.4f, 1.0f};
    chanchoStick[2 * h] = pos[pd % 4];        // x: izquierda a derecha
    chanchoStick[2 * h + 1] = pos[3 - pd / 4];   // y: arriba es positivo
}

static void lpXYReleaseAll() {
    for (int h = 0; h < 2; h++)
        if (!lpXYHeld_[h].empty()) { lpXYHeld_[h].clear(); lpXYApply(h); }
}

void LaunchpadMK2::Tick(SurfaceHost &host) {
    h_ = &host;
    viewData_ = host.SurfData();
    trackColors = host.SurfTrackColors();
    int n = MidiOut::SurfaceCount();
    if (n != lpSurf_) {   // se conectó (o se fue): modo Session y todo apagado
        lpSurf_ = n;
        lpMode_ = 0;
        h_->SurfDirty();   // (el recuadro de la Session)
        for (int i = 0; i < 112; i++) lpSent_[i] = -1;
        if (n > 0) {
            static const unsigned char layout[2] = {0x22, 0x00}, off[2] = {0x0E, 0x00};
            lpSysex(layout, 2);
            lpSysex(off, 2);
            for (int i = 0; i < 112; i++) lpSent_[i] = 0;
        }
    }
    if (n <= 0 || !viewData_ || !viewData_->project_) {
        lpXYReleaseAll();
        for (int ch = 0; ch < SONG_CHANNEL_COUNT; ch++) Player::GetInstance()->SetEditWindow(ch, -1, 0, 0);
        return;
    }
    if (lpMode_ != 1 || lpSub_ != 1) lpXYReleaseAll();   // (las palancas XY solo en la Mixer)
    for (int ch = 0; ch < SONG_CHANNEL_COUNT; ch++) {   // la media página que da vueltas: solo mientras se edita
        int wf, wt;
        if (Player::GetInstance()->EditWindow(ch, wf, wt) >= 0 &&
            !(lpMode_ == 2 && ch == lpSeqTrack() && viewData_->project_ && lpMel(ch)))
            Player::GetInstance()->SetEditWindow(ch, -1, 0, 0);
    }
    Project *project = viewData_->project_;
    Player *player = Player::GetInstance();
    int want[112];
    for (int i = 0; i < 112; i++) want[i] = 0;
    int offset = viewData_->songOffset_;
    bool blink = h_->SurfBlink();
    const int GREEN = lpRGB(4, 63, 12);
    const int WHITE = lpRGB(12, 12, 12);
    bool mixer = (lpMode_ == 1);
    bool faders = mixer && lpSub_ != 1;
    int clipRows = lpMode_ == 0 ? 8 : 0;
    int recCh = -1, recRow = -1;
    int recState = MidiCapture::RecState(&recCh, &recRow);
    for (int r = 0; r < clipRows; r++) {   // los clips (Session, o arriba en stop / mute / solo)
        int row = offset + r;
        if (row >= SONG_ROW_COUNT) continue;
        bool rowHas = false, rowPlay = false, rowQueued = false;
        for (int c = 0; c < 8 && c < SONG_CHANNEL_COUNT; c++) {
            if (!project->TrackExists(c)) continue;
            int led = (8 - r) * 10 + (c + 1);
            unsigned char d = viewData_->song_->data_[c + SONG_CHANNEL_COUNT * row];
            QueueingMode q = player->GetQueueingMode(c);
            bool playing = player->IsRunning() && player->IsChannelPlaying(c) &&
                           viewData_->currentPlayChain_[c] != 0xFF && viewData_->songPlayPos_[c] == row;
            bool queued = player->IsRunning() && q != QM_NONE && player->GetQueuePosition(c) == row &&
                          q != QM_PHRASESTOP && q != QM_CHAINSTOP;
            int tci = project->GetTrackColor(c);
            float f = player->IsChannelMuted(c) ? 0.12f : 0.45f;
            int dim = lpRGB(int(trackColors[tci][0] / 4 * f), int(trackColors[tci][1] / 4 * f), int(trackColors[tci][2] / 4 * f));
            if (d != 0xFF) rowHas = true;
            if (h_->SurfCellOff(c, d)) dim = lpRGB(5, 5, 6);   // desactivado: gris
            if (playing) { want[led] = GREEN; rowPlay = true; }
            else if (queued) { want[led] = blink ? GREEN : dim; rowQueued = true; }
            else if (d != 0xFF) want[led] = dim;
            else if (h_->SurfArmed(c)) want[led] = lpRGB(18, 2, 2);   // armada: aquí graba
            if (recState && c == recCh && row == recRow)   // grabando: rojo; esperando: parpadea
                want[led] = (recState == 2 || blink) ? lpRGB(63, 4, 4) : lpRGB(18, 2, 2);
        }
        if (mixer) continue;   // (en la Mixer los redondos son otra cosa)
        int sled = (8 - r) * 10 + 9;
        if (rowQueued) want[sled] = blink ? GREEN : WHITE;
        else if (rowPlay) want[sled] = GREEN;
        else if (rowHas) want[sled] = WHITE;
    }
    if (mixer) {
        const int RED = lpRGB(63, 4, 4), DRED = lpRGB(14, 2, 2), AMB = lpRGB(63, 40, 0), DAMB = lpRGB(14, 9, 0),
                  BLU = lpRGB(0, 24, 63), DBLU = lpRGB(0, 5, 16);
        for (int c = 0; c < 8 && c < SONG_CHANNEL_COUNT; c++) {
            if (!project->TrackExists(c)) continue;
            int tci = project->GetTrackColor(c);
            // abajo: stop (rojo si suena; parpadea si ya se va a detener), mute, solo, rec arm
            bool playing = player->IsRunning() && player->IsChannelPlaying(c);
            bool stopping = playing && player->GetQueueingMode(c) == QM_PHRASESTOP;
            want[40 + (c + 1)] = (playing && !(stopping && !blink)) ? RED : DRED;
            want[30 + (c + 1)] = player->IsChannelMuted(c) ? AMB : DAMB;
            want[20 + (c + 1)] = h_->SurfSoloed(c) ? BLU : DBLU;
            want[10 + (c + 1)] = h_->SurfArmed(c) ? RED : DRED;
            if (faders) {   // arriba: la columna es el fader (4 pads), del color de la pista
                int lv = lpLevel(lpSub_, c);
                int col = lpRGB(trackColors[tci][0] / 4, trackColors[tci][1] / 4, trackColors[tci][2] / 4);
                for (int l = 1; l <= lv; l++) want[(4 + l) * 10 + (c + 1)] = col;
            }
        }
        if (lpSub_ == 1) {   // arriba: las dos palancas (su cruz), de la pista enfocada
            int ft = lpScreenView_ == VT_MIXER ? viewData_->mixerCol_ : viewData_->songX_;
            if (ft < 0 || ft >= SONG_CHANNEL_COUNT) ft = 0;
            int tci = project->GetTrackColor(ft);
            int tr = trackColors[tci][0] / 4, tg = trackColors[tci][1] / 4, tb = trackColors[tci][2] / 4;
            int line = lpRGB(int(tr * 0.5f), int(tg * 0.5f), int(tb * 0.5f)), bgc = lpRGB(3, 3, 4);
            for (int h = 0; h < 2; h++) {
                float x = chanchoStick[2 * h], y = chanchoStick[2 * h + 1];
                int cx = int((x + 1.0f) * 1.5f + 0.5f), cy = int((1.0f - y) * 1.5f + 0.5f);
                cx = cx < 0 ? 0 : cx > 3 ? 3 : cx;
                cy = cy < 0 ? 0 : cy > 3 ? 3 : cy;
                bool centered = x == 0 && y == 0;
                for (int r = 0; r < 4; r++)
                    for (int k = 0; k < 4; k++) {
                        int led = (8 - r) * 10 + (h * 4 + k + 1);
                        int v = bgc;
                        if (centered) { if ((r == 1 || r == 2) && (k == 1 || k == 2)) v = lpRGB(10, 10, 12); }
                        else if (r == cy && k == cx) v = lpRGB(50, 50, 50);
                        else if (r == cy || k == cx) v = line;
                        want[led] = v;
                    }
            }
        }
        for (int k = 0; k < 4; k++) want[lpSubLed_[k]] = (k == lpSub_) ? lpRGB(63, 22, 0) : WHITE;
        want[LP_STOPALL] = RED;   // detiene todo
        want[39] = AMB;           // (las etiquetas de las filas: no hacen nada)
        want[29] = BLU;
        want[19] = RED;
        want[108] = lpRGB(24, 24, 24);   // Session: para regresar
        want[111] = lpRGB(63, 22, 0);    // Mixer (el modo)
    } else if (lpMode_ == 2) {
        if (lpScreenOn() && lpHoldMode_.btn < 0) {   // el clip cambió (otro suena, o se creó): la pantalla lo sigue
            int c = lpSeqTrack();
            int cell = lpSeqCell(c);
            unsigned char id = cell >= 0 ? viewData_->song_->data_[cell] : 0xFF;
            if (id != 0xFF && lpCanSeq(c) &&
                ((lpScreenView_ == VT_CLIP && viewData_->songX_ == c && viewData_->currentChain_ != id) || lpScreenView_ == VT_SONG))
                lpShowScreen();
        }
        lpSeqLights(want);
        want[108] = lpRGB(24, 24, 24);
        want[111] = lpRGB(24, 24, 24);
        want[109] = lpRGB(63, 22, 0);    // User 1 (el modo)
    } else want[108] = lpRGB(63, 22, 0);   // Session (el modo)
    if (lpDupSrc_ >= 0) {   // ▶: el clip que se duplica, parpadeando
        int r = lpDupSrc_ / SONG_CHANNEL_COUNT - offset, c = lpDupSrc_ % SONG_CHANNEL_COUNT;
        if (lpMode_ == 0 && r >= 0 && r < 8 && c < 8) want[(8 - r) * 10 + (c + 1)] = blink ? lpRGB(50, 50, 50) : lpRGB(10, 10, 10);
    }
    if (clipRows > 0) {
        want[106] = lpLeftHeld_ ? lpRGB(63, 22, 0) : lpRGB(10, 10, 10);    // ◀ cortar
        want[107] = lpRightHeld_ ? lpRGB(63, 22, 0) : lpRGB(10, 10, 10);   // ▶ pegar / duplicar
        if (offset > 0) want[104] = lpRGB(24, 24, 24);                       // ▲
        if (offset < h_->SurfMaxOffset()) want[105] = lpRGB(24, 24, 24);          // ▼
    }
    want[110] = lpShift_ ? lpRGB(63, 22, 0) : lpRGB(10, 6, 2);   // User 2 = Shift
    // lo que cambió, en un solo SysEx (hasta 80 luces por mensaje)
    unsigned char body[1 + 4 * 80];
    int k = 0;
    body[k++] = 0x0B;
    for (int i = 11; i < 112; i++) {
        if (want[i] == lpSent_[i]) continue;
        if (i % 10 == 0 && i < 100) continue;   // (no hay luces en 10, 20...)
        if (i > 89 && i < 104) continue;
        body[k++] = (unsigned char)i;
        body[k++] = (unsigned char)((want[i] >> 12) & 63);
        body[k++] = (unsigned char)((want[i] >> 6) & 63);
        body[k++] = (unsigned char)(want[i] & 63);
        lpSent_[i] = want[i];
        if (k >= 1 + 4 * 80) { lpSysex(body, k); k = 0; body[k++] = 0x0B; }
    }
    if (k > 1) lpSysex(body, k);
}

static std::string lpModeText() {
    if (lpMode_ == 2) return "Launchpad: secuenciador";
    return lpMode_ == 0 ? std::string("Launchpad: Session") : std::string("Launchpad: Mixer, ") + lpSubName_[lpSub_];
}

/************************************************************
 trk2als: User 1 del Launchpad, el secuenciador de batería (como el Push).
 Arriba: 32 pasos (2 compases) del pad elegido; abajo a la izquierda: los 16
 pads del kit; abajo a la derecha: los compases del clip; los redondos: la
 pista. El clip: el que suena en la pista; si no, el de la fila del cursor
 (si está vacía, el primer paso crea uno ahí)
 ************************************************************/

static int lpTrack_ = -1;          // la pista del secuenciador (-1: la del cursor)
static int lpFocusCell_ = -1;      // la última celda con la que se hizo algo (lanzar, duplicar, pegar,
                                   // desactivar...): el secuenciador abre esa
static int lpPad_[SONG_CHANNEL_COUNT];    // batería: el pad elegido (0..15) de cada pista
static int lpPage_[SONG_CHANNEL_COUNT];   // el compás que se ve (batería: el primero de los dos)
static int lpHalf_[SONG_CHANNEL_COUNT];   // melódico: la mitad del compás (0: pasos 1-8; 1: 9-16)
static int lpMelBase_[SONG_CHANNEL_COUNT] = {-1, -1, -1, -1, -1, -1, -1, -1};   // melódico: el grado de la fila de abajo
static int lpHeldNote_ = -1, lpHeldCh_ = -1;   // la nota que suena (se suelta al soltar el pad)
static int lpVel_ = 100;           // la velocity de los pasos nuevos (▲ ▼ sin pasos sostenidos)
struct LpStep { int step, pitch; bool wasOn; };
static std::vector<LpStep> lpHeldSt_;   // pasos sostenidos (▲ ▼ velocity, ◀ ▶ nudge, otro paso = largo)
static bool lpStepMod_ = false;    // se movió algo mientras se sostenían: no se borran al soltar
static int lpBarHeld_ = -1, lpBarKey_ = -1;   // el compás sostenido (y su pad) (otro = loop del rango)
static int lpBarLast_ = -1;        // el último compás tocado (dos toques = loop solo ahí)
static unsigned long lpBarT_ = 0;
static const int LP_TRACKS = 6;    // los redondos: 6 pistas, uno libre y Play
static const int LP_PLAY = 19;

static SampleInstrument *lpKit(Project *project, int c) {
    if (c < 0 || !project->TrackExists(c)) return 0;
    int owner = project->GetTrackInstrument(c);
    if (owner < 0 || owner >= MAX_SAMPLEINSTRUMENT_COUNT) return 0;
    I_Instrument *in = project->GetInstrumentBank()->GetInstrument(owner);
    if (!in || in->GetType() != IT_SAMPLE) return 0;
    SampleInstrument *si = (SampleInstrument *)in;
    return si->IsKit() ? si : 0;
}

// el instrumento de una pista MIDI que no es kit (0: no hay, o es de audio)
I_Instrument *LaunchpadMK2::lpMel(int c) {
    Project *project = viewData_->project_;
    if (c < 0 || !project->TrackExists(c) || h_->SurfIsAudio(c) || lpKit(project, c)) return 0;
    int owner = project->GetTrackInstrument(c);
    if (owner < 0) return 0;
    if (lpMelBase_[c] < 0) {   // de entrada: donde están las notas del clip (si no, la raíz cerca del C2)
        Clip *clip = lpSeqClip(c, 0);
        int root = ((project->GetScaleRoot() % 12) + 12) % 12, rp = 48 + root;
        if (clip && !clip->notes.empty()) {
            int lo = 127;
            for (size_t i = 0; i < clip->notes.size(); i++) if (clip->notes[i].pitch < lo) lo = clip->notes[i].pitch;
            rp = lo - (((lo - root) % 12) + 12) % 12;   // la raíz en o debajo de la más grave
        }
        lpMelBase_[c] = lpDeg(project, rp < 0 ? 0 : rp);
    }
    return project->GetInstrumentBank()->GetInstrument(owner);
}

bool LaunchpadMK2::lpCanSeq(int c) {
    return lpKit(viewData_->project_, c) || lpMel(c);
}

// la escala del proyecto: grados (como en el clip)
static int lpDeg(Project *p, int pitch) {
    int d = 0;
    for (int q = 0; q < pitch; q++) if (InScale(p->GetScale(), p->GetScaleRoot(), q)) d++;
    return d;
}
static int lpFromDeg(Project *p, int d) {
    if (d < 0) return -1;
    for (int q = 0; q <= 127; q++)
        if (InScale(p->GetScale(), p->GetScaleRoot(), q)) { if (d == 0) return q; d--; }
    return -1;
}
static int lpDegOct(Project *p) {
    int n = 0;
    for (int q = 0; q < 12; q++) if (InScale(p->GetScale(), p->GetScaleRoot(), q)) n++;
    return n > 0 ? n : 12;
}
// trk2als: el aviso de abajo con lo que hizo el Launchpad ("Mute: Bajo")
void LaunchpadMK2::lpSay(const char *fmt, ...) {
    char b[80];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    h_->SurfSay(b);
}

static std::string hex2(int v) {
    char b[4];
    snprintf(b, sizeof(b), "%02X", v & 0xFF);
    return b;
}

static std::string noteNameShort(int pitch) {   // "C3" (C3 = 60)
    static const char *n[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    if (pitch < 0) return "-";
    char b[12];
    snprintf(b, sizeof(b), "%s%d", n[pitch % 12], pitch / 12 - 2);
    return b;
}

// melódico: la nota de la fila r (0 arriba .. 7 abajo); -1 = ninguna
static int lpRowPitch(Project *p, int c, int r) {
    if (lpMelBase_[c] < 0) {   // de entrada: la raíz cerca del C3, abajo
        int root = p->GetScaleRoot();
        lpMelBase_[c] = lpDeg(p, 48 + ((root % 12) + 12) % 12);
    }
    return lpFromDeg(p, lpMelBase_[c] + 7 - r);
}

int LaunchpadMK2::lpSeqTrack() {
    int c = lpTrack_ >= 0 ? lpTrack_ : viewData_->songX_;
    return (c >= 0 && c < SONG_CHANNEL_COUNT) ? c : 0;
}

int LaunchpadMK2::lpSeqCell(int c) {
    if (!viewData_ || !viewData_->project_ || !viewData_->project_->TrackExists(c)) return -1;
    if (lpFocusCell_ >= 0 && lpFocusCell_ % SONG_CHANNEL_COUNT == c) return lpFocusCell_;
    Player *player = Player::GetInstance();
    if (player->IsRunning() && player->IsChannelPlaying(c) && viewData_->currentPlayChain_[c] != 0xFF) {
        int row = viewData_->songPlayPos_[c];
        if (row >= 0 && row < SONG_ROW_COUNT && viewData_->song_->data_[c + SONG_CHANNEL_COUNT * row] == viewData_->currentPlayChain_[c])
            return c + SONG_CHANNEL_COUNT * row;
    }
    return c + SONG_CHANNEL_COUNT * (viewData_->songY_ + viewData_->songOffset_);
}

// el paso que suena de ese clip (-1: no suena)
static int lpPlayStep(ViewData *vd, int c, unsigned char id) {
    Player *player = Player::GetInstance();
    if (!player->IsRunning() || !player->IsChannelPlaying(c) || vd->currentPlayChain_[c] != id) return -1;
    return vd->chainPlayPos_[c] * 16 + vd->phrasePlayPos_[c];
}

// el clip del secuenciador (0: la celda está vacía)
Clip *LaunchpadMK2::lpSeqClip(int c, unsigned char *idOut) {
    int cell = lpSeqCell(c);
    unsigned char id = cell >= 0 ? viewData_->song_->data_[cell] : 0xFF;
    if (idOut) *idOut = id;
    return id != 0xFF ? &viewData_->song_->clips_->Get(id) : 0;
}

// batería: las páginas que se ven arriba: las dos desde lpPage_, solo las
// que tiene el clip; con el loop en un solo compás, una sola (la elegida)
static bool lpPageShown(Clip *clip, int p0, int page) {
    int pages = clip ? clip->pages : 1;
    if (page < p0 || page > p0 + 1 || page >= (pages > 0 ? pages : 1)) return false;
    if (clip && clip->loopStart >= 0 && clip->loopStart == clip->loopEnd) return page == p0;   // de un compás: uno a la vez
    return true;
}

static int lpFindNote(Clip *clip, int step, int pitch) {
    if (!clip) return -1;
    for (size_t i = 0; i < clip->notes.size(); i++)
        if (clip->notes[i].start == step && clip->notes[i].pitch == pitch) return int(i);
    return -1;
}

// la nota de esa altura que suena en ese paso (empiece ahí o antes)
static int lpCoverNote(Clip *clip, int step, int pitch) {
    if (!clip) return -1;
    for (size_t i = 0; i < clip->notes.size(); i++) {
        const ClipNote &n = clip->notes[i];
        if (n.pitch == pitch && step >= n.start && step < n.start + n.len) return int(i);
    }
    return -1;
}

// los compases (batería: abajo a la derecha; melódico: con Shift, arriba)
static int lpBarColor(Clip *clip, int b, bool shown, int play, int tr, int tg, int tb) {
    int pages = clip ? clip->pages : 0;
    int ls = 0, le = pages - 1;
    if (clip && clip->loopStart >= 0) { ls = clip->loopStart; le = clip->loopEnd; }
    (void)tr; (void)tg; (void)tb;
    // el que suena: verde; los del loop (sin loop: todo el clip): blancos (el
    // que se ve, más claro); fuera del loop no se ven aunque tengan algo
    if (play >= 0 && play / 16 == b) return lpRGB(4, 63, 12);
    if (b < pages && b >= ls && b <= le) return shown ? lpRGB(50, 50, 50) : lpRGB(14, 14, 14);
    return 0;
}

void LaunchpadMK2::lpSeqLights(int *want) {
    Project *project = viewData_->project_;
    Player *player = Player::GetInstance();
    int c = lpSeqTrack();
    for (int t = 0; t < LP_TRACKS; t++) {   // los redondos: las pistas
        if (!project->TrackExists(t)) continue;
        int tci = project->GetTrackColor(t);
        want[(8 - t) * 10 + 9] = t == c ? lpRGB(50, 50, 50)
                                        : lpRGB(int(trackColors[tci][0] / 4 * 0.4f), int(trackColors[tci][1] / 4 * 0.4f), int(trackColors[tci][2] / 4 * 0.4f));
    }
    want[LP_PLAY] = player->IsRunning() ? lpRGB(4, 63, 12) : lpRGB(63, 4, 4);
    SampleInstrument *kit = lpKit(project, c);
    I_Instrument *mel = kit ? 0 : lpMel(c);
    if (!kit && !mel) return;
    int tci = project->GetTrackColor(c);
    int tr = trackColors[tci][0] / 4, tg = trackColors[tci][1] / 4, tb = trackColors[tci][2] / 4;
    int full = lpRGB(tr, tg, tb), dim = lpRGB(int(tr * 0.35f), int(tg * 0.35f), int(tb * 0.35f));
    const int GREEN = lpRGB(4, 63, 12);
    unsigned char id;
    Clip *clip = lpSeqClip(c, &id);
    int pages = clip ? clip->pages : 0;
    int play = clip ? lpPlayStep(viewData_, c, id) : -1;
    want[104] = want[105] = lpRGB(24, 24, 24);
    if (mel) {   // melódico: filas = notas de la escala, columnas = 8 pasos
        if (lpPage_[c] >= CLIP_MAX_PAGES) lpPage_[c] = CLIP_MAX_PAGES - 1;
        int page = lpPage_[c], st0 = page * 16 + lpHalf_[c] * 8;
        bool pageOk = page < (pages > 0 ? pages : 1);
        int root = project->GetScaleRoot();

        for (int r = 0; r < 8; r++) {
            int pitch = lpRowPitch(project, c, r);
            bool isRoot = pitch >= 0 && ((pitch - root) % 12 + 12) % 12 == 0;
            for (int k = 0; k < 8; k++) {
                int led = (8 - r) * 10 + (k + 1), st = st0 + k;
                if (pitch < 0 || !pageOk) continue;
                int v = isRoot ? dim : lpRGB(3, 3, 4);
                int ni = lpFindNote(clip, st, pitch), ci = ni >= 0 ? ni : lpCoverNote(clip, st, pitch);
                if (ni >= 0 && clip->notes[ni].off) v = lpRGB(5, 5, 7);
                else if (ni >= 0) { int w = 14 + clip->notes[ni].vel * 49 / 127; v = lpRGB(w, w, w); }
                else if (ci >= 0) v = clip->notes[ci].off ? lpRGB(3, 3, 4) : lpRGB(9, 9, 10);   // sigue sonando
                if (st == play) v = (ci >= 0 && !clip->notes[ci].off) ? GREEN : lpRGB(4, 12, 6);
                want[led] = v;
            }
        }
        if (lpShift_) {   // Shift: arriba, los compases (1-8; y 9-16 en la segunda fila)
            for (int b = 0; b < 16; b++) {
                if (b >= 8 && pages <= 8) break;
                want[(8 - b / 8) * 10 + (b % 8 + 1)] = lpBarColor(clip, b, b == page, play, tr, tg, tb);
            }
        }
        {   // ◀ ▶: la mitad que se ve (clara) y la que da vueltas (naranja)
            int wf, wt;
            bool win = player->EditWindow(c, wf, wt) == id && id != 0xFF;
            for (int h = 0; h < 2; h++) {
                int v = h == lpHalf_[c] ? lpRGB(40, 40, 40) : lpRGB(10, 10, 10);
                if (win && wf == page * 16 + h * 8) v = lpRGB(63, 22, 0);
                want[106 + h] = v;
            }
        }
        return;
    }
    int base = kit->KitBase(), pitch = base + lpPad_[c];
    if (lpPage_[c] >= CLIP_MAX_PAGES - 1) lpPage_[c] = CLIP_MAX_PAGES - 2;
    int p0 = lpPage_[c];
    // arriba: los 32 pasos del pad elegido (blancos; más brillo, más velocity)
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < 8; k++) {
            int st = p0 * 16 + r * 8 + k, led = (8 - r) * 10 + (k + 1);
            if (!lpPageShown(clip, p0, st / 16)) continue;   // más allá del clip (o del loop de un compás): apagado
            int ni = lpFindNote(clip, st, pitch);
            int v;
            if (ni >= 0 && clip->notes[ni].off) v = lpRGB(5, 5, 7);   // desactivada
            else if (ni >= 0) {
                int w = 14 + clip->notes[ni].vel * 49 / 127;
                v = lpRGB(w, w, w);
            } else v = k % 4 == 0 ? lpRGB(3, 3, 3) : lpRGB(1, 1, 1);
            if (st == play) v = (ni >= 0 && !clip->notes[ni].off) ? GREEN : lpRGB(8, 20, 10);
            want[led] = v;
        }
    // abajo a la izquierda: los pads (el elegido, blanco; el que suena, brilla; silenciado, ámbar)
    for (int pd = 0; pd < 16; pd++) {
        int led = (1 + pd / 4) * 10 + (pd % 4 + 1);
        bool has = kit->KitHasPad(base + pd);
        bool muted = kit->KitPadMuted(base + pd);
        bool hit = false;
        if (clip && play >= 0)
            for (size_t i = 0; i < clip->notes.size() && !hit; i++)
                hit = clip->notes[i].start == play && clip->notes[i].pitch == base + pd && !clip->notes[i].off;
        int v = has ? dim : lpRGB(2, 2, 2);
        if (muted) v = lpRGB(30, 14, 0);
        else if (hit) v = full;
        if (pd == lpPad_[c]) v = muted ? lpRGB(63, 32, 0) : hit ? GREEN : lpRGB(50, 50, 50);
        want[led] = v;
    }
    // abajo a la derecha: los compases
    for (int b = 0; b < 16; b++)
        want[(4 - b / 4) * 10 + (b % 4 + 5)] = lpBarColor(clip, b, lpPageShown(clip, p0, b), play, tr, tg, tb);
    if (!lpHeldSt_.empty()) want[106] = want[107] = lpRGB(24, 24, 24);   // ◀ ▶ nudge (con pasos sostenidos)
}

// el clip del secuenciador, creado si la celda está vacía (0: no se pudo)
Clip *LaunchpadMK2::lpSeqMake(int c, int pagesAtLeast) {
    int cell = lpSeqCell(c);
    if (cell < 0) return 0;
    Song *song = viewData_->song_;
    unsigned char id = song->data_[cell];
    if (id == 0xFF) {
        int nid = h_->SurfNewClip(c, cell / SONG_CHANNEL_COUNT);
        if (nid < 0) return 0;
        id = (unsigned char)nid;
    }
    Clip &clip = song->clips_->Get(id);
    if (pagesAtLeast > clip.pages) {
        MixerService::GetInstance()->Lock();
        clip.pages = pagesAtLeast > CLIP_MAX_PAGES ? CLIP_MAX_PAGES : pagesAtLeast;
        MixerService::GetInstance()->Unlock();
    }
    return &clip;
}

static void lpPadOff() {
    if (lpHeldNote_ < 0) return;
    MixerService::GetInstance()->Lock();
    Player::GetInstance()->LiveNoteOff(lpHeldCh_, lpHeldNote_);
    MixerService::GetInstance()->Unlock();
    lpHeldNote_ = lpHeldCh_ = -1;
}

// que suene una nota mientras se sostiene el pad (kit parado: el golpe entero)
static void lpAudition(int c, I_Instrument *in, int note) {
    Player *player = Player::GetInstance();
    lpPadOff();
    if (!in) return;
    if (!player->IsRunning() && in->GetType() == IT_SAMPLE && ((SampleInstrument *)in)->IsKit()) {
        player->PreviewNote(c, in, note);
        return;
    }
    MixerService::GetInstance()->Lock();
    player->LiveNoteOn(c, in, note, lpVel_);
    MixerService::GetInstance()->Unlock();
    lpHeldNote_ = note;
    lpHeldCh_ = c;
}

// ▲ ▼ con pasos sostenidos: su velocity; sin: la de los pasos nuevos
void LaunchpadMK2::lpSeqVelocity(int d) {
    int c = lpSeqTrack();
    Clip *clip = lpSeqClip(c, 0);
    char m[48];
    if (lpHeldSt_.empty() || !clip) {
        lpVel_ += d;
        if (lpVel_ < 1) lpVel_ = 1;
        if (lpVel_ > 127) lpVel_ = 127;
        snprintf(m, sizeof(m), "Velocity de los pasos nuevos: %d", lpVel_);
        h_->SurfSay(m);
        return;
    }
    h_->SurfHistory();
    int last = 0;
    MixerService::GetInstance()->Lock();
    for (size_t k = 0; k < lpHeldSt_.size(); k++) {
        int ni = lpFindNote(clip, lpHeldSt_[k].step, lpHeldSt_[k].pitch);
        if (ni < 0) continue;
        int v = clip->notes[ni].vel + d;
        clip->notes[ni].vel = last = v < 1 ? 1 : v > 127 ? 127 : v;
    }
    MixerService::GetInstance()->Unlock();
    lpStepMod_ = true;
    h_->SurfHistoryDone();
    snprintf(m, sizeof(m), "Velocity %d", last);
    h_->SurfSay(m);
}

// ◀ ▶ con pasos sostenidos: nudge (1/24 de paso); se quedan en su paso
void LaunchpadMK2::lpSeqNudge(int d) {
    int c = lpSeqTrack();
    Clip *clip = lpSeqClip(c, 0);
    h_->SurfHistory();
    int last = 0;
    MixerService::GetInstance()->Lock();
    for (size_t k = 0; k < lpHeldSt_.size() && clip; k++) {
        int ni = lpFindNote(clip, lpHeldSt_[k].step, lpHeldSt_[k].pitch);
        if (ni < 0) continue;
        int t = clip->notes[ni].tick + d;
        clip->notes[ni].tick = last = t < 0 ? 0 : t > CLIP_TICKS - 1 ? CLIP_TICKS - 1 : t;
    }
    MixerService::GetInstance()->Unlock();
    lpStepMod_ = true;
    h_->SurfHistoryDone();
    char m[40];
    if (last == 0) snprintf(m, sizeof(m), "Nudge: en la rejilla");
    else snprintf(m, sizeof(m), "Nudge +%d/24 de paso", last);
    h_->SurfSay(m);
}

// ▲ ▼ ◀ ▶ en el secuenciador (Shift + ◀ ▶ deshace / rehace, aparte)
void LaunchpadMK2::lpSeqArrow(int d1) {
    int c = lpSeqTrack();
    Project *project = viewData_->project_;
    bool mel = lpMel(c) != 0;
    if (d1 == 104 || d1 == 105) {
        if (lpShift_ && mel) {   // Shift + ▲ ▼: octava
            int n = lpDegOct(project), b = lpMelBase_[c] + (d1 == 104 ? n : -n);
            if (lpFromDeg(project, b) >= 0 && lpFromDeg(project, b + 7) >= 0) lpMelBase_[c] = b;
            char m[40];
            snprintf(m, sizeof(m), "Octava: desde %s", noteNameShort(lpRowPitch(project, c, 7)).c_str());
            h_->SurfSay(m);
            lpScreenFocus(c);
        } else lpSeqVelocity(d1 == 104 ? 8 : -8);
        return;
    }
    bool other = d1 == 106 ? lpRightHeld_ : lpLeftHeld_;
    if (d1 == 106) lpLeftHeld_ = true;
    else lpRightHeld_ = true;
    if (!lpHeldSt_.empty()) { lpSeqNudge(d1 == 106 ? -1 : 1); return; }
    if (!mel) {
        if (other) lpSay("◀ + ▶ + pad: elegir el pad sin que suene");
        else h_->SurfSay("Nudge: mantén uno o varios pasos y usa ◀ ▶");
        return;
    }
    // melódico: ◀ = la primera mitad del compás, ▶ = la segunda; dos toques =
    // da vueltas solo ahí (para editar sin que se salga); ◀ + ▶ = suena todo
    Player *player = Player::GetInstance();
    if (other) {
        player->SetEditWindow(c, -1, 0, 0);
        lpSay("Suena todo el clip");
        return;
    }
    static int last = -1;
    static unsigned long lastT = 0;
    unsigned long now = System::GetInstance()->GetClock();
    bool twice = last == d1 && now - lastT < 400;
    last = d1;
    lastT = now;
    lpHalf_[c] = d1 == 106 ? 0 : 1;
    unsigned char id;
    Clip *clip = lpSeqClip(c, &id);
    int from = lpPage_[c] * 16 + lpHalf_[c] * 8, wf, wt;
    bool win = player->EditWindow(c, wf, wt) >= 0;
    if (clip && (twice || win)) {
        player->SetEditWindow(c, id, from, from + 7);
        if (twice) last = -1;
        lpSay("Da vueltas: pasos %d a %d del compás %d (◀ + ▶: todo)", lpHalf_[c] * 8 + 1, lpHalf_[c] * 8 + 8, lpPage_[c] + 1);
    } else lpSay("Pasos %d a %d del compás %d", lpHalf_[c] * 8 + 1, lpHalf_[c] * 8 + 8, lpPage_[c] + 1);
    lpScreenFocus(c);
}

// la pantalla (el clip) sigue lo que se ve en el secuenciador
void LaunchpadMK2::lpScreenFocus(int c) {
    if (lpScreenView_ != VT_CLIP || viewData_->songX_ != c) return;
    viewData_->kitPitchCh_ = c;
    if (lpMel(c)) {
        viewData_->kitPitch_ = lpRowPitch(viewData_->project_, c, 4);
        viewData_->kitStep_ = lpPage_[c] * 16 + lpHalf_[c] * 8;
    } else if (SampleInstrument *kit = lpKit(viewData_->project_, c)) {
        viewData_->kitPitch_ = kit->KitBase() + lpPad_[c];
        viewData_->kitStep_ = lpPage_[c] * 16;
    }
}

// "LP + pantalla" (Proyecto > Tempo y MIDI; config.xml LPSCREEN): el
// Launchpad y la pantalla cambian juntos de modo
static bool lpScreenOn() {
    const char *v = Config::GetInstance()->GetValue("LPSCREEN");
    return !(v && !strcasecmp(v, "NO"));
}

// la pantalla del modo del Launchpad: Session, Mixer o el clip del
// secuenciador (celda vacía: la Session, hasta el primer paso)
void LaunchpadMK2::lpShowScreen() {
    if (!lpScreenOn() || lpSurf_ <= 0 || !viewData_ || !viewData_->project_) return;
    ViewType vt = lpMode_ == 1 ? VT_MIXER : VT_SONG;
    if (lpMode_ == 2) {
        int c = lpSeqTrack();
        int cell = lpSeqCell(c);
        unsigned char id = cell >= 0 ? viewData_->song_->data_[cell] : 0xFF;
        if (lpCanSeq(c) && id != 0xFF) {
            h_->SurfSetCursor(c, cell / SONG_CHANNEL_COUNT);
            viewData_->currentChain_ = id;
            viewData_->chainRow_ = 0;
            int keep = lpScreenView_;
            lpScreenView_ = VT_CLIP;   // (para que lpScreenFocus ponga el cursor)
            lpScreenFocus(c);
            lpScreenView_ = keep;
            vt = VT_CLIP;
        }
    }
    if (vt == lpScreenView_ && vt != VT_CLIP) return;
    h_->SurfShowView(vt);
}

// la pantalla cambió: el Launchpad se va al modo que le toca (la Session,
// la Mixer, o el secuenciador en un clip MIDI)
void LaunchpadMK2::ScreenChanged(SurfaceHost &host, ViewType vt) {
    h_ = &host;
    viewData_ = host.SurfData();
    trackColors = host.SurfTrackColors();
    lpScreenView_ = vt;
    if (!lpScreenOn() || lpSurf_ <= 0 || !viewData_ || !viewData_->project_) return;
    int m = lpMode_;
    if (vt == VT_SONG) m = 0;
    else if (vt == VT_MIXER) m = 1;
    else if (vt == VT_CLIP && lpCanSeq(viewData_->songX_)) {
        m = 2;
        lpTrack_ = viewData_->songX_;
        lpFocusCell_ = viewData_->songX_ + SONG_CHANNEL_COUNT * (viewData_->songY_ + viewData_->songOffset_);
    }
    if (m != lpMode_) {
        lpMode_ = m;
        lpHeldSt_.clear();
    }
}

// un compás: un toque = verlo; dos toques = loop solo ahí (otra vez: sin
// loop); sostener uno y tocar otro = loop del rango; uno apagado alarga el clip
void LaunchpadMK2::lpBarPress(int c, int b, int key, bool mel) {
    unsigned long now = System::GetInstance()->GetClock();
    Clip *clip = lpSeqClip(c, 0);
    int pages = clip ? clip->pages : 0;
    if (lpBarHeld_ >= 0 && lpBarHeld_ != b) {   // el rango
        int a = lpBarHeld_ < b ? lpBarHeld_ : b, z = lpBarHeld_ < b ? b : lpBarHeld_;
        h_->SurfHistory();
        clip = lpSeqMake(c, z + 1);
        if (clip) {
            MixerService::GetInstance()->Lock();
            clip->loopStart = a;
            clip->loopEnd = z;
            MixerService::GetInstance()->Unlock();
            lpPage_[c] = a;
            lpHalf_[c] = 0;
            char m[40];
            snprintf(m, sizeof(m), "Loop: compases %d a %d", a + 1, z + 1);
            h_->SurfSay(m);
        }
        h_->SurfHistoryDone();
        lpBarLast_ = -1;
        return;
    }
    lpBarHeld_ = b;
    lpBarKey_ = key;
    if (b == lpBarLast_ && now - lpBarT_ < 400 && b < pages) {   // dos toques
        lpBarLast_ = -1;
        h_->SurfHistory();
        MixerService::GetInstance()->Lock();
        bool only = clip->loopStart == b && clip->loopEnd == b;
        clip->loopStart = only ? -1 : b;
        clip->loopEnd = only ? -1 : b;
        MixerService::GetInstance()->Unlock();
        lpPage_[c] = (only && !mel) ? (b & ~1) : b;   // solo ese compás
        lpHalf_[c] = 0;
        char m[40];
        if (only) snprintf(m, sizeof(m), "Loop apagado: suena todo el clip");
        else snprintf(m, sizeof(m), "Loop: solo el compás %d", b + 1);
        h_->SurfSay(m);
        h_->SurfHistoryDone();
        return;
    }
    lpBarLast_ = b;
    lpBarT_ = now;
    if (b >= pages && b > 0) {   // uno apagado: el clip se alarga hasta ahí
        h_->SurfHistory();
        lpSeqMake(c, b + 1);
        h_->SurfHistoryDone();
    }
    clip = lpSeqClip(c, 0);
    if (mel) lpPage_[c] = b;
    else lpPage_[c] = (clip && clip->loopStart >= 0 && clip->loopStart == clip->loopEnd) ? b : (b & ~1);
    lpHalf_[c] = 0;
    {   // la media página que da vueltas se va con lo que ves
        int wf, wt;
        unsigned char id;
        if (mel && Player::GetInstance()->EditWindow(c, wf, wt) >= 0 && lpSeqClip(c, &id))
            Player::GetInstance()->SetEditWindow(c, id, b * 16, b * 16 + 7);
    }
    if (b >= pages && b > 0) lpSay("El clip ahora mide %d compases", b + 1);
    else lpSay("Compás %d", b + 1);
    lpScreenFocus(c);
    h_->SurfDirty();
}

// un paso (de ese pitch): pintar, sostener; con Shift: desactivar
bool LaunchpadMK2::lpStepPress(int c, int st, int pitch, I_Instrument *in, bool mel) {
    Clip *clip = lpSeqClip(c, 0);
    int ni = lpFindNote(clip, st, pitch);
    int ci = (ni < 0 && mel) ? lpCoverNote(clip, st, pitch) : ni;
    if (lpShift_) {   // Shift + paso: desactivar / activar la nota
        if (ci < 0) return true;
        h_->SurfHistory();
        MixerService::GetInstance()->Lock();
        clip->notes[ci].off = !clip->notes[ci].off;
        MixerService::GetInstance()->Unlock();
        h_->SurfSay(clip->notes[ci].off ? "Nota desactivada (no suena)" : "Nota activada");
        h_->SurfHistoryDone();
        return true;
    }
    if (mel && clip) {   // otra nota sostenida en la misma fila, antes: su largo llega hasta aquí
        for (size_t k = 0; k < lpHeldSt_.size(); k++) {
            const LpStep &h = lpHeldSt_[k];
            if (h.pitch != pitch || st <= h.step) continue;
            int hi = lpFindNote(clip, h.step, pitch);
            if (hi < 0) continue;
            int len = st - h.step + 1;
            for (size_t i = 0; i < clip->notes.size(); i++)   // (sin encimarse con la siguiente)
                if (clip->notes[i].pitch == pitch && clip->notes[i].start > h.step && clip->notes[i].start - h.step < len)
                    len = clip->notes[i].start - h.step;
            if (h.step + len > clip->Steps()) len = clip->Steps() - h.step;
            h_->SurfHistory();
            MixerService::GetInstance()->Lock();
            clip->notes[hi].len = len < 1 ? 1 : len;
            MixerService::GetInstance()->Unlock();
            lpStepMod_ = true;
            char m[32];
            snprintf(m, sizeof(m), "Largo: %d paso%s", len, len == 1 ? "" : "s");
            h_->SurfSay(m);
            h_->SurfHistoryDone();
            return true;
        }
    }
    if (ni >= 0) {   // ya está: se quita al soltar (si no se movió nada)
        LpStep h = {st, pitch, true};
        lpHeldSt_.push_back(h);
        if (lpHeldSt_.size() == 1) lpStepMod_ = false;
        lpAudition(c, in, pitch);
        return true;
    }
    if (ci >= 0) {   // en medio de una nota: se sostiene esa (no se borra)
        LpStep h = {clip->notes[ci].start, pitch, false};
        lpHeldSt_.push_back(h);
        if (lpHeldSt_.size() == 1) lpStepMod_ = false;
        return true;
    }
    int busy = 0;
    if (clip)
        for (size_t i = 0; i < clip->notes.size(); i++)
            if (st >= clip->notes[i].start && st < clip->notes[i].start + clip->notes[i].len) busy++;
    if (busy >= VOICE_COUNT) {
        h_->SurfSay("Máximo 4 notas a la vez");
        return true;
    }
    h_->SurfHistory();
    clip = lpSeqMake(c, st / 16 + 1);
    if (!clip) { h_->SurfHistoryDone(); return true; }
    ClipNote n;
    n.start = st;
    n.pitch = pitch;
    n.vel = lpVel_;
    MixerService::GetInstance()->Lock();
    size_t at = 0;
    while (at < clip->notes.size() && clip->notes[at].start <= st) at++;
    clip->notes.insert(clip->notes.begin() + at, n);
    MixerService::GetInstance()->Unlock();
    h_->SurfHistoryDone();
    if (mel) lpSay("%s en el paso %d (compás %d)", noteNameShort(pitch).c_str(), st % 16 + 1, st / 16 + 1);
    else lpSay("Golpe en el paso %d (compás %d)", st % 16 + 1, st / 16 + 1);
    LpStep h = {st, pitch, false};
    lpHeldSt_.push_back(h);
    if (lpHeldSt_.size() == 1) lpStepMod_ = false;
    if (mel) lpAudition(c, in, pitch);
    return true;
}

bool LaunchpadMK2::lpSeqPress(int r, int col) {
    Project *project = viewData_->project_;
    Player *player = Player::GetInstance();
    if (col == 9) {
        if (r == 6) return true;   // (libre)
        if (r == 7) {   // Play / Stop: como Start en el clip (sin nada lanzado, suena este clip)
            int c = lpSeqTrack();
            int cell = lpSeqCell(c);
            unsigned char id = cell >= 0 ? viewData_->song_->data_[cell] : 0xFF;
            int row = cell >= 0 ? cell / SONG_CHANNEL_COUNT : 0;
            if (!player->IsRunning()) {   // parado: lo que estaba lanzado y además este clip
                player->TransportWith(id != 0xFF ? c : -1, row);
                lpSay("Play");
            } else if (id != 0xFF && !(player->IsChannelPlaying(c) && viewData_->currentPlayChain_[c] == id)) {
                player->LaunchClip(c, row);   // sonando otra cosa: este entra en el siguiente compás
                lpFocusCell_ = cell;
                lpSay("Lanza el clip %s en el siguiente compás", hex2(id).c_str());
            } else {
                player->Transport();
                lpSay("Stop");
            }
            h_->SurfDirty();
            return true;
        }
        int t = r;   // las pistas
        if (!project->TrackExists(t)) return false;
        lpTrack_ = t;
        if (lpFocusCell_ % SONG_CHANNEL_COUNT != t) lpFocusCell_ = -1;   // otra pista: lo que suena (o la fila del cursor)
        lpHeldSt_.clear();
        lpShowScreen();
        char m[48];
        snprintf(m, sizeof(m), lpKit(project, t) ? "Launchpad: batería, pista %d" : lpMel(t) ? "Launchpad: melódico, pista %d" : "Launchpad: pista %d (sin instrumento)", t + 1);
        h_->SurfSay(m);
        h_->SurfDirty();
        return true;
    }
    int c = lpSeqTrack();
    int k = col - 1;
    if (I_Instrument *mel = lpMel(c)) {   // melódico
        Clip *clip = lpSeqClip(c, 0);
        int pages = clip ? clip->pages : 0;
        if (lpShift_ && (r == 0 || (r == 1 && pages > 8))) {   // Shift: arriba, los compases
            lpBarPress(c, r * 8 + k, r * 10 + col, true);
            return true;
        }
        int pitch = lpRowPitch(project, c, r);
        int page = lpPage_[c];
        if (pitch < 0 || page >= (pages > 0 ? pages : 1)) return true;
        return lpStepPress(c, page * 16 + lpHalf_[c] * 8 + k, pitch, mel, true);
    }
    SampleInstrument *kit = lpKit(project, c);
    if (!kit) return false;
    if (r < 4) {   // un paso
        int st = lpPage_[c] * 16 + r * 8 + k;
        if (!lpPageShown(lpSeqClip(c, 0), lpPage_[c], st / 16)) return true;   // (apagado: nada)
        return lpStepPress(c, st, kit->KitBase() + lpPad_[c], kit, false);
    }
    if (k < 4) {   // un pad: se elige y suena (Shift: se silencia; ◀ + ▶: solo se elige)
        int pd = (7 - r) * 4 + k;
        int note = kit->KitBase() + pd;
        if (lpLeftHeld_ && lpRightHeld_) {
            lpPad_[c] = pd;
            lpHeldSt_.clear();
            lpScreenFocus(c);
            std::string pn = kit->PadName(note);
            lpSay("Elegido el pad %d: %s", pd + 1, pn.empty() ? "(vacío)" : pn.c_str());
            h_->SurfDirty();
            return true;
        }
        if (lpShift_) {
            h_->SurfHistory();
            h_->SurfHistoryInstr(c);
            PadParams pp = kit->GetPad(note);
            pp.mute = pp.mute ? 0 : 1;
            kit->SetPad(note, pp);
            lpPad_[c] = pd;   // y queda elegido (como lo último que se tocó)
            lpHeldSt_.clear();
            lpScreenFocus(c);
            std::string pn = kit->PadName(note);
            lpSay(pp.mute ? "Pad %d silenciado: %s" : "Pad %d con sonido: %s", pd + 1, pn.empty() ? "(vacío)" : pn.c_str());
            h_->SurfHistoryDone();
            return true;
        }
        lpPad_[c] = pd;
        lpHeldSt_.clear();
        {
            std::string pn = kit->PadName(note);
            lpSay("Pad %d: %s", pd + 1, pn.empty() ? "(vacío)" : pn.c_str());
        }
        lpScreenFocus(c);
        lpAudition(c, kit, note);
        h_->SurfDirty();
        return true;
    }
    lpBarPress(c, (r - 4) * 4 + (k - 4), r * 10 + col, false);
    return true;
}

// soltar en el secuenciador: pasos (el que ya estaba se quita si no se le
// movió nada), compases
void LaunchpadMK2::lpSeqRelease(int r, int col) {
    if (col == 9) return;
    if (r * 10 + col == lpBarKey_) { lpBarHeld_ = -1; lpBarKey_ = -1; return; }
    int c = lpSeqTrack();
    int k = col - 1;
    int st = -1, pitch = -1;
    if (lpMel(c)) {
        pitch = lpRowPitch(viewData_->project_, c, r);
        st = lpPage_[c] * 16 + lpHalf_[c] * 8 + k;
    } else if (SampleInstrument *kit = lpKit(viewData_->project_, c)) {
        if (r >= 4) return;
        pitch = kit->KitBase() + lpPad_[c];
        st = lpPage_[c] * 16 + r * 8 + k;
    } else return;
    Clip *clip = lpSeqClip(c, 0);
    for (size_t i = 0; i < lpHeldSt_.size(); i++) {
        const LpStep &h = lpHeldSt_[i];
        bool mine = h.pitch == pitch && (h.step == st || (!h.wasOn && lpCoverNote(clip, st, pitch) >= 0 && lpCoverNote(clip, st, pitch) == lpFindNote(clip, h.step, pitch)));
        if (!mine) continue;
        bool remove = h.wasOn && !lpStepMod_ && h.step == st;
        lpHeldSt_.erase(lpHeldSt_.begin() + i);
        if (remove) {
            int ni = lpFindNote(clip, st, pitch);
            if (ni >= 0) {
                h_->SurfHistory();
                MixerService::GetInstance()->Lock();
                clip->notes.erase(clip->notes.begin() + ni);
                MixerService::GetInstance()->Unlock();
                h_->SurfHistoryDone();
                lpSay("Borrado: paso %d (compás %d)", st % 16 + 1, st / 16 + 1);
            }
        }
        break;
    }
    if (lpHeldSt_.empty()) lpStepMod_ = false;
}

bool LaunchpadMK2::Event(SurfaceHost &host, unsigned char status, unsigned char d1, unsigned char d2) {
    h_ = &host;
    viewData_ = host.SurfData();
    trackColors = host.SurfTrackColors();
    unsigned char hi = status & 0xF0;
    if (!viewData_ || !viewData_->project_) return false;
    unsigned long now = System::GetInstance()->GetClock();
    if (hi == 0x80 || d2 == 0) {   // soltar: el toque de primera (y el pad que sonaba)
        int key = (hi == 0xB0 ? 1000 : 0) + d1;
        bool changed = false;
        bool lit = false;   // (solo las luces)
        if (hi == 0xB0 && d1 == 106) { lpLeftHeld_ = false; lit = true; }
        if (hi == 0xB0 && d1 == 107) { lpRightHeld_ = false; lpDupSrc_ = -1; lit = true; }
        if (hi == 0xB0 && d1 == 110) { lpShift_ = false; lit = true; }
        if (hi != 0xB0) {
            lpPadOff();
            {   // las palancas XY
                int rr = 8 - d1 / 10, cc = d1 % 10;
                if (rr >= 0 && rr < 4 && cc >= 1 && cc <= 8) {
                    int h = (cc - 1) / 4, pd = rr * 4 + (cc - 1) % 4;
                    for (size_t k = 0; k < lpXYHeld_[h].size(); k++)
                        if (lpXYHeld_[h][k] == pd) { lpXYHeld_[h].erase(lpXYHeld_[h].begin() + k); lpXYApply(h); lit = true; break; }
                }
            }
            int rr = 8 - d1 / 10, cc = d1 % 10;
            if (lpMode_ == 2 && rr >= 0 && rr <= 7 && cc >= 1 && cc <= 9) { lpSeqRelease(rr, cc); h_->SurfDirty(); }
        }
        if (key == lpHoldMode_.btn) {
            if (lpHoldMode_.used || now - lpHoldMode_.t >= 400) { lpMode_ = lpHoldMode_.prev; changed = true; }
            lpHoldMode_.btn = -1;
        }
        if (key == lpHoldSub_.btn) {
            if (lpHoldSub_.used || now - lpHoldSub_.t >= 400) { lpSub_ = lpHoldSub_.prev; changed = true; }
            lpHoldSub_.btn = -1;
        }
        if (changed) { lpShowScreen(); h_->SurfSay(lpModeText().c_str()); h_->SurfDirty(); }
        return changed || lit;
    }
    {   // otro botón mientras se mantiene uno de modo: ese ya se usó
        int key = (hi == 0xB0 ? 1000 : 0) + d1;
        if (lpHoldMode_.btn >= 0 && key != lpHoldMode_.btn) lpHoldMode_.used = true;
        if (lpHoldSub_.btn >= 0 && key != lpHoldSub_.btn) lpHoldSub_.used = true;
    }
    Project *project = viewData_->project_;
    Player *player = Player::GetInstance();
    int offset = viewData_->songOffset_;
    bool mixer = (lpMode_ == 1);
    if (hi == 0xB0) {   // los de arriba
        if (d1 == 110) {   // User 2: Shift (mientras se sostiene)
            lpShift_ = true;
        } else if (lpShift_ && (d1 == 106 || d1 == 107)) {   // Shift + ◀ ▶: deshacer / rehacer
            lpHeldSt_.clear();
            h_->SurfUndo(d1 == 107);
        } else if (d1 >= 104 && d1 <= 107 && lpMode_ == 2) {   // ▲ ▼ velocity (Shift: octava); ◀ ▶ nudge / pasos
            lpSeqArrow(d1);
        } else if ((d1 == 106 || d1 == 107) && lpMode_ == 0) {   // se sostienen (ver los clips)
            if (d1 == 106) lpLeftHeld_ = true;
            else { lpRightHeld_ = true; lpDupSrc_ = -1; }
            if (lpLeftHeld_ && lpRightHeld_) lpSay("◀ + ▶ + clip: elegirlo para User 1");
        } else if ((d1 == 104 || d1 == 105) && lpMode_ == 0) {   // ▲ ▼: las escenas (la pantalla las sigue)
            int o = offset + (d1 == 104 ? -1 : 1);
            int maxO = h_->SurfMaxOffset();
            if (o < 0) o = 0;
            if (o > maxO) o = maxO;
            if (o != offset) {   // el cursor se queda en su escena si sigue a la vista
                h_->SurfScroll(o);
                lpSay("Escenas %d a %d", o + 1, o + 8);
            }
        } else if ((d1 == 108 && lpMode_ != 0) || (d1 == 111 && lpMode_ != 1) || (d1 == 109 && lpMode_ != 2)) {
            LpHold h = {1000 + d1, lpMode_, now, false};
            lpHoldMode_ = h;
            lpMode_ = d1 == 108 ? 0 : d1 == 111 ? 1 : 2;
            if (lpMode_ == 2)   // el último clip que se tocó en la Session (si no, la pista del cursor)
                lpTrack_ = lpFocusCell_ >= 0 ? lpFocusCell_ % SONG_CHANNEL_COUNT : viewData_->songX_;
            lpShowScreen();
            h_->SurfSay(lpModeText().c_str());
        }
        h_->SurfDirty();
        return true;
    }
    if (hi != 0x90) return false;
    int r = 8 - d1 / 10, col = d1 % 10;
    if (r < 0 || r > 7 || col < 1 || col > 9) return false;
    if (lpMode_ == 2) return lpSeqPress(r, col);
    if (mixer) {
        if (col == 9) {   // redondos: arriba, qué hace la mitad de arriba; Stop: todo
            if (d1 == LP_STOPALL) {
                for (int c = 0; c < SONG_CHANNEL_COUNT; c++)
                    if (project->TrackExists(c) && player->IsChannelPlaying(c)) player->StopTrack(c);
                h_->SurfSay("Stop: todos los clips");
            }
            for (int k = 0; k < 4; k++)
                if (lpSubLed_[k] == d1 && k != lpSub_) {
                    LpHold h = {d1, lpSub_, now, false};
                    lpHoldSub_ = h;
                    lpXYReleaseAll();
                    lpSub_ = k;
                    h_->SurfSay(lpModeText().c_str());
                }
            h_->SurfDirty();
            return true;
        }
        if (r < 4 && lpSub_ == 1) {   // las palancas: la izquierda o la derecha
            int h = (col - 1) / 4, pd = r * 4 + (col - 1) % 4;
            lpXYHeld_[h].push_back(pd);
            lpXYApply(h);
            lpSay("Palanca %s: X %+d  Y %+d", h ? "derecha" : "izquierda", int(chanchoStick[2 * h] * 100), int(chanchoStick[2 * h + 1] * 100));
            h_->SurfDirty();
            return true;
        }
        int c = col - 1;
        if (!project->TrackExists(c)) return false;
        if (r < 4) {   // un fader: tocar un pad pone el nivel; el de abajo otra vez: nada
            int l = 4 - r;
            if (l == 1 && lpLevel(lpSub_, c) == 1) l = 0;
            lpSetLevel(lpSub_, c, l);
            if (lpSub_ == 0) {
                if (l == 0) lpSay("Volumen %s: apagado", project->GetTrackName(c));
                else lpSay("Volumen %s: %d dB", project->GetTrackName(c), int(lpDb_[l]));
            } else lpSay("%s %s: %d %%", lpSub_ == 2 ? "Eco" : "Rev", project->GetTrackName(c), l * 25);
            h_->SurfDirty();
            return true;
        }
        // abajo: stop, mute, solo, rec arm de la pista
        if (r == 4) {
            player->StopTrack(c);
            lpSay("Stop: %s", project->GetTrackName(c));
        } else if (r == 5) {
            UIController::GetInstance()->ToggleMute(c, c);
            lpSay(player->IsChannelMuted(c) ? "Mute: %s" : "Suena: %s", project->GetTrackName(c));
        } else if (r == 6) {
            h_->SurfSolo(c);
            lpSay(h_->SurfSoloed(c) ? "Solo: %s" : "Solo quitado", project->GetTrackName(c));
        } else {   // rec arm: la pista del cursor (la que toca el controlador)
            h_->SurfArm(c);
            lpSay(h_->SurfArmed(c) ? "Rec arm: %s" : "Desarmada: %s", project->GetTrackName(c));
        }
        h_->SurfDirty();
        return true;
    }
    int row = offset + r;
    if (row >= SONG_ROW_COUNT) return false;
    if (col == 9) {   // botón redondo de la derecha: la escena
        h_->SurfLaunchScene(row);
        lpSay("Escena %d", row + 1);
        h_->SurfDirty();
        return true;
    }
    int c = col - 1;
    if (!project->TrackExists(c)) return false;
    int ci = c + SONG_CHANNEL_COUNT * row;
    if (lpLeftHeld_ && lpRightHeld_) {   // ◀ + ▶ + clip: elegirlo (sin lanzarlo): User 1 abre ese
        unsigned char d = viewData_->song_->data_[ci];
        lpFocusCell_ = ci;
        lpDupSrc_ = -1;
        h_->SurfSetCursor(c, row);   // el cursor de la pantalla también
        if (d == 0xFF) lpSay("Elegida la celda vacía (User 1 crea ahí el clip)");
        else lpSay("Elegido el clip %s (User 1 lo abre)", h_->SurfIsAudio(c) ? h_->SurfClipLabel(c, d).c_str() : hex2(d).c_str());
        h_->SurfDirty();
        return true;
    }
    if (lpShift_) {   // Shift + clip: desactivarlo (se lanza pero no suena) o activarlo
        unsigned char d = viewData_->song_->data_[ci];
        if (d == 0xFF) return true;
        bool off = h_->SurfToggleCellOff(c, row);
        lpFocusCell_ = ci;
        lpSay(off ? "Clip %s desactivado (no suena)" : "Clip %s activado", h_->SurfIsAudio(c) ? h_->SurfClipLabel(c, d).c_str() : hex2(d).c_str());
        return true;
    }
    if (lpLeftHeld_ || lpRightHeld_) {   // ◀ + clip: cortar; ▶ + vacío: pegar; ▶ + clip y otro: duplicar
        Song *song = viewData_->song_;
        unsigned char d = song->data_[ci];
        if (lpLeftHeld_) {
            if (d == 0xFF) return true;
            h_->SurfHistory();
            h_->SurfCut(c, row);
            if (lpFocusCell_ == ci) lpFocusCell_ = -1;
            lpSay("clip cortado (▶ + celda: pegarlo)");
            h_->SurfHistoryDone();
            return true;
        }
        if (lpDupSrc_ < 0 && d != 0xFF) {   // el clip que se va a duplicar
            lpDupSrc_ = ci;
            lpFocusCell_ = ci;
            h_->SurfSay("toca dónde duplicarlo");
            h_->SurfDirty();
            return true;
        }
        if (lpDupSrc_ >= 0) {
            if (lpDupSrc_ == ci) return true;
            if (song->data_[lpDupSrc_] == 0xFF) { lpDupSrc_ = -1; return true; }
        }
        h_->SurfHistory();
        int skipped = 0;
        int n = h_->SurfPaste(c, row, lpDupSrc_, skipped);
        if (n > 0) lpFocusCell_ = ci;
        if (n == 0) h_->SurfSay(skipped ? "no cabe ahí (audio y MIDI no se mezclan)" : "nada que pegar");
        else h_->SurfSay(lpDupSrc_ >= 0 ? "clip duplicado" : "clip pegado");
        h_->SurfHistoryDone();
        return true;
    }
    {   // grabar: la celda que graba (o espera) otra vez; una vacía de la pista armada
        int rc = -1, rr = -1;
        int rs = MidiCapture::RecState(&rc, &rr);
        if ((rs && rc == c && rr == row) ||
            (!rs && h_->SurfArmed(c) && viewData_->song_->data_[ci] == 0xFF)) {
            h_->SurfRecAt(c, row);
            lpFocusCell_ = ci;
            return true;
        }
    }
    unsigned char cd = viewData_->song_->data_[ci];
    if (cd != 0xFF) {
        player->LaunchClip(c, row);
        lpFocusCell_ = ci;
        const std::string &nm = viewData_->song_->GetClipName(cd);
        if (nm.empty()) lpSay("Lanza el clip %02X en %s", cd, project->GetTrackName(c));
        else lpSay("Lanza %s en %s", nm.c_str(), project->GetTrackName(c));
    } else if (!viewData_->song_->noStop_[ci]) {
        player->StopTrack(c, row);
        lpSay("Stop: %s", project->GetTrackName(c));
    }
    h_->SurfDirty();
    return true;
}


bool LaunchpadMK2::Connected() { return lpSurf_ > 0; }

// el recuadro en la pantalla: la rejilla (Session), las pistas (Mixer) o el
// clip que se edita (secuenciador)
int LaunchpadMK2::Ring(SurfaceHost &host, int &cell) {
    h_ = &host;
    viewData_ = host.SurfData();
    if (lpSurf_ <= 0) return 0;
    if (lpMode_ == 1) return 2;
    if (lpMode_ == 2) {
        cell = lpSeqCell(lpSeqTrack());
        return cell >= 0 ? 3 : 0;
    }
    return 1;
}
