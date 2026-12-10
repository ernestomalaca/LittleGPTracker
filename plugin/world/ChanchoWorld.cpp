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
void ChanchoWorld::Capture(int track, Panels &out) {
	AppWindow *w = app() ;
	if (!w || !w->HostData()) return ;
	if (!w->HostShowInstrument(track)) return ;
	InstrumentView *main = w->HostInstrumentView() ;
	static std::vector<InstrumentView *> extra ;
	static std::vector<int> extraGen ;
	int cur = -1 ;
	int n = main->HostDrawings(cur) ;
	if (n > 8) n = 8 ;
	while ((int)extra.size() < n) { extra.push_back(new InstrumentView(*w, w->HostData())) ; extraGen.push_back(-1) ; }
	out.count = n ;
	out.cur = cur ;
	out.px.resize((size_t)n) ;
	SDL_Surface *sf = ChanchoScreen::Surface() ;
	if (!sf) return ;
	for (int k = 0; k < n; k++) {
		View *v = main ;
		if (k != cur) {
			if (extraGen[(size_t)k] != refreshGen) { extra[(size_t)k]->HostRefresh() ; extraGen[(size_t)k] = refreshGen ; }
			extra[(size_t)k]->HostPrepare(k) ;
			v = extra[(size_t)k] ;
		}
		w->HostDraw(v) ;
		std::vector<uint32_t> &p = out.px[(size_t)k] ;
		p.resize((size_t)PW * PH) ;
		for (int y = 0; y < PH; y++)
			memcpy(&p[(size_t)y * PW], (uint8_t *)sf->pixels + (size_t)(y + TOP) * sf->pitch, (size_t)PW * 4) ;
	}
	if (cur >= 0 || n == 0) w->HostDraw(main) ;   // (la de verdad queda en pantalla)
	out.serial++ ;
}

void ChanchoWorld::Key(const char *name, bool down) {
	SDL_Event e ;
	memset(&e, 0, sizeof(e)) ;
	e.type = down ? SDL_KEYDOWN : SDL_KEYUP ;
	e.key.keysym.scancode = SDL_GetScancodeFromName(name) ;
	e.key.state = down ? SDL_PRESSED : SDL_RELEASED ;
	SDL_PushEvent(&e) ;
}
