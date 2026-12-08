// trk2als: Chancho Sinte para Live. El sonido lo hace ChanchoSynth (el mismo
// código de la consola, a 44.1 kHz); aquí: las notas de Live, el tempo, los
// presets y pasar de 44.1 kHz a lo que use Live.
//
// Versión 0.1: sin ventana propia (Live muestra el preset como parámetro).
// La pantalla de la consola llega después.

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include "BinaryData.h"
#include "../engine/ChanchoSynth.h"
#include <atomic>
#include <cmath>

namespace {

// ~/Documents/Chancho: como la carpeta de Chancho en la consola (presets/ adentro)
juce::File chanchoRoot() {
	return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("Chancho") ;
}

void bootOnce() {
	static bool done = false ;
	if (done) return ;
	done = true ;
	juce::File root = chanchoRoot() ;
	root.createDirectory() ;
	// la primera vez: los presets de sinte que trae el plugin
	if (!root.getChildFile("presets").getChildFile("Sintes").isDirectory()) {
		juce::MemoryInputStream in(BinaryData::presets_zip, BinaryData::presets_zipSize, false) ;
		juce::ZipFile zip(in) ;
		zip.uncompressTo(root.getChildFile("presets"), false) ;
	}
	ChanchoEngine::Boot(root.getFullPathName().toRawUTF8()) ;
}

}

class ChanchoSinte : public juce::AudioProcessor, private juce::AudioProcessorParameter::Listener, private juce::AsyncUpdater {
public:
	ChanchoSinte()
		: AudioProcessor(BusesProperties().withOutput("Salida", juce::AudioChannelSet::stereo(), true)) {
		bootOnce() ;
		synth_ = std::make_unique<ChanchoSynth>() ;
		std::vector<std::string> names = ChanchoSynth::SynthPresets() ;
		juce::StringArray list ;
		for (auto &n : names) { names_.push_back(n) ; list.add(juce::String::fromUTF8(shortName(n).c_str())) ; }
		if (list.isEmpty()) list.add("(sin presets)") ;
		int first = 0 ;
		for (size_t i = 0; i < names_.size(); i++) if (names_[i].find("El espanto") != std::string::npos) first = (int)i ;
		preset_ = new juce::AudioParameterChoice(juce::ParameterID("preset", 1), "Preset", list, first) ;
		addParameter(preset_) ;
		preset_->addListener(this) ;
		loadPreset(first) ;
	}

	~ChanchoSinte() override {
		preset_->removeListener(this) ;
		cancelPendingUpdate() ;
	}

	const juce::String getName() const override { return "Chancho Sinte" ; }
	bool acceptsMidi() const override { return true ; }
	bool producesMidi() const override { return false ; }
	double getTailLengthSeconds() const override { return 2.0 ; }
	int getNumPrograms() override { return 1 ; }
	int getCurrentProgram() override { return 0 ; }
	void setCurrentProgram(int) override {}
	const juce::String getProgramName(int) override { return {} ; }
	void changeProgramName(int, const juce::String &) override {}
	bool hasEditor() const override { return false ; }
	juce::AudioProcessorEditor *createEditor() override { return nullptr ; }

	bool isBusesLayoutSupported(const BusesLayout &l) const override {
		return l.getMainOutputChannelSet() == juce::AudioChannelSet::stereo() ;
	}

	void prepareToPlay(double sampleRate, int blockSize) override {
		rate_ = sampleRate ;
		ratio_ = ChanchoEngine::RATE / sampleRate ;   // cuadros del motor por cuadro de Live
		direct_ = std::abs(sampleRate - ChanchoEngine::RATE) < 0.5 ;
		for (auto &f : fifo_) { f.clear() ; f.reserve((size_t)(blockSize * 4 + 4096)) ; }
		for (auto &i : interp_) i.reset() ;
		tmp_.assign((size_t)(blockSize * 4 + 4096) * 2, 0.0f) ;
		// (lo que se atrasa al cambiar de frecuencia: se le avisa a Live)
		setLatencySamples(direct_ ? 0 : (int)std::ceil(interp_[0].getBaseLatency() / ratio_)) ;
	}

	void releaseResources() override {}

	void processBlock(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &midi) override {
		juce::ScopedNoDenormals nd ;
		const int n = buffer.getNumSamples() ;
		juce::ScopedTryLock tl(lock_) ;
		if (!tl.isLocked()) { buffer.clear() ; return ; }   // (cargando un preset)

		if (auto *ph = getPlayHead()) {
			if (auto pos = ph->getPosition()) {
				if (auto bpm = pos->getBpm()) synth_->SetTempo(*bpm) ;
				if (pos->getIsPlaying())
					if (auto ppq = pos->getPpqPosition()) synth_->SetSongBeats(*ppq) ;
			}
		}
		// v0.1: las notas entran al inicio del bloque (como el teclado en Chancho)
		for (const auto m : midi) {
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
		// a otra frecuencia: lo del motor a una cola y de ahí, interpolado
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

	void getStateInformation(juce::MemoryBlock &dest) override {
		juce::ScopedLock sl(lock_) ;
		juce::XmlElement x("CHANCHOSINTE") ;
		x.setAttribute("preset", juce::String::fromUTF8(current_.c_str())) ;
		x.addTextElement(juce::String::fromUTF8(synth_->State().c_str())) ;
		copyXmlToBinary(x, dest) ;
	}

	void setStateInformation(const void *data, int size) override {
		std::unique_ptr<juce::XmlElement> x(getXmlFromBinary(data, size)) ;
		if (!x || !x->hasTagName("CHANCHOSINTE")) return ;
		juce::ScopedLock sl(lock_) ;
		current_ = x->getStringAttribute("preset").toStdString() ;
		synth_->SetState(x->getAllSubText().toStdString()) ;
	}

private:
	std::unique_ptr<ChanchoSynth> synth_ ;
	std::vector<std::string> names_ ;
	std::string current_ ;
	juce::AudioParameterChoice *preset_ = nullptr ;
	juce::CriticalSection lock_ ;
	double rate_ = 44100, ratio_ = 1 ;
	bool direct_ = true ;
	std::vector<float> fifo_[2] ;
	juce::WindowedSincInterpolator interp_[2] ;
	std::vector<float> tmp_ ;
	std::atomic<int> wanted_ { -1 } ;

	static std::string shortName(const std::string &n) {
		// "Sintes/DX/Bajos/Bajo 1" -> "DX/Bajos/Bajo 1"
		return n.compare(0, 7, "Sintes/") == 0 ? n.substr(7) : n ;
	}

	void renderEngine(int frames) {
		if ((int)tmp_.size() < frames * 2) tmp_.resize((size_t)frames * 2) ;
		synth_->Render(tmp_.data(), frames) ;
	}

	void loadPreset(int i) {
		if (i < 0 || i >= (int)names_.size()) return ;
		juce::ScopedLock sl(lock_) ;
		if (synth_->LoadPreset(names_[(size_t)i])) current_ = names_[(size_t)i] ;
	}

	// el preset cambió (desde Live o la automatización): se carga fuera del audio
	void parameterValueChanged(int, float) override {
		wanted_ = preset_->getIndex() ;
		triggerAsyncUpdate() ;
	}
	void parameterGestureChanged(int, bool) override {}
	void handleAsyncUpdate() override {
		int w = wanted_.exchange(-1) ;
		if (w >= 0) loadPreset(w) ;
	}
} ;

juce::AudioProcessor *JUCE_CALLTYPE createPluginFilter() { return new ChanchoSinte() ; }
