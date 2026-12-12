// trk2als: Chancho Sinte para Live (ver Procesador.h)

#include "Procesador.h"
#include <climits>
#include <cmath>
#include <limits>
#include "BinaryData.h"
#include <algorithm>
#include "Application/Instruments/SampleInstrument.h"
#include "Application/Instruments/PlaitsVoice.h"
#include "Application/Instruments/InstrumentPresets.h"
#include <cmath>

juce::AudioProcessorEditor *crearVentana(ChanchoSinte &p) ;   // (Ventana.cpp)

namespace {

// las pistas de Chancho que ya tienen una instancia de Live
std::mutex trackLock ;
bool trackUsed[8] = {false, false, false, false, false, false, false, false} ;
std::vector<std::string> paramNames ;   // (los del parámetro: los que había al cargar el plugin)

void writeIfMissing(const juce::File &f, const char *text) {
	if (!f.existsAsFile()) f.replaceWithText(juce::String::fromUTF8(text)) ;
}

// la carpeta de Chancho en la Mac: lo que la consola tiene en la suya
void prepararRaiz(const juce::File &root) {
	root.createDirectory() ;
	if (!root.getChildFile("temas").isDirectory() || !root.getChildFile("presets").getChildFile("Sintes").isDirectory()) {
		juce::MemoryInputStream in(BinaryData::recursos_zip, BinaryData::recursos_zipSize, false) ;
		juce::ZipFile zip(in) ;
		zip.uncompressTo(root, false) ;   // (no pisa lo que ya hay)
	}
	writeIfMissing(root.getChildFile("config.xml"),
		"<CONFIG>\n"
		"    <AUTO_LOAD_LAST value=\"YES\" />\n"
		"    <THEME value=\"live\" />\n"
		"    <SCREENMULT value=\"2\" />\n"
		"    <SPLASH value=\"0\" />\n"
		"    <MAXTRACKS value=\"8\" />\n"
		"</CONFIG>\n") ;
	{   // (antes el plugin traía el tema "papel"; en la computadora va "live")
		juce::File cf = root.getChildFile("config.xml") ;
		juce::String c = cf.loadFileAsString() ;
		if (c.contains("<THEME value=\"papel\" />")) cf.replaceWithText(c.replace("<THEME value=\"papel\" />", "<THEME value=\"live\" />")) ;
	}
	writeIfMissing(root.getChildFile("mapping.xml"),
		"<MAPPINGS>\n"
		"\t<MAP src=\"key:0:z\" dst=\"/event/a\" />\n"
		"\t<MAP src=\"key:0:x\" dst=\"/event/b\" />\n"
		"\t<MAP src=\"key:0:a\" dst=\"/event/lshoulder\" />\n"
		"\t<MAP src=\"key:0:s\" dst=\"/event/rshoulder\" />\n"
		"\t<MAP src=\"key:0:left shift\" dst=\"/event/select\" />\n"
		"\t<MAP src=\"key:0:d\" dst=\"/event/x\" />\n"
		"\t<MAP src=\"key:0:f\" dst=\"/event/y\" />\n"
		"\t<MAP src=\"key:0:return\" dst=\"/event/start\" />\n"
		"\t<MAP src=\"key:0:up\" dst=\"/event/up\" />\n"
		"\t<MAP src=\"key:0:down\" dst=\"/event/down\" />\n"
		"\t<MAP src=\"key:0:left\" dst=\"/event/left\" />\n"
		"\t<MAP src=\"key:0:right\" dst=\"/event/right\" />\n"
		"</MAPPINGS>\n") ;
	// el proyecto de Chancho que vive dentro de Live (sus pistas son las de Live)
	juce::File proj = root.getChildFile("live").getChildFile("chancho_Live") ;
	proj.getChildFile("samples").createDirectory() ;
	root.getChildFile("last_project").replaceWithText(proj.getFullPathName()) ;
}

std::string shortName(const std::string &n) {
	return n.compare(0, 7, "Sintes/") == 0 ? n.substr(7) : n ;
}

}

juce::File ChanchoSinte::Raiz() {
	return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("Chancho") ;
}

ChanchoSinte::ChanchoSinte()
	: AudioProcessor(BusesProperties().withOutput("Salida", juce::AudioChannelSet::stereo(), true)),
	  vista_(std::make_shared<Vista>()) {
	static std::once_flag once ;
	std::call_once(once, [] { prepararRaiz(Raiz()) ; }) ;
	bool up = ChanchoWorld::Start(Raiz().getFullPathName().toStdString()) ;
	{
		std::lock_guard<std::mutex> g(trackLock) ;
		for (int i = 0; i < 8; i++) if (!trackUsed[i]) { trackUsed[i] = true ; track_ = i ; break ; }
	}
	if (up && track_ >= 0) {
		SampleInstrument *si = nullptr ;
		int t = track_ ;
		ChanchoWorld::RunSync([&] { si = ChanchoWorld::TrackInstrument(t) ; }) ;
		if (si) synth_ = std::make_unique<ChanchoSynth>(si, track_) ;
	}
	RehacerLista() ;
	if (paramNames.empty()) paramNames = names_ ;
	juce::StringArray list ;
	for (auto &n : paramNames) list.add(juce::String::fromUTF8(shortName(n).c_str())) ;
	if (list.isEmpty()) list.add("(sin presets)") ;
	int first = 0 ;
	for (size_t i = 0; i < paramNames.size(); i++) if (paramNames[i].find("El espanto") != std::string::npos) first = (int)i ;
	preset_ = new juce::AudioParameterChoice(juce::ParameterID("preset", 1), "Preset", list, first) ;
	addParameter(preset_) ;
	preset_->addListener(this) ;
	if (first < (int)paramNames.size()) loadPreset(paramNames[(size_t)first]) ;
	crearParametros() ;
	startTimerHz(10) ;
}

// --- lo que ve Live: cada parámetro con su rango de Chancho; los tiempos en
// curva (el centro cerca del principio, como se mueven en Chancho) y la
// frecuencia por octavas
void ChanchoSinte::crearParametros() {
	leido_ = std::make_shared<Leido>() ;
	const auto &lp = ChanchoWorld::LiveParams() ;
	ids_.clear() ;
	for (auto &d : lp) ids_.push_back(d.id) ;
	std::vector<int> ahora = leerAhora() ;   // (que Live vea desde el principio lo que suena)
	pend_.reset(new std::atomic<float>[lp.size()]) ;
	for (size_t i = 0; i < lp.size(); i++) {
		const ChanchoWorld::LiveParam &d = lp[i] ;
		pend_[i] = std::numeric_limits<float>::quiet_NaN() ;
		juce::NormalisableRange<float> r ;
		float lo = (float)d.min, hi = (float)d.max ;
		if (d.log) {
			r = juce::NormalisableRange<float>(lo, hi,
				[](float a, float b, float x) { return a * std::pow(b / a, x) ; },
				[](float a, float b, float v) { return std::log(juce::jmax(a, v) / a) / std::log(b / a) ; },
				[](float, float, float v) { return std::round(v) ; }) ;
		} else if (d.axis >= 0) {
			r = juce::NormalisableRange<float>(-1.0f, 1.0f) ;
		} else {
			r = juce::NormalisableRange<float>(lo, hi, 1.0f) ;
			if (!strcmp(d.unit, "ms")) r.setSkewForCentre(hi / 10.0f) ;
		}
		float def = d.axis >= 0 ? 0.0f : juce::jlimit(lo, hi, i < ahora.size() ? (float)ahora[i] : 0.0f) ;
		int idx = (int)i ;
		auto *pr = new juce::AudioParameterFloat(juce::ParameterID(d.key, 1), d.name, r, def,
			juce::AudioParameterFloatAttributes().withStringFromValueFunction([this, idx](float v, int) { return texto(idx, v) ; })) ;
		addParameter(pr) ;
		pr->addListener(this) ;
		params_.push_back(pr) ;
	}
	visto_.assign(lp.size(), INT_MIN) ;
	for (size_t i = 0; i < ahora.size() && i < visto_.size(); i++) if (lp[i].axis < 0) visto_[i] = ahora[i] ;
}

// (en el hilo de Chancho, esperando) los valores de ahora, y los nombres de las macros
std::vector<int> ChanchoSinte::leerAhora() {
	struct R { std::vector<int> v ; std::string m[3] ; int eng = 0 ; } ;
	auto r = std::make_shared<R>() ;
	std::vector<uint32_t> ids = ids_ ;
	int t = track_ ;
	if (!synth_ || !ChanchoWorld::RunSync([r, ids, t] { ChanchoWorld::GetVars(t, ids, r->v) ; r->eng = ChanchoWorld::MacroNames(t, r->m) ; }, 2000))
		return {} ;
	{
		std::lock_guard<std::mutex> g(macroLock_) ;
		for (int k = 0; k < 3; k++) macro_[k] = r->m[k] ;
		motor_ = r->eng ;
	}
	return r->v ;
}

// otro sonido (un preset, el estado del set de Live): Live lo ve ya, sin esperar
void ChanchoSinte::sincronizar() {
	if (params_.empty()) return ;
	std::vector<int> v = leerAhora() ;
	const auto &lp = ChanchoWorld::LiveParams() ;
	for (size_t i = 0; i < v.size() && i < params_.size(); i++) {
		if (lp[i].axis >= 0) continue ;
		visto_[i] = v[i] ;
		float norm = params_[i]->convertTo0to1((float)v[i]) ;
		if (std::abs(norm - params_[i]->getValue()) < 1e-5f) continue ;
		ignoreParam_ = true ;
		params_[i]->setValueNotifyingHost(norm) ;
		ignoreParam_ = false ;
	}
}

juce::String ChanchoSinte::texto(int i, float v) {
	const auto &lp = ChanchoWorld::LiveParams() ;
	if (i < 0 || i >= (int)lp.size()) return {} ;
	const ChanchoWorld::LiveParam &d = lp[(size_t)i] ;
	if (d.axis >= 0) return juce::String((int)std::lround(v * 100)) ;
	int n = (int)std::lround(v) ;
	juce::String u = juce::String::fromUTF8(d.unit) ;
	if (i < 3) {   // las macros: con el nombre (y como se ven) en este motor
		std::lock_guard<std::mutex> g(macroLock_) ;
		juce::String nm = juce::String::fromUTF8(macro_[i].c_str()), val(n) ;
		if (i == 0 && (motor_ == 0 || motor_ == 10 || motor_ == 11)) val = juce::String((n + 1) / 2) + "ct" ;   // (analogo, cuerdas, chip: en cents)
		if (i == 2 && motor_ == 11) val = juce::String::fromUTF8(PlaitsVoice::ChipShapeName(n)) ;   // (chip: la forma por su nombre)
		return nm.isEmpty() ? val : nm + " " + val ;
	}
	if (!strcmp(d.key, "filtro")) { static const char *f[3] = {"LP", "BP", "HP"} ; return f[juce::jlimit(0, 2, n)] ; }
	if (!strcmp(d.key, "pan")) return n == 0 ? juce::String("C") : n < 0 ? "L" + juce::String(-n) : "R" + juce::String(n) ;
	if (d.log) return n >= 10000 ? juce::String((int)std::lround(n / 1000.0)) + " kHz" : n >= 1000 ? juce::String(n / 1000.0, 1) + " kHz" : juce::String(n) + " Hz" ;
	if (u == "st" || !strcmp(d.key, "vol")) return (n > 0 ? "+" : "") + juce::String(n) + " " + u ;
	return u.isEmpty() ? juce::String(n) : juce::String(n) + " " + u ;
}

// cada décima de segundo: lo que cambió en Chancho (el mouse, el preset, la
// consola...) se le avisa a Live, para que lo grabe como automatización
void ChanchoSinte::timerCallback() {
	if (!synth_ || params_.empty()) return ;
	{
		std::lock_guard<std::mutex> g(leido_->m) ;
		if (leido_->nuevo) {
			leido_->nuevo = false ;
			{
				std::lock_guard<std::mutex> g2(macroLock_) ;
				for (int k = 0; k < 3; k++) macro_[k] = leido_->macro[k] ;
				motor_ = leido_->motor ;
			}
			const auto &lp = ChanchoWorld::LiveParams() ;
			for (size_t i = 0; i < lp.size() && i < leido_->v.size(); i++) {
				if (lp[i].axis >= 0) continue ;   // (las palancas: las avisa Empujar)
				int v = leido_->v[i] ;
				if (v == visto_[i]) continue ;
				bool primera = visto_[i] == INT_MIN ;
				visto_[i] = v ;
				if (!std::isnan(pend_[i].load())) continue ;   // (Live lo está moviendo)
				auto *pr = params_[i] ;
				float norm = pr->convertTo0to1((float)v) ;
				if (std::abs(norm - pr->getValue()) < 1e-5f) continue ;
				ignoreParam_ = true ;
				if (!primera) pr->beginChangeGesture() ;
				pr->setValueNotifyingHost(norm) ;
				if (!primera) pr->endChangeGesture() ;
				ignoreParam_ = false ;
			}
		}
	}
	if (leyendo_.exchange(true)) return ;
	std::shared_ptr<Leido> l = leido_ ;
	std::vector<uint32_t> ids = ids_ ;
	int t = track_ ;
	ChanchoSinte *self = this ;
	(void)self ;
	std::atomic<bool> *flag = &leyendo_ ;
	ChanchoWorld::Run([l, ids, t, flag] {
		std::vector<int> v ;
		ChanchoWorld::GetVars(t, ids, v) ;
		std::string m[3] ;
		int eng = ChanchoWorld::MacroNames(t, m) ;
		{
			std::lock_guard<std::mutex> g(l->m) ;
			l->v = v ;
			l->motor = eng ;
			for (int k = 0; k < 3; k++) l->macro[k] = m[k] ;
			l->nuevo = true ;
		}
		flag->store(false) ;
	}) ;
}

ChanchoSinte::~ChanchoSinte() {
	stopTimer() ;
	// (lo que quedó en la cola de Chancho apunta a leyendo_: esperar a que pase)
	for (int i = 0; i < 100 && leyendo_.load(); i++) juce::Thread::sleep(10) ;
	preset_->removeListener(this) ;
	for (auto *p : params_) p->removeListener(this) ;
	cancelPendingUpdate() ;
	{
		juce::ScopedLock sl(lock_) ;
		synth_.reset() ;
	}
	if (track_ >= 0) {
		std::lock_guard<std::mutex> g(trackLock) ;
		trackUsed[track_] = false ;
	}
}

juce::AudioProcessorEditor *ChanchoSinte::createEditor() { return crearVentana(*this) ; }

const char *ChanchoSinte::NombreEtiqueta(int t) { return InstrumentPresets::TagName(t) ; }

void ChanchoSinte::RehacerLista() {
	names_ = synth_ || ChanchoWorld::Ready() ? ChanchoSynth::SynthPresets() : std::vector<std::string>() ;
	// la etiqueta de cada uno (lee sus preset.xml: en el hilo de Chancho)
	auto tg = std::make_shared<std::vector<int>>() ;
	std::vector<std::string> ns = names_ ;
	if (ChanchoWorld::RunSync([tg, ns] { for (auto &n : ns) tg->push_back(InstrumentPresets::TagOf(n)) ; }, 4000) && tg->size() == ns.size())
		tags_ = *tg ;
	else tags_.assign(names_.size(), (int)InstrumentPresets::TAG_OTHER) ;
}

void ChanchoSinte::prepareToPlay(double sampleRate, int blockSize) {
	ratio_ = 44100.0 / sampleRate ;   // cuadros del motor por cuadro de Live
	direct_ = std::abs(sampleRate - 44100.0) < 0.5 ;
	for (auto &f : fifo_) { f.clear() ; f.reserve((size_t)(blockSize * 4 + 4096)) ; }
	for (auto &i : interp_) i.reset() ;
	tmp_.assign((size_t)(blockSize * 4 + 4096) * 2, 0.0f) ;
	setLatencySamples(direct_ ? 0 : (int)std::ceil(interp_[0].getBaseLatency() / ratio_)) ;
}

void ChanchoSinte::renderEngine(int frames) {
	if ((int)tmp_.size() < frames * 2) tmp_.resize((size_t)frames * 2) ;
	synth_->Render(tmp_.data(), frames) ;
}

void ChanchoSinte::processBlock(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &midi) {
	juce::ScopedNoDenormals nd ;
	const int n = buffer.getNumSamples() ;
	juce::ScopedTryLock tl(lock_) ;
	if (!tl.isLocked() || !synth_) { buffer.clear() ; return ; }
	if (auto *ph = getPlayHead()) {
		if (auto pos = ph->getPosition()) {
			if (auto bpm = pos->getBpm()) synth_->SetTempo(*bpm) ;
			if (pos->getIsPlaying())
				if (auto ppq = pos->getPpqPosition()) synth_->SetSongBeats(*ppq) ;
		}
	}
	for (const auto m : midi) {   // (al inicio del bloque, como el teclado en Chancho)
		const auto msg = m.getMessage() ;
		if (msg.isNoteOn()) synth_->NoteOn(msg.getNoteNumber(), msg.getVelocity()) ;
		else if (msg.isNoteOff()) synth_->NoteOff(msg.getNoteNumber()) ;
		else if (msg.isAllNotesOff() || msg.isAllSoundOff()) synth_->AllNotesOff() ;
	}
	float *L = buffer.getWritePointer(0) ;
	float *R = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr ;
	if (direct_) {   // Live a 44.1 kHz: lo mismo que la consola, cuadro por cuadro
		renderEngine(n) ;
		for (int i = 0; i < n; i++) {
			L[i] = tmp_[(size_t)(2 * i)] ;
			if (R) R[i] = tmp_[(size_t)(2 * i + 1)] ;
		}
		return ;
	}
	const int need = (int)std::ceil(n * ratio_) + 8 ;
	while ((int)fifo_[0].size() < need) {
		const int chunk = 64 ;
		renderEngine(chunk) ;
		for (int i = 0; i < chunk; i++) {
			fifo_[0].push_back(tmp_[(size_t)(2 * i)]) ;
			fifo_[1].push_back(tmp_[(size_t)(2 * i + 1)]) ;
		}
	}
	const int used = interp_[0].process(ratio_, fifo_[0].data(), L, n) ;
	if (R) interp_[1].process(ratio_, fifo_[1].data(), R, n) ;
	for (auto &f : fifo_) f.erase(f.begin(), f.begin() + used) ;
}

void ChanchoSinte::getStateInformation(juce::MemoryBlock &dest) {
	if (!synth_) return ;
	std::string state ;
	ChanchoSynth *s = synth_.get() ;
	ChanchoWorld::RunSync([&] { state = s->State() ; }) ;
	juce::XmlElement x("CHANCHOSINTE") ;
	x.setAttribute("preset", juce::String::fromUTF8(current_.c_str())) ;
	x.addTextElement(juce::String::fromUTF8(state.c_str())) ;
	copyXmlToBinary(x, dest) ;
}

void ChanchoSinte::setStateInformation(const void *data, int size) {
	std::unique_ptr<juce::XmlElement> x(getXmlFromBinary(data, size)) ;
	if (!x || !x->hasTagName("CHANCHOSINTE") || !synth_) return ;
	current_ = x->getStringAttribute("preset").toStdString() ;
	std::string state = x->getAllSubText().toStdString() ;
	ChanchoSynth *s = synth_.get() ;
	int t = track_ ;
	ChanchoWorld::RunSync([&] { s->SetState(state) ; ChanchoWorld::Refresh(t) ; }) ;
	sincronizar() ;
}

bool ChanchoSinte::loadPreset(const std::string &name) {
	if (!synth_) return false ;
	bool ok = false ;
	ChanchoSynth *s = synth_.get() ;
	int t = track_ ;
	ChanchoWorld::RunSync([&] { ok = s->LoadPreset(name) ; ChanchoWorld::Refresh(t) ; }) ;
	if (ok) { current_ = name ; sincronizar() ; }
	return ok ;
}

int ChanchoSinte::PresetActual() const {
	for (size_t i = 0; i < names_.size(); i++) if (names_[i] == current_) return (int)i ;
	return -1 ;
}

void ChanchoSinte::CargarPreset(const std::string &name) {
	Abrir() ;
	bool ok = loadPreset(name) ;
	Cerrar() ;
	if (!ok) return ;
	for (size_t i = 0; i < paramNames.size(); i++) {
		if (paramNames[i] != name) continue ;
		ignoreParam_ = true ;   // (ya está cargado: que el parámetro solo lo refleje)
		preset_->beginChangeGesture() ;
		*preset_ = (int)i ;
		preset_->endChangeGesture() ;
		ignoreParam_ = false ;
	}
}

int ChanchoSinte::EtiquetaActual() const {
	int i = PresetActual() ;
	return i >= 0 ? Etiqueta(i) : tagActual_ ;   // (ya no está en la lista: la que tenía)
}

// el siguiente (o el de antes) de su misma etiqueta
void ChanchoSinte::PasoPreset(int d) {
	if (names_.empty()) return ;
	int n = (int)names_.size(), i = PresetActual(), tg = EtiquetaActual() ;
	if (i < 0) i = d > 0 ? n - 1 : 0 ;
	for (int k = 1; k <= n; k++) {
		int j = ((i + d * k) % n + n) % n ;
		if (Etiqueta(j) == tg) { CargarPreset(names_[(size_t)j]) ; return ; }
	}
}

bool ChanchoSinte::ExistePreset(const std::string &carpeta, const std::string &name) const {
	juce::String full = juce::String::fromUTF8(("Sintes/" + (carpeta.empty() ? std::string("Mis sonidos") : carpeta) + "/" + name).c_str()) ;
	for (auto &n : names_) if (juce::String::fromUTF8(n.c_str()).equalsIgnoreCase(full)) return true ;
	return false ;
}

std::string ChanchoSinte::NombreLibre(const std::string &carpeta, const std::string &name) const {
	juce::String base = juce::String::fromUTF8(name.c_str()).trim() ;
	juce::String ult = base.fromLastOccurrenceOf(" ", false, false) ;
	if (base.containsChar(' ') && ult.isNotEmpty() && ult.containsOnly("0123456789")) base = base.upToLastOccurrenceOf(" ", false, false) ;
	for (int i = 2; i < 1000; i++) {
		std::string n = (base + " " + juce::String(i)).toStdString() ;
		if (!ExistePreset(carpeta, n)) return n ;
	}
	return base.toStdString() ;
}

bool ChanchoSinte::SePuedeBorrar() const {
	return !current_.empty() && current_.compare(0, 10, "Sintes/DX/") != 0 && PresetActual() >= 0 ;
}

bool ChanchoSinte::BorrarPreset() {
	if (!SePuedeBorrar()) return false ;
	bool ok = false ;
	std::string n = current_ ;
	ChanchoWorld::RunSync([&ok, n] { ok = InstrumentPresets::Remove(n) ; }) ;
	if (ok) { tagActual_ = EtiquetaActual() ; RehacerLista() ; }
	return ok ;
}

std::vector<std::string> ChanchoSinte::Carpetas() const {
	std::vector<std::string> v ;
	for (auto &d : Raiz().getChildFile("presets").getChildFile("Sintes").findChildFiles(juce::File::findDirectories, false)) {
		std::string n = d.getFileName().toStdString() ;
		if (n == "DX" || n.empty() || n[0] == '.') continue ;   // (DX: los de fábrica)
		if (d.getChildFile("preset.xml").existsAsFile()) continue ;   // (un sonido suelto, no una carpeta)
		v.push_back(n) ;
	}
	if (std::find(v.begin(), v.end(), "Mis sonidos") == v.end()) v.push_back("Mis sonidos") ;
	std::sort(v.begin(), v.end()) ;
	return v ;
}

std::string ChanchoSinte::CarpetaActual() const {
	// Sintes/<carpeta>/<nombre>
	if (current_.compare(0, 7, "Sintes/") != 0) return "" ;
	std::string r = current_.substr(7) ;
	size_t sl = r.find('/') ;
	if (sl == std::string::npos) return "" ;
	std::string c = r.substr(0, sl) ;
	return c == "DX" ? "" : c ;
}

void ChanchoSinte::Empujar(int axis, float v) {
	if (!synth_ || axis < 0 || axis > 3) return ;
	empujado_[axis] = v ;
	int t = track_ ;
	ChanchoWorld::Run([t, axis, v] { ChanchoWorld::Stick(t, axis, v) ; }) ;
	// Live también lo ve (y lo graba)
	const auto &lp = ChanchoWorld::LiveParams() ;
	for (size_t i = 0; i < lp.size(); i++)
		if (lp[i].axis == axis && i < params_.size()) {
			ignoreParam_ = true ;
			params_[i]->beginChangeGesture() ;
			params_[i]->setValueNotifyingHost(params_[i]->convertTo0to1(v)) ;
			params_[i]->endChangeGesture() ;
			ignoreParam_ = false ;
		}
}

bool ChanchoSinte::GuardarPreset(const std::string &carpeta, const std::string &name, int etiqueta) {
	if (!synth_ || name.empty()) return false ;
	if (etiqueta >= 0 && etiqueta < InstrumentPresets::TAG_COUNT) {   // (va en el preset)
		int t = track_ ;
		ChanchoWorld::RunSync([t, etiqueta] { ChanchoWorld::SetVar(t, SIP_S_TAG, etiqueta) ; }) ;
	}
	std::string full = "Sintes/" + (carpeta.empty() ? std::string("Mis sonidos") : carpeta) + "/" + name ;
	bool ok = false ;
	ChanchoSynth *s = synth_.get() ;
	ChanchoWorld::RunSync([&] { ok = s->SavePreset(full) ; }) ;
	if (ok) {
		current_ = full ;
		RehacerLista() ;
	}
	return ok ;
}

void ChanchoSinte::PedirDibujos() {
	if (!synth_ || vista_->busy.exchange(true)) return ;
	std::shared_ptr<Vista> v = vista_ ;
	int t = track_ ;
	ChanchoWorld::Run([v, t] {
		ChanchoWorld::Panels p ;
		ChanchoWorld::Capture(t, p) ;
		{
			std::lock_guard<std::mutex> g(v->m) ;
			unsigned sr = v->p.serial ;
			v->p = std::move(p) ;
			v->p.serial = sr + 1 ;
		}
		v->serial++ ;
		v->busy = false ;
	}) ;
}

void ChanchoSinte::Tecla(const char *sdlName, bool down) {
	if (!synth_) return ;
	int t = track_ ;
	// (antes, que Chancho esté en esta pista: la tecla es para su instrumento)
	if (down) ChanchoWorld::Run([t] { ChanchoWorld::GoDrawing(t, -1) ; }) ;
	ChanchoWorld::Key(sdlName, down) ;
}

// --- lo que hace el mouse (en el hilo de Chancho; luego se vuelve a dibujar)
void ChanchoSinte::Mover(int k, uint32_t id, int mask, int n) {
	if (!synth_ || n <= 0) return ;
	int t = track_ ;
	ChanchoWorld::Run([t, k, id, mask, n] { ChanchoWorld::Nudge(t, k, id, mask, n) ; }) ;
	PedirDibujos() ;
}

void ChanchoSinte::Monto(int src, int dest, int amt) {
	if (!synth_) return ;
	int t = track_ ;
	ChanchoWorld::Run([t, src, dest, amt] { ChanchoWorld::SetModAmount(t, src, dest, amt) ; }) ;
	PedirDibujos() ;
}

void ChanchoSinte::PasoMod(int src, bool rate, int d) {
	if (!synth_ || !d) return ;
	int t = track_ ;
	ChanchoWorld::Run([t, src, rate, d] { ChanchoWorld::StepMod(t, src, rate, d) ; }) ;
	PedirDibujos() ;
}

void ChanchoSinte::PorDefecto(uint32_t id) {
	if (!synth_) return ;
	int t = track_ ;
	ChanchoWorld::Run([t, id] { ChanchoWorld::ResetVar(t, id) ; }) ;
	PedirDibujos() ;
}

void ChanchoSinte::Fijar(uint32_t id, int v) {
	if (!synth_) return ;
	int t = track_ ;
	ChanchoWorld::Run([t, id, v] { ChanchoWorld::SetVar(t, id, v) ; }) ;
	PedirDibujos() ;
}

void ChanchoSinte::ElegirMod(int k, int src, int dest) {
	if (!synth_) return ;
	int t = track_ ;
	ChanchoWorld::Run([t, k, src, dest] { ChanchoWorld::ModSelect(t, k, src, dest) ; }) ;
	PedirDibujos() ;
}

std::vector<std::string> ChanchoSinte::Temas() {
	std::vector<std::string> v ;
	for (auto &f : juce::File(Raiz()).getChildFile("temas").findChildFiles(juce::File::findFiles, false, "*.xml"))
		v.push_back(f.getFileNameWithoutExtension().toStdString()) ;
	std::sort(v.begin(), v.end()) ;
	return v ;
}

std::string ChanchoSinte::TemaActual() {
	std::string t ;
	ChanchoWorld::RunSync([&t] { t = ChanchoWorld::Theme() ; }, 1000) ;
	return t ;
}

void ChanchoSinte::PalElegir(int k, int i) {
	if (!synth_) return ;
	int t = track_ ;
	ChanchoWorld::Run([t, k, i] { ChanchoWorld::PalSelect(t, k, i) ; }) ;
	PedirDibujos() ;
}

int ChanchoSinte::PalEje(int k, int i) {
	if (!synth_) return -1 ;
	int t = track_ ;
	auto r = std::make_shared<int>(-1) ;
	ChanchoWorld::RunSync([t, k, i, r] { *r = ChanchoWorld::PalAxis(t, k, i) ; }, 1000) ;
	PedirDibujos() ;
	return *r ;
}

void ChanchoSinte::PalExtremo(int k, bool hi) {
	if (!synth_) return ;
	int t = track_ ;
	ChanchoWorld::Run([t, k, hi] { ChanchoWorld::PalEdge(t, k, hi) ; }) ;
	PedirDibujos() ;
}

void ChanchoSinte::PalInvertir(int k) {
	if (!synth_) return ;
	int t = track_ ;
	ChanchoWorld::Run([t, k] { ChanchoWorld::PalInvert(t, k) ; }) ;
	PedirDibujos() ;
}

void ChanchoSinte::PalQuitar(int k, int i) {
	if (!synth_) return ;
	int t = track_ ;
	ChanchoWorld::Run([t, k, i] { ChanchoWorld::PalRemove(t, k, i) ; }) ;
	PedirDibujos() ;
}

void ChanchoSinte::CambiarTema(const std::string &n) {
	ChanchoWorld::Run([n] { ChanchoWorld::SetTheme(n) ; }) ;
	PedirDibujos() ;
}

void ChanchoSinte::Palanca(int axis, uint32_t id, std::function<void(bool)> hecho) {
	if (!synth_) return ;
	int t = track_ ;
	ChanchoWorld::Run([t, axis, id, hecho] {
		bool ok = ChanchoWorld::AddStick(t, axis, id) ;
		juce::MessageManager::callAsync([hecho, ok] { if (hecho) hecho(ok) ; }) ;
	}) ;
	PedirDibujos() ;
}

void ChanchoSinte::IrADibujo(int k) {
	if (!synth_) return ;
	int t = track_ ;
	ChanchoWorld::Run([t, k] { ChanchoWorld::GoDrawing(t, k) ; }) ;
}

// --- deshacer: el sonido entero ("nombre=valor", lo mismo que guarda Live)
bool ChanchoSinte::foto(Foto &f) {
	if (!synth_) return false ;
	auto s = std::make_shared<std::string>() ;
	ChanchoSynth *sy = synth_.get() ;
	if (!ChanchoWorld::RunSync([s, sy] { *s = sy->State() ; }, 1000)) return false ;
	f.estado = *s ;
	f.preset = current_ ;
	return !f.estado.empty() ;
}

void ChanchoSinte::Abrir() {
	if (abierto_++ > 0) return ;
	if (!foto(gesto_)) gesto_ = {} ;
}

void ChanchoSinte::Cerrar() {
	if (abierto_ <= 0) return ;
	if (--abierto_ > 0 || gesto_.estado.empty()) return ;
	Foto f ;
	if (!foto(f) || (f.estado == gesto_.estado && f.preset == gesto_.preset)) return ;
	deshacer_.push_back(gesto_) ;
	if (deshacer_.size() > 64) deshacer_.erase(deshacer_.begin()) ;
	rehacer_.clear() ;
	gesto_ = {} ;
}

bool ChanchoSinte::Deshacer(bool rehacer) {
	std::vector<Foto> &de = rehacer ? rehacer_ : deshacer_ ;
	std::vector<Foto> &a = rehacer ? deshacer_ : rehacer_ ;
	if (de.empty() || !synth_ || abierto_ > 0) return false ;
	Foto ahora ;
	if (!foto(ahora)) return false ;
	Foto f = de.back() ;
	de.pop_back() ;
	a.push_back(ahora) ;
	auto st = std::make_shared<std::string>(f.estado) ;
	ChanchoSynth *s = synth_.get() ;
	int t = track_ ;
	ChanchoWorld::RunSync([st, s, t] { s->SetState(*st) ; ChanchoWorld::Refresh(t) ; }, 2000) ;
	current_ = f.preset ;
	for (size_t i = 0; i < paramNames.size(); i++) {   // (el preset de Live: que lo refleje)
		if (paramNames[i] != current_) continue ;
		ignoreParam_ = true ;
		*preset_ = (int)i ;
		ignoreParam_ = false ;
	}
	sincronizar() ;
	PedirDibujos() ;
	return true ;
}

// (Live: desde su hilo de audio o desde la ventana de Live)
void ChanchoSinte::parameterValueChanged(int index, float value) {
	if (ignoreParam_ && juce::MessageManager::getInstance()->isThisTheMessageThread()) return ;
	if (index == preset_->getParameterIndex()) {
		wanted_ = preset_->getIndex() ;
		triggerAsyncUpdate() ;
		return ;
	}
	for (size_t i = 0; i < params_.size(); i++)
		if (params_[i]->getParameterIndex() == index) {
			pend_[i] = params_[i]->convertFrom0to1(value) ;
			triggerAsyncUpdate() ;
			return ;
		}
}

void ChanchoSinte::handleAsyncUpdate() {
	int w = wanted_.exchange(-1) ;
	if (w >= 0 && w < (int)paramNames.size()) loadPreset(paramNames[(size_t)w]) ;
	// lo que movió Live, a Chancho
	const auto &lp = ChanchoWorld::LiveParams() ;
	int t = track_ ;
	for (size_t i = 0; i < params_.size() && i < lp.size(); i++) {
		float v = pend_[i].exchange(std::numeric_limits<float>::quiet_NaN()) ;
		if (std::isnan(v) || !synth_) continue ;
		if (lp[i].axis >= 0) {
			int ax = lp[i].axis ;
			empujado_[ax] = v ;
			ChanchoWorld::Run([t, ax, v] { ChanchoWorld::Stick(t, ax, v) ; }) ;
			continue ;
		}
		int n = (int)std::lround(v) ;
		visto_[i] = n ;   // (que no se le regrese a Live como si fuera nuevo)
		uint32_t id = lp[i].id ;
		ChanchoWorld::Run([t, id, n] { ChanchoWorld::SetVar(t, id, n) ; }) ;
	}
}

juce::AudioProcessor *JUCE_CALLTYPE createPluginFilter() { return new ChanchoSinte() ; }
