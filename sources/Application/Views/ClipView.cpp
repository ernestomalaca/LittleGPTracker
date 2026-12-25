#include "ClipView.h"
#include "MidiCapture.h"
#include "Application/Mixer/MixerService.h"
#include "Application/Player/Player.h"
#include "Application/Model/Project.h"
#include "Application/Instruments/CommandList.h"
#include "Application/Model/Scale.h"
#include "Application/Instruments/SampleInstrument.h"
#include "Application/Instruments/InstrumentBank.h"
#include "Application/Instruments/SamplePool.h"
#include "Application/Mixer/InsertFx.h"
#include "Application/Model/Mixer.h"
#include "Application/Views/ModalDialogs/MessageBox.h"
#include "System/System/System.h"
#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "Application/Utils/Latin1.h"

// trk2als: piano roll del clip MIDI. Ver ClipView.h

#define NO_NOTE 0xFF
#define MAX_PITCH 119
#define ROWS 16           // trk2als: filas de notas a la vista (como los 16 pads del kit)
#define ROW_H 24          // trk2als: notas más altas (la velocity bajó a 32 px)
// trk2als: la columna de la izquierda (teclas o pads) y el ancho de cada paso
// dependen de lo que se edita: un kit necesita leer el nombre de cada pad
static int g_gridX = 64, g_stepW = 35;
#define STEP_W g_stepW
#define GRID_X g_gridX
#define GRID_Y 54
#define VEL_Y 442         // carril de velocity (a la altura de la barra de la Session)
#define VEL_H 32

static bool byStart(const ClipView::Note &a, const ClipView::Note &b) {
    // trk2als: las que empiezan juntas, por altura: que un acorde no cambie de
    // orden cada vez que se guarda
    if (a.start != b.start) return a.start < b.start;
    return a.pitch < b.pitch;
}

static bool isBlack(int pitch) {
    int k = pitch % 12;
    return k == 1 || k == 3 || k == 6 || k == 8 || k == 10;
}

ClipView::ClipView(GUIWindow &w, ViewData *viewData) : View(w, viewData) {
    cursorStep_ = 0;
    cursorPitch_ = 60;
    topPitch_ = 71;
    lastSurfOp_ = -1;
    lastSurfT_ = 0;
    surfNoCursor_ = false;
    lastLen_ = 1;
    aUsed_ = xUsed_ = bUsed_ = false;
    auditioning_ = false;
    audOffAt_ = 0; audNote_ = -1; audCh_ = 0;
    playStep_ = -1;
    playDrawPending_ = false;
    playDrawnAt_ = 0;
    copyStep_ = copyPitch_ = 0;
    marking_ = false;
    dupDone_ = false;
    markLevel_ = 1;
    anchorStep_ = anchorPitch_ = 0;
    aPending_ = bPending_ = false;
    bTapGhost_ = false;
    ghostCount_ = 0;
    followPage_ = -1;
    curveNoFollow_ = false;
    msgTime_ = 0;
    chainShown_ = -1;
    audioLoopL_ = 0; audioPrevS_ = audioPrevE_ = -1;
    pasting_ = false;
    stolen_ = false;
    lastLoopL_ = 0;
    baPending_ = false;
    prevHas_ = false;
    prevS_ = prevE_ = 0;
    curveVal_ = 0;
    curveShownID_ = 0;
    curveGrab_ = curveMarking_ = curveStand_ = false;
    curveAnchor_ = 0;
    curveClipLen_ = 0;
    selTapC_ = false;
    curveSel_ = -1;
    curveAPut_ = false;
    curveBAPending_ = false;
    curveAccel_ = 1;
    accelN_ = 0;
    accelV_ = 0;
    accelT_ = 0;
    curvePasting_ = curveBPending_ = curveAPending_ = false;
    curveYPending_ = false;
}

ClipView::~ClipView() {}

/************************************************************
 modelo
 ************************************************************/

Clip &ClipView::clip() {
    if (audio()) return viewData_->project_->AudioLaneClip(viewData_->currentInstrument_);   // trk2als: sus curvas
    return viewData_->song_->clips_->Get(viewData_->currentChain_);
}

// trk2als: ¿es un loop de audio? (la pista del cursor es de audio)
bool ClipView::audio() {
    int ch = viewData_->songX_;
    return ch >= 0 && ch < SONG_CHANNEL_COUNT && viewData_->project_->IsAudioChannel(ch);
}

SampleInstrument *ClipView::audioInstr() {
    I_Instrument *in = viewData_->project_->GetInstrumentBank()->GetInstrument(viewData_->currentInstrument_ & 0xFF);
    return (in && in->GetType() == IT_SAMPLE) ? (SampleInstrument *)in : 0;
}

bool ClipView::loopOf(int &s, int &e) {
    if (audio()) {
        Clip &c = clip();
        s = c.loopStart; e = c.loopEnd;
        return s >= 0;
    }
    return viewData_->song_->GetClipLoop(viewData_->currentChain_, s, e);
}

int ClipView::pages() {
    // trk2als: un clip que se quedó vacío (p. ej. deshacer la nota que lo
    // creó, estando adentro) tiene 0 compases: se ve y se edita como de 1
    // (antes la rejilla quedaba en blanco hasta poner una nota)
    int p = clip().pages;
    return p < 1 ? 1 : p;
}

// trk2als: el clip guarda sus notas directo (ver Model/Clip.h)
void ClipView::readNotes(std::vector<Note> &out) {
    out.clear();
    Clip &c = clip();
    for (size_t k = 0; k < c.notes.size(); k++) {
        const ClipNote &cn = c.notes[k];
        Note n;
        n.start = cn.start;
        n.len = cn.len;
        n.pitch = cn.pitch;
        n.vel = cn.vel;
        n.tick = cn.tick;
        n.rat = cn.rat;
        n.ramp = cn.ramp;
        n.off = cn.off;
        n.cut = cn.cut;
        out.push_back(n);
    }
    std::stable_sort(out.begin(), out.end(), byStart);
}

void ClipView::writeNotes(std::vector<Note> &notes) {
    int t = total();
    // la última que se agregó gana si hay dos iguales (mismo paso y altura)
    std::vector<Note> uniq;
    for (int i = int(notes.size()) - 1; i >= 0; i--) {
        const Note &n = notes[i];
        if (n.start < 0 || n.start >= t || n.pitch < 0 || n.pitch > MAX_PITCH) continue;
        bool dup = false;
        for (size_t k = 0; k < uniq.size(); k++)
            if (uniq[k].start == n.start && uniq[k].pitch == n.pitch) dup = true;
        if (!dup) uniq.push_back(n);
    }
    std::stable_sort(uniq.begin(), uniq.end(), byStart);
    std::vector<Note> ok = uniq;
    // una misma altura no se encima: la de antes termina donde empieza la otra
    for (size_t i = 0; i < ok.size(); i++) {
        if (ok[i].start + ok[i].len > t) ok[i].len = t - ok[i].start;
        for (size_t k = i + 1; k < ok.size(); k++) {
            if (ok[k].pitch == ok[i].pitch && ok[k].start < ok[i].start + ok[i].len) {
                ok[i].len = ok[k].start - ok[i].start;
                break;
            }
        }
        if (ok[i].len < 1) ok[i].len = 1;
    }
    // máximo 4 notas a la vez (las voces de la pista): si no cabe, la que
    // termina antes se corta
    std::vector<int> voiceOf(ok.size(), 0);
    int voiceNote[VOICE_COUNT];
    for (int v = 0; v < VOICE_COUNT; v++) voiceNote[v] = -1;
    stolen_ = false;
    for (size_t i = 0; i < ok.size(); i++) {
        int pick = -1;
        for (int v = 0; v < VOICE_COUNT && pick < 0; v++) {
            int j = voiceNote[v];
            if (j < 0 || ok[j].start + ok[j].len <= ok[i].start) pick = v;
        }
        if (pick < 0) {
            int best = 0;
            for (int v = 1; v < VOICE_COUNT; v++)
                if (ok[voiceNote[v]].start + ok[voiceNote[v]].len <
                    ok[voiceNote[best]].start + ok[voiceNote[best]].len)
                    best = v;
            int j = voiceNote[best];
            ok[j].len = ok[i].start - ok[j].start;
            if (ok[j].len < 1) ok[j].len = 1;
            pick = best;
            stolen_ = true;
        }
        voiceOf[i] = pick;
        voiceNote[pick] = int(i);
    }
    Clip &c = clip();
    c.notes.clear();
    for (size_t k = 0; k < ok.size(); k++) {
        const Note &n = ok[k];
        ClipNote cn;
        cn.start = n.start;
        cn.tick = n.tick < 0 ? 0 : (n.tick > CLIP_TICKS - 1 ? CLIP_TICKS - 1 : n.tick);
        cn.len = n.len;
        cn.pitch = n.pitch;
        cn.vel = n.vel < 1 ? 1 : (n.vel > 127 ? 127 : n.vel);
        cn.rat = n.rat < 1 ? 1 : (n.rat > 8 ? 8 : n.rat);
        cn.ramp = cn.rat > 1 ? n.ramp : 0;
        cn.off = n.off;
        cn.cut = n.cut < 0 ? 0 : (n.cut > 23 ? 23 : n.cut);
        c.notes.push_back(cn);
    }
    notes = ok;
}

// la nota que suena en ese paso y esa altura
int ClipView::noteAt(std::vector<Note> &notes, int step, int pitch) {
    for (size_t i = 0; i < notes.size(); i++) {
        if (notes[i].pitch == pitch && step >= notes[i].start &&
            step < notes[i].start + notes[i].len)
            return int(i);
    }
    return -1;
}

int ClipView::noteStarting(std::vector<Note> &notes, int step, int pitch) {
    for (size_t i = 0; i < notes.size(); i++) {
        if (notes[i].start == step && notes[i].pitch == pitch) return int(i);
    }
    return -1;
}

bool ClipView::addPage() {
    Clip &c = clip();
    if (c.pages >= CLIP_MAX_PAGES) {
        View::SetNotification("El clip ya tiene 16 compases");
        return false;
    }
    c.pages++;
    return true;
}

/************************************************************
 edición
 ************************************************************/

void ClipView::putNote() {
    if (pages() == 0 && !addPage()) return;
    std::vector<Note> notes;
    readNotes(notes);
    int i = noteAt(notes, cursorStep_, cursorPitch_);
    if (i >= 0) {   // ya está (al inicio o en cualquier parte de su largo): la elige, sin partirla
        lastLen_ = notes[i].len;
        noteVel_ = notes[i].vel;
        audition(notes[i].start);
        return;
    }
    // con otras alturas sonando: acorde (hasta 4 notas a la vez)
    int instr = 0xFF;
    if (viewData_->project_->GetTrackInstrument(viewData_->songX_) < 0) {
        // pista sin dueño: el instrumento de la nota anterior
        for (size_t k = 0; k < notes.size(); k++)
            if (notes[k].start <= cursorStep_ && notes[k].instr != 0xFF) instr = notes[k].instr;
        if (instr == 0xFF) instr = viewData_->currentInstrument_;
    }
    Note n;
    n.start = cursorStep_;
    // trk2als: la nota nueva siempre mide un paso (un 16avo), como el cursor de
    // la rejilla: el largo de la última que tocaste ya no se hereda
    n.len = 1;
    n.pitch = cursorPitch_;
    n.vel = noteVel_;
    n.instr = instr;
    notes.push_back(n);
    writeNotes(notes);
    if (stolen_) message("Máximo 4 notas a la vez");
    audition(cursorStep_);
}

void ClipView::cutNote() {
    std::vector<Note> notes;
    readNotes(notes);
    int i = noteAt(notes, cursorStep_, cursorPitch_);
    if (i < 0) { message("Nada que cortar"); return; }
    clipboard_.clear();
    clipboard_.push_back(notes[i]);
    copyStep_ = notes[i].start;
    copyPitch_ = notes[i].pitch;
    // la nota de antes no se alarga: termina donde empezaba esta
    notes.erase(notes.begin() + i);
    writeNotes(notes);
    message("Nota cortada");
}

// mete notas nuevas: las que empiezan donde ya había una la reemplazan y la
// que sonaba encima se corta donde empieza la nueva
void ClipView::placeNotes(std::vector<Note> &notes, std::vector<Note> &add) {
    for (size_t k = 0; k < add.size(); k++) {
        const Note &n = add[k];
        // solo la misma altura se reemplaza o se corta; las demás hacen acorde
        for (size_t i = 0; i < notes.size(); i++) {
            if (notes[i].pitch == n.pitch && notes[i].start < n.start &&
                notes[i].start + notes[i].len > n.start)
                notes[i].len = n.start - notes[i].start;
        }
        for (size_t i = 0; i < notes.size();) {
            if (notes[i].start == n.start && notes[i].pitch == n.pitch) notes.erase(notes.begin() + i);
            else i++;
        }
        notes.push_back(n);
    }
    writeNotes(notes);
    if (stolen_) message("Máximo 4 notas a la vez");
}

// dónde caería lo copiado: empieza justo en el cursor; lo que se sale de la
// página no se pega
void ClipView::pastePreview(std::vector<Note> &add, int &dropped) {
    add.clear();
    dropped = 0;
    int pageEnd = (cursorStep_ / 16 + 1) * 16;
    if (pageEnd > total()) pageEnd = total();
    for (size_t k = 0; k < clipboard_.size(); k++) {
        Note n = clipboard_[k];
        n.start = cursorStep_ + (n.start - copyStep_);
        n.pitch = shiftPitch(n.pitch, copyPitch_, cursorPitch_);
        bool offPads = kit() && (n.pitch < kitBase() || n.pitch > kitBase() + 15);
        if (n.start < 0 || n.start >= pageEnd || n.pitch < 0 || n.pitch > MAX_PITCH || offPads) {
            dropped++;
            continue;
        }
        add.push_back(n);
    }
}

void ClipView::pasteNote() {
    if (clipboard_.empty()) { message("Nada que pegar"); return; }
    if (pages() == 0 && !addPage()) return;
    std::vector<Note> add;
    int dropped;
    pastePreview(add, dropped);
    if (add.empty()) { message("No cabe aquí"); return; }
    std::vector<Note> notes;
    readNotes(notes);
    placeNotes(notes, add);
    if (dropped) message("%d pegadas (lo demas no cabia)", (int)add.size());
    else message(add.size() == 1 ? "Nota pegada" : "%d notas pegadas", (int)add.size());
}

/************************************************************
 loop del clip (como el Move): B + L inicio, B + R final,
 B + L, L rápido: solo este compás / sin loop
 ************************************************************/

void ClipView::loopButton(bool left) {
    if (audio()) { audioLoop(left); return; }
    Song *song = viewData_->song_;
    int chain = viewData_->currentChain_;
    int n = pages();
    if (n == 0) return;
    int page = cursorStep_ / 16;
    int s, e;
    bool has = song->GetClipLoop(chain, s, e);
    if (!has) { s = 0; e = n - 1; }
    unsigned long now = System::GetInstance()->GetClock();
    if (left && now - lastLoopL_ < 400) {   // L dos veces: este compás solo, o sin loop
        lastLoopL_ = 0;
        if (prevHas_ && prevS_ == page && prevE_ == page) {
            song->ClearClipLoop(chain);
            message("Loop apagado: suena todo el clip");
        } else {
            song->SetClipLoop(chain, page, page);
            message("Loop: solo el compás %d", page + 1);
        }
        return;
    }
    if (left) {
        lastLoopL_ = now;
        song->GetClipLoop(chain, prevS_, prevE_);
        prevHas_ = song->GetClipLoop(chain, s, e);
        if (!prevHas_) { s = 0; e = n - 1; }
        s = page;
        if (e < s) e = s;
    } else {
        e = page;
        if (s > e) s = e;
    }
    song->SetClipLoop(chain, s, e);
    char buf[48];
    if (s == e) sprintf(buf, "Loop: compás %d", s + 1);
    else sprintf(buf, "Loop: compases %d a %d", s + 1, e + 1);
    message(buf);
}

/************************************************************
 compases: duplicar a la derecha / izquierda, borrar
 ************************************************************/

bool ClipView::duplicatePage(bool right) {
    int n = pages();
    if (n == 0) return false;
    if (n >= CLIP_MAX_PAGES) { message("El clip ya tiene 16 compases"); return false; }
    int page = cursorStep_ / 16;
    Song *song = viewData_->song_;
    int chain = viewData_->currentChain_;
    Clip &c = clip();
    // la copia entra después (derecha) o en su lugar, empujando el original
    // (izquierda); en los dos casos lo que sigue se recorre un compás
    int from = page * 16, to = from + 16;
    std::vector<ClipNote> out;
    for (size_t k = 0; k < c.notes.size(); k++) {
        ClipNote cn = c.notes[k];
        if (cn.start >= to) cn.start += 16;
        out.push_back(cn);
        if (cn.start >= from && cn.start < to) {
            ClipNote cp = c.notes[k];
            cp.start += 16;
            if (cp.start + cp.len > to + 16) cp.len = to + 16 - cp.start;
            out.push_back(cp);
            // el original no invade la copia
            if (out[out.size() - 2].start + out[out.size() - 2].len > to)
                out[out.size() - 2].len = to - out[out.size() - 2].start;
        }
    }
    c.notes = out;
    c.DuplicatePageLanes(page);   // la automatización también
    c.pages++;
    int at = right ? page + 1 : page;
    // el loop se recorre con lo que se movió
    int s, e;
    if (song->GetClipLoop(chain, s, e)) {
        if (at <= s) { s++; e++; }
        else if (at <= e) e++;
        if (e > 15) e = 15;
        if (s > 15) song->ClearClipLoop(chain);
        else song->SetClipLoop(chain, s, e);
    }
    if (right) cursorStep_ += 16;   // a la copia
    message(right ? "Compás %d duplicado a la derecha" : "Compás %d duplicado a la izquierda", page + 1);
    return true;
}

static void DeletePageCallback(View &v, ModalView &dialog) {
    ((ClipView &)v).deletePageAnswer(dialog.GetReturnCode() == MBL_YES);
}

void ClipView::askDeletePage() {
    if (audio()) { message("En un loop de audio no se borran compases"); return; }
    if (pages() <= 1) { message("El clip necesita al menos un compás"); return; }
    char buf[64];
    snprintf(buf, sizeof(buf), "¿Borrar el compás %d?\nLo de después se recorre", cursorStep_ / 16 + 1);
    MessageBox *mb = new MessageBox(*this, buf, MBBF_YES | MBBF_NO);
    DoModal(mb, DeletePageCallback);
}

// quita un compás: lo de después se recorre (notas, curvas y el loop)
void ClipView::removePage(int page) {
    int n = pages();
    Song *song = viewData_->song_;
    int chain = viewData_->currentChain_;
    Clip &c = clip();
    int from = page * 16, to = from + 16;
    std::vector<ClipNote> out;
    for (size_t k = 0; k < c.notes.size(); k++) {
        ClipNote cn = c.notes[k];
        if (cn.start >= from && cn.start < to) continue;
        if (cn.start < from && cn.start + cn.len > from) cn.len = from - cn.start;
        if (cn.start >= to) cn.start -= 16;
        out.push_back(cn);
    }
    c.notes = out;
    c.DeletePageLanes(page);
    c.pages = n - 1;
    int s, e;
    if (song->GetClipLoop(chain, s, e)) {
        if (page < s) { s--; e--; }
        else if (page <= e) e--;
        if (e < s || e < 0) song->ClearClipLoop(chain);
        else song->SetClipLoop(chain, s, e);
    }
}

void ClipView::deletePageAnswer(bool yes) {
    isDirty_ = true;
    if (!yes) return;
    Snap before;
    takeSnap(before);
    int page = cursorStep_ / 16;
    removePage(page);
    if (cursorStep_ >= total()) cursorStep_ = total() - 1;
    undo_.push_back(before); viewData_->UndoDid(ViewData::U_CLIP);
    redo_.clear();
    message("Compás %d borrado", page + 1);
}

// B + A + ↓: recortar al loop (como "recortar" en Live). Sin loop: quita los
// compases vacíos del final
void ClipView::cropRange(int &k0, int &k1) {
    int n = pages();
    int s, e;
    if (viewData_->song_->GetClipLoop(viewData_->currentChain_, s, e)) {
        k0 = s < 0 ? 0 : s;
        k1 = e >= n ? n - 1 : e;
        return;
    }
    Clip &c = clip();
    int last = 0;
    for (size_t k = 0; k < c.notes.size(); k++) {
        int p = (c.notes[k].start + c.notes[k].len - 1) / 16;
        if (p > last) last = p;
    }
    for (size_t l = 0; l < c.lanes.size(); l++)
        for (size_t k = 0; k < c.lanes[l].points.size(); k++) {
            int p = c.lanes[l].points[k].pos / (16 * CLIP_TICKS);
            if (p > last) last = p;
        }
    k0 = 0;
    k1 = last >= n ? n - 1 : last;
}

static void CropCallback(View &v, ModalView &dialog) {
    ((ClipView &)v).cropAnswer(dialog.GetReturnCode() == MBL_YES);
}

void ClipView::askCrop() {
    if (audio()) { message("En un loop de audio no se recorta aqui"); return; }
    int k0, k1;
    cropRange(k0, k1);
    if (k0 == 0 && k1 >= pages() - 1) { message("Nada que recortar"); return; }
    char buf[80];
    bool loop = viewData_->song_->GetClipLoop(viewData_->currentChain_, k0, k1);
    cropRange(k0, k1);
    if (loop && k0 == k1) snprintf(buf, sizeof(buf), "¿Recortar al loop?\nQueda el compás %d", k0 + 1);
    else if (loop) snprintf(buf, sizeof(buf), "¿Recortar al loop?\nQuedan los compases %d a %d", k0 + 1, k1 + 1);
    else snprintf(buf, sizeof(buf), "¿Quitar los compases vacíos?\nQuedan %d", k1 + 1);
    MessageBox *mb = new MessageBox(*this, buf, MBBF_YES | MBBF_NO);
    DoModal(mb, CropCallback);
}

void ClipView::cropAnswer(bool yes) {
    isDirty_ = true;
    if (!yes) return;
    int k0, k1;
    cropRange(k0, k1);
    Snap before;
    takeSnap(before);
    for (int p = pages() - 1; p > k1; p--) removePage(p);
    for (int i = 0; i < k0; i++) removePage(0);
    viewData_->song_->ClearClipLoop(viewData_->currentChain_);   // ahora es todo el clip
    cursorStep_ -= k0 * 16;
    if (cursorStep_ < 0) cursorStep_ = 0;
    if (cursorStep_ >= total()) cursorStep_ = total() - 1;
    undo_.push_back(before); viewData_->UndoDid(ViewData::U_CLIP);
    redo_.clear();
    message(pages() == 1 ? "Recortado: 1 compás" : "Recortado: %d compases", pages());
}

/************************************************************
 deshacer
 ************************************************************/

void ClipView::takeSnap(Snap &s) {
    s.chain = audio() ? (viewData_->currentInstrument_ & 0xFF) + AUDIO_LANE_BASE : viewData_->currentChain_;
    s.clip = clip();
}

// trk2als: el deshacer global: el paso de clip más reciente, del clip que sea
bool ClipView::UndoGlobal(bool redo) {
    std::vector<Snap> &from = redo ? redo_ : undo_;
    std::vector<Snap> &to = redo ? undo_ : redo_;
    if (from.empty()) return false;
    Snap s = from.back();
    from.pop_back();
    Snap now;
    now.chain = s.chain;
    now.clip = viewData_->song_->LaneClip(s.chain);
    to.push_back(now);
    MixerService::GetInstance()->Lock();
    restoreSnap(s);
    MixerService::GetInstance()->Unlock();
    picks_.clear();
    isDirty_ = true;
    return true;
}

void ClipView::restoreSnap(const Snap &s) {
    viewData_->song_->LaneClip(s.chain) = s.clip;
    if (cursorStep_ >= total() && total() > 0) cursorStep_ = total() - 1;
}

/************************************************************
 bloques
 ************************************************************/

void ClipView::selRect(int &s0, int &s1, int &p0, int &p1) {
    s0 = std::min(anchorStep_, cursorStep_);
    s1 = std::max(anchorStep_, cursorStep_);
    p0 = std::min(anchorPitch_, cursorPitch_);
    p1 = std::max(anchorPitch_, cursorPitch_);
    if (markLevel_ >= 2) { p0 = 0; p1 = MAX_PITCH; }
    // trk2als: 3 = el compás entero (o los compases, de la marca al cursor); 4 = todo el clip
    if (markLevel_ == 3) { s0 = (s0 / 16) * 16; s1 = std::min((s1 / 16) * 16 + 15, std::max(0, total() - 1)); }
    if (markLevel_ >= 4) { s0 = 0; s1 = std::max(0, total() - 1); }
}

void ClipView::selectedNotes(std::vector<Note> &notes, std::vector<int> &idx) {
    readNotes(notes);
    idx.clear();
    int s0, s1, p0, p1;
    selRect(s0, s1, p0, p1);
    for (size_t i = 0; i < notes.size(); i++) {
        if (notes[i].start >= s0 && notes[i].start <= s1 && notes[i].pitch >= p0 &&
            notes[i].pitch <= p1)
            idx.push_back(int(i));
    }
}

void ClipView::copySelection(bool cut) {
    std::vector<Note> notes;
    std::vector<int> idx;
    selectedNotes(notes, idx);
    marking_ = false;
    if (idx.empty()) { message("Nada marcado"); return; }
    clipboard_.clear();
    for (size_t k = 0; k < idx.size(); k++) clipboard_.push_back(notes[idx[k]]);
    int s0, s1, q0, q1;
    selRect(s0, s1, q0, q1);
    copyStep_ = s0;          // al pegar, el bloque empieza en el cursor
    copyPitch_ = cursorPitch_;
    if (cut) {
        for (int k = int(idx.size()) - 1; k >= 0; k--) notes.erase(notes.begin() + idx[k]);
        writeNotes(notes);
    }
    int n = (int)idx.size();
    if (cut) message(n == 1 ? "Nota cortada" : "%d notas cortadas", n);
    else message(n == 1 ? "Nota copiada" : "%d notas copiadas", n);
}

// A + flechas con un bloque marcado: lo mueve (dir = semitono o grado de la escala)
void ClipView::moveSelection(int dt, int dir, int octave) {
    std::vector<Note> notes;
    std::vector<int> idx;
    selectedNotes(notes, idx);
    if (idx.empty()) { message("Nada marcado"); return; }
    std::vector<Note> moved;
    for (size_t k = 0; k < idx.size(); k++) {
        Note n = notes[idx[k]];
        if (dt) {   // en la rejilla: lo que tenía nudge cae a la raya
            if (!(n.tick > 0 && dt < 0)) n.start += dt;
            n.tick = 0;
        }
        if (dir) n.pitch = stepPitch(n.pitch, dir);
        n.pitch += 12 * octave;
        if (n.start < 0 || n.start >= total() || n.pitch < 0 || n.pitch > MAX_PITCH) {
            message("No cabe en el clip");
            return;
        }
        moved.push_back(n);
    }
    for (int k = int(idx.size()) - 1; k >= 0; k--) notes.erase(notes.begin() + idx[k]);
    placeNotes(notes, moved);
    // la marca y el cursor se van con el bloque
    anchorStep_ += dt;
    cursorStep_ += dt;
    if (markLevel_ < 2) {
        int a = anchorPitch_, c = cursorPitch_;
        if (dir) { a = stepPitch(a, dir); c = stepPitch(c, dir); }
        a += 12 * octave;
        c += 12 * octave;
        if (a >= 0 && a <= MAX_PITCH && c >= 0 && c <= MAX_PITCH) {
            anchorPitch_ = a;
            cursorPitch_ = c;
        }
    }
    keepVisible();
}

// Select, B, A: lo marcado otra vez, justo después (y la marca se va a la copia)
void ClipView::duplicateSelection() {
    std::vector<Note> notes;
    std::vector<int> idx;
    selectedNotes(notes, idx);
    if (idx.empty()) { message("Nada marcado"); return; }
    int s0, s1, p0, p1;
    selRect(s0, s1, p0, p1);
    int end = s1 + 1;
    for (size_t k = 0; k < idx.size(); k++)
        end = std::max(end, notes[idx[k]].start + notes[idx[k]].len);
    int width = end - s0;
    std::vector<Note> add;
    for (size_t k = 0; k < idx.size(); k++) {
        Note n = notes[idx[k]];
        n.start += width;
        add.push_back(n);
    }
    // solo dentro de este clip: lo que se sale no se escribe (no crece ni toca a otro)
    int dropped = 0;
    for (size_t k = 0; k < add.size();) {
        if (add[k].start >= total()) { add.erase(add.begin() + k); dropped++; }
        else k++;
    }
    if (add.empty()) { message("No cabe en el clip"); return; }
    placeNotes(notes, add);
    if (markLevel_ >= 4) markLevel_ = 2;   // la copia, no todo el clip otra vez
    anchorStep_ = s0 + width;
    cursorStep_ = s1 + width;
    if (cursorStep_ >= total()) cursorStep_ = total() - 1;
    int n = (int)add.size();
    if (dropped) message("%d duplicadas (lo demas no cabia en el clip)", n);
    else message(n == 1 ? "Nota duplicada" : "%d notas duplicadas", n);
}

/************************************************************
 escala
 ************************************************************/

SampleInstrument *ClipView::kit() {
    int owner = viewData_->project_->GetTrackInstrument(viewData_->songX_);
    if (owner < 0 || owner >= MAX_SAMPLEINSTRUMENT_COUNT) return 0;
    I_Instrument *in = viewData_->project_->GetInstrumentBank()->GetInstrument(owner);
    if (!in || in->GetType() != IT_SAMPLE) return 0;
    SampleInstrument *si = (SampleInstrument *)in;
    return si->IsKit() ? si : 0;
}

// los 16 pads: C1..D#2 como el Move, salvo que el kit use otras teclas
int ClipView::kitBase() {
    SampleInstrument *si = kit();
    return si ? si->KitBase() : 36;
}

int ClipView::stepPitch(int pitch, int dir) {
    if (kit()) {   // kit: de pad en pad, dentro de los 16
        int b = kitBase(), p = pitch + dir;
        return (p < b || p > b + 15) ? pitch : p;
    }
    int scale = viewData_->project_->GetScale();
    int root = viewData_->project_->GetScaleRoot();
    // las notas que quedaron fuera de la escala también se pueden alcanzar
    bool used[MAX_PITCH + 1];
    memset(used, 0, sizeof(used));
    if (scale > 0) {
        std::vector<Note> notes;
        readNotes(notes);
        for (size_t i = 0; i < notes.size(); i++)
            if (notes[i].pitch >= 0 && notes[i].pitch <= MAX_PITCH) used[notes[i].pitch] = true;
    }
    int p = pitch + dir;
    while (p >= 0 && p <= MAX_PITCH && !InScale(scale, root, p) && !used[p]) p += dir;
    if (p < 0 || p > MAX_PITCH) return pitch;
    return p;
}

int ClipView::degree(int pitch) {   // cuántas notas de la escala hay debajo
    int scale = viewData_->project_->GetScale();
    int root = viewData_->project_->GetScaleRoot();
    int d = 0;
    for (int p = 0; p < pitch; p++)
        if (InScale(scale, root, p)) d++;
    return d;
}

int ClipView::fromDegree(int d) {
    int scale = viewData_->project_->GetScale();
    int root = viewData_->project_->GetScaleRoot();
    for (int p = 0; p <= MAX_PITCH; p++) {
        if (InScale(scale, root, p)) {
            if (d == 0) return p;
            d--;
        }
    }
    return -1;
}

// pegar en otra altura: dentro de la escala se mueve por grados (Do-Mi-Sol
// pegado en Re queda Re-Fa-La)
int ClipView::shiftPitch(int pitch, int fromRef, int toRef) {
    if (kit()) return pitch + (toRef - fromRef);   // kit: de pad en pad, sin escala
    int scale = viewData_->project_->GetScale();
    int root = viewData_->project_->GetScaleRoot();
    if (scale == 0 || !InScale(scale, root, pitch) || !InScale(scale, root, fromRef) ||
        !InScale(scale, root, toRef))
        return pitch + (toRef - fromRef);
    return fromDegree(degree(pitch) + degree(toRef) - degree(fromRef));
}

void ClipView::message(const char *fmt, int n) {
    char buf[64];
    snprintf(buf, sizeof(buf), fmt, n);
    View::SetNotification(buf);   // abajo, como en todas las pantallas
    isDirty_ = true;
}

void ClipView::AnimationUpdate() {
    if (audOffAt_ && System::GetInstance()->GetClock() >= audOffAt_) auditionOff();   // la nota de prueba se suelta sola
    if (HasModal()) return;   // no borrar la ventanita (se dibuja encima)
    if (playDrawPending_ && System::GetInstance()->GetClock() - playDrawnAt_ >= 80) {   // el cabezal que quedó pendiente
        playDrawnAt_ = System::GetInstance()->GetClock();
        playDrawPending_ = false;
        DrawView();
    }
    if (!msg_.empty() && System::GetInstance()->GetClock() - msgTime_ > 1500) {
        msg_.clear();
        DrawView();
    }
}

void ClipView::moveNote(int dt, int dp) {
    std::vector<Note> notes;
    readNotes(notes);
    int i = noteAt(notes, cursorStep_, cursorPitch_);
    if (i < 0) return;
    Note &n = notes[i];
    if (dp) {   // un semitono, o un grado si hay escala (dp = ±12: octava)
        int p = (dp == 1 || dp == -1) ? stepPitch(n.pitch, dp) : n.pitch + dp;
        if (p < 0 || p > MAX_PITCH) return;
        int j = noteStarting(notes, n.start, p);
        if (j >= 0 && j != i) return;   // ahí ya hay esa nota
        n.pitch = p;
        cursorPitch_ = p;
    }
    if (dt) {
        // sin el atajo del nudge se mueve en la rejilla: una nota con nudge
        // cae primero a la raya de la rejilla en esa dirección
        int s = (n.tick > 0 && dt < 0) ? n.start : n.start + dt;
        if (s < 0 || s >= total()) return;
        int j = noteStarting(notes, s, n.pitch);
        if (j >= 0 && j != i) return;   // ahí empieza otra igual
        cursorStep_ += s - n.start;
        n.start = s;
        n.tick = 0;
    }
    writeNotes(notes);
    keepVisible();
    if (dp) audition(cursorStep_);
}

// a qué notas les toca: lo marcado, o la nota del cursor
bool ClipView::targets(std::vector<Note> &notes, std::vector<int> &idx) {
    if (!picks_.empty()) {   // trk2als: las marcadas sueltas (el Mikro)
        surfTargets(notes, idx, false);
        return !idx.empty();
    }
    if (marking_) {
        selectedNotes(notes, idx);
    } else {
        readNotes(notes);
        idx.clear();
        int i = noteAt(notes, cursorStep_, cursorPitch_);
        if (i >= 0) idx.push_back(i);
    }
    return !idx.empty();
}

void ClipView::changeLength(int d) {
    std::vector<Note> notes;
    std::vector<int> idx;
    if (!targets(notes, idx)) return;
    for (size_t k = 0; k < idx.size(); k++) {
        Note &n = notes[idx[k]];
        int next = total();   // hasta la siguiente nota igual o el final del clip
        for (size_t m = 0; m < notes.size(); m++)
            if (notes[m].pitch == n.pitch && notes[m].start > n.start && notes[m].start < next)
                next = notes[m].start;
        int len = n.len + d;
        if (len < 1) len = 1;
        if (n.start + len > next) len = next - n.start;
        // trk2als: una grabada más corta que su paso: el primer toque la deja
        // de pasos enteros (al bajar, se queda en lo que dura ahora)
        if (n.cut > 0) { if (d < 0) len = n.len; n.cut = 0; }
        n.len = len;
        lastLen_ = len;
    }
    if (!marking_) cursorStep_ = notes[idx[0]].start;   // al editarla, el cursor salta al inicio
    writeNotes(notes);
    if (stolen_) message("Máximo 4 notas a la vez");
}

// velocity: con varias notas, todas a la vez y en proporción (la más fuerte
// se mueve d, las demás según lo que tengan); en el tope se van juntando
void ClipView::changeVelocity(int d) {
    std::vector<Note> notes;
    std::vector<int> idx;
    if (!targets(notes, idx)) return;
    int vmax = 1;
    for (size_t k = 0; k < idx.size(); k++) vmax = std::max(vmax, notes[idx[k]].vel);
    for (size_t k = 0; k < idx.size(); k++) {
        Note &n = notes[idx[k]];
        int step = (idx.size() == 1) ? d : int(floor(d * double(n.vel) / vmax + (d > 0 ? 0.5 : -0.5)));
        if (step == 0) step = d > 0 ? 1 : -1;
        n.vel = std::max(1, std::min(127, n.vel + step));
        noteVel_ = n.vel;
    }
    if (!marking_) cursorStep_ = notes[idx[0]].start;
    int shown = notes[idx[0]].vel;   // antes de guardar: al guardar se reordenan
    writeNotes(notes);
    char m[32];
    if (idx.size() == 1) snprintf(m, sizeof(m), "Velocity %d", shown);
    else snprintf(m, sizeof(m), "Velocity %d notas", int(idx.size()));
    message(m);
}

// nudge: de 1/24 en 1/24 de paso; la nota se recorre entera
void ClipView::nudge(int d) {
    std::vector<Note> notes;
    std::vector<int> idx;
    if (!targets(notes, idx)) return;
    int t = total();
    for (size_t k = 0; k < idx.size(); k++) {
        Note &n = notes[idx[k]];   // la nota entera se recorre (inicio y final)
        int pos = n.start * 24 + n.tick + d;
        if (pos < 0) pos = 0;
        if (pos > (t - n.len) * 24 + 23) pos = (t - n.len) * 24 + 23;
        if (pos < 0) pos = 0;
        n.start = pos / 24;
        n.tick = pos % 24;
    }
    int tk = notes[idx[0]].tick;
    if (!marking_) cursorStep_ = notes[idx[0]].start;
    writeNotes(notes);
    char m[32];
    if (tk == 0) snprintf(m, sizeof(m), "Nudge: en la rejilla");
    else snprintf(m, sizeof(m), "Nudge +%d/24 de paso", tk);
    message(m);
    audition(cursorStep_);
}

// trk2als: B + Select (como silenciar una pista en la Session): la nota (o
// lo marcado) se desactiva: se queda con todo lo suyo pero no suena. Otra
// vez: suena de nuevo
void ClipView::toggleOff() {
    std::vector<Note> notes;
    std::vector<int> idx;
    if (!targets(notes, idx)) {
        message("No hay nota aquí");
        return;
    }
    bool allOff = true;
    for (size_t k = 0; k < idx.size(); k++) allOff = allOff && notes[idx[k]].off;
    for (size_t k = 0; k < idx.size(); k++) notes[idx[k]].off = !allOff;
    writeNotes(notes);
    if (idx.size() == 1) message(allOff ? "Nota activada" : "Nota desactivada (no suena)");
    else {
        char m[48];
        snprintf(m, sizeof(m), allOff ? "%d notas activadas" : "%d notas desactivadas", int(idx.size()));
        message(m);
    }
}

// trk2als: X + Y: lo marcado (sin marca, todo el clip) se acerca a la
// rejilla, a la línea más cercana, lo que diga el Proyecto (CUANTIZAR, 70%
// de entrada: queda un poco de lo tocado; otra vez lo acerca más)
void ClipView::quantize() {
    std::vector<Note> notes;
    std::vector<int> idx;
    if (marking_) {
        if (!targets(notes, idx)) return;
    } else {
        readNotes(notes);
        for (size_t k = 0; k < notes.size(); k++) idx.push_back(int(k));
        if (idx.empty()) { message("No hay notas"); return; }
    }
    int amt = viewData_->project_->FindVariable(VAR_QUANTIZE)->GetInt();
    int t = total(), moved = 0, left = 0;
    for (size_t k = 0; k < idx.size(); k++) {
        Note &n = notes[idx[k]];
        if (!n.tick) continue;
        int pos = n.start * 24 + n.tick;
        int target = n.tick < 12 ? n.start * 24 : (n.start + 1) * 24;
        int np = pos + ((target - pos) * amt + (target > pos ? 50 : -50)) / 100;
        if (np > (t - n.len) * 24) np = (t - n.len) * 24;   // no se sale del clip
        if (np < 0) np = 0;
        if (np != pos) moved++;
        n.start = np / 24;
        n.tick = np % 24;
        if (n.tick) left++;
    }
    if (!moved) { message(left ? "Cuantizar: ya no se acerca más" : "Ya está en la rejilla"); return; }
    writeNotes(notes);
    if (left) message("Cuantizado %d%%", amt);
    else message("Cuantizado: en la rejilla");
}

// Y + ← →: rampa de velocity en los golpes (→ crece, ← se apaga)
void ClipView::rampVel(int d) {
    std::vector<Note> notes;
    std::vector<int> idx;
    if (!targets(notes, idx)) return;
    if (marking_ || picks_.size() > 1) {   // con algo marcado: la rampa va sobre las notas marcadas, en el tiempo
        int t0 = 1 << 30, t1 = -1;
        for (size_t k = 0; k < idx.size(); k++) {
            t0 = std::min(t0, notes[idx[k]].start);
            t1 = std::max(t1, notes[idx[k]].start);
        }
        if (t1 <= t0) { message("Rampa: marca notas en distintos pasos"); return; }
        for (size_t k = 0; k < idx.size(); k++) {
            Note &n = notes[idx[k]];
            double pos = double(n.start - t0) / (t1 - t0);        // 0 al inicio, 1 al final
            double f = d > 0 ? 1 - 0.15 * (1 - pos) : 1 - 0.15 * pos;   // → crece, ← se apaga
            n.vel = std::max(1, std::min(127, int(n.vel * f + 0.5)));
        }
        writeNotes(notes);
        message(d > 0 ? "Rampa: crece" : "Rampa: se apaga");
        return;
    }
    int r = 0, sub = 0;
    for (size_t k = 0; k < idx.size(); k++) {
        Note &n = notes[idx[k]];
        if (n.rat < 2) continue;
        n.ramp = std::max(-4, std::min(4, n.ramp + d));
        r = n.ramp;
        sub++;
    }
    if (!sub) { message("Rampa: primero subdivide con Y+arriba"); return; }
    if (!marking_) cursorStep_ = notes[idx[0]].start;
    writeNotes(notes);
    std::string m = "Rampa: ";
    if (r == 0) m += "plana";
    else {
        m += r > 0 ? "crece " : "se apaga ";
        for (int k = 0; k < abs(r); k++) m += "*";
    }
    message(m.c_str());
}

// subdividir: la nota se reparte en 2..8 golpes iguales (con 1, la nota entera)
void ClipView::ratchet(int d) {
    std::vector<Note> notes;
    std::vector<int> idx;
    if (!targets(notes, idx)) return;
    int r = 1;
    for (size_t k = 0; k < idx.size(); k++) {
        Note &n = notes[idx[k]];
        n.rat = std::max(1, std::min(8, n.rat + d));
        if (n.rat == 1) n.ramp = 0;
        r = n.rat;
    }
    if (!marking_) cursorStep_ = notes[idx[0]].start;
    writeNotes(notes);
    char m[32];
    if (r == 1) snprintf(m, sizeof(m), "Subdivision: nota entera");
    else snprintf(m, sizeof(m), "Subdivision: %d golpes", r);
    message(m);
}

void ClipView::moveCursor(int dt, int dp) {
    int t = total();
    if (t < 16) t = 16;
    cursorStep_ += dt;
    if (cursorStep_ < 0) cursorStep_ = 0;
    if (cursorStep_ >= t) cursorStep_ = t - 1;
    if (dp == 1 || dp == -1) cursorPitch_ = stepPitch(cursorPitch_, dp);   // con escala: solo sus notas
    else cursorPitch_ += dp;
    if (cursorPitch_ < 0) cursorPitch_ = 0;
    if (cursorPitch_ > MAX_PITCH) cursorPitch_ = MAX_PITCH;
    keepVisible();
}

// trk2als: una tecla del teclado MIDI: se prende en el piano roll y, si no se
// ve, la vista va hacia ella (como en Note; el cursor se va con ella)
void ClipView::MidiActivity(int ch, int pitch, bool on) {
    if (ch != viewData_->songX_) return;
    MidiCapture::Held(ch, held_);
    if (on && !kit() && !marking_ && !pasting_ && !curveOn() && rowOf(pitch) < 0 && pitch >= 0 && pitch <= MAX_PITCH) {
        cursorPitch_ = pitch;
        keepVisible();
    }
    isDirty_ = true;
}

// trk2als: R2 + flecha: el cursor salta a la siguiente nota en esa dirección.
// ← → : la de antes / después (cualquier renglón; empate: la más cercana en tono)
// ↑ ↓ : la más cercana arriba / abajo (primero el paso más próximo, luego el tono)
// Sin más notas hacia allá, no se mueve
bool ClipView::JumpNote(int dx, int dy) {
    if (audio() || curveOn() || pasting_) return false;
    std::vector<Note> notes;
    readNotes(notes);
    int best = -1;
    long bk1 = 0, bk2 = 0;
    for (size_t i = 0; i < notes.size(); i++) {
        const Note &n = notes[i];
        if (kit() && rowOf(n.pitch) < 0) continue;
        long k1, k2;
        if (dx > 0) { if (n.start <= cursorStep_) continue; k1 = n.start - cursorStep_; k2 = abs(n.pitch - cursorPitch_); }
        else if (dx < 0) { if (n.start >= cursorStep_) continue; k1 = cursorStep_ - n.start; k2 = abs(n.pitch - cursorPitch_); }
        else if (dy > 0) { if (n.pitch <= cursorPitch_) continue; k1 = abs(n.start - cursorStep_); k2 = n.pitch - cursorPitch_; }
        else { if (n.pitch >= cursorPitch_) continue; k1 = abs(n.start - cursorStep_); k2 = cursorPitch_ - n.pitch; }
        if (best < 0 || k1 < bk1 || (k1 == bk1 && k2 < bk2)) { best = int(i); bk1 = k1; bk2 = k2; }
    }
    if (best < 0) return false;
    cursorStep_ = notes[best].start;
    cursorPitch_ = notes[best].pitch;
    keepVisible();
    isDirty_ = true;
    return true;
}

void ClipView::keepVisible() {
    if (kit()) {
        int b = kitBase();
        if (cursorPitch_ < b) cursorPitch_ = b;
        if (cursorPitch_ > b + 15) cursorPitch_ = b + 15;
        topPitch_ = b + 15;
        buildRows();
        return;
    }
    if (cursorPitch_ > topPitch_) topPitch_ = cursorPitch_;
    buildRows();
    if (rowOf(cursorPitch_) < 0) {   // quedó abajo: el cursor pasa a la última fila
        topPitch_ = cursorPitch_;
        int n = 1;
        for (int q = cursorPitch_ + 1; q <= MAX_PITCH && n < ROWS; q++) {
            if (allowed_[q]) {
                topPitch_ = q;
                n++;
            }
        }
        buildRows();
    }
    // sin hueco abajo: si las filas se acaban antes del fondo, sube la vista
    while ((int)rows_.size() < ROWS && topPitch_ < MAX_PITCH) {
        topPitch_++;
        buildRows();
    }
}

void ClipView::buildRows() {
    if (kit()) {
        int b = kitBase();
        topPitch_ = b + 15;
        rows_.clear();
        for (int p = 0; p <= MAX_PITCH; p++) allowed_[p] = (p >= b && p <= b + 15);
        for (int p = b + 15; p >= b; p--) rows_.push_back(p);
        return;
    }
    int scale = viewData_->project_->GetScale();
    int root = viewData_->project_->GetScaleRoot();
    bool folding = viewData_->project_->GetFold() && scale > 0;
    std::vector<Note> notes;
    if (folding) readNotes(notes);
    for (int p = 0; p <= MAX_PITCH; p++) allowed_[p] = !folding || InScale(scale, root, p);
    for (size_t i = 0; i < notes.size(); i++)
        if (notes[i].pitch >= 0 && notes[i].pitch <= MAX_PITCH) allowed_[notes[i].pitch] = true;
    rows_.clear();
    for (int p = topPitch_; p >= 0 && (int)rows_.size() < ROWS; p--)
        if (allowed_[p]) rows_.push_back(p);
}

int ClipView::rowOf(int pitch) {
    for (size_t r = 0; r < rows_.size(); r++)
        if (rows_[r] == pitch) return int(r);
    return -1;
}

void ClipView::audition(int step) {
    if (!View::AuditionOn()) return;   // trk2als: L2 las apagó
    Player *player = Player::GetInstance();
    if (step < 0 || step >= total()) return;
    if (SampleInstrument *k = kit()) {   // kit: solo el pad de la fila, tal como suena
        if (!player->IsRunning()) {
            player->PreviewNote(viewData_->songX_, k, cursorPitch_);
            return;
        }
    }
    // trk2als: la nota que pones o mueves suena siempre (también con el clip
    // sonando, como si la tocaras en el teclado), un momento, con el
    // instrumento de la pista
    int owner = viewData_->project_->GetTrackInstrument(viewData_->songX_);
    if (owner < 0) return;
    I_Instrument *in = viewData_->project_->GetInstrumentBank()->GetInstrument(owner);
    if (!in) return;
    auditionOff();
    audCh_ = viewData_->songX_;
    audNote_ = cursorPitch_;
    MixerService::GetInstance()->Lock();
    player->LiveNoteOn(audCh_, in, audNote_, noteVel_ > 0 ? noteVel_ : 100);
    MixerService::GetInstance()->Unlock();
    audOffAt_ = System::GetInstance()->GetClock() + 350;
}

void ClipView::auditionOff() {
    if (!audOffAt_) return;
    audOffAt_ = 0;
    MixerService::GetInstance()->Lock();
    Player::GetInstance()->LiveNoteOff(audCh_, audNote_);
    MixerService::GetInstance()->Unlock();
}

void ClipView::stopAudition() {
    auditionOff();
    if (!auditioning_) return;
    auditioning_ = false;
    Player *player = Player::GetInstance();
    if (viewData_->playMode_ == PM_AUDITION && player->IsRunning()) player->Stop();
}

// trk2als: el candado: B + abajo deja el clip dando vueltas solo en el compás
// del cursor (para editarlo a gusto); B + arriba lo quita y vuelve a sonar todo
void ClipView::lockPage(bool on) {
    if (audio()) {   // trk2als: el loop de audio: el candado no cambia DESDE / HASTA
        SampleInstrument *si = audioInstr();
        if (!si) return;
        int page = cursorStep_ / 16;
        si->SetLockBar(on ? page : -1);
        if (on) message("Candado: solo el compás %d", page + 1);
        else message("Sin candado: suena tu loop");
        return;
    }
    Song *song = viewData_->song_;
    int chain = viewData_->currentChain_;
    if (pages() == 0) return;
    int page = cursorStep_ / 16;
    if (on) {
        song->SetClipLoop(chain, page, page);
        message("Candado: solo el compás %d", page + 1);
    } else {
        song->ClearClipLoop(chain);
        message("Sin candado: suena todo el clip");
    }
}

void ClipView::switchView(ViewType vt) {
    stopAudition();
    // trk2als: kit: el instrumento se abre en el pad de esta fila
    if (kit()) { viewData_->kitPitch_ = cursorPitch_; viewData_->kitPitchCh_ = viewData_->songX_; }
    else viewData_->kitPitch_ = -1;
    ViewEvent ve(VET_SWITCH_VIEW, &vt);
    SetChanged();
    NotifyObservers(&ve);
}

std::string ClipView::noteName(int pitch) {
    if (SampleInstrument *si = kit()) {   // kit: el nombre del sample del pad
        std::string n = si->PadName(pitch);
        if (!n.empty()) return n;
        char b[12];
        sprintf(b, "pad%d", pitch - kitBase() + 1);
        return b;
    }
    return SpellPitch(viewData_->project_->GetScale(), viewData_->project_->GetScaleRoot(), pitch, true);
}

void ClipView::OnFocus() {
    curveNoFollow_ = false;
    checkScaleChange();   // trk2als
    if (audio()) {   // trk2als: el loop de audio: en el primer compás de su loop
        int key = (viewData_->currentInstrument_ & 0xFF) + AUDIO_LANE_BASE;
        if (chainShown_ != key) {
            chainShown_ = key;
            marking_ = false;   // (el historial ya no se borra: es del deshacer global)
            Clip &c = clip();
            cursorStep_ = (c.loopStart > 0 ? c.loopStart : 0) * 16;
        }
        if (cursorStep_ >= total() && total() > 0) cursorStep_ = total() - 1;
        playStep_ = -1;
        return;
    }
    // trk2als: un clip que se quedó vacío en su celda (te saliste sin ponerle
    // nada) se trata como el clip nuevo: se ve la silueta y capturar lo llena
    // ahí mismo (antes capturaba en la celda de abajo y aquí no se veía nada)
    if (viewData_->virtualCell_ < 0 && viewData_->currentChain_ >= 0) {
        Clip &c = clip();
        int ch = viewData_->songX_;
        if (c.notes.empty() && c.lanes.empty() && ch >= 0 && ch < SONG_CHANNEL_COUNT) {
            int cursorRow = viewData_->songY_ + viewData_->songOffset_, at = -1;
            unsigned char *d = viewData_->song_->data_;
            if (cursorRow >= 0 && cursorRow < SONG_ROW_COUNT && d[ch + SONG_CHANNEL_COUNT * cursorRow] == viewData_->currentChain_) at = cursorRow;
            for (int r = 0; r < SONG_ROW_COUNT && at < 0; r++)
                if (d[ch + SONG_CHANNEL_COUNT * r] == viewData_->currentChain_) at = r;
            if (at >= 0) viewData_->virtualCell_ = ch + SONG_CHANNEL_COUNT * at;
        }
    }
    if (chainShown_ != viewData_->currentChain_) {
        chainShown_ = viewData_->currentChain_;
        marking_ = false;   // (el historial ya no se borra: es del deshacer global)
        picks_.clear();
        pasting_ = false;
        cursorStep_ = 0;
        cursorPitch_ = 60;
        std::vector<Note> notes;
        readNotes(notes);
        if (!notes.empty()) cursorPitch_ = notes[0].pitch;
        else if (kit()) cursorPitch_ = kitBase();   // kit vacío: en el primer pad (el kick)
        topPitch_ = cursorPitch_ + ROWS / 2;
        keepVisible();
    }
    if (cursorStep_ >= total() && total() > 0) cursorStep_ = total() - 1;
    applyKitFocus();
    playStep_ = -1;
}

// trk2als: kit: vienes del instrumento (o el Launchpad eligió un pad o un
// compás): el cursor, en la fila de ese pad y en ese compás
void ClipView::applyKitFocus() {
    if (viewData_->kitPitch_ >= 0 && viewData_->kitPitchCh_ == viewData_->songX_) {
        int b = kit() ? kitBase() : 0, n = kit() ? 16 : MAX_PITCH + 1;   // (melódico: cualquier nota; viene del Launchpad)
        if (viewData_->kitPitch_ >= b && viewData_->kitPitch_ < b + n && cursorPitch_ != viewData_->kitPitch_) {
            cursorPitch_ = viewData_->kitPitch_;
            keepVisible();
        }
    }
    if (viewData_->kitStep_ >= 0 && viewData_->kitStep_ < total() && cursorStep_ / 16 != viewData_->kitStep_ / 16)
        cursorStep_ = viewData_->kitStep_;
    viewData_->kitPitch_ = -1;
    viewData_->kitStep_ = -1;
}

/************************************************************
 botones (tal cual, sin traducir: ver AppWindow::joyButton)
 ************************************************************/

void ClipView::ProcessButtonMask(unsigned short mask, bool pressed) {
    unsigned short v = View::pressedButton_;
    if (pressed) surfNoCursor_ = false;   // (la cruceta: el cursor regresa)
    if (pressed && v != EPBM_SELECT) selTapC_ = false;   // Select con otro botón no es un toque
    // Select + L deshace, Select + R rehace
    if (pressed && (mask & EPBM_SELECT) && (v == EPBM_L || v == EPBM_R) && viewData_->globalUndo_) {
        viewData_->globalUndo_(v == EPBM_R);   // trk2als: el deshacer global (lo último, de donde sea)
        marking_ = false;
        pasting_ = false;
        isDirty_ = true;
        return;
    }
    if (pressed && (mask & EPBM_SELECT) && (v == EPBM_L || v == EPBM_R)) {
        std::vector<Snap> &from = (v == EPBM_L) ? undo_ : redo_;
        std::vector<Snap> &to = (v == EPBM_L) ? redo_ : undo_;
        if (from.empty()) {
            message(v == EPBM_L ? "Nada que deshacer" : "Nada que rehacer");
        } else {
            Snap now;
            takeSnap(now);
            to.push_back(now);
            restoreSnap(from.back());
            from.pop_back();
            message(v == EPBM_L ? "Deshecho" : "Rehecho");
        }
        marking_ = false;
        pasting_ = false;
        isDirty_ = true;
        return;
    }
    Snap before;
    takeSnap(before);
    // trk2als: el audio lee las notas y las lanes del clip: que no lo haga a
    // media edición
    MixerService::GetInstance()->Lock();
    handleButton(mask, pressed);
    MixerService::GetInstance()->Unlock();
    Snap after;
    takeSnap(after);
    // trk2als: el clip vacío se volvió de verdad (le pusiste algo): a su celda
    if (viewData_->virtualCell_ >= 0 && before.clip != after.clip && !clip().notes.empty()) {
        unsigned char *cell = viewData_->song_->data_ + viewData_->virtualCell_;
        if (*cell == 0xFF) *cell = (unsigned char)viewData_->currentChain_;
        viewData_->virtualCell_ = -1;
    }
    if (before.chain == after.chain && before.clip != after.clip) {
        undo_.push_back(before); viewData_->UndoDid(ViewData::U_CLIP);
        if (undo_.size() > 64) undo_.erase(undo_.begin());
        redo_.clear();
    }
}

void ClipView::handleButton(unsigned short mask, bool pressed) {
    unsigned short v = View::pressedButton_;
    // Select tocado solo: de las notas a la última curva y de vuelta
    if (pressed) selTapC_ = (v == EPBM_SELECT && mask == EPBM_SELECT);
    else if (selTapC_ && !(mask & EPBM_SELECT) && !View::selChord_) {
        selTapC_ = false;
        marking_ = false;
        curveToggle();
        isDirty_ = true;
        return;
    }
    if (curveOn()) {
        // en la curva: sus botones; Start y Select + flechas siguen como siempre
        if (!pressed) {
            if (!(mask & EPBM_A)) {
                // A (sola o moviéndolo): un nodo ahí, y quedamos enganchados a él
                // (las flechas lo mueven; B lo suelta)
                bool hook = (curveAPut_ || curveGrab_) && !curveMarking_ && !curvePasting_;
                if (curveAPut_) { curveAPut_ = false; curvePutNode(); }
                curveGrab_ = false;
                if (hook && curveNodeAt(cursorStep_) >= 0) curveStand_ = true;
                if (curvePasting_) { curvePasting_ = false; curvePaste(); }   // al soltar A se pega
            }
            if (curveBAPending_ && (!(mask & EPBM_A) || !(mask & EPBM_B))) {   // B + A sola: borra lo marcado o el nodo
                curveBAPending_ = false;
                curveBPending_ = false;
                curveCopy(true);
            }
            if (curveBPending_ && !(mask & EPBM_B)) { curveBPending_ = false; curveCopy(false); }   // B sola: copia
            if (curveYPending_ && !(mask & EPBM_Y)) { curveYPending_ = false; curveSimplify(); }   // Y sola: simplifica
            if (curveAPending_ && !(mask & EPBM_A)) {   // A sola con algo marcado: cancela la marca
                curveAPending_ = false;
                curveMarking_ = false;
                message("Marca cancelada");
            }
            isDirty_ = true;
            return;
        }
        if (curveButton(mask, v)) { isDirty_ = true; return; }
        bool nav = (mask & EPBM_SELECT) && (v == EPBM_LEFT || v == EPBM_RIGHT || v == EPBM_UP || v == EPBM_DOWN);
        if (v != EPBM_START && !nav) return;
    }
    if (audio()) {   // trk2als: el loop de audio (sin notas)
        if (pressed) audioButton(mask, v);
        isDirty_ = true;
        return;
    }
    if (!pressed) {
        if (baPending_ && !(mask & EPBM_A)) {   // B + A sola: corta la nota
            baPending_ = false;
            cutNote();
        }
        if (pasting_ && !(mask & EPBM_A)) {   // al soltar A queda pegado ahí
            pasting_ = false;
            pasteNote();
        }
        if (!(mask & EPBM_A)) {
            if (auditioning_) stopAudition();   // la nota de prueba se suelta sola (no al soltar la flecha)
            if (aPending_ && marking_) {   // A sola con algo marcado: cancela
                marking_ = false;
                message("Marca cancelada");
            }
            aPending_ = false;
        }
        if (!(mask & EPBM_B)) {
            if (bPending_ && marking_ && !(mask & EPBM_SELECT)) copySelection(false);   // B sola: copia
            bPending_ = false;
            if (bTapGhost_) {   // B sola (sin marca): olvidar lo tocado, para intentar de nuevo
                bTapGhost_ = false;
                if (MidiCapture::Forget(viewData_->songX_)) message("Captura borrada");
            }
        }
        isDirty_ = true;
        return;
    }
    int dt = (v == EPBM_LEFT) ? -1 : (v == EPBM_RIGHT) ? 1 : 0;
    int dp = (v == EPBM_UP) ? 1 : (v == EPBM_DOWN) ? -1 : 0;
    Player *player = Player::GetInstance();
    if (v != EPBM_A) aPending_ = false;
    if (v != EPBM_B) bPending_ = false;
    bTapGhost_ = (v == EPBM_B && mask == EPBM_B && !marking_ && !pasting_);
    if (!marking_) dupDone_ = false;

    if (pasting_) {
        if (v == EPBM_B) {
            pasting_ = false;
            message("Pegado cancelado");
        } else if (dt || dp) {
            moveCursor(dt, dp);
        } else if (v == EPBM_L) {
            moveCursor(0, -12);
        } else if (v == EPBM_R) {
            moveCursor(0, 12);
        }
        isDirty_ = true;
        return;
    }

    if (mask & EPBM_SELECT) {
        if (v == EPBM_B) {   // Select, B: marcar; otra B: pasos completos; otra: el compás; otra: todo el clip
            if (!marking_ || dupDone_) {   // después de duplicar, Select+B marca de nuevo
                dupDone_ = false;
                marking_ = true;
                markLevel_ = 1;
                anchorStep_ = cursorStep_;
                anchorPitch_ = cursorPitch_;
                message("Marcando: flechas para agrandar");
            } else if (markLevel_ < 4) {
                markLevel_++;
                if (markLevel_ == 2) message("Marcando pasos completos");
                else if (markLevel_ == 3) message("Marcado el compás %d", cursorStep_ / 16 + 1);
                else message("Marcado todo el clip");
            }
        } else if (v == EPBM_A) {
            if (marking_) { duplicateSelection(); dupDone_ = true; }   // Select, B, A
            else if (clipboard_.empty()) message("Nada que pegar");
            else {                                // mantén A: se ve y se acomoda; al soltar, se pega
                pasting_ = true;
                message("Suelta A para pegar (flechas: acomodar, B: cancelar)");
            }
        } else if (v == EPBM_SELECT && (mask & EPBM_B)) {   // B, Select: desactivar / activar
            toggleOff();
        } else if (v == EPBM_START) {   // todo: la Song desde la fila de este clip
            stopAudition();
            if (player->IsRunning()) player->Stop();
            else player->OnSongStartButton(0, SONG_CHANNEL_COUNT - 1, false, false);
        } else if (v == EPBM_LEFT) {
            marking_ = false;
            switchView(VT_SONG);
        } else if (v == EPBM_RIGHT) {
            marking_ = false;
            int owner = viewData_->project_->GetTrackInstrument(viewData_->songX_);
            if (owner >= 0 && !audio()) viewData_->currentInstrument_ = owner;   // (audio: el loop, ya está)
            viewData_->instrumentFromSong_ = false;
            switchView(VT_INSTRUMENT);
        }
        isDirty_ = true;
        return;
    }
    if (v == EPBM_START) {   // trk2als: lanza este clip (si ya suena, para)
        stopAudition();
        player->ClipStart(viewData_->songX_, viewData_->songY_ + viewData_->songOffset_);
        isDirty_ = true;
        return;
    }

    if ((mask & EPBM_X) && (mask & EPBM_Y) && (v == EPBM_X || v == EPBM_Y)) {   // X + Y: cuantizar
        quantize();
        isDirty_ = true;
        return;
    }
    if (mask & EPBM_X) {               // propiedades de la nota (o de lo marcado)
        if (mask & EPBM_A) {           // X + A: ajuste fino (nudge, velocity ±1)
            if (dt) nudge(dt);
            if (dp) changeVelocity(dp);
        } else {
            if (dt) changeLength(dt);
            if (dp) changeVelocity(dp * 8);
        }
        isDirty_ = true;
        return;
    }
    if (mask & EPBM_Y) {               // Y + ↑ ↓: subdividir; Y + ← →: rampa de velocity
        if (dp) ratchet(dp);
        if (dt) rampVel(dt);
        isDirty_ = true;
        return;
    }
    if (marking_) {
        if (mask & EPBM_B) {
            if (v == EPBM_B) bPending_ = true;
            else if (v == EPBM_A) { bPending_ = false; copySelection(true); }   // B + A: corta
        } else if (mask & EPBM_A) {
            if (v == EPBM_A) aPending_ = true;
            else {
                aPending_ = false;
                if (dt) moveSelection(dt, 0, 0);
                else if (dp) moveSelection(0, dp, 0);
                else if (v == EPBM_L) moveSelection(0, 0, -1);
                else if (v == EPBM_R) moveSelection(0, 0, 1);
            }
        } else {   // la cruceta agranda la marca
            if (dt || dp) moveCursor(dt, dp);
            if (v == EPBM_L) moveCursor(0, -12);
            if (v == EPBM_R) moveCursor(0, 12);
        }
        isDirty_ = true;
        return;
    }

    if (mask & EPBM_B) {
        if (v == EPBM_L) loopButton(true);
        if (v == EPBM_R) loopButton(false);
        if (mask & EPBM_A) {           // B + A + flecha: el compás entero
            if (v == EPBM_A) baPending_ = true;
            else if (dt) { baPending_ = false; duplicatePage(dt > 0); }
            else if (v == EPBM_UP) { baPending_ = false; askDeletePage(); }
            else if (v == EPBM_DOWN) { baPending_ = false; askCrop(); }
            isDirty_ = true;
            return;
        }
        if (dt) {                      // de página en página
            if (dt > 0 && cursorStep_ / 16 + 1 >= pages()) addPage();
            moveCursor(dt * 16, 0);
        }
        if (v == EPBM_DOWN) { bPending_ = false; lockPage(true); }    // el candado en este compás
        if (v == EPBM_UP) { bPending_ = false; lockPage(false); }     // ... y fuera
        isDirty_ = true;
        return;
    }
    if (mask & EPBM_A) {
        if (v == EPBM_A) putNote();
        else if (dt || dp) moveNote(dt, dp);
        else if (v == EPBM_L) moveNote(0, -12);
        else if (v == EPBM_R) moveNote(0, 12);
        isDirty_ = true;
        return;
    }
    if (dt && cursorStep_ < total()) {   // sobre una nota: brinca al terminar (o a su inicio)
        std::vector<Note> notes;
        readNotes(notes);
        int i = noteAt(notes, cursorStep_, cursorPitch_);
        if (i >= 0 && notes[i].pitch == cursorPitch_) {
            if (dt > 0) dt = notes[i].start + notes[i].len - cursorStep_;
            else if (cursorStep_ > notes[i].start) dt = notes[i].start - cursorStep_;
        }
    }
    if (dt || dp) moveCursor(dt, dp);
    if (v == EPBM_L) moveCursor(0, -12);
    if (v == EPBM_R) moveCursor(0, 12);
    isDirty_ = true;
}

/************************************************************
 dibujo
 ************************************************************/

// trk2als: los avisos, a la altura de la última fila de notas (escritos encima)
bool ClipView::NoticePos(int &x, int &y, int &maxChars) {
    x = GRID_X + 8;
    y = GRID_Y + ROWS * ROW_H - 20;
    maxChars = (16 * STEP_W - 16) / 16;
    return true;
}

void ClipView::DrawView() {
    if (viewData_->kitPitch_ >= 0 || viewData_->kitStep_ >= 0) applyKitFocus();   // (el Launchpad)
    Clear();
    ClearShapes();
    // trk2als: el clip vacío (sin crear): sus compases son los de la silueta
    if (viewData_->virtualCell_ >= 0 && clip().notes.empty()) {
        std::vector<ClipNote> g;
        int pg = 1;
        MidiCapture::Preview(viewData_, viewData_->currentChain_, g, &pg);
        clip().pages = pg < 1 ? 1 : pg;
        if (cursorStep_ >= total()) cursorStep_ = total() - 1;
    }

    GUIColor bg = ColorOf(CD_BACKGROUND);
    GUIColor fg = ColorOf(CD_NORMAL);
    // trk2als: el clip lleva el color de su pista (notas, compases, marca, curva)
    GUIColor hi2 = TrackColor(viewData_->songX_);
    GUIColor hi = Mix(ColorOf(CD_BACKGROUND), hi2, 85);
    GUIColor dim = Mix(bg, fg, 55);
    GUIColor play = ColorOf(CD_PLAY);

    // la misma columna para teclas y pads (en un kit, las 3 primeras letras
    // del pad en grande; el nombre completo va arriba)
    g_gridX = 64; g_stepW = 35;

    if (curveOn()) {
        drawCurves();
        return;
    }
    if (audio()) { g_gridX = 8; g_stepW = 39; drawAudio(); return; }   // trk2als: el loop de audio (a todo lo ancho: no hay teclas)

    // trk2als: en un kit los renglones son sus 16 pads; si quedaron los de
    // otro clip o de otro kit (el clip vacío que se vuelve clip al capturar,
    // cambiar de kit), se rehacen aquí (antes la silueta y lo capturado no se
    // veían hasta salir y volver a entrar)
    if (SampleInstrument *ks = kit()) {
        int b = ks->KitBase();
        if (rows_.size() != 16 || rows_.front() != b + 15 || rows_.back() != b) keepVisible();
    }
    std::vector<Note> notes;
    readNotes(notes);
    int npages = pages();
    int page = cursorStep_ / 16;
    int p0 = page * 16;
    int cur = noteAt(notes, cursorStep_, cursorPitch_);
    if (cur >= 0 && notes[cur].pitch != cursorPitch_) cur = -1;   // solo si el cursor está sobre ella
    SampleInstrument *kitInstr = kit();
    int scale = kitInstr ? 0 : viewData_->project_->GetScale();   // un kit no tiene escala
    int root = viewData_->project_->GetScaleRoot();
    const int RH = kitInstr ? (ROWS * ROW_H) / 16 : ROW_H;   // 16 pads llenan la rejilla

    // barra de arriba
    const std::string &cn = viewData_->song_->GetClipName(viewData_->currentChain_);
    char cname[16];
    sprintf(cname, "Clip %2.2X", viewData_->currentChain_);
    if (viewData_->virtualCell_ >= 0) sprintf(cname, "clip nuevo");   // trk2als: todavía no existe
    std::string ctx = std::string(viewData_->project_->GetTrackName(viewData_->songX_)) + " > " +
                      (cn.empty() ? std::string(cname) : cn);
    // trk2als: en un kit, al quedarse quieto arriba sale el nombre del sonido
    // del pad (completo, en marquesina si no cabe)
    topCtxIdle_ = kitInstr ? kitInstr->PadName(cursorPitch_) : std::string();
    drawTopBar(TAB_CLIP, ctx.c_str());

    // encabezado: página, nota del cursor y lo de la nota elegida
    {
        char info[96];
        std::string nn = noteName(cursorPitch_);
        if (cur >= 0) {
            sprintf(info, "pag %d/%d   paso %d   %s   vel %d   largo %d", page + 1,
                    npages > 0 ? npages : 1, cursorStep_ % 16 + 1, noteName(notes[cur].pitch).c_str(),
                    notes[cur].vel, notes[cur].len);
            if (notes[cur].tick) sprintf(info + strlen(info), "  +%d/24", notes[cur].tick);
            if (notes[cur].rat > 1) sprintf(info + strlen(info), "  x%d", notes[cur].rat);
        } else {
            sprintf(info, "pag %d/%d   paso %d   %s", page + 1, npages > 0 ? npages : 1,
                    cursorStep_ % 16 + 1, nn.c_str());
        }
        // trk2als: en letra grande: el nombre en un ancho fijo (un pad del kit,
        // hasta 12 letras; una nota, 4) y luego velocity y largo, o la posición
        // como en Live (compás.tiempo.semicorchea). Así lo de la derecha no se
        // mueve con el nombre ni tapa los compases
        int nameW = kitInstr ? 12 : 4;
        std::string nm = noteName(cur >= 0 ? notes[cur].pitch : cursorPitch_);
        if ((int)nm.size() > nameW) nm = nm.substr(0, nameW);
        char rest[48];
        if (cur >= 0) {
            sprintf(rest, "V%d L%d", notes[cur].vel, notes[cur].len);
            if (notes[cur].tick) sprintf(rest + strlen(rest), " +%d", notes[cur].tick);
            if (notes[cur].rat > 1) sprintf(rest + strlen(rest), " x%d", notes[cur].rat);
        } else {
            sprintf(rest, "%d.%d.%d", cursorStep_ / 16 + 1, (cursorStep_ % 16) / 4 + 1, cursorStep_ % 4 + 1);
        }
        snprintf(info, sizeof(info), "%s %s", nm.c_str(), rest);
        {
            const int limit = 634 - 16 * 17 - 10;   // donde empiezan los compases
            DrawText(10, 36, nm.c_str(), fg, 1);
            int rx = 10 + 16 * (nameW + 1);
            if (rx + 16 * int(strlen(rest)) <= limit) DrawText(rx, 36, rest, fg, 1);
            else DrawText(rx, 40, rest, fg, 0);   // no cabe grande: chico
            int used = 10 + 16 * int(strlen(info));
            if (marking_ && markLevel_ >= 4) {   // trk2als: todo el clip, aunque no se vea
                const char *t = "TODO EL CLIP";
                int sx = 634 - 16 * 17 - 30 - 8 * int(strlen(t));   // (deja sitio al candado)
                if (sx > used + 8) DrawText(sx, 38, t, TrackColor(viewData_->songX_), 0);
            }
            (void)used; (void)scale; (void)root; (void)hi;   // (la escala ya no se escribe aquí)
        }
        drawPages(page, npages);
    }

    // la rejilla
    const int gw = 16 * STEP_W;
    buildRows();
    if ((int)rows_.size() < ROWS)
        FillRect(GRID_X, GRID_Y, gw, ROWS * ROW_H, bg);
    for (int r = 0; r < (int)rows_.size(); r++) {
        int pitch = rows_[r];
        int y = GRID_Y + r * RH;
        bool black = isBlack(pitch);
        bool in = InScale(scale, root, pitch);
        bool isRoot = scale > 0 && (pitch - root) % 12 == 0;
        // con escala: sus filas claras, las demás casi negras (como Live)
        int shade = scale > 0 ? (in ? 9 : 1) : (black ? 3 : 8);
        FillRect(GRID_X, y, gw, RH, Mix(bg, fg, GridPct(shade)));
        if ((scale > 0 ? isRoot : pitch % 12 == 0))
            FillRect(GRID_X, y + RH - 1, gw, 1, Mix(bg, fg, GridPct(22)));
        // teclado
        GUIColor key = black ? Mix(bg, fg, 22) : Mix(bg, fg, 70);
        if (scale > 0 && !in) key = Mix(bg, fg, black ? 10 : 25);
        if (isRoot) key = Mix(bg, hi, 75);
        if (pitch == cursorPitch_) key = fg;   // la del cursor, en blanco
        bool held = std::find(held_.begin(), held_.end(), pitch) != held_.end();
        if (held) {   // trk2als: la que estás tocando en el teclado MIDI, prendida (en verde: lo que suena)
            key = LinkGreen();
            FillRect(GRID_X, y, gw, RH, Mix(Mix(bg, fg, GridPct(shade)), key, 22));
        }
        FillRect(8, y + 1, GRID_X - 12, RH - 2, key, 2);
        if (kitInstr) {   // cada pad con su sample (los vacíos, apagados)
            std::string pn = kitInstr->PadName(pitch);
            if (pn.empty() && pitch != cursorPitch_) key = Mix(bg, fg, 12);
            FillRect(8, y + 1, GRID_X - 12, RH - 2, key, 2);
            if (!pn.empty()) {   // el nombre del pad, grande (completo arriba)
                std::string sn = ToLatin1(pn);
                int room = (GRID_X - 12) / 16;   // 3 letras
                if ((int)sn.size() > room) sn = sn.substr(0, room);
                DrawText(10, y + (RH - 16) / 2, FromLatin1(sn).c_str(), bg, 1);
            }
        } else {   // cada tecla dice qué nota es (en las negras, en claro)
            bool darkKey = black && pitch != cursorPitch_ && !isRoot;
            GUIColor tc = darkKey ? Mix(bg, fg, 75) : bg;
            if (scale > 0 && !in && pitch != cursorPitch_) tc = darkKey ? Mix(bg, fg, 40) : Mix(bg, fg, 8);
            // trk2als: los nombres de 4 letras (octavas bajo cero: "Bb-1") no
            // caben en la tecla con la letra grande: esos, con la chica
            std::string kn = noteName(pitch);
            if (kn.size() > 3) DrawText(10, y + (RH - 8) / 2, kn.c_str(), tc, 0);
            else DrawText(12, y + (RH - 16) / 2, kn.c_str(), tc, 1);
        }
    }
    for (int s = 0; s <= 16; s++) {
        GUIColor c = (s % 4 == 0) ? Mix(bg, fg, GridPct(28)) : Mix(bg, fg, GridPct(13));
        FillRect(GRID_X + s * STEP_W - (s == 16 ? 1 : 0), GRID_Y, 1, ROWS * ROW_H, c);
    }
    // más allá del final del clip
    int t = total();
    if (t < p0 + 16) {
        int from = t > p0 ? t - p0 : 0;
        FillRect(GRID_X + from * STEP_W, GRID_Y, (16 - from) * STEP_W, ROWS * ROW_H, bg);
    }

    // lo marcado
    if (marking_) {
        int s0, s1, q0, q1;
        selRect(s0, s1, q0, q1);
        int a = std::max(s0, p0), b = std::min(s1, p0 + 15);
        int r0 = -1, r1 = -2;
        for (int r = 0; r < (int)rows_.size(); r++) {
            if (rows_[r] <= q1 && rows_[r] >= q0) {
                if (r0 < 0) r0 = r;
                r1 = r;
            }
        }
        if (a <= b && r0 <= r1) {
            int x = GRID_X + (a - p0) * STEP_W, y = GRID_Y + r0 * RH;
            int w = (b - a + 1) * STEP_W, h = (r1 - r0 + 1) * RH;
            FillRect(x, y, w, h, Mix(bg, hi, 22));
            FrameRect(x, y, w, h, hi, 2, 2);
        }
    }

    // las notas
    for (size_t i = 0; i < notes.size(); i++) {
        const Note &n = notes[i];
        int s0 = n.start - p0, s1 = n.start + n.len - p0;
        if (s1 <= 0 || s0 >= 16) continue;
        if (s0 < 0) s0 = 0;
        if (s1 > 16) s1 = 16;
        GUIColor c = Mix(bg, hi2, 35 + 65 * n.vel / 127);
        int r = rowOf(n.pitch);
        if (r < 0) {        // fuera de la vista: una rayita en el borde
            int y = n.pitch > topPitch_ ? GRID_Y - 3 : GRID_Y + ROWS * ROW_H + 1;
            FillRect(GRID_X + s0 * STEP_W + 2, y, (s1 - s0) * STEP_W - 4, 2, c);
            continue;
        }
        int x = GRID_X + s0 * STEP_W + 1, y = GRID_Y + r * RH + 1;
        int w = (s1 - s0) * STEP_W - 2;
        if (n.tick > 0) {   // nudge: la nota entera un poco después
            int off = n.tick * STEP_W / 24;
            if (n.start >= p0) x += off;
            else w += off;
            if (x + w > GRID_X + 16 * STEP_W) w = GRID_X + 16 * STEP_W - x;
            if (w < 3) w = 3;
        }
        // trk2als: grabada más corta que su paso: la barrita, lo que dura
        if (n.cut > 0 && n.start + n.len - 1 < p0 + 16) {
            w -= n.cut * STEP_W / 24;
            if (w < 3) w = 3;
        }
        if (n.rat > 1) {   // subdividida: n golpecitos (con rampa, de distinta altura)
            int span = w + 2;
            for (int k = 0; k < n.rat; k++) {
                int a = x + span * k / n.rat, b = x + span * (k + 1) / n.rat - 2;
                if (b - a < 2) b = a + 2;
                float f = 1.0f, amt = 0.2f * abs(n.ramp);
                if (n.ramp > 0) f = 1 - amt * (n.rat - 1 - k) / (n.rat - 1);
                if (n.ramp < 0) f = 1 - amt * k / (n.rat - 1);
                int h = int((RH - 2) * f);
                if (h < 3) h = 3;
                FillRect(a, y + (RH - 2) - h, b - a, h, c, 2);
                if (Outline()) FrameRect(a, y + (RH - 2) - h, b - a, h, fg, 2, 1);   // (tema con borde: cada golpecito)
            }
        } else if (!n.off) {
            FillRect(x, y, w, RH - 2, picked(n) ? Mix(c, fg, 70) : c, 3);   // (las marcadas en el Mikro: claras)
            if (Outline()) FrameRect(x, y, w, RH - 2, fg, 3, 1);   // trk2als: tema con borde de tinta
        }
        if (picked(n)) FrameRect(x - 2, y - 2, w + 4, RH + 2, Mix(bg, fg, 80), 3, 1);
        if (n.off) {   // desactivada: solo el contorno
            if (n.rat > 1) FillRect(x, y, w, RH - 2, Mix(bg, fg, GridPct(8)), 3);
            FrameRect(x, y, w, RH - 2, c, 3, 2);
        } else if (n.start >= p0) FillRect(x, y, 3, RH - 2, Mix(c, fg, 40), 1);   // dónde empieza
        if ((int)i == cur && !surfNoCursor_) FrameRect(x - 1, y - 1, w + 2, RH, fg, 3, 2);
    }

    // trk2als: la silueta de lo que se capturaría ahora (como en Note): solo
    // el contorno, donde va a quedar. B la borra para intentar de nuevo
    {
        std::vector<ClipNote> ghost;
        MidiCapture::Preview(viewData_, viewData_->currentChain_, ghost);
        ghostCount_ = int(ghost.size());
        for (size_t i = 0; i < ghost.size(); i++) {
            const ClipNote &n = ghost[i];
            int s0 = n.start - p0, s1 = n.start + n.len - p0;
            if (s1 <= 0 || s0 >= 16) continue;
            if (s0 < 0) s0 = 0;
            if (s1 > 16) s1 = 16;
            int r = rowOf(n.pitch);
            if (r < 0) continue;
            int x = GRID_X + s0 * STEP_W + 1 + (n.start >= p0 ? n.tick * STEP_W / 24 : 0);
            int y = GRID_Y + r * RH + 1;
            int w = (s1 - s0) * STEP_W - 2;
            if (n.cut > 0 && n.start + n.len - 1 < p0 + 16) w -= n.cut * STEP_W / 24;   // (lo que dura)
            if (x + w > GRID_X + 16 * STEP_W) w = GRID_X + 16 * STEP_W - x;
            if (w < 4) w = 4;
            FrameRect(x, y, w, RH - 2, Mix(bg, fg, 75), 3, 2);
        }
    }

    // lo que se va a pegar (Select + A sostenido)
    if (pasting_) {
        std::vector<Note> add;
        int dropped;
        pastePreview(add, dropped);
        for (size_t k = 0; k < add.size(); k++) {
            const Note &n = add[k];
            int r = rowOf(n.pitch);
            int s0 = n.start - p0, s1 = std::min(16, n.start + n.len - p0);
            if (r < 0 || s0 < 0 || s0 >= 16) continue;
            int x = GRID_X + s0 * STEP_W + 1, y = GRID_Y + r * RH + 1;
            int w = (s1 - s0) * STEP_W - 2;
            FillRect(x, y, w, RH - 2, Mix(bg, hi, 35), 3);
            FrameRect(x - 1, y - 1, w + 2, RH, hi, 3, 1);
        }
    }

    // el cursor: una nota fantasma
    if (!pasting_ && !surfNoCursor_ && (cur < 0 || notes[cur].pitch != cursorPitch_) && rowOf(cursorPitch_) >= 0) {
        int r = rowOf(cursorPitch_);
        int x = GRID_X + (cursorStep_ - p0) * STEP_W + 1, y = GRID_Y + r * RH + 1;
        FillRect(x, y, STEP_W - 2, RH - 2, Mix(bg, fg, 30), 3);
        FrameRect(x - 1, y - 1, STEP_W, RH, fg, 3, 1);
    }

    // el cabezal
    if (playStep_ >= p0 && playStep_ < p0 + 16) {
        FillRect(GRID_X + (playStep_ - p0) * STEP_W, GRID_Y - 2, 2, ROWS * ROW_H + 4, play);
    }

    // carril de velocity
    FillRect(GRID_X, VEL_Y, gw, VEL_H, Mix(bg, fg, GridPct(5)), 4);
    DrawText(6, VEL_Y + VEL_H / 2 - 8, "vel", dim, 1);
    // en un acorde las barras se apilan: la más alta atrás, la del cursor encima
    for (int pass = 0; pass < 2; pass++) {
        for (int lvl = 127; lvl >= 0; lvl--) {
            for (size_t i = 0; i < notes.size(); i++) {
                const Note &n = notes[i];
                if (n.vel != lvl && pass == 0) continue;
                if (pass == 1 && ((int)i != cur || lvl != 0)) continue;
                if (pass == 0 && (int)i == cur) continue;
                int s = n.start - p0;
                if (s < 0 || s >= 16) continue;
                int h = (VEL_H - 8) * n.vel / 127;
                if (h < 2) h = 2;
                GUIColor c = ((int)i == cur) ? hi2 : Mix(bg, hi, 40 + 60 * n.vel / 127);
                if (n.off) FrameRect(GRID_X + s * STEP_W + 10, VEL_Y + VEL_H - 4 - h, STEP_W - 20, h, c, 2, 2);
                else FillRect(GRID_X + s * STEP_W + 10, VEL_Y + VEL_H - 4 - h, STEP_W - 20, h, c, 2);
            }
        }
    }

    View::EnableNotification();   // el aviso, abajo
    if (marking_)
        drawHelpBar("flechas:marcar;B:copiar;B+A:cortar;A+<>:mover;SEL+A:duplicar;A:salir");
    else
        drawHelpBar(pasting_ ? "suelta A:pegar;flechas:acomodar;B:cancelar"
                             : "A:nota (suena al ponerla o moverla);X:largo/vel;R2+flechas:a la siguiente nota;B+A:cortar;SEL+A:pegar;SEL,B:marcar (más B: pasos, compás, todo);B+SEL:desactivar la nota;B+<>:de compás en compás;B+v:candado en este compás;B+^:quitar el candado;B+L/R:el loop a mano;START:tocar / parar la sesión;SEL+L/R:deshacer / rehacer;SEL+<>:otra pantalla");
}

void ClipView::OnPlayerUpdate(PlayerEventType, unsigned int) {
    if (HasModal()) return;
    Player *player = Player::GetInstance();
    int ch = viewData_->songX_;
    int step = -1;
    if (audio()) {   // trk2als: el loop de audio: el paso del archivo
        if (player->IsRunning() && viewData_->currentPlayChain_[ch] == (viewData_->currentInstrument_ & 0xFF)) {
            int tp = player->ClipTickPos(ch);
            if (tp >= 0) step = tp / CLIP_TICKS;
        }
    } else if (player->IsRunning() && viewData_->playMode_ != PM_AUDITION &&
        viewData_->currentPlayChain_[ch] == viewData_->currentChain_) {
        step = viewData_->chainPlayPos_[ch] * 16 + viewData_->phrasePlayPos_[ch];
    }
    if (step != playStep_) {
        if (playStep_ < 0 && step >= 0) curveNoFollow_ = false;   // play: vuelve a seguir
        playStep_ = step;
        // trk2als: follow (como en Live): la página sigue a lo que suena; si
        // te vas a otra página, se pausa hasta que vuelves a la que suena
        Variable *fv = viewData_->project_->FindVariable(VAR_FOLLOW);
        // (en la curva también, salvo con un nodo agarrado o marcando)
        if (curveOn() && (curveGrab_ || curveMarking_ || curvePasting_)) curveNoFollow_ = true;
        bool curveBusy = curveOn() && curveNoFollow_;
        if (step >= 0 && fv && fv->GetBool() && !marking_ && !pasting_ && !curveBusy) {
            int pp = step / 16, cp = cursorStep_ / 16;
            if (cp == pp) followPage_ = pp;
            else if (cp == followPage_) {
                cursorStep_ += (pp - cp) * 16;
                if (cursorStep_ >= total()) cursorStep_ = total() - 1;
                followPage_ = pp;
                if (curveOn()) { curveSel_ = -1; curveStand_ = false; }   // (la mira no brinca: se queda a su altura)
            }
        }
        // trk2als: el cabezal se dibuja a lo más ~12 veces por segundo (lo que
        // falte lo pone AnimationUpdate): a tempos rápidos redibujaba en cada
        // paso y la pantalla se llevaba medio núcleo
        unsigned long now = System::GetInstance()->GetClock();
        if (now - playDrawnAt_ >= 80) { playDrawnAt_ = now; playDrawPending_ = false; DrawView(); }
        else playDrawPending_ = true;
    } else {
        refreshTopBar();
    }
}


// los compases, arriba a la derecha (14 x 11): el que se ve, claro; el que
// suena, con marco; la llave del loop debajo
void ClipView::drawPages(int page, int npages) {
    GUIColor bg = ColorOf(CD_BACKGROUND);
    GUIColor fg = ColorOf(CD_NORMAL);
    // trk2als: el clip lleva el color de su pista (notas, compases, marca, curva)
    GUIColor hi2 = TrackColor(viewData_->songX_);
    GUIColor hi = Mix(ColorOf(CD_BACKGROUND), hi2, 85);
    GUIColor play = ColorOf(CD_PLAY);
    int loopS = 0, loopE = 0;
    bool hasLoop = loopOf(loopS, loopE);
    bool locked = hasLoop;   // (el candadito: en MIDI, cualquier loop; en audio, solo el candado)
    if (audio()) { SampleInstrument *ai = audioInstr(); locked = ai && ai->LockBar() >= 0; }
    int first = (page >= 16) ? page - 15 : 0;   // (más de 16 compases: los que rodean al que se ve)
    // trk2als: más grandes (14 x 11): el que se ve, claro; el que suena,
    // con marco; la llave del loop debajo
    const int CW = 17;
    int bx = 634 - 16 * CW;
    // trk2als: los compases que entran en lo marcado, con un marco del color
    // de la marca: se ve que entra lo que no está en pantalla
    int ma = 1, mb = 0;
    if (marking_ && npages > 0) {
        int s0, s1, q0, q1;
        selRect(s0, s1, q0, q1);
        ma = std::max(0, s0 / 16);
        mb = std::min(npages - 1, s1 / 16);
    }
    if (locked && npages > 0) {   // trk2als: el candadito: el clip no suena entero
        int lx = bx - 20;
        FrameRect(lx + 2, 32, 8, 10, hi2, 2, 3);   // el arco
        FillRect(lx, 38, 12, 9, hi2, 2);           // el cuerpo
        FillRect(lx + 5, 41, 2, 3, bg);            // el ojo
    }
    for (int k = 0; k < 16; k++) {
        int x = bx + k * CW;
        int i = first + k;
        if (i < npages) {
            bool playing = playStep_ >= 0 && playStep_ / 16 == i;
            bool inLoop = !hasLoop || (i >= loopS && i <= loopE);
            GUIColor c = (i == page) ? hi2 : Mix(bg, fg, inLoop ? 45 : 12);
            if (hasLoop && inLoop) FillRect(x - 2, 49, CW, 3, hi);   // la llave del loop
            FillRect(x, 35, 14, 11, c, 2);
            if (i >= ma && i <= mb && !playing) FrameRect(x - 2, 33, 18, 15, hi2, 3, 2);
            if (playing) FrameRect(x - 2, 33, 18, 15, play, 3, 2);
        } else {
            FillRect(x + 5, 39, 3, 3, Mix(bg, fg, 20));
        }
    }
}

/************************************************************
 trk2als: la curva de un parámetro en el clip (A + L desde el
 instrumento). Las notas se ven de fondo; aquí se edita la lane.
 ************************************************************/

bool ClipView::curveOn() {
    return viewData_->curveID_ != 0 && viewData_->curveInstr_ >= 0 && pages() > 0;
}

// el valor del parámetro en el instrumento (lo que suena sin curva)
int ClipView::curveInstrValue() {
    {   // trk2als: lo de la pista (FX y envíos): lo que tiene el Mixer
        int fs, fp, ch = viewData_->songX_;
        unsigned int id = viewData_->curveID_;
        if (ch >= 0 && ch < SONG_CHANNEL_COUNT) {
            if (InsertFx::IsParamId(id, fs, fp)) return Mixer::GetInstance()->GetFxPar(ch, fs, fp);
            if (id == (unsigned int)SIP_P_SEND0 || id == (unsigned int)SIP_P_SEND1) return Mixer::GetInstance()->GetSend(id == (unsigned int)SIP_P_SEND1 ? 1 : 0, ch);
            if (id == (unsigned int)SIP_P_VOL) return Mixer::GetInstance()->GetChannelVolume(ch);
        }
    }
    I_Instrument *in = viewData_->project_->GetInstrumentBank()->GetInstrument(viewData_->curveInstr_);
    Variable *v = in ? in->FindVariable(viewData_->curveID_) : 0;
    return v ? v->GetInt() : viewData_->curveMin_;
}

static const double CURVE_TIME_K = 10.0;   // ms: hasta ~10 ms casi lineal, luego logarítmico

double ClipView::curveNorm(int v) {
    ViewData *d = viewData_;
    double lo = d->curveMin_, hi = d->curveMax_;
    if (hi <= lo) return 0;
    if (v < lo) v = int(lo);
    if (v > hi) v = int(hi);
    if (d->curveLog_ && lo > 0) return (log(double(v)) - log(lo)) / (log(hi) - log(lo));
    if (d->curveTime_) return log1p((v - lo) / CURVE_TIME_K) / log1p((hi - lo) / CURVE_TIME_K);
    return (v - lo) / (hi - lo);
}

void ClipView::curveText(int v, char *buf, int size, bool shortForm) {
    ViewData *d = viewData_;
    {   // trk2als: una perilla de FX: como en su caja ("LP 35%", "1.2kHz"...)
        int fs, fp, ch = d->songX_;
        if (ch >= 0 && ch < SONG_CHANNEL_COUNT && InsertFx::IsParamId(d->curveID_, fs, fp)) {
            int t = Mixer::GetInstance()->GetFxType(ch, fs);
            if (t != InsertFx::NONE) { InsertFx::ParamText(t, fp, v, buf, size); return; }
        }
    }
    if (d->curveLog_) {   // Hz
        if (v >= 10000) snprintf(buf, size, shortForm ? "%dk" : "%dkHz", (v + 500) / 1000);
        else if (v >= 1000) snprintf(buf, size, shortForm ? "%d.%dk" : "%d.%dkHz", v / 1000, ((v % 1000) + 50) / 100 > 9 ? 9 : ((v % 1000) + 50) / 100);
        else snprintf(buf, size, shortForm ? "%d" : "%dHz", v);
        return;
    }
    int iv = v + d->curveDisp_;
    if (d->curveList_) {   // "LP" / "BP" / "HP"
        const char *nm = (v >= 0 && v < d->curveListN_ && d->curveList_[v]) ? d->curveList_[v] : "?";
        snprintf(buf, size, "%s", nm);
        return;
    }
    snprintf(buf, size, d->curveFmt_, iv, iv);
}

// un paso del parámetro, como en el instrumento (la frecuencia, en semitonos)
// un toque: 1/48 de la altura (L / R: 1/8); sostenido, acelera
int ClipView::curveNudge(int v, int dir, bool big) {
    ViewData *d = viewData_;
    double n = curveNorm(v) + dir * (big ? 1.0 / 8 : curveAccel_ / 48.0);
    int r = curveDenorm(n);
    if (r == v) r += dir * (d->curveLog_ ? 1 : (d->curveStep_ > 0 ? d->curveStep_ : 1));
    if (r < d->curveMin_) r = d->curveMin_;
    if (r > d->curveMax_) r = d->curveMax_;
    return r;
}

// el nodo (punto de la lane) que cae en ese paso; -1 si no hay
int ClipView::curveNodeAt(int step) {
    AutoLane *l = clip().FindLane(viewData_->curveID_, -1);
    if (!l) return -1;
    // el que se eligió con Y + ← → (puede haber dos en el mismo paso)
    if (curveSel_ >= 0 && curveSel_ < (int)l->points.size() && l->points[curveSel_].pos / CLIP_TICKS == step)
        return curveSel_;
    for (size_t k = 0; k < l->points.size(); k++)
        if (l->points[k].pos / CLIP_TICKS == step) return int(k);
    return -1;
}

// el punto del cursor arranca donde suena la curva (o el instrumento)
void ClipView::curveSyncCursor() {
    AutoLane *l = clip().FindLane(viewData_->curveID_, -1);
    int v = curveInstrValue();
    if (l && !l->points.empty()) l->ValueAt(cursorStep_ * CLIP_TICKS, v);
    curveVal_ = v;
}

// A: un nodo donde está el punto (o se agarra el que ya está en ese paso)
void ClipView::curvePutNode() {
    Clip &c = clip();
    unsigned int id = viewData_->curveID_;
    int k = curveNodeAt(cursorStep_);
    if (k >= 0) {   // ya hay: se agarra (A + flechas lo mueve)
        curveVal_ = c.FindLane(id, -1)->points[k].value;
        curveGrab_ = true;
        return;
    }
    AutoLane *old = c.FindLane(id, -1);
    bool empty = !old || old->points.empty();
    AutoLane &lane = c.GetLane(id, -1);
    // la primera: lo de antes sigue en el valor del instrumento y sube o
    // baja en rampa hasta el nodo (como la línea de Live)
    // de lista (tipo de filtro): en escalón, una rampa no tiene sentido
    bool ramp = viewData_->curveListN_ == 0;
    if (empty && cursorStep_ > 0) lane.points.push_back(AutoPoint(0, curveInstrValue(), ramp));
    lane.points.push_back(AutoPoint(cursorStep_ * CLIP_TICKS, curveVal_, ramp));
    lane.Sort();
    curveSel_ = -1;
    for (size_t j = 0; j < lane.points.size(); j++)
        if (lane.points[j].pos == cursorStep_ * CLIP_TICKS) { curveSel_ = int(j); break; }
    curveGrab_ = true;
}

// A sostenido + flechas: mover el nodo agarrado
void ClipView::curveMoveNode(int dt, int dv, bool big) {
    curveNoFollow_ = true;   // se movió un nodo: ya no sigue
    Clip &c = clip();
    AutoLane *l = c.FindLane(viewData_->curveID_, -1);
    int k = curveNodeAt(cursorStep_);
    if (!l || k < 0) return;
    AutoPoint p = l->points[k];
    if (dt) {
        int n = dt * (curveAccel_ < 6 ? curveAccel_ : 6);   // sostenido, de a más pasos
        int ns = cursorStep_ + n;
        if (ns < 0) ns = 0;
        if (ns >= c.Steps()) ns = c.Steps() - 1;
        // si justo ahí ya hay otro, lo brinca: cae en el siguiente paso libre
        // (y si no hay hacia allá, en el libre más cercano de regreso)
        int dir = dt > 0 ? 1 : -1;
        int found = -1;
        for (int pass = 0; pass < 2 && found < 0; pass++) {
            int d2 = pass ? -dir : dir;
            for (int q = ns; q >= 0 && q < c.Steps() && q != cursorStep_; q += d2) {
                bool busy = false;
                for (size_t j = 0; j < l->points.size(); j++)
                    if ((int)j != k && l->points[j].pos / CLIP_TICKS == q) { busy = true; break; }
                if (!busy) { found = q; break; }
            }
        }
        if (found >= 0) {
            p.pos = found * CLIP_TICKS;   // queda en la rejilla
            cursorStep_ = found;
        }
    }
    if (dv) {   // A + ↑ ↓: de a 1/24 de la altura (sostenido, acelera)
        int r = curveDenorm(curveNorm(p.value) + dv * curveAccel_ / 24.0);
        if (r == p.value) r = curveNudge(p.value, dv, false);
        p.value = r;
    }
    l->points.erase(l->points.begin() + k);
    l->points.push_back(p);
    l->Sort();
    curveSel_ = -1;
    for (size_t j = 0; j < l->points.size(); j++)   // sigue siendo el elegido
        if (l->points[j].pos == p.pos) { curveSel_ = int(j); break; }
    curveVal_ = p.value;
    char vb[24];
    curveText(p.value, vb, sizeof(vb), false);
    message(vb);
}

// lo marcado: de qué paso a qué paso
void ClipView::curveRange(int &s0, int &s1) {
    s0 = std::min(curveAnchor_, cursorStep_);
    s1 = std::max(curveAnchor_, cursorStep_);
}

// el valor de la curva y si ahí va en rampa (sin curva: el del instrumento)
static void laneAt(AutoLane *l, int pos, int base, int &v, bool &ramp) {
    v = base;
    ramp = false;
    if (!l || l->points.empty()) return;
    l->ValueAt(pos, v);
    for (size_t k = 0; k < l->points.size() && l->points[k].pos <= pos; k++) ramp = l->points[k].ramp;
}

// B (copiar) o B + A (cortar) lo marcado, o el nodo del cursor. Lo copiado
// guarda la forma tal cual: el valor al empezar y al terminar el tramo
void ClipView::curveCopy(bool cut) {
    Clip &c = clip();
    unsigned int id = viewData_->curveID_;
    AutoLane *l = c.FindLane(id, -1);
    bool range = curveMarking_;
    int s0 = cursorStep_, s1 = cursorStep_;
    if (range) curveRange(s0, s1);
    int from = s0 * CLIP_TICKS, to = (s1 + 1) * CLIP_TICKS;
    int base = curveInstrValue();
    curveMarking_ = false;
    if (!range) {   // sin marca: el nodo del cursor
        int k = curveNodeAt(cursorStep_);
        if (!l || k < 0) { message(cut ? "Nada que borrar" : "Nada que copiar"); return; }
        curveClip_.clear();
        curveClip_.push_back(AutoPoint(l->points[k].pos - from, l->points[k].value, l->points[k].ramp, l->points[k].inv));
        curveClipLen_ = 1;
        if (cut) {
            curveSel_ = -1;
            l->points.erase(l->points.begin() + k);
            if (l->points.empty()) c.RemoveLane(id, -1);
        }
        message(cut ? "Nodo borrado" : "Nodo copiado");
        return;
    }
    if (!l || l->points.empty()) { message("Nada que copiar"); return; }
    curveClip_.clear();
    curveClipLen_ = s1 - s0 + 1;
    int v;
    bool r;
    laneAt(l, from, base, v, r);
    curveClip_.push_back(AutoPoint(0, v, r));   // cómo empieza
    for (size_t k = 0; k < l->points.size(); k++) {
        const AutoPoint &p = l->points[k];
        if (p.pos > from && p.pos < to) curveClip_.push_back(AutoPoint(p.pos - from, p.value, p.ramp, p.inv));
    }
    laneAt(l, to - 1, base, v, r);
    curveClip_.push_back(AutoPoint(to - 1 - from, v, false));   // cómo termina
    if (cut) curveClear(from, to);
    message(cut ? "Tramo borrado (copiado)" : "Copiado: suelta en otro lado con SEL + A");
}

// quita la curva de ese tramo: lo de antes se queda en su valor hasta el
// final del tramo y lo de después sigue como estaba
// Y sola con algo marcado: lo grabado o capturado (muchos escalones chicos)
// se queda con los nodos justos para dibujar la misma forma, en rampas.
// Douglas-Peucker sobre lo que suena, midiendo el error en la altura de la
// pantalla (en Hz y en ms también, por su escala)
struct SimpV { int pos, val; SimpV(int p, int v) : pos(p), val(v) {} };

void ClipView::curveSimplify() {
    Clip &c = clip();
    AutoLane *l = c.FindLane(viewData_->curveID_, -1);
    if (!l || l->points.size() < 3) { message("Nada que simplificar"); return; }
    int s0, s1;
    curveRange(s0, s1);
    int a = s0 * CLIP_TICKS, b = (s1 + 1) * CLIP_TICKS - 1;
    int total = c.Steps() * CLIP_TICKS;
    std::vector<AutoPoint> &p = l->points;
    int n = (int)p.size();
    int i0 = -1, i1 = -1;
    for (int k = 0; k < n; k++)
        if (p[k].pos >= a && p[k].pos <= b) { if (i0 < 0) i0 = k; i1 = k; }
    if (i0 < 0 || i1 - i0 < 2) { message("Nada que simplificar"); return; }
    size_t before = p.size();
    // de lista (tipo de filtro): sin rampas; solo se quitan los repetidos
    if (viewData_->curveListN_ > 0) {
        std::vector<AutoPoint> out;
        for (int k = 0; k < n; k++) {
            if (k > i0 && k <= i1 && !out.empty() && out.back().value == p[k].value && !p[k].inv && !out.back().inv) continue;
            out.push_back(p[k]);
        }
        p = out;
    } else {
        // los vértices de lo que suena: cada escalón es (inicio, valor) y
        // (justo antes del siguiente, valor)
        std::vector<SimpV> vs;
        for (int k = i0; k <= i1; k++) {
            int val = (p[k].inv && k + 1 < n) ? p[k + 1].value : p[k].value;
            vs.push_back(SimpV(p[k].pos, val));
            if (!p[k].ramp) {
                int next = k + 1 < n ? p[k + 1].pos : total;
                int end = std::min(next - 1, b);
                if (k == i1 && next > b + 1) end = std::min(next - 1, total - 1);
                if (end > p[k].pos) vs.push_back(SimpV(end, val));
            }
        }
        bool lastRamp = p[i1].ramp;   // si el último iba en rampa hacia afuera, sigue así
        int m = (int)vs.size();
        std::vector<bool> keep(m, false);
        keep[0] = keep[m - 1] = true;
        const double TOL = 0.012;
        std::vector<std::pair<int, int> > st;
        st.push_back(std::make_pair(0, m - 1));
        while (!st.empty()) {
            int x0 = st.back().first, x1 = st.back().second;
            st.pop_back();
            if (x1 - x0 < 2) continue;
            double worst = -1;
            int wi = -1;
            for (int j = x0 + 1; j < x1; j++) {
                double t = vs[x1].pos == vs[x0].pos ? 0 : double(vs[j].pos - vs[x0].pos) / (vs[x1].pos - vs[x0].pos);
                double lv = vs[x0].val + (vs[x1].val - vs[x0].val) * t;   // la rampa va pareja en el valor
                double e = fabs(curveNorm(vs[j].val) - curveNorm(int(lv + (lv < 0 ? -0.5 : 0.5))));
                if (e > worst) { worst = e; wi = j; }
            }
            if (worst > TOL) {
                keep[wi] = true;
                st.push_back(std::make_pair(x0, wi));
                st.push_back(std::make_pair(wi, x1));
            }
        }
        std::vector<AutoPoint> out;
        for (int k = 0; k < i0; k++) out.push_back(p[k]);
        int lastKept = -1;
        for (int j = 0; j < m; j++) {
            if (!keep[j]) continue;
            if (lastKept >= 0 && vs[j].pos == vs[lastKept].pos) { out.back().value = vs[j].val; continue; }
            out.push_back(AutoPoint(vs[j].pos, vs[j].val, true));
            lastKept = j;
        }
        // el último: escalón si era el final de un escalón (o de lo que
        // seguía igual), rampa si la de antes seguía hacia afuera
        if (!out.empty()) out.back().ramp = (vs[lastKept].pos == p[i1].pos) ? lastRamp : false;
        for (int k = i1 + 1; k < n; k++) out.push_back(p[k]);
        // rampas planas = escalones (lo mismo, más simple de editar)
        for (size_t k = 0; k + 1 < out.size(); k++)
            if (out[k].ramp && out[k].value == out[k + 1].value) out[k].ramp = false;
        p = out;
        l->Sort();
    }
    curveSel_ = -1;
    char m[48];
    snprintf(m, sizeof(m), "Simplificada: %d nodos -> %d", (int)before, (int)p.size());
    message(m);
}

void ClipView::curveClear(int from, int to) {
    curveSel_ = -1;
    Clip &c = clip();
    unsigned int id = viewData_->curveID_;
    AutoLane *l = c.FindLane(id, -1);
    if (!l) return;
    int base = curveInstrValue();
    int vb, va;
    bool rb, ra;
    laneAt(l, from - 1, base, vb, rb);
    laneAt(l, to, base, va, ra);
    int end = c.Steps() * CLIP_TICKS;
    bool before = false, after = false;
    for (size_t k = 0; k < l->points.size(); k++) {
        if (l->points[k].pos < from) before = true;
        if (l->points[k].pos >= to) after = true;
    }
    for (size_t k = 0; k < l->points.size();) {
        if (l->points[k].pos >= from && l->points[k].pos < to) l->points.erase(l->points.begin() + k);
        else k++;
    }
    if (from > 0 && before) l->points.push_back(AutoPoint(from - 1, vb, false));   // plano en el hueco
    if (to < end && after) l->points.push_back(AutoPoint(to, va, ra));
    l->Sort();
    if (l->points.empty()) c.RemoveLane(id, -1);
}

// pega lo copiado desde el cursor, tal cual: lo de antes se corta ahí y lo de
// después sigue como estaba
void ClipView::curvePaste() {
    if (curveClip_.empty()) { message("Nada que pegar"); return; }
    curveWrite(curveClip_, cursorStep_ * CLIP_TICKS, curveClipLen_ * CLIP_TICKS);
    message("Pegado");
}

// escribe un tramo (puntos desde 0) en from..from+len, tal cual: lo de antes
// se corta ahí y lo de después sigue como estaba
void ClipView::curveWrite(const std::vector<AutoPoint> &seg, int from, int len) {
    curveSel_ = -1;
    Clip &c = clip();
    unsigned int id = viewData_->curveID_;
    int to = from + len;
    int end = c.Steps() * CLIP_TICKS;
    if (to > end) to = end;
    int base = curveInstrValue();
    AutoLane *old = c.FindLane(id, -1);
    int vb, va;
    bool rb, ra;
    laneAt(old, from - 1, base, vb, rb);
    laneAt(old, to, base, va, ra);
    bool had = old && !old->points.empty();
    AutoLane &l = c.GetLane(id, -1);
    for (size_t k = 0; k < l.points.size();) {
        if (l.points[k].pos >= from && l.points[k].pos < to) l.points.erase(l.points.begin() + k);
        else k++;
    }
    if (from > 0 && had && rb) l.points.push_back(AutoPoint(from - 1, vb, false));   // lo de antes (en rampa), hasta ahí
    if (from > 0 && !had) l.points.push_back(AutoPoint(from - 1, base, false));       // sin curva: el instrumento hasta ahí
    bool cutShort = false;
    for (size_t k = 0; k < seg.size(); k++) {
        int p = from + seg[k].pos;
        if (p >= to) { cutShort = true; continue; }
        l.points.push_back(AutoPoint(p, seg[k].value, seg[k].ramp, seg[k].inv));
    }
    if (cutShort && to - 1 > from) {   // no cupo entero: su forma hasta el final del clip
        AutoLane g;
        g.points = seg;
        int gv;
        g.ValueAt(to - 1 - from, gv);
        l.points.push_back(AutoPoint(to - 1, gv, false));
    }
    if (to < end) l.points.push_back(AutoPoint(to, had ? va : base, had ? ra : false));   // y sigue como estaba
    l.Sort();
}

// el tramo marcado como puntos desde 0 (con cómo empieza y cómo termina)
bool ClipView::curveTake(int from, int to, std::vector<AutoPoint> &seg) {
    AutoLane *l = clip().FindLane(viewData_->curveID_, -1);
    if (!l || l->points.empty()) return false;
    int base = curveInstrValue();
    int v;
    bool r;
    seg.clear();
    laneAt(l, from, base, v, r);
    seg.push_back(AutoPoint(0, v, r));
    for (size_t k = 0; k < l->points.size(); k++) {
        const AutoPoint &p = l->points[k];
        if (p.pos > from && p.pos < to) seg.push_back(AutoPoint(p.pos - from, p.value, p.ramp, p.inv));
    }
    laneAt(l, to - 1, base, v, r);
    if (to - 1 - from > 0) seg.push_back(AutoPoint(to - 1 - from, v, false));
    return true;
}

// de 0..1 (como se dibuja) al valor
int ClipView::curveDenorm(double n) {
    ViewData *d = viewData_;
    if (n < 0) n = 0;
    if (n > 1) n = 1;
    if (d->curveLog_ && d->curveMin_ > 0)
        return int(exp(log(double(d->curveMin_)) + n * (log(double(d->curveMax_)) - log(double(d->curveMin_)))) + 0.5);
    if (d->curveTime_ && d->curveMax_ > d->curveMin_) {
        double v = d->curveMin_ + CURVE_TIME_K * expm1(n * log1p((d->curveMax_ - d->curveMin_) / CURVE_TIME_K));
        int r = int(v + 0.5);
        if (d->curveStep_ > 1) r = (r + d->curveStep_ / 2) / d->curveStep_ * d->curveStep_;   // al paso de la perilla
        return r < d->curveMin_ ? d->curveMin_ : (r > d->curveMax_ ? d->curveMax_ : r);
    }
    double v = d->curveMin_ + n * (d->curveMax_ - d->curveMin_);
    return int(v < 0 ? v - 0.5 : v + 0.5);
}

// Select, B, A: lo marcado otra vez, justo después (la marca pasa a la copia)
void ClipView::curveDuplicate() {
    int s0, s1;
    curveRange(s0, s1);
    int n = s1 - s0 + 1;
    if (s1 + 1 >= pages() * 16) { message("No cabe: agrega un compás"); return; }
    std::vector<AutoPoint> seg;
    if (!curveTake(s0 * CLIP_TICKS, (s1 + 1) * CLIP_TICKS, seg)) { message("Nada marcado con curva"); return; }
    curveWrite(seg, (s1 + 1) * CLIP_TICKS, n * CLIP_TICKS);
    curveAnchor_ = s1 + 1;
    cursorStep_ = std::min(s1 + n, pages() * 16 - 1);
    message("Duplicado");
}

// lo marcado, como con las notas: A + flechas lo mueve; X + ↑ ↓ lo hace más
// alto o más plano y X + ← → más ancho o angosto (como el largo de una
// nota); Y + ← → lo inclina (como la rampa de velocity)
enum { CT_MOVE_T, CT_MOVE_V, CT_HEIGHT, CT_WIDTH, CT_TILT };
void ClipView::curveTransform(int mode, int d) {
    int s0, s1;
    curveRange(s0, s1);
    int from = s0 * CLIP_TICKS, len = (s1 - s0 + 1) * CLIP_TICKS;
    int steps = pages() * 16;
    std::vector<AutoPoint> seg;
    if (!curveTake(from, from + len, seg)) { message("Nada marcado con curva"); return; }
    if (mode == CT_MOVE_T) {
        int ns0 = s0 + d;
        if (ns0 < 0 || s1 + d >= steps) return;
        // el hueco que deja: lo de antes sigue plano; luego se escribe en su lugar nuevo
        curveClear(from, from + len);
        curveWrite(seg, ns0 * CLIP_TICKS, len);
        curveAnchor_ += d;
        cursorStep_ += d;
        char b[24];
        snprintf(b, sizeof(b), "%d.%d.%d", ns0 / 16 + 1, (ns0 % 16) / 4 + 1, ns0 % 4 + 1);
        message(b);
        return;
    }
    if (mode == CT_WIDTH) {
        int nlenSteps = (s1 - s0 + 1) + d;
        if (nlenSteps < 1 || s0 + nlenSteps > steps) return;
        int nlen = nlenSteps * CLIP_TICKS;
        std::vector<AutoPoint> out;
        for (size_t k = 0; k < seg.size(); k++) {
            int p = int((long long)seg[k].pos * nlen / len);
            if (k + 1 == seg.size() && seg.size() > 1) p = nlen - 1;   // el final, al final
            out.push_back(AutoPoint(p, seg[k].value, seg[k].ramp, seg[k].inv));
        }
        AutoLane tmp;
        tmp.points = out;
        tmp.Sort();
        if (d < 0) curveClear(from, from + len);   // lo que sobra al encoger
        curveWrite(tmp.points, from, nlen);
        if (cursorStep_ >= curveAnchor_) cursorStep_ = s0 + nlenSteps - 1, curveAnchor_ = s0;
        else curveAnchor_ = s0 + nlenSteps - 1, cursorStep_ = s0;
        message(nlenSteps == 1 ? "1 paso" : "%d pasos", nlenSteps);
        return;
    }
    // los demás cambian los valores, en su lugar
    double lo = 1, hi = 0;
    for (size_t k = 0; k < seg.size(); k++) {
        double n = curveNorm(seg[k].value);
        if (n < lo) lo = n;
        if (n > hi) hi = n;
    }
    double mid = (lo + hi) / 2;
    for (size_t k = 0; k < seg.size(); k++) {
        AutoPoint &p = seg[k];
        if (mode == CT_MOVE_V) p.value = curveNudge(p.value, d, false);
        else if (mode == CT_HEIGHT) {
            double f = d > 0 ? 1.15 : 1 / 1.15;
            p.value = curveDenorm(mid + (curveNorm(p.value) - mid) * f);
        } else if (mode == CT_TILT) {
            double t = len > 1 ? double(p.pos) / (len - 1) : 0;
            p.value = curveDenorm(curveNorm(p.value) + d * 0.04 * t);
        }
    }
    curveWrite(seg, from, len);
}

// Select tocado solo, en el clip: de las notas a la última curva y de vuelta
void ClipView::curveToggle() {
    ViewData *d = viewData_;
    if (d->curveID_) {
        d->curveLastID_ = d->curveID_;
        d->curveID_ = 0;
        message(audio() ? "Onda" : "Notas");
        return;
    }
    // solo si este clip tiene esa curva; si no, Select no hace nada (ni avisa)
    if (!d->curveLastID_ || d->curveInstr_ < 0) return;
    int owner = audio() ? (d->currentInstrument_ & 0xFF) : d->project_->GetTrackInstrument(d->songX_);
    if (owner != d->curveInstr_) return;
    AutoLane *l = clip().FindLane(d->curveLastID_, -1);
    if (!l || l->points.empty()) return;
    d->curveID_ = d->curveLastID_;
    curveShownID_ = 0;
    View::SetNotification((std::string("Curva: ") + d->curveName_).c_str());
}

// de nodo en nodo, uno por uno (también los que están en el mismo paso)
void ClipView::curveJump(int dt) {
    AutoLane *l = clip().FindLane(viewData_->curveID_, -1);
    if (!dt || !l || l->points.empty()) return;
    int n = (int)l->points.size();
    int best = -1;
    int here = curveNodeAt(cursorStep_);
    if (here >= 0)
        best = here + dt;
    else if (dt > 0) {
        for (int k = 0; k < n && best < 0; k++)
            if (l->points[k].pos / CLIP_TICKS >= cursorStep_) best = k;
    } else {
        for (int k = n - 1; k >= 0 && best < 0; k--)
            if (l->points[k].pos / CLIP_TICKS <= cursorStep_) best = k;
    }
    if (best < 0 || best >= n) {   // ya no hay más: se queda en el de la orilla
        if (here < 0) return;
        best = here;
    }
    curveSel_ = best;
    cursorStep_ = l->points[best].pos / CLIP_TICKS;
    curveVal_ = l->points[best].value;
    curveStand_ = true;
    char vb[24];
    curveText(curveVal_, vb, sizeof(vb), false);
    message(vb);
}

bool ClipView::curveButton(unsigned short mask, unsigned short v) {
    ViewData *d = viewData_;
    // tocar algo de la curva (A: poner o agarrar un nodo): deja de seguir a lo
    // que suena, hasta el siguiente play
    if (mask & EPBM_A) curveNoFollow_ = true;
    if (v != EPBM_Y) curveYPending_ = false;   // Y + otra cosa ya no es "Y sola"
    {   // sostener una flecha acelera (1, 2, 3... hasta 6)
        unsigned long now = System::GetInstance()->GetClock();
        if (v == accelV_ && now - accelT_ < 250) accelN_++;
        else accelN_ = 0;
        accelV_ = v;
        accelT_ = now;
        curveAccel_ = 1 + accelN_ / 2;   // más suelta: sostenido llega rápido a lo lejos
        if (curveAccel_ > 10) curveAccel_ = 10;
    }
    int dt = (v == EPBM_LEFT) ? -1 : (v == EPBM_RIGHT) ? 1 : 0;
    int dv = (v == EPBM_UP) ? 1 : (v == EPBM_DOWN) ? -1 : 0;
    if (curveShownID_ != d->curveID_) {   // recién entrado: el punto donde suena
        curveShownID_ = d->curveID_;
        curveStand_ = false;
        curveSyncCursor();
    }
    if (v == EPBM_L && (mask & EPBM_A)) {   // A + L: de vuelta a la perilla (ida y vuelta con el mismo atajo)
        curveAPut_ = false;
        d->curveFocus_ = d->curveID_;
        d->curveLastID_ = d->curveID_;
        d->currentInstrument_ = d->curveInstr_;
        d->instrumentFromSong_ = false;
        d->curveID_ = 0;
        curveGrab_ = curveMarking_ = curveStand_ = false;
        if (d->curveFromMixer_) { d->curveFromMixer_ = false; d->curveFocus_ = 0; switchView(VT_MIXER); return true; }   // trk2als: se vino de la mixer
        switchView(VT_INSTRUMENT);
        return true;
    }
    if (curvePasting_) {   // Select + A sostenido: se acomoda con las flechas; B cancela
        if (v == EPBM_B) { curvePasting_ = false; message("Pegado cancelado"); }
        else if (dt) {
            int s = cursorStep_ + dt;
            if (s >= 0 && s < pages() * 16) cursorStep_ = s;
        }
        return true;
    }
    if (mask & EPBM_SELECT) {
        if (v == EPBM_B) {   // Select, B: marcar; otra vez (marcando): todo el clip
            if (curveMarking_) {
                curveAnchor_ = 0;
                cursorStep_ = pages() * 16 - 1;
                message("Marcado todo el clip");
                return true;
            }
            curveMarking_ = true;
            curveStand_ = false;
            curveAnchor_ = cursorStep_;
            message("Marcando: flechas para agrandar");
            return true;
        }
        if (v == EPBM_A && curveMarking_) {   // Select, B, A: duplicar lo marcado (justo después)
            curveDuplicate();
            return true;
        }
        if (v == EPBM_RIGHT) {   // al instrumento (lo de siempre), parado en este parámetro
            d->curveFocus_ = d->curveID_;
            curveGrab_ = curveMarking_ = curveStand_ = false;
            return false;
        }
        if (v == EPBM_A) {   // mantén A: se ve dónde cae; al soltar, se pega
            if (curveClip_.empty()) message("Nada que pegar");
            else { curvePasting_ = true; curveMarking_ = false; message("Suelta A para pegar (flechas: acomodar, B: cancelar)"); }
            return true;
        }
        return false;   // Select + flechas, Select + L / R: lo de siempre
    }
    if (v == EPBM_START) return false;
    if (mask & EPBM_B) {
        if (v == EPBM_B) {   // B: con algo marcado, copia al soltar (si no viene A)
            curveBPending_ = curveMarking_;
            curveStand_ = false;   // B: suelta el nodo, el punto vuelve a andar solo
            return true;
        }
        if (v == EPBM_A) { curveBPending_ = false; curveBAPending_ = true; curveStand_ = false; return true; }   // B + A: borra al soltar
        if ((mask & EPBM_A) && v == EPBM_UP) { curveBAPending_ = false; askDeletePage(); return true; }   // B + A + ↑: borrar compás
        if ((mask & EPBM_A) && v == EPBM_DOWN) { curveBAPending_ = false; askCrop(); return true; }      // B + A + ↓: recortar
        if (v == EPBM_DOWN && !(mask & EPBM_A)) { curveBPending_ = false; lockPage(true); return true; }    // el candado, como en las notas
        if (v == EPBM_UP && !(mask & EPBM_A)) { curveBPending_ = false; lockPage(false); return true; }
        if (v == EPBM_L) { curveBPending_ = false; loopButton(true); return true; }    // B + L / R: el loop, como en las notas
        if (v == EPBM_R) { curveBPending_ = false; loopButton(false); return true; }
        if (dt) {   // de compás en compás (y suelta el nodo)
            curveStand_ = false;
            int t = pages() * 16;
            int s = cursorStep_ + dt * 16;
            if (s >= 0 && s < t) cursorStep_ = s;
            return true;
        }
        return true;
    }
    if (curveMarking_) {   // lo marcado, como con las notas
        if (mask & EPBM_A) {
            if (v == EPBM_A) { curveAPending_ = true; return true; }
            curveAPending_ = false;
            if (dt) curveTransform(CT_MOVE_T, dt);         // A + ← →: moverlo en el tiempo
            else if (dv) curveTransform(CT_MOVE_V, dv);    // A + ↑ ↓: más arriba o abajo
            return true;
        }
        if (mask & EPBM_X) {
            if (dt) { curveTransform(CT_WIDTH, dt); return true; }    // X + ← →: más ancho / angosto
            if (dv) { curveTransform(CT_HEIGHT, dv); return true; }   // X + ↑ ↓: más alto / plano
        }
        if (v == EPBM_Y && mask == EPBM_Y) { curveYPending_ = true; return true; }   // Y sola: simplificar (al soltar)
        if ((mask & EPBM_Y) && dv) {   // Y + ↑ ↓: inclinarlo (el final sube o baja)
            curveTransform(CT_TILT, dv);
            return true;
        }
    }
    if (mask & EPBM_X) {
        if (v == EPBM_X) {   // X: rampa o escalón hacia el siguiente
            AutoLane *l = clip().FindLane(d->curveID_, -1);
            int k = curveNodeAt(cursorStep_);
            if (l && k >= 0) {   // rampa -> escalón -> escalón invertido -> rampa
                AutoPoint &p = l->points[k];
                if (p.ramp) { p.ramp = false; p.inv = false; message("Escalon"); }
                else if (!p.inv) { p.inv = true; message("Escalon invertido"); }
                else { p.ramp = true; p.inv = false; message("Rampa"); }
            }
        }
        return true;
    }
    if (mask & EPBM_A) {
        if (v == EPBM_A) {   // sobre un nodo: lo agarra; en un paso vacío, el nodo se pone al soltar (o al moverlo)
            int k = curveNodeAt(cursorStep_);
            if (k >= 0) {
                curveVal_ = clip().FindLane(d->curveID_, -1)->points[k].value;
                curveSel_ = k;
                curveGrab_ = true;
            } else curveAPut_ = true;
            return true;
        }
        if ((dt || dv) && curveAPut_) { curveAPut_ = false; curvePutNode(); }
        if (!curveGrab_) return true;
        if (dt) curveMoveNode(dt, 0, false);
        else if (dv) curveMoveNode(0, dv, false);
        return true;
    }
    if (mask & EPBM_Y) {   // Y + ← →: también de nodo en nodo
        if (dt) curveJump(dt);
        return true;
    }
    // L / R: de nodo en nodo; parado en uno, las flechas lo mueven (como las
    // banderas del Sampler)
    if (v == EPBM_L) { curveJump(-1); return true; }
    if (v == EPBM_R) { curveJump(1); return true; }
    if (curveStand_ && curveNodeAt(cursorStep_) < 0) curveStand_ = false;
    if (curveStand_ && !curveMarking_ && (dt || dv)) {
        curveMoveNode(dt, dv, false);
        return true;
    }
    // sin nada: el punto se mueve por el plano (su valor no cambia)
    if (dt) {
        curveSel_ = -1;
        int t = pages() * 16;
        int s = cursorStep_ + dt;
        if (s >= 0 && s < t) cursorStep_ = s;
        return true;
    }
    if (dv) { curveVal_ = curveNudge(curveVal_, dv, false); return true; }
    return true;
}

void ClipView::drawCurves() {
    ViewData *d = viewData_;
    GUIColor bg = ColorOf(CD_BACKGROUND);
    GUIColor fg = ColorOf(CD_NORMAL);
    // trk2als: el clip lleva el color de su pista (notas, compases, marca, curva)
    GUIColor hi2 = TrackColor(viewData_->songX_);
    GUIColor hi = Mix(ColorOf(CD_BACKGROUND), hi2, 85);
    GUIColor dim = Mix(bg, fg, 55);
    GUIColor play = ColorOf(CD_PLAY);
    GUIColor curveC = hi2;

    if (curveShownID_ != d->curveID_) {   // recién entrado: el punto donde suena
        curveShownID_ = d->curveID_;
        curveStand_ = false;
        curveSyncCursor();
    }
    Clip &c = clip();
    AutoLane *lane = c.FindLane(d->curveID_, -1);
    bool has = lane && !lane->points.empty();
    int base = curveInstrValue();
    int page = cursorStep_ / 16;
    int p0 = page * 16;
    int npages = pages();

    const std::string &cn = audio() ? c.name : d->song_->GetClipName(d->currentChain_);
    char cname[16];
    sprintf(cname, "Clip %2.2X", d->currentChain_);
    std::string ctx = std::string(d->project_->GetTrackName(d->songX_)) + " > " +
                      (cn.empty() ? std::string(cname) : cn);
    drawTopBar(TAB_CLIP, ctx.c_str());

    // encabezado: el parámetro (en su color) y el valor del punto
    int curV = curveVal_;
    int nodeK = curveNodeAt(cursorStep_);
    {
        std::string nm = d->curveName_;
        for (size_t i = 0; i < nm.size(); i++) nm[i] = toupper(nm[i]);
        int w = 16 * int(nm.size()) + 12;
        FillRect(6, 33, w, 20, curveC, 3);
        DrawText(12, 35, nm.c_str(), bg, 1);
        char vb[24], info[64];
        curveText(curV, vb, sizeof(vb), false);
        DrawText(w + 16, 35, vb, fg, 1);
        const char *node = "";
        if (nodeK >= 0) node = lane->points[nodeK].ramp ? "  rampa" : lane->points[nodeK].inv ? "  invertido" : "  escalon";
        if (!msg_.empty()) snprintf(info, sizeof(info), "%s", msg_.c_str());
        else snprintf(info, sizeof(info), "%d.%d.%d%s%s", cursorStep_ / 16 + 1, (cursorStep_ % 16) / 4 + 1,
                      cursorStep_ % 4 + 1, has ? "" : "  sin curva", node);
        DrawText(w + 16 + 16 * int(strlen(vb)) + 16, 39, info, dim, 0);
    }
    drawPages(page, npages);
    {   // donde iban las velocidades: qué se está editando
        std::string nm = d->curveName_;
        for (size_t i = 0; i < nm.size(); i++) nm[i] = toupper(nm[i]);
        std::string t = std::string("editando automatización de ") + nm;
        FillRect(GRID_X, VEL_Y, 16 * STEP_W, VEL_H, Mix(bg, fg, GridPct(5)), 4);
        DrawText(GRID_X + 12, VEL_Y + VEL_H / 2 - 8, t.c_str(), fg, 1);
    }

    // la rejilla con las notas de fondo
    const int gw = 16 * STEP_W, gh = ROWS * ROW_H;
    FillRect(GRID_X, GRID_Y, gw, gh, Mix(bg, fg, GridPct(4)));
    for (int s = 0; s < 16; s++) {
        GUIColor lc = Mix(bg, fg, (s % 4 == 0) ? 16 : 8);
        FillRect(GRID_X + s * STEP_W, GRID_Y, 1, gh, lc);
    }
    if (curveMarking_) {   // lo marcado
        int s0, s1;
        curveRange(s0, s1);
        int a = std::max(s0, p0) - p0, b = std::min(s1, p0 + 15) - p0;
        if (b >= a) FillRect(GRID_X + a * STEP_W, GRID_Y, (b - a + 1) * STEP_W, gh, Mix(bg, hi2, 22));
    }
    {   // el punto en el tiempo: una raya fina (ahí cae el nodo)
        int cx = GRID_X + (cursorStep_ - p0) * STEP_W;
        FillRect(cx, GRID_Y, 1, gh, Mix(bg, fg, 35));
    }
    if (audio()) drawAudioWave(page, GRID_X, GRID_Y, gw, gh, Mix(bg, ColorOf(CD_HILITE1), 30));   // trk2als: la onda de fondo
    else {
        std::vector<Note> notes;
        readNotes(notes);
        buildRows();
        int RH = kit() ? gh / 16 : ROW_H;
        for (size_t i = 0; i < notes.size(); i++) {
            const Note &n = notes[i];
            int r = rowOf(n.pitch);
            int s0 = n.start - p0, s1 = std::min(16, n.start + n.len - p0);
            if (r < 0 || s1 <= 0 || s0 >= 16) continue;
            if (s0 < 0) s0 = 0;
            FillRect(GRID_X + s0 * STEP_W + 1, GRID_Y + r * RH + 1, (s1 - s0) * STEP_W - 2, RH - 2, Mix(bg, hi2, 30), 3);   // las notas: silueta del color de la pista
        }
    }

    // el eje: el valor real a la izquierda
    const int top = GRID_Y + 8, h = gh - 16;
    // en Hz: valores redondos (50, 200, 1k, 5k, 20k); si no, en cuartos
    static const int hzTicks[] = {50, 200, 1000, 5000, 20000};
    static const int msTicks[] = {0, 10, 100, 1000, -1};   // -1: el máximo
    for (int k = 0; k <= 4; k++) {
        double t = 1.0 - k / 4.0;
        int v;
        if (d->curveLog_ && d->curveMin_ > 0) {
            v = hzTicks[4 - k];
            if (v < d->curveMin_ || v > d->curveMax_) continue;
        } else if (d->curveTime_) {
            v = msTicks[4 - k] < 0 ? d->curveMax_ : msTicks[4 - k];
            if (v < d->curveMin_ || v > d->curveMax_ || (msTicks[4 - k] >= 0 && v * 3 > d->curveMax_ * 2 && v != d->curveMax_)) continue;
        } else
            v = int(d->curveMin_ + t * (d->curveMax_ - d->curveMin_) + (t >= 0 ? 0.5 : -0.5));
        char lb[16];
        curveText(v, lb, sizeof(lb), true);
        int y = top + int((1.0 - curveNorm(v)) * h + 0.5);
        int lx = GRID_X - 4 - 8 * int(strlen(lb));
        if (lx < 2) lx = 2;
        DrawText(lx, y - 6, lb, dim, 0);
        FillRect(GRID_X, y, gw, 1, Mix(bg, fg, GridPct(10)));
    }

    // la curva (o, sin curva, el valor del instrumento punteado). Una columna
    // por pixel: lo plano en un solo trazo, lo que sube o baja columna por
    // columna con un borde suave (la pantalla no tiene líneas inclinadas)
    if (!has) {
        int y = top + int((1.0 - curveNorm(base)) * h + 0.5);
        for (int x = 0; x < gw; x += 9) FillRect(GRID_X + x, y - 1, 6, 2, dim);
    } else {
        GUIColor soft = Mix(bg, curveC, 40);
        std::vector<int> ys(gw);
        for (int x = 0; x < gw; x++) {
            int pos = p0 * CLIP_TICKS + x * CLIP_TICKS / STEP_W;
            int v = base;
            lane->ValueAt(pos, v);
            ys[x] = top + int((1.0 - curveNorm(v)) * h + 0.5);
        }
        int x = 0;
        while (x < gw) {
            int y = ys[x];
            int run = 1;
            while (x + run < gw && ys[x + run] == y) run++;
            if (run > 1) {   // plano (si llega de un salto, la vertical del salto)
                FillRect(GRID_X + x, y - 2, run, 5, curveC);
                if (x > 0 && (ys[x - 1] - y > 1 || y - ys[x - 1] > 1)) {
                    int y0 = std::min(ys[x - 1], y), y1 = std::max(ys[x - 1], y);
                    FillRect(GRID_X + x - 2, y0 - 2, 5, y1 - y0 + 5, curveC);
                }
            } else {         // inclinado: une con la columna de al lado
                int prev = x > 0 ? ys[x - 1] : y;
                int y0 = std::min(prev, y), y1 = std::max(prev, y);
                FillRect(GRID_X + x, y0 - 2, 1, y1 - y0 + 5, curveC);
                FillRect(GRID_X + x, y0 - 3, 1, 1, soft);
                FillRect(GRID_X + x, y1 + 3, 1, 1, soft);
            }
            // un salto (escalón): la vertical
            if (x + run < gw && ys[x + run] != y && (ys[x + run] - y > 2 || y - ys[x + run] > 2) && run > 1) {
                int ny = ys[x + run];
                int y0 = std::min(ny, y), y1 = std::max(ny, y);
                FillRect(GRID_X + x + run - 3, y0 - 2, 5, y1 - y0 + 5, curveC);
            }
            x += run;
        }
    }
    if (has) {   // los puntos
        for (size_t k = 0; k < lane->points.size(); k++) {
            const AutoPoint &p = lane->points[k];
            int s = p.pos / CLIP_TICKS - p0;
            if (s < 0 || s >= 16) continue;
            int x = GRID_X + (p.pos - p0 * CLIP_TICKS) * STEP_W / CLIP_TICKS;
            int y = top + int((1.0 - curveNorm(p.value)) * h + 0.5);
            FillRect(x - 6, y - 6, 13, 13, (p.pos / CLIP_TICKS == cursorStep_) ? fg : curveC, 6);
        }
    }
    // el punto: donde A pone un nodo
    {
        int x = GRID_X + (cursorStep_ - p0) * STEP_W;
        if (nodeK >= 0) x = GRID_X + (lane->points[nodeK].pos - p0 * CLIP_TICKS) * STEP_W / CLIP_TICKS;
        int y = top + int((1.0 - curveNorm(curV)) * h + 0.5);
        if (curveGrab_ || curveStand_) {
            // enganchado a un nodo: se ve de lejos. Las dos guías cruzan toda
            // la rejilla y el nodo es un disco grande con su aro
            FillRect(GRID_X, y - 1, gw, 3, play);
            FillRect(x - 1, GRID_Y, 3, gh, play);
            FillRect(x - 17, y - 17, 35, 35, play, 17);
            FillRect(x - 12, y - 12, 25, 25, bg, 12);
            FillRect(x - 8, y - 8, 17, 17, play, 8);
        } else {
            // suelto: solo una mira
            FillRect(x - 14, y, 29, 1, fg);
            FillRect(x, y - 14, 1, 29, fg);
            FrameRect(x - 10, y - 10, 21, 21, fg, 10, 2);
        }
    }

    // lo que se va a pegar (Select + A sostenido): su forma, donde cae
    if (curvePasting_ && !curveClip_.empty()) {
        AutoLane ghost;
        ghost.points = curveClip_;
        int from = cursorStep_ * CLIP_TICKS;
        int a = std::max(cursorStep_, p0) - p0, b = std::min(cursorStep_ + curveClipLen_ - 1, p0 + 15) - p0;
        if (b >= a) {
            FrameRect(GRID_X + a * STEP_W, GRID_Y, (b - a + 1) * STEP_W, gh, fg, 2, 1);   // solo el marco: las notas se siguen viendo
        }
        int prev = -1;
        for (int x = 0; x < gw; x++) {
            int pos = p0 * CLIP_TICKS + x * CLIP_TICKS / STEP_W - from;
            if (pos < 0 || pos >= curveClipLen_ * CLIP_TICKS) { prev = -1; continue; }
            int v;
            ghost.ValueAt(pos, v);
            int y = top + int((1.0 - curveNorm(v)) * h + 0.5);
            int y0 = prev < 0 ? y : std::min(prev, y), y1 = prev < 0 ? y : std::max(prev, y);
            if ((x / 4) % 2 == 0) FillRect(GRID_X + x, y0 - 1, 1, y1 - y0 + 2, fg);
            prev = y;
        }
    }

    // el cabezal
    if (playStep_ >= p0 && playStep_ < p0 + 16)
        FillRect(GRID_X + (playStep_ - p0) * STEP_W, GRID_Y - 2, 2, gh + 4, play);

    View::EnableNotification();   // el aviso, abajo
    drawHelpBar("A:pone el punto y lo toma;flechas:lo mueven (tomado);B:lo suelta;L/R:de punto en punto;B+A:borrar el punto;X:rampa / escalón;SEL,B:marcar varios;B+<>:de compás en compás;B+v:candado en este compás;B+^:quitar el candado;SEL+L/R:deshacer / rehacer;A+L:volver al instrumento;SEL+<>:otra pantalla");
}

/************************************************************
 trk2als: la superficie de control (el Maschine Mikro en PATTERN)
 ************************************************************/

bool ClipView::picked(const Note &n) {
    for (size_t k = 0; k < picks_.size(); k++)
        if (picks_[k].first == n.start && picks_[k].second == n.pitch) return true;
    return false;
}

// lo marcado; sin marca, todo el clip (allIfNone) o la nota del cursor
void ClipView::surfTargets(std::vector<Note> &notes, std::vector<int> &idx, bool allIfNone) {
    readNotes(notes);
    idx.clear();
    if (!picks_.empty()) {
        for (size_t i = 0; i < notes.size(); i++)
            if (picked(notes[i])) idx.push_back(int(i));
        return;
    }
    if (allIfNone) {
        for (size_t i = 0; i < notes.size(); i++) idx.push_back(int(i));
        return;
    }
    if (surfNoCursor_) return;   // (nada seleccionado)
    int i = noteStarting(notes, cursorStep_, cursorPitch_);
    if (i < 0) i = noteAt(notes, cursorStep_, cursorPitch_);
    if (i >= 0) idx.push_back(i);
}

void ClipView::repick(std::vector<Note> &notes, std::vector<int> &idx) {
    if (picks_.empty()) return;
    picks_.clear();
    for (size_t k = 0; k < idx.size(); k++) picks_.push_back(std::make_pair(notes[idx[k]].start, notes[idx[k]].pitch));
}

int ClipView::Surface(int op, int arg) {
    if (op == SO_NEXT || op == SO_NEXTMARK || op == SO_MARK) surfNoCursor_ = false;   // al moverte, el cursor regresa
    if (op >= SO_COUNT || op == SO_NEXT || op == SO_NEXTMARK || op == SO_MARK || op == SO_UNMARK || op == SO_PAGE || op == SO_GOPAGE) {
        int r = surfaceOp(op, arg);   // (navegar y consultar: sin historia)
        isDirty_ = true;
        return r;
    }
    if ((op == SO_UNDO || op == SO_REDO) && viewData_->globalUndo_) {   // trk2als: el deshacer global
        viewData_->globalUndo_(op == SO_REDO);
        picks_.clear();
        lastSurfOp_ = -1;
        isDirty_ = true;
        return 1;
    }
    if (op == SO_UNDO || op == SO_REDO) {   // como Select + L / R
        std::vector<Snap> &from = op == SO_UNDO ? undo_ : redo_;
        std::vector<Snap> &to = op == SO_UNDO ? redo_ : undo_;
        if (from.empty()) { message(op == SO_UNDO ? "Nada que deshacer" : "Nada que rehacer"); return 0; }
        Snap now;
        takeSnap(now);
        to.push_back(now);
        MixerService::GetInstance()->Lock();
        restoreSnap(from.back());
        MixerService::GetInstance()->Unlock();
        from.pop_back();
        picks_.clear();
        lastSurfOp_ = -1;
        message(op == SO_UNDO ? "Deshecho" : "Rehecho");
        return 1;
    }
    Snap before;
    takeSnap(before);
    MixerService::GetInstance()->Lock();   // (el audio lee el clip)
    int r = surfaceOp(op, arg);
    MixerService::GetInstance()->Unlock();
    Snap after;
    takeSnap(after);
    if (viewData_->virtualCell_ >= 0 && before.clip != after.clip && !clip().notes.empty()) {
        unsigned char *cell = viewData_->song_->data_ + viewData_->virtualCell_;
        if (*cell == 0xFF) *cell = (unsigned char)viewData_->currentChain_;
        viewData_->virtualCell_ = -1;
    }
    // la perilla (velocity, largo, rampa) da muchos pasos: un deshacer por gesto
    unsigned long now = System::GetInstance()->GetClock();
    bool sameGesture = (op == SO_VEL || op == SO_LEN || op == SO_RAMP || op == SO_MOVE || op == SO_DIV) && op == lastSurfOp_ && now - lastSurfT_ < 1000;
    lastSurfOp_ = op;
    lastSurfT_ = now;
    if (before.chain == after.chain && before.clip != after.clip && !sameGesture) {
        undo_.push_back(before); viewData_->UndoDid(ViewData::U_CLIP);
        if (undo_.size() > 64) undo_.erase(undo_.begin());
        redo_.clear();
    }
    isDirty_ = true;
    return r;
}

int ClipView::surfaceOp(int op, int arg) {
    std::vector<Note> notes;
    std::vector<int> idx;
    int n = pages();
    switch (op) {
    case SO_COUNT: return int(picks_.size());
    case SO_CURPITCH: {
        if (surfNoCursor_) return -2;   // nada seleccionado
        readNotes(notes);
        return noteStarting(notes, cursorStep_, cursorPitch_) >= 0 ? cursorPitch_ : -1;
    }
    case SO_PAGE_NOW: return cursorStep_ / 16;
    case SO_PAGES: return n;
    case SO_HASAUTO: return clip().lanes.empty() ? 0 : 1;
    case SO_NEXT: case SO_NEXTMARK: {   // de nota en nota, en el tiempo (y de arriba abajo en un acorde)
        readNotes(notes);
        if (notes.empty()) { message("El clip no tiene notas"); return 0; }
        std::vector<int> ord;
        for (size_t i = 0; i < notes.size(); i++) ord.push_back(int(i));
        for (size_t a = 0; a < ord.size(); a++)   // (pocas notas: basta con esto)
            for (size_t b = a + 1; b < ord.size(); b++) {
                const Note &x = notes[ord[a]], &y = notes[ord[b]];
                if (y.start < x.start || (y.start == x.start && y.pitch > x.pitch)) std::swap(ord[a], ord[b]);
            }
        int at = -1;
        for (size_t k = 0; k < ord.size(); k++)
            if (notes[ord[k]].start == cursorStep_ && notes[ord[k]].pitch == cursorPitch_) at = int(k);
        int go;
        if (at >= 0) go = at + (arg > 0 ? 1 : -1);
        else {   // no estaba en una nota: la siguiente (o la anterior) desde el cursor
            go = arg > 0 ? int(ord.size()) : -1;
            for (size_t k = 0; k < ord.size(); k++) {
                if (arg > 0 && notes[ord[k]].start >= cursorStep_) { go = int(k); break; }
                if (arg < 0 && notes[ord[k]].start <= cursorStep_) go = int(k);
            }
        }
        if (go < 0) go = 0;
        if (go >= (int)ord.size()) go = int(ord.size()) - 1;
        if (op == SO_NEXTMARK && at >= 0 && !picked(notes[ord[at]]))
            picks_.push_back(std::make_pair(notes[ord[at]].start, notes[ord[at]].pitch));
        const Note &t = notes[ord[go]];
        cursorStep_ = t.start;
        cursorPitch_ = t.pitch;
        if (op == SO_NEXTMARK && !picked(t)) picks_.push_back(std::make_pair(t.start, t.pitch));
        keepVisible();
        if (!Player::GetInstance()->IsRunning()) audition(cursorStep_);   // (sonando el clip: sin pre-escucha)
        return 1;
    }
    case SO_MARK: {
        readNotes(notes);
        int i = noteStarting(notes, cursorStep_, cursorPitch_);
        if (i < 0) { message("No hay nota aquí"); return 0; }
        for (size_t k = 0; k < picks_.size(); k++)
            if (picks_[k].first == notes[i].start && picks_[k].second == notes[i].pitch) {
                picks_.erase(picks_.begin() + k);
                return int(picks_.size());
            }
        picks_.push_back(std::make_pair(notes[i].start, notes[i].pitch));
        return int(picks_.size());
    }
    case SO_UNMARK: picks_.clear(); marking_ = false; surfNoCursor_ = true; message("Nada seleccionado"); return 0;
    case SO_PAGE: {   // de compás en compás
        if (n <= 0) return 0;
        int p = cursorStep_ / 16 + arg;
        if (p < 0) p = 0;
        if (p > n - 1) p = n - 1;
        cursorStep_ = p * 16;
        keepVisible();
        return p;
    }
    case SO_GOPAGE: {   // a ese compás
        if (arg < 0 || arg >= n) return -1;
        cursorStep_ = arg * 16;
        keepVisible();
        return arg;
    }
    case SO_MOVE: {   // lo marcado (o la nota del cursor) unos pasos en la rejilla
        surfTargets(notes, idx, false);
        if (idx.empty()) { message("No hay nota aquí"); return 0; }
        int t = total();
        for (size_t k = 0; k < idx.size(); k++) {
            int s = notes[idx[k]].start + arg;
            if (s < 0 || s + notes[idx[k]].len > t) { message("No cabe en el clip"); return 0; }
        }
        std::vector<Note> moved;
        for (size_t k = 0; k < idx.size(); k++) {
            Note m = notes[idx[k]];
            m.start += arg;
            m.tick = 0;
            moved.push_back(m);
        }
        for (int k = int(idx.size()) - 1; k >= 0; k--) notes.erase(notes.begin() + idx[k]);
        bool had = !picks_.empty();
        placeNotes(notes, moved);
        if (had) {
            picks_.clear();
            for (size_t k = 0; k < moved.size(); k++) picks_.push_back(std::make_pair(moved[k].start, moved[k].pitch));
        }
        cursorStep_ += arg;
        if (cursorStep_ < 0) cursorStep_ = 0;
        if (cursorStep_ >= t) cursorStep_ = t - 1;
        keepVisible();
        if (!Player::GetInstance()->IsRunning()) audition(cursorStep_);   // (sonando el clip: sin pre-escucha)
        return 1;
    }
    case SO_DIV: ratchet(arg); return 1;   // subdividir (2..8 golpes)
    case SO_QUANT: {   // arg: cuánto (100, 50)
        surfTargets(notes, idx, true);
        if (idx.empty()) { message("No hay notas"); return 0; }
        int t = total(), moved = 0;
        for (size_t k = 0; k < idx.size(); k++) {
            Note &m = notes[idx[k]];
            if (!m.tick) continue;
            int pos = m.start * 24 + m.tick;
            int target = m.tick < 12 ? m.start * 24 : (m.start + 1) * 24;
            int np = pos + ((target - pos) * arg + (target > pos ? 50 : -50)) / 100;
            if (np > (t - m.len) * 24) np = (t - m.len) * 24;
            if (np < 0) np = 0;
            if (np != pos) moved++;
            m.start = np / 24;
            m.tick = np % 24;
        }
        if (!moved) { message("Ya está en la rejilla"); return 0; }
        repick(notes, idx);
        writeNotes(notes);
        message(arg >= 100 ? "Cuantizado" : "Cuantizado %d%%", arg);
        return 1;
    }
    case SO_NUDGE: {   // fino: 1/24 de paso (para salirse apenas de la rejilla); todo el clip da la vuelta
        surfTargets(notes, idx, true);
        if (idx.empty()) { message("No hay notas"); return 0; }
        int t = total() * 24;
        bool all = picks_.empty();
        for (size_t k = 0; k < idx.size(); k++) {
            Note &m = notes[idx[k]];
            int pos = m.start * 24 + m.tick + arg;
            if (all) pos = ((pos % t) + t) % t;
            else if (pos < 0 || pos / 24 + m.len > total()) { message("No cabe en el clip"); return 0; }
            bool cur = m.start == cursorStep_ && m.pitch == cursorPitch_;
            m.start = pos / 24;
            m.tick = pos % 24;
            if (cur) cursorStep_ = m.start;   // el cursor se va con su nota
        }
        repick(notes, idx);
        writeNotes(notes);
        keepVisible();
        int tk = notes[idx[0]].tick;
        char m[32];
        if (tk == 0) snprintf(m, sizeof(m), "Nudge: en la rejilla");
        else snprintf(m, sizeof(m), "Nudge +%d/24 de paso", tk);
        message(m);
        return 1;
    }
    case SO_SEMI: case SO_OCT: {
        int d = op == SO_SEMI ? arg : arg * 12;
        surfTargets(notes, idx, true);
        if (idx.empty()) { message("No hay notas"); return 0; }
        for (size_t k = 0; k < idx.size(); k++) {
            int p = notes[idx[k]].pitch + d;
            bool offPads = kit() && (p < kitBase() || p > kitBase() + 15);
            if (p < 0 || p > MAX_PITCH || offPads) { message("No cabe"); return 0; }
        }
        for (size_t k = 0; k < idx.size(); k++) notes[idx[k]].pitch += d;
        cursorPitch_ += d;
        if (cursorPitch_ < 0) cursorPitch_ = 0;
        if (cursorPitch_ > MAX_PITCH) cursorPitch_ = MAX_PITCH;
        repick(notes, idx);
        writeNotes(notes);
        keepVisible();
        if (!Player::GetInstance()->IsRunning()) audition(cursorStep_);   // (sonando el clip: sin pre-escucha)
        char m[32];
        snprintf(m, sizeof(m), "%s %+d", op == SO_SEMI ? "Semitono" : "Octava", arg);
        message(m);
        return 1;
    }
    case SO_CLEAR: {
        surfTargets(notes, idx, false);
        if (idx.empty()) { message("Nada que borrar"); return 0; }
        int k = int(idx.size());
        for (int j = k - 1; j >= 0; j--) notes.erase(notes.begin() + idx[j]);
        picks_.clear();
        writeNotes(notes);
        message(k == 1 ? "Nota borrada" : "%d notas borradas", k);
        return k;
    }
    case SO_CLEARAUTO:
        if (clip().lanes.empty()) { message("El clip no tiene automatización"); return 0; }
        clip().lanes.clear();
        message("Automatización borrada");
        return 1;
    case SO_COPY: {
        surfTargets(notes, idx, false);
        if (idx.empty()) { message("Nada que copiar"); return 0; }
        clipboard_.clear();
        int s0 = 1 << 30;
        for (size_t k = 0; k < idx.size(); k++) { clipboard_.push_back(notes[idx[k]]); s0 = std::min(s0, notes[idx[k]].start); }
        copyStep_ = s0;
        copyPitch_ = cursorPitch_;   // (el Mikro pega en las mismas alturas; la consola, desde el cursor)
        message(idx.size() == 1 ? "Nota copiada" : "%d notas copiadas", int(idx.size()));
        return int(idx.size());
    }
    case SO_PASTE: {
        if (clipboard_.empty()) { message("Nada que pegar"); return 0; }
        if (n == 0 && !addPage()) return 0;
        readNotes(notes);
        std::vector<Note> add;
        for (size_t k = 0; k < clipboard_.size(); k++) {
            Note m = clipboard_[k];
            m.start = cursorStep_ + (m.start - copyStep_);
            if (m.start < 0 || m.start >= total()) continue;
            if (kit() && (m.pitch < kitBase() || m.pitch > kitBase() + 15)) continue;
            add.push_back(m);
        }
        if (add.empty()) { message("No cabe aquí"); return 0; }
        placeNotes(notes, add);
        picks_.clear();
        for (size_t k = 0; k < add.size(); k++) picks_.push_back(std::make_pair(add[k].start, add[k].pitch));   // (lo pegado queda marcado)
        message(add.size() == 1 ? "Nota pegada" : "%d notas pegadas", int(add.size()));
        return int(add.size());
    }
    case SO_VEL: changeVelocity(arg); return 1;
    case SO_LEN: {
        changeLength(arg);
        surfTargets(notes, idx, false);
        if (!idx.empty()) {
            char m[32];
            snprintf(m, sizeof(m), idx.size() == 1 ? "Largo %d pasos" : "Largo: %d notas", idx.size() == 1 ? notes[idx[0]].len : int(idx.size()));
            message(m);
        }
        return 1;
    }
    case SO_RAMP: rampVel(arg); return 1;
    case SO_LOOPSTART: case SO_LOOPEND: {   // fija (o quita) el inicio / el final del loop en este compás
        if (n <= 0) return 0;
        Song *song = viewData_->song_;
        int chain = viewData_->currentChain_;
        int page = cursorStep_ / 16, s, e;
        bool has = song->GetClipLoop(chain, s, e);
        if (!has) { s = 0; e = n - 1; }
        if (op == SO_LOOPSTART) {
            if (has && s == page) s = 0;
            else { s = page; if (e < s) e = s; }
        } else {
            if (has && e == page) e = n - 1;
            else { e = page; if (s > e) s = e; }
        }
        if (s == 0 && e == n - 1) { song->ClearClipLoop(chain); message("Loop: todo el clip"); return 0; }
        song->SetClipLoop(chain, s, e);
        char m[48];
        if (s == e) snprintf(m, sizeof(m), "Loop: compás %d", s + 1);
        else snprintf(m, sizeof(m), "Loop: compases %d a %d", s + 1, e + 1);
        message(m);
        return 1;
    }
    case SO_LOCK: {
        if (n <= 0) return 0;
        int s, e, page = cursorStep_ / 16;
        bool locked = viewData_->song_->GetClipLoop(viewData_->currentChain_, s, e) && s == page && e == page;
        lockPage(!locked);
        return locked ? 0 : 1;
    }
    case SO_DUPNOTE: {   // lo marcado (o la nota) otra vez justo después
        surfTargets(notes, idx, false);
        if (idx.empty()) { message("Nada que duplicar"); return 0; }
        int s0 = 1 << 30, end = 0;
        for (size_t k = 0; k < idx.size(); k++) {
            s0 = std::min(s0, notes[idx[k]].start);
            end = std::max(end, notes[idx[k]].start + notes[idx[k]].len);
        }
        int width = end - s0;
        std::vector<Note> add;
        for (size_t k = 0; k < idx.size(); k++) {
            Note m = notes[idx[k]];
            m.start += width;
            if (m.start + m.len > total()) { message("No cabe en el clip"); return 0; }
            add.push_back(m);
        }
        placeNotes(notes, add);
        picks_.clear();
        if (idx.size() > 1) for (size_t k = 0; k < add.size(); k++) picks_.push_back(std::make_pair(add[k].start, add[k].pitch));
        cursorStep_ += width;   // el cursor (y la marca) a la copia
        keepVisible();
        message(add.size() == 1 ? "Nota duplicada" : "%d notas duplicadas", int(add.size()));
        return 1;
    }
    case SO_DUPPAGE: return duplicatePage(true) ? 1 : 0;
    case SO_DELPAGE: {   // (el Mikro ya pidió la confirmación)
        if (n <= 1) { message("El clip necesita al menos un compás"); return 0; }
        int page = cursorStep_ / 16;
        removePage(page);
        picks_.clear();
        if (cursorStep_ >= total()) cursorStep_ = total() - 1;
        if (cursorStep_ < 0) cursorStep_ = 0;
        message("Compás %d borrado", page + 1);
        return 1;
    }
    default: return 0;
    }
}

// trk2als: B + A sostenidos + el clic de una palanca: en vez de cortar la
// nota (o lo marcado de la curva), fuera las curvas que mueve esa palanca en
// este clip (Select + L las regresa)
const char *ClipView::StickBA(int p) {
    if (!baPending_ && !curveBAPending_) return 0;
    baPending_ = curveBAPending_ = curveBPending_ = false;
    static char m[64];
    isDirty_ = true;
    int owner = viewData_->project_->GetTrackInstrument(viewData_->songX_);
    I_Instrument *in = owner >= 0 ? viewData_->project_->GetInstrumentBank()->GetInstrument(owner) : 0;
    if (!in || in->GetType() != IT_SAMPLE) return "aquí no hay curvas de palanca";
    Snap before;
    takeSnap(before);
    int n = ((SampleInstrument *)in)->DeleteStickLanes(p, clip());
    if (n) { undo_.push_back(before); viewData_->UndoDid(ViewData::U_CLIP); redo_.clear(); }
    if (!n) snprintf(m, sizeof(m), "palanca %s: no hay curvas que borrar", p ? "derecha" : "izquierda");
    else snprintf(m, sizeof(m), "palanca %s: %d curva%s borrada%s", p ? "derecha" : "izquierda", n, n == 1 ? "" : "s", n == 1 ? "" : "s");
    return m;
}

/************************************************************
 trk2als: el loop de audio a detalle. Un compás del archivo por
 página (la onda en grande, con la rejilla de 16 pasos), el loop
 (DESDE..HASTA) con B + L / B + R, el candado con B + ↓ / B + ↑,
 de compás en compás con B + ← →. Sus curvas: Select, como en el
 clip MIDI. Abajo, el archivo entero chiquito.
 ************************************************************/

// la onda de un compás del archivo en un rectángulo (picos por columna)
void ClipView::drawAudioWave(int page, int x, int y, int w, int h, GUIColor c) {
    SampleInstrument *si = audioInstr();
    if (!si || w <= 0 || h <= 0) return;
    int index = si->GetSampleIndex();
    if (index < 0) return;
    SoundSource *src = SamplePool::GetInstance()->GetSource(index);
    if (!src) return;
    int size = src->GetSize(-1);
    short *data = (short *)src->GetSampleBuffer(-1);
    int chans = src->GetChannelCount(-1);
    float bar = si->GetBarSamples();
    if (bar <= 0) bar = float(size);   // (sin tempo: el archivo es un compás)
    if (size <= 0 || !data || chans < 1) return;
    int a = int(page * bar), b = int((page + 1) * bar);
    if (a >= size) return;
    if (b > size) b = size;
    int mid = y + h / 2;
    const int COL = 2;   // (una columna cada 2 px)
    for (int px = 0; px < w; px += COL) {
        int from = a + int((long long)(b - a) * px / w);
        int to = a + int((long long)(b - a) * (px + COL) / w);
        if (to <= from) to = from + 1;
        int step = (to - from) / 64 + 1;
        int peak = 0;
        for (int i = from; i < to && i < size; i += step) {
            int v = data[i * chans];
            if (v < 0) v = -v;
            if (v > peak) peak = v;
        }
        int hh = int((long long)peak * (h / 2 - 2) / 32768);
        if (hh < 1) hh = 1;
        FillRect(x + px, mid - hh, COL - 1 > 0 ? COL - 1 : 1, hh * 2, c);
    }
}

void ClipView::drawAudio() {
    GUIColor bg = ColorOf(CD_BACKGROUND);
    GUIColor fg = ColorOf(CD_NORMAL);
    GUIColor hi2 = TrackColor(viewData_->songX_);
    GUIColor dim = Mix(bg, fg, 55);
    GUIColor play = ColorOf(CD_PLAY);
    SampleInstrument *si = audioInstr();
    Clip &c = clip();
    int npages = pages();
    int page = cursorStep_ / 16;
    int p0 = page * 16;
    int ls = 0, le = 0;
    loopOf(ls, le);
    bool locked = si && si->LockBar() >= 0;
    bool inLoop = page >= ls && page <= le;

    std::string ctx = std::string(viewData_->project_->GetTrackName(viewData_->songX_)) + " > " + c.name;
    drawTopBar(TAB_CLIP, ctx.c_str());
    {   // encabezado: dónde está el cursor y en qué compás vas
        char info[64];
        sprintf(info, "%d.%d.%d", page + 1, (cursorStep_ % 16) / 4 + 1, cursorStep_ % 4 + 1);
        DrawText(12, 35, info, fg, 1);
        if (!msg_.empty()) snprintf(info, sizeof(info), "%s", msg_.c_str());
        else sprintf(info, "compas %d de %d", page + 1, npages > 0 ? npages : 1);
        DrawText(12 + 16 * 7, 35, info, dim, 1);
    }
    drawPages(page, npages);

    const int gw = 16 * STEP_W, gh = ROWS * ROW_H;
    // la barra del loop (como en Live): si este compás está adentro
    GUIColor lc = locked ? play : ColorOf(CD_HILITE1);
    FillRect(GRID_X, GRID_Y, gw, 6, inLoop ? lc : Mix(bg, fg, 12));
    if (inLoop && page == ls) for (int r = 0; r < 6; r++) FillRect(GRID_X, GRID_Y + r, 10 - (r < 3 ? r : 5 - r) * 3, 1, fg);
    if (inLoop && page == le) for (int r = 0; r < 6; r++) { int w2 = 10 - (r < 3 ? r : 5 - r) * 3; FillRect(GRID_X + gw - w2, GRID_Y + r, w2, 1, fg); }
    int wy = GRID_Y + 26, wh = gh - 30;
    GUIColor abg(0, 0, 0);
    if (!ThemeColor("AUDIOBG", abg)) abg = Tint(Mix(bg, fg, GridPct(4)), viewData_->songX_);   // (con tema que tiñe: del color del clip)
    FillRect(GRID_X, wy - 18, gw, wh + 18, abg);   // (papel color: gris, como en Live)
    for (int st = 0; st < 16; st++) {   // la rejilla: 16 pasos (los tiempos, más marcados)
        GUIColor gc = Mix(bg, fg, (st % 4 == 0) ? 16 : 8);
        FillRect(GRID_X + st * STEP_W, wy - 18, 1, wh + 18, gc);
        if (st % 4 == 0) {
            char t[16];
            sprintf(t, "%d.%d", page + 1, st / 4 + 1);
            DrawText(GRID_X + st * STEP_W + 4, wy - 16, t, dim, 0);
        }
    }
    GUIColor wc = ColorOf(CD_HILITE1);   // (la onda: siempre su color, no el de la pista)
    drawAudioWave(page, GRID_X, wy, gw, wh, inLoop ? wc : Mix(bg, fg, 27));
    {   // el cursor: una raya fina
        int cx = GRID_X + (cursorStep_ - p0) * STEP_W;
        FillRect(cx, wy - 18, 1, wh + 18, Mix(bg, fg, 45));
    }
    if (playStep_ >= 0 && playStep_ / 16 == page && si) {   // lo que suena
        int ppos = si->GetPlayPosition();
        float bar = si->GetBarSamples();
        int px = (ppos >= 0 && bar > 0) ? int((ppos - page * bar) * gw / bar) : (playStep_ - p0) * STEP_W;
        if (px >= 0 && px < gw) FillRect(GRID_X + px - 1, wy - 18, 3, wh + 18, play);
    }
    // abajo, donde va la velocity: el archivo entero chiquito, con el loop y el compás que ves
    FillRect(GRID_X, VEL_Y, gw, VEL_H, Mix(bg, fg, GridPct(5)), 4);
    if (npages > 0) {
        int first = (page >= 16) ? page - 15 : 0;
        int shown = std::min(16, npages - first);
        int pw = gw / (shown > 0 ? shown : 1);
        for (int k = 0; k < shown; k++) {
            int pg = first + k;
            bool il = pg >= ls && pg <= le;
            if (il) FillRect(GRID_X + k * pw, VEL_Y, pw, VEL_H, Mix(bg, lc, 22));
            drawAudioWave(pg, GRID_X + k * pw + 1, VEL_Y + 3, pw - 2, VEL_H - 6, pg == page ? wc : (il ? dim : Mix(bg, fg, 25)));
            if (pg == page) FrameRect(GRID_X + k * pw, VEL_Y, pw, VEL_H, fg, 2, 2);
        }
    }
}

// los botones del loop de audio (fuera de la curva)
bool ClipView::audioButton(unsigned short mask, unsigned short v) {
    Player *player = Player::GetInstance();
    int dt = (v == EPBM_LEFT) ? -1 : (v == EPBM_RIGHT) ? 1 : 0;
    if (mask & EPBM_SELECT) {
        if (v == EPBM_LEFT) { switchView(VT_SONG); return true; }
        if (v == EPBM_RIGHT) { viewData_->instrumentFromSong_ = false; switchView(VT_INSTRUMENT); return true; }
        if (v == EPBM_START) {   // todo: la Song
            if (player->IsRunning()) player->Stop();
            else player->OnSongStartButton(0, SONG_CHANNEL_COUNT - 1, false, false);
            return true;
        }
        return true;
    }
    if (v == EPBM_START) {   // como en el clip MIDI: lanza este (o lo detiene)
        player->ClipStart(viewData_->songX_, viewData_->songY_ + viewData_->songOffset_);
        return true;
    }
    if (mask & EPBM_B) {
        if (v == EPBM_L) { loopButton(true); return true; }     // B + L: el loop empieza aquí
        if (v == EPBM_R) { loopButton(false); return true; }    // B + R: termina aquí
        if (v == EPBM_DOWN) { lockPage(true); return true; }    // el candado en este compás
        if (v == EPBM_UP) { lockPage(false); return true; }     // ... y fuera
        if (dt) {   // de compás en compás
            int t = total();
            int s = cursorStep_ + dt * 16;
            if (s >= 0 && s < t) cursorStep_ = s;
            return true;
        }
        return true;
    }
    if (dt) {   // el cursor, de paso en paso (ahí caen los puntos de las curvas)
        int s = cursorStep_ + dt;
        if (s >= 0 && s < total()) cursorStep_ = s;
        return true;
    }
    return false;
}

// B + L / B + R en el loop de audio: DESDE / HASTA (los mismos del instrumento)
void ClipView::audioLoop(bool left) {
    SampleInstrument *si = audioInstr();
    if (!si) return;
    int page = cursorStep_ / 16;
    int n = pages();
    Variable *fb = si->FindVariable(SIP_FROMBAR), *lb = si->FindVariable(SIP_LOOPBARS);
    if (!fb || !lb || n <= 0) return;
    int s = fb->GetInt() - 1, e = s + lb->GetInt() - 1;
    unsigned long now = System::GetInstance()->GetClock();
    if (left && now - audioLoopL_ < 400) {   // L dos veces: este compás solo, o todo
        audioLoopL_ = 0;
        if (audioPrevS_ == page && audioPrevE_ == page) audioSetLoop(0, std::min(n, 16) - 1);
        else audioSetLoop(page, page);
        return;
    }
    if (left) {
        audioLoopL_ = now;
        audioPrevS_ = s; audioPrevE_ = e;
        s = page;
        if (e < s) e = s;
        if (e - s > 15) e = s + 15;
    } else {
        e = page;
        if (s > e) s = e;
        if (e - s > 15) s = e - 15;
    }
    audioSetLoop(s, e);
}

void ClipView::audioSetLoop(int s, int e) {
    SampleInstrument *si = audioInstr();
    if (!si) return;
    Variable *fb = si->FindVariable(SIP_FROMBAR), *lb = si->FindVariable(SIP_LOOPBARS), *cb = si->FindVariable(SIP_CLIPBARS);
    int oldBars = lb->GetInt();
    fb->SetInt(s + 1);
    lb->SetInt(e - s + 1);
    (void)oldBars;
    if (cb) cb->SetInt(e - s + 1);   // (la celda dura lo que el loop)
    if (si->LockBar() >= 0) si->SetLockBar(-1);   // (el loop nuevo manda)
    si->ApplyBarRegion();
    clip();   // (sus compases y su loop, al día)
    char buf[48];
    if (s == e) sprintf(buf, "Loop: compas %d", s + 1);
    else sprintf(buf, "Loop: compases %d a %d", s + 1, e + 1);
    message(buf);
}
