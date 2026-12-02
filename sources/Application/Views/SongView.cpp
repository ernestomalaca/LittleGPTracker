#include "SongView.h"
#include "Application/Utils/ProjectName.h"
#include <cstring>
#define SONG_COL_W 4   // trk2als: ancho de cada pista en la grilla
#include "Application/Commands/ApplicationCommandDispatcher.h"
#include "Application/Mixer/MixerService.h"
#include "Application/Mixer/AudioWatch.h"
#include "Application/Model/ProjectDatas.h"
#include "Application/Player/Player.h"
#include "Application/Utils/char.h"
#include "Application/Instruments/SampleInstrument.h"
#include "Application/Views/InstrumentView.h"
#include "Application/Model/Song.h"
#include "System/Console/Trace.h"
#include "System/System/System.h"
#include "Application/Utils/Latin1.h"
#include "Application/Player/MidiOut.h"
#include "Application/Views/ModalDialogs/MessageBox.h"
#include "Application/Views/ModalDialogs/TrackTypeDialog.h"
#include "Application/Views/ModalDialogs/PresetDialog.h"
#include "Application/Views/ModalDialogs/ImportSampleDialog.h"
#include "Application/Instruments/SamplePool.h"
#include "Application/Instruments/InstrumentPresets.h"
#include "UIController.h"
#include "Application/Model/Mixer.h"
#include "Application/Model/Scale.h"
#include "Application/Instruments/Sticks.h"
#include <math.h>
#include "VuMeterUtil.h"
#include <iostream>
#include <sstream>
#include <stdlib.h>
#include <string>
#include "Services/Audio/AudioOutDriver.h"
#include "Application/Model/Config.h"
#include "Application/Views/MidiCapture.h"
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>

// trk2als: carga del audio (pico del último segundo) y su estimado en la
// consola de referencia: CONSOLEFACTOR en config.xml (cuántas veces más lenta
// es, 9 para la RG353V contra una Mac con Apple Silicon)
static void loadText(char *out) {
    static int factor = -1;
    if (factor < 0) {
        const char *v = Config::GetInstance()->GetValue("CONSOLEFACTOR");
        factor = v ? atoi(v) : 9;
        if (factor < 1) factor = 1;
    }
    int now, peak;
    GetAudioLoad(now, peak);
    int est = peak * factor;
    if (est > 999) est = 999;
    (void)peak;   // solo cabe el estimado de la consola (5 caracteres)
    sprintf(out, "rg%3d", est > 999 ? 999 : est);
}

/****************
 Constructor
 ****************/

SongView::SongView(GUIWindow &w, ViewData *viewData, const char *song)
    : View(w, viewData) {
    followSeen_ = -1;
    aOpenPending_ = false;
    bTap_ = false;

    updatingChain_ = false;
    lastChain_ = 0;
    lastClip_ = 0xFF; // trk2als: sin loop todavía
    headerMode_ = false;
    rowMode_ = false;
    midiPickCh_ = -1;
    pendingTypeCh_ = -1;
    presetCh_ = -1;
    newTrack_ = false;
    launcher_ = new SoundLauncher(viewData_, this);
    pickClip_ = pickCell_ = -1;
    newSlotCell_ = -1;
    pendingType_ = 0;
    songname_ = song;
    View::projectName_ = ProjectNiceName(songname_);

    for (int i = 0; i < 8; i++) {
        this->lastPlayedPosition_[i] = 0;
        this->lastQueuedPosition_[i] = 0;
    }
    for (int i = 0; i < 8; i++) blockVu_[i] = 0;   // trk2als
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) soloed_[i] = false;
    inBlockRedraw_ = false;
    lastVuDraw_ = 0;
    sesNowValid_ = false;
    sesMarking_ = sesPasting_ = sesDupDone_ = false;
    scnMarking_ = scnBPending_ = false;
    scnMarkRow_ = 0;
    scnRows_ = 0;
    sesBPending_ = sesAPending_ = sesAMoved_ = false;
    NOTIFICATION_TIMEOUT = 1800;   // el aviso de abajo se lee con calma
    vuBarHeightsL_[0] = 0;
    vuBarHeightsR_[0] = 0;
    clipboard_.active_ = false;
    clipboard_.data_ = 0;
    invertBatt_ = false;
    canDeepClone_ = false;
    jumpLength_ = 0x10; // B-jump 16 rows like LSDJ
}

/****************
 Destructor
 ****************/

SongView::~SongView() {
    delete launcher_;
    if (clipboard_.data_ != 0)
        SYS_FREE((void *)clipboard_.data_);
};

/******************************************************
 updateChain:
        update current chain value by adding offset
        parameter
 ******************************************************/

/******************************************************
 trk2als: pistas de audio
 ******************************************************/

bool SongView::isAudioColumn(int x) {
    return viewData_->project_->IsAudioChannel(x);
}

// la grilla va pegada a la izquierda: 8 pistas de 4 caracteres ("A04 ")
GUIPoint SongView::gridAnchor() {
    GUIPoint a = GetAnchor();
    a._x = 3;
    return a;
}

// lo que se ve arriba: el clip o chain bajo el cursor, o el nombre de la pista
std::string SongView::cellName() {
    Project *project = viewData_->project_;
    unsigned char d = *viewData_->GetCurrentSongPointer();
    if (headerMode_ || d == 0xFF) return project->GetTrackName(viewData_->songX_);
    char buf[48];
    if (isAudioColumn(viewData_->songX_)) {
        I_Instrument *instr = project->GetInstrumentBank()->GetInstrument(d);
        std::string n = instr ? instr->GetName() : "";
        size_t dot = n.rfind('.');
        if (dot != std::string::npos) n = n.substr(0, dot);
        snprintf(buf, sizeof(buf), "%s %s", clipLabel(d).c_str(), n.c_str());
        return buf;
    }
    const std::string &cn = viewData_->song_->GetClipName(d);
    if (!cn.empty()) return cn;
    snprintf(buf, sizeof(buf), "chain %02X", d);
    return buf;
}

// trk2als: un chain nuevo en una pista MIDI se llama como la primera palabra
// del preset de la pista más un número: "woodblock 1", "woodblock 2"...
void SongView::nameNewChain(unsigned char chain, int col) {
    if (col < 0) col = viewData_->songX_;
    if (chain == 0xFF || isAudioColumn(col)) return;
    std::string base = viewData_->project_->GetTrackName(col);
    size_t sp = base.find(' ');
    if (sp != std::string::npos) base = base.substr(0, sp);
    if (base.size() > 12) base = base.substr(0, 12);
    int next = 1;
    Song *song = viewData_->song_;
    for (int c = 0; c < CLIP_COUNT; c++) {
        const std::string &n = song->GetClipName(c);
        if (n.size() > base.size() + 1 && n.compare(0, base.size() + 1, base + " ") == 0) {
            int k = atoi(n.c_str() + base.size() + 1);
            if (k >= next) next = k + 1;
        }
    }
    char buf[32];
    snprintf(buf, sizeof(buf), "%s %d", base.c_str(), next);
    song->SetClipName(chain, buf);
}

void SongView::prepareClip(unsigned char clip) {
    if (clip >= MAX_SAMPLEINSTRUMENT_COUNT)
        return;
    I_Instrument *instr =
        viewData_->project_->GetInstrumentBank()->GetInstrument(clip);
    // trk2als: ya no se toca el loop mode (el instrumento puede estar en una
    // pista MIDI); el canal de audio lo toca en looper sync por su cuenta
    (void)instr;
}

unsigned char SongView::freeClip() {
    bool used[MAX_SAMPLEINSTRUMENT_COUNT] = {false};
    Song *song = viewData_->song_;
    for (int row = 0; row < 256; row++) {
        for (int ch = 0; ch < SONG_CHANNEL_COUNT; ch++) {
            unsigned char c = song->data_[row * SONG_CHANNEL_COUNT + ch];
            if (isAudioColumn(ch) && c < MAX_SAMPLEINSTRUMENT_COUNT) used[c] = true;
        }
    }
    for (int ch = 0; ch < SONG_CHANNEL_COUNT; ch++) {   // los de las pistas MIDI
        int o = viewData_->project_->GetTrackInstrument(ch);
        if (o >= 0 && o < MAX_SAMPLEINSTRUMENT_COUNT) used[o] = true;
    }
    for (int i = AUDIO_CLIP_BASE; i < MAX_SAMPLEINSTRUMENT_COUNT; i++) {
        if (!used[i] && !isLoadedClip(i)) return (unsigned char)i;
    }
    return 0xFF;
}

// trk2als: cómo se ve un loop: A00 es el instrumento AUDIO_CLIP_BASE; los de
// proyectos de antes (más abajo) en minúscula
std::string SongView::clipLabel(unsigned char id) {
    char buf[8];
    if (id >= AUDIO_CLIP_BASE) snprintf(buf, sizeof(buf), "A%02X", id - AUDIO_CLIP_BASE);
    else snprintf(buf, sizeof(buf), "a%02X", id);
    return buf;
}

// trk2als: ¿el instrumento es un loop cargado desde la Song (aunque ya no
// esté en ninguna celda)?
bool SongView::isLoadedClip(int i) {
    I_Instrument *instr = viewData_->project_->GetInstrumentBank()->GetInstrument(i);
    if (!instr || instr->GetType() != IT_SAMPLE) return false;
    Variable *v = ((SampleInstrument *)instr)->FindVariable(SIP_CLIP);
    return v && v->GetInt() == 1;
}

// los loops que ya hay: los marcados y los que están en alguna pista de audio
// (proyectos de antes), en orden
std::vector<unsigned char> SongView::audioClips() {
    std::vector<unsigned char> out;
    bool inCell[MAX_SAMPLEINSTRUMENT_COUNT] = {false};
    unsigned char *data = viewData_->song_->data_;
    for (int i = 0; i < 256 * SONG_CHANNEL_COUNT; i++) {
        unsigned char c = data[i];
        if (c < MAX_SAMPLEINSTRUMENT_COUNT && isAudioColumn(i % SONG_CHANNEL_COUNT)) inCell[c] = true;
    }
    for (int i = 0; i < MAX_SAMPLEINSTRUMENT_COUNT; i++) {
        if (inCell[i] || isLoadedClip(i)) out.push_back((unsigned char)i);
    }
    return out;
}

// A sobre una celda vacía de audio: el último loop (o el primero), para
// cambiarlo con A+flechas; si todavía no hay ninguno, a cargar uno
void SongView::placeAudio() {
    std::vector<unsigned char> clips = audioClips();
    if (clips.empty()) {
        pickAudio();
        return;
    }
    unsigned char clip = clips[0];
    for (size_t i = 0; i < clips.size(); i++) {
        if (clips[i] == lastClip_) clip = lastClip_;
    }
    *viewData_->GetCurrentSongPointer() = clip;
    lastClip_ = clip;
    isDirty_ = true;
}

// A+flechas en una celda de audio: recorre los loops cargados; después del
// último viene '+' (un loop nuevo: se carga al soltar A)
void SongView::stepAudio(int dir) {
    unsigned char *c = viewData_->GetCurrentSongPointer();
    int cell = int(c - viewData_->song_->data_);
    std::vector<unsigned char> clips = audioClips();
    int n = int(clips.size());
    int idx;   // 0..n-1 un loop, n = '+'
    if (newSlotCell_ == cell) {
        idx = n;
    } else {
        idx = -1;
        for (int i = 0; i < n; i++) {
            if (clips[i] == *c) idx = i;
        }
        if (idx < 0) idx = n;   // no estaba en la lista: como '+'
    }
    idx += dir;
    if (idx < 0) idx = 0;
    if (idx > n) idx = n;
    if (idx == n) {
        if (freeClip() == 0xFF) {
            View::SetNotification("no quedan instrumentos libres");
            idx = n - 1;
            if (idx < 0) return;
        } else {
            *c = 0xFF;                // hasta que se cargue no suena nada
            newSlotCell_ = cell;
            isDirty_ = true;
            return;
        }
    }
    newSlotCell_ = -1;
    *c = clips[idx];
    lastClip_ = *c;
    isDirty_ = true;
}

// trk2als: A en una celda vacía de una pista de audio: elegir el archivo; el
// loop (un instrumento libre, limpio) queda en esa celda
static void AudioPickCallback(View &v, ModalView &dialog) {
    ((SongView &)v).OnAudioPicked(dialog.GetReturnCode() == 1);
}

void SongView::pickAudio(int cell) {
    unsigned char clip = freeClip();
    if (clip == 0xFF) {
        View::SetNotification("no quedan instrumentos libres");
        return;
    }
    Path sampleLib(SamplePool::GetInstance()->GetSampleLib());
    if (FileSystem::GetInstance()->GetFileType(sampleLib.GetPath().c_str()) != FT_DIR) {
        View::SetNotification("no encuentro la samplelib");
        return;
    }
    viewData_->project_->GetInstrumentBank()->GetInstrument(clip)->Purge();
    pickClip_ = clip;
    pickCell_ = (cell >= 0) ? cell : int(viewData_->GetCurrentSongPointer() - viewData_->song_->data_);
    viewData_->currentInstrument_ = clip;
    PresetDialog *pd = new PresetDialog(*this);   // trk2als: el navegador nuevo (loops a tempo)
    pd->SetPick(PresetDialog::PICK_LOOP, clip);
    DoModal(pd, AudioPickCallback);
}

void SongView::OnAudioPicked(bool imported) {
    if (!imported || pickClip_ < 0 || pickCell_ < 0) return;
    I_Instrument *instr = viewData_->project_->GetInstrumentBank()->GetInstrument(pickClip_);
    if (instr->GetType() == IT_SAMPLE) {
        SampleInstrument *si = (SampleInstrument *)instr;
        si->FindVariable(SIP_LOOPBPM)->SetInt(si->DetectLoopBpm());   // y con él los compases
        si->FindVariable(SIP_CLIP)->SetInt(1);                         // un loop cargado
        si->InitAudioClip();   // trk2als: ganancia y warp de un loop nuevo (LOOPWARP)
    }
    viewData_->song_->data_[pickCell_] = (unsigned char)pickClip_;
    lastClip_ = (unsigned char)pickClip_;
    pickClip_ = pickCell_ = -1;
    isDirty_ = true;
}

void SongView::updateChain(int offset) {

    if (isAudioColumn(viewData_->songX_)) {   // trk2als: por los loops cargados
        stepAudio(offset > 0 ? 1 : -1);
        return;
    }

    unsigned int chain = viewData_->UpdateSongChain(offset);
    updatingChain_ = true;
    lastChain_ = chain;
    updateX_ = viewData_->songX_;
    updateY_ = viewData_->songY_;
    isDirty_ = true;
    canDeepClone_ = false;
}

/******************************************************
 updateChain:
        set current chain value to value parameter
 ******************************************************/

void SongView::setChain(unsigned char value) {
    viewData_->SetSongChain(value);
    lastChain_ = value;
    isDirty_ = true;
}

/******************************************************
 updateSongOffset:
        Jump from the current position up or down
    by [offset] rows
 ******************************************************/

// trk2als: no hay que bajar a la fila mil: se llega hasta una abajo de la
// última fila con algo (o la última que se ve); al poner algo ahí, una más
void SongView::clampRows() {
    const int rows = View::songRowCount_;
    Song *song = viewData_->song_;
    Project *project = viewData_->project_;
    int last = -1;
    for (int r = SONG_ROW_COUNT - 1; r >= 0 && last < 0; r--)
        for (int i = 0; i < SONG_CHANNEL_COUNT; i++)
            if (project->TrackExists(i) && song->data_[i + SONG_CHANNEL_COUNT * r] != 0xFF) { last = r; break; }
    int maxRow = last + 1;
    if (maxRow < rows - 1) maxRow = rows - 1;
    if (maxRow > SONG_ROW_COUNT - 1) maxRow = SONG_ROW_COUNT - 1;
    int abs = viewData_->songY_ + viewData_->songOffset_;
    if (abs > maxRow) abs = maxRow;
    int maxOff = maxRow - rows + 1;
    if (maxOff < 0) maxOff = 0;
    if (viewData_->songOffset_ > maxOff) viewData_->songOffset_ = maxOff;
    if (abs < viewData_->songOffset_) viewData_->songOffset_ = abs;
    if (abs > viewData_->songOffset_ + rows - 1) viewData_->songOffset_ = abs - rows + 1;
    viewData_->songY_ = abs - viewData_->songOffset_;
}

void SongView::updateSongOffset(int offset) {
    viewData_->UpdateSongOffset(offset);
    clampRows();
    isDirty_ = true;
    canDeepClone_ = false;
}

/******************************************************
 updateCursor:
        modify location of cursor in view by
        adding dx & dy parameters
 ******************************************************/

void SongView::updateCursor(int dx, int dy) {
    viewData_->UpdateSongCursor(dx, dy);
    clampTrackCursor();   // trk2als
    clampRows();
    isDirty_ = true;
    canDeepClone_ = false;
}

/******************************************************
 cutPosition:
        copy current position content to clipboard &
        erase current position value
 ******************************************************/

void SongView::cutPosition() {

    // trk2als: en un slot vacío, B + A le quita el botón de stop: al lanzar la
    // escena esa pista sigue con lo que sonaba (A se lo vuelve a poner)
    {
        int ci = viewData_->songX_ + SONG_CHANNEL_COUNT * (viewData_->songY_ + viewData_->songOffset_);
        if (viewData_->song_->data_[ci] == 0xFF) {
            if (!viewData_->song_->noStop_[ci]) {
                viewData_->song_->noStop_[ci] = 1;
                View::SetNotification("sin botón de stop: la pista sigue sonando");
            }
            isDirty_ = true;
            return;
        }
    }

    // trk2als: lo que borras queda listo para pegar (Select + A), como si lo
    // hubieras marcado y cortado
    {
        int col = viewData_->songX_;
        int row = viewData_->songY_ + viewData_->songOffset_;
        unsigned char d = viewData_->song_->data_[col + SONG_CHANNEL_COUNT * row];
        if (d != 0xFF) {
            SesCell cell;
            cell.dx = 0;
            cell.dy = 0;
            cell.audio = isAudioColumn(col);
            cell.value = d;
            if (!cell.audio) cell.clip = viewData_->song_->clips_->Get(d);
            sesClip_.clear();
            sesClip_.push_back(cell);
            View::SetNotification("clip cortado");
        }
    }

    // prepare selection data
    clipboard_.x_ = viewData_->songX_;
    clipboard_.y_ = viewData_->songY_;
    clipboard_.offset_ = viewData_->songOffset_;

    saveX_ = viewData_->songX_;
    saveY_ = viewData_->songY_;
    saveOffset_ = viewData_->songOffset_;

    // cut selection
    cutSelection();
};

/******************************************************
 pastePosition:
        set current position to last chain value if
        current step is empty
 ******************************************************/

// trk2als: abre lo que hay en la celda: la primera phrase de la chain (si la
// chain está vacía, la chain) o, en una pista de audio, su clip
void SongView::openCell() {
    unsigned char *data = viewData_->GetCurrentSongPointer();
    if (*data == 0xFF) return;
    ViewType vt;
    if (isAudioColumn(viewData_->songX_)) {
        vt = VT_INSTRUMENT;
        viewData_->currentInstrument_ = *data;
        viewData_->instrumentFromSong_ = true;
    } else {
        viewData_->currentChain_ = *data;
        viewData_->chainRow_ = 0;
        vt = VT_CLIP;   // trk2als: el clip MIDI se abre en el piano roll
    }
    ViewEvent ve(VET_SWITCH_VIEW, &vt);
    SetChanged();
    NotifyObservers(&ve);
}

// trk2als: celda vacía + A = un clip nuevo (Model/Clip.h), de un compás
// trk2als: Select + → en una celda MIDI vacía: un clip vacío que todavía no
// está en la Session; ahí se toca (con la silueta) y al capturar o editarlo
// se vuelve un clip de verdad en esa celda. Si te sales sin nada, no queda
void SongView::openVirtualClip() {
    Song *song = viewData_->song_;
    unsigned short id = song->clips_->GetNext(song->data_, SONG_CHANNEL_COUNT * SONG_ROW_COUNT);
    if (id == NO_MORE_CLIP) {
        View::SetNotification("No quedan clips libres");
        return;
    }
    song->clips_->Get(id).Clear();
    song->clips_->Get(id).pages = 1;
    song->SetClipName(id, "");
    viewData_->currentChain_ = id;
    viewData_->chainRow_ = 0;
    viewData_->virtualCell_ = viewData_->songX_ + SONG_CHANNEL_COUNT * (viewData_->songY_ + viewData_->songOffset_);
    ViewType vt = VT_CLIP;
    ViewEvent ve(VET_SWITCH_VIEW, &vt);
    SetChanged();
    NotifyObservers(&ve);
}

unsigned short SongView::newClipId() {
    Song *song = viewData_->song_;
    unsigned short id = song->clips_->GetNext(song->data_, SONG_CHANNEL_COUNT * SONG_ROW_COUNT);
    if (id == NO_MORE_CLIP) {
        View::SetNotification("No quedan clips libres");
        return id;
    }
    song->clips_->Get(id).Clear();
    song->ClearClipLoop(id);
    song->SetClipName(id, "");
    return id;
}

void SongView::createClip() {
    unsigned short id = newClipId();
    if (id == NO_MORE_CLIP) return;
    viewData_->song_->clips_->Get(id).pages = 1;
    setChain((unsigned char)id);
    nameNewChain((unsigned char)id);
    isDirty_ = true;
}

void SongView::pasteLast() {

    // If we're on an empty spot, we past the last chain
    // otherwise we take the current chain as last

    unsigned char *c = viewData_->GetCurrentSongPointer();
    if (isAudioColumn(viewData_->songX_)) { // trk2als: el último loop
        if (*c == 0xFF) {
            unsigned char clip = (lastClip_ == 0xFF) ? freeClip() : lastClip_;
            if (clip == 0xFF) return;
            *c = clip;
            lastClip_ = clip;
            isDirty_ = true;
        } else {
            lastClip_ = *c;
        }
        return;
    }
    if (*c == 0xFF) {
        *c = lastChain_;
        isDirty_ = true;
    } else {
        lastChain_ = *c;
    }
};

/******************************************************
 clonePosition:
        slim clone current position
 ******************************************************/

void SongView::clonePosition() {

    // trk2als: como Duplicar en la Session de Live: la copia aparece en la
    // primera celda libre debajo y el cursor se va a ella. En una pista de
    // audio se repite el mismo loop.
    unsigned char *pos = viewData_->GetCurrentSongPointer();
    unsigned char current = *pos;
    if (current == 255)
        return;
    int col = viewData_->songX_;
    int row = viewData_->songY_ + viewData_->songOffset_;
    int target = -1;
    for (int r = row + 1; r < SONG_ROW_COUNT && target < 0; r++)
        if (viewData_->song_->data_[col + SONG_CHANNEL_COUNT * r] == 0xFF) target = r;
    if (target < 0) {
        View::SetNotification("no hay lugar abajo");
        return;
    }
    unsigned char value = current;
    if (!isAudioColumn(col)) {
        unsigned short next = newClipId();
        if (next == NO_MORE_CLIP)
            return;
        // el clon es un clip independiente con sus notas, su largo y su loop
        viewData_->song_->clips_->Copy(current, next);
        int ls, le;
        if (viewData_->song_->GetClipLoop(current, ls, le))
            viewData_->song_->SetClipLoop(next, ls, le);
        value = (unsigned char)next;
    }
    viewData_->song_->data_[col + SONG_CHANNEL_COUNT * target] = value;
    updateCursor(0, target - row);
    if (!isAudioColumn(col)) nameNewChain(value);
    View::SetNotification("clip duplicado abajo");
    isDirty_ = true;
};

/******************************************************
 deepClonePosition:
        deep clone chain and all phrases within
        made by koisignal (https://github.com/koi-ikeno)
 ******************************************************/

void SongView::deepClonePosition() {
    // trk2als: con los clips propios clonar ya es independiente
}

void SongView::extendSelection() {
    GUIRect rect = getSelectionRect();
    if (rect.Left() > 0 || rect.Right() < 7) {
        if (viewData_->songX_ < clipboard_.x_) {
            viewData_->songX_ = 0;
            clipboard_.x_ = 7;
        } else {
            viewData_->songX_ = 7;
            clipboard_.x_ = 0;
        }
        isDirty_ = true;
    } else {
        if (viewData_->songY_ < clipboard_.y_) {
            viewData_->songY_ = 0;
            clipboard_.y_ = 0x17;
        } else {
            clipboard_.y_ = 0;
            viewData_->songY_ = 0x17;
        }
        isDirty_ = true;
    }
}

/******************************************************
 OnFocus:
        called when current view is becoming active
 ******************************************************/

void SongView::OnFocus() {
    clipboard_.active_ = false;
    Player::GetInstance()->SetSequencerMode(SM_LIVE);   // trk2als: siempre como la Session de Live
    // trk2als: lo que cambió en otras pantallas (notas, nombres) entra a la foto
    sesNowValid_ = false;
    checkScaleChange();   // trk2als
};

GUIRect SongView::getSelectionRect() {

    GUIRect selRect(clipboard_.x_, clipboard_.y_ + clipboard_.offset_,
                    viewData_->songX_,
                    viewData_->songY_ + viewData_->songOffset_);

    selRect.Normalize();
    return selRect;
}

/******************************************************
 fillClipboard:
        fill clipboard with current selection value
 ******************************************************/

void SongView::fillClipboardData() {

    // Clear current selection data

    if (!clipboard_.data_)
        SYS_FREE((void *)clipboard_.data_);

    // Prepare selection related information

    GUIRect selRect = getSelectionRect();

    // Set current selection  data

    clipboard_.width_ = selRect.Width() + 1;
    clipboard_.height_ = selRect.Height() + 1;
    clipboard_.srcLeft_ = selRect.Left();

    clipboard_.data_ =
        (unsigned char *)SYS_MALLOC(clipboard_.width_ * clipboard_.height_);

    unsigned char *src = viewData_->song_->data_ + selRect.Left() +
                         SONG_CHANNEL_COUNT * selRect.Top();
    unsigned char *dst = clipboard_.data_;

    for (int j = 0; j < clipboard_.height_; j++) {
        for (int i = 0; i < clipboard_.width_; i++) {
            *dst++ = *src++;
        }
        src += (SONG_CHANNEL_COUNT - clipboard_.width_);
    }
};

/******************************************************
 copySelection:
        copy current selection to clipboard
 ******************************************************/

void SongView::copySelection() {

    fillClipboardData();
    clipboard_.active_ = false;
    viewMode_ = VM_NORMAL;
    viewData_->songX_ = saveX_;
    viewData_->songY_ = saveY_;
    viewData_->songOffset_ = saveOffset_;
    View::SetNotification("copied selection");
}

/******************************************************
 cutSelection:
        cut current selection to clipboard
 ******************************************************/

void SongView::cutSelection() {

    // first copy the data to clipboard

    fillClipboardData();
    GUIRect selRect = getSelectionRect();

    // trk2als: como en la Session de Live, cortar vacía las celdas y lo de
    // abajo se queda en su lugar (LGPT subía todas las filas)
    for (int y = selRect.Top(); y <= selRect.Bottom(); y++)
        for (int x = selRect.Left(); x <= selRect.Right(); x++)
            viewData_->song_->data_[x + SONG_CHANNEL_COUNT * y] = 0xFF;

    clipboard_.active_ = false;
    viewMode_ = VM_NORMAL;
    viewData_->songX_ = saveX_;
    viewData_->songY_ = saveY_;
    viewData_->songOffset_ = saveOffset_;

    isDirty_ = true;
}

/******************************************************
 pasteSelection:
        paste clipboard content to song
 ******************************************************/

void SongView::pasteClipboard() {

    if (!clipboard_.data_)
        return;

    // trk2als: en una pista de audio las celdas son loops y en una MIDI son
    // chains (el mismo número es otra cosa): no se mezclan
    for (int i = 0; i < clipboard_.width_; i++) {
        int from = clipboard_.srcLeft_ + i, to = viewData_->songX_ + i;
        if (to >= SONG_CHANNEL_COUNT) break;
        bool fromAudio = isAudioColumn(from), toAudio = isAudioColumn(to);
        if (fromAudio == toAudio) continue;
        bool any = false;
        for (int j = 0; j < clipboard_.height_; j++) {
            if (clipboard_.data_[j * clipboard_.width_ + i] != 0xFF) any = true;
        }
        if (!any) continue;
        View::SetNotification(fromAudio ? "clips de audio no van en pistas MIDI"
                                        : "clips MIDI no van en pistas de audio");
        return;
    }

    // Check we're not out of scope

    int width = clipboard_.width_;
    int height = clipboard_.height_;

    if (viewData_->songX_ + width > SONG_CHANNEL_COUNT) {
        width = SONG_CHANNEL_COUNT - viewData_->songX_;
    }
    if (viewData_->songY_ + viewData_->songOffset_ + height > SONG_ROW_COUNT) {
        height = SONG_ROW_COUNT - viewData_->songY_ - viewData_->songOffset_;
    } else {

        // Move down from insert point

        unsigned char *dst = viewData_->song_->data_ + viewData_->songX_ +
                             (SONG_ROW_COUNT - 1) * SONG_CHANNEL_COUNT;
        unsigned char *src = dst - height * SONG_CHANNEL_COUNT;

        int rowCount =
            SONG_ROW_COUNT - (viewData_->songY_ + viewData_->songOffset_);

        for (int j = 0; j < rowCount; j++) {
            for (int i = 0; i < width; i++) {
                *dst++ = *src++;
            }
            dst -= (SONG_CHANNEL_COUNT + width);
            src -= (SONG_CHANNEL_COUNT + width);
        }
    }

    // Prepare copy pointer

    unsigned char *dst = viewData_->GetCurrentSongPointer();
    unsigned char *src = clipboard_.data_;

    for (int j = 0; j < height; j++) {
        for (int i = 0; i < width; i++) {
            *dst++ = *src++;
        }
        dst += (SONG_CHANNEL_COUNT - width);
        src += (clipboard_.width_ - width);
    }

    updateCursor(0, height);
}

void SongView::unMuteAll() {

    UIController *controller = UIController::GetInstance();
    controller->UnMuteAll();
};

// trk2als: mute y solo solo con el gesto de LSDJ (B + Select / B + Start), no
// con los atajos de LGPT (R + B / R + A / L ...)
bool SongView::lsdjGesture(bool solo) {
    unsigned short p = View::physMask_;
    return (p & EPBM_B) && (p & (solo ? EPBM_START : EPBM_SELECT));
}

void SongView::toggleMute() {

    UIController *controller = UIController::GetInstance();

    int from = viewData_->songX_;
    int to = from;
    if (clipboard_.active_) {
        GUIRect r = getSelectionRect();
        from = r.Left();
        to = r.Right();
    };
    controller->ToggleMute(from, to);
    viewMode_ = (viewMode_ != VM_MUTEON) ? VM_MUTEON : VM_NORMAL;
};

void SongView::switchSoloMode() {

    UIController *controller = UIController::GetInstance();
    int from = viewData_->songX_;
    int to = from;
    if (clipboard_.active_) {
        GUIRect r = getSelectionRect();
        from = r.Left();
        to = r.Right();
    };
    bool soloing = (viewMode_ != VM_SOLOON);
    controller->SwitchSoloMode(from, to, soloing);
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) soloed_[i] = soloing && i >= from && i <= to;   // la "S"
    viewMode_ = soloing ? VM_SOLOON : VM_NORMAL;
    isDirty_ = true;
};

void SongView::onStart() {
    // Always play with zero offset in chains when in SongView
    viewData_->chainRow_ = 0;
    Player *player = Player::GetInstance();
    unsigned char from = viewData_->songX_;
    unsigned char to = from;
    if (clipboard_.active_) {
        GUIRect r = getSelectionRect();
        from = r.Left();
        to = r.Right();
    }
    int renderMode = viewData_->renderMode_;
    if (renderMode > 0 && !player->IsRunning()) {
        viewData_->isRendering_ = true;
        View::SetNotification("Rendering started!");
    } else if (viewData_->isRendering_ && player->IsRunning()) {
        viewData_->isRendering_ = false;
        View::SetNotification("Rendering done!");
    }
    (void)from; (void)to;
    player->Transport();   // trk2als: Start = el transporte (como la barra espaciadora de Live)
};

// trk2als: lo que pasa después de sonar (escena o clip): Y + ↑ ↓ las vueltas
// (0 = nada: se queda sonando), Y + ← pone el stop y Y + → lo quita. Devuelve
// si cambió
bool SongView::followEdit(int &f, unsigned int mask) {
    int count = f & Song::FOLLOW_COUNT;
    bool stop = (f & Song::FOLLOW_STOP) != 0;
    int was = f;
    if (mask & EPBM_UP) count++;
    if (mask & EPBM_DOWN) count--;
    if (count < 0) count = 0;
    if (count > 16) count = 16;
    if (mask & EPBM_LEFT) { stop = true; if (count < 1) count = 1; }   // stop sin vueltas no dice nada: x1
    if (mask & EPBM_RIGHT) stop = false;
    if (count == 0) stop = false;
    f = count | (stop ? Song::FOLLOW_STOP : 0);
    return f != was;
}

void SongView::followNotice(int f) {
    int count = f & Song::FOLLOW_COUNT;
    char b[48];
    if (count == 0) snprintf(b, sizeof(b), "sin vueltas: se queda sonando");
    else if (f & Song::FOLLOW_STOP) snprintf(b, sizeof(b), "x%d y se detiene", count);
    else snprintf(b, sizeof(b), "x%d y sigue lo de abajo", count);
    View::SetNotification(b);
}

// "x4" y, con stop, un cuadrito; con la letra grande si cabe en 'room'
void SongView::drawFollow(int x, int y, int room, int f, GUIColor c) {
    int count = f & Song::FOLLOW_COUNT;
    if (count <= 0) return;
    bool stop = (f & Song::FOLLOW_STOP) != 0;
    char rb[8];
    if (viewData_->song_->followOff_) strcpy(rb, "--");   // apagadas: guardadas, sin número
    else snprintf(rb, sizeof(rb), "x%d", count);
    int len = int(strlen(rb));
    int scale = (16 * len + (stop ? 12 : 0) <= room) ? 1 : 0;
    int cw = scale ? 16 : 8;
    DrawText(x, y + (scale ? 0 : 4), rb, c, scale);
    if (stop) FillRect(x + cw * len + 2, y + (scale ? 3 : 5), scale ? 9 : 7, scale ? 9 : 7, c, 1);
}

// trk2als: "posarse en la escena siguiente" (menú, SCENENEXT en config.xml):
// al lanzar una escena el cursor baja a la que sigue, lista para lanzarse
void SongView::sceneLaunched() {
    const char *v = Config::GetInstance()->GetValue("SCENENEXT");
    if (v && !strcasecmp(v, "YES")) updateCursor(0, 1);
}

// trk2als: L + Start (el atajo de LGPT/LSDJ para "tocar la fila"): lanza la
// escena de la fila del cursor desde cualquier pista, igual que A en la
// columna de escenas
void SongView::startCurrentRow() {
    Player *player = Player::GetInstance();
    player->LaunchScene(viewData_->songY_ + viewData_->songOffset_);
    View::SetNotification("escena lanzada");
    sceneLaunched();
}

void SongView::startImmediate() {
    Player *player = Player::GetInstance();

    unsigned char from = viewData_->songX_;
    unsigned char to = from;
    player->OnSongStartButton(from, to, false, true);
}

void SongView::onStop() {
    // Always play with zero offset in chains when in SongView
    viewData_->chainRow_ = 0;
    Player *player = Player::GetInstance();
    unsigned char from = viewData_->songX_;
    unsigned char to = from;
    if (clipboard_.active_) {
        GUIRect r = getSelectionRect();
        from = r.Left();
        to = r.Right();
    }

    player->OnSongStartButton(from, to, true, false);
};

void SongView::jumpToNextSection(int direction) {

    int current = viewData_->songY_ + viewData_->songOffset_;
    bool foundGap = false;
    for (int i = 0; i < SONG_ROW_COUNT; i++) {
        unsigned char *start = viewData_->song_->data_ + viewData_->songX_ +
                               SONG_CHANNEL_COUNT * current;
        if (foundGap && (*start != 0xFF)) {
            break;
        } else {
            if (*start == 0xFF) {
                foundGap = true;
            }
        }
        current += direction;
        if (current < 0) {
            current += SONG_ROW_COUNT;
        }
        if (current >= SONG_ROW_COUNT) {
            current -= SONG_ROW_COUNT;
        }
    }
    // If we go backwards, we stil have to go to the beginning of the block

    if (direction < 0) {
        while (current > 0) {
            unsigned char *start = viewData_->song_->data_ + viewData_->songX_ +
                                   SONG_CHANNEL_COUNT * current;
            if (*start == 0xFF) {
                current++;
                break;
            };
            current--;
        };
    }

    // Update viewdata position from current

    if ((current - viewData_->songOffset_ > 0x17) ||
        (current - viewData_->songOffset_ < 0)) {
        viewData_->songOffset_ = current - 4;
        if (viewData_->songOffset_ < 0) {
            viewData_->songOffset_ = 0;
        }
    }
    viewData_->songY_ = current - viewData_->songOffset_;
    isDirty_ = true;
}

/******************************************************
 ProcessButtonMask:
        process button mask even coming from the main
        application window
 ******************************************************/

void SongView::ProcessButtonMask(unsigned short mask, bool pressed) {
    if (!sesNowValid_) { takeSesSnap(sesNow_); sesNowValid_ = true; }
    handleButtonMask(mask, pressed);
    checkHistory();
}

/************************************************************
 trk2als: deshacer / rehacer en la Session
 ************************************************************/

void SongView::takeSesSnap(SesSnap &s) {
    Song *song = viewData_->song_;
    s.grid.assign(song->data_, song->data_ + SONG_CHANNEL_COUNT * SONG_ROW_COUNT);
    s.reps.assign(song->sceneRep_, song->sceneRep_ + SONG_ROW_COUNT);
    s.nostop.assign(song->noStop_, song->noStop_ + SONG_CHANNEL_COUNT * SONG_ROW_COUNT);
    s.clips.clear();
    for (int c = 0; c < SONG_CHANNEL_COUNT; c++) {
        if (isAudioColumn(c)) continue;
        for (int r = 0; r < SONG_ROW_COUNT; r++) {
            unsigned char d = song->data_[c + SONG_CHANNEL_COUNT * r];
            if (d != 0xFF && !s.clips.count(d)) s.clips[d] = song->clips_->Get(d);
        }
    }
}

void SongView::restoreSesSnap(const SesSnap &s) {
    Song *song = viewData_->song_;
    memcpy(song->data_, &s.grid[0], s.grid.size());
    if (s.reps.size() == SONG_ROW_COUNT) memcpy(song->sceneRep_, &s.reps[0], SONG_ROW_COUNT);
    if (s.nostop.size() == SONG_CHANNEL_COUNT * SONG_ROW_COUNT) memcpy(song->noStop_, &s.nostop[0], s.nostop.size());
    for (std::map<int, Clip>::const_iterator it = s.clips.begin(); it != s.clips.end(); ++it)
        song->clips_->Get(it->first) = it->second;
    // trk2als: el sonido de la pista, como estaba
    Project *project = viewData_->project_;
    if (s.tempo > 0) project->FindVariable(VAR_TEMPO)->SetInt(s.tempo);
    if (s.instrTrack >= 0 && project->TrackExists(s.instrTrack)) {
        int owner = project->GetTrackInstrument(s.instrTrack);
        if (owner >= 0 && owner < MAX_SAMPLEINSTRUMENT_COUNT) {
            SampleInstrument *si = (SampleInstrument *)project->GetInstrumentBank()->GetInstrument(owner);
            InstrumentPresets::Restore(si, s.instr);
            project->SetTrackName(s.instrTrack, s.trackName.c_str());
        }
    }
}

void SongView::snapInstr(SesSnap &s, int track) {
    Project *project = viewData_->project_;
    s.instrTrack = -1;
    if (!project->TrackExists(track)) return;
    int owner = project->GetTrackInstrument(track);
    if (owner < 0 || owner >= MAX_SAMPLEINSTRUMENT_COUNT) return;
    SampleInstrument *si = (SampleInstrument *)project->GetInstrumentBank()->GetInstrument(owner);
    InstrumentPresets::Capture(si, s.instr);
    s.trackName = project->GetTrackName(track);
    s.instrTrack = track;
}

// trk2als: antes de cambiar el sonido de una pista: va a la historia (Select+L
// lo regresa) y la pista se calla mientras su instrumento se reescribe
void SongView::beginSoundChange(int track) {
    SesSnap before;
    takeSesSnap(before);
    snapInstr(before, track);
    sesUndo_.push_back(before);
    if (sesUndo_.size() > 48) sesUndo_.erase(sesUndo_.begin());
    sesRedo_.clear();
    Player::GetInstance()->HoldTrack(track, true);
}

void SongView::endSoundChange(int track) {
    Player::GetInstance()->HoldTrack(track, false);
    takeSesSnap(sesNow_);
    sesNowValid_ = true;
}

void SongView::checkHistory() {
    Song *song = viewData_->song_;
    if (!sesNowValid_ || sesNow_.grid.size() != SONG_CHANNEL_COUNT * SONG_ROW_COUNT) return;
    if (memcmp(&sesNow_.grid[0], song->data_, sesNow_.grid.size()) == 0 &&
        (sesNow_.reps.size() != SONG_ROW_COUNT || memcmp(&sesNow_.reps[0], song->sceneRep_, SONG_ROW_COUNT) == 0))
        return;
    sesUndo_.push_back(sesNow_);
    if (sesUndo_.size() > 48) sesUndo_.erase(sesUndo_.begin());
    sesRedo_.clear();
    takeSesSnap(sesNow_);
}

void SongView::CaptureBegin() {
    takeSesSnap(capBefore_);
    capBefore_.tempo = viewData_->project_->FindVariable(VAR_TEMPO)->GetInt();
}

void SongView::CaptureCommit() {
    sesUndo_.push_back(capBefore_);
    if (sesUndo_.size() > 48) sesUndo_.erase(sesUndo_.begin());
    sesRedo_.clear();
    takeSesSnap(sesNow_);
    sesNowValid_ = true;
}

bool SongView::Undo(bool redo) {
    std::vector<SesSnap> &from = redo ? sesRedo_ : sesUndo_;
    std::vector<SesSnap> &to = redo ? sesUndo_ : sesRedo_;
    if (from.empty()) {
        View::SetNotification(redo ? "nada que rehacer" : "nada que deshacer");
        return true;
    }
    int it = from.back().instrTrack;
    if (it >= 0) Player::GetInstance()->HoldTrack(it, true);
    MixerService::GetInstance()->Lock();
    SesSnap now;
    takeSesSnap(now);
    if (it >= 0) snapInstr(now, it);
    if (from.back().tempo > 0) now.tempo = viewData_->project_->FindVariable(VAR_TEMPO)->GetInt();
    to.push_back(now);
    restoreSesSnap(from.back());
    from.pop_back();
    takeSesSnap(sesNow_);
    sesNowValid_ = true;
    MixerService::GetInstance()->Unlock();
    if (it >= 0) Player::GetInstance()->HoldTrack(it, false);
    clipboard_.active_ = false;
    viewMode_ = VM_NORMAL;
    View::SetNotification(redo ? "rehecho" : "deshecho");
    isDirty_ = true;
    return true;
}

/************************************************************
 trk2als: edición en la Session con los gestos del clip
 ************************************************************/

GUIRect SongView::markRect() {
    GUIRect r(clipboard_.x_, clipboard_.y_ + clipboard_.offset_, viewData_->songX_,
              viewData_->songY_ + viewData_->songOffset_);
    r.Normalize();
    return r;
}

void SongView::startMark() {
    viewMode_ = VM_NORMAL;
    canDeepClone_ = false;
    clipboard_.active_ = true;
    clipboard_.x_ = viewData_->songX_;
    clipboard_.y_ = viewData_->songY_;
    clipboard_.offset_ = viewData_->songOffset_;
    sesMarking_ = true;
    sesDupDone_ = false;
    sesBPending_ = sesAPending_ = sesAMoved_ = false;
    View::SetNotification("marcando: flechas para agrandar");
    isDirty_ = true;
}

void SongView::endMark() {
    sesMarking_ = false;
    clipboard_.active_ = false;
    viewMode_ = VM_NORMAL;
    isDirty_ = true;
}

void SongView::copyMark(std::vector<SesCell> &out) {
    out.clear();
    GUIRect r = markRect();
    Song *song = viewData_->song_;
    for (int c = r.Left(); c <= r.Right(); c++)
        for (int w = r.Top(); w <= r.Bottom(); w++) {
            unsigned char d = song->data_[c + SONG_CHANNEL_COUNT * w];
            if (d == 0xFF) continue;
            SesCell cell;
            cell.dx = c - r.Left();
            cell.dy = w - r.Top();
            cell.audio = isAudioColumn(c);
            cell.value = d;
            if (!cell.audio) cell.clip = song->clips_->Get(d);
            out.push_back(cell);
        }
}

// pega (los clips MIDI y de audio como clips nuevos e independientes); devuelve cuántos
int SongView::pasteCells(const std::vector<SesCell> &cells, int col, int row, int &skipped) {
    Song *song = viewData_->song_;
    Project *project = viewData_->project_;
    int n = 0;
    skipped = 0;
    for (size_t k = 0; k < cells.size(); k++) {
        const SesCell &cell = cells[k];
        int c = col + cell.dx, w = row + cell.dy;
        if (c < 0 || c >= SONG_CHANNEL_COUNT || w < 0 || w >= SONG_ROW_COUNT ||
            !project->TrackExists(c) || isAudioColumn(c) != cell.audio) {
            skipped++;
            continue;
        }
        unsigned char *dst = &song->data_[c + SONG_CHANNEL_COUNT * w];
        if (cell.audio) {
            // trk2als: un clip de audio pegado es independiente (como en Live):
            // si el original sigue en alguna celda, una copia en un lugar libre;
            // si ya no está (se cortó), el mismo
            unsigned char v = cell.value;
            bool inUse = false;
            for (int i = 0; i < SONG_ROW_COUNT * SONG_CHANNEL_COUNT && !inUse; i++)
                inUse = song->data_[i] == v && isAudioColumn(i % SONG_CHANNEL_COUNT) && &song->data_[i] != dst;
            if (inUse) {
                unsigned char nv = freeClip();
                if (nv == 0xFF || !project->GetInstrumentBank()->CopyInto(v, nv)) { skipped++; continue; }
                v = nv;
            }
            *dst = v;
        } else {
            unsigned short id = newClipId();
            if (id == NO_MORE_CLIP) { skipped++; continue; }
            song->clips_->Get(id) = cell.clip;
            *dst = (unsigned char)id;
            nameNewChain((unsigned char)id, c);
        }
        n++;
    }
    return n;
}

// A + flechas: lo marcado se mueve (sólo a celdas libres de su mismo tipo)
bool SongView::moveMark(int dx, int dy) {
    GUIRect r = markRect();
    Song *song = viewData_->song_;
    if (r.Left() + dx < 0 || r.Right() + dx >= viewData_->project_->TrackCount() ||
        r.Top() + dy < 0 || r.Bottom() + dy >= SONG_ROW_COUNT)
        return false;
    for (int c = r.Left(); c <= r.Right(); c++)
        for (int w = r.Top(); w <= r.Bottom(); w++) {
            if (song->data_[c + SONG_CHANNEL_COUNT * w] == 0xFF) continue;
            int nc = c + dx, nw = w + dy;
            if (isAudioColumn(nc) != isAudioColumn(c)) return false;
            bool inside = nc >= r.Left() && nc <= r.Right() && nw >= r.Top() && nw <= r.Bottom();
            if (!inside && song->data_[nc + SONG_CHANNEL_COUNT * nw] != 0xFF) return false;
        }
    std::vector<unsigned char> tmp;
    for (int c = r.Left(); c <= r.Right(); c++)
        for (int w = r.Top(); w <= r.Bottom(); w++) {
            tmp.push_back(song->data_[c + SONG_CHANNEL_COUNT * w]);
            song->data_[c + SONG_CHANNEL_COUNT * w] = 0xFF;
        }
    size_t k = 0;
    for (int c = r.Left(); c <= r.Right(); c++)
        for (int w = r.Top(); w <= r.Bottom(); w++, k++)
            if (tmp[k] != 0xFF) song->data_[(c + dx) + SONG_CHANNEL_COUNT * (w + dy)] = tmp[k];
    clipboard_.x_ += dx;
    clipboard_.y_ += dy;
    updateCursor(dx, dy);
    return true;
}

// Select + A con algo marcado: la copia va justo abajo (como Duplicar en Live)
void SongView::duplicateMark() {
    GUIRect r = markRect();
    std::vector<SesCell> cells;
    copyMark(cells);
    if (cells.empty()) { View::SetNotification("no hay clips marcados"); return; }
    Song *song = viewData_->song_;
    int h = r.Bottom() - r.Top() + 1;
    int at = -1;
    for (int t = r.Bottom() + 1; t + h <= SONG_ROW_COUNT && at < 0; t++) {
        bool free = true;
        for (size_t k = 0; k < cells.size() && free; k++)
            if (song->data_[(r.Left() + cells[k].dx) + SONG_CHANNEL_COUNT * (t + cells[k].dy)] != 0xFF)
                free = false;
        if (free) at = t;
    }
    if (at < 0) { View::SetNotification("no hay lugar abajo"); return; }
    int skipped;
    int n = pasteCells(cells, r.Left(), at, skipped);
    // el cursor se va a la copia
    int dy = at - r.Top();
    clipboard_.y_ += dy;
    updateCursor(0, dy);
    char b[40];
    snprintf(b, sizeof(b), n == 1 ? "clip duplicado abajo" : "%d clips duplicados abajo", n);
    View::SetNotification(b);
}

/************************************************************
 trk2als: editar escenas (filas enteras, desde la columna de escenas)
 ************************************************************/

void SongView::scnRange(int &top, int &bot) {
    int cur = viewData_->songY_ + viewData_->songOffset_;
    top = bot = cur;
    if (scnMarking_) {
        top = scnMarkRow_ < cur ? scnMarkRow_ : cur;
        bot = scnMarkRow_ < cur ? cur : scnMarkRow_;
    }
}

void SongView::scnCopy(int top, int bot, std::vector<SesCell> &cells, std::vector<unsigned char> &reps) {
    cells.clear();
    reps.clear();
    Song *song = viewData_->song_;
    for (int w = top; w <= bot; w++) {
        reps.push_back(song->sceneRep_[w]);
        for (int c = 0; c < SONG_CHANNEL_COUNT; c++) {
            unsigned char d = song->data_[c + SONG_CHANNEL_COUNT * w];
            if (d == 0xFF) continue;
            SesCell cell;
            cell.dx = c;
            cell.dy = w - top;
            cell.audio = isAudioColumn(c);
            cell.value = d;
            if (!cell.audio) cell.clip = song->clips_->Get(d);
            cells.push_back(cell);
        }
    }
}

// n filas vacías en 'at' (lo de abajo baja); no se puede si se perdería algo
bool SongView::scnInsert(int at, int n) {
    Song *song = viewData_->song_;
    for (int w = SONG_ROW_COUNT - n; w < SONG_ROW_COUNT; w++)
        for (int c = 0; c < SONG_CHANNEL_COUNT; c++)
            if (song->data_[c + SONG_CHANNEL_COUNT * w] != 0xFF) return false;
    memmove(song->data_ + SONG_CHANNEL_COUNT * (at + n), song->data_ + SONG_CHANNEL_COUNT * at,
            SONG_CHANNEL_COUNT * (SONG_ROW_COUNT - at - n));
    memset(song->data_ + SONG_CHANNEL_COUNT * at, 0xFF, SONG_CHANNEL_COUNT * n);
    memmove(song->noStop_ + SONG_CHANNEL_COUNT * (at + n), song->noStop_ + SONG_CHANNEL_COUNT * at,
            SONG_CHANNEL_COUNT * (SONG_ROW_COUNT - at - n));
    memset(song->noStop_ + SONG_CHANNEL_COUNT * at, 0, SONG_CHANNEL_COUNT * n);
    memmove(song->sceneRep_ + at + n, song->sceneRep_ + at, SONG_ROW_COUNT - at - n);
    memset(song->sceneRep_ + at, 0, n);
    for (int c = 0; c < SONG_CHANNEL_COUNT; c++)   // lo que suena se va con su fila
        if (viewData_->songPlayPos_[c] >= at && viewData_->songPlayPos_[c] + n < SONG_ROW_COUNT)
            viewData_->songPlayPos_[c] += n;
    return true;
}

void SongView::scnDelete(int top, int bot) {
    Song *song = viewData_->song_;
    int n = bot - top + 1;
    memmove(song->data_ + SONG_CHANNEL_COUNT * top, song->data_ + SONG_CHANNEL_COUNT * (bot + 1),
            SONG_CHANNEL_COUNT * (SONG_ROW_COUNT - bot - 1));
    memset(song->data_ + SONG_CHANNEL_COUNT * (SONG_ROW_COUNT - n), 0xFF, SONG_CHANNEL_COUNT * n);
    memmove(song->noStop_ + SONG_CHANNEL_COUNT * top, song->noStop_ + SONG_CHANNEL_COUNT * (bot + 1),
            SONG_CHANNEL_COUNT * (SONG_ROW_COUNT - bot - 1));
    memset(song->noStop_ + SONG_CHANNEL_COUNT * (SONG_ROW_COUNT - n), 0, SONG_CHANNEL_COUNT * n);
    memmove(song->sceneRep_ + top, song->sceneRep_ + bot + 1, SONG_ROW_COUNT - bot - 1);
    memset(song->sceneRep_ + SONG_ROW_COUNT - n, 0, n);
    for (int c = 0; c < SONG_CHANNEL_COUNT; c++)
        if (viewData_->songPlayPos_[c] > bot) viewData_->songPlayPos_[c] -= n;
}

bool SongView::scnPaste(int at, const std::vector<SesCell> &cells, const std::vector<unsigned char> &reps, int n) {
    if (n <= 0) return false;
    if (!scnInsert(at, n)) { View::SetNotification("no hay lugar abajo"); return false; }
    int skipped;
    pasteCells(cells, 0, at, skipped);
    for (int k = 0; k < n && k < (int)reps.size(); k++) viewData_->song_->sceneRep_[at + k] = reps[k];
    return true;
}

bool SongView::sceneButton(unsigned short phys, unsigned short v, bool pressed, bool repeat) {
    bool sel = (phys & EPBM_SELECT) != 0;
    int cur = viewData_->songY_ + viewData_->songOffset_;
    if (!pressed) {
        if (v == EPBM_B && scnBPending_ && scnMarking_) {   // B sola: copia lo marcado
            scnBPending_ = false;
            int top, bot;
            scnRange(top, bot);
            scnCopy(top, bot, scnClip_, scnReps_);
            scnRows_ = bot - top + 1;
            char b[40];
            snprintf(b, sizeof(b), scnRows_ == 1 ? "escena copiada" : "%d escenas copiadas", scnRows_);
            View::SetNotification(b);
            scnMarking_ = false;
            isDirty_ = true;
            return true;
        }
        return scnMarking_;
    }
    if (repeat && !(v & (EPBM_UP | EPBM_DOWN))) return scnMarking_;
    if (v == EPBM_SELECT) return scnMarking_;   // Select solo no suelta la marca (Select + A la duplica)
    if (v != EPBM_B) scnBPending_ = false;
    bool changed = false;
    if (!sesNowValid_) { takeSesSnap(sesNow_); sesNowValid_ = true; }
    if (!scnMarking_ && sel && v == EPBM_B && !(phys & EPBM_A)) {   // Select, B: marcar escenas
        scnMarking_ = true;
        scnMarkRow_ = cur;
        View::SetNotification("marcando escenas: ↑ ↓");
        isDirty_ = true;
        return true;
    }
    if (v == EPBM_A && (phys & EPBM_B)) {   // B + A: borra (lo de abajo sube)
        int top, bot;
        scnRange(top, bot);
        MixerService::GetInstance()->Lock();
        scnDelete(top, bot);
        MixerService::GetInstance()->Unlock();
        char b[40];
        snprintf(b, sizeof(b), bot == top ? "escena borrada" : "%d escenas borradas", bot - top + 1);
        View::SetNotification(b);
        scnBPending_ = false;
        if (scnMarking_) { scnMarking_ = false; updateCursor(0, top - cur); }
        changed = true;
    } else if (v == EPBM_A && sel) {
        MixerService::GetInstance()->Lock();
        if (scnMarking_) {   // Select + A con escenas marcadas: duplicarlas justo abajo
            int top, bot;
            scnRange(top, bot);
            std::vector<SesCell> cells;
            std::vector<unsigned char> reps;
            scnCopy(top, bot, cells, reps);
            if (scnPaste(bot + 1, cells, reps, bot - top + 1)) {
                View::SetNotification(bot == top ? "escena duplicada abajo" : "escenas duplicadas abajo");
                scnMarkRow_ = bot + 1;   // la marca se va a la copia
                updateCursor(0, (bot + 1 + (cur - top)) - cur);
            }
        } else if (scnRows_ > 0) {   // Select + A: pegar aquí (lo de abajo baja)
            if (scnPaste(cur, scnClip_, scnReps_, scnRows_))
                View::SetNotification(scnRows_ == 1 ? "escena pegada" : "escenas pegadas");
        } else {
            View::SetNotification("nada que pegar (Select, B, B copia)");
        }
        MixerService::GetInstance()->Unlock();
        changed = true;
    } else if (scnMarking_) {
        if (v == EPBM_B) scnBPending_ = true;
        else if (v == EPBM_UP) updateCursor(0, -1);
        else if (v == EPBM_DOWN) updateCursor(0, 1);
        else if (v == EPBM_A) { scnMarking_ = false; View::SetNotification("marca cancelada"); }
        else { scnMarking_ = false; isDirty_ = true; return false; }
        isDirty_ = true;
        return true;
    } else {
        return false;
    }
    checkHistory();
    isDirty_ = true;
    return true;
}

bool SongView::InterceptButton(unsigned short phys, unsigned short v, bool pressed, bool repeat) {
    if (headerMode_ && !(phys & EPBM_B)) {   // trk2als: Select en la cabecera espera la A (Select + A)
        if (v == EPBM_SELECT) return true;
        if (pressed && !repeat && v == EPBM_A && (phys & EPBM_SELECT)) { openMidiPick(); return true; }
    }
    // trk2als: L / R tocados solos (sin otro botón en medio), como la octava en
    // el clip: L baja una página (las filas que se ven), R sube; R tres veces
    // rápido va a la cabecera de la pista (su sonido, su tipo). L + algo sigue
    // siendo su atajo
    static unsigned short pageTap = 0;
    if (pressed && !repeat) pageTap = ((v == EPBM_L || v == EPBM_R) && phys == v) ? v : 0;
    if (!pressed && v == pageTap && v) {
        pageTap = 0;
        static unsigned int rTaps[2] = {0, 0};
        unsigned int now = SDL_GetTicks();
        if (v == EPBM_R && !sesMarking_ && !sesPasting_ && !headerMode_ &&
            rTaps[0] && now - rTaps[0] < 900) {
            rTaps[0] = rTaps[1] = 0;
            rowMode_ = false;
            clampTrackCursor();
            headerMode_ = true;
            isDirty_ = true;
            return true;
        }
        if (v == EPBM_R) { rTaps[0] = rTaps[1]; rTaps[1] = now; }
        else rTaps[0] = rTaps[1] = 0;
        if (!sesMarking_ && !sesPasting_ && !headerMode_) {
            // la página y el cursor juntos; con pocas filas, el cursor se posa en la última que hay
            int page = v == EPBM_L ? View::songRowCount_ : -View::songRowCount_;
            int abs = viewData_->songY_ + viewData_->songOffset_ + page;
            if (abs < 0) abs = 0;
            if (abs > SONG_ROW_COUNT - 1) abs = SONG_ROW_COUNT - 1;
            int off = viewData_->songOffset_ + page;
            if (off < 0) off = 0;
            viewData_->songOffset_ = off;
            viewData_->songY_ = abs - off;
            if (viewData_->songY_ < 0) { viewData_->songOffset_ = abs; viewData_->songY_ = 0; }
            clampRows();
            isDirty_ = true;
            return true;
        }
    }
    if (rowMode_ && !headerMode_) return sceneButton(phys, v, pressed, repeat);
    if (rowMode_ || headerMode_) return false;
    bool sel = (phys & EPBM_SELECT) != 0;
    const unsigned short arrows = EPBM_UP | EPBM_DOWN | EPBM_LEFT | EPBM_RIGHT;
    int dx = (v == EPBM_LEFT) ? -1 : (v == EPBM_RIGHT) ? 1 : 0;
    int dy = (v == EPBM_UP) ? -1 : (v == EPBM_DOWN) ? 1 : 0;

    if (!sesMarking_ && !sesPasting_) {
        if (!pressed || repeat) return false;
        if (sel && v == EPBM_B && !(phys & EPBM_A)) {      // Select, B: marcar
            startMark();
            return true;
        }
        if (sel && v == EPBM_A && !(phys & EPBM_B) && viewMode_ != VM_CLONE) {   // Select+A: pegar
            if (sesClip_.empty()) View::SetNotification("nada que pegar");
            else {
                sesPasting_ = true;
                View::SetNotification("suelta A para pegar");
            }
            isDirty_ = true;
            return true;
        }
        return false;
    }

    if (v == EPBM_START) {   // tocar / parar: suelta la marca y sigue como siempre
        sesPasting_ = false;
        endMark();
        return false;
    }
    if (sel && (v == EPBM_L || v == EPBM_R)) {   // deshacer / rehacer
        sesPasting_ = false;
        endMark();
        return false;
    }
    if (!sesNowValid_) { takeSesSnap(sesNow_); sesNowValid_ = true; }
    MixerService::GetInstance()->Lock();

    if (sesPasting_) {
        if (pressed && v == EPBM_B) {
            sesPasting_ = false;
            View::SetNotification("pegado cancelado");
        } else if (pressed && (v & arrows)) {
            updateCursor(dx, dy);
        } else if (!pressed && v == EPBM_A) {        // al soltar A queda pegado ahí
            sesPasting_ = false;
            int skipped;
            int n = pasteCells(sesClip_, viewData_->songX_,
                               viewData_->songY_ + viewData_->songOffset_, skipped);
            char b[48];
            if (skipped) snprintf(b, sizeof(b), "%d pegados, %d no caben", n, skipped);
            else snprintf(b, sizeof(b), n == 1 ? "clip pegado" : "%d clips pegados", n);
            View::SetNotification(b);
        }
    } else {   // marcando
        if (pressed) {
            if (v & arrows) sesDupDone_ = false;
            if (v != EPBM_B) sesBPending_ = false;
            if (v != EPBM_A) sesAPending_ = false;
            if (v & arrows) {
                if (phys & EPBM_A) {
                    sesAMoved_ = true;
                    if (!moveMark(dx, dy)) View::SetNotification("ahi no cabe");
                } else {
                    updateCursor(dx, dy);
                }
            } else if (v == EPBM_B && !repeat) {
                if (sel && sesDupDone_) {                // después de duplicar: sigue marcada la copia
                    sesDupDone_ = false;
                    View::SetNotification("marcando la copia");
                } else if (sel) {                        // otra vez Select, B: filas enteras
                    clipboard_.x_ = 0;
                    int last = viewData_->project_->TrackCount() - 1;
                    updateCursor(last - viewData_->songX_, 0);
                    View::SetNotification("marcadas las escenas enteras");
                } else if (phys & EPBM_A) {
                } else {
                    sesBPending_ = true;
                }
            } else if (v == EPBM_A && !repeat) {
                if (sel) {
                    // trk2als: al duplicar se suelta la marca: el cursor queda
                    // en la copia (si no hubo lugar, la marca sigue)
                    int before = clipboard_.y_;
                    duplicateMark();
                    if (clipboard_.y_ != before) endMark();
                } else if (phys & EPBM_B) {              // B + A: corta
                    copyMark(sesClip_);
                    GUIRect r = markRect();
                    for (int c = r.Left(); c <= r.Right(); c++)
                        for (int w = r.Top(); w <= r.Bottom(); w++)
                            viewData_->song_->data_[c + SONG_CHANNEL_COUNT * w] = 0xFF;
                    char b[40];
                    snprintf(b, sizeof(b), sesClip_.size() == 1 ? "clip cortado" : "%d clips cortados",
                             (int)sesClip_.size());
                    View::SetNotification(b);
                    sesBPending_ = false;
                    endMark();
                } else {
                    sesAPending_ = true;
                    sesAMoved_ = false;
                }
            }
        } else {
            if (v == EPBM_B && sesBPending_ && !sel) {   // B sola: copia
                sesBPending_ = false;
                copyMark(sesClip_);
                char b[40];
                snprintf(b, sizeof(b), sesClip_.size() == 1 ? "clip copiado" : "%d clips copiados",
                         (int)sesClip_.size());
                View::SetNotification(b);
                endMark();
            }
            if (v == EPBM_A && sesAPending_) {           // A sola: lanza (una fila) o cancela
                sesAPending_ = false;
                if (!sesAMoved_) {
                    GUIRect r = markRect();
                    if (r.Top() == r.Bottom()) {   // trk2als: los clips marcados de una fila, juntos en el 1
                        Player::GetInstance()->LaunchGroup(r.Top(), r.Left(), r.Right());
                        View::SetNotification(r.Left() == r.Right() ? "clip lanzado" : "grupo lanzado");
                    } else {
                        View::SetNotification("marca cancelada");
                    }
                    endMark();
                }
            }
        }
    }
    MixerService::GetInstance()->Unlock();
    checkHistory();
    isDirty_ = true;
    return true;
}

// lo que lleva el loop de la celda que suena, en milésimas (-1 si no suena)
int SongView::playFraction(int ch, int &total) {
    Player *player = Player::GetInstance();
    total = 0;
    unsigned char clip = viewData_->currentPlayChain_[ch];
    if (!player->IsRunning() || !player->IsChannelPlaying(ch) || clip == 0xFF) return -1;
    int start = 0;
    if (isAudioColumn(ch)) {
        total = player->AudioBars(clip);
    } else {
        int ls, le;
        if (viewData_->song_->GetClipLoop(clip, ls, le)) { start = ls; total = le - ls + 1; }
        else total = viewData_->song_->clips_->Get(clip).pages;
    }
    if (total <= 0) return -1;
    int bar = viewData_->chainPlayPos_[ch] - start;
    int step = viewData_->phrasePlayPos_[ch];
    if (bar < 0) bar = 0;
    if (bar >= total) bar = total - 1;
    return ((bar * 16 + step + 1) * 1000) / (total * 16);
}

void SongView::handleButtonMask(unsigned short mask, bool pressed) {

    // trk2als: Joy2Live: A tocada sobre un clip lo abre al soltarla; B tocada
    // sola quita los mute y solo fijos
    if (pressed) {
        if (mask != EPBM_A) aOpenPending_ = false;
        // LSDJ: lo que quedó muteado o en solo dura "hasta presionar B otra vez"
        if (mask == EPBM_B && !clipboard_.active_ && viewMode_ != VM_MUTEON && viewMode_ != VM_SOLOON) {
            bool any = false;
            Player *pl = Player::GetInstance();
            for (int i = 0; i < SONG_CHANNEL_COUNT; i++) if (pl->IsChannelMuted(i) || soloed_[i]) any = true;
            if (any) {
                unMuteAll();
                for (int i = 0; i < SONG_CHANNEL_COUNT; i++) soloed_[i] = false;
                isDirty_ = true;
            } else if (MidiCapture::Forget(viewData_->songX_)) {
                // trk2als: sin mutes ni solos, B sola olvida lo tocado (como en
                // el clip), para intentar de nuevo la captura
                View::SetNotification("Captura borrada");
                isDirty_ = true;
            }
        }
        bTap_ = false;
    } else {
        if (newSlotCell_ >= 0 && !(mask & EPBM_A)) {   // trk2als: soltó A en '+'
            int cell = newSlotCell_;
            newSlotCell_ = -1;
            aOpenPending_ = false;
            isDirty_ = true;
            if (*viewData_->GetCurrentSongPointer() == 0xFF &&
                int(viewData_->GetCurrentSongPointer() - viewData_->song_->data_) == cell) {
                pickAudio(cell);
            }
            return;
        }
        if (aOpenPending_ && !(mask & EPBM_A)) {
            aOpenPending_ = false;
            // trk2als: como en Live: A lanza el clip (entra en el siguiente
            // compás); para editarlo, Select + →
            if (!headerMode_) {
                Player::GetInstance()->LaunchClip(viewData_->songX_, viewData_->songY_ + viewData_->songOffset_);
                isDirty_ = true;
            }
            return;
        }
        if (bTap_ && !(mask & EPBM_B)) {
            bTap_ = false;
            unMuteAll();   // trk2als: quita mutes y solos (sin restaurar nada)
            for (int i = 0; i < SONG_CHANNEL_COUNT; i++) soloed_[i] = false;
            if (viewMode_ == VM_SOLOON || viewMode_ == VM_MUTEON) viewMode_ = VM_NORMAL;
            isDirty_ = true;
            return;
        }
    }

    if (!pressed) {
        // trk2als: como el manual de LSDJ: B + Select / B + Start valen
        // mientras se sostienen; soltando B primero, se quedan (hasta
        // presionar B otra vez); soltando Select / Start primero, se quitan
        if (viewMode_ == VM_MUTEON) {
            if (mask & EPBM_R) {
                toggleMute();
            } else if (!(mask & (EPBM_B | EPBM_A))) {
                viewMode_ = VM_NORMAL;   // trk2als: quedó fijo
            }
        };
        if (viewMode_ == VM_SOLOON) {
            if (mask & EPBM_R) {
                switchSoloMode();
            } else if (!(mask & (EPBM_B | EPBM_A))) {
                viewMode_ = VM_NORMAL;   // trk2als: quedó fijo
            }
        };
        return;
    };

    if (headerMode_) { // trk2als: en la cabecera se cambia el tipo de pista
        processHeaderButtonMask(mask);
        return;
    }
    if (rowMode_) {   // trk2als: en la columna de filas se lanza / detiene la escena
        processRowButtonMask(mask);
        return;
    }

    if (viewMode_ == VM_NEW && isAudioColumn(viewData_->songX_)) {
        // trk2als: A otra vez = loop nuevo (un instrumento libre), como la chain nueva en MIDI
        if (mask == EPBM_A) {
            unsigned char clip = freeClip();
            if (clip != 0xFF) {
                *viewData_->GetCurrentSongPointer() = clip;
                lastClip_ = clip;
                isDirty_ = true;
            }
            mask &= (0xFFFF - EPBM_A);
        }
        viewMode_ = VM_NORMAL;
    }

    if (viewMode_ == VM_NEW) {
        if (mask == EPBM_A) {
            createClip();
            mask &= (0xFFFF - EPBM_A);
        }
    }

    if (viewMode_ == VM_CLONE) {
        if ((mask & EPBM_A) && (mask & EPBM_L)) {
            clonePosition();
            mask &= (0xFFFF - (EPBM_A | EPBM_L));
            canDeepClone_ = false;   // trk2als: ya es independiente
        } else {
            viewMode_ = VM_SELECTION;
        }
    };

    if (canDeepClone_ && (mask & EPBM_A) && (mask & EPBM_L)) {
        deepClonePosition();
        mask &= (0xFFFF - (EPBM_A | EPBM_L));
        canDeepClone_ = false;
    }
    if (clipboard_.active_) {
        viewMode_ = VM_SELECTION;
    };
    // Process selection related keys

    if (viewMode_ == VM_SELECTION) {
        if (clipboard_.active_ == false) {
            clipboard_.active_ = true;
            clipboard_.x_ = viewData_->songX_;
            clipboard_.y_ = viewData_->songY_;
            clipboard_.offset_ = viewData_->songOffset_;
            saveX_ = clipboard_.x_;
            saveY_ = clipboard_.y_;
            saveOffset_ = clipboard_.offset_;
        }
        processSelectionButtonMask(mask);
    } else {

        // Switch back to normal mode

        viewMode_ = VM_NORMAL;
        processNormalButtonMask(mask);
    }
}

// trk2als: Y + Start: arma la grabación en la celda del cursor; otra vez:
// esperando la cancela, grabando termina en el siguiente compás
void SongView::recToggle() {
    recAt(viewData_->songX_, viewData_->songY_ + viewData_->songOffset_);
}

// (el Launchpad: la celda que se tocó en la pista armada)
void SongView::recAt(int ch, int row) {
    const char *m;
    if (MidiCapture::RecState()) {
        m = MidiCapture::RecPress(viewData_);
    } else {
        CaptureBegin();   // lo grabado (y la celda nueva) se deshace de un jalón
        bool made;
        m = MidiCapture::RecStart(viewData_, ch, row, made);
    }
    takeSesSnap(sesNow_);   // (la celda nueva no va sola a la historia)
    sesNowValid_ = true;
    if (m) View::SetNotification(m);
    isDirty_ = true;
}

// trk2als: la perilla del controlador: pistas (← → como las flechas; desde la
// primera, a la columna de escenas) y escenas (↑ ↓, sin subir a la cabecera)
void SongView::MidiMove(int dx, int dy) {
    if (headerMode_) { headerMode_ = false; isDirty_ = true; }
    if (dy < 0 && viewData_->songY_ == 0 && viewData_->songOffset_ == 0) return;
    unsigned short m = dx > 0 ? EPBM_RIGHT : dx < 0 ? EPBM_LEFT : dy > 0 ? EPBM_DOWN : dy < 0 ? EPBM_UP : 0;
    if (!m) return;
    ProcessButtonMask(m, true);
    isDirty_ = true;
}

// trk2als: el botón de la perilla: como A en la Session (el clip entra en el
// siguiente compás; en una celda vacía, su stop; en la columna de escenas, la escena)
void SongView::MidiLaunch() {
    if (headerMode_) return;
    Player *player = Player::GetInstance();
    int row = viewData_->songY_ + viewData_->songOffset_;
    if (rowMode_) {
        viewData_->chainRow_ = 0;
        player->LaunchScene(row);
        sceneLaunched();
    } else {
        int ci = viewData_->songX_ + SONG_CHANNEL_COUNT * row;
        if (viewData_->song_->data_[ci] != 0xFF) player->LaunchClip(viewData_->songX_, row);
        else if (!viewData_->song_->noStop_[ci]) player->StopTrack(viewData_->songX_, row);
    }
    isDirty_ = true;
}

// trk2als: X + Y en un clip MIDI: sus notas se acercan a la rejilla, lo que
// diga el Proyecto (CUANTIZAR), como en el clip
void SongView::quantizeCell() {
    int ch = viewData_->songX_, row = viewData_->songY_ + viewData_->songOffset_;
    unsigned char d = viewData_->song_->data_[ch + SONG_CHANNEL_COUNT * row];
    isDirty_ = true;
    if (d == 0xFF || isAudioColumn(ch)) { View::SetNotification(d == 0xFF ? "aquí no hay clip" : "se cuantizan clips MIDI"); return; }
    Clip &c = viewData_->song_->clips_->Get(d);
    if (c.notes.empty()) { View::SetNotification("No hay notas"); return; }
    int amt = viewData_->project_->FindVariable(VAR_QUANTIZE)->GetInt();
    int t = c.Steps(), moved = 0, left = 0;
    Clip after = c;
    for (size_t k = 0; k < after.notes.size(); k++) {
        ClipNote &n = after.notes[k];
        if (!n.tick) continue;
        int pos = n.start * CLIP_TICKS + n.tick;
        int target = n.tick < CLIP_TICKS / 2 ? n.start * CLIP_TICKS : (n.start + 1) * CLIP_TICKS;
        int np = pos + ((target - pos) * amt + (target > pos ? 50 : -50)) / 100;
        if (np > (t - n.len) * CLIP_TICKS) np = (t - n.len) * CLIP_TICKS;   // no se sale del clip
        if (np < 0) np = 0;
        if (np != pos) moved++;
        n.start = np / CLIP_TICKS;
        n.tick = np % CLIP_TICKS;
        if (n.tick) left++;
    }
    if (!moved) { View::SetNotification(left ? "Cuantizar: ya no se acerca más" : "Ya está en la rejilla"); return; }
    // la misma (paso y altura) dos veces: queda una
    std::vector<ClipNote> uniq;
    for (size_t k = 0; k < after.notes.size(); k++) {
        bool dup = false;
        for (size_t j = 0; j < uniq.size(); j++)
            if (uniq[j].start == after.notes[k].start && uniq[j].pitch == after.notes[k].pitch) { uniq[j] = after.notes[k]; dup = true; }
        if (!dup) uniq.push_back(after.notes[k]);
    }
    for (size_t i = 1; i < uniq.size(); i++)   // en orden
        for (size_t j = i; j > 0 && uniq[j - 1].start > uniq[j].start; j--) std::swap(uniq[j - 1], uniq[j]);
    after.notes = uniq;
    CaptureBegin();
    MixerService::GetInstance()->Lock();
    c = after;
    MixerService::GetInstance()->Unlock();
    CaptureCommit();
    char m[40];
    if (left) snprintf(m, sizeof(m), "Cuantizado %d%%", amt);
    else snprintf(m, sizeof(m), "Cuantizado: en la rejilla");
    View::SetNotification(m);
}

/******************************************************
 processNormalButtonMask:
        process button mask in the case there is no
        selection active
 ******************************************************/

void SongView::processNormalButtonMask(unsigned int mask) {

    // trk2als: Y + Start: grabar en vivo en la celda (N compases; encima, si ya hay clip)
    if ((mask & EPBM_Y) && (mask & EPBM_START) && !headerMode_ && !rowMode_ &&
        !(mask & (EPBM_A | EPBM_B | EPBM_L | EPBM_R | EPBM_X))) {
        recToggle();
        return;
    }
    // trk2als: X + Y: cuantizar el clip (como en el clip)
    if ((mask & EPBM_Y) && (mask & EPBM_X) && !headerMode_ && !rowMode_ &&
        !(mask & (EPBM_START | EPBM_A | EPBM_B | EPBM_L | EPBM_R))) {
        quantizeCell();
        return;
    }
    // trk2als: Y + flechas sobre un clip: sus vueltas y su stop, para cuando lo
    // lanzas solo (lanzado con su escena, manda la escena)
    if ((mask & EPBM_Y) && !headerMode_ && !rowMode_ && !(mask & EPBM_X) &&
        !(mask & (EPBM_START | EPBM_A | EPBM_B | EPBM_L | EPBM_R))) {
        {
            Player *pl = Player::GetInstance();
            int col = viewData_->songX_;
            int row = viewData_->songY_ + viewData_->songOffset_;
            bool arrows = (mask & (EPBM_UP | EPBM_DOWN | EPBM_LEFT | EPBM_RIGHT)) != 0;
            if (viewData_->song_->data_[col + SONG_CHANNEL_COUNT * row] == 0xFF) {
                if (arrows) View::SetNotification("aquí no hay clip");
            } else {
                int f = pl->CellFollow(col, row);
                if (arrows && followEdit(f, mask)) pl->SetCellFollow(col, row, f);
                followNotice(f);   // Y sola: dice qué tiene este clip
            }
            isDirty_ = true;
        }
        return;
    }

    // B Modifier

    if (mask & EPBM_B) {

        if (mask & EPBM_DOWN)
            updateSongOffset(SongView::jumpLength_);
        if (mask & EPBM_UP)
            updateSongOffset(-SongView::jumpLength_);
        // trk2als: (B + ← → cambiaba entre song y live; ahora siempre es como Live)
        if ((mask & EPBM_A) && (!(mask & EPBM_R)))
            cutPosition();
        if ((mask & EPBM_X) && !(mask & (EPBM_A | EPBM_Y)))   // trk2als: B + X: el clip desactivado / activado
            toggleClipOff();
        if (mask & EPBM_L) {

            viewMode_ = VM_CLONE;
        };
        if ((mask & EPBM_R) && lsdjGesture(false)) {   // trk2als: solo B + Select (como LSDJ)
            toggleMute();
        };
        if (mask & EPBM_START) {
            startImmediate();
        }
    } else {

        // A modifier

        if (mask & EPBM_A) {

            if (mask & EPBM_DOWN)
                updateChain(-0x10);
            if (mask & EPBM_UP)
                updateChain(0x10);
            if (mask & EPBM_LEFT)
                updateChain(-0x01);
            if (mask & EPBM_RIGHT)
                updateChain(0x01);
            if (mask & EPBM_L && !canDeepClone_) {
                pasteClipboard();
            }
            if (mask == EPBM_A) {
                unsigned char *cell = viewData_->GetCurrentSongPointer();
                if (*cell != 0xFF) {
                    aOpenPending_ = true;      // trk2als: se lanza al soltar A
                } else {
                    // trk2als: como el botoncito de stop de Live en los slots vacíos;
                    // si se lo habías quitado (B + A), A se lo vuelve a poner
                    int ci = viewData_->songX_ + SONG_CHANNEL_COUNT * (viewData_->songY_ + viewData_->songOffset_);
                    if (viewData_->song_->noStop_[ci]) {
                        viewData_->song_->noStop_[ci] = 0;
                        View::SetNotification("botón de stop puesto");
                    } else {
                        Player::GetInstance()->StopTrack(viewData_->songX_, viewData_->songY_ + viewData_->songOffset_);
                    }
                    isDirty_ = true;
                }
            }
            if ((mask & EPBM_R) && lsdjGesture(true)) {   // trk2als: solo B + Start (como LSDJ)
                switchSoloMode();
            };
        } else {

            // R Modifier

            if (mask & EPBM_R) {

                // trk2als: (R + L quitaba los mutes como en LGPT; ahora es B, como LSDJ)

                if (mask & EPBM_RIGHT) {
                    unsigned char *data = viewData_->GetCurrentSongPointer();
                    if (*data != 0xFF && isAudioColumn(viewData_->songX_)) {
                        // trk2als: un loop se edita en su instrumento
                        ViewType vt = VT_INSTRUMENT;
                        ViewEvent ve(VET_SWITCH_VIEW, &vt);
                        viewData_->currentInstrument_ = *data;
                        viewData_->instrumentFromSong_ = true;
                        SetChanged();
                        NotifyObservers(&ve);
                    } else if (*data != 0xFF) {
                        ViewType vt = VT_CLIP;   // trk2als: ya no hay chains
                        ViewEvent ve(VET_SWITCH_VIEW, &vt);
                        viewData_->currentChain_ = *data;
                        viewData_->chainRow_ = 0;
                        SetChanged();
                        NotifyObservers(&ve);
                    } else if (!isAudioColumn(viewData_->songX_) && viewData_->project_->TrackExists(viewData_->songX_)) {
                        openVirtualClip();   // trk2als: celda vacía: un clip vacío para tocar y capturar
                    } else if (viewData_->project_->TrackExists(viewData_->songX_)) {
                        // trk2als: celda vacía de audio: escoger un loop
                        pickAudio(int(data - viewData_->song_->data_));
                    }
                }

                if (mask & EPBM_UP) {
                    ViewType vt = VT_PROJECT;
                    ViewEvent ve(VET_SWITCH_VIEW, &vt);
                    SetChanged();
                    NotifyObservers(&ve);
                }

                if (mask & EPBM_DOWN) {
                    ViewType vt = VT_MIXER;
                    ViewEvent ve(VET_SWITCH_VIEW, &vt);
                    SetChanged();
                    NotifyObservers(&ve);
                }

                if (mask & EPBM_START) {   // trk2als: Stop All Clips, como en Live
                    Player::GetInstance()->StopAllClips();
                }

            } else {

                // L Modifier

                if (mask & EPBM_L) {
                    if (mask & EPBM_DOWN)
                        jumpToNextSection(1);
                    if (mask & EPBM_UP)
                        jumpToNextSection(-1);
                    if (mask & EPBM_START)
                        startCurrentRow();
                    if (mask & EPBM_LEFT)
                        nudgeTempo(-1);
                    if (mask & EPBM_RIGHT)
                        nudgeTempo(1);
                } else {

                    // No modifier

                    if (mask & EPBM_DOWN)
                        updateCursor(0, 1);
                    if (mask & EPBM_UP) {
                        // trk2als: desde la fila 00, arriba es la cabecera
                        if (viewData_->songY_ == 0 && viewData_->songOffset_ == 0) {
                            headerMode_ = true;
                            isDirty_ = true;
                        } else {
                            updateCursor(0, -1);
                        }
                    }
                    if (mask & EPBM_LEFT) {
                        // trk2als: desde la primera pista, ← va a las escenas (como en LSDJ)
                        if (viewData_->songX_ == 0) rowMode_ = true;
                        else updateCursor(-1, 0);
                        isDirty_ = true;
                    }
                    if (mask & EPBM_RIGHT)
                        updateCursor(1, 0);

                    if (mask & EPBM_START) {
                        onStart();
                    }
                }
            }
        }
    }

    if ((!(mask & EPBM_A)) && updatingChain_) {
        unsigned char *c = viewData_->song_->data_ + updateX_ +
                           8 * (viewData_->songOffset_ + updateY_);
        updatingChain_ = false;
    }
};

/******************************************************
 trk2als: cabecera de las columnas = tipo de pista
   A abre la ventana para elegir el tipo, izq/der
   cambia de columna, abajo regresa a las celdas
 ******************************************************/

static void TrackPresetCallback(View &v, ModalView &dialog) {
    SongView &sv = (SongView &)v;
    sv.OnTrackBrowser(dialog.GetReturnCode(), ((PresetDialog &)dialog).GetSelected());
}

// trk2als: A en la cabecera de una pista MIDI: el navegador de sonidos (con
// "Kit vacío", "Importar .sf2" y "Sample vacío"); lo que se elija va a su instrumento
void SongView::openTrackBrowser(int ch, bool isNew) {
    presetCh_ = ch;
    newTrack_ = isNew;
    PresetDialog *d = new PresetDialog(*this);
    d->SetEmptyOptions(true);
    // trk2als: A lanza el sonido a la pista (entra en el 1)
    launcher_->Open(viewData_->project_->GetTrackInstrument(ch), this);
    d->SetLauncher(launcher_);
    DoModal(d, TrackPresetCallback);
}

void SongView::goToInstrument(int ch) {
    int owner = viewData_->project_->GetTrackInstrument(ch);
    if (owner < 0) return;
    viewData_->currentInstrument_ = owner;
    viewData_->instrumentFromSong_ = true;
    headerMode_ = false;   // al volver, el cursor ya está en los clips
    viewData_->songX_ = ch;
    ViewType vt = VT_INSTRUMENT;
    ViewEvent ve(VET_SWITCH_VIEW, &vt);
    SetChanged();
    NotifyObservers(&ve);
}

static void TrackSf2Callback(View &v, ModalView &dialog) {
    ((SongView &)v).OnSf2Done(dialog.GetReturnCode() == 1);
}

void SongView::OnSf2Done(bool ok) {
    Project *project = viewData_->project_;
    int ch = presetCh_;
    if (ok) {
        int owner = project->GetTrackInstrument(ch);
        if (owner >= 0) {
            SampleInstrument *si = (SampleInstrument *)project->GetInstrumentBank()->GetInstrument(owner);
            std::string n = si->ZoneSetName();
            if (n.empty()) n = "Multicapa";
            project->SetTrackName(ch, n.c_str());
            View::SetNotification((n + " cargado").c_str());
        }
        endSoundChange(ch);
    } else {
        Player::GetInstance()->HoldTrack(ch, false);
        if (!sesUndo_.empty()) sesUndo_.pop_back();   // no cambió nada
        if (newTrack_) {
            project->DeleteTrack(ch);
            for (int c = ch; c < SONG_CHANNEL_COUNT - 1; c++) soloed_[c] = soloed_[c + 1];   // la "S" va con su pista
            soloed_[SONG_CHANNEL_COUNT - 1] = false;   // la pista nueva se queda sin nada: fuera
            clampTrackCursor();
        }
    }
    newTrack_ = false;
    isDirty_ = true;
}

void SongView::OnTrackBrowser(int code, const std::string &name) {
    Project *project = viewData_->project_;
    int ch = presetCh_;
    if (code == PD_CLOSED) {   // trk2als: se cerró después de lanzar (o sin lanzar nada)
        if (newTrack_ && launcher_->Phase() && launcher_->PendingTrack() == ch)
            newTrack_ = false;  // ya va un sonido en camino: se queda
        if (newTrack_) {        // pista nueva y no se lanzó nada: fuera
            project->DeleteTrack(ch);
            for (int c = ch; c < SONG_CHANNEL_COUNT - 1; c++) soloed_[c] = soloed_[c + 1];   // la "S" va con su pista
            soloed_[SONG_CHANNEL_COUNT - 1] = false;
            newTrack_ = false;
            clampTrackCursor();
        } else if (project->TrackExists(ch)) {
            headerMode_ = false;   // de la cabecera a los clips de la pista
            viewData_->songX_ = ch;
            clampTrackCursor();
        }
        isDirty_ = true;
        return;
    }
    if (code == 1) {
        newTrack_ = false;
        LoadTrackPreset(name);
        return;
    }
    if (code == PD_EMPTY_KIT) {
        newTrack_ = false;
        ApplyTrackType(ch, TTD_NEWKIT, false);
        return;
    }
    if (code == PD_EMPTY_SAMPLE) {
        newTrack_ = false;
        int owner = project->GetTrackInstrument(ch);
        if (owner < 0) return;
        beginSoundChange(ch);
        project->GetInstrumentBank()->GetInstrument(owner)->Purge();
        project->SetTrackName(ch, "Sample");
        endSoundChange(ch);
        View::SetNotification("sample vacío: A en sample elige el archivo");
        goToInstrument(ch);
        return;
    }
    if (code == PD_EMPTY_SYNTH) {   // trk2als: un sinte desde cero: se llega a su motor
        newTrack_ = false;
        int owner = project->GetTrackInstrument(ch);
        if (owner < 0) return;
        beginSoundChange(ch);
        I_Instrument *in = project->GetInstrumentBank()->GetInstrument(owner);
        in->Purge();
        if (in->GetType() == IT_SAMPLE) {   // (primero lo de fábrica del Sampler: si no, después pisaba el modo)
            ((SampleInstrument *)in)->InitSimpler();
            in->FindVariable(SIP_S_MODE)->SetInt(SM_SYNTH);
            in->FindVariable(SIP_S_SHARM)->SetInt(0);   // analogo: sin desafinar
        }
        project->SetTrackName(ch, "Sinte");
        endSoundChange(ch);
        InstrumentView::freshSynth_ = true;
        View::SetNotification("sinte: L / R eligen el motor");
        goToInstrument(ch);
        return;
    }
    if (code == PD_IMPORT_SF2) {
        int owner = project->GetTrackInstrument(ch);
        if (owner < 0) return;
        viewData_->currentInstrument_ = owner;
        beginSoundChange(ch);
        PresetDialog *pd = new PresetDialog(*this);   // trk2als: el navegador nuevo, solo .sf2
        pd->SetPick(PresetDialog::PICK_SF2, owner);
        DoModal(pd, TrackSf2Callback);
        return;
    }
    // cancelar: si la pista era nueva, se quita
    if (newTrack_) {
        project->DeleteTrack(ch);
            for (int c = ch; c < SONG_CHANNEL_COUNT - 1; c++) soloed_[c] = soloed_[c + 1];   // la "S" va con su pista
            soloed_[SONG_CHANNEL_COUNT - 1] = false;
        newTrack_ = false;
        clampTrackCursor();
        isDirty_ = true;
    }
}

static void DeleteTrackCallback(View &v, ModalView &dialog) {
    SongView &sv = (SongView &)v;
    if (dialog.GetReturnCode() == MBL_YES && sv.pendingTypeCh_ >= 0)
        sv.ApplyTrackType(sv.pendingTypeCh_, TTD_DELETE, false);
    sv.pendingTypeCh_ = -1;
}

void SongView::askDeleteTrack(int ch) {
    Project *project = viewData_->project_;
    if (!project->TrackExists(ch)) return;
    pendingTypeCh_ = ch;
    char t[64];
    snprintf(t, sizeof(t), "¿Borrar la pista %d?\n%s", ch + 1, project->GetTrackName(ch));
    MessageBox *mb = new MessageBox(*this, "No se puede deshacer", MBBF_YES | MBBF_NO);
    mb->Title(t).Label(MBL_YES, "Ok").Label(MBL_NO, "Volver");
    DoModal(mb, DeleteTrackCallback);
}

// trk2als: el preset va al instrumento de la pista, y la pista toma su nombre
void SongView::LoadTrackPreset(const std::string &name) {
    Project *project = viewData_->project_;
    int ch = presetCh_;
    int owner = project->GetTrackInstrument(ch);
    if (name.empty() || owner < 0 || owner >= MAX_SAMPLEINSTRUMENT_COUNT) return;
    SampleInstrument *si =
        (SampleInstrument *)project->GetInstrumentBank()->GetInstrument(owner);
    // trk2als: primero sus samples, con la pista sonando (es lo lento); luego
    // la pista se calla solo lo que tarda en aplicarse
    bool cleaned = false;
    SamplePool *pool = SamplePool::GetInstance();
    unsigned long t0 = SDL_GetTicks();
    unsigned long m0 = MixerService::GetInstance()->BuffersMixed();
    unsigned w0, k0;
    MixerService::GetInstance()->TakeMax(w0, k0);
    AudioWatchReset();
    bool ready = InstrumentPresets::Prepare(name);
    if (!ready && pool->GetNameListSize() >= MAX_PIG_SAMPLES - 16) {
        // trk2als: el pool se llenó con los samples de los sonidos de antes:
        // se quitan los que ya nadie usa y se intenta otra vez. Sin callar
        // nada ni detener el audio: lo que se quita no está sonando. Lo que
        // se podía deshacer de sonidos se pierde (sus samples ya no están)
        project->PurgeInstruments(true);
        for (size_t i = 0; i < sesUndo_.size(); i++) sesUndo_[i].instrTrack = -1;
        for (size_t i = 0; i < sesRedo_.size(); i++) sesRedo_[i].instrTrack = -1;
        cleaned = true;
        ready = InstrumentPresets::Prepare(name);
    }
    unsigned long t1 = SDL_GetTicks();
    unsigned long m1 = MixerService::GetInstance()->BuffersMixed();
    unsigned w1, k1;
    MixerService::GetInstance()->TakeMax(w1, k1);
    unsigned gOut, gMix, gLock;
    AudioWatchTake(gOut, gMix, gLock);
    beginSoundChange(ch);   // ahora sí: la pista se calla lo que tarda en aplicarse
    bool ok = ready && InstrumentPresets::Load(si, name);
    endSoundChange(ch);
    extern int g_prepareHeld, g_prepareDepth;
    extern unsigned long g_prepareOwner, g_prepareSelf;
    Trace::Log("PRESET", "%s: samples %lu ms, pista callada %lu ms | durante la lectura: %lu bloques "
               "mezclados; huecos máx: salida %u ms, mezcla %u ms, candado %u ms | candado soltado %d "
               "(prof %d, dueño %s)",
               name.c_str(), t1 - t0, (unsigned long)SDL_GetTicks() - t1, m1 - m0, gOut, gMix, gLock,
               g_prepareHeld, g_prepareDepth,
               g_prepareOwner == 0 ? "nadie" : (g_prepareOwner == g_prepareSelf ? "la interfaz" : "otro hilo"));
    if (!ok) {
        View::SetNotification(pool->GetNameListSize() >= MAX_PIG_SAMPLES - 16
            ? "Ya no caben más samples en el proyecto"
            : "No se pudo cargar el preset");
        return;
    }
    std::string shortName = SoundLauncher::DisplayName(name);
    project->SetTrackName(ch, shortName.c_str());
    launcher_->SetPreset(owner, name);
    View::SetNotification((shortName + (cleaned ? " cargado\nse quitaron samples que nadie usaba" : " cargado")).c_str());
    headerMode_ = false;   // trk2als: de la cabecera al primer clip de la pista
    viewData_->songX_ = ch;
    clampTrackCursor();
    isDirty_ = true;
}

static void TrackTypeCallback(View &v, ModalView &dialog) {
    SongView &sv = (SongView &)v;
    int code = dialog.GetReturnCode();
    if (code >= 0 && sv.pendingTypeCh_ >= 0) {
        sv.ApplyTrackType(sv.pendingTypeCh_, code, false);
    }
    sv.pendingTypeCh_ = -1;
}

// trk2als: agregar (code = tipo) o borrar (TTD_DELETE) la pista
void SongView::ApplyTrackType(int channel, int code, bool) {
    Project *project = viewData_->project_;
    char msg[40];
    if (code == TTD_LOAD) {   // trk2als: el mismo navegador que la cabecera (lanza al 1)
        openTrackBrowser(channel, false);
        return;
    }
    if (code == TTD_EDIT || code == TTD_NEWKIT) {   // al instrumento de la pista; B regresa a la Song
        int owner = project->GetTrackInstrument(channel);
        if (owner < 0) return;
        if (code == TTD_NEWKIT) {   // trk2als: un kit vacío para armarlo pad por pad
            SampleInstrument *si =
                (SampleInstrument *)project->GetInstrumentBank()->GetInstrument(owner);
            if (si->GetType() != IT_SAMPLE) return;
            beginSoundChange(channel);
            si->MakeEmptyKit();
            project->SetTrackName(channel, "Kit");
            endSoundChange(channel);
            View::SetNotification("kit nuevo: A+flechas elige el pad");
        }
        viewData_->currentInstrument_ = owner;
        viewData_->instrumentFromSong_ = true;
        headerMode_ = false;   // al volver, el cursor ya está en los clips
        ViewType vt = VT_INSTRUMENT;
        ViewEvent ve(VET_SWITCH_VIEW, &vt);
        SetChanged();
        NotifyObservers(&ve);
        return;
    }
    if (code == TTD_DELETE) {
        // trk2als: también con la música andando (Player::RemoveTrack)
        std::string name = project->GetTrackName(channel);
        launcher_->TrackRemoved(channel);
        Player::GetInstance()->RemoveTrack(channel);
        snprintf(msg, sizeof(msg), "pista %s borrada", name.c_str());
        View::SetNotification(msg);
    } else {
        int ch = project->AddTrack(code == TT_AUDIO ? TT_AUDIO : TT_MIDI);
        if (ch < 0) return;
        viewData_->songX_ = ch;
        // trk2als: la MIDI va directo al navegador; la de audio, a elegir un loop
        if (code != TT_AUDIO) {
            openTrackBrowser(ch, true);
            return;
        }
        headerMode_ = false;
        clampTrackCursor();
        isDirty_ = true;
        pickAudio(-1);
        return;
    }
    headerMode_ = false;   // trk2als: de la cabecera a los clips (si quedan pistas)
    clampTrackCursor();
    isDirty_ = true;
}

// el cursor solo anda por pistas que existen; en la cabecera, también por el '+'
void SongView::clampTrackCursor() {
    int count = viewData_->project_->TrackCount();
    if (count == 0) headerMode_ = true;   // sin pistas solo queda el '+'
    int maxX = headerMode_ ? (count < Project::MaxTracks() ? count : count - 1) : count - 1;   // el '+' solo si cabe otra
    if (viewData_->songX_ > maxX) viewData_->songX_ = maxX;
    if (viewData_->songX_ < 0) viewData_->songX_ = 0;
}

// trk2als: la columna de escenas (a la izquierda, como en LSDJ): A lanza la
// escena, Y + ↑ ↓ sus repeticiones, Select + Start detiene los clips al compás;
// → vuelve a las pistas
void SongView::processRowButtonMask(unsigned int mask) {
    Player *player = Player::GetInstance();
    if ((mask & EPBM_R) && (mask & EPBM_START)) {   // Select + Start: Stop All Clips
        player->StopAllClips();
        isDirty_ = true;
        return;
    }
    if (mask & EPBM_R) {   // Select + ↑ ↓: Project / Mixer, como siempre (Select + ← → no hace nada aquí)
        if (mask & (EPBM_UP | EPBM_DOWN)) {
            rowMode_ = false;
            processNormalButtonMask(mask);
        }
        return;
    }
    if ((mask & EPBM_B) && (mask & EPBM_Y)) {   // B + Y: las repeticiones (xN) apagadas / prendidas
        Song *song = viewData_->song_;
        song->followOff_ = !song->followOff_;
        View::SetNotification(song->followOff_ ? "repeticiones apagadas" : "repeticiones prendidas");
        isDirty_ = true;
        return;
    }
    if (mask & EPBM_B) {
        if (mask & EPBM_DOWN) updateSongOffset(SongView::jumpLength_);
        if (mask & EPBM_UP) updateSongOffset(-SongView::jumpLength_);
        isDirty_ = true;
        return;
    }
    if (mask & EPBM_Y) {   // trk2als: Y + ↑ ↓: cuántas vueltas suena la escena (x1 … x16; nada = se queda); Y + ←: y se detiene; Y + →: sin stop
        int srow = viewData_->songY_ + viewData_->songOffset_;
        int f = viewData_->song_->sceneRep_[srow];   // (las vacías también: un silencio de un compás por vuelta)
        if ((mask & (EPBM_UP | EPBM_DOWN | EPBM_LEFT | EPBM_RIGHT)) && followEdit(f, mask))
            viewData_->song_->sceneRep_[srow] = (unsigned char)f;
        followNotice(f);   // Y sola: dice qué tiene esta escena
        isDirty_ = true;
        return;
    }
    if (mask == EPBM_A) {   // trk2als: A lanza la escena (la fila), como en Live
        viewData_->chainRow_ = 0;
        player->LaunchScene(viewData_->songY_ + viewData_->songOffset_);
        sceneLaunched();
    }
    if (mask & EPBM_START) player->Transport();
    if (mask & EPBM_RIGHT) {   // → vuelve a la primera pista
        rowMode_ = false;
        viewData_->songX_ = 0;
        clampTrackCursor();
    }
    if (mask & EPBM_DOWN) updateCursor(0, 1);
    if (mask & EPBM_UP) updateCursor(0, -1);
    isDirty_ = true;
}

static std::string midiSendText(int v) {
    if (v <= 0) return "<   no manda   >";
    char b[32];
    snprintf(b, sizeof(b), "<   canal %d   >", v);
    return b;
}

static void MidiSendCallback(View &v, ModalView &dialog) {
    ((SongView &)v).OnMidiSend(dialog.GetReturnCode() == MBL_YES, ((MessageBox &)dialog).PickedValue());
}

// trk2als: Select + A en la cabecera: enviar MIDI (pistas de instrumento). La
// ventanita como la de borrar la pista: ← → el canal (antes del 1, no
// manda), A ok, B volver
void SongView::openMidiPick() {
    int ch = viewData_->songX_;
    Project *project = viewData_->project_;
    if (!project->TrackExists(ch)) return;
    if (project->GetTrackInstrument(ch) < 0) {
        View::SetNotification("pista de audio: no manda MIDI");
        return;
    }
    midiPickCh_ = ch;
    int now = project->GetTrackMidiOut(ch);
    char t[64];
    snprintf(t, sizeof(t), "Enviar MIDI\n%s", project->GetTrackName(ch));
    MessageBox *mb = new MessageBox(*this, "", MBBF_YES | MBBF_NO);
    mb->Title(t).Label(MBL_YES, "Ok").Label(MBL_NO, "Volver");
    mb->Picker(now ? now : 1, 0, 16, midiSendText);
    DoModal(mb, MidiSendCallback);
}

void SongView::OnMidiSend(bool ok, int value) {
    Project *project = viewData_->project_;
    int ch = midiPickCh_;
    isDirty_ = true;
    if (!ok || !project->TrackExists(ch)) return;
    project->SetTrackMidiOut(ch, value);
    char m[64];
    if (value) snprintf(m, sizeof(m), "%s manda MIDI por el canal %d", project->GetTrackName(ch), value);
    else snprintf(m, sizeof(m), "%s ya no manda MIDI", project->GetTrackName(ch));
    View::SetNotification(m);
}

void SongView::processHeaderButtonMask(unsigned int mask) {
    // trk2als: B+A borra la pista (B solo espera a la A)
    if (mask == (EPBM_A | EPBM_B)) {
        askDeleteTrack(viewData_->songX_);
        return;
    }
    if (mask == EPBM_B) return;
    if (mask & (EPBM_R | EPBM_L | EPBM_B)) { // atajos de siempre: salir de la cabecera
        headerMode_ = false;
        isDirty_ = true;
        processNormalButtonMask(mask);
        return;
    }
    if (mask & EPBM_START) {
        onStart();
        return;
    }
    if (mask == EPBM_A) { // A: en el '+' agregar una pista; en una pista, su sonido
        int ch = viewData_->songX_;
        Project *project = viewData_->project_;
        bool adding = !project->TrackExists(ch);
        if (!adding) {
            if (project->GetTrackInstrument(ch) >= 0) openTrackBrowser(ch, false);
            else View::SetNotification("pista de audio: A en una celda carga un loop");
            return;
        }
        pendingTypeCh_ = ch;
        TrackTypeDialog *d = new TrackTypeDialog(*this, ch, adding, project->GetTrackName(ch),
                                                 project->GetTrackInstrument(ch) >= 0);
        DoModal(d, TrackTypeCallback);
        return;
    }
    if (mask & EPBM_A) return;
    if (mask & EPBM_LEFT) updateCursor(-1, 0);
    if (mask & EPBM_RIGHT) updateCursor(1, 0);
    if ((mask & EPBM_DOWN) && viewData_->project_->TrackCount() > 0) {
        headerMode_ = false;
        clampTrackCursor();
        isDirty_ = true;
    }
}

/******************************************************
 processSelectionButtonMask:
        process button mask in the case there is a
        selection active
 ******************************************************/

void SongView::processSelectionButtonMask(unsigned int mask) {

    // trk2als: como en Joy2Live: B + A corta lo marcado y A sola cancela la marca
    if (mask == (EPBM_A | EPBM_B)) {
        cutSelection();
        return;
    }
    if (mask == EPBM_A) {
        clipboard_.active_ = false;
        viewMode_ = VM_NORMAL;
        isDirty_ = true;
        return;
    }

    // B Modifier

    if (mask & EPBM_B) {
        if ((mask & EPBM_R) && lsdjGesture(false)) {   // trk2als: solo B + Select (como LSDJ)
            toggleMute();
        };
        if (mask & EPBM_L) {
            extendSelection();
        };
        if (mask == EPBM_B) {
            copySelection();
        }

    } else {

        // A modifier

        if (mask & EPBM_A) {
            if (mask & EPBM_L) {
                cutSelection();
            }
            if ((mask & EPBM_R) && lsdjGesture(true)) {   // trk2als: solo B + Start (como LSDJ)
                switchSoloMode();
            };
        } else {

            // R Modifier

            if (mask & EPBM_R) {

                // trk2als: (R + L quitaba los mutes como en LGPT; ahora es B, como LSDJ)

                if (mask & EPBM_RIGHT) {
                    unsigned char *data = viewData_->GetCurrentSongPointer();
                    if (*data != 0xFF && isAudioColumn(viewData_->songX_)) {
                        // trk2als: un loop se edita en su instrumento
                        ViewType vt = VT_INSTRUMENT;
                        ViewEvent ve(VET_SWITCH_VIEW, &vt);
                        viewData_->currentInstrument_ = *data;
                        viewData_->instrumentFromSong_ = true;
                        SetChanged();
                        NotifyObservers(&ve);
                    } else if (*data != 0xFF) {
                        ViewType vt = VT_CLIP;   // trk2als: ya no hay chains
                        ViewEvent ve(VET_SWITCH_VIEW, &vt);
                        viewData_->currentChain_ = *data;
                        viewData_->chainRow_ = 0;
                        SetChanged();
                        NotifyObservers(&ve);
                    } else if (!isAudioColumn(viewData_->songX_) && viewData_->project_->TrackExists(viewData_->songX_)) {
                        openVirtualClip();   // trk2als: celda vacía: un clip vacío para tocar y capturar
                    } else if (viewData_->project_->TrackExists(viewData_->songX_)) {
                        // trk2als: celda vacía de audio: escoger un loop
                        pickAudio(int(data - viewData_->song_->data_));
                    }
                }

                if (mask & EPBM_UP) {
                    ViewType vt = VT_PROJECT;
                    ViewEvent ve(VET_SWITCH_VIEW, &vt);
                    SetChanged();
                    NotifyObservers(&ve);
                }

                if (mask & EPBM_DOWN) {
                    ViewType vt = VT_MIXER;
                    ViewEvent ve(VET_SWITCH_VIEW, &vt);
                    SetChanged();
                    NotifyObservers(&ve);
                }

                if (mask & EPBM_START) {   // trk2als: Stop All Clips, como en Live
                    Player::GetInstance()->StopAllClips();
                }

            } else {

                // No modifier

                if (mask & EPBM_DOWN)
                    updateCursor(0, 1);
                if (mask & EPBM_UP)
                    updateCursor(0, -1);
                if (mask & EPBM_LEFT)
                    updateCursor(-1, 0);
                if (mask & EPBM_RIGHT)
                    updateCursor(1, 0);
                if (mask & EPBM_START) {
                    onStart();
                }
            }
        }
    }
}

/******************************************************
 DrawVuBars:
        Draw stereo L/R VU meters to the right of tracks
        Called from both AnimationUpdate and DrawView to ensure
        bars are always visible and never flicker
 ******************************************************/

void SongView::DrawVuBars() {
    Player *player = Player::GetInstance();

    GUIPoint anchor = GetAnchor();
    GUIPoint vuPos = anchor;
    vuPos._x += 25;
    vuPos._y += View::songRowCount_ - 1;
    
    GUITextProperties vuProps;
    vuProps.invert_ = true;

    float peakLevelsL[1];
    float peakLevelsR[1];

    // Read master peak level (post-volume) to match MixerView's Master meter
    if (!player->IsRunning()) {
        peakLevelsL[0] = peakLevelsR[0] = 0.0f;
    } else {
        MixerService *ms = MixerService::GetInstance();
        uint32_t masterLevel = ms->GetMasterPeakLevel();
        peakLevelsL[0] = (float)((masterLevel >> 16) & 0xFFFF) / 32767.0f;
        peakLevelsR[0] = (float)(masterLevel & 0xFFFF) / 32767.0f;
    }

    // Update bar height for master using utility
    int displayHeightsL[1];
    int displayHeightsR[1];
    UpdateVuBarHeights(vuBarHeightsL_, displayHeightsL, peakLevelsL, 1);
    UpdateVuBarHeights(vuBarHeightsR_, displayHeightsR, peakLevelsR, 1);

    // Draw vertical VU bars for L and R channels (two columns side by side)
    for (int row = 0; row < VU_METER_HEIGHT; row++) {
        SetColor(GetVuBarColor(row));

        // Draw left channel at x
        GUIPoint posL = vuPos;
        posL._y -= row;
        DrawVuBarRow(this, posL, row, displayHeightsL[0], vuProps,
                     GetVuBarColor(row));

        // Draw right channel at x+1 (one character to the right)
        GUIPoint posR = vuPos;
        posR._x += 1;
        posR._y -= row;
        DrawVuBarRow(this, posR, row, displayHeightsR[0], vuProps,
                     GetVuBarColor(row));
    }

    SetColor(CD_NORMAL);
}

/******************************************************
 AnimationUpdate:
        Update animation and draw VU meters
 ******************************************************/

// trk2als: con xN andando, la Session sigue a la escena: si la que viene
// queda fuera de la pantalla, baja la vista (la que suena arriba). Solo
// cuando cambia la que viene: si luego te mueves tú, no te jala de vuelta
bool SongView::followScroll() {
    int fn, fl;
    if (!Player::GetInstance()->SceneFollow(fn, fl)) { followSeen_ = -1; return false; }
    if (fn == followSeen_) return false;
    followSeen_ = fn;
    const int rows = View::songRowCount_;
    int off = viewData_->songOffset_;
    if (fn >= off && fn <= off + rows - 1 && fn - 1 >= off) return false;   // ya se ven las dos
    int abs = viewData_->songY_ + off;
    off = fn - 1;
    if (off > SONG_ROW_COUNT - rows) off = SONG_ROW_COUNT - rows;
    if (off < 0) off = 0;
    if (abs < off) abs = off;
    if (abs > off + rows - 1) abs = off + rows - 1;
    viewData_->songOffset_ = off;
    viewData_->songY_ = abs - off;
    clampRows();
    isDirty_ = true;
    return true;
}

void SongView::AnimationUpdate() {
    bool scrolled = followScroll();
    if (blockGrid()) {   // trk2als: los medidores por pista, ~12 veces por segundo
        if (scrolled) blockRedraw();
        unsigned long now = System::GetInstance()->GetClock();
        if (now - lastVuDraw_ < 80) return;
        lastVuDraw_ = now;
        float l[8], r[8];
        ReadMixBusPeakLevels(Player::GetInstance()->IsRunning(), l, r);
        bool changed = false;
        for (int i = 0; i < 8; i++) {
            float pk = l[i] > r[i] ? l[i] : r[i];
            int h = int(pk * 10 + 0.5f);
            if (h > 10) h = 10;
            int v = h >= blockVu_[i] ? h : blockVu_[i] - 1;   // cae despacio
            if (v != blockVu_[i]) { blockVu_[i] = v; changed = true; }
        }
        if (!changed && blockState() != lastBlockState_) changed = true;   // p.ej. venció el aviso
        if (changed) blockRedraw();
        return;
    }
    DrawVuBars();
}

/******************************************************
 Redraw:
        redraw completely the song view
 ******************************************************/

void SongView::DrawView() {

    Clear();
    if (!blockGrid()) View::EnableNotification();   // trk2als: con bloques va abajo

    GUITextProperties props;
    GUIPoint pos = GetTitlePosition();

    // Prepare selection related information

    GUIRect selRect;
    if (clipboard_.active_) {
        selRect = GUIRect(clipboard_.x_, clipboard_.y_ + clipboard_.offset_,
                          viewData_->songX_,
                          viewData_->songY_ + viewData_->songOffset_);

        selRect.Normalize();
    }

    // Draw title

    SetColor(CD_NORMAL);

    Player *player = Player::GetInstance();

    std::ostringstream os;

    os << "Session";
    os << ": ";

    if (IsProjectFolder(songname_)) {
        os << ProjectNiceName(songname_);
    }

    std::string buffer(os.str());

    // trk2als: el nombre de la pista donde está el cursor
    clampTrackCursor();
    {
        Project *project = viewData_->project_;
        std::string tname = project->TrackExists(viewData_->songX_)
                                ? cellName() : std::string("agregar pista");
        if (rowMode_) {   // trk2als: en la columna de filas
            char fb[16];
            snprintf(fb, sizeof(fb), "FILA %02X", viewData_->songY_ + viewData_->songOffset_);
            tname = fb;
        }
        std::string ctx = tname;   // trk2als: siempre como la Session de Live
        if (!rowMode_ && !headerMode_ && project->TrackExists(viewData_->songX_)) {
            // trk2als: las vueltas del clip donde estás, con número (en la celda solo va la marca)
            int fol = player->CellFollow(viewData_->songX_, viewData_->songY_ + viewData_->songOffset_);
            if (fol & Song::FOLLOW_COUNT) {
                char fb[24];
                snprintf(fb, sizeof(fb), (fol & Song::FOLLOW_STOP) ? "x%d stop " : "x%d ", fol & Song::FOLLOW_COUNT);
                ctx = std::string(fb) + ctx;
            }
        }
        if (!drawTopBar(TAB_SES, ctx.c_str())) {
            DrawString(pos._x, pos._y, buffer.c_str(), props);
            if (tname.size() > 17) tname = tname.substr(0, 17);
            SetColor(CD_HILITE2);
            DrawString(pos._x + 23, pos._y, tname.c_str(), props);
            SetColor(CD_NORMAL);
        }
    }

    // trk2als: rejilla de bloques grandes
    if (blockGrid()) {
        drawBlockGrid();
        if (rowMode_)
            drawHelpBar("A:lanzar la escena;Y+^v:vueltas;Y+<:y se detiene;Y+>:sin stop;SEL+START:detener todo;B+Y:vueltas sí / no;>:a las pistas");
        else if (sesMarking_)
            drawHelpBar("flechas:marcar;B:copiar;B+A:cortar;A+flechas:mover;SEL+A:duplicar;SEL,B:escenas;A:salir");
        else if (sesPasting_)
            drawHelpBar("suelta A:pegar;flechas:acomodar;B:cancelar");
        else
            drawHelpBar(headerMode_ ? "A:sonido / agregar;SEL+A:enviar MIDI;B+A:borrar pista;<>:pista;v:a los clips"
                                    : "A:poner/abrir;A+<>:elegir;L+START:lanzar la escena;Y+START:grabar;X+Y:cuantizar;Y+^v:vueltas del clip;Y+<:y se detiene;Y+>:sin stop;B+X:desactivar el clip;B+A:borrar (vacío: quita su stop);SEL,B:marcar;SEL+A:pegar;SEL+<>:pantalla;SEL+L:deshacer;SEL+R:rehacer");
        return;
    }

    // Compute song grid location

    GUIPoint anchor = gridAnchor();   // trk2als: más a la izquierda, celdas de 4

    // Display row numbers

    char row[3];
    pos = anchor;
    pos._x -= 3;
    for (int j = 0; j < View::songRowCount_; j++) {
        char p = j + viewData_->songOffset_;
        ((p / altRowNumber_) % 2) ? SetColor(CD_ROW) : SetColor(CD_ROW2);
        hex2char(p, row);
        bool here = rowMode_ && j == viewData_->songY_;   // trk2als: cursor en la fila
        if (here) SetColor(CD_CURSOR);
        props.invert_ = here;
        DrawString(pos._x, pos._y, row, props);
        props.invert_ = false;
        pos._y += 1;
    }

    // Draw column titles
    pos = anchor;
    pos._y -= 1;
    SetColor(CD_COL_TITLE);
    char chbuf[4];
    short dx = SONG_COL_W;
    int trackCount = viewData_->project_->TrackCount();
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
        // trk2als: tipo de pista + número: M2 midi, A6 audio; después de la
        // última, '+' para agregar una
        if (i > trackCount) break;
        TrackType type = viewData_->project_->GetTrackType(i);
        if (i == trackCount) {
            snprintf(chbuf, sizeof(chbuf), "+ ");
        } else {
            snprintf(chbuf, sizeof(chbuf), "%c%d", type == TT_AUDIO ? 'A' : 'M', i + 1);
        }
        SetColor(type == TT_AUDIO ? CD_HILITE1 : CD_COL_TITLE);
        bool here = headerMode_ && i == viewData_->songX_;
        if (here) SetColor(CD_CURSOR);
        props.invert_ = here;
        DrawString(pos._x + i * dx, pos._y, chbuf, props);
        props.invert_ = false;
    }

    SetColor(CD_NORMAL);

    pos = anchor;
    unsigned char *data =
        viewData_->song_->data_ + (SONG_CHANNEL_COUNT * viewData_->songOffset_);
    dx = SONG_COL_W;
    short dy = 1;
    for (int j = 0; j < View::songRowCount_; j++) {

        pos._x = anchor._x;

        for (int i = 0; i < 8; i++) {

            bool invert = false;

            // see if we need to invert current step
            // if there's a selection or we are at cursor position

            if (clipboard_.active_) {
                if ((i >= selRect.Left()) && (i <= selRect.Right()) &&
                    (j + viewData_->songOffset_ >= selRect.Top()) &&
                    (j + viewData_->songOffset_ <= selRect.Bottom())) {
                    invert = true;
                }
            } else {
                if (!rowMode_ && i == viewData_->songX_ && j == viewData_->songY_) {
                    invert = true;
                }
            }

            // draw current step

            unsigned char d = *data++;

            if (!viewData_->project_->TrackExists(i)) { // trk2als: pista que no existe
                pos._x += dx;
                continue;
            }

            if (d != 0xFF && isAudioColumn(i)) {
                SetColor(CD_HILITE1); // trk2als: loop de audio
            } else if (d == 0xFE) {
                SetColor(CD_SONGVIEWFE);
            } else if (d == 0x00) {
                SetColor(CD_SONGVIEW00);
            } else {
                SetColor(CD_NORMAL);
            }

            if (invert) {
                SetColor(CD_HILITE2);
                props.invert_ = true;
            }

            if (isAudioColumn(i)) {   // trk2als: los clips de audio son A00, A01...
                char clip[4];
                int cellIdx = int(data - 1 - viewData_->song_->data_);
                if (cellIdx == newSlotCell_) strcpy(clip, "A+ ");   // loop nuevo, al soltar A
                else if (d == 0xFF) strcpy(clip, "---");
                else snprintf(clip, sizeof(clip), "%s", clipLabel(d).c_str());
                DrawString(pos._x, pos._y, clip, props);
            } else if (d == 0xFF) {
                DrawString(pos._x, pos._y, "--", props);
            } else {
                hex2char(d, row);
                DrawString(pos._x, pos._y, row, props);
            }

            // Put back drawing state

            if (invert) {
                SetColor(CD_NORMAL);
                props.invert_ = false;
            }

            // Next step

            pos._x += dx;
        }
        pos._y += dy;
    }
    SetColor(CD_NORMAL);

    drawMap();
    drawNotes(gridAnchor()._x, SONG_COL_W);

    if (player->IsRunning()) {
        OnPlayerUpdate(PET_UPDATE);
    };

    // Draw VU bars at the end so they appear on top of everything
    // They will always show the empty dashes and smoothly decay when paused
    DrawVuBars();
    if (rowMode_)
        drawHelpBar("A:lanzar la escena;Y+^v:vueltas;Y+<:y se detiene;Y+>:sin stop;SEL+START:detener todo;B+Y:vueltas sí / no;>:a las pistas");
    else
    drawHelpBar(headerMode_ ? "A:sonido / agregar;SEL+A:enviar MIDI;B+A:borrar pista;<>:pista;v:a los clips"
                            : "A:poner/abrir;A+<>:elegir;L+START:lanzar la escena;Y+START:grabar;X+Y:cuantizar;Y+^v:vueltas del clip;Y+<:y se detiene;Y+>:sin stop;B+X:desactivar el clip;B+A:borrar (vacío: quita su stop);SEL+<>:pantalla;SEL+L:deshacer;SEL+R:rehacer");
};

/******************************************************
 OnPlayerUpdate:
        Called when positions in player change. Should
        provide visual feedback of currently played
        position
 ******************************************************/

void SongView::OnPlayerUpdate(PlayerEventType eventType, unsigned int tick) {

    Player *player = Player::GetInstance();

    // trk2als: con la rejilla de bloques se redibuja todo solo si algo cambió
    if (blockGrid()) {
        if (blockState() != lastBlockState_ || eventType == PET_STOP) blockRedraw();
        return;
    }

    GUIPoint anchor = gridAnchor();   // trk2als
    GUIPoint pos = anchor;
    pos._x -= 1;

    GUITextProperties props;
    SetColor(CD_CURSOR);

    // Loop on all channels

    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {

        // Clear all current positions

        int y = lastPlayedPosition_[i] - viewData_->songOffset_;
        if (y >= 0 && y < View::songRowCount_ &&
            viewData_->playMode_ != PM_AUDITION) {
            pos._y = anchor._y + y;
            DrawString(pos._x, pos._y, " ", props);
        }

        // Clear all last queued positions

        y = lastQueuedPosition_[i] - viewData_->songOffset_;
        if (y >= 0 && y < View::songRowCount_) {
            pos._y = anchor._y + y;
            DrawString(pos._x, pos._y, " ", props);
        }

        // For each playing position, draw current location

        if (player->IsChannelPlaying(i)) {
            if (eventType != PET_STOP) {
                if (viewData_->currentPlayChain_[i] != 0xFF) {
                    int y = viewData_->songPlayPos_[i] - viewData_->songOffset_;
                    if (y >= 0 && y < View::songRowCount_) {
                        pos._y = anchor._y + y;
                        if (!player->IsChannelMuted(i)) {
                            SetColor(CD_PLAY);
                            DrawString(pos._x, pos._y, ">", props);
                        } else {
                            SetColor(CD_MUTE);
                            DrawString(pos._x, pos._y, "-", props);
                        }
                        SetColor(CD_CURSOR);
                        lastPlayedPosition_[i] = viewData_->songPlayPos_[i];
                    }
                }
            }
        }

        // If in live mode, update queued position

        if (player->GetSequencerMode() == SM_LIVE) {
            if (player->GetQueueingMode(i) != QM_NONE) {

                if (eventType != PET_STOP) {
                    int y =
                        player->GetQueuePosition(i) - viewData_->songOffset_;
                    if (y >= 0 && y < View::songRowCount_) {
                        pos._y = anchor._y + y;
                        char *indicator = player->GetLiveIndicator(i);
                        DrawString(pos._x, pos._y, indicator, props);
                        lastQueuedPosition_[i] = player->GetQueuePosition(i);
                    }
                }
            };
        }
        pos._x += SONG_COL_W;
    }

    SetColor(CD_NORMAL);

    // Draw clipping indicator & CPU usage

    if (View::miniLayout_) {
        pos._y = 0;
        pos._x = 25;
    } else {
        pos = GetAnchor();   // el panel de la derecha no se mueve
        pos._x += 25;
    }

    if (player->Clipped()) {
        DrawString(pos._x, pos._y, "clip", props);
    } else {
        DrawString(pos._x, pos._y, "----", props);
    }

    char strbuffer[24];
    pos._y += 1;
    loadText(strbuffer);   // trk2als: carga en la Mac y estimado en la consola
    DrawString(pos._x, pos._y, strbuffer, props);

    System *sys = System::GetInstance();
    int batt = sys->GetBatteryLevel();
    if (batt >= 0) {
        if (batt < 90) {
            SetColor(CD_HILITE2);
            invertBatt_ = !invertBatt_;
        } else {
            invertBatt_ = false;
        };
        props.invert_ = invertBatt_;

        pos._y += 1;
        sprintf(strbuffer, "%3.3d", batt);
        DrawString(pos._x, pos._y, strbuffer, props);
    }

    if (eventType != PET_STOP) {
        SetColor(CD_NORMAL);
        props.invert_ = false;
        int time = int(player->GetPlayTime());
        int mi = time / 60;
        int se = time - mi * 60;
        sprintf(strbuffer, "%2.2d:%2.2d", mi, se);
        pos._y += 1;
        DrawString(pos._x, pos._y, strbuffer, props);
    }
    drawNotes(gridAnchor()._x, SONG_COL_W);
};

void SongView::nudgeTempo(int direction) {
    ApplicationCommandDispatcher *dispatcher =
        ApplicationCommandDispatcher::GetInstance();
    switch (direction) {
    case -1:
        dispatcher->OnNudgeDown();
        break;
    case 1:
        dispatcher->OnNudgeUp();
        break;
    }
}

/******************************************************
 trk2als: la Session como rejilla de bloques grandes (8 pistas x 8 escenas,
 o 12 con SESSIONROWS). Todo va con figuras: celdas de color por pista con
 el número del clip y su nombre, lo que suena con marco claro, lo que está
 en cola con marco que parpadea, las pistas en mute apagadas, y abajo un
 medidor por pista. La navegación y la edición no cambian.
 ******************************************************/

// trk2als: el parpadeo de lo que espera el 1: encendido / apagado parejo, 250 ms cada uno
bool SongView::queueBlink() {
    return (System::GetInstance()->GetClock() / 250) % 2 == 0;
}

// trk2als: la escena que sigue sola (xN) parpadea mientras espera; en su
// último compás, más rápido (para marcar que ya viene)
static bool followBlink(int barsLeft) {
    unsigned long t = System::GetInstance()->GetClock();
    return barsLeft <= 1 ? (t / 110) % 2 == 0 : (t / 250) % 2 == 0;
}

bool SongView::blockGrid() {
    return !View::miniLayout_ && SupportsShapes();
}

// el aviso de lo que acaba de pasar (dura NOTIFICATION_TIMEOUT)
bool SongView::noticeOn() {
    return !displayNotification_.empty() &&
           (SDL_GetTicks() - notificationTime_) <= NOTIFICATION_TIMEOUT;
}

// la etiqueta de la pista: KIT, SMP (sampler), SIN (sinte), INS (multicapa), AUD (audio)
static const char *trackKind(Project *project, int i) {
    if (project->GetTrackType(i) == TT_AUDIO) return "AUD";
    int owner = project->GetTrackInstrument(i);
    I_Instrument *in = owner >= 0 ? project->GetInstrumentBank()->GetInstrument(owner) : 0;
    if (!in) return "MID";
    if (in->GetType() != IT_SAMPLE) return "MID";
    SampleInstrument *si = (SampleInstrument *)in;
    if (si->IsKit()) return "KIT";
    if (si->IsZoned() && si->ZoneCount() > 1) return "INS";
    if (si->FindVariable(SIP_S_MODE) && si->FindVariable(SIP_S_MODE)->GetInt() == SM_SYNTH) return "SIN";   // el sinte
    return "SMP";
}

void SongView::blockRedraw() {
    if (inBlockRedraw_ || HasModal()) return;
    inBlockRedraw_ = true;
    ClearShapes();
    DrawView();
    inBlockRedraw_ = false;
}

// lo que se ve y cambia al sonar: si es igual, no hace falta redibujar
std::string SongView::blockState() {
    Player *player = Player::GetInstance();
    std::string st;
    char b[48];
    bool live = player->GetSequencerMode() == SM_LIVE;
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
        int pos = (player->IsRunning() && player->IsChannelPlaying(i) &&
                   viewData_->currentPlayChain_[i] != 0xFF) ? viewData_->songPlayPos_[i] : -1;
        int q = -1, blink = 0;
        if (live && player->IsRunning() && player->GetQueueingMode(i) != QM_NONE) {
            q = player->GetQueuePosition(i);
            blink = queueBlink();   // trk2als: lo que espera el 1 parpadea parejo (4 veces por segundo)
        }
        int tot;
        int fr = pos >= 0 ? playFraction(i, tot) : -1;
        snprintf(b, sizeof(b), "%d,%d,%d,%d,%d,%d,%d;", pos, q, blink, player->IsChannelMuted(i) ? 1 : 0, fr,
                 int(player->GetQueueingMode(i)), player->StopCell(i));
        st += b;
    }
    char lt[24];
    loadText(lt);
    int t = player->IsRunning() ? int(player->GetPlayTime()) : -1;
    snprintf(b, sizeof(b), "%s|%d|%d|%d", lt, t, player->Clipped() ? 1 : 0, noticeOn() ? 1 : 0);
    st += b;
    int fn, fl;   // la escena que sigue sola: su parpadeo
    if (player->SceneFollow(fn, fl)) {
        snprintf(b, sizeof(b), "|f%d,%d,%d", fn, fl, followBlink(fl) ? 1 : 0);
        st += b;
    }
    return st;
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
static bool lpArm_ = false;   // rec arm: la pista del cursor graba en las celdas vacías
// "toque de primera" (como el Push): un botón de modo que se mantiene y se usa
// regresa al soltarlo a donde estaba; tocado y soltado, se queda
struct LpHold { int btn, prev; unsigned long t; bool used; };
static LpHold lpHoldMode_ = {-1, 0, 0, false}, lpHoldSub_ = {-1, 0, 0, false};

static unsigned char trackColors[8][3] = {   // tema Lavanda
    {0xE6, 0xC0, 0x7A}, {0xE8, 0xA0, 0x7E}, {0x8F, 0xA0, 0xF0}, {0xB7, 0xA4, 0xF0}, {0xE2, 0x8D, 0xB8}, {0x7F, 0xC9, 0x8E}, {0x74, 0xC2, 0xC8}, {0xB2, 0xD5, 0x8A}};

// trk2als: los colores de las pistas se pueden cambiar en config.xml:
// <TRACKCOLORS value="E0B24A,E8955A,..."/> (hasta 8, en hex)
static void loadTrackColors() {
    static int gen = -1;   // se vuelven a leer si cambia el tema
    static unsigned char def[8][3];
    if (gen == Config::Generation()) return;
    if (gen < 0) memcpy(def, trackColors, sizeof(def));
    gen = Config::Generation();
    memcpy(trackColors, def, sizeof(def));
    const char *v = Config::GetInstance()->GetValue("TRACKCOLORS");
    if (!v) return;
    for (int i = 0; i < 8 && *v; i++) {
        unsigned int c;
        if (sscanf(v, "%6x", &c) != 1) break;
        trackColors[i][0] = (c >> 16) & 0xFF;
        trackColors[i][1] = (c >> 8) & 0xFF;
        trackColors[i][2] = c & 0xFF;
        const char *comma = strchr(v, ',');
        if (!comma) break;
        v = comma + 1;
    }
}

// trk2als: en fondos claros los grises suaves de la rejilla se pierden: se marcan más
static int gridPct(bool light, int p) { return light ? (p * 2 < p + 14 ? p * 2 : p + 14) : p; }

void SongView::drawBlockGrid() {
    loadTrackColors();
    Player *player = Player::GetInstance();
    Project *project = viewData_->project_;
    lastBlockState_ = blockState();
    // trk2als: (las escenas vacías ya conservan sus vueltas: son silencios que cuentan)

    GUIColor bg = ColorOf(CD_BACKGROUND);
    GUIColor fg = ColorOf(CD_NORMAL);
    GUIColor hi1 = ColorOf(CD_HILITE1);
    GUIColor hi2 = ColorOf(CD_HILITE2);
    GUIColor cur = ColorOf(CD_CURSOR);
    GUIColor play = ColorOf(CD_PLAY);
    GUIColor dim = Mix(bg, fg, 50);
    // en fondos claros los grises suaves se pierden: la rejilla se marca más
    bool lightBg = bg._r * 77 + bg._g * 151 + bg._b * 28 > 150 * 256;
    int recCh = -1, recRow = -1, recFrac = 0;
    int recState = MidiCapture::RecState(&recCh, &recRow, &recFrac);   // trk2als: grabando en vivo
    GUIColor cellBg = Mix(bg, fg, gridPct(lightBg, 6));
    GUIColor panel = Mix(bg, fg, gridPct(lightBg, 10));

    const int rows = View::songRowCount_;
    // trk2als: las escenas a la izquierda (como en LSDJ), en una columna ancha
    // para sus repeticiones; las pistas a la derecha
    const int SX = 6, GAP = 4, SW = 60;             // la columna de escenas
    const int X0 = SX + SW + GAP + 2;               // la primera pista
    int trackCount = project->TrackCount();
    const int NCOL = trackCount > Project::MaxTracks() ? trackCount : Project::MaxTracks();
    const int COLW = (640 - 6 - X0 + GAP) / NCOL;
    const int XEND = X0 + NCOL * COLW - GAP;        // donde acaban las pistas
    const int HY = 36, HH = 24;                     // cabeceras
    const int GY = 64, GBOT = 436;                  // rejilla
    const int ROWH = (GBOT - GY) / rows;
    const int VY = 442, VH = 32;                    // medidores
    int offset = viewData_->songOffset_;

    // filas que suenan (para la columna de escenas)
    bool rowPlaying[16] = {false};
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
        if (player->IsRunning() && player->IsChannelPlaying(i) &&
            viewData_->currentPlayChain_[i] != 0xFF) {
            int y = viewData_->songPlayPos_[i] - offset;
            if (y >= 0 && y < rows) rowPlaying[y] = true;
        }
    }

    GUIRect selRect;
    if (clipboard_.active_) {
        selRect = GUIRect(clipboard_.x_, clipboard_.y_ + clipboard_.offset_,
                          viewData_->songX_, viewData_->songY_ + offset);
        selRect.Normalize();
    }

    // la pista donde está el cursor, un pelo más clara (de arriba a abajo):
    // para saber siempre dónde estás
    int curCol = rowMode_ ? -1 : viewData_->songX_;
    if (curCol >= 0 && curCol < trackCount)
        FillRect(X0 + curCol * COLW - 2, HY - 2, COLW - GAP + 4, GBOT - HY + 2, Mix(bg, fg, gridPct(lightBg, 5)), 4);

    // cabeceras
    for (int i = 0; i < SONG_CHANNEL_COUNT && i <= trackCount && (i < trackCount || i < Project::MaxTracks()); i++) {
        int x = X0 + i * COLW;
        bool here = headerMode_ && i == viewData_->songX_;
        if (i == trackCount) {   // agregar pista
            FillRect(x, HY, COLW - GAP, HH, here ? cur : panel, 3);
            DrawText(x + (COLW - GAP) / 2 - 8, HY + 4, "+", here ? bg : dim, 1);
            break;
        }
        int tci = project->GetTrackColor(i);
        GUIColor tc(trackColors[tci][0], trackColors[tci][1], trackColors[tci][2]);
        FillRect(x, HY, COLW - GAP, HH, here ? cur : (i == curCol ? Mix(bg, fg, gridPct(lightBg, 16)) : panel), 3);
        FillRect(x, HY, COLW - GAP, 3, tc);
        GUIColor ncol = here ? bg : (player->IsChannelMuted(i) ? dim : fg);
        DrawText(x + 5, HY + 5, trackKind(project, i), ncol, 1);
        if (player->IsChannelMuted(i)) DrawText(x + COLW - GAP - 12, HY + 7, "M", ColorOf(CD_MUTE), 0);
        else if (soloed_[i]) DrawText(x + COLW - GAP - 12, HY + 7, "S", hi2, 0);   // trk2als: en solo
        if (lpSurf_ > 0 && lpArm_ && i == viewData_->songX_) {   // armada en el Launchpad: el punto de grabar (como el Push)
            GUIColor rc(0xD0, 0x30, 0x30);
            FillRect(x + COLW - GAP - 26, HY + 8, 9, 9, rc, 4);
        }
        if (launcher_->Phase() && i == launcher_->PendingTrack()) {   // trk2als: un sonido lanzado: cargando / esperando el 1
            int pm = launcher_->Permille();
            int bw = COLW - GAP - 8;
            FillRect(x + 4, HY + HH - 2, bw, 2, Mix(bg, fg, gridPct(lightBg, 25)));
            if (bw * pm / 1000 > 0) FillRect(x + 4, HY + HH - 2, bw * pm / 1000, 2, hi2);
        }
    }

    // (las escenas no llevan cabecera: se entiende solo)

    // escenas y celdas
    for (int j = 0; j < rows; j++) {
        int y = GY + j * ROWH;
        int h = ROWH - GAP;
        int row = j + offset;
        bool hereRow = rowMode_ && j == viewData_->songY_;
        // en la columna de escenas: la fila que se va a lanzar, un pelo más
        // clara de lado a lado (como la pista en vertical)
        if (hereRow && trackCount > 0)
            FillRect(SX - 4, y - 2, XEND + 4 - (SX - 4), h + 4, Mix(bg, fg, gridPct(lightBg, 5)), 4);
        {   // la escena: ▶ número y sus repeticiones (x2…; ∞ = se queda ahí)
            bool has = false, queued = false, stopAll = rowPlaying[j];
            int fNext = -1, fLeft = 0;
            bool following = player->SceneFollow(fNext, fLeft) && fNext == row;
            if (following) queued = true;   // la que sigue (xN) también espera
            for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
                if (!project->TrackExists(i)) continue;
                if (viewData_->song_->data_[i + SONG_CHANNEL_COUNT * row] != 0xFF) has = true;
                QueueingMode q = player->GetQueueingMode(i);
                if (player->IsRunning() && player->GetQueuePosition(i) == row &&
                    (q == QM_PHRASESTART || q == QM_TICKSTART || q == QM_CHAINSTART)) queued = true;
                // la escena lanzada que detiene pistas (también la vacía): espera el 1
                if (player->IsRunning() && (q == QM_PHRASESTOP || q == QM_CHAINSTOP) && player->StopCell(i) == row)
                    queued = true;
                if (player->IsRunning() && player->IsChannelPlaying(i) && viewData_->currentPlayChain_[i] != 0xFF &&
                    viewData_->songPlayPos_[i] == row &&
                    ((q != QM_PHRASESTOP && q != QM_CHAINSTOP) || player->StopCell(i) >= 0))
                    stopAll = false;   // solo con Select + Start (sin celda que lo detenga) parpadea la fila que suena
            }
            FillRect(SX, y, SW, h, has ? Mix(bg, fg, gridPct(lightBg, 9)) : cellBg, 3);
            if (scnMarking_ && rowMode_) {   // escenas marcadas: toda la fila
                int top, bot;
                scnRange(top, bot);
                if (row >= top && row <= bot) FrameRect(SX - 3, y - 3, XEND + 3 - (SX - 3), h + 6, hi2, 4, 3);
            }
            if (hereRow) FrameRect(SX - 3, y - 3, SW + 6, h + 6, cur, 5, 3);   // el cursor por fuera, como en los clips
            GUIColor green = LinkGreen();
            // compacta, como un clip: el número arriba a la izquierda (a la
            // altura del de los clips), el ▶ en la esquina y las repeticiones abajo
            bool qb = following ? followBlink(fLeft) : queueBlink();
            if (queued && qb) FrameRect(SX, y, SW, h, hi1, 3, 3);   // el marco, como el de los clips
            if (stopAll && !queued && qb) FrameRect(SX, y, SW, h, fg, 3, 3);   // toda la fila se detiene
            int ts = 10, tx = SX + SW - 14, ty = y + 6;
            if (queued && !qb) {   // en espera del 1: parpadea entre lleno y hueco
                for (int k = 0; k < ts; k++) {
                    int hh = ts - (k / 2) * 2;
                    if (k < 2 || k >= ts - 2) FillRect(tx + k, ty + k / 2, 1, hh, green);
                    else { FillRect(tx + k, ty + k / 2, 1, 2, green); FillRect(tx + k, ty + k / 2 + hh - 2, 1, 2, green); }
                }
            } else {
                GUIColor tcol = (rowPlaying[j] || queued) ? green : (has ? fg : Mix(bg, fg, gridPct(lightBg, 25)));
                if (stopAll && !queued) FillRect(tx, ty, ts, ts, qb ? fg : Mix(bg, fg, 30), 1);   // ■ parpadeando
                else for (int k = 0; k < ts; k++) FillRect(tx + k, ty + k / 2, 1, ts - (k / 2) * 2, tcol);
            }
            char rl[4];
            snprintf(rl, sizeof(rl), "%02X", row);
            DrawText(SX + 5, y + 4, rl, has ? fg : dim, 1);
            // trk2als: "x4" y, con stop, un cuadrito; sin vueltas no se dibuja nada
            // (antes un ∞): no hay nada que pase después. Siempre en gris: no
            // se confunde con el número de la escena
            drawFollow(SX + 5, y + h - 19, SW - 8, viewData_->song_->sceneRep_[row], dim);
        }

        for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
            if (!project->TrackExists(i)) continue;
            int x = X0 + i * COLW;
            int w = COLW - GAP;
            int cell = i + SONG_CHANNEL_COUNT * row;
            unsigned char d = viewData_->song_->data_[cell];
            bool audio = isAudioColumn(i);
            bool empty = (d == 0xFF) && cell != newSlotCell_;
            bool muted = player->IsChannelMuted(i);
            int tci = project->GetTrackColor(i);
        GUIColor tc(trackColors[tci][0], trackColors[tci][1], trackColors[tci][2]);
            if (muted) tc = Mix(tc, bg, 55);
            // trk2als: se borró el clip que suena: sigue a la vista, apagado,
            // hasta que de verdad termina su vuelta (si no, el marco de
            // "sonando" quedaba sobre una celda vacía)
            if (empty && player->IsRunning() && player->IsChannelPlaying(i) &&
                viewData_->currentPlayChain_[i] != 0xFF && viewData_->songPlayPos_[i] == row) {
                d = viewData_->currentPlayChain_[i];
                empty = false;
                tc = Mix(tc, bg, 60);
            }
            bool lit = (i == curCol) || hereRow;
            if (lit) tc = Mix(tc, fg, 12);
            bool stopHere = empty && player->IsRunning() && player->GetQueueingMode(i) == QM_PHRASESTOP &&
                            player->StopCell(i) == row;
            if (stopHere) {   // trk2als: esta celda vacía va a detener la pista en el 1 (parpadea)
                FillRect(x, y, w, h, queueBlink() ? Mix(bg, fg, 88) : Mix(bg, fg, 30), 3);
                FillRect(x + w / 2 - 4, y + h / 2 - 4, 8, 8, bg, 1);   // el cuadrito de stop
            } else if (empty) {
                FillRect(x, y, w, h, lit ? Mix(bg, fg, gridPct(lightBg, 11)) : cellBg, 3);
                // trk2als: el botoncito de stop del slot vacío; sin él (B + A), nada
                if (viewData_->song_->HasStop(i, row))
                    FillRect(x + w / 2 - 3, y + h / 2 - 3, 6, 6, Mix(bg, fg, gridPct(lightBg, 18)), 1);
            } else {
                // trk2als: desactivado (Shift + clip en el Launchpad): hueco, como las notas desactivadas
                bool clipOff = cell != newSlotCell_ && cellOff(i, d);
                GUIColor ink = bg;
                if (clipOff) {
                    FillRect(x, y, w, h, lit ? Mix(bg, fg, gridPct(lightBg, 11)) : cellBg, 3);
                    FrameRect(x, y, w, h, tc, 3, 2);
                    ink = tc;
                } else FillRect(x, y, w, h, tc, 3);
                // número grande y nombre chico
                char id[8];
                std::string name;
                if (cell == newSlotCell_) {
                    strcpy(id, "A+");
                } else if (audio) {
                    snprintf(id, sizeof(id), "%s", clipLabel(d).c_str());
                    I_Instrument *instr = project->GetInstrumentBank()->GetInstrument(d);
                    name = instr ? instr->GetName() : "";
                    size_t dot = name.rfind('.');
                    if (dot != std::string::npos) name = name.substr(0, dot);
                } else {
                    snprintf(id, sizeof(id), "%02X", d);
                    name = viewData_->song_->GetClipName(d);
                }
                DrawText(x + 5, y + 4, id, ink, 1);
                if (!name.empty() && h >= 34) {   // trk2als: el nombre también grande (completo arriba, en la barra)
                    int room = (w - 8) / 16;
                    if (TextLen(name) > room) name = name.substr(0, room);
                    DrawText(x + 5, y + h - 19, name.c_str(), ink, 1);
                }
            }
            // lo que suena: marco blanco; lo que está en cola (Live): marco que parpadea
            bool playingHere = player->IsRunning() && player->IsChannelPlaying(i) &&
                               viewData_->currentPlayChain_[i] != 0xFF &&
                               viewData_->songPlayPos_[i] == row;
            bool queuedHere = player->GetSequencerMode() == SM_LIVE && player->IsRunning() &&
                              player->GetQueueingMode(i) != QM_NONE &&
                              player->GetQueuePosition(i) == row &&
                              player->GetQueueingMode(i) != QM_PHRASESTOP &&
                              player->GetQueueingMode(i) != QM_CHAINSTOP;
            // marco claro pegado al borde (fino, no toca el texto del clip)
            bool stopping = playingHere && (player->GetQueueingMode(i) == QM_PHRASESTOP ||
                                            player->GetQueueingMode(i) == QM_CHAINSTOP);
            if (playingHere) {
                // sigue sonando hasta el 1 aunque se vaya a detener: se ve fijo (lo
                // que parpadea es lo que lo detiene: la celda vacía o la escena)
                (void)stopping;
                FrameRect(x, y, w, h, muted ? dim : fg, 3, 3);
            }
            else if (queuedHere && queueBlink()) FrameRect(x, y, w, h, hi1, 3, 3);
            // trk2als: grabando aquí: marco rojo (esperando: parpadea) y la
            // barrita roja de abajo es lo grabado de la vuelta
            if (recState && i == recCh && row == recRow) {
                GUIColor red(0xD0, 0x30, 0x30);
                if (recState == 2 || queueBlink()) FrameRect(x, y, w, h, red, 3, 3);
                if (recState == 2) {
                    int lw = w - 10;
                    FillRect(x + 5, y + h - 7, lw, 3, Mix(tc, bg, 45));
                    if (lw * recFrac / 1000 > 0) FillRect(x + 5, y + h - 7, lw * recFrac / 1000, 3, red);
                }
            }
            // trk2als: la esquina del clip dice qué pasa después de sonar, sin
            // texto (las vueltas exactas van arriba, en la barra, al pararte en
            // él): triángulo hueco = tiene vueltas y sigue el de abajo;
            // cuadrito = tiene vueltas y se detiene. Sin vueltas: el play
            // lleno solo mientras suena
            {
                int fol = (empty || cell == newSlotCell_) ? 0 : player->CellFollow(i, row);
                GUIColor pc = empty ? fg : bg;
                int tx = x + w - 17, ty = y + 5;
                if ((fol & Song::FOLLOW_COUNT) && (fol & Song::FOLLOW_STOP)) {
                    FillRect(tx + 2, ty + 1, 10, 10, pc, 1);
                } else if (fol & Song::FOLLOW_COUNT) {
                    for (int k = 0; k < 13; k++) {   // contorno de 2 px
                        int hh = 13 - k;            // alto de la columna k
                        int top = ty - 1 + k / 2;
                        if (hh < 1) hh = 1;
                        if (k < 2 || hh <= 4) FillRect(tx + k, top, 1, hh - (k % 2 ? 0 : 0), pc);
                        else {
                            FillRect(tx + k, top, 1, 2, pc);
                            FillRect(tx + k, top + hh - 2, 1, 2, pc);
                        }
                    }
                } else if (playingHere) {
                    for (int k = 0; k < 9; k++) FillRect(tx + 2 + k, ty + 1 + k / 2, 1, 10 - (k / 2) * 2, pc);   // el play
                }
            }
            // la línea de abajo: cuánto lleva el loop (lo blanco es lo que falta)
            if (playingHere && !empty && !(recState == 2 && i == recCh && row == recRow)) {
                int total;
                int fr = playFraction(i, total);
                if (fr >= 0) {
                    int lw = w - 10;
                    int done = lw * fr / 1000;
                    // la barrita oscura es lo que falta: se va acortando
                    if (lw - done > 0) FillRect(x + 5 + done, y + h - 7, lw - done, 3, Mix(tc, bg, 45));
                }
            }
            // pegando: dónde quedaría
            if (sesPasting_) {
                int cx = viewData_->songX_, cy = viewData_->songY_ + offset;
                for (size_t k = 0; k < sesClip_.size(); k++)
                    if (cx + sesClip_[k].dx == i && cy + sesClip_[k].dy == row)
                        FrameRect(x - 2, y - 2, w + 4, h + 4, hi1, 4, 3);
            }
            // selección y cursor
            bool sel = clipboard_.active_ && i >= selRect.Left() && i <= selRect.Right() &&
                       row >= selRect.Top() && row <= selRect.Bottom();
            bool here = !clipboard_.active_ && !rowMode_ && !headerMode_ &&
                        i == viewData_->songX_ && j == viewData_->songY_;
            if (sel) FrameRect(x - 2, y - 2, w + 4, h + 4, hi2, 4, 3);
            if (here) FrameRect(x - 3, y - 3, w + 6, h + 6, cur, 5, 3);
        }
    }

    // trk2als: con el Launchpad conectado, el recuadro de lo que tiene en su
    // rejilla de 8 x 8 (como el aro de colores de Live)
    if (lpSurf_ > 0 && trackCount > 0) {
        int nt = trackCount < 8 ? trackCount : 8, nr = rows < 8 ? rows : 8;
        GUIColor ring(0xF0, 0x7A, 0x1E);
        if (lpMode_ == 1)   // Mixer: lo que tiene son las pistas
            FrameRect(X0 - 6, HY - 6, nt * COLW - GAP + 12, HH + 12, ring, 6, 3);
        else if (lpMode_ == 2) {   // secuenciador: el clip que se edita
            int cell = lpSeqCell(lpSeqTrack());
            int cr = cell < 0 ? -1 : cell / SONG_CHANNEL_COUNT - viewData_->songOffset_, cc = cell % SONG_CHANNEL_COUNT;
            if (cell >= 0 && cr >= 0 && cr < rows)
                FrameRect(X0 + cc * COLW - 5, GY + cr * ROWH - 5, COLW - GAP + 10, ROWH - GAP + 10, ring, 6, 3);
        } else
            FrameRect(X0 - 6, GY - 6, nt * COLW - GAP + 12, nr * ROWH - GAP + 12, ring, 6, 3);
    }

    // abajo: el aviso de lo que acaba de pasar, en lugar de los medidores
    if (noticeOn()) {
        std::string m = displayNotification_;
        size_t nl = m.find('\n');
        if (nl != std::string::npos) m = m.substr(0, nl) + " " + m.substr(nl + 1);
        size_t room = (XEND - X0 - 8) / 16;
        if (m.size() > room) m = m.substr(0, room);
        DrawText(X0 + 4, VY + 8, m.c_str(), fg, 1);
    }

    // abajo: carga y tiempo, y un medidor por pista
    char lt[24];
    loadText(lt);
    char ld[8];   // la carga (lo que era "rg"), en %
    snprintf(ld, sizeof(ld), "%d%%", atoi(lt + 2));
    FillRect(SX, VY, SW, VH, panel, 3);
    // trk2als: solo la carga, en grande (el tiempo no hacía falta)
    {
        int load = atoi(lt + 2);
        if (load >= 100) snprintf(ld, sizeof(ld), "MAX");
        bool clip = player->Clipped();
        const char *txt = clip ? "CLP" : ld;
        int tw = 16 * int(strlen(txt));
        DrawText(SX + (SW - tw) / 2, VY + (VH - 16) / 2, txt,
                 clip ? ColorOf(CD_MUTE) : (load >= 80 ? ColorOf(CD_MUTE) : dim), 1);
    }
    for (int i = 0; i < SONG_CHANNEL_COUNT && i < trackCount && !noticeOn(); i++) {
        int x = X0 + i * COLW;
        int w = COLW - GAP;
        FillRect(x, VY, w, VH, panel, 3);
        int v = blockVu_[i];
        if (v > 0) {
            int tci = project->GetTrackColor(i);
        GUIColor tc(trackColors[tci][0], trackColors[tci][1], trackColors[tci][2]);
            int hh = (VH - 6) * v / 10;
            FillRect(x + 3, VY + VH - 3 - hh, w - 6, hh, v >= 10 ? ColorOf(CD_MUTE) : tc, 2);
        }
    }
}

/************************************************************
 trk2als: lanzar un sonido a la pista desde el navegador, como un clip:
 sus samples se leen por detrás (todo sigue andando) y el cambio entra en
 el 1 del compás siguiente (sin música: en cuanto está leído)
 ************************************************************/

bool SongView::Tick() { return launcher_->Tick(); }

void SongView::LaunchBefore(int, int track, bool firstOfVisit) {
    newTrack_ = false;   // ya tiene sonido: cerrar el navegador no la quita
    if (track < 0) return;
    if (firstOfVisit) beginSoundChange(track);   // un solo deshacer por visita al navegador
    else Player::GetInstance()->HoldTrack(track, true);
}

void SongView::LaunchAfter(int, int track, const std::string &name, bool ok) {
    if (track >= 0) endSoundChange(track);
    if (ok && !HasModal()) {
        View::SetNotification((SoundLauncher::DisplayName(name) + " cargado").c_str());
    }
    isDirty_ = true;
}

void SongView::LaunchPurged() {
    for (size_t i = 0; i < sesUndo_.size(); i++) sesUndo_[i].instrTrack = -1;
    for (size_t i = 0; i < sesRedo_.size(); i++) sesRedo_[i].instrTrack = -1;
}

void SongView::LaunchNotify(const char *msg) { View::SetNotification(msg); isDirty_ = true; }

/******************************************************
 trk2als: Launchpad MK2 como superficie de control (modo Session): la
 rejilla son las celdas que se ven (columnas = pistas, filas = escenas), los
 botones redondos de la derecha lanzan la escena y ▲ ▼ recorren las escenas
 (la pantalla las sigue). Las luces se mandan en RGB (SysEx), solo las que
 cambian
 ******************************************************/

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

// hasta dónde se puede bajar (como clampRows: la última escena con algo, y una más)
int SongView::lpMaxOffset() {
    const int rows = View::songRowCount_;
    Project *project = viewData_->project_;
    int last = -1;
    for (int r = SONG_ROW_COUNT - 1; r >= 0 && last < 0; r--)
        for (int i = 0; i < SONG_CHANNEL_COUNT; i++)
            if (project->TrackExists(i) && viewData_->song_->data_[i + SONG_CHANNEL_COUNT * r] != 0xFF) { last = r; break; }
    int maxRow = last + 1;
    if (maxRow < rows - 1) maxRow = rows - 1;
    if (maxRow > SONG_ROW_COUNT - 1) maxRow = SONG_ROW_COUNT - 1;
    int m = maxRow - rows + 1;
    return m < 0 ? 0 : m;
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

void SongView::LaunchpadTick() {
    loadTrackColors();
    int n = MidiOut::SurfaceCount();
    if (n != lpSurf_) {   // se conectó (o se fue): modo Session y todo apagado
        lpSurf_ = n;
        lpMode_ = 0;
        isDirty_ = true;   // (el recuadro de la Session)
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
    bool blink = queueBlink();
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
            if (cellOff(c, d)) dim = lpRGB(5, 5, 6);   // desactivado: gris
            if (playing) { want[led] = GREEN; rowPlay = true; }
            else if (queued) { want[led] = blink ? GREEN : dim; rowQueued = true; }
            else if (d != 0xFF) want[led] = dim;
            else if (lpArm_ && c == viewData_->songX_) want[led] = lpRGB(18, 2, 2);   // armada: aquí graba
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
            want[20 + (c + 1)] = soloed_[c] ? BLU : DBLU;
            want[10 + (c + 1)] = (lpArm_ && c == viewData_->songX_) ? RED : DRED;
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
        if (offset < lpMaxOffset()) want[105] = lpRGB(24, 24, 24);          // ▼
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

// trk2als: clip desactivado: el MIDI lo guarda en su Clip; el de audio, en su
// instrumento (el loop)
bool SongView::cellOff(int col, unsigned char d) {
    if (d == 0xFF) return false;
    if (!isAudioColumn(col)) return viewData_->song_->clips_->Get(d).off;
    I_Instrument *in = viewData_->project_->GetInstrumentBank()->GetInstrument(d);
    Variable *v = in ? in->FindVariable(SIP_CLIPOFF) : 0;
    return v && v->GetInt();
}

// cambia (a la historia); dice cómo quedó
bool SongView::toggleCellOff(int col, int row) {
    unsigned char d = viewData_->song_->data_[col + SONG_CHANNEL_COUNT * row];
    bool off = !cellOff(col, d);
    if (isAudioColumn(col)) {   // (el de audio vive en su instrumento: no va a la historia; otra vez lo regresa)
        I_Instrument *in = viewData_->project_->GetInstrumentBank()->GetInstrument(d);
        Variable *v = in ? in->FindVariable(SIP_CLIPOFF) : 0;
        if (v) v->SetInt(off ? 1 : 0);
        Player *pl = Player::GetInstance();
        if (pl->IsRunning() && viewData_->currentPlayChain_[col] == d) pl->AudioCellChanged(col);
        isDirty_ = true;
        return off;
    }
    lpHistory();
    Clip &cl = viewData_->song_->clips_->Get(d);
    MixerService::GetInstance()->Lock();
    cl.off = off;
    MixerService::GetInstance()->Unlock();
    lpHistoryDone();
    return off;
}

// trk2als: B + X en la Session (Shift + clip en el Launchpad): el clip se
// desactiva (se lanza pero no suena; se ve hueco) o se activa
void SongView::toggleClipOff() {
    int col = viewData_->songX_, row = viewData_->songY_ + viewData_->songOffset_;
    unsigned char d = viewData_->song_->data_[col + SONG_CHANNEL_COUNT * row];
    if (d == 0xFF) { View::SetNotification("aquí no hay clip"); return; }
    bool off = toggleCellOff(col, row);
    char m[48];
    snprintf(m, sizeof(m), off ? "Clip %s desactivado (no suena)" : "Clip %s activado", isAudioColumn(col) ? clipLabel(d).c_str() : hex2(d).c_str());
    View::SetNotification(m);
}

// solo en el Launchpad: como B + Start en Chancho, una pista a la vez. Otra
// pista: el solo se pasa a esa; la misma: se quita (regresan los mutes de antes)
void SongView::lpSolo(int c) {
    UIController *ui = UIController::GetInstance();
    bool was = soloed_[c], any = false;
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) any |= soloed_[i];
    if (any) ui->SwitchSoloMode(c, c, false);   // primero se quita el que había
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) soloed_[i] = false;
    if (!was) {
        ui->SwitchSoloMode(c, c, true);
        soloed_[c] = true;
    }
    if (viewMode_ == VM_SOLOON) viewMode_ = VM_NORMAL;   // (fijo, como al soltar B)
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
I_Instrument *SongView::lpMel(int c) {
    Project *project = viewData_->project_;
    if (c < 0 || !project->TrackExists(c) || isAudioColumn(c) || lpKit(project, c)) return 0;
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

bool SongView::lpCanSeq(int c) {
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
void SongView::lpSay(const char *fmt, ...) {
    char b[80];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    View::SetNotification(b);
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

int SongView::lpSeqTrack() {
    int c = lpTrack_ >= 0 ? lpTrack_ : viewData_->songX_;
    return (c >= 0 && c < SONG_CHANNEL_COUNT) ? c : 0;
}

int SongView::lpSeqCell(int c) {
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
Clip *SongView::lpSeqClip(int c, unsigned char *idOut) {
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

void SongView::lpSeqLights(int *want) {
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

// antes de editar: la Session a la historia (Select+L)
void SongView::lpHistory() {
    SesSnap before;
    takeSesSnap(before);
    sesUndo_.push_back(before);
    if (sesUndo_.size() > 48) sesUndo_.erase(sesUndo_.begin());
    sesRedo_.clear();
}

void SongView::lpHistoryDone() {
    takeSesSnap(sesNow_);
    sesNowValid_ = true;
    isDirty_ = true;
}

// el clip del secuenciador, creado si la celda está vacía (0: no se pudo)
Clip *SongView::lpSeqMake(int c, int pagesAtLeast) {
    int cell = lpSeqCell(c);
    if (cell < 0) return 0;
    Song *song = viewData_->song_;
    unsigned char id = song->data_[cell];
    if (id == 0xFF) {
        unsigned short nid = newClipId();
        if (nid == NO_MORE_CLIP) return 0;
        id = (unsigned char)nid;
        Clip &clip = song->clips_->Get(id);
        MixerService::GetInstance()->Lock();
        clip.pages = 1;
        song->data_[cell] = id;
        MixerService::GetInstance()->Unlock();
        nameNewChain(id, c);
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
void SongView::lpSeqVelocity(int d) {
    int c = lpSeqTrack();
    Clip *clip = lpSeqClip(c, 0);
    char m[48];
    if (lpHeldSt_.empty() || !clip) {
        lpVel_ += d;
        if (lpVel_ < 1) lpVel_ = 1;
        if (lpVel_ > 127) lpVel_ = 127;
        snprintf(m, sizeof(m), "Velocity de los pasos nuevos: %d", lpVel_);
        View::SetNotification(m);
        return;
    }
    lpHistory();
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
    lpHistoryDone();
    snprintf(m, sizeof(m), "Velocity %d", last);
    View::SetNotification(m);
}

// ◀ ▶ con pasos sostenidos: nudge (1/24 de paso); se quedan en su paso
void SongView::lpSeqNudge(int d) {
    int c = lpSeqTrack();
    Clip *clip = lpSeqClip(c, 0);
    lpHistory();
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
    lpHistoryDone();
    char m[40];
    if (last == 0) snprintf(m, sizeof(m), "Nudge: en la rejilla");
    else snprintf(m, sizeof(m), "Nudge +%d/24 de paso", last);
    View::SetNotification(m);
}

// ▲ ▼ ◀ ▶ en el secuenciador (Shift + ◀ ▶ deshace / rehace, aparte)
void SongView::lpSeqArrow(int d1) {
    int c = lpSeqTrack();
    Project *project = viewData_->project_;
    bool mel = lpMel(c) != 0;
    if (d1 == 104 || d1 == 105) {
        if (lpShift_ && mel) {   // Shift + ▲ ▼: octava
            int n = lpDegOct(project), b = lpMelBase_[c] + (d1 == 104 ? n : -n);
            if (lpFromDeg(project, b) >= 0 && lpFromDeg(project, b + 7) >= 0) lpMelBase_[c] = b;
            char m[40];
            snprintf(m, sizeof(m), "Octava: desde %s", noteNameShort(lpRowPitch(project, c, 7)).c_str());
            View::SetNotification(m);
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
        else View::SetNotification("Nudge: mantén uno o varios pasos y usa ◀ ▶");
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
void SongView::lpScreenFocus(int c) {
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
void SongView::lpShowScreen() {
    if (!lpScreenOn() || lpSurf_ <= 0 || !viewData_ || !viewData_->project_) return;
    ViewType vt = lpMode_ == 1 ? VT_MIXER : VT_SONG;
    if (lpMode_ == 2) {
        int c = lpSeqTrack();
        int cell = lpSeqCell(c);
        unsigned char id = cell >= 0 ? viewData_->song_->data_[cell] : 0xFF;
        if (lpCanSeq(c) && id != 0xFF) {
            int row = cell / SONG_CHANNEL_COUNT, rows = View::songRowCount_;
            viewData_->songX_ = c;
            if (row < viewData_->songOffset_ || row >= viewData_->songOffset_ + rows) viewData_->songOffset_ = row;
            viewData_->songY_ = row - viewData_->songOffset_;
            clampRows();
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
    ViewEvent ve(VET_SWITCH_VIEW, &vt);
    SetChanged();
    NotifyObservers(&ve);
}

// la pantalla cambió: el Launchpad se va al modo que le toca (la Session,
// la Mixer, o el secuenciador en un clip MIDI)
void SongView::LaunchpadFollowView(ViewType vt) {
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
void SongView::lpBarPress(int c, int b, int key, bool mel) {
    unsigned long now = System::GetInstance()->GetClock();
    Clip *clip = lpSeqClip(c, 0);
    int pages = clip ? clip->pages : 0;
    if (lpBarHeld_ >= 0 && lpBarHeld_ != b) {   // el rango
        int a = lpBarHeld_ < b ? lpBarHeld_ : b, z = lpBarHeld_ < b ? b : lpBarHeld_;
        lpHistory();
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
            View::SetNotification(m);
        }
        lpHistoryDone();
        lpBarLast_ = -1;
        return;
    }
    lpBarHeld_ = b;
    lpBarKey_ = key;
    if (b == lpBarLast_ && now - lpBarT_ < 400 && b < pages) {   // dos toques
        lpBarLast_ = -1;
        lpHistory();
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
        View::SetNotification(m);
        lpHistoryDone();
        return;
    }
    lpBarLast_ = b;
    lpBarT_ = now;
    if (b >= pages && b > 0) {   // uno apagado: el clip se alarga hasta ahí
        lpHistory();
        lpSeqMake(c, b + 1);
        lpHistoryDone();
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
    isDirty_ = true;
}

// un paso (de ese pitch): pintar, sostener; con Shift: desactivar
bool SongView::lpStepPress(int c, int st, int pitch, I_Instrument *in, bool mel) {
    Clip *clip = lpSeqClip(c, 0);
    int ni = lpFindNote(clip, st, pitch);
    int ci = (ni < 0 && mel) ? lpCoverNote(clip, st, pitch) : ni;
    if (lpShift_) {   // Shift + paso: desactivar / activar la nota
        if (ci < 0) return true;
        lpHistory();
        MixerService::GetInstance()->Lock();
        clip->notes[ci].off = !clip->notes[ci].off;
        MixerService::GetInstance()->Unlock();
        View::SetNotification(clip->notes[ci].off ? "Nota desactivada (no suena)" : "Nota activada");
        lpHistoryDone();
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
            lpHistory();
            MixerService::GetInstance()->Lock();
            clip->notes[hi].len = len < 1 ? 1 : len;
            MixerService::GetInstance()->Unlock();
            lpStepMod_ = true;
            char m[32];
            snprintf(m, sizeof(m), "Largo: %d paso%s", len, len == 1 ? "" : "s");
            View::SetNotification(m);
            lpHistoryDone();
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
        View::SetNotification("Máximo 4 notas a la vez");
        return true;
    }
    lpHistory();
    clip = lpSeqMake(c, st / 16 + 1);
    if (!clip) { lpHistoryDone(); return true; }
    ClipNote n;
    n.start = st;
    n.pitch = pitch;
    n.vel = lpVel_;
    MixerService::GetInstance()->Lock();
    size_t at = 0;
    while (at < clip->notes.size() && clip->notes[at].start <= st) at++;
    clip->notes.insert(clip->notes.begin() + at, n);
    MixerService::GetInstance()->Unlock();
    lpHistoryDone();
    if (mel) lpSay("%s en el paso %d (compás %d)", noteNameShort(pitch).c_str(), st % 16 + 1, st / 16 + 1);
    else lpSay("Golpe en el paso %d (compás %d)", st % 16 + 1, st / 16 + 1);
    LpStep h = {st, pitch, false};
    lpHeldSt_.push_back(h);
    if (lpHeldSt_.size() == 1) lpStepMod_ = false;
    if (mel) lpAudition(c, in, pitch);
    return true;
}

bool SongView::lpSeqPress(int r, int col) {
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
            isDirty_ = true;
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
        View::SetNotification(m);
        isDirty_ = true;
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
            isDirty_ = true;
            return true;
        }
        if (lpShift_) {
            lpHistory();
            snapInstr(sesUndo_.back(), c);
            PadParams pp = kit->GetPad(note);
            pp.mute = pp.mute ? 0 : 1;
            kit->SetPad(note, pp);
            lpPad_[c] = pd;   // y queda elegido (como lo último que se tocó)
            lpHeldSt_.clear();
            lpScreenFocus(c);
            std::string pn = kit->PadName(note);
            lpSay(pp.mute ? "Pad %d silenciado: %s" : "Pad %d con sonido: %s", pd + 1, pn.empty() ? "(vacío)" : pn.c_str());
            lpHistoryDone();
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
        isDirty_ = true;
        return true;
    }
    lpBarPress(c, (r - 4) * 4 + (k - 4), r * 10 + col, false);
    return true;
}

// soltar en el secuenciador: pasos (el que ya estaba se quita si no se le
// movió nada), compases
void SongView::lpSeqRelease(int r, int col) {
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
                lpHistory();
                MixerService::GetInstance()->Lock();
                clip->notes.erase(clip->notes.begin() + ni);
                MixerService::GetInstance()->Unlock();
                lpHistoryDone();
                lpSay("Borrado: paso %d (compás %d)", st % 16 + 1, st / 16 + 1);
            }
        }
        break;
    }
    if (lpHeldSt_.empty()) lpStepMod_ = false;
}

bool SongView::LaunchpadEvent(unsigned char status, unsigned char d1, unsigned char d2) {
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
            if (lpMode_ == 2 && rr >= 0 && rr <= 7 && cc >= 1 && cc <= 9) { lpSeqRelease(rr, cc); isDirty_ = true; }
        }
        if (key == lpHoldMode_.btn) {
            if (lpHoldMode_.used || now - lpHoldMode_.t >= 400) { lpMode_ = lpHoldMode_.prev; changed = true; }
            lpHoldMode_.btn = -1;
        }
        if (key == lpHoldSub_.btn) {
            if (lpHoldSub_.used || now - lpHoldSub_.t >= 400) { lpSub_ = lpHoldSub_.prev; changed = true; }
            lpHoldSub_.btn = -1;
        }
        if (changed) { lpShowScreen(); SetNotification(lpModeText().c_str()); isDirty_ = true; }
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
            Undo(d1 == 107);
        } else if (d1 >= 104 && d1 <= 107 && lpMode_ == 2) {   // ▲ ▼ velocity (Shift: octava); ◀ ▶ nudge / pasos
            lpSeqArrow(d1);
        } else if ((d1 == 106 || d1 == 107) && lpMode_ == 0) {   // se sostienen (ver los clips)
            if (d1 == 106) lpLeftHeld_ = true;
            else { lpRightHeld_ = true; lpDupSrc_ = -1; }
            if (lpLeftHeld_ && lpRightHeld_) lpSay("◀ + ▶ + clip: elegirlo para User 1");
        } else if ((d1 == 104 || d1 == 105) && lpMode_ == 0) {   // ▲ ▼: las escenas (la pantalla las sigue)
            int o = offset + (d1 == 104 ? -1 : 1);
            int maxO = lpMaxOffset();
            if (o < 0) o = 0;
            if (o > maxO) o = maxO;
            if (o != offset) {   // el cursor se queda en su escena si sigue a la vista
                int rows = View::songRowCount_;
                int abs = viewData_->songY_ + offset;
                if (abs < o) abs = o;
                if (abs > o + rows - 1) abs = o + rows - 1;
                viewData_->songOffset_ = o;
                viewData_->songY_ = abs - o;
                clampRows();
                lpSay("Escenas %d a %d", o + 1, o + 8);
            }
        } else if ((d1 == 108 && lpMode_ != 0) || (d1 == 111 && lpMode_ != 1) || (d1 == 109 && lpMode_ != 2)) {
            LpHold h = {1000 + d1, lpMode_, now, false};
            lpHoldMode_ = h;
            lpMode_ = d1 == 108 ? 0 : d1 == 111 ? 1 : 2;
            if (lpMode_ == 2)   // el último clip que se tocó en la Session (si no, la pista del cursor)
                lpTrack_ = lpFocusCell_ >= 0 ? lpFocusCell_ % SONG_CHANNEL_COUNT : viewData_->songX_;
            lpShowScreen();
            SetNotification(lpModeText().c_str());
        }
        isDirty_ = true;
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
                View::SetNotification("Stop: todos los clips");
            }
            for (int k = 0; k < 4; k++)
                if (lpSubLed_[k] == d1 && k != lpSub_) {
                    LpHold h = {d1, lpSub_, now, false};
                    lpHoldSub_ = h;
                    lpXYReleaseAll();
                    lpSub_ = k;
                    SetNotification(lpModeText().c_str());
                }
            isDirty_ = true;
            return true;
        }
        if (r < 4 && lpSub_ == 1) {   // las palancas: la izquierda o la derecha
            int h = (col - 1) / 4, pd = r * 4 + (col - 1) % 4;
            lpXYHeld_[h].push_back(pd);
            lpXYApply(h);
            lpSay("Palanca %s: X %+d  Y %+d", h ? "derecha" : "izquierda", int(chanchoStick[2 * h] * 100), int(chanchoStick[2 * h + 1] * 100));
            isDirty_ = true;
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
            isDirty_ = true;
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
            lpSolo(c);
            lpSay(soloed_[c] ? "Solo: %s" : "Solo quitado", project->GetTrackName(c));
        } else {   // rec arm: la pista del cursor (la que toca el controlador)
            if (lpArm_ && viewData_->songX_ == c) lpArm_ = false;
            else {
                lpArm_ = true;
                headerMode_ = false;
                viewData_->songX_ = c;
            }
            char m[40];
            snprintf(m, sizeof(m), lpArm_ ? "Rec arm: %s" : "Desarmada: %s", project->GetTrackName(c));
            SetNotification(m);
        }
        isDirty_ = true;
        return true;
    }
    int row = offset + r;
    if (row >= SONG_ROW_COUNT) return false;
    if (col == 9) {   // botón redondo de la derecha: la escena
        viewData_->chainRow_ = 0;
        player->LaunchScene(row);
        sceneLaunched();
        lpSay("Escena %d", row + 1);
        isDirty_ = true;
        return true;
    }
    int c = col - 1;
    if (!project->TrackExists(c)) return false;
    int ci = c + SONG_CHANNEL_COUNT * row;
    if (lpLeftHeld_ && lpRightHeld_) {   // ◀ + ▶ + clip: elegirlo (sin lanzarlo): User 1 abre ese
        unsigned char d = viewData_->song_->data_[ci];
        lpFocusCell_ = ci;
        lpDupSrc_ = -1;
        int rows = View::songRowCount_;   // el cursor de la pantalla también
        viewData_->songX_ = c;
        if (row < viewData_->songOffset_ || row >= viewData_->songOffset_ + rows) viewData_->songOffset_ = row;
        viewData_->songY_ = row - viewData_->songOffset_;
        headerMode_ = false;
        clampRows();
        if (d == 0xFF) lpSay("Elegida la celda vacía (User 1 crea ahí el clip)");
        else lpSay("Elegido el clip %s (User 1 lo abre)", isAudioColumn(c) ? clipLabel(d).c_str() : hex2(d).c_str());
        isDirty_ = true;
        return true;
    }
    if (lpShift_) {   // Shift + clip: desactivarlo (se lanza pero no suena) o activarlo
        unsigned char d = viewData_->song_->data_[ci];
        if (d == 0xFF) return true;
        bool off = toggleCellOff(c, row);
        lpFocusCell_ = ci;
        lpSay(off ? "Clip %s desactivado (no suena)" : "Clip %s activado", isAudioColumn(c) ? clipLabel(d).c_str() : hex2(d).c_str());
        return true;
    }
    if (lpLeftHeld_ || lpRightHeld_) {   // ◀ + clip: cortar; ▶ + vacío: pegar; ▶ + clip y otro: duplicar
        Song *song = viewData_->song_;
        unsigned char d = song->data_[ci];
        if (lpLeftHeld_) {
            if (d == 0xFF) return true;
            lpHistory();
            SesCell cell;
            cell.dx = cell.dy = 0;
            cell.audio = isAudioColumn(c);
            cell.value = d;
            if (!cell.audio) cell.clip = song->clips_->Get(d);
            sesClip_.clear();
            sesClip_.push_back(cell);
            MixerService::GetInstance()->Lock();
            song->data_[ci] = 0xFF;
            if (lpFocusCell_ == ci) lpFocusCell_ = -1;
            MixerService::GetInstance()->Unlock();
            View::SetNotification("clip cortado (▶ + celda: pegarlo)");
            lpHistoryDone();
            return true;
        }
        if (lpDupSrc_ < 0 && d != 0xFF) {   // el clip que se va a duplicar
            lpDupSrc_ = ci;
            lpFocusCell_ = ci;
            View::SetNotification("toca dónde duplicarlo");
            isDirty_ = true;
            return true;
        }
        std::vector<SesCell> cells;
        if (lpDupSrc_ >= 0) {
            if (lpDupSrc_ == ci) return true;
            unsigned char sd = song->data_[lpDupSrc_];
            if (sd == 0xFF) { lpDupSrc_ = -1; return true; }
            SesCell cell;
            cell.dx = cell.dy = 0;
            cell.audio = isAudioColumn(lpDupSrc_ % SONG_CHANNEL_COUNT);
            cell.value = sd;
            if (!cell.audio) cell.clip = song->clips_->Get(sd);
            cells.push_back(cell);
        } else cells = sesClip_;
        if (cells.empty()) { View::SetNotification("nada que pegar"); return true; }
        lpHistory();
        int skipped;
        int n = pasteCells(cells, c, row, skipped);
        if (n > 0) lpFocusCell_ = ci;
        if (n == 0) View::SetNotification(skipped ? "no cabe ahí (audio y MIDI no se mezclan)" : "nada que pegar");
        else View::SetNotification(lpDupSrc_ >= 0 ? "clip duplicado" : "clip pegado");
        lpHistoryDone();
        return true;
    }
    {   // grabar: la celda que graba (o espera) otra vez; una vacía de la pista armada
        int rc = -1, rr = -1;
        int rs = MidiCapture::RecState(&rc, &rr);
        if ((rs && rc == c && rr == row) ||
            (!rs && lpArm_ && c == viewData_->songX_ && viewData_->song_->data_[ci] == 0xFF)) {
            recAt(c, row);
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
    isDirty_ = true;
    return true;
}
