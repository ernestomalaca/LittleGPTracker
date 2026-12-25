#include "Application/Mixer/AudioWatch.h"
#include <unistd.h>
#include <fcntl.h>
#include "AppWindow.h"
#include "Application/Instruments/WarpStretch.h"
#include "Application/Player/AudioIO.h"
#include "Application/Commands/ApplicationCommandDispatcher.h"
#include "Application/Commands/EventDispatcher.h"
#include "Application/Instruments/SamplePool.h"
#include "Application/Mixer/MixerService.h"
#include "Application/Model/Mixer.h"
#include "Application/Persistency/PersistencyService.h"
#include "Application/Player/TablePlayback.h"
#include "Application/Utils/char.h"
#include "Application/Views/ModalDialogs/MessageBox.h"
#include "Application/Views/ModalDialogs/SelectProjectDialog.h"
#include "Application/Views/ModalDialogs/PresetDialog.h"
#include "Application/Instruments/InstrumentPresets.h"
#include "Application/Instruments/SampleInstrument.h"
#include "Application/Views/SoundLauncher.h"
#include "Foundation/Variables/WatchedVariable.h"
#include "Player/Player.h"
#include "Services/Midi/MidiService.h"
#include "System/Console/Trace.h"
#include "UIFramework/Interfaces/I_GUIWindowFactory.h"
#include "Views/UIController.h"
#include <string.h>
#include <strings.h>
#include <math.h>
#include <stdlib.h>
#include <time.h>
#if defined(__unix__) || defined(__APPLE__)
#include <utime.h>
#endif
#include "Resources/hdfont.h"
#include "Services/Audio/AudioOutDriver.h"
#include "Application/Utils/Fonts.h"
#include "Application/Model/Config.h"
#include "Application/Utils/ProjectName.h"
#include "Application/Utils/Latin1.h"
#include "Application/Player/MidiKeys.h"
#include "Application/Views/MidiCapture.h"
#include "Application/Player/SysVolume.h"
#include "Application/Player/MidiMap.h"
#include "Application/Mixer/InsertFx.h"
#include "Application/Model/Mixer.h"
#include "Application/Player/MidiOut.h"
#include "Application/Surfaces/ControlSurface.h"
#include "Application/Instruments/Sticks.h"
#include "Application/Instruments/SampleInstrument.h"

AppWindow *instance = 0;

// trk2als: el controlador MIDI toca la pista donde estás: en el instrumento,
// la de ese instrumento; en las demás pantallas, la del cursor
struct HeldNote { int ch, note, dev; };   // trk2als: una nota apretada: pista, nota, controlador

void AppWindow::DispatchMidi() {
    MidiKeyEvent e;
    AppWindow *w = instance;
    if (w && w->_songView && w->_songView->SurfacesPoll() && w->_currentView) {   // trk2als: Maschine Mikro (USB HID)
        w->_currentView->SetDirty(true);
        w->_isDirty = true;
        if (!w->_overlayOn) w->Redraw();
    }
    if (!w || !w->_viewData || !w->_viewData->project_) {
        while (MidiKeys::PopSurface(e)) {}
        while (MidiKeys::GetInstance()->Pop(e)) {}
        return;
    }
    {   // trk2als: el Launchpad (superficie de control): sus botones
        bool any = false;
        while (MidiKeys::PopSurface(e))
            if (w->_songView && w->_songView->LaunchpadEvent(e.status, e.d1, e.d2)) any = true;
        if (any && w->_currentView) {
            w->_currentView->SetDirty(true);
            w->_isDirty = true;
            if (!w->_overlayOn) w->Redraw();
        }
    }
    ViewData *d = w->_viewData;
    Project *project = d->project_;
    Player *player = Player::GetInstance();
    MixerService *ms = MixerService::GetInstance();
    bool redraw = false, notes = false;
    // trk2als: lo que es del controlador (grabar, play, pistas...) se hace
    // después de soltar el candado del audio
    std::vector<std::pair<int, int> > acts;
    bool learned = false;
    ms->Lock();
    // (aprender es solo con la página del controlador abierta)
    if (MidiMap::Learning() >= 0 && !(w->_currentView == (View *)w->_projectView && w->_projectView->CtlOpen()))
        MidiMap::Learn(-1);
    // trk2als: las notas que los controladores tienen apretadas (pista, nota,
    // de cuál vino), para callarlas si se desconecta a media nota y para que
    // cada una se suelte en la pista donde se tocó
    static std::vector<HeldNote> held;
    bool logNote = false; int logN = 0, logDev = 0, logCh = 0, logNt = 0;
    while (MidiKeys::GetInstance()->Pop(e)) {
        if (e.status == MidiKeys::GONE) {
            std::string gone = MidiKeys::DevName(e.dev);
            bool any = false;
            for (size_t k = 0; k < held.size();) {
                if (MidiKeys::DevName(held[k].dev) != gone) { k++; continue; }
                MidiCapture::Note(held[k].ch, held[k].note, 0);
                player->LiveNoteOff(held[k].ch, held[k].note);
                if (w->_clipView && w->_currentView == (View *)w->_clipView)
                    w->_clipView->MidiActivity(held[k].ch, held[k].note, false);
                held.erase(held.begin() + k);
                any = true;
            }
            if (any) { notes = true; redraw = true; }
            for (int k = 0; k < SONG_CHANNEL_COUNT; k++) {   // (y sin rueda ni vibrato)
                SampleInstrument::SetLiveBend(k, 0);
                SampleInstrument::SetLiveMod(k, 0);
            }
            continue;
        }
        unsigned char hi = e.status & 0xF0;
        // trk2als: lo que tiene prendido ese aparato en Puertos MIDI (0xFF: pruebas, todo)
        int pf = e.dev == 0xFF ? 0xFF : MidiKeys::PortFlags(MidiKeys::DevName(e.dev));
        if (pf & MidiKeys::P_IN_MAPEO) {
            int act = -1, val = 0;
            int r = MidiMap::Handle(e.status, e.d1, e.d2, act, val);
            if (r == 2) acts.push_back(std::make_pair(act, val));
            if (r == 3) learned = true;
            if (r) continue;
        }
        // trk2als: la rueda (pitch bend) y el vibrato (control 1, modulación)
        // van a la misma pista que las notas
        bool bendMsg = hi == 0xE0, modMsg = hi == 0xB0 && e.d1 == 1;
        if (hi != 0x90 && hi != 0x80 && !bendMsg && !modMsg) continue;   // otras perillas: después
        bool on = hi == 0x90 && e.d2 > 0;
        if (!on && !bendMsg && !modMsg) {   // se suelta donde se tocó (aunque el cursor ya esté en otra pista)
            for (size_t k = 0; k < held.size();) {
                if (held[k].note != e.d1 || held[k].dev != e.dev) { k++; continue; }
                int hc = held[k].ch;
                MidiCapture::Note(hc, e.d1, 0);
                player->LiveNoteOff(hc, e.d1);
                if (w->_clipView && w->_currentView == (View *)w->_clipView) {
                    w->_clipView->MidiActivity(hc, e.d1, false);
                    redraw = true;
                }
                held.erase(held.begin() + k);
                notes = true;
            }
            continue;
        }
        // trk2als: recibir MIDI de: las pistas que tienen fijado este
        // controlador lo reciben siempre (todas), y ya no sigue al cursor ni
        // se va a la pista que graba
        int targets[SONG_CHANNEL_COUNT], nt = 0;
        {
            std::string from = MidiKeys::DevName(e.dev);
            if (!from.empty())
                for (int k = 0; k < SONG_CHANNEL_COUNT; k++)
                    if (project->TrackExists(k) && project->GetTrackMidiIn(k) == from) targets[nt++] = k;
        }
        if (!(pf & MidiKeys::P_IN_PISTA)) continue;   // trk2als: ese aparato no toca notas (PISTA apagado)
        if (!nt) {   // sin fijar: como siempre, la pista del cursor
            int ch = d->songX_;
            if (w->_currentView == (View *)w->_instrumentView) {
                for (int k = 0; k < SONG_CHANNEL_COUNT; k++)
                    if (project->GetTrackInstrument(k) == d->currentInstrument_) { ch = k; break; }
            }
            int recCh;   // trk2als: grabando en vivo: todo va a la pista que graba
            if (MidiCapture::RecState(&recCh)) ch = recCh;
            if (ch < 0 || ch >= SONG_CHANNEL_COUNT || !project->TrackExists(ch)) continue;
            targets[nt++] = ch;
        }
        if (bendMsg || modMsg) {   // dos semitonos para cada lado, como casi todos los teclados
            for (int t = 0; t < nt; t++) {
                if (bendMsg) SampleInstrument::SetLiveBend(targets[t], float(((e.d2 << 7) | e.d1) - 8192) / 8192.0f * 2.0f);
                else SampleInstrument::SetLiveMod(targets[t], e.d2 / 127.0f);
            }
            continue;
        }
        for (size_t k = 0; k < held.size();)   // (la de esa tecla, en la pista que sea)
            if (held[k].note == e.d1 && held[k].dev == e.dev) held.erase(held.begin() + k); else k++;
        {   // trk2als: (registro) a lo más una vez por segundo: a qué pista fue la nota.
            // Se anota después de soltar el candado del audio (escribir al registro tarda)
            static unsigned int said = 0;
            unsigned int nowT = SDL_GetTicks();
            if (nowT - said > 1000 && !logNote) {
                said = nowT; logNote = true; logN = e.d1; logDev = e.dev; logCh = targets[0] + 1; logNt = nt;
            }
        }
        for (int t = 0; t < nt; t++) {
            int ch = targets[t];
            MidiCapture::Note(ch, e.d1, e.d2);   // trk2als: para R2
            notes = true;
            if (w->_clipView && w->_currentView == (View *)w->_clipView) {   // el piano roll prende la tecla
                w->_clipView->MidiActivity(ch, e.d1, true);
                redraw = true;
            }
            HeldNote h = {ch, (int)e.d1, (int)e.dev};
            held.push_back(h);
            int owner = project->GetTrackInstrument(ch);
            if (owner < 0) continue;   // pista de audio o sin instrumento
            I_Instrument *instr = project->GetInstrumentBank()->GetInstrument(owner);
            player->LiveNoteOn(ch, instr, e.d1, e.d2);
        }
    }
    ms->Unlock();
    if (logNote) Trace::Log("MIDI", "nota %d de %s -> pista %d (%d pistas)", logN, MidiKeys::DevName(logDev).c_str(), logCh, logNt);
    for (size_t k = 0; k < acts.size(); k++) w->midiAction(acts[k].first, acts[k].second);
    if ((learned || !acts.empty()) && w->_currentView) {
        w->_currentView->SetDirty(true);
        w->_isDirty = true;
        redraw = true;
    }
    if (notes && w->_currentView && !w->_overlayOn) {   // el pianito de la barra de arriba
        w->_currentView->RefreshTopBar();
        redraw = true;
    }
    if (redraw && !w->_overlayOn) w->Redraw();   // (no pasa por onEvent)
}

// trk2als: la entrada y la salida de audio (cada medio segundo, con un timer
// propio: sin salida, o si la interfaz se desconectó, el audio ya no mueve la
// pantalla)
void AppWindow::AudioTick() {
    AppWindow *w = instance;
    AudioIO::Tick();
    if (!w || !w->_currentView) return;
    {   // trk2als: la entrada se oye en la pista de audio armada (la del cursor) o la que graba
        bool mon = false;
        int mode = AudioIO::MonitorMode();
        if (mode != AudioIO::MON_NO && AudioIO::InputOn() && w->_viewData && w->_viewData->project_) {
            int rch = -1;
            mon = mode == AudioIO::MON_ALWAYS || w->_viewData->project_->IsAudioChannel(w->_viewData->songX_) ||
                  (SongView::AudioRecState(&rch) && rch >= 0);
        }
        // el micro de la consola sin audífonos: por la bocina se acoplaría
        static bool saidSpk = false;
        bool spk = mon && AudioIO::InputIsConsoleMic() && !AudioIO::Headphones();
        if (spk) {
            mon = false;
            if (!saidSpk) w->_currentView->SetNotification("sin audífonos: el micro no se oye");
        }
        saidSpk = spk;
        AudioIO::SetMonitor(mon);
        if (mon && w->_viewData && w->_viewData->project_) {
            // al volumen con que va a sonar lo grabado: un clip de audio recién
            // grabado (volumen 0 dB, al centro) sale a (128/255)·√½ de lo que
            // entró (medido: 0.351), por el fader de su pista, el drive y el maestro
            Project *pj = w->_viewData->project_;
            int rch = -1;
            SongView::AudioRecState(&rch);
            int ch = rch >= 0 ? rch : (pj->IsAudioChannel(w->_viewData->songX_) ? w->_viewData->songX_ : -1);
            float g = 0.355f * pj->GetPregain() / 100.0f;
            float m = pj->GetMasterVolume() / 100.0f;
            g *= m * m * m * m;
            if (ch >= 0 && ch < SONG_CHANNEL_COUNT) g *= Mixer::GetInstance()->GetChannelVolume(ch) / 255.0f;
            AudioIO::SetMonitorGain(g);
        }
    }
    {   // trk2als: el medidor de la entrada (Proyecto > Audio, la pista de audio armada, el pad del kit)
        float lv = AudioIO::Meter();
        static int lastB = -1;
        int b = AudioIO::InputOn() ? int(lv * 24) : -1;
        View *cv = w->_currentView;
        bool shows = (cv == (View *)w->_projectView && w->_projectView->InAudio()) ||
                     (cv == (View *)w->_songView && w->_viewData && w->_viewData->project_ &&
                      w->_viewData->project_->IsAudioChannel(w->_viewData->songX_)) ||
                     (cv == (View *)w->_instrumentView && w->_instrumentView->KitShown());
        if (b != lastB && shows) {
            cv->SetDirty(true);
            w->_isDirty = true;
            if (!w->_overlayOn) w->Redraw();
        }
        lastB = b;
    }
    if (w->_viewData) SongView::WarpPending(w->_viewData->project_);
    if (w->_songView && SongView::AudioRecState()) {   // trk2als: grabando audio en la Session
        const char *m = 0;
        bool fin = w->_songView->AudioRecTick(m);
        if (fin && w->_songView) w->_songView->CaptureCommit();
        if (m) w->_currentView->SetNotification(m);
        w->_currentView->SetDirty(true);
        w->_isDirty = true;
        if (!w->_overlayOn) w->Redraw();
    }
    if (w->_instrumentView && (w->_instrumentView->KitRecording() || w->_instrumentView->KitTrimPlaying())) {   // grabando un one shot (o oyendo el recorte)
        w->_instrumentView->KitRecTick();
        w->_isDirty = true;
        if (!w->_overlayOn) w->Redraw();
    }
    std::string an;
    static unsigned long offSaid = 0;
    unsigned long now = System::GetInstance()->GetClock();
    bool say = false;
    if (AudioIO::TakeNotice(an)) say = true;
    else if (AudioIO::OutputOff() && now - offSaid > 2500 &&
             !(w->_currentView == (View *)w->_projectView && w->_projectView->InAudio())) {
        an = "SIN SALIDA · A: elegir salida";
        say = true;
    }
    if (!say) return;
    offSaid = now;
    w->_currentView->SetNotification(an.c_str());
    w->_currentView->SetDirty(true);
    w->_isDirty = true;
    if (!w->_overlayOn) w->Redraw();
}

static Uint32 audioTickTimer(Uint32 iv, void *) {
    SDL_Event e;
    memset(&e, 0, sizeof(e));
    e.type = SDL_USEREVENT;
    e.user.code = AppWindow::AUDIO_TICK_CODE;
    SDL_PushEvent(&e);
    return iv;
}

// trk2als: el controlador para navegar y grabar (Proyecto > Controlador)
void AppWindow::midiAction(int action, int value) {
    if (!_viewData || !_viewData->project_ || !_currentView || _currentView->HasModal()) return;
    // en la página del controlador: solo se marca qué tocaste (para probarlo)
    if (_currentView == (View *)_projectView && _projectView->CtlOpen()) {
        _projectView->CtlFlash(action);
        _isDirty = true;
        return;
    }
    Player *player = Player::GetInstance();
    bool inSession = _currentView == (View *)_songView;
    switch (action) {
    case MidiMap::REC:   // como Y + Start en la Session (en la celda del cursor)
        if (_songView) {
            _songView->RecToggle();
            if (!inSession) {   // (el aviso sale donde estás)
                int st = MidiCapture::RecState();
                _currentView->SetNotification(st ? "grabando en la Session" : "grabación: listo");
            }
        }
        break;
    case MidiMap::STOP:
        if (player->IsRunning()) player->Transport();
        break;
    case MidiMap::START:
        if (!player->IsRunning()) player->Transport();
        break;
    case MidiMap::CAPTURE:
        if (!_overlayOn) captureNow();
        break;
    case MidiMap::CLEARCAP:   // olvida lo tocado en la pista del cursor (como B en el clip)
        _currentView->SetNotification(MidiCapture::Forget(_viewData->songX_) ? "Captura borrada" : "No había nada que capturar");
        _currentView->SetDirty(true);
        break;
    case MidiMap::UNDO:
    case MidiMap::REDO:   // lo de la pantalla donde estás (Session o clip)
        globalUndo(action == MidiMap::REDO);   // trk2als: el deshacer global (de donde sea)
        _currentView->SetDirty(true);
        break;
    case MidiMap::QUANT: {   // el clip abierto, o en la Session el de la celda del cursor
        if (!_clipView) break;
        if (_currentView == (View *)_clipView) { _clipView->MidiQuantize(); break; }
        ViewData *d = _viewData;
        int x = d->songX_, y = d->songY_ + d->songOffset_;
        if (x < 0 || x >= SONG_CHANNEL_COUNT || d->project_->IsAudioChannel(x)) { _currentView->SetNotification("Quantize: solo clips de notas"); break; }
        unsigned char cell = d->song_->data_[x + SONG_CHANNEL_COUNT * y];
        if (cell == 0xFF) { _currentView->SetNotification("Quantize: no hay clip aquí"); break; }
        int was = d->currentChain_;
        d->currentChain_ = cell;
        _clipView->MidiQuantize();
        d->currentChain_ = was;
        _currentView->SetDirty(true);
        break;
    }
    case MidiMap::VOL:
    case MidiMap::SEND1:
    case MidiMap::SEND2:
    case MidiMap::FX1: {   // la pista del cursor (en la mixer, la columna donde estás)
        int ch = (_currentView == (View *)_mixerView) ? _viewData->mixerCol_ : _viewData->songX_;
        if (ch < 0 || ch >= SONG_CHANNEL_COUNT) break;
        Mixer *mx = Mixer::GetInstance();
        if (action == MidiMap::VOL) mx->SetChannelVolume(ch, value * 255 / 127);
        else if (action == MidiMap::SEND1) mx->SetSend(Mixer::SEND_ECO, ch, value * 100 / 127);
        else if (action == MidiMap::SEND2) mx->SetSend(Mixer::SEND_REV, ch, value * 100 / 127);
        else {   // FX 1: su primera perilla, de punta a punta
            int t = mx->GetFxType(ch, 0);
            if (!t) break;
            int lo = InsertFx::ParamMin(t, 0), hi = InsertFx::ParamMax(t, 0);
            mx->SetFxPar(ch, 0, 0, lo + (hi - lo) * value / 127);
        }
        _currentView->SetDirty(true);
        break;
    }
    default:
        if (action >= MidiMap::PAD0 && action <= MidiMap::PAD3) {   // como las palancas: el centro no mueve nada
            float f = (value - 63.5f) / 63.5f;
            if (f > -0.03f && f < 0.03f) f = 0;
            chanchoStick[action - MidiMap::PAD0] = f;
        }
        break;
    }
    _isDirty = true;
}

// trk2als: las palancas mueven el instrumento seleccionado, con la misma
// regla que el controlador MIDI: en el instrumento, ese; en las demás
// pantallas, el de la pista del cursor. Aquí también "se quedan" y el clic
static int stickTrack_ = -1;
static int volSaveLv_ = -1;              // trk2als: el volumen por guardar
static unsigned long volSaveAt_ = 0;
static int stickClickSeen_[2] = {0, 0};
void AppWindow::stickTick() {
    static unsigned long last = 0;
    static int cfgTick = 0;
    if ((cfgTick++ % 25) == 0) {   // el menú los cambia; aquí, por si vienen del config.xml
        const char *pv = Config::GetInstance()->GetValue("PALANCAS");
        chanchoStickMode = (pv && !strcasecmp(pv, "QUEDAN")) ? 1 : 0;
        chanchoStickSens = chanchoStickSensPct() / 100.0f;
    }
    ViewData *d = _viewData;
    SampleInstrument *si = 0;
    int ch = -1;
    if (d && d->project_) {
        Project *project = d->project_;
        I_Instrument *instr = 0;
        if (_currentView == (View *)_instrumentView) {
            instr = project->GetInstrumentBank()->GetInstrument(d->currentInstrument_);
            for (int k = 0; k < SONG_CHANNEL_COUNT; k++)
                if (project->GetTrackInstrument(k) == d->currentInstrument_) { ch = k; break; }
            // trk2als: un loop de audio: su pista (la del cursor, o donde suena)
            if (ch < 0 && d->songX_ >= 0 && d->songX_ < SONG_CHANNEL_COUNT && project->IsAudioChannel(d->songX_))
                ch = d->songX_;
            for (int k = 0; ch < 0 && k < SONG_CHANNEL_COUNT; k++)
                if (project->IsAudioChannel(k) && d->currentPlayChain_[k] == d->currentInstrument_) ch = k;
        } else {
            ch = (_currentView == (View *)_mixerView) ? d->mixerCol_ : d->songX_;   // (en la mixer, la pista donde estás)
            if (ch >= 0 && ch < SONG_CHANNEL_COUNT && project->TrackExists(ch)) {
                int owner = project->GetTrackInstrument(ch);
                if (project->IsAudioChannel(ch)) {   // trk2als: audio: el loop que suena (o el de la celda del cursor)
                    owner = d->currentPlayChain_[ch];
                    if (owner == 0xFF && ch == d->songX_) owner = d->song_->data_[ch + SONG_CHANNEL_COUNT * (d->songY_ + d->songOffset_)];
                    if (owner == 0xFF) owner = -1;
                }
                if (owner >= 0) instr = project->GetInstrumentBank()->GetInstrument(owner);
            } else ch = -1;
        }
        if (instr && instr->GetType() == IT_SAMPLE) si = (SampleInstrument *)instr;
    }
    if (si) si->StickSync();
    chanchoStickTarget = si ? (void *)si : 0;
    stickTrack_ = ch;
    unsigned long now = System::GetInstance()->GetClock();
    static int wobble = getenv("TRK_STICKWOBBLE") ? 1 : 0;   // (prueba sin consola: la palanca izquierda se mueve sola)
    if (wobble) chanchoStick[1] = 0.8f * sinf(now / 300.0f);
    float dt = (now - last) / 1000.0f;
    last = now;
    if (dt > 0.1f) dt = 0.1f;
    if (si && chanchoStickMode == 1 && !chanchoStickPaused) si->StickStay(ch, dt);
    // trk2als: en las demás pantallas, lo que mueven las palancas también se
    // graba (o se anota para capturar con la estrella)
    if (_instrumentView && _currentView != (View *)_instrumentView && !_overlayOn)
        _instrumentView->StickTickBackground(si, ch);
}

// trk2als: tema Lavanda (se cambia en config.xml)
GUIColor AppWindow::backgroundColor_(0x10, 0x10, 0x18);
GUIColor AppWindow::normalColor_(0xF0, 0xEE, 0xFA);
GUIColor AppWindow::borderColor_(0x8C, 0x9E, 0xFF);
GUIColor AppWindow::songviewfeColor_(0x60, 0x60, 0x7E);
GUIColor AppWindow::songview00Color_(0x3C, 0x3C, 0x52);
GUIColor AppWindow::highlightColor_(0xB8, 0xC3, 0xFF);
GUIColor AppWindow::highlight2Color_(0x8C, 0x9E, 0xFF);
GUIColor AppWindow::consoleColor_(0x00, 0xFF, 0x00);
GUIColor AppWindow::cursorColor_(0x8C, 0x9E, 0xFF);
GUIColor AppWindow::playColor_(0x8C, 0x9E, 0xFF);
GUIColor AppWindow::muteColor_(0xFF, 0x7A, 0x8A);
GUIColor AppWindow::rownumberColor_(0x60, 0x60, 0x7E);
GUIColor AppWindow::rownumber2Color_(0x8C, 0x9E, 0xFF);
GUIColor AppWindow::majorbeatColor_(0xB8, 0xC3, 0xFF);
GUIColor AppWindow::columnTitleColor_(0x8A, 0x88, 0xA8);

int AppWindow::charWidth_ = 8;
int AppWindow::charHeight_ = 8;

// #define _FORCE_SDL_EVENT_

#ifdef SDL2
static Uint32 splashDone(Uint32, void *) {
    SDL_Event e;
    memset(&e, 0, sizeof(e));
    e.type = SDL_WINDOWEVENT;
    e.window.event = SDL_WINDOWEVENT_EXPOSED;
    SDL_PushEvent(&e);
    return 0;
}
#endif

static void ProjectSelectCallback(View &v, ModalView &dialog) {

    SelectProjectDialog &spd = (SelectProjectDialog &)dialog;
    if (dialog.GetReturnCode() > 0) {
        Path selected = spd.GetSelection();
        instance->SaveLastProject(selected);
        instance->LoadProject(selected.GetPath().c_str());
    } else {
        System::GetInstance()->PostQuitMessage();
    }
};

void AppWindow::defineColor(const char *colorName, GUIColor &color) {

    Config *config = Config::GetInstance();
    const char *value = config->GetValue(colorName);
    if (value && strlen(value) >= 6) {
        unsigned char r;
        char2hex(value, &r);
        unsigned char g;
        char2hex(value + 2, &g);
        unsigned char b;
        char2hex(value + 4, &b);
        color = GUIColor(r, g, b);
    }
}

// trk2als: los colores del tema (config.xml + el tema elegido); la primera vez
// guarda los de fábrica para volver a ellos si un tema no trae alguno
void AppWindow::applyThemeColors() {
    static GUIColor *slot[15] = {&backgroundColor_, &normalColor_, &borderColor_, &songviewfeColor_,
                                 &songview00Color_, &highlightColor_, &highlight2Color_, &cursorColor_,
                                 &playColor_, &muteColor_, &rownumberColor_, &rownumber2Color_,
                                 &majorbeatColor_, &columnTitleColor_, &consoleColor_};
    static const char *key[15] = {"BACKGROUND", "FOREGROUND", "BORDER", "SONGVIEW_FE", "SONGVIEW_00",
                                  "HICOLOR1", "HICOLOR2", "CURSORCOLOR", "PLAYCOLOR", "MUTECOLOR",
                                  "ROWCOLOR1", "ROWCOLOR2", "MAJORBEAT", "COL_TITLE", "CONSOLE"};
    static int def[15][3];
    static bool saved = false;
    if (!saved) {
        saved = true;
        for (int i = 0; i < 15; i++) {
            def[i][0] = slot[i]->_r; def[i][1] = slot[i]->_g; def[i][2] = slot[i]->_b;
        }
    }
    for (int i = 0; i < 15; i++) {
        *slot[i] = GUIColor(def[i][0], def[i][1], def[i][2]);
        defineColor(key[i], *slot[i]);
    }
}

// cambia el tema y vuelve a dibujar todo
void AppWindow::ReloadTheme() {
    applyThemeColors();
    _shapes.clear();
    TrimShapeLayers(0);
    _shapesDirty = true;
    _isDirty = true;
    GUIWindow::Clear(backgroundColor_, true);
    Clear(true);
    if (_currentView) _currentView->SetDirty(true);
}

AppWindow *AppWindow::self_ = 0;

bool AppWindow::globalUndoCb(bool redo) { return self_ ? self_->globalUndo(redo) : false; }

// trk2als: el deshacer global, como en Live: Select + L deshace lo último que
// se hizo, en la pantalla que haya sido; te quedas donde estás. Cada pantalla
// guarda sus fotos; ViewData guarda el orden (de quién fue cada paso)
bool AppWindow::globalUndo(bool redo) {
    if (!_viewData) return false;
    if (_instrumentView) _instrumentView->KitFlush();   // (cambios del kit sin anotar: primero)
    std::vector<ViewData::UndoStep> &from = redo ? _viewData->redoLog_ : _viewData->undoLog_;
    std::vector<ViewData::UndoStep> &to = redo ? _viewData->undoLog_ : _viewData->redoLog_;
    while (!from.empty()) {
        ViewData::UndoStep u = from.back();
        from.pop_back();
        bool done = true;
        const char *where = "";
        View *owner = 0;
        switch (u.owner) {
        case ViewData::U_SES: if (_songView) _songView->Undo(redo); owner = _songView; where = "sesión"; break;
        case ViewData::U_MIX: if (_mixerView) _mixerView->Undo(redo); owner = (View *)_mixerView; where = "mixer"; break;
        case ViewData::U_CLIP:
            done = _clipView && _clipView->UndoGlobal(redo);
            owner = (View *)_clipView; where = "clip";
            break;
        case ViewData::U_SWAP:
            if (_instrumentView) _instrumentView->SwapFxChain(u.arg);
            owner = _instrumentView; where = "FX 1 <-> FX 2";
            break;
        default:   // U_INSTR, U_KIT, U_WAVE
            done = _instrumentView && _instrumentView->UndoGlobal(u.owner, u.instr, u.arg, redo);
            owner = _instrumentView;
            where = u.owner == ViewData::U_KIT ? "kit" : "instrumento";
            break;
        }
        if (!done) continue;   // (ese paso se juntó con otro o ya no existe: el siguiente)
        to.push_back(u);
        // (en otra pantalla: el aviso dice dónde)
        if (owner != _currentView || u.owner == ViewData::U_SWAP) {
            char msg[64];
            snprintf(msg, sizeof(msg), "%s: %s", redo ? "rehecho" : "deshecho", where);
            if (_currentView) _currentView->SetNotification(msg);
        }
        _isDirty = true;
        if (_currentView) _currentView->SetDirty(true);
        return true;
    }
    if (_currentView) {
        _currentView->SetNotification(redo ? "nada que rehacer" : "nada que deshacer");
        _currentView->SetDirty(true);
    }
    return true;
}

AppWindow::AppWindow(I_GUIWindowImp &imp) : GUIWindow(imp) {
    _loadDrawn = false; _loadN = 0; _loadTotal = 0;   // trk2als: pantalla de carga


    instance = this;
    InstrumentPresets::UndoUser();   // trk2als: lo que se movió a User regresa a su lugar (una vez)
    printf("[VERSION] compilado %s %s\n", __DATE__, __TIME__);   // trk2als: para saber en el registro qué versión corre
    fflush(stdout);

    // trk2als: pantalla de arranque
    {
        const char *hi = Config::GetInstance()->GetValue("HELPIDLE");
        _helpIdleMs = hi ? atoi(hi) : 0;   // trk2als: la ayuda va con L2+R2 (HELPIDLE para la de reposo)
        _overlayOn = _overlayDirty = _helpShown = false;
        _lastInput = System::GetInstance()->GetClock();
        View::lastInputMs_ = _lastInput;
        _swallow = 0;
        _helpMask = 0;
        _r2Solo = false;
        _l2Solo = false;
        for (int k = 0; k < 8; k++) _tocarCh[k] = -1;
#ifdef SDL2
        MidiKeys::GetInstance()->Start();   // trk2als: teclado / pads por USB
        AudioIO::Start();   // trk2als: la entrada de audio (Proyecto > Audio)
        SDL_AddTimer(50, audioTickTimer, 0);   // (AudioIO::Tick revisa cada medio segundo)
        MidiOut::Start();   // trk2als: el MIDI que sale (reloj)
        Surfaces::StartAll();   // trk2als: superficies que no son MIDI (Maschine Mikro, por USB HID)
        {   // trk2als: los botones de volumen de la consola (y el volumen de la vez pasada)
            const char *v = Config::GetInstance()->GetValue("VOLUMEN");
            SysVolume::Start(v ? atoi(v) : -1);
        }
#endif
        const char *sp = Config::GetInstance()->GetValue("SPLASH");
        int ms = sp ? atoi(sp) : 2000;
        _splashUntil = ms > 0 ? System::GetInstance()->GetClock() + ms : 0;
#ifdef SDL2
        // al terminar, un "expose" para que se dibuje la lista sin esperar un botón
        if (ms > 0) SDL_AddTimer(ms + 60, splashDone, 0);
#endif
        _splashDrawn = false;
    }

    // Init all members

    _statusLine[0] = 0;

    _currentView = 0;
    _viewData = 0;
    _songView = 0;
    _projectView = 0;
    _instrumentView = 0;
    _tableView = 0;
    _nullView = 0;
    _mixerView = 0;
    _clipView = 0;
    _grooveView = 0;
    _closeProject = 0;
    _loadAfterSaveAsProject = 0;
    _loadAfterResume = 0;
    _lastA = 0;
    _lastB = 0;
    _mask = 0;
    _bGesture = false;
    _selectFirst = false;
    colorIndex_ = CD_NORMAL;

    EventDispatcher *ed = EventDispatcher::GetInstance();
    ed->SetWindow(this);

    Status::Install(this);

    // Init midi services
    MidiService::GetInstance()->Init();

    applyThemeColors();

    GUIWindow::Clear(backgroundColor_);

    _nullView = new NullView((*this), 0);
    _currentView = _nullView;
    _nullView->SetDirty(true);

    Config *config = Config::GetInstance(); // Possible to disable autoloading
    const char *autoLoadEnabled = config->GetValue("AUTO_LOAD_LAST");
    bool shouldAutoLoad =
        (autoLoadEnabled && // trk2als: por omisión arranca en la lista de proyectos
         strcmp(autoLoadEnabled, "YES") == 0);

    SelectProjectDialog *spd = new SelectProjectDialog(*_currentView);
    Path lastProjectPath = GetLastProjectPath();
    if (shouldAutoLoad && lastProjectPath.Exists()) {
        Trace::Log("AppWindow", "Auto-loading last project: %s",
                   lastProjectPath.GetPath().c_str());
        _newProjectToLoad = lastProjectPath.GetPath().c_str();
        _loadAfterResume = true;
        delete spd;
    } else { // Show project selection dialog
        _currentView->DoModal(spd, ProjectSelectCallback);
    }

    memset(_shapeCells, 0, sizeof(_shapeCells));
    memset(_prevShapeCells, 0, sizeof(_prevShapeCells));
    _shapesDirty = true;
    _prevShapesOn = false;
    _prevViewShapesOn = false;
    _layer = 0;
    memset(_charScreen, ' ', 1200);
    memset(_preScreen, ' ', 1200);
    memset(_charScreenProp, 0, 1200);
    memset(_preScreenProp, 0, 1200);

    Redraw();
};

AppWindow::~AppWindow() { MidiService::GetInstance()->Close(); }

void AppWindow::DrawString(const char *utf8, GUIPoint &pos,
                           GUITextProperties &props, bool force) {
    // trk2als: tildes y ñ (UTF-8 -> la letra de 256)
    std::string latin = ToLatin1(utf8);
    const char *string = latin.c_str();

    // we know we don't have mode than 40 chars

    char buffer[41];
    int len = strlen(string);
    int offset = (pos._x < 0) ? -pos._x / 8 : 0;
    len -= offset;
    int available = 40 - ((pos._x < 0) ? 0 : pos._x);
    len = MIN(len, available);
    memcpy(buffer, string + offset, len);
    buffer[len] = 0;

    NAssert((pos._x < 40) && (pos._y < 30));
    int index = pos._x + 40 * pos._y;
    memcpy(_charScreen + index, buffer, len);
    unsigned char prop = colorIndex_ + (props.invert_ ? PROP_INVERT : 0);
    memset(_charScreenProp + index, prop, len);
};

void AppWindow::Clear(bool all) {
    memset(_charScreen, ' ', 1200);
    memset(_charScreenProp, 0, 1200);
    if (all) {
        memset(_preScreen, ' ', 1200);
        memset(_preScreenProp, 0, 1200);
    };
};

void AppWindow::ClearRect(GUIRect &r) {

    int x = r.Left();
    int y = r.Top();
    int w = r.Width();
    int h = r.Height();

    unsigned char *st = _charScreen + x + (40 * y);
    unsigned char *pr = _charScreenProp + x + (40 * y);
    for (int i = 0; i < h; i++) {
        for (int j = 0; j < w; j++) {
            *st++ = ' ';
            *pr++ = 0;
        }
        st += (40 - w);
        pr += (40 - w);
    }
};

//
// Redraws the screen and flush it.
//

void AppWindow::Redraw() {

    SysMutexLocker locker(drawMutex_);

    if (_currentView) {
        _currentView->Redraw();
        Invalidate();
    }
};

//
// Flush current screen to display
//

void AppWindow::Flush() {
    struct StageF { StageF() { AudioWatchStage("pintar"); } ~StageF() { AudioWatchStage("libre"); } } stageF;

    SysMutexLocker locker(drawMutex_);

    Lock();
    long flushStart = System::GetInstance()->GetClock();

    if (_loadDrawn && !(_splashUntil && System::GetInstance()->GetClock() < _splashUntil)) {   // trk2als: terminó la pantalla de carga: todo se vuelve a dibujar
        _loadDrawn = false;
        memset(_preScreen, 0xFE, sizeof(_preScreen));
        _shapesDirty = true;
        GUIColor bg0 = GetColor(CD_BACKGROUND);
        GUIRect all0(0, 0, 640, 480);
        GUIWindow::FillRoundRect(all0, 0, bg0);
    }
    // trk2als: mientras dura la pantalla de arranque no se dibuja nada más
    if (_splashUntil) {
        if (SupportsShapes() && System::GetInstance()->GetClock() < _splashUntil) {
            if (!_splashDrawn) {
                drawSplash();
                _splashDrawn = true;
                GUIWindow::Flush();
            }
            Unlock();
            return;
        }
        _splashUntil = 0;           // terminó: todo se vuelve a dibujar
        memset(_preScreen, 0xFE, sizeof(_preScreen));
        _shapesDirty = true;
        GUIColor bg = GetColor(CD_BACKGROUND);
        GUIRect all(0, 0, 640, 480);
        GUIWindow::FillRoundRect(all, 0, bg);
    }

    GUITextProperties props;
    GUIPoint pos;

    ColorDefinition color = (ColorDefinition)-1;
    pos._x = 0;
    pos._y = 0;

    int count = 0;

    // trk2als: celdas tapadas por figuras. Las figuras no se dibujan si hay un
    // diálogo encima o si la plataforma no sabe dibujarlas.
    // trk2als: celdas tapadas por figuras. Las de la pantalla no se dibujan si
    // hay una ventana de rejilla encima (las ventanas con figuras sí las dejan
    // ver) o si la plataforma no sabe dibujarlas.
    bool shapesOn = !_shapes.empty() && SupportsShapes() && _currentView &&
                    _currentView->ModalChainShapes();
    bool layersOn = false;
    if (SupportsShapes())
        for (int l = 1; l < 4; l++) if (!_layers[l].empty()) layersOn = true;
    memset(_shapeCells, 0, sizeof(_shapeCells));
    if (shapesOn) markCells(_shapes);
    if (layersOn) for (int l = 1; l < 4; l++) markCells(_layers[l]);
    // trk2als: el aviso de abajo (en todas las pantallas, donde la Session lo
    // pone): una franja con fondo encima de todo; tapa las filas 27 a 29
    std::string notice;
    bool noticeOn = SupportsShapes() && _currentView && _currentView->NoticeText(notice);
    // (el clip y el instrumento lo escriben encima de lo suyo, sin franja)
    int noticeX = 0, noticeY = 0, noticeW = 36;
    bool noticeOver = noticeOn && _currentView->NoticePos(noticeX, noticeY, noticeW);
    static bool prevNoticeOver = false;
    if (noticeOn && !noticeOver)
        for (int cell = 27 * 40; cell < 1200; cell++) _shapeCells[cell] = true;
    bool anyOn = shapesOn || layersOn || noticeOn;
    // (el aviso encima de las figuras se mezcla con ellas: para volver a
    // ponerlo hay que repintar lo de abajo. Antes eso era en cada cuadro
    // mientras se veía el aviso: en INS, al editar, más de la mitad del
    // tiempo dibujando. Ahora solo cuando cambia, aparece o se quita)
    static std::string prevNoticeKey;
    static bool noticeRedo = false;
    std::string noticeKey;
    if (noticeOver) {
        char pk[32];
        snprintf(pk, sizeof(pk), "%d,%d,%d|", noticeX, noticeY, noticeW);
        noticeKey = pk + notice;
    }
    if (noticeKey != prevNoticeKey || noticeRedo) _shapesDirty = true;
    prevNoticeKey = noticeKey;
    noticeRedo = false;
    prevNoticeOver = noticeOver;

    // Las celdas tapadas solo se redibujan si las figuras cambiaron o si cambió
    // el texto de alguna de ellas (entonces se repinta todo el bloque de figuras)
    if (anyOn != _prevShapesOn || shapesOn != _prevViewShapesOn) _shapesDirty = true;
    if (!_shapesDirty) {
        for (int cell = 0; cell < 1200; cell++) {
            if ((_shapeCells[cell] || _prevShapeCells[cell]) &&
                (_charScreen[cell] != _preScreen[cell] ||
                 _charScreenProp[cell] != _preScreenProp[cell])) {
                _shapesDirty = true;
                break;
            }
        }
    }

    unsigned char *current = _charScreen;
    unsigned char *previous = _preScreen;
    unsigned char *currentProp = _charScreenProp;
    unsigned char *previousProp = _preScreenProp;
    for (int y = 0; y < 30; y++) {
        for (int x = 0; x < 40; x++) {
            int cell = x + 40 * y;
            bool covered = _shapeCells[cell];
            bool dirty = (*current != *previous) || (*currentProp != *previousProp) ||
                         ((covered || _prevShapeCells[cell]) && _shapesDirty);
#ifdef _LGPT_NO_SCREEN_CACHE_
            dirty = true;
#endif
            if (dirty) {
                props.invert_ = (*currentProp & PROP_INVERT) != 0;
                if (((*currentProp) & 0x7F) != color) {
                    color = (ColorDefinition)((*currentProp) & 0x7F);
                    GUIColor gcolor = GetColor(color);
                    GUIWindow::SetColor(gcolor);
                }
                if (covered) {
                    // solo el fondo; el texto va encima de las figuras
                    GUIRect r(x * 16, y * 16, x * 16 + 16, y * 16 + 16);
                    GUIColor bg = GetColor(CD_BACKGROUND);
                    GUIWindow::FillRoundRect(r, 0, bg);
                } else {
                    GUIWindow::DrawChar(*current, pos, props);
                }
                count++;
            }
            current++;
            previous++;
            currentProp++;
            previousProp++;
            pos._x += AppWindow::charWidth_;
        }
        pos._y += AppWindow::charHeight_;
        pos._x = 0;
    }

    if (anyOn && _shapesDirty) {
        if (shapesOn) paintShapes(_shapes);
        // el texto de la rejilla que cae sobre figuras, encima de ellas
        for (int cell = 0; cell < 1200; cell++) {
            if (!_shapeCells[cell]) continue;
            unsigned char ch = _charScreen[cell];
            unsigned char prop = _charScreenProp[cell];
            GUIColor fg = GetColor((ColorDefinition)(prop & 0x7F));
            int x = (cell % 40) * 16, y = (cell / 40) * 16;
            if (prop & PROP_INVERT) {
                GUIRect r(x, y, x + 16, y + 16);
                GUIWindow::FillRoundRect(r, 0, fg);
                fg = GetColor(CD_BACKGROUND);
            }
            if (ch != ' ') {
                char str[2] = {(char)ch, 0};
                GUIPoint p(x, y);
                GUIWindow::BlendText(str, p, fg, 1);
            }
        }
        // las ventanas con figuras, encima de todo lo de abajo
        if (layersOn) for (int l = 1; l < 4; l++) paintShapes(_layers[l]);
    }
    if (noticeOn) {
        GUIColor bg = GetColor(CD_BACKGROUND), fg = GetColor(CD_NORMAL);
        if (!noticeOver) {
            GUIRect band(0, 432, 640, 480);
            GUIWindow::FillRoundRect(band, 0, bg);
        }
        // siempre con la letra grande: si no cabe en una línea, en dos (se
        // corta entre palabras); más de dos, se recorta
        const size_t W = noticeOver ? (size_t)(noticeW < 8 ? 8 : noticeW) : 36;
        std::string l1 = notice, l2;
        size_t nl = notice.find('\n');
        if (nl != std::string::npos) { l1 = notice.substr(0, nl); l2 = notice.substr(nl + 1); }
        else if (notice.size() > W) {
            size_t cut = notice.rfind(' ', W);
            if (cut == std::string::npos || cut < W / 2) cut = W;
            l1 = notice.substr(0, cut);
            l2 = notice.substr(cut);
        }
        while (!l2.empty() && l2[0] == ' ') l2.erase(0, 1);
        if (l1.size() > W) l1 = l1.substr(0, W);
        if (l2.size() > W) l2 = l2.substr(0, W - 2) + "..";
        if (noticeOver && !_shapesDirty) {
            // no se repintó lo de abajo: el aviso sigue ahí (si alguna letra
            // de la rejilla lo pisó, se pone completo en el siguiente cuadro)
            if (count > 0) noticeRedo = true;
        } else if (noticeOver) {
            // encima de lo que haya: la letra con un borde del color del fondo
            // para que se lea sobre las notas o la onda. trk2als: en un tema
            // claro, al revés: letra clara con borde de tinta (si no, la letra
            // negra con borde blanco se veía doble sobre la onda oscura)
            if (bg._r + bg._g + bg._b > fg._r + fg._g + fg._b) { GUIColor t = bg; bg = fg; fg = t; }
            for (int line = 0; line < 2; line++) {
                const std::string &t = line ? l2 : l1;
                if (t.empty()) continue;
                int ty = (line || l2.empty()) ? noticeY : noticeY - 20;
                for (int dy = -2; dy <= 2; dy += 2)
                    for (int dx = -2; dx <= 2; dx += 2) {
                        if (!dx && !dy) continue;
                        GUIPoint q(noticeX + dx, ty + dy);
                        GUIWindow::BlendText(t.c_str(), q, bg, 1);
                    }
                GUIPoint q(noticeX, ty);
                GUIWindow::BlendText(t.c_str(), q, fg, 1);
            }
        } else {
        GUIPoint p(44, l2.empty() ? 450 : 436);
        GUIWindow::BlendText(l1.c_str(), p, fg, 1);
        if (!l2.empty()) { p._y = 456; GUIWindow::BlendText(l2.c_str(), p, fg, 1); }
        }
    }
    // trk2als: la ayuda va encima de todo (rejilla y figuras)
    if (_overlayOn && (_overlayDirty || count > 0 || (anyOn && _shapesDirty))) {
        for (size_t i = 0; i < _overlay.size(); i++) {
            Shape &sh = _overlay[i];
            if (sh.type == 0) {
                GUIRect r(sh.x, sh.y, sh.x + sh.w, sh.y + sh.h);
                if (sh.thick > 0)
                    GUIWindow::FrameRoundRect(r, sh.radius, sh.thick, sh.color);
                else
                    GUIWindow::FillRoundRect(r, sh.radius, sh.color);
            } else {
                GUIPoint p(sh.x, sh.y);
                GUIWindow::BlendText(sh.text.c_str(), p, sh.color, sh.scale);
            }
        }
        _overlayDirty = false;
    }
    memcpy(_prevShapeCells, _shapeCells, sizeof(_shapeCells));
    bool repainted = _shapesDirty;
    _shapesDirty = false;
    _prevShapesOn = anyOn;
    _prevViewShapesOn = shapesOn;

    long flushEnd = System::GetInstance()->GetClock();
    GUIWindow::Flush();
    Unlock();
    {   // trk2als: cuánto cuesta dibujar, al registro (log.txt) cada 10 s
        // mientras suena: para ver en la consola si una pantalla tira de más
        static unsigned long t0 = 0, ms = 0;
        static int n = 0;
        unsigned long now = System::GetInstance()->GetClock();
        if (repainted) { n++; ms += now - (unsigned long)flushStart; }
        if (!t0) t0 = now;
        if (now - t0 >= 10000) {
            Player *pl = Player::GetInstance();
            if (pl && pl->IsRunning() && n > 0) {
                const char *vn = (_currentView == (View *)_mixerView) ? "MIX" : (_currentView == (View *)_songView) ? "SES" :
                                 (_currentView == (View *)_clipView) ? "CLP" : (_currentView == (View *)_instrumentView) ? "INS" : "otra";
                printf("[DIBUJO] %s: %d repintadas en 10 s, %lu ms en total (%lu%% del tiempo) figuras %d/%d/%d/%d\n",
                       vn, n, ms, ms / 100, (int)_shapes.size(), (int)_layers[1].size(), (int)_layers[2].size(), (int)_layers[3].size());
                fflush(stdout);
            }
            t0 = now; n = 0; ms = 0;
        }
    }
    (void)flushEnd;
    memcpy(_preScreen, _charScreen, 1200);
    memcpy(_preScreenProp, _charScreenProp, 1200);
};

// trk2als: un proyecto nuevo trae un sonido al azar en cada pista, cada uno
// de su etiqueta (como el Move): DRUMS un kit, BASS bass, HARMONY keys / pad /
// chord / pluck, LEAD lead / pluck. (En el plugin no: cada pista de Live trae el suyo)
#ifndef CHANCHO_PLUGIN
static void kitsIn(const std::string &folder, std::vector<std::string> &out) {
    std::vector<std::string> folders, presets;
    InstrumentPresets::ListFolder(folder, folders, presets);
    for (size_t i = 0; i < presets.size(); i++)
        if (InstrumentPresets::KindOf(folder + "/" + presets[i]) == InstrumentPresets::PK_KIT)
            out.push_back(folder + "/" + presets[i]);
    for (size_t i = 0; i < folders.size(); i++) kitsIn(folder + "/" + folders[i], out);
}

static void fillNewProject(Project *project) {
    srand((unsigned)System::GetInstance()->GetClock() ^ (unsigned)time(0));
    static const int bass[1] = {0}, harm[4] = {3, 4, 5, 2}, lead[2] = {1, 2};
    const int *tags[4] = {0, bass, harm, lead};
    const int ntags[4] = {0, 1, 4, 2};
    SoundLauncher *launcher = SoundLauncher::Current();
    for (int ch = 0; ch < 4; ch++) {
        if (!project->TrackExists(ch)) continue;
        std::vector<std::string> pick;
        if (ch == 0) { kitsIn(InstrumentPresets::KindFolder(InstrumentPresets::PK_KIT), pick); kitsIn(InstrumentPresets::UserFolder(), pick); }
        else
            for (int k = 0; k < ntags[ch]; k++) {
                std::vector<std::string> v;
                InstrumentPresets::ListByTag(tags[ch][k], -1, v);
                pick.insert(pick.end(), v.begin(), v.end());
            }
        if (pick.empty()) continue;
        std::string name = pick[(size_t)(rand() % (int)pick.size())];
        int owner = project->GetTrackInstrument(ch);
        I_Instrument *in = owner >= 0 ? project->GetInstrumentBank()->GetInstrument(owner) : 0;
        if (!in || in->GetType() != IT_SAMPLE) continue;
        if (!InstrumentPresets::Prepare(name) || !InstrumentPresets::Load((SampleInstrument *)in, name)) continue;
        InstrumentPresets::ApplyTrack(name, ch);
        project->SetTrackName(ch, SoundLauncher::DisplayName(name).c_str());
        if (launcher) launcher->SetPreset(owner, name);
        Trace::Log("NUEVO", "pista %d: %s", ch + 1, name.c_str());
    }
}
#endif

// trk2als: la memoria que ocupa Chancho ahora (MB), para el registro de la carga
static int rssMB() {
#if defined(__linux__)
    int fd = open("/proc/self/statm", O_RDONLY);   // (fopen aquí puede ser el del FileSystem)
    if (fd < 0) return 0;
    char b[128] = {0};
    int n = read(fd, b, sizeof(b) - 1);
    close(fd);
    long total = 0, res = 0;
    if (n > 0 && sscanf(b, "%ld %ld", &total, &res) == 2) return int(res * (sysconf(_SC_PAGESIZE) / 1024) / 1024);
#endif
    return 0;
}

void AppWindow::LoadProject(const Path &p) {
    Trace::Log("LoadProject", "%s\n", p.GetPath().c_str());
    _root = p;

    _closeProject = false;
    _loadAfterSaveAsProject = false;

    PersistencyService *persist = PersistencyService::GetInstance();

    TablePlayback::Reset();

    Path::SetAlias("project", _root.GetPath().c_str());
    Path::SetAlias("samples", "project:samples");
#if defined(__unix__) || defined(__APPLE__)
    {   // trk2als: la carpeta recuerda cuándo se abrió (el navegador dice "hace 3 horas")
        Path r(_root);
        std::string c = r.GetCanonicalPath();
        utime(c.c_str(), NULL);
    }
#endif

    // Load the sample pool

    SamplePool *pool = SamplePool::GetInstance();

    // trk2als: pantalla de carga: cada audio avisa antes de leerse
    unsigned long loadT0 = System::GetInstance()->GetClock();
    {
        std::string n = _root.GetName();
        if (n.compare(0, 8, "chancho_") == 0) n = n.substr(8);
        for (size_t k = 0; k < n.size(); k++) n[k] = toupper((unsigned char)n[k]);
        _loadName = n;
        _loadN = 0;
        _loadTotal = pool->CountToLoad();
        drawLoading("Cargando audios", "");
        SamplePool::SetProgress(loadProgress);
    }

    unsigned int load_result = pool->Load();
    // trk2als: y los que el proyecto usa desde la librería o los presets
    int missingSamples = pool->LoadRefs();
    SamplePool::SetProgress(0);
    unsigned long loadT1 = System::GetInstance()->GetClock();

    Surfaces::ProjectChanged();   // trk2als: y empiezan desde el inicio con el nuevo
    Project *project = new Project();

    bool succeeded = persist->Load();
    if (!succeeded) {
        project->GetInstrumentBank()->AssignDefaults();
    };

    // Project

    WatchedVariable::Disable();

    project->GetInstrumentBank()->Init();

    WatchedVariable::Enable();

    {   // trk2als: pantalla de carga, segunda parte: los loops en complex dejan
        // listos sus búferes y hay motores ya hechos para la primera vez que suenen
        _loadN = _loadTotal;
        drawLoading("Preparando", "");
        int mb0 = rssMB();
        int cx = 0, nk[3] = {0, 0, 0};
        InstrumentBank *bank = project->GetInstrumentBank();
        for (int i = 0; i < MAX_INSTRUMENT_COUNT; i++) {
            I_Instrument *in = bank->GetInstrument(i);
            if (!in || in->GetType() != IT_SAMPLE) continue;
            int k = ((SampleInstrument *)in)->PrepareComplex();
            if (k) { cx++; nk[k]++; }
        }
        // trk2als: cada loop se queda con sus motores (el que suena y el de la
        // cola al relanzarse): hacen falta dos por loop, del tipo de su audio.
        // En la consola, con 35 loops y 18 hechos, los demás se creaban al
        // lanzar cada escena y ese bloque llegaba tarde. (Tope: 48 por tipo)
        if (cx) {
            int m = nk[1] ? 2 * nk[1] + 2 : 0, st = nk[2] ? 2 * nk[2] + 2 : 0;
            WarpStretch::Prepare(m > 48 ? 48 : m, st > 48 ? 48 : st);
        }
        unsigned long loadT2 = System::GetInstance()->GetClock();
        Trace::Log("CARGA", "%d audios en %lu ms; %d loops en complex (%d mono, %d estereo) preparados en %lu ms, %d MB (total %d MB)", _loadTotal,
                   loadT1 - loadT0, cx, nk[1], nk[2], loadT2 - loadT1, rssMB() - mb0, rssMB());
    }

    ApplicationCommandDispatcher::GetInstance()->Init(project);

    // Create view data

    _viewData = new ViewData(project);
    self_ = this;
    _viewData->globalUndo_ = &AppWindow::globalUndoCb;   // trk2als: el deshacer global

    // Create & observe the player
    Player *player = Player::GetInstance();
    bool playerOK = player->Init(project, _viewData);
    player->AddObserver(*this);

    // Create the controller
    UIController *controller = UIController::GetInstance();
    controller->Init(project, _viewData);

    // Create & observe all views
    _songView = new SongView((*this), _viewData, _root.GetName().c_str());
    _songView->AddObserver((*this));



    _projectView = new ProjectView((*this), _viewData);
    _projectView->AddObserver((*this));

    _instrumentView = new InstrumentView((*this), _viewData);
    _instrumentView->AddObserver((*this));

    _tableView = new TableView((*this), _viewData);
    _tableView->AddObserver((*this));

    _grooveView = new GrooveView((*this), _viewData);
    _grooveView->AddObserver(*this);

    _mixerView = new MixerView((*this), _viewData);
    _mixerView->AddObserver(*this);

    _clipView = new ClipView((*this), _viewData);
    _clipView->AddObserver(*this);

    _currentView = _songView;
#ifndef CHANCHO_PLUGIN
    if (!succeeded) fillNewProject(project);   // trk2als: un proyecto nuevo: sus 4 sonidos al azar
#endif
    if (missingSamples > 0) {   // trk2als: se movió o borró algo de la librería
        char m[96];
        snprintf(m, sizeof(m), "%s\nSe movieron o borraron de la\nlibrería o de los presets",
                 missingSamples == 1 ? "Falta 1 sample" : "Faltan samples");
        if (missingSamples > 1) {
            char t[32];
            snprintf(t, sizeof(t), "Faltan %d samples", missingSamples);
            snprintf(m, sizeof(m), "%s\nSe movieron o borraron de la\nlibrería o de los presets", t);
        }
        MessageBox *mb = new MessageBox(*_songView, m, MBBF_OK);
        _songView->DoModal(mb);
    }
    _currentView->OnFocus();

    if (!playerOK) {
        MessageBox *mb =
            new MessageBox(*_songView, "Failed to initialize audio", MBBF_OK);
        _songView->DoModal(mb);
    }

    // Report on sample & SoundFont load fails
    if (load_result) {
      const char *err_str = (load_result == SLOAD_ERR_MAX_SAMPLES) ? "Maximum number of samples exceeded"
	: (load_result == SLOAD_ERR_MAX_SOUNDFONTS) ? "Maximum number of SoundFonts exceeded"
	: (load_result == SLOAD_ERR_MAX_SAMPLES | SLOAD_ERR_MAX_SOUNDFONTS) ? "Maximum number of samples and SoundFonts exceeded"	
	: (load_result == SLOAD_ERR_INVALID_DIR) ? "Sample directory could not be opened"
	: "Unknown error loading sample pool";
      Trace::Error(err_str) ;
      MessageBox *mb =
            new MessageBox(*_currentView, err_str);	  
    _currentView->DoModal(mb);
    }
    
    Redraw();
}

void AppWindow::CloseProject() {

    _closeProject = false;
    Surfaces::ProjectChanged();   // trk2als: las superficies olvidan el proyecto que se va
    Player *player = Player::GetInstance();
    player->Stop();
    player->RemoveObserver(*this);

    player->Reset();

    SamplePool *pool = SamplePool::GetInstance();
    pool->Reset();

    TableHolder::GetInstance()->Reset();
    TablePlayback::Reset();

    ApplicationCommandDispatcher::GetInstance()->Close();

    SAFE_DELETE(_songView);
    SAFE_DELETE(_projectView);
    SAFE_DELETE(_instrumentView);
    SAFE_DELETE(_tableView);
    SAFE_DELETE(_clipView);

    UIController *controller = UIController::GetInstance();
    controller->Reset();

    SAFE_DELETE(_viewData);

    _currentView = _nullView;
    _nullView->SetDirty(true);

    SelectProjectDialog *spd = new SelectProjectDialog(*_currentView);
    _currentView->DoModal(spd, ProjectSelectCallback);
};

AppWindow *AppWindow::Create(GUICreateWindowParams &params) {
    I_GUIWindowImp &imp =
        I_GUIWindowFactory::GetInstance()->CreateWindowImp(params);
    AppWindow *w = new AppWindow(imp);
    return w;
};

static unsigned long s_lastEventRedraw = 0;   // trk2als: el último redibujo por un botón
static bool s_redrawPending = false;

void AppWindow::SetDirty() { _isDirty = true; };

bool AppWindow::onEvent(GUIEvent &event) {
    AudioWatchStage("boton");

    // We need to tell the app to quit once we're out of the
    // mixer lock, otherwise the windows driver will never return

    _shouldQuit = false;

    _isDirty = false;

    unsigned short v = 1 << event.GetValue();

    MixerService *sm = MixerService::GetInstance();
    sm->Lock();

    switch (event.GetType()) {

    case ET_PADBUTTONDOWN: {
        _lastInput = System::GetInstance()->GetClock();
        View::lastInputMs_ = _lastInput;
        // trk2als: sin salida de audio, A (donde sea) lleva a elegirla
        if (AudioIO::OutputOff() && (v & (1 << EPBT_A)) && _projectView && _currentView &&
            _currentView != (View *)_projectView && !_overlayOn && !_currentView->HasModal()) {
            ViewType vt = VT_PROJECT;
            ViewEvent ve(VET_SWITCH_VIEW, &vt);
            Update(*_currentView, &ve);
            _projectView->ShowAudio();
            _isDirty = true;
            break;
        }
        // trk2als: los gatillos y la estrella (el botón del frente) no llegan
        // a las pantallas:
        //   estrella: grabar (lo de Y + Start)   Select + estrella: capturar
        //   L2 + R2: modo tocar   Select + R2: la ayuda   L2 sola: pre-escucha
        //   R2 sola: libre
        if (v & ((1 << EPBT_L2) | (1 << EPBT_R2) | (1 << EPBT_HELP))) {
            bool again = (_helpMask & v) != 0;
            bool sel = (_mask & EPBM_SELECT) != 0;
            if (v & (1 << EPBT_R2)) { if (!again) _r2Solo = !(_helpMask & (1 << EPBT_L2)) && !_overlayOn && !sel; }
            else _r2Solo = false;
            if (v & (1 << EPBT_L2)) { if (!again) _l2Solo = !(_helpMask & (1 << EPBT_R2)) && !_overlayOn && !sel; }
            else _l2Solo = false;
            _helpMask |= v;
            bool combo = (_helpMask & (1 << EPBT_L2)) && (_helpMask & (1 << EPBT_R2));
            if (again) break;
            if (_overlayOn && (v & ((1 << EPBT_HELP) | (1 << EPBT_R2)))) {   // (la ayuda abierta: cierra)
                hideHelp();
                _isDirty = true;
                break;
            }
            if ((v & (1 << EPBT_R2)) && View::tocarOn_ && !sel && !combo) {   // modo tocar: R2 sostenido = acordes
                View::tocarChord_ = true;
                if (_currentView) _currentView->SetDirty(true);
            }
            if (combo) {
                _r2Solo = _l2Solo = false;
                View::tocarChord_ = false;
                if (_currentView && !_currentView->HasModal()) tocarToggle();
                _isDirty = true;
                break;
            }
            if ((v & (1 << EPBT_R2)) && sel) {   // Select + R2: la ayuda
                View::selChord_ = true;
                _r2Solo = false;
                if (_currentView && _currentView != _nullView && !_currentView->HasModal() &&
                    SupportsShapes() && !_currentView->GetHelpItems().empty()) showHelp();
                _isDirty = true;
                break;
            }
            if (v & (1 << EPBT_HELP)) {
                if (sel) { View::selChord_ = true; if (_currentView && !_currentView->HasModal()) captureNow(); }
                else if (_currentView == (View *)_instrumentView && !_currentView->HasModal() &&
                         _instrumentView->KitRecToggle()) {}   // trk2als: en un kit: un one shot en el pad
                else recordNow();
                _isDirty = true;
            }
            break;
        }
        _helpShown = false;
        if (_overlayOn) {   // trk2als: cierra la ayuda y nada más
            hideHelp();
            _swallow |= v;
            _isDirty = true;
            break;
        }
        bool repeat = (_mask & v) != 0;
        // trk2als: R2 sostenida + flecha en el clip: a la siguiente nota en esa dirección
        if ((_helpMask & (1 << EPBT_R2)) && !View::tocarOn_ && _currentView == (View *)_clipView &&
            !_currentView->HasModal() && (v & ((1 << EPBT_LEFT) | (1 << EPBT_RIGHT) | (1 << EPBT_UP) | (1 << EPBT_DOWN)))) {
            _r2Solo = false;
            int dx = (v & (1 << EPBT_RIGHT)) ? 1 : (v & (1 << EPBT_LEFT)) ? -1 : 0;
            int dy = (v & (1 << EPBT_UP)) ? 1 : (v & (1 << EPBT_DOWN)) ? -1 : 0;
            _clipView->JumpNote(dx, dy);
            _swallow |= v;   // (su soltar tampoco llega a la pantalla)
            _isDirty = true;
            break;
        }
        _mask |= v;
        if (_currentView)
            joyButton(v, true, repeat);
        break;
    }

    case ET_PADBUTTONUP:
        _lastInput = System::GetInstance()->GetClock();
        View::lastInputMs_ = _lastInput;
        if (v & ((1 << EPBT_L2) | (1 << EPBT_R2) | (1 << EPBT_HELP))) {
            _helpMask &= ~v;
            if ((v & (1 << EPBT_R2)) && _r2Solo) _r2Solo = false;   // (R2 sola: libre por ahora)
            if ((v & (1 << EPBT_R2)) && View::tocarChord_) {   // soltó R2: notas otra vez
                View::tocarChord_ = false;
                if (_currentView) _currentView->SetDirty(true);
            }
            // trk2als: L2 solo: las pre-escuchas, prendidas o apagadas (se recuerda)
            if ((v & (1 << EPBT_L2)) && _l2Solo) {
                _l2Solo = false;
                if (!_overlayOn && _currentView) {
                    bool on = !View::AuditionOn();
                    View::SetAuditionOn(on);
                    _currentView->SetNotification(on ? "pre-escucha: si" : "pre-escucha: no");
                    _currentView->SetDirty(true);
                    _isDirty = true;
                }
            }
            break;
        }
        if (_swallow & v) {   // el que cerró la ayuda
            _swallow &= ~v;
            break;
        }
        _mask &= (0xFFFF - v);
        if (_currentView)
            joyButton(v, false, false);
        break;

    case ET_SYSQUIT:
        _shouldQuit = true;
        break;

        /*		case ET_KEYDOWN:
            if
           (event.GetValue()==EKT_ESCAPE&&!Player::GetInstance()->IsRunning()) {
                if (_currentView!=_listView) {
                    CloseProject() ;
                    _isDirty=true ;
                } else {
                    System::GetInstance()->PostQuitMessage() ;
                };
            } ;*/

    default:
        break;
    }
    sm->Unlock();

    if (_shouldQuit) {
        onQuitApp();
    }
    if (_closeProject) {
        CloseProject();
        _isDirty = true;
    }
    if (_loadAfterSaveAsProject) {
        CloseProject();
        _isDirty = true;
        LoadProject(_newProjectToLoad.c_str());
    }
#ifdef _SHOW_GP2X_
    Redraw();
#else
    // trk2als: a lo más ~20 cuadros por segundo por botones: al mantener una
    // tecla (30 repeticiones por segundo) cada una redibujaba toda la pantalla
    // y en INS eso era casi todo el tiempo del procesador (y la consola se
    // calentaba). Lo que queda pendiente lo dibuja onUpdate en cuanto toca
    if (_isDirty) {
        unsigned long now = System::GetInstance()->GetClock();
        if (now - s_lastEventRedraw >= 50) {
            s_lastEventRedraw = now;
            s_redrawPending = false;
            Redraw();
        } else s_redrawPending = true;
    }
#endif
    return false;
};

void AudioLogFlush();   // trk2als: AudioOutDriver.cpp

// trk2als: el plugin de Live pone aquí lo que tiene que pasar en el hilo de
// la interfaz (en la consola no hay nada)
void (*g_chanchoHostTick)() = 0;

bool AppWindow::HostShowInstrument(int track) {
    if (!_viewData || !_viewData->project_ || !_instrumentView) return false;
    Project *pj = _viewData->project_;
    int ii = pj->GetTrackInstrument(track);
    if (ii < 0) return false;
    _viewData->songX_ = track;
    if (_currentView == (View *)_instrumentView && _viewData->currentInstrument_ == ii) return true;
    _viewData->currentInstrument_ = ii;
    ViewType vt = VT_INSTRUMENT;
    ViewEvent ve(VET_SWITCH_VIEW, &vt);
    Update(*_instrumentView, &ve);
    return true;
}

void AppWindow::HostDraw(View *v) {
    View *was = _currentView;
    if (v != was) {
        _shapes.clear();
        TrimShapeLayers(0);
        _shapesDirty = true;
        _currentView = v;
    }
    _isDirty = true;
    GUIWindow::Clear(backgroundColor_, true);
    Clear(true);
    v->SetDirty(true);
    Redraw();
    Flush();
    if (v != was) {
        _shapes.clear();
        TrimShapeLayers(0);
        _shapesDirty = true;
        _currentView = was;
    }
}

void AppWindow::onUpdate() {
    if (g_chanchoHostTick) g_chanchoHostTick();
    AudioWatchStage("registro");
    AudioLogFlush();   // trk2als: las líneas del audio se escriben desde aquí, no desde su hilo
    AudioWatchEvents();
    AudioWatchStage("warp");
    WarpCache::Service();
    AudioWatchStage("actualizar");   // trk2als: el pre-render pedido por el audio se copia aquí
    if (s_redrawPending && System::GetInstance()->GetClock() - s_lastEventRedraw >= 50) {
        s_redrawPending = false;
        s_lastEventRedraw = System::GetInstance()->GetClock();
        Redraw();
    }
    // trk2als: se acabó la pantalla de arranque: a dibujar lo de abajo (la
    // lista de proyectos) sin esperar a que se apriete un botón
    if (_splashUntil && System::GetInstance()->GetClock() >= _splashUntil) {
        if (_currentView) _currentView->SetDirty(true);
        Redraw();
        Flush();
    }
    // trk2als: Ableton Link (tempo y play/stop con la sesión)
    if (Player::GetInstance()) {
        Player *pl = Player::GetInstance();
        pl->LinkPoll();
        // si cambian los links conectados, se repinta (la barra y la ficha)
        static int lastLinks = -2;
        int links = pl->LinkOn() ? pl->LinkPeers() : -1;
        if (links != lastLinks) {
            lastLinks = links;
            // (se repinta ya: SetDirty solo se atiende cuando llega un botón)
            if (_currentView && _currentView != _nullView) Redraw();
        }
    }
    if (_currentView && _currentView->NoticeExpired()) {   // trk2als: se va el aviso de abajo
        _currentView->SetDirty(true);
        Redraw();
    }
    if (_currentView && _currentView->TickChain()) {   // trk2als
        _currentView->SetDirty(true);
        Redraw();
    }
    // trk2als: un slot con clip (nuevo, pegado, grabado, desde el Launchpad o
    // el Mikro) recupera su botón de stop para cuando vuelva a quedar vacío
    if (_viewData && _viewData->song_) {
        Song *sg = _viewData->song_;
        for (int i = 0; i < SONG_CHANNEL_COUNT * SONG_ROW_COUNT; i++)
            if (sg->noStop_[i] && sg->data_[i] != 0xFF) sg->noStop_[i] = 0;
    }
    // trk2als: un sonido lanzado sigue su camino aunque se esté en otra pantalla
    if (_songView && _currentView != _songView && _songView->Tick() && _currentView) {
        _currentView->SetDirty(true);   // la barrita del navegador (o lo que entró)
        Redraw();
    }
    // trk2als: pruebas: TRK_PRESETS=1 abre el navegador de sonidos al empezar
    {
        static bool once = false;
        const char *tp = getenv("TRK_PRESETS");
        if (!once && tp && *tp && _currentView == _songView && !_currentView->HasModal()) {
            once = true;
            // TRK_PRESETS=save: la de guardar un kit
            _currentView->DoModal(strcmp(tp, "save") == 0
                ? new PresetDialog(*_currentView, true, InstrumentPresets::PK_KIT)
                : new PresetDialog(*_currentView));
            _currentView->SetDirty(true);
            Redraw();
        }
    }
    if (_loadAfterResume) {
        _loadAfterResume = false;
        _isDirty = true;
        LoadProject(_newProjectToLoad.c_str());
        return;
    }

    // trk2als: pruebas sin teclado (p. ej. el binario de ARM en un emulador):
    // TRK_AUTOPLAY=segundos toca la Session desde el inicio y sale
    {
        static int autoplay = -2;
        static unsigned long autoStart = 0;
        if (autoplay == -2) {
            const char *e = getenv("TRK_AUTOPLAY");
            autoplay = e ? atoi(e) : -1;
        }
        if (autoplay > 0 && _currentView == _songView) {
            unsigned long now = System::GetInstance()->GetClock();
            if (autoStart == 0) {
                autoStart = now;
                Player::GetInstance()->OnSongStartButton(0, 7, false, false);
            } else if (now - autoStart > (unsigned long)autoplay * 1000) {
                autoplay = -1;
                Player::GetInstance()->Stop();
                System::GetInstance()->PostQuitMessage();
            }
        }
    }

    // trk2als: ayuda en reposo
    if (!_overlayOn && !_helpShown && _helpIdleMs > 0 && _currentView &&
        _currentView != _nullView && !_currentView->HasModal() && SupportsShapes() &&
        !(Player::GetInstance() && Player::GetInstance()->IsRunning()) && _mask == 0 &&
        System::GetInstance()->GetClock() - _lastInput > (unsigned long)_helpIdleMs &&
        !_currentView->GetHelpItems().empty()) {
        showHelp();
    }

    // Call AnimationUpdate periodically (~10-25Hz depending on frame rate)
    static unsigned int animTick = 0;
    // trk2als: grabar en vivo (Y + Start en la Session): las notas van al clip
    if (_viewData && _viewData->project_ && MidiCapture::RecState()) {
        const char *m;
        int bc;
        Clip before;
        if (MidiCapture::RecTick(_viewData, m, bc, before)) {
            if (_songView) _songView->CaptureCommit();   // Select + L en la Session lo quita
            if (bc >= 0 && _clipView) _clipView->PushUndo(bc, before);
            if (m && _currentView) _currentView->SetNotification(m);
            if (_currentView) _currentView->SetDirty(true);
            _isDirty = true;
        }
    }
    if (_songView) _songView->LaunchpadTick();   // trk2als: las luces del Launchpad
    {   // trk2als: MIDI in: sin nada escogido, el primero que se conectó
        std::string mi;
        std::string nt;
        bool any = MidiKeys::TakeNotice(nt);   // trk2als: se conectó / desconectó a media sesión
        MidiKeys::SavePorts();   // trk2als: los puertos dados de alta, a config.xml si algo cambió
        duckScan();
        if (MidiKeys::TakeAutoPick(mi) && _currentView) {
            char m[64];
            snprintf(m, sizeof(m), "MIDI in: %s", mi.c_str());
            _currentView->SetNotification(m);
            _currentView->SetDirty(true);
            _isDirty = true;
        } else if (any && _currentView) {
            _currentView->SetNotification(nt.c_str());
            _currentView->SetDirty(true);
            _isDirty = true;
        }
    }
    {   // trk2als: se movió el volumen de la consola: se dice cuánto quedó
        int lv;
        if (SysVolume::Changed(lv) && _currentView && lv >= 0) {
            char m[40];
            if (lv == 0) snprintf(m, sizeof(m), "Volumen: silencio");
            else if (lv >= SysVolume::TOP) snprintf(m, sizeof(m), "Volumen 100%% +%d (al máximo)", SysVolume::EXTRA);
            else if (lv > SysVolume::LEVELS) snprintf(m, sizeof(m), "Volumen 100%% +%d", lv - SysVolume::LEVELS);
            else if (lv == SysVolume::LEVELS) snprintf(m, sizeof(m), "Volumen 100%%");
            else snprintf(m, sizeof(m), "Volumen %d%%", lv * 100 / SysVolume::LEVELS);
            _currentView->SetNotification(m);
            _currentView->SetDirty(true);
            _isDirty = true;
            volSaveLv_ = lv;
            volSaveAt_ = System::GetInstance()->GetClock() + 1500;
        }
        // se guarda en config.xml cuando dejas de moverlo (para la próxima vez)
        if (volSaveLv_ >= 0 && System::GetInstance()->GetClock() > volSaveAt_) {
            char b[8];
            snprintf(b, sizeof(b), "%d", volSaveLv_);
            Config::GetInstance()->SetPersistent("VOLUMEN", b);
            volSaveLv_ = -1;
        }
    }
    tocarTick();   // trk2als: el rasgueo
    if ((animTick++ % 2) == 0) {  // every 2nd call, roughly 25Hz at 50Hz main loop
        stickTick();
        if (_currentView) {
            // trk2als: el audio dibuja la posición (OnPlayerUpdate) con este
            // mismo candado: sin él, los dos pisaban la lista de figuras
            SysMutexLocker locker(drawMutex_);
            // trk2als: el clic de una palanca. Con la palanca empujada, en
            // cualquier pantalla: fija lo que suena. Select + clic: mapear la
            // caja donde estás (en el instrumento) o el envío (en la mixer).
            // B + A + clic en el instrumento: fuera sus curvas
            for (int p = 0; p < 2; p++) {
                int c = chanchoStickClick[p];
                if (c == stickClickSeen_[p]) continue;
                stickClickSeen_[p] = c;
                if (_overlayOn || !_instrumentView) continue;
                bool inInstr = _currentView == (View *)_instrumentView;
                if (View::physMask_ & EPBM_SELECT) {
                    View::selChord_ = true;   // (al soltar Select no es un toque)
                    if (inInstr && chanchoStickTarget) _instrumentView->StickClick(p, stickTrack_);
                    else if (_currentView == (View *)_mixerView) _mixerView->StickClick(p);
                    else _currentView->SetNotification("mapear: en el instrumento o la mixer");
                } else if (const char *bm = _currentView->StickBA(p)) {   // B + A sostenidos (Session, clip)
                    _currentView->SetNotification(bm);
                } else if (inInstr && _instrumentView->StickDelete(p)) {
                } else {
                    const char *m = _instrumentView->StickFixAny(p, chanchoStickTarget, stickTrack_);
                    if (m) _currentView->SetNotification(m);
                }
                _currentView->SetDirty(true);
                _isDirty = true;
            }
            _currentView->AnimationUpdate();
            if (!_overlayOn) _currentView->RefreshTopBar();   // trk2als: la marquesina de la barra
        }
    }
    Flush();
}

void AppWindow::LayoutChildren() {};

/************************************************************
 trk2als: botones como en Joy2Live / LSDJ

   Select + flechas   pantallas, como el R + flechas de LGPT
   Select + A         pegar          (L + A de LGPT)
   Select, B          marcar / clonar (L + B de LGPT)
   Select + Start     detener        (R + Start de LGPT)
   ← + Select + Start detener todo
   ← + Start          tocar la fila  (L + Start de LGPT)
   B, luego Select    mute (suelta B primero para dejarlo fijo)
   B, luego Start     solo (igual)
 Los atajos de LGPT con L y R siguen funcionando.
 ************************************************************/

// un paso de LGPT: R + flecha (y soltar)
// trk2als: ¿qué pad dispara el DUCK? (un kit de alguna pista; si ninguno, los
// DUCK comprimen su propia pista). Se revisa unas 3 veces por segundo
void AppWindow::duckScan() {
    static unsigned long last = 0;
    unsigned long now = System::GetInstance()->GetClock();
    if (now - last < 300) return;
    last = now;
    Project *pj = _viewData ? _viewData->project_ : 0;
    bool on = false;
    int dtr = -1;
    if (pj) {
        InstrumentBank *bank = pj->GetInstrumentBank();
        for (int t = 0; t < 8 && !on; t++) {
            int ii = pj->GetTrackInstrument(t);
            if (ii < 0) continue;
            I_Instrument *in = bank->GetInstrument(ii);
            if (!in || in->GetType() != IT_SAMPLE) continue;
            SampleInstrument *si = (SampleInstrument *)in;
            int note = si->DuckPad();
            if (note < 0) continue;
            on = true;
            dtr = t;
            InsertFx::SetDuckLabel(InstrumentView::PadAbbrev(si->PadName(note)).c_str(), pj->GetTrackName(t));
        }
    }
    if (!on) InsertFx::SetDuckLabel("", "");
    InsertFx::SetDuckTrack(dtr);   // (su pista se calcula primero: el DUCK la oye sin retraso)
    InsertFx::SetDuckSource(on);
}

void AppWindow::joyStep(unsigned short dir) {
    _currentView->ProcessButton(EPBM_R | dir, true);
    _currentView->ProcessButton(0, false);
}

unsigned short AppWindow::joyLegacy(unsigned short phys) {
    if (_bGesture) {   // B + Select = R + B (mute), B + Start = R + A (solo)
        unsigned short m = phys & ~(EPBM_B | EPBM_SELECT | EPBM_START);
        if (phys & EPBM_B) m |= EPBM_R;
        if (phys & EPBM_SELECT) m |= EPBM_B;
        if (phys & EPBM_START) m |= EPBM_A;
        return m;
    }
    unsigned short m = phys & ~EPBM_SELECT;
    // trk2als: en el instrumento Select es Select (como en LSDJ) y L es el
    // gatillo; en las demás pantallas Select sigue siendo el L de LGPT
    if ((phys & EPBM_SELECT) && _currentView == _instrumentView && !(phys & EPBM_START))
        return m | EPBM_SELECT;
    if (phys & EPBM_SELECT) m |= (phys & EPBM_START) ? EPBM_R : EPBM_L;
    return m;
}

// trk2als: NOTES en el Maschine Mikro (lo mismo que R2)
void AppWindow::CaptureFromSurface() {
    if (instance && !instance->_overlayOn) instance->captureNow();
}

bool AppWindow::ModalFromSurface(int d, bool ok, bool cancel) {
    if (!instance || !instance->_currentView) return false;
    if (!instance->_currentView->SurfaceModal(d, ok, cancel)) return false;
    instance->_isDirty = true;
    return true;
}

int AppWindow::ClipFromSurface(int op, int arg) {
    if (!instance || instance->_overlayOn || !instance->_clipView || instance->_currentView != (View *)instance->_clipView) return -1;
    if (instance->_clipView->HasModal()) return -1;
    return instance->_clipView->Surface(op, arg);
}

void AppWindow::AutoRecFromSurface() {
    if (instance && !instance->_overlayOn && instance->_instrumentView) instance->_instrumentView->SurfaceToggleAutoRec();
}

// trk2als: capturar (R2 o Y + Select): lo último que hiciste: notas tocadas
// (se vuelven clip) o un parámetro movido (su curva)
// trk2als: la estrella: grabar. En el instrumento, la grabación de la
// automatización; en las demás pantallas, grabar en vivo en la celda del
// cursor de la Session (otra vez: termina en el siguiente compás)
void AppWindow::recordNow() {
    if (!_currentView || _currentView->HasModal() || _overlayOn) return;
    const char *m = 0;
    if (_currentView == (View *)_instrumentView) _instrumentView->ToggleAutoRec();
    else if (_currentView == (View *)_mixerView) _mixerView->ToggleAutoRec();   // trk2als: la mixer graba sus movimientos
    else if (_songView) m = _songView->RecToggleMsg();
    if (m) _currentView->SetNotification(m);
    _currentView->SetDirty(true);
    _isDirty = true;
}

// trk2als: modo tocar: L2 + R2 lo prende y lo apaga
void AppWindow::tocarToggle() {
    View::tocarOn_ = !View::tocarOn_;
    if (!View::tocarOn_) tocarAllOff();
    View::tocarLit_ = 0;
    View::tocarLast_ = -1;
    View::tocarChord_ = false;
    _tocarPrev.clear();
    _currentView->SetNotification(View::tocarOn_ ? "tocar: cruceta y A B X Y" : "tocar: apagado");
    _currentView->SetDirty(true);
}

// la pista que se toca: la del cursor (en el instrumento, la suya); grabando
// en vivo, la que graba (como el teclado MIDI)
int AppWindow::tocarChannel() {
    ViewData *d = _viewData;
    Project *project = d->project_;
    int ch = d->songX_;
    if (_currentView == (View *)_instrumentView) {
        for (int k = 0; k < SONG_CHANNEL_COUNT; k++)
            if (project->GetTrackInstrument(k) == d->currentInstrument_) { ch = k; break; }
    }
    int recCh;
    if (MidiCapture::RecState(&recCh)) ch = recCh;
    return ch;
}


// conducir las voces: de las inversiones cerradas del acorde (cerca de su
// octava), la que mueve menos las voces desde el acorde anterior; las notas
// comunes se quedan quietas. Sin acorde anterior: en su lugar
static void voiceLead(const int tri[3], const std::vector<int> &prev, int out[3]) {
    for (int j = 0; j < 3; j++) out[j] = tri[j];
    if (prev.size() != 3) return;
    int pcs[3] = {tri[0] % 12, tri[1] % 12, tri[2] % 12};
    int center = tri[0] + 4;   // (que no se vaya subiendo o bajando)
    double best = 1e9;
    for (int inv = 0; inv < 3; inv++) {
        for (int o = -2; o <= 2; o++) {
            int c[3];
            int lowPc = pcs[inv];
            c[0] = (tri[0] / 12) * 12 + lowPc + 12 * o;
            for (int j = 1; j < 3; j++) {
                int pc = pcs[(inv + j) % 3];
                int n = c[j - 1] - (c[j - 1] % 12) + pc;
                while (n <= c[j - 1]) n += 12;
                c[j] = n;
            }
            if (c[0] < tri[0] - 12 || c[2] > tri[0] + 19) continue;
            double cost = 0, mean = 0;
            for (int j = 0; j < 3; j++) { cost += abs(c[j] - prev[j]); mean += c[j] / 3.0; }
            cost += 0.35 * fabs(mean - center);
            if (cost < best) { best = cost; for (int j = 0; j < 3; j++) out[j] = c[j]; }
        }
    }
}

void AppWindow::tocarNoteOn(int k) {
    tocarNoteOff(k);
    ViewData *d = _viewData;
    Project *project = d->project_;
    int ch = tocarChannel();
    if (ch < 0 || ch >= SONG_CHANNEL_COUNT || !project->TrackExists(ch)) return;
    int owner = project->GetTrackInstrument(ch);
    if (owner < 0) { _currentView->SetNotification("esta pista no tiene instrumento"); return; }
    I_Instrument *instr = project->GetInstrumentBank()->GetInstrument(owner);
    if (!instr) return;
    char b[48];
    std::vector<int> notes;
    int tri[3];
    char cname[12];
    if (View::tocarChord_ && View::TocarTriad(d, ch, k, tri, cname)) {   // R2: el acorde, con las voces conducidas
        int v[3];
        voiceLead(tri, _tocarPrev, v);
        _tocarPrev.assign(v, v + 3);
        for (int j = 0; j < 3; j++) notes.push_back(v[j]);
        snprintf(b, sizeof(b), "%s  %s %s %s", cname, View::TocarName(d, v[0]).c_str(),
                 View::TocarName(d, v[1]).c_str(), View::TocarName(d, v[2]).c_str());
    } else {
        bool kit;
        int note = View::TocarNote(d, ch, k, &kit);
        if (note < 0) return;
        notes.push_back(note);
        if (kit) snprintf(b, sizeof(b), "pad %d", View::tocarBank_ * 8 + k + 1);
        else snprintf(b, sizeof(b), "%s", View::TocarName(d, note).c_str());
    }
    // el rasgueo: de la grave a la aguda, una tras otra (poco, medio, mucho)
    static const int gap[4] = {0, 20, 40, 60};
    int g = (notes.size() > 1) ? gap[View::tocarStrum_ & 3] : 0;
    unsigned long now = System::GetInstance()->GetClock();
    _tocarCh[k] = ch;
    for (size_t j = 0; j < notes.size(); j++) {
        if (j == 0 || g == 0) {
            MixerService::GetInstance()->Lock();
            MidiCapture::Note(ch, notes[j], View::noteVel_);   // (para capturar y grabar, como el teclado MIDI)
            Player::GetInstance()->LiveNoteOn(ch, instr, notes[j], View::noteVel_);
            MixerService::GetInstance()->Unlock();
            _tocarNotes[k].push_back(notes[j]);
        } else {
            StrumPend sp;
            sp.k = k; sp.ch = ch; sp.note = notes[j]; sp.in = instr; sp.due = now + g * j;
            _strum.push_back(sp);
        }
    }
    View::tocarLit_ |= 1 << k;
    View::tocarLast_ = notes[0];
    _currentView->SetNotification(b);
    _currentView->SetDirty(true);
}

// las notas del rasgueo que ya tocan (cada vuelta del ciclo, ~20 ms)
void AppWindow::tocarTick() {
    if (_strum.empty()) return;
    unsigned long now = System::GetInstance()->GetClock();
    for (size_t i = 0; i < _strum.size();) {
        StrumPend &sp = _strum[i];
        if (now < sp.due) { i++; continue; }
        MixerService::GetInstance()->Lock();
        MidiCapture::Note(sp.ch, sp.note, View::noteVel_);
        Player::GetInstance()->LiveNoteOn(sp.ch, sp.in, sp.note, View::noteVel_);
        MixerService::GetInstance()->Unlock();
        _tocarNotes[sp.k].push_back(sp.note);
        _strum.erase(_strum.begin() + i);
    }
}

void AppWindow::tocarNoteOff(int k) {
    if (k < 0 || k > 7) return;
    for (size_t i = 0; i < _strum.size();)   // lo que no alcanzó a sonar, ya no
        if (_strum[i].k == k) _strum.erase(_strum.begin() + i);
        else i++;
    if (_tocarCh[k] >= 0 && !_tocarNotes[k].empty()) {
        MixerService::GetInstance()->Lock();
        for (size_t j = 0; j < _tocarNotes[k].size(); j++) {
            MidiCapture::Note(_tocarCh[k], _tocarNotes[k][j], 0);
            Player::GetInstance()->LiveNoteOff(_tocarCh[k], _tocarNotes[k][j]);
        }
        MixerService::GetInstance()->Unlock();
    }
    _tocarNotes[k].clear();
    _tocarCh[k] = -1;
    View::tocarLit_ &= ~(1 << k);
    if (_currentView) _currentView->SetDirty(true);
}

void AppWindow::tocarAllOff() {
    for (int k = 0; k < 8; k++) tocarNoteOff(k);
}

// la cruceta y A B X Y tocan (abajo, izquierda, arriba, derecha: notas 1-4 y
// 5-8; con R2 sostenido, sus acordes); L1 / R1: octava (o pads 1-8 / 9-16 en
// un kit); Select + ← →: pista anterior / siguiente; R2 + Select: rasgueo
// (no, poco, medio, mucho). Mientras está prendido, los atajos con A B X Y no
// llegan a las pantallas (pegar, mute...); Start solo, Select + ↑ ↓ y
// Select + L / R siguen como siempre
bool AppWindow::tocarButton(unsigned short v, bool pressed, bool repeat) {
    if (!View::tocarOn_) return false;
    unsigned short phys = _mask;
    const unsigned short face = EPBM_A | EPBM_B | EPBM_X | EPBM_Y;
    static const unsigned short order[8] = {EPBM_DOWN, EPBM_LEFT, EPBM_UP, EPBM_RIGHT, EPBM_B, EPBM_Y, EPBM_X, EPBM_A};
    int k = -1;
    for (int i = 0; i < 8; i++) if (order[i] == v) k = i;
    if (!pressed) {   // soltar siempre apaga lo suyo
        if (k >= 0 && _tocarCh[k] >= 0) { tocarNoteOff(k); return true; }
        if (k >= 0 && (v & face)) return true;
        return (k >= 0 || v == EPBM_L || v == EPBM_R) ? !(phys & EPBM_SELECT) : false;
    }
    if (v == EPBM_SELECT && View::tocarChord_) {   // R2 + Select: el rasgueo
        if (repeat) return true;
        View::selChord_ = true;
        View::tocarStrum_ = (View::tocarStrum_ + 1) & 3;
        static const char *sn[4] = {"rasgueo: no", "rasgueo: poco", "rasgueo: medio", "rasgueo: mucho"};
        _currentView->SetNotification(sn[View::tocarStrum_]);
        _currentView->SetDirty(true);
        return true;
    }
    // con algo de A B X Y apretado, Select y Start no hacen sus atajos
    if ((v == EPBM_SELECT || v == EPBM_START) && (phys & face)) return true;
    if (phys & EPBM_SELECT) {
        if (v & face) return true;   // (Select + A pegaba, Select + B marcaba...)
        if (v == EPBM_LEFT || v == EPBM_RIGHT) {
            if (repeat) return true;
            ViewData *d = _viewData;
            int n = d->project_->TrackCount(), x = d->songX_ + (v == EPBM_RIGHT ? 1 : -1);
            if (x >= 0 && x < n) {
                tocarAllOff();
                _tocarPrev.clear();
                d->songX_ = x;
                if (_currentView == (View *)_mixerView) d->mixerCol_ = x;
                char b[40];
                snprintf(b, sizeof(b), "tocar: pista %d", x + 1);
                _currentView->SetNotification(b);
                _currentView->SetDirty(true);
            }
            return true;
        }
        return false;   // Select + ↑ ↓ (pantallas), Select + L / R (deshacer)...
    }
    if (v == EPBM_L || v == EPBM_R) {
        if (repeat) return true;
        bool kit = false;
        View::TocarNote(_viewData, tocarChannel(), 0, &kit);
        char b[32];
        if (kit) {
            View::tocarBank_ = v == EPBM_R ? 1 : 0;
            snprintf(b, sizeof(b), "pads %d-%d", View::tocarBank_ * 8 + 1, View::tocarBank_ * 8 + 8);
        } else {
            int o = View::tocarOct_ + (v == EPBM_R ? 1 : -1);
            if (o < 0) o = 0;
            if (o > 7) o = 7;
            View::tocarOct_ = o;
            _tocarPrev.clear();   // (el acorde siguiente, en su lugar en la octava nueva)
            snprintf(b, sizeof(b), "octava %d", o);
        }
        _currentView->SetNotification(b);
        _currentView->SetDirty(true);
        return true;
    }
    if (k < 0) return false;
    if (!repeat) tocarNoteOn(k);
    return true;
}

void AppWindow::captureNow() {
    if (!_instrumentView || !_currentView) return;
    const char *m = 0;
    // trk2als: en la mixer: lo último que se movió ahí (si fue después de las notas)
    if (_currentView == (View *)_mixerView && _mixerView->LastMoveMs() > MidiCapture::LastNoteMs()) {
        m = _mixerView->Capture();
        _currentView->SetNotification(m);
        _currentView->SetDirty(true);
        _isDirty = true;
        return;
    }
    if (MidiCapture::LastNoteMs() > _instrumentView->LastCaptureMove()) {
        int bc, playRow;
        bool closed;
        Clip before;
        if (_songView) _songView->CaptureBegin();
        m = MidiCapture::Capture(_viewData, bc, before, playRow, closed);
        if (m && _songView) _songView->CaptureCommit();   // Select + L en la Session lo quita
        if (bc >= 0 && _clipView) _clipView->PushUndo(bc, before);
        if (playRow >= 0) {   // el clip nuevo suena en seguida (como en Live)
            ViewData *d = _viewData;
            if (playRow < d->songOffset_ || playRow >= d->songOffset_ + 8) d->songOffset_ = playRow;
            d->songY_ = playRow - d->songOffset_;
            Player *player = Player::GetInstance();
            // sin nada sonando: arranca en seguida, sin precuenta (ya lo
            // tocaste: suena tal cual). Sonando: entra en el siguiente compás
            (void)closed;
            if (getenv("TRK_LOADLOG"))
                fprintf(stderr, "[CAPTURA] %s\n", player->IsRunning() ? "entra en el siguiente compás" : "arranca ya");
            player->LaunchClip(d->songX_, playRow);
        }
    }
    // la pista donde se movió algo por última vez
    if (!m) m = _instrumentView->CaptureAutomation(-1);
    if (m) _currentView->SetNotification(m);
    if (_currentView != _instrumentView) _currentView->SetDirty(true);
    _isDirty = true;
}

void AppWindow::joyButton(unsigned short v, bool pressed, bool repeat) {
    unsigned short phys = _mask;
    View::physMask_ = phys;
    if (pressed && !repeat && v == EPBM_SELECT) View::selChord_ = false;   // trk2als: un Select nuevo

    if (_currentView->HasModal()) {   // las ventanitas: A, B y flechas tal cual
        _currentView->ProcessButton(phys & ~EPBM_SELECT, pressed);
        return;
    }
    if (tocarButton(v, pressed, repeat)) { _isDirty = true; return; }   // trk2als: modo tocar
    if (_currentView->InterceptButton(phys, v, pressed, repeat)) {   // trk2als
        _isDirty = true;
        if (!pressed && v == EPBM_B) _bGesture = false;
        if (!pressed && v == EPBM_SELECT) _selectFirst = false;
        return;
    }
    if (_currentView->WantsRawButtons()) {   // trk2als: el piano roll
        View::pressedButton_ = pressed ? v : 0;
        _currentView->ProcessButton(phys, pressed);
        _bGesture = false;
        _selectFirst = false;
        return;
    }
    // trk2als: Select + L deshace, Select + R rehace (como en el clip)
    if ((_currentView == _songView || _currentView == _instrumentView || _currentView == (View *)_mixerView) && (phys & EPBM_SELECT) && !(phys & EPBM_B) &&
        (v == EPBM_L || v == EPBM_R)) {
        if (pressed && !repeat) globalUndo(v == EPBM_R);   // trk2als: el deshacer global
        return;
    }
    const unsigned short arrows = EPBM_UP | EPBM_DOWN | EPBM_LEFT | EPBM_RIGHT;
    if (pressed && !repeat) {
        if (v == EPBM_SELECT && !(phys & EPBM_B)) _selectFirst = true;
        if ((v == EPBM_SELECT || v == EPBM_START) && (phys & EPBM_B) && !_selectFirst)
            _bGesture = true;
    }
    // pantallas: Select + flechas = el R + flechas de LGPT (Song ⇄ Chain ⇄
    // Phrase ⇄ Instrument ⇄ Table; en la Song, ↑ Project y ↓ Mixer)
    if ((phys & EPBM_SELECT) && !_bGesture && (v & arrows)) {
        if (pressed && !repeat) joyStep(v);
        return;
    }
    _currentView->ProcessButton(joyLegacy(phys), pressed);
    if (!pressed && v == EPBM_B) _bGesture = false;
    if (!pressed && v == EPBM_SELECT) _selectFirst = false;
}

void AppWindow::Update(Observable &o, I_ObservableData *d) {

    ViewEvent *ve = (ViewEvent *)d;

    switch (ve->GetType()) {

    case VET_SWITCH_VIEW: {
        ViewType *vt = (ViewType *)ve->GetData();
        if (_currentView) {
            _currentView->LooseFocus();
        }
        // trk2als: el clip que se creó con Select + → ya está en su celda; al
        // salir deja de ser "nuevo" (del clip al instrumento y de regreso sigue
        // siéndolo: capturar ahí todavía arma un clip nuevo)
        if (*vt != VT_CLIP && *vt != VT_INSTRUMENT && _viewData && _viewData->virtualCell_ >= 0)
            _viewData->virtualCell_ = -1;
        // trk2als: la curva del clip es solo mientras se está ahí
        if (*vt != VT_CLIP && _viewData && _viewData->curveID_) {
            _viewData->curveLastID_ = _viewData->curveID_;
            _viewData->curveID_ = 0;
        }
        switch (*vt) {
        case VT_SONG:
            _currentView = _songView;
            break;
        case VT_PROJECT:
            _currentView = _projectView;
            break;
        case VT_INSTRUMENT:
            _currentView = _instrumentView;
            break;
        case VT_TABLE:
            _currentView = _tableView;
            break;
        case VT_TABLE2:
            _currentView = _tableView;
            break;
        case VT_GROOVE:
            _currentView = _grooveView;
            break;
        case VT_MIXER:
            _currentView = _mixerView;
            break;
        case VT_CLIP:
            _currentView = _clipView;
            break;
        }
        // trk2als: editando un clip o un instrumento las escenas no avanzan solas
        Player::GetInstance()->SetFollowHold(_currentView == _clipView || _currentView == _instrumentView);
        _shapes.clear(); // trk2als: las figuras son de la pantalla anterior
        TrimShapeLayers(0);
        _shapesDirty = true;
        _currentView->SetFocus(*vt);
        if (_songView) _songView->LaunchpadFollowView(*vt);   // trk2als: el Launchpad cambia de modo con la pantalla
        _isDirty = true;
        GUIWindow::Clear(backgroundColor_, true);
        Clear(true);
        Redraw();
        break;
    }

    case VET_PLAYER_POSITION_UPDATE: {
        PlayerEvent *pt = (PlayerEvent *)ve;

        // trk2als: esto llega desde el hilo del audio: si la pantalla se está
        // dibujando no se le espera (se salta esta vez; la siguiente lo pone
        // al día). Esperarla atrasaba el audio lo que tardara el dibujo:
        // notas tarde o que no entraban, y tronidos
        if (_currentView && drawMutex_.TryLock()) {
            _currentView->OnPlayerUpdate(pt->GetType(), pt->GetTickCount());
            Invalidate();
            drawMutex_.Unlock();
        }

        break;
    }

        /*	  case VET_LIST_SELECT:
              {
                char *name=(char*)ve->GetData() ;
                LoadProject(name) ;
                break ;
              } */

    case VET_SAVEAS_PROJECT: {
        char *name = (char *)ve->GetData();
        _loadAfterSaveAsProject = true;
        _newProjectToLoad = name;
        break;
    }

    case VET_QUIT_PROJECT: {
        // defer event to after we got out of the view
        _closeProject = true;
        break;
    }
    case VET_QUIT_APP:
        _shouldQuit = true;
        break;
    }
}

void AppWindow::onQuitApp() {
#if defined(__linux__)
    // trk2als: salir sin desarmar nada (desarmar el audio y Link al final
    // dejaba la consola en negro); el sistema cierra el audio y los archivos
    Trace::Log("SALIR", "saliendo");
    {   // trk2als: DIAG=YES: los últimos 30 s de audio, a diag.wav
        Path dp("bin:diag.wav");
        AudioOutDriver::DiagDump(dp.GetPath().c_str());
    }
    fflush(stdout);
    fflush(stderr);
    fsync(1);
    _exit(0);
#endif
    Player *player = Player::GetInstance();
    player->Stop();
    player->RemoveObserver(*this);

    player->Reset();
    System::GetInstance()->PostQuitMessage();
}
void AppWindow::Print(char *line) {

    //	GUIWindow::Clear(View::backgroundColor_,true) ;
    Clear();
    strcpy(_statusLine, line);
    // unwrapped for gcc
    int position = 40;
    position -= strlen(_statusLine);
    position /= 2;
    GUIPoint pos(position, 12);
    //
    GUITextProperties props;
    SetColor(CD_NORMAL);
    DrawString(_statusLine, pos, props);
    char buildString[80];
    sprintf(buildString, "Piggy build %s.%s.%s", PROJECT_NUMBER,
            PROJECT_RELEASE, BUILD_COUNT);
    pos._y = 28;
    pos._x = (40 - strlen(buildString)) / 2;
    DrawString(buildString, pos, props);
    Flush();
};

void AppWindow::SetColor(ColorDefinition cd) { colorIndex_ = cd; };

/************************************************************
 trk2als: pinceles
 ************************************************************/

GUIColor AppWindow::GetColor(ColorDefinition cd) {
    switch (cd) {
    case CD_BACKGROUND: return backgroundColor_;
    case CD_BORDER: return borderColor_;
    case CD_HILITE1: return highlightColor_;
    case CD_HILITE2: return highlight2Color_;
    case CD_CONSOLE: return consoleColor_;
    case CD_CURSOR: return cursorColor_;
    case CD_PLAY: return playColor_;
    case CD_MUTE: return muteColor_;
    case CD_SONGVIEWFE: return songviewfeColor_;
    case CD_SONGVIEW00: return songview00Color_;
    case CD_ROW: return rownumberColor_;
    case CD_ROW2: return rownumber2Color_;
    case CD_MAJORBEAT: return majorbeatColor_;
    case CD_COL_TITLE: return columnTitleColor_;
    default: return normalColor_;
    }
}

bool AppWindow::SupportsShapes() { return GUIWindow::SupportsShapes(); }

void AppWindow::ClearShapes() {
    target().clear();
    _shapesDirty = true;
}

// trk2als: la barra de arriba se vuelve a dibujar sola (la marquesina, la
// pila, el pianito...) sin que la pantalla borre sus figuras: sin esto, cada
// vez se encimaba otra barra y repintar costaba más y más
void AppWindow::ClearShapesAbove(int y) {
    std::vector<Shape> &v = target();
    size_t k = 0;
    for (size_t i = 0; i < v.size(); i++) {
        const Shape &sh = v[i];
        int h = sh.type == 0 ? sh.h : (sh.scale > 0 ? 16 * sh.scale : 12);
        if (sh.y >= 0 && sh.y + h <= y) continue;   // de la barra: fuera
        if (k != i) v[k] = v[i];
        k++;
    }
    if (k != v.size()) {
        v.resize(k);
        _shapesDirty = true;
    }
}

void AppWindow::TrimShapeLayers(int keep) {
    for (int l = keep + 1; l < 4; l++) {
        if (!_layers[l].empty()) {
            _layers[l].clear();
            _shapesDirty = true;
        }
    }
}

void AppWindow::markCells(std::vector<Shape> &v) {
    for (size_t i = 0; i < v.size(); i++) {
        Shape &sh = v[i];
        int w = sh.w, h = sh.h;
        if (sh.type == 1 && (sh.scale & TEXT_UP)) {   // de lado: una columna de letras
            w = 16;
            h = 16 * (int)sh.text.size();
        } else if (sh.type == 1) {
            w = (sh.scale > 0 ? 16 * sh.scale : 8) * (int)sh.text.size();
            h = sh.scale > 0 ? 16 * sh.scale : 12;
        }
        int cx0 = MAX(0, sh.x / 16), cy0 = MAX(0, sh.y / 16);
        int cx1 = MIN(39, (sh.x + w - 1) / 16), cy1 = MIN(29, (sh.y + h - 1) / 16);
        for (int cy = cy0; cy <= cy1; cy++)
            for (int cx = cx0; cx <= cx1; cx++)
                _shapeCells[cx + 40 * cy] = true;
    }
}

void AppWindow::paintShapes(std::vector<Shape> &v) {
    for (size_t i = 0; i < v.size(); i++) {
        Shape &sh = v[i];
        if (sh.type == 0) {
            GUIRect r(sh.x, sh.y, sh.x + sh.w, sh.y + sh.h);
            if (sh.thick > 0)
                GUIWindow::FrameRoundRect(r, sh.radius, sh.thick, sh.color);
            else
                GUIWindow::FillRoundRect(r, sh.radius, sh.color);
        } else {
            GUIPoint p(sh.x, sh.y);
            GUIWindow::BlendText(sh.text.c_str(), p, sh.color, sh.scale);
        }
    }
}

void AppWindow::AddRect(int x, int y, int w, int h, GUIColor color, int radius,
                        int thick) {
    Shape sh;
    sh.type = 0;
    sh.x = x; sh.y = y; sh.w = w; sh.h = h;
    sh.radius = radius; sh.thick = thick;
    sh.color = color;
    target().push_back(sh);
    _shapesDirty = true;
}

void AppWindow::AddText(int x, int y, const char *text, GUIColor color, int scale) {
    Shape sh;
    sh.type = 1;
    sh.x = x; sh.y = y;
    sh.text = ToLatin1(text);
    sh.scale = scale;
    sh.color = color;
    target().push_back(sh);
    _shapesDirty = true;
}

Path AppWindow::GetLastProjectPath() {
    Path lastProjectFile(LAST_PROJECT_NAME);
    FileSystem *fs = FileSystem::GetInstance();
    I_File *file = fs->Open(lastProjectFile.GetPath().c_str(), "r");

    if (!file) {
        return Path();
    }

    // Get file size
    file->Seek(0, SEEK_END);
    int length = file->Tell();
    
    if (length <= 0) {
        file->Close();
        delete file;
        return Path();
    }

    // Allocate buffer and seek back to start
    char *buffer = (char *)SYS_MALLOC(length + 1);
    memset(buffer, 0, length + 1);

    file->Seek(0, SEEK_SET); // Seek back to start
    int bytes = file->Read(buffer, 1, length); // Read full length
    file->Close();
    delete file;

    if (bytes <= 0) {
        Trace::Error("GetLastProject: Failed to read last project file");
        SYS_FREE(buffer);
        return Path();
    }

    buffer[bytes] = 0; // Null terminate

    // Remove newline if present
    int len = strlen(buffer);
    if (len > 0 && buffer[len-1] == '\n') {
        buffer[len-1] = 0;
    }

    Path result;
    if (strlen(buffer) > 0) {
        if (IsProjectFolder(Path(buffer).GetName())) { // trk2als: chancho_ o lgpt_
            result = Path(buffer);
        } else {
            Trace::Error("GetLastProject: Invalid project path format: %s",
                         buffer);
        }
    }
    if (!result.IsDirectory()) {
        Trace::Error("GetLastProject: path does not exist: %s", result.GetPath().c_str());
    }

    SYS_FREE(buffer);
    return result;
}

void AppWindow::SaveLastProject(const Path &p) {
    Path lastProjectFile(LAST_PROJECT_NAME);
    FileSystem *fs = FileSystem::GetInstance();
    I_File *file = fs->Open(lastProjectFile.GetPath().c_str(), "w");

    if (!file) {
        Trace::Error("SaveLastProject: Failed to open %s for writing",
                     LAST_PROJECT_NAME);
        return;
    }

    std::string pathStr = p.GetPath();
    file->Write(pathStr.c_str(), 1, pathStr.length());
    file->Write("\n", 1, 1);
    file->Close();
    delete file;

    Trace::Log("SaveLastProject", "Saved last project: %s",
               p.GetPath().c_str());
}

/************************************************************
 trk2als: pantalla de arranque. La ficha del doble seis (el
 "chancho 6") con el nombre de lado, de abajo hacia arriba.
 ************************************************************/
void AppWindow::drawSplash() {
    GUIColor bg(0x14, 0x14, 0x14);
    GUIColor fg(0xE8, 0xE6, 0xE3);
    GUIRect all(0, 0, 640, 480);
    GUIWindow::FillRoundRect(all, 0, bg);

    // la ficha: 90 x 204, centrada junto con el texto
    const int s = 2;                     // escala de la letra (16 px -> 32)
    const int adv = 11;                  // avance por letra (más juntas que la rejilla)
    const char *name = "CHANCHO 6";
    int len = (int)strlen(name);
    int textH = len * adv * s;
    const int w = 90, h = 204, gap = 16;
    int x0 = (640 - (w + gap + 16 * s)) / 2, y0 = (480 - h) / 2;
    GUIRect frame(x0, y0, x0 + w, y0 + h);
    GUIWindow::FrameRoundRect(frame, 11, 3, fg);
    GUIRect bar(x0 + 10, y0 + h / 2 - 2, x0 + w - 10, y0 + h / 2 + 2);
    GUIWindow::FillRoundRect(bar, 2, fg);
    // seis puntos en cada mitad
    const int r = 10;
    int cx[2] = {x0 + 26, x0 + w - 26};
    for (int half = 0; half < 2; half++) {
        int top = y0 + half * (h / 2);
        for (int k = 0; k < 3; k++) {
            int cy = top + (h / 2) * (2 * k + 1) / 6 + (half ? 2 : -2);
            for (int c = 0; c < 2; c++) {
                GUIRect dot(cx[c] - r, cy - r, cx[c] + r, cy + r);
                GUIWindow::FillRoundRect(dot, r, fg);
            }
        }
    }
    // el nombre, girado: se lee de abajo hacia arriba
    int tx = x0 + w + gap;
    int ty = y0 + h / 2 + textH / 2;     // la base, abajo
    for (int i = 0; i < len; i++) {
        unsigned char ch = ((unsigned char)name[i]) & 127;
        Fonts::Data *fd = Fonts::Current();
        const unsigned char *g = fd ? fd->hd[ch] : hdfont[ch];
        for (int gy = 0; gy < 16; gy++) {
            for (int gx = 0; gx < 16; gx++) {
                if (g[gy * 16 + gx] < 128) continue;
                int px = tx + gy * s;
                int py = ty - (i * adv + gx - 2) * s;
                GUIRect px1(px, py, px + s, py + s);
                GUIWindow::FillRoundRect(px1, 0, fg);
            }
        }
    }
}

/************************************************************
 trk2als: pantalla de carga. Se dibuja directo (como la de arranque): el
 proyecto se carga en el hilo de la interfaz y no hay vistas todavía.
 ************************************************************/
void AppWindow::loadProgress(const char *name) {
    if (!instance) return;
    instance->_loadN++;
    instance->drawLoading("Cargando audios", name);
}

void AppWindow::drawLoading(const char *what, const char *file) {
    if (!SupportsShapes()) return;
    // (mientras dura la pantalla de arranque, ella es la pantalla de carga)
    if (_splashUntil && System::GetInstance()->GetClock() < _splashUntil) return;
    SysMutexLocker locker(drawMutex_);
    Lock();
    GUIColor bg = GetColor(CD_BACKGROUND), fg = GetColor(CD_NORMAL), acc = GetColor(CD_HILITE2);
    GUIColor dim((bg._r * 55 + fg._r * 45) / 100, (bg._g * 55 + fg._g * 45) / 100, (bg._b * 55 + fg._b * 45) / 100);
    GUIColor track((bg._r * 85 + fg._r * 15) / 100, (bg._g * 85 + fg._g * 15) / 100, (bg._b * 85 + fg._b * 15) / 100);
    GUIRect all(0, 0, 640, 480);
    GUIWindow::FillRoundRect(all, 0, bg);
    std::string name = ToLatin1(_loadName.c_str());
    if (name.size() > 18) name = name.substr(0, 18);
    GUIPoint p1((640 - (int)name.size() * 32) / 2, 150);
    GUIWindow::BlendText(name.c_str(), p1, fg, 2);
    std::string w = ToLatin1(what);
    GUIPoint p2((640 - (int)w.size() * 16) / 2, 212);
    GUIWindow::BlendText(w.c_str(), p2, acc, 1);
    GUIRect bar(120, 256, 520, 276);
    GUIWindow::FillRoundRect(bar, 5, track);
    int tot = _loadTotal > 0 ? _loadTotal : 1, n = _loadN > tot ? tot : _loadN;
    int fw = 400 * n / tot;
    if (fw >= 10) {
        GUIRect fill(120, 256, 120 + fw, 276);
        GUIWindow::FillRoundRect(fill, 5, acc);
    }
    if (_loadTotal > 0) {
        char c[32];
        snprintf(c, sizeof(c), "%d de %d", n, _loadTotal);
        GUIPoint p3((640 - (int)strlen(c) * 16) / 2, 292);
        GUIWindow::BlendText(c, p3, fg, 1);
    }
    std::string f = ToLatin1(file);
    if (f.size() > 36) f = f.substr(0, 36);
    if (!f.empty()) {
        GUIPoint p4((640 - (int)f.size() * 16) / 2, 340);
        GUIWindow::BlendText(f.c_str(), p4, dim, 1);
    }
    _loadDrawn = true;
    GUIWindow::Flush();
    Unlock();
}

/************************************************************
 trk2als: ayuda en reposo (ver AppWindow.h)
 ************************************************************/

void AppWindow::showHelp() {
    std::string all = _currentView->GetHelpItems();
    std::vector<std::string> keys, whats;
    size_t pos = 0, keyLen = 0;
    while (pos < all.size() && keys.size() < 20) {   // trk2als: hasta 20 (con más, los renglones se juntan)
        size_t end = all.find(';', pos);
        if (end == std::string::npos) end = all.size();
        std::string item = all.substr(pos, end - pos);
        pos = end + 1;
        if (item.empty()) continue;
        size_t colon = item.find(':');
        std::string k = colon == std::string::npos ? item : item.substr(0, colon);
        std::string w = colon == std::string::npos ? "" : item.substr(colon + 1);
        keys.push_back(ToLatin1(k));   // trk2als: con tildes (y el largo bien contado)
        whats.push_back(ToLatin1(w));
        if (keys.back().size() > keyLen) keyLen = keys.back().size();
    }
    if (keys.empty()) return;
    _helpShown = true;
    GUIColor bg = GetColor(CD_BACKGROUND);
    GUIColor fg = GetColor(CD_NORMAL);
    GUIColor hi = GetColor(CD_HILITE1);
    GUIColor hi2 = GetColor(CD_HILITE2);
    GUIColor dim((bg._r * 45 + fg._r * 55) / 100, (bg._g * 45 + fg._g * 55) / 100,
                 (bg._b * 45 + fg._b * 55) / 100);
    GUIColor panel((bg._r * 88 + fg._r * 12) / 100, (bg._g * 88 + fg._g * 12) / 100,
                   (bg._b * 88 + fg._b * 12) / 100);
    const int X = 32, W = 640 - 2 * X, LINE = keys.size() > 15 ? 20 : 24;
    int h = 20 + 16 + 16 + int(keys.size()) * LINE + 12;   // (sin el renglón de "cómo se cierra")
    int Y = (480 - h) / 2;
    if (Y < 36 && keys.size() <= 15) Y = 36;
    if (Y < 4) Y = 4;
    _overlay.clear();
    Shape sh;
    sh.type = 0; sh.thick = 0; sh.radius = 6;
    // trk2als: la ventana clásica: fondo oscuro, borde blanco, atajos y
    // título en el color de acento, la descripción en blanco
    sh.x = X; sh.y = Y; sh.w = W; sh.h = h; sh.color = bg;
    _overlay.push_back(sh);
    sh.thick = 3; sh.color = fg;
    _overlay.push_back(sh);
    Shape t;
    t.type = 1; t.scale = 1;
    t.x = X + 24; t.y = Y + 20; t.text = "AYUDA"; t.color = hi2;
    _overlay.push_back(t);
    int kx = X + 24, wx = kx + 16 * int(keyLen) + 24;
    for (size_t i = 0; i < keys.size(); i++) {
        int y = Y + 20 + 16 + 16 + int(i) * LINE;
        t.scale = 1;
        t.x = kx; t.y = y; t.text = keys[i]; t.color = hi2;
        _overlay.push_back(t);
        std::string w = whats[i];
        int room = (X + W - 16 - wx) / 16;
        if (room > 0 && (int)w.size() > room) w = w.substr(0, room);
        t.x = wx; t.text = w; t.color = fg;
        _overlay.push_back(t);
    }
    _overlayOn = true;
    _overlayDirty = true;
    Flush();
}

void AppWindow::hideHelp() {
    _overlayOn = false;
    _overlay.clear();
    // todo lo que tapaba se vuelve a dibujar
    memset(_preScreen, 0xFE, sizeof(_preScreen));
    _shapesDirty = true;
    GUIColor bg = GetColor(CD_BACKGROUND);
    GUIRect all(0, 0, 640, 480);
    GUIWindow::FillRoundRect(all, 0, bg);
}
