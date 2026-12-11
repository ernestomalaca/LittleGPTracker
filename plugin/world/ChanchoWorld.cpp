// trk2als: Chancho entero dentro del plugin (ver ChanchoWorld.h)

#include <pthread.h>
#include "ChanchoWorld.h"
#include <SDL2/SDL.h>
#include "Adapters/SDL2/GUI/GUIFactory.h"
#include "Adapters/SDL2/GUI/SDLGUIWindowImp.h"
#include "Adapters/SDL2/Timer/SDLTimer.h"
#include "Adapters/Unix/FileSystem/UnixFileSystem.h"
#include "Adapters/Unix/Process/UnixProcess.h"
#include "Adapters/Dummy/Midi/DummyMidi.h"
#include "Application/Application.h"
#include "Application/AppWindow.h"
#include "Application/Views/ViewData.h"
#include "Application/Views/InstrumentView.h"
#include "Application/Model/Project.h"
#include "Application/Model/Config.h"
#include "Application/Instruments/SampleInstrument.h"
#include "Application/Instruments/InstrumentBank.h"
#include "Services/Audio/Audio.h"
#include "Services/Audio/AudioOut.h"
#include "Services/Midi/MidiService.h"
#include "System/System/System.h"
#include "System/FileSystem/FileSystem.h"
#include "System/Console/Trace.h"
#include "System/Console/Logger.h"
#include "UIFramework/Interfaces/I_GUIWindowFactory.h"
#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
#include <thread>
#include <atomic>
#include <deque>
#include <string.h>

extern void (*g_chanchoHostTick)() ;   // (AppWindow.cpp)

namespace {

class WorldSystem : public System {
public:
	virtual unsigned long GetClock() { return SDL_GetTicks() ; }
	virtual int GetBatteryLevel() { return -1 ; }
	virtual void *Malloc(unsigned size) { return malloc(size) ; }
	virtual void Free(void *p) { free(p) ; }
	virtual void Memset(void *addr, char value, int size) { memset(addr, value, size) ; }
	virtual void *Memcpy(void *s1, const void *s2, int n) { return memcpy(s1, s2, n) ; }
	virtual void PostQuitMessage() {}
	virtual unsigned int GetMemoryUsage() { return 0 ; }
} ;

// la salida de Chancho: no suena (el sonido lo pide Live pista por pista)
class HostOut : public AudioOut {
public:
	virtual bool Init() { return true ; }
	virtual void Close() {}
	virtual bool Start() { return true ; }
	virtual void Stop() {}
	virtual void Trigger() {}
	virtual void SetMasterVolume(int) {}
	virtual int GetPlayedBufferPercentage() { return 0 ; }
	virtual std::string GetAudioAPI() { return "Live" ; }
	virtual std::string GetAudioDevice() { return "Live" ; }
	virtual int GetAudioBufferSize() { return 512 ; }
	virtual int GetAudioRequestedBufferSize() { return 512 ; }
	virtual int GetAudioPreBufferCount() { return 0 ; }
	virtual double GetStreamTime() { return SDL_GetTicks() / 1000.0 ; }
} ;

class HostAudio : public Audio {
public:
	HostAudio(AudioSettings &s) : Audio(s) {}
	virtual void Init() { Insert(new HostOut()) ; }
	virtual void Close() {}
	virtual int GetSampleRate() { return 44100 ; }
} ;

std::mutex startLock ;
std::atomic<bool> started(false), ready(false) ;
std::mutex qLock ;
std::deque<std::function<void()>> queue ;

void pushExpose() {
	SDL_Event e ;
	memset(&e, 0, sizeof(e)) ;
	e.type = SDL_WINDOWEVENT ;
	e.window.event = SDL_WINDOWEVENT_EXPOSED ;
	SDL_PushEvent(&e) ;
}

AppWindow *app() {
	Application *a = Application::GetInstance() ;
	return a ? (AppWindow *)a->GetWindow() : 0 ;
}

// en el hilo de Chancho, cada vez que atiende la pantalla
void hostTick() {
	AppWindow *w = app() ;
	if (!ready && w && w->HostData() && w->HostData()->project_ && w->HostInstrumentView()) ready = true ;
	for (;;) {
		std::function<void()> f ;
		{
			std::lock_guard<std::mutex> g(qLock) ;
			if (queue.empty()) break ;
			f = queue.front() ;
			queue.pop_front() ;
		}
		f() ;
	}
}

void worldMain(std::string root) {
	System::Install(new WorldSystem()) ;
	FileSystem::Install(new UnixFileSystem()) ;
	Path::SetAlias("bin", root.c_str()) ;
	Path::SetAlias("root", root.c_str()) ;
	Trace::GetInstance()->SetLogger(*(new StdOutLogger())) ;
	I_GUIWindowFactory::Install(new GUIFactory()) ;
	TimerService::GetInstance()->Install(new SDLTimerService()) ;
	AudioSettings hints ;
	hints.bufferSize_ = 512 ;
	hints.preBufferCount_ = 0 ;
	hints.sampleRate_ = 44100 ;
	Audio::Install(new HostAudio(hints)) ;
	MidiService::Install(new DummyMidi()) ;
	SysProcessFactory::Install(new UnixProcessFactory()) ;
	SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) ;
	EventManager *em = I_GUIWindowFactory::GetInstance()->GetEventManager() ;
	em->Init() ;
	g_chanchoHostTick = hostTick ;
	SDLCreateWindowParams params ;
	params.title = "chancho" ;
	params.cacheFonts_ = true ;
	Application::GetInstance()->Init(params) ;
	em->InstallMappings() ;
	// (mientras abre el proyecto, que mire seguido)
	std::thread([] {
		for (int i = 0; i < 300 && !ready; i++) { pushExpose() ; SDL_Delay(50) ; }
	}).detach() ;
	em->MainLoop() ;
}

}

bool ChanchoWorld::Start(const std::string &root, int waitMs) {
	{
		std::lock_guard<std::mutex> g(startLock) ;
		if (!started) {
			started = true ;
			g_chanchoHost = true ;   // (la navegación de Chancho se ve apagada)
			// pila grande (en la Mac los hilos traen 512 KB; en la consola, 8 MB)
			pthread_attr_t at ;
			pthread_attr_init(&at) ;
			pthread_attr_setstacksize(&at, 8 * 1024 * 1024) ;
			pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED) ;
			pthread_t th ;
			std::string *r = new std::string(root) ;
			if (pthread_create(&th, &at, [](void *a) -> void * {
				std::string *rr = (std::string *)a ;
				worldMain(*rr) ;
				delete rr ;
				return 0 ;
			}, r) != 0) { delete r ; std::thread(worldMain, root).detach() ; }
			pthread_attr_destroy(&at) ;
		}
	}
	for (int t = 0; t < waitMs && !ready; t += 20) SDL_Delay(20) ;
	return ready ;
}

bool ChanchoWorld::Ready() { return ready ; }

void ChanchoWorld::Run(std::function<void()> f) {
	{
		std::lock_guard<std::mutex> g(qLock) ;
		queue.push_back(f) ;
	}
	pushExpose() ;
}

bool ChanchoWorld::RunSync(std::function<void()> f, int waitMs) {
	auto done = std::make_shared<std::promise<void>>() ;
	std::future<void> fut = done->get_future() ;
	Run([f, done] { f() ; done->set_value() ; }) ;
	return fut.wait_for(std::chrono::milliseconds(waitMs)) == std::future_status::ready ;
}

void ChanchoWorld::Poke() { pushExpose() ; }

SampleInstrument *ChanchoWorld::TrackInstrument(int track) {
	AppWindow *w = app() ;
	if (!w || !w->HostData() || !w->HostData()->project_) return 0 ;
	Project *pj = w->HostData()->project_ ;
	while (!pj->TrackExists(track)) if (pj->AddTrack(TT_MIDI) < 0) return 0 ;
	int ii = pj->GetTrackInstrument(track) ;
	if (ii < 0) return 0 ;
	I_Instrument *in = pj->GetInstrumentBank()->GetInstrument(ii) ;
	if (!in || in->GetType() != IT_SAMPLE) return 0 ;
	((SampleInstrument *)in)->StickSync() ;
	return (SampleInstrument *)in ;
}

static int refreshGen = 0 ;

void ChanchoWorld::Refresh(int track) {
	AppWindow *w = app() ;
	if (!w || !w->HostShowInstrument(track)) return ;
	refreshGen++ ;
	w->HostInstrumentView()->HostRefresh() ;
}

void ChanchoWorld::GoDrawing(int track, int k) {
	AppWindow *w = app() ;
	if (!w || !w->HostShowInstrument(track)) return ;
	w->HostInstrumentView()->HostPrepare(k) ;
	w->HostDraw(w->HostInstrumentView()) ;
}

// cada dibujo, con su propia vista (así la de verdad no pierde dónde está)
static std::vector<InstrumentView *> extra ;
static std::vector<int> extraGen ;

static InstrumentView *extraView(AppWindow *w, int k) {
	while ((int)extra.size() <= k) { extra.push_back(new InstrumentView(*w, w->HostData())) ; extraGen.push_back(-1) ; }
	if (extraGen[(size_t)k] != refreshGen) { extra[(size_t)k]->HostRefresh() ; extraGen[(size_t)k] = refreshGen ; }
	extra[(size_t)k]->HostPrepare(k) ;
	return extra[(size_t)k] ;
}

static int destOf(FourCC id) {
	switch (id) {
		case SIP_S_SHARM: return MD_M1 ;
		case SIP_S_STIMB: return MD_M2 ;
		case SIP_S_SMORPH: return MD_M3 ;
		case SIP_S_FHZ: return MD_CUT ;
		case SIP_S_FQ: return MD_RES ;
		case SIP_S_VOL: return MD_VOL ;
		case SIP_S_PAN: return MD_PAN ;
		default: return -1 ;
	}
}

void ChanchoWorld::Capture(int track, Panels &out) {
	AppWindow *w = app() ;
	if (!w || !w->HostData()) return ;
	if (!w->HostShowInstrument(track)) return ;
	InstrumentView *main = w->HostInstrumentView() ;
	int cur = -1 ;
	int n = main->HostDrawings(cur) ;
	if (n > 8) n = 8 ;
	int kd[10] = {} ;
	main->HostKinds(kd) ;
	out.count = n ;
	out.cur = cur ;
	out.px.resize((size_t)n) ;
	out.boxes.assign((size_t)n, std::vector<Box>()) ;
	out.pads.assign((size_t)n, std::vector<Pad>()) ;
	out.envs.assign((size_t)n, std::vector<Env>()) ;
	out.modGeom.assign((size_t)n, Panels::ModGeom()) ;
	out.kind.assign(kd, kd + n) ;
	SDL_Surface *sf = ChanchoScreen::Surface() ;
	if (!sf) return ;
	Project *pj = w->HostData()->project_ ;
	SampleInstrument *si = 0 ;
	{
		int ii = pj->GetTrackInstrument(track) ;
		I_Instrument *in = ii >= 0 ? pj->GetInstrumentBank()->GetInstrument(ii) : 0 ;
		if (in && in->GetType() == IT_SAMPLE) si = (SampleInstrument *)in ;
	}
	out.synth = si && si->GetSimpler(SIP_S_MODE) == SM_SYNTH ;
	{
		Config *cfg = Config::GetInstance() ;
		Variable *b = cfg ? cfg->FindVariable("BACKGROUND") : 0, *f = cfg ? cfg->FindVariable("FOREGROUND") : 0 ;
		if (b && b->GetString() && *b->GetString()) out.bg = (uint32_t)strtoul(b->GetString(), 0, 16) ;
		if (f && f->GetString() && *f->GetString()) out.fg = (uint32_t)strtoul(f->GetString(), 0, 16) ;
	}
	for (int k = 0; k < n; k++) {
		InstrumentView *v = extraView(w, k) ;
		std::vector<InstrumentView::HostBox> hb ;
		std::vector<InstrumentView::HostPad> hp ;
		std::vector<InstrumentView::HostEnv> he ;
		std::vector<InstrumentView::HostMod> hm ;
		InstrumentView::hostMods_ = &hm ;
		InstrumentView::hostBoxes_ = &hb ;
		InstrumentView::hostPads_ = &hp ;
		InstrumentView::hostEnvs_ = &he ;
		w->HostDraw(v) ;
		InstrumentView::hostBoxes_ = 0 ;
		InstrumentView::hostPads_ = 0 ;
		InstrumentView::hostEnvs_ = 0 ;
		InstrumentView::hostMods_ = 0 ;
		if (!hm.empty()) {
			Panels::ModGeom &g = out.modGeom[(size_t)k] ;
			g.X = hm[0].X ; g.Y = hm[0].Y - TOP ; g.W = hm[0].W ; g.H = hm[0].H ; g.nw = hm[0].nw ; g.hh = hm[0].hh ;
			g.cw = hm[0].cw ; g.y0 = hm[0].y0 - TOP ; g.rh = hm[0].rh ; g.ok = true ;
		}
		std::vector<uint32_t> &p = out.px[(size_t)k] ;
		p.resize((size_t)PW * PH) ;
		for (int y = 0; y < PH; y++)
			memcpy(&p[(size_t)y * PW], (uint8_t *)sf->pixels + (size_t)(y + TOP) * sf->pitch, (size_t)PW * 4) ;
		for (auto &b : hb) {
			Box o ;
			o.x = b.x ; o.y = b.y - TOP ; o.w = b.w ; o.h = b.h ;
			o.id = b.id ; o.name = b.name ;
			o.bx = b.bx ; o.by = b.by - TOP ; o.bw = b.bw ; o.fr = b.fr ;
			o.min = b.min ; o.max = b.max ; o.step = b.step > 0 ? b.step : 1 ; o.log = b.log ; o.val = b.val ;
			o.dest = out.synth ? destOf(b.id) : -1 ;
			o.pal = out.synth && b.id && !InstrumentView::StickNameOf(si, b.id).empty() ;
			out.boxes[(size_t)k].push_back(o) ;
		}
		for (auto &q : hp) { Pad o ; o.x = q.x ; o.y = q.y - TOP ; o.s = q.s ; out.pads[(size_t)k].push_back(o) ; }
		for (auto &q : he) {
			Env o ;
			o.X = q.X ; o.W = q.W ; o.top = q.top - TOP ; o.hh = q.hh ; o.msPerPx = q.msPerPx ; o.filt = q.filt ;
			for (int j = 0; j < 3; j++) { o.nx[j] = q.nx[j] ; o.ny[j] = q.ny[j] - TOP ; }
			static const uint32_t a[4] = {SIP_S_ATK, SIP_S_DEC, SIP_S_SUS, SIP_S_REL}, f[4] = {SIP_S_FATK, SIP_S_FDEC, SIP_S_FSUS, SIP_S_FREL} ;
			for (int j = 0; j < 4; j++) o.id[j] = q.filt ? f[j] : a[j] ;
			for (int j = 0; j < 3; j++) { o.zx[j] = q.zx[j] ; o.zw[j] = q.zw[j] ; o.zmax[j] = q.zmax[j] ; }
			out.envs[(size_t)k].push_back(o) ;
		}
	}
	if (si && out.synth && n > 0) {
		for (int q = 0; q < 4; q++) {
			int sh = si->GetSimpler(SIP_M_SHAPE(q)), rt = si->GetSimpler(SIP_M_RATE(q)) ;
			char b[32] ;
			if (q < 2) { out.mod.forma[q] = SampleInstrument::ModShapeName(sh) ; out.mod.ritmo[q] = SampleInstrument::ModRateName(rt) ; }
			else if (q == 2) {
				snprintf(b, sizeof(b), "%dms", SampleInstrument::ModEnvMs(sh)) ; out.mod.forma[q] = b ;
				snprintf(b, sizeof(b), "%dms", SampleInstrument::ModEnvMs(rt)) ; out.mod.ritmo[q] = b ;
			} else { out.mod.forma[q] = "" ; out.mod.ritmo[q] = "" ; }
			for (int d = 1; d < MD_COUNT && d < 9; d++) out.mod.amt[q][d] = si->ModAmount(q, d) ;
			for (int i = 0; i < 64; i++) out.mod.onda[q][i] = InstrumentView::HostShape(si, q, i / 63.0f) ;
		}
		for (int d = 1; d < MD_COUNT && d < 9; d++) out.mod.dest[d] = extra[0]->HostDestName(d) ;
	}
	w->HostDraw(main) ;   // (la de verdad queda en pantalla)
	out.serial++ ;
}

static SampleInstrument *trackSI(int track) {
	AppWindow *w = app() ;
	if (!w || !w->HostData() || !w->HostData()->project_) return 0 ;
	Project *pj = w->HostData()->project_ ;
	int ii = pj->GetTrackInstrument(track) ;
	I_Instrument *in = ii >= 0 ? pj->GetInstrumentBank()->GetInstrument(ii) : 0 ;
	return in && in->GetType() == IT_SAMPLE ? (SampleInstrument *)in : 0 ;
}

void ChanchoWorld::Nudge(int track, int k, uint32_t id, int mask, int n) {
	AppWindow *w = app() ;
	if (!w || !w->HostShowInstrument(track)) return ;
	InstrumentView *v = extraView(w, k) ;
	if (v->HostNudge((FourCC)id, (unsigned short)mask, n)) refreshGen++ ;
}

void ChanchoWorld::SetModAmount(int track, int src, int dest, int amt) {
	SampleInstrument *si = trackSI(track) ;
	if (!si || src < 0 || src > 3 || dest < 1 || dest >= MD_COUNT) return ;
	Variable *v = si->FindVariable(SIP_M_DAMT(src, dest)) ;
	if (!v) return ;
	v->SetInt(amt < -100 ? -100 : amt > 100 ? 100 : amt) ;
	refreshGen++ ;
}

void ChanchoWorld::StepMod(int track, int src, bool rate, int d) {
	SampleInstrument *si = trackSI(track) ;
	if (!si || src < 0 || src > 2) return ;
	Variable *v = si->FindVariable(rate ? SIP_M_RATE(src) : SIP_M_SHAPE(src)) ;
	if (!v) return ;
	int mx = src == 2 ? SampleInstrument::ModEnvSteps() - 1 : rate ? SampleInstrument::ModRates() - 1 : SampleInstrument::ModShapes() - 1 ;
	int x = v->GetInt() + d ;
	v->SetInt(x < 0 ? 0 : x > mx ? mx : x) ;
	refreshGen++ ;
}

void ChanchoWorld::SetTheme(const std::string &name) {
	AppWindow *w = app() ;
	Config *cfg = Config::GetInstance() ;
	if (!w || !cfg) return ;
	cfg->ApplyTheme(name.c_str()) ;
	cfg->SetPersistent("THEME", name.c_str()) ;   // (queda en config.xml, como en la consola)
	w->ReloadTheme() ;
	refreshGen++ ;
}

std::string ChanchoWorld::Theme() {
	Config *cfg = Config::GetInstance() ;
	Variable *v = cfg ? cfg->FindVariable("THEME") : 0 ;
	return v && v->GetString() ? v->GetString() : "" ;
}

void ChanchoWorld::ModSelect(int track, int k, int src, int dest) {
	AppWindow *w = app() ;
	if (!w || !w->HostShowInstrument(track)) return ;
	extraView(w, k)->HostModSelect(src, dest) ;
	refreshGen++ ;
}

void ChanchoWorld::SetVar(int track, uint32_t id, int val) {
	SampleInstrument *si = trackSI(track) ;
	if (!si) return ;
	Variable *v = si->FindVariable((FourCC)id) ;
	if (!v) return ;
	int lo = 0, hi = 0 ;
	bool found = false ;
	for (size_t k = 0; k < extra.size() && !found; k++) found = extra[k]->HostRange((FourCC)id, lo, hi) ;
	if (found) val = val < lo ? lo : val > hi ? hi : val ;
	v->SetInt(val) ;
	refreshGen++ ;
}

int ChanchoWorld::GetVar(int track, uint32_t id) {
	SampleInstrument *si = trackSI(track) ;
	Variable *v = si ? si->FindVariable((FourCC)id) : 0 ;
	return v ? v->GetInt() : 0 ;
}

bool ChanchoWorld::AddStick(int track, int axis, uint32_t id) {
	AppWindow *w = app() ;
	SampleInstrument *si = trackSI(track) ;
	if (!w || !si || !w->HostShowInstrument(track)) return false ;
	int lo = 0, hi = 0 ;
	bool found = false ;
	for (size_t k = 0; k < extra.size() && !found; k++) found = extra[k]->HostRange((FourCC)id, lo, hi) ;
	if (!found) return false ;
	bool ok = InstrumentView::StickAddMap(*extra[0], si, axis & 3, (FourCC)id, lo, hi) ;
	refreshGen++ ;
	return ok ;
}

void ChanchoWorld::Key(const char *name, bool down) {
	SDL_Event e ;
	memset(&e, 0, sizeof(e)) ;
	e.type = down ? SDL_KEYDOWN : SDL_KEYUP ;
	e.key.keysym.scancode = SDL_GetScancodeFromName(name) ;
	e.key.state = down ? SDL_PRESSED : SDL_RELEASED ;
	SDL_PushEvent(&e) ;
}
