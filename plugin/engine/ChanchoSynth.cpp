// trk2als: el sinte de Chancho fuera de Chancho (ver ChanchoSynth.h)

#include "ChanchoSynth.h"
#include "Application/Instruments/SampleInstrument.h"
#include "Application/Instruments/InstrumentPresets.h"
#include "Application/Instruments/CommandList.h"
#include "Application/Player/PlayerChannel.h"
#include "Application/Player/SyncMaster.h"
#include "Application/Mixer/MixerService.h"
#include "Application/Instruments/Sticks.h"
#include "Adapters/Unix/FileSystem/UnixFileSystem.h"
#include "Services/Audio/Audio.h"
#include "System/System/System.h"
#include "System/FileSystem/FileSystem.h"
#include "System/Console/Trace.h"
#include <chrono>
#include <mutex>
#include <string.h>
#include <stdlib.h>
#include <math.h>

// --- lo que Chancho espera del sistema (en la consola lo pone LINUXSystem)

namespace {

class EngineSystem : public System {
public:
	virtual unsigned long GetClock() {
		using namespace std::chrono ;
		static const steady_clock::time_point t0 = steady_clock::now() ;
		return (unsigned long)duration_cast<milliseconds>(steady_clock::now() - t0).count() ;
	}
	virtual int GetBatteryLevel() { return -1 ; }
	virtual void *Malloc(unsigned size) { return malloc(size) ; }
	virtual void Free(void *p) { free(p) ; }
	virtual void Memset(void *addr, char value, int size) { memset(addr, value, size) ; }
	virtual void *Memcpy(void *s1, const void *s2, int n) { return memcpy(s1, s2, n) ; }
	virtual void PostQuitMessage() {}
	virtual unsigned int GetMemoryUsage() { return 0 ; }
} ;

class EngineAudio : public Audio {
public:
	EngineAudio(AudioSettings &s) : Audio(s) {}
	virtual void Init() {}
	virtual void Close() {}
	virtual int GetSampleRate() { return ChanchoEngine::RATE ; }
} ;

std::mutex bootLock, slotLock ;
bool booted = false ;
bool slotUsed[8] = {false, false, false, false, false, false, false, false} ;

}

// los LFO a tempo preguntan dónde va la canción (Player::SongBeats): cada
// sinte lleva la suya (la de Live) y, mientras calcula, la pone para su hilo
extern __thread const double *g_hostSongBeats ;

void ChanchoEngine::Boot(const char *root) {
	std::lock_guard<std::mutex> g(bootLock) ;
	if (booted) return ;
	booted = true ;
	System::Install(new EngineSystem()) ;
	FileSystem::Install(new UnixFileSystem()) ;
	Path::SetAlias("bin", root) ;
	Path::SetAlias("root", root) ;
	AudioSettings hints ;
	hints.bufferSize_ = 512 ;
	hints.preBufferCount_ = 0 ;
	hints.sampleRate_ = RATE ;
	Audio::Install(new EngineAudio(hints)) ;
	SyncMaster::GetInstance()->SetTempo(120) ;
}

ChanchoSynth::ChanchoSynth(SampleInstrument *instr, int slot) : slot_(slot), own_(false), instr_(instr), channel_(0),
                               liveClock_(0), started_(false), sliceOffset_(0), songBeats_(0), sliceLeft_(0),
                               fbuf_(0), fbufLen_(0) {
	for (int v = 0; v < 4; v++) { liveNote_[v] = -1 ; liveAge_[v] = 0 ; }
	if (slot_ >= 0 && instr_) channel_ = new PlayerChannel(slot_) ;
}

ChanchoSynth::ChanchoSynth() : slot_(-1), own_(true), instr_(0), channel_(0), liveClock_(0), started_(false),
                               sliceOffset_(0), songBeats_(0), sliceLeft_(0), fbuf_(0), fbufLen_(0) {
	for (int v = 0; v < 4; v++) { liveNote_[v] = -1 ; liveAge_[v] = 0 ; }
	{
		std::lock_guard<std::mutex> g(slotLock) ;
		for (int i = 0; i < 8; i++) if (!slotUsed[i]) { slotUsed[i] = true ; slot_ = i ; break ; }
	}
	if (slot_ < 0) return ;
	instr_ = new SampleInstrument() ;
	instr_->Init() ;
	channel_ = new PlayerChannel(slot_) ;
}

ChanchoSynth::~ChanchoSynth() {
	if (channel_) { channel_->KillInstrument() ; delete channel_ ; }
	if (own_) delete instr_ ;
	delete[] fbuf_ ;
	if (own_ && slot_ >= 0) {
		std::lock_guard<std::mutex> g(slotLock) ;
		slotUsed[slot_] = false ;
	}
}

bool ChanchoSynth::LoadPreset(const std::string &name) {
	if (!instr_) return false ;
	MixerService::GetInstance()->Lock() ;   // (que el audio no esté calculando mientras)
	AllNotesOff() ;
	channel_->KillInstrument() ;
	started_ = false ;
	bool ok = InstrumentPresets::Load(instr_, name) ;
	MixerService::GetInstance()->Unlock() ;
	return ok ;
}

bool ChanchoSynth::SavePreset(const std::string &name) {
	return instr_ && InstrumentPresets::Save(instr_, name) ;
}

static void listInto(const std::string &folder, std::vector<std::string> &out) {
	std::vector<std::string> folders, presets ;
	InstrumentPresets::ListFolder(folder, folders, presets) ;
	for (size_t i = 0; i < presets.size(); i++) {
		std::string n = folder.empty() ? presets[i] : folder + "/" + presets[i] ;
		if (InstrumentPresets::KindOf(n) == InstrumentPresets::PK_SYNTH) out.push_back(n) ;
	}
	for (size_t i = 0; i < folders.size(); i++)
		listInto(folder.empty() ? folders[i] : folder + "/" + folders[i], out) ;
}

std::vector<std::string> ChanchoSynth::SynthPresets() {
	std::vector<std::string> out ;
	listInto("", out) ;
	return out ;
}

// "nombre=valor" por renglón (lo mismo que guarda un preset)
std::string ChanchoSynth::State() {
	std::string out ;
	if (!instr_) return out ;
	InstrumentPresets::Snapshot snap ;
	InstrumentPresets::Capture(instr_, snap) ;
	for (size_t i = 0; i < snap.params.size(); i++)
		out += snap.params[i].first + "=" + snap.params[i].second + "\n" ;
	return out ;
}

void ChanchoSynth::SetState(const std::string &s) {
	if (!instr_) return ;
	InstrumentPresets::Snapshot snap ;
	size_t pos = 0 ;
	while (pos < s.size()) {
		size_t end = s.find('\n', pos) ;
		if (end == std::string::npos) end = s.size() ;
		std::string line = s.substr(pos, end - pos) ;
		pos = end + 1 ;
		size_t eq = line.find('=') ;
		if (eq != std::string::npos) snap.params.push_back(std::make_pair(line.substr(0, eq), line.substr(eq + 1))) ;
	}
	MixerService::GetInstance()->Lock() ;
	AllNotesOff() ;
	channel_->KillInstrument() ;
	started_ = false ;
	InstrumentPresets::Restore(instr_, snap) ;
	MixerService::GetInstance()->Unlock() ;
}

void ChanchoSynth::SetTempo(double bpm) {
	if (bpm < 20) bpm = 20 ;
	if (bpm > 999) bpm = 999 ;
	SyncMaster *s = SyncMaster::GetInstance() ;
	s->SetTempo((int)floor(bpm + 0.5)) ;
	s->SetTempoExact((float)bpm) ;
}

void ChanchoSynth::SetSongBeats(double beats) { songBeats_ = beats ; }

// Player::startClipNote, para una nota del teclado
void ChanchoSynth::startNote(int v, int note, int vel) {
	SampleInstrument::SetChannelSync(slot_, false) ;
	if (v != 0) {
		channel_->StartVoice(instr_, v, (unsigned char)note, vel) ;
		return ;
	}
	bool newInstrument = !started_ ;
	started_ = true ;
	channel_->StopInstrument() ;
	channel_->StartInstrument(instr_, (unsigned char)note, newInstrument) ;
	instr_->ProcessCommand(slot_, I_CMD_MVEL, (ushort)(vel * 2)) ;
}

// Player::LiveNoteOn: qué voz toca la nota
void ChanchoSynth::NoteOn(int note, int vel) {
	if (!instr_ || note < 0 || note > 127) return ;
	if (vel < 1) vel = 1 ;
	if (vel > 127) vel = 127 ;
	bool kit = instr_->IsKit() ;
	int v = 0 ;
	int nv = kit ? 4 : instr_->MaxVoices() ;
	if (nv > 4) nv = 4 ;
	bool mono = (nv <= 1) ;
	if (!kit) {
		v = mono ? 0 : -1 ;
		for (int i = 0; i < nv && v < 0; i++) if (liveNote_[i] == note) v = i ;
		for (int i = 0; i < nv && v < 0; i++) if (liveNote_[i] < 0) v = i ;
		if (v < 0) {
			v = 0 ;
			for (int i = 1; i < nv; i++) if (liveAge_[i] < liveAge_[v]) v = i ;
		}
		liveNote_[v] = note ;
		liveAge_[v] = ++liveClock_ ;
	}
	startNote(v, note, vel) ;
}

// Player::LiveNoteOff
void ChanchoSynth::NoteOff(int note) {
	if (!instr_) return ;
	for (int v = 0; v < 4; v++) {
		if (liveNote_[v] != note) continue ;
		liveNote_[v] = -1 ;
		if (v == 0) channel_->StopInstrument() ;
		else channel_->StopVoice(v) ;
	}
}

void ChanchoSynth::AllNotesOff() {
	for (int v = 0; v < 4; v++) {
		if (liveNote_[v] < 0) continue ;
		liveNote_[v] = -1 ;
		if (v == 0) channel_->StopInstrument() ;
		else channel_->StopVoice(v) ;
	}
}

// MixerService::Update (de a bloques): la canción va de a rebanadas; lo que
// pasa una vez por rebanada, solo en el primer pedazo
void ChanchoSynth::Render(float *out, int n) {
	if (!channel_) { memset(out, 0, n * 2 * sizeof(float)) ; return ; }
	if (fbufLen_ < n) {
		delete[] fbuf_ ;
		fbuf_ = new int[n * 2] ;
		fbufLen_ = n ;
	}
	SyncMaster *sync = SyncMaster::GetInstance() ;
	const float k = 1.0f / (32768.0f * 32768.0f) ;   // (17.15 en unidades de 16 bits)
	MixerService::GetInstance()->Lock() ;   // (como el audio de la consola: la interfaz edita con este candado)
	g_hostSongBeats = &songBeats_ ;
	int done = 0 ;
	while (done < n) {
		bool first = false ;
		if (sliceLeft_ <= 0) {
			sliceOffset_ += sync->GetPlaySampleCount() ;
			int c = (int)sliceOffset_ ;
			sliceOffset_ -= c ;
			sliceLeft_ = c > 0 ? c : n ;
			first = true ;
		}
		int m = n - done < sliceLeft_ ? n - done : sliceLeft_ ;
		sync->SetSliceStartPart(first) ;
		if (first && chanchoStickTarget == (void *)instr_) chanchoStickAudioTick() ;   // (las palancas, una vez por rebanada)
		memset(fbuf_, 0, m * 2 * sizeof(int)) ;
		bool s = channel_->Render((fixed *)fbuf_, m) ;
		float *o = out + 2 * done ;
		if (s) for (int i = 0; i < m * 2; i++) o[i] = fbuf_[i] * k ;
		else memset(o, 0, m * 2 * sizeof(float)) ;
		sliceLeft_ -= m ;
		done += m ;
		double beat = 24.0 * sync->GetTickSampleCount() ;
		if (beat > 0) songBeats_ += m / beat ;
	}
	sync->SetSliceStartPart(true) ;
	g_hostSongBeats = 0 ;
	MixerService::GetInstance()->Unlock() ;
}
