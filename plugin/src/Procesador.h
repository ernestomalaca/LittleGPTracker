#pragma once
// trk2als: Chancho Sinte para Live: cada instancia es una pista de Chancho
// (Chancho corre entero dentro del plugin, ver world/). El sonido lo hace
// ChanchoSynth con el instrumento de esa pista; la ventana muestra sus
// pantallas tal cual las dibuja Chancho.

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include "../engine/ChanchoSynth.h"
#include "../world/ChanchoWorld.h"
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class ChanchoSinte : public juce::AudioProcessor, private juce::AudioProcessorParameter::Listener, private juce::AsyncUpdater, private juce::Timer {
public:
	ChanchoSinte() ;
	~ChanchoSinte() override ;

	const juce::String getName() const override { return "Chancho Sinte" ; }
	bool acceptsMidi() const override { return true ; }
	bool producesMidi() const override { return false ; }
	double getTailLengthSeconds() const override { return 2.0 ; }
	int getNumPrograms() override { return 1 ; }
	int getCurrentProgram() override { return 0 ; }
	void setCurrentProgram(int) override {}
	const juce::String getProgramName(int) override { return {} ; }
	void changeProgramName(int, const juce::String &) override {}
	bool hasEditor() const override { return true ; }
	juce::AudioProcessorEditor *createEditor() override ;
	bool isBusesLayoutSupported(const BusesLayout &l) const override {
		return l.getMainOutputChannelSet() == juce::AudioChannelSet::stereo() ;
	}
	void prepareToPlay(double sampleRate, int blockSize) override ;
	void releaseResources() override {}
	void processBlock(juce::AudioBuffer<float> &, juce::MidiBuffer &) override ;
	void getStateInformation(juce::MemoryBlock &) override ;
	void setStateInformation(const void *, int) override ;

	// --- para la ventana
	bool Vivo() const { return synth_ != nullptr ; }   // (Chancho arrancó y hay pista)
	int Pista() const { return track_ ; }
	struct Vista {   // lo último que se dibujó (lo comparte con el hilo de Chancho)
		std::mutex m ;
		ChanchoWorld::Panels p ;
		std::atomic<bool> busy { false } ;
		std::atomic<unsigned> serial { 0 } ;
	} ;
	std::shared_ptr<Vista> vista() { return vista_ ; }
	void PedirDibujos() ;
	void Tecla(const char *sdlName, bool down) ;
	void IrADibujo(int k) ;
	// el mouse: como A + flecha en una caja (k: el dibujo), un monto de MOD,
	// la forma / ritmo de una fuente, una palanca a una caja
	void Mover(int k, uint32_t id, int mask, int n) ;
	void Monto(int src, int dest, int amt) ;
	void PasoMod(int src, bool rate, int d) ;
	void Fijar(uint32_t id, int v) ;
	void PorDefecto(uint32_t id) ;   // (doble clic en una caja)
	// un pad XY que se queda donde se suelta (doble clic); otro doble clic: regresa
	bool PadFijo(int pad) const { return pad >= 0 && pad < 2 && fijo_[pad] ; }
	void FijarPad(int pad, bool on) { if (pad >= 0 && pad < 2) fijo_[pad] = on ; }
	void ElegirMod(int k, int src, int dest) ;
	// PALANCAS (en el dibujo k): elegir un renglón, su eje al siguiente (-1: ya
	// mueve 3), el desde / hasta al extremo, invertir, quitar
	void PalElegir(int k, int i) ;
	int PalEje(int k, int i) ;
	void PalExtremo(int k, bool hi) ;
	void PalInvertir(int k) ;
	void PalQuitar(int k, int i) ;
	std::vector<std::string> Temas() ;   // los de Documentos/Chancho/temas
	std::string TemaActual() ;
	void CambiarTema(const std::string &n) ;   // en MOD: la fuente (y destino) de las cajas de abajo   // una variable del sinte, directo (las envolventes)
	void Palanca(int axis, uint32_t id, std::function<void(bool)> hecho) ;
	// presets
	int NumPresets() const { return (int)names_.size() ; }
	int Etiqueta(int i) const { return i >= 0 && i < (int)tags_.size() ? tags_[(size_t)i] : 7 ; }   // (bass, lead... InstrumentPresets::TagName)
	int EtiquetaActual() const ;
	static const char *NombreEtiqueta(int t) ;
	bool SePuedeBorrar() const ;   // (los de fábrica, DX, no)
	bool BorrarPreset() ;          // el que suena (sigue sonando; ya no está en la lista)
	std::string Preset(int i) const { return i >= 0 && i < (int)names_.size() ? names_[(size_t)i] : "" ; }
	int PresetActual() const ;
	void PasoPreset(int d) ;   // (entre los de su misma etiqueta)
	void CargarPreset(const std::string &name) ;   // (y lo elige en el parámetro)
	bool GuardarPreset(const std::string &carpeta, const std::string &name, int etiqueta) ;  // en Sintes/<carpeta>/<name>
	bool ExistePreset(const std::string &carpeta, const std::string &name) const ;   // (sin importar mayúsculas)
	std::string NombreLibre(const std::string &carpeta, const std::string &name) const ;   // "X" -> "X 2"
	std::vector<std::string> Carpetas() const ;   // las de Sintes donde se guarda (sin las de fábrica: DX)
	std::string CarpetaActual() const ;           // la del sonido que suena ("" si es de fábrica)
	// una palanca empujada con el mouse (eje 0..3, -1..1; 0: se suelta). Live la ve
	void Empujar(int axis, float v) ;
	float Empujado(int axis) const { return axis >= 0 && axis < 4 ? empujado_[axis] : 0.0f ; }
	std::string Actual() const { return current_ ; }
	// deshacer / rehacer (⌘Z, ⇧⌘Z y los botones): una foto del sonido al
	// empezar un gesto (clic, teclas seguidas, la rueda); al terminarlo, si
	// algo cambió, queda un paso. Abrir / Cerrar se pueden anidar
	void Abrir() ;
	void Cerrar() ;
	bool Deshacer(bool rehacer) ;   // (false: no había nada)
	bool HayDeshacer(bool rehacer) const { return !(rehacer ? rehacer_ : deshacer_).empty() ; }
	void RehacerLista() ;
	static juce::File Raiz() ;

private:
	int track_ = -1 ;
	std::unique_ptr<ChanchoSynth> synth_ ;
	std::shared_ptr<Vista> vista_ ;
	std::vector<std::string> names_ ;
	std::vector<int> tags_ ;
	int tagActual_ = 7 ;
	bool fijo_[2] = {false, false} ;
	float empujado_[4] = {0, 0, 0, 0} ;
	std::string current_ ;
	struct Foto { std::string estado, preset ; } ;
	std::vector<Foto> deshacer_, rehacer_ ;
	Foto gesto_ ;
	int abierto_ = 0 ;
	bool foto(Foto &f) ;
	juce::AudioParameterChoice *preset_ = nullptr ;
	juce::CriticalSection lock_ ;
	double ratio_ = 1 ;
	bool direct_ = true ;
	std::vector<float> fifo_[2] ;
	juce::WindowedSincInterpolator interp_[2] ;
	std::vector<float> tmp_ ;
	std::atomic<int> wanted_ { -1 } ;
	bool ignoreParam_ = false ;
	// lo que ve Live: los parámetros automatizables (ChanchoWorld::LiveParams)
	std::vector<juce::RangedAudioParameter *> params_ ;
	std::vector<uint32_t> ids_ ;
	std::vector<int> visto_ ;                     // el último valor que se leyó de Chancho
	std::unique_ptr<std::atomic<float>[]> pend_ ; // lo que pidió Live (NaN: nada)
	std::atomic<bool> leyendo_ { false } ;
	struct Leido { std::mutex m ; std::vector<int> v ; std::string macro[3] ; int motor = 0 ; bool nuevo = false ; } ;
	std::shared_ptr<Leido> leido_ ;
	std::mutex macroLock_ ;
	std::string macro_[3] ;
	int motor_ = 0 ;
	void crearParametros() ;
	std::vector<int> leerAhora() ;
	void sincronizar() ;
	void timerCallback() override ;
	juce::String texto(int i, float v) ;

	void renderEngine(int frames) ;
	bool loadPreset(const std::string &name) ;
	void parameterValueChanged(int, float) override ;
	void parameterGestureChanged(int, bool) override {}
	void handleAsyncUpdate() override ;
} ;
