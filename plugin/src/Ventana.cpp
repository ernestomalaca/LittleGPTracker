// trk2als: la ventana de Chancho Sinte: todas las pantallas del sinte a la
// vez, tal cual las dibuja Chancho (en el orden de la flecha abajo), y un
// octavo cuadro para el preset y la consola. Las teclas son las de Chancho:
// flechas, Z = A, X = B, Shift = Select, Enter = Start, A / S = L / R,
// D / F = X / Y. Un clic en un dibujo lleva el cursor ahí.

#include "Procesador.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <map>

namespace {

const int CW = 320, CH = 224, G = 10 ;   // cada pantalla al tamaño de la consola (640 x 448 en Retina)
const juce::Colour NARANJA(0xffff8a1c) ;

// la consola en la red (chancho.local o la dirección que sale en Proyecto)
juce::File archivoConsola() { return ChanchoSinte::Raiz().getChildFile("consola.txt") ; }
juce::String direccionConsola() {
	juce::String s = archivoConsola().loadFileAsString().trim() ;
	return s.isEmpty() ? "chancho.local" : s ;
}
juce::URL api(const juce::String &dir, const juce::String &what) {
	juce::String base = dir.startsWith("http") ? dir : "http://" + dir ;
	return juce::URL(base + "/api/" + what) ;
}
// POST a mano: el de JUCE en Linux mete un \r\n de más antes del cuerpo
juce::String subir(const juce::String &dir, const juce::String &rel, const juce::MemoryBlock &mb) {
	juce::String hp = dir.fromFirstOccurrenceOf("://", false, false) ;
	if (hp.isEmpty()) hp = dir ;
	hp = hp.upToFirstOccurrenceOf("/", false, false) ;
	juce::String host = hp.upToFirstOccurrenceOf(":", false, false) ;
	int port = hp.contains(":") ? hp.fromFirstOccurrenceOf(":", false, false).getIntValue() : 80 ;
	juce::String target = "/api/put?path=" + juce::URL::addEscapeChars(rel, true) ;
	juce::StreamingSocket s ;
	if (!s.connect(host, port, 2500)) return {} ;
	juce::String h = "POST " + target + " HTTP/1.1\r\nHost: " + hp + "\r\nConnection: close\r\n"
	                 "Content-Type: application/octet-stream\r\nContent-Length: " + juce::String((juce::int64)mb.getSize()) + "\r\n\r\n" ;
	juce::MemoryBlock all ;
	all.append(h.toRawUTF8(), h.getNumBytesAsUTF8()) ;
	all.append(mb.getData(), mb.getSize()) ;
	const char *p = (const char *)all.getData() ;
	size_t left = all.getSize() ;
	while (left > 0) {
		int n = s.write(p, (int)juce::jmin<size_t>(left, 65536)) ;
		if (n <= 0) return {} ;
		p += n ; left -= (size_t)n ;
	}
	juce::MemoryOutputStream r ;
	char buf[4096] ;
	for (int i = 0 ; i < 200 ; i++) {
		if (s.waitUntilReady(true, 3000) <= 0) break ;
		int n = s.read(buf, sizeof(buf), false) ;
		if (n <= 0) break ;
		r.write(buf, (size_t)n) ;
	}
	return r.toString() ;
}

std::unique_ptr<juce::InputStream> abrir(const juce::URL &u) {
	return u.createInputStream(juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
	                               .withConnectionTimeoutMs(2500)) ;
}

} // namespace

class Ventana : public juce::AudioProcessorEditor, private juce::Timer {
public:
	explicit Ventana(ChanchoSinte &p) : AudioProcessorEditor(p), proc_(p) {
		setSize(4 * CW + 5 * G, 2 * CH + 3 * G) ;
		setWantsKeyboardFocus(true) ;
		setOpaque(true) ;
		startTimerHz(15) ;
		consola_ = direccionConsola() ;
		probar(true) ;   // calladito: si la consola contesta, el punto se pone verde
	}
	~Ventana() override { soltarTodo() ; }

	void paint(juce::Graphics &g) override {
		g.fillAll(fondo_.withMultipliedBrightness(0.93f)) ;
		if (!proc_.Vivo()) {
			g.setColour(juce::Colours::black) ;
			g.setFont(juce::Font(juce::FontOptions(20.0f))) ;
			g.drawText(juce::String::fromUTF8("Chancho no arrancó (revisa Documentos/Chancho)"), getLocalBounds(), juce::Justification::centred) ;
			return ;
		}
		g.setImageResamplingQuality(juce::Graphics::highResamplingQuality) ;
		for (int k = 0; k < 8; k++) {
			juce::Rectangle<int> r = celda(k) ;
			if (k < count_ && img_[k].isValid()) g.drawImage(img_[k], r.toFloat()) ;
			else if (k == count_ || (k == 7 && count_ >= 7)) pintarPreset(g, r) ;
			if (k == cur_ && k < count_) {
				g.setColour(NARANJA) ;
				g.drawRect(r.expanded(4), 4) ;
			}
		}
	}

	void mouseDown(const juce::MouseEvent &e) override {
		grabKeyboardFocus() ;
		for (int k = 0; k < 8; k++) {
			juce::Rectangle<int> r = celda(k) ;
			if (!r.contains(e.getPosition())) continue ;
			if (k < count_) { proc_.IrADibujo(k) ; return ; }
			if (k == count_ || k == 7) clicPreset(e.getPosition() - r.getPosition()) ;
			return ;
		}
	}

	bool keyPressed(const juce::KeyPress &k) override {
		const char *n = nombre(k.getKeyCode()) ;
		if (!n) return false ;
		if (!abajo_.count(k.getKeyCode())) {
			abajo_[k.getKeyCode()] = n ;
			proc_.Tecla(n, true) ;
		}
		return true ;
	}
	bool keyStateChanged(bool) override {
		for (auto it = abajo_.begin(); it != abajo_.end();) {
			if (!juce::KeyPress::isKeyCurrentlyDown(it->first)) {
				proc_.Tecla(it->second, false) ;
				it = abajo_.erase(it) ;
			} else ++it ;
		}
		return !abajo_.empty() ;
	}
	void modifierKeysChanged(const juce::ModifierKeys &m) override {
		if (m.isShiftDown() != shift_) {
			shift_ = m.isShiftDown() ;
			proc_.Tecla("Left Shift", shift_) ;
		}
	}
	void focusLost(FocusChangeType) override { soltarTodo() ; }

private:
	ChanchoSinte &proc_ ;
	juce::Image img_[8] ;
	int count_ = 0, cur_ = -1 ;
	unsigned serial_ = 0 ;
	juce::Colour fondo_ { 0xffefeee9 }, tinta_ { 0xff181818 } ;
	std::map<int, const char *> abajo_ ;
	bool shift_ = false ;
	juce::String consola_ ;
	int estado_ = 0 ;   // la consola: 0 no se sabe, 1 contesta, -1 no contesta
	juce::String aviso_ ;

	// un pedazo de la celda del preset (en coordenadas de 640 x 448) en la pantalla
	juce::Rectangle<int> zonaPreset(int x, int y, int w, int h) const {
		juce::Rectangle<int> c = celda(7) ;
		return localAreaToGlobal(juce::Rectangle<int>(c.getX() + x / 2, c.getY() + y / 2, w / 2, h / 2)) ;
	}

	juce::Rectangle<int> celda(int k) const {
		return { G + (k % 4) * (CW + G), G + (k / 4) * (CH + G), CW, CH } ;
	}

	static const char *nombre(int code) {
		if (code == juce::KeyPress::upKey) return "Up" ;
		if (code == juce::KeyPress::downKey) return "Down" ;
		if (code == juce::KeyPress::leftKey) return "Left" ;
		if (code == juce::KeyPress::rightKey) return "Right" ;
		if (code == juce::KeyPress::returnKey) return "Return" ;
		switch (juce::CharacterFunctions::toLowerCase((juce::juce_wchar)code)) {
			case 'z': return "z" ;
			case 'x': return "x" ;
			case 'a': return "a" ;
			case 's': return "s" ;
			case 'd': return "d" ;
			case 'f': return "f" ;
			default: return nullptr ;
		}
	}

	void soltarTodo() {
		for (auto &k : abajo_) proc_.Tecla(k.second, false) ;
		abajo_.clear() ;
		if (shift_) { proc_.Tecla("Left Shift", false) ; shift_ = false ; }
	}

	void timerCallback() override {
		proc_.PedirDibujos() ;
		auto v = proc_.vista() ;
		if (v->serial.load() == serial_) return ;
		serial_ = v->serial.load() ;
		{
			std::lock_guard<std::mutex> g(v->m) ;
			count_ = std::min(v->p.count, 8) ;
			cur_ = v->p.cur ;
			for (int k = 0; k < count_; k++) {
				const std::vector<uint32_t> &px = v->p.px[(size_t)k] ;
				if (px.size() < (size_t)ChanchoWorld::PW * ChanchoWorld::PH) continue ;
				if (!img_[k].isValid()) img_[k] = juce::Image(juce::Image::ARGB, ChanchoWorld::PW, ChanchoWorld::PH, false) ;
				juce::Image::BitmapData bd(img_[k], juce::Image::BitmapData::writeOnly) ;
				for (int y = 0; y < ChanchoWorld::PH; y++) {
					uint32_t *line = (uint32_t *)bd.getLinePointer(y) ;
					const uint32_t *src = &px[(size_t)y * ChanchoWorld::PW] ;
					for (int x = 0; x < ChanchoWorld::PW; x++) line[x] = src[x] | 0xFF000000u ;
				}
			}
			if (count_ > 0 && !v->p.px.empty() && !v->p.px[0].empty()) {
				uint32_t c = v->p.px[0][(size_t)4 * ChanchoWorld::PW + 2] ;   // (el fondo del tema)
				fondo_ = juce::Colour(0xFF000000u | c) ;
				tinta_ = fondo_.getPerceivedBrightness() > 0.5f ? juce::Colour(0xff181818) : juce::Colour(0xfff2f2ee) ;
			}
		}
		repaint() ;
	}

	// --- el octavo: el preset y la consola (dibujado a 640 x 448, como los demás)
	void texto(juce::Graphics &g, const juce::String &s, float x, float y, float size, bool bold, juce::Colour c) {
		g.setColour(c) ;
		juce::Font f(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), size, bold ? juce::Font::bold : juce::Font::plain)) ;
		f.setExtraKerningFactor(0.12f) ;
		g.setFont(f) ;
		g.drawSingleLineText(s, (int)x, (int)(y + size * 0.85f)) ;
	}

	void pintarPreset(juce::Graphics &g, juce::Rectangle<int> r) {
		juce::Graphics::ScopedSaveState ss(g) ;
		g.reduceClipRegion(r) ;
		g.setColour(fondo_) ;
		g.fillRect(r) ;
		g.addTransform(juce::AffineTransform::scale(0.5f).translated((float)r.getX(), (float)r.getY())) ;
		juce::Colour dim = tinta_.interpolatedWith(fondo_, 0.55f) ;
		g.setColour(tinta_) ;
		g.drawRoundedRectangle(8, 6, 624, 298, 8, 3) ;
		texto(g, "PRESET", 30, 20, 20, true, dim) ;
		juce::String nm = juce::String::fromUTF8(proc_.Actual().c_str()) ;
		juce::String corto = nm.fromLastOccurrenceOf("/", false, false) ;
		juce::String carpeta = nm.upToLastOccurrenceOf("/", false, false).replace("Sintes/", "").replace("Sintes", "") ;
		texto(g, "<", 26, 50, 38, true, tinta_) ;
		texto(g, corto.isEmpty() ? "(ninguno)" : corto.substring(0, 20), 70, 50, 38, true, tinta_) ;
		texto(g, ">", 590, 50, 38, true, tinta_) ;
		texto(g, carpeta, 30, 104, 22, false, dim) ;
		// los vecinos en la lista
		int i = proc_.PresetActual(), n = proc_.NumPresets() ;
		for (int d = -1; d <= 1 && n > 0; d++) {
			int j = i < 0 ? d + 1 : (i + d + n) % n ;
			juce::String s = juce::String::fromUTF8(proc_.Preset(j).c_str()).fromLastOccurrenceOf("/", false, false) ;
			float y = 150.0f + (d + 1) * 32.0f ;
			if (d == 0 && i >= 0) {
				g.setColour(tinta_) ;
				g.fillRect(22.0f, y - 3, 596.0f, 30.0f) ;
				texto(g, s, 34, y, 22, true, fondo_) ;
			} else texto(g, s, 34, y, 22, false, tinta_) ;
		}
		g.setColour(dim.withAlpha(0.5f)) ;
		g.drawLine(22, 254, 618, 254, 2) ;
		juce::Colour punto = estado_ > 0 ? juce::Colour(0xff28aa46) : estado_ < 0 ? juce::Colour(0xffd23c3c) : dim ;
		g.setColour(punto) ;
		g.fillEllipse(30, 266, 18, 18) ;
		texto(g, aviso_.isNotEmpty() ? aviso_ : "consola " + consola_, 60, 262, 22, true, tinta_) ;
		// la pestaña y las cajas, como en la consola
		g.setColour(tinta_) ;
		g.fillRoundedRectangle(20, 316, 130, 30, 15) ;
		texto(g, "PRESET", 32, 320, 18, true, fondo_) ;
		const char *t[4] = {"GUARDAR", "ENVIAR", "TRAER", "CONSOLA"} ;
		const char *v[4] = {"aqui", "> cons", "< cons", "buscar"} ;
		for (int k = 0; k < 4; k++) {
			float x = 14.0f + k * 155.0f ;
			g.setColour(tinta_) ;
			g.drawRoundedRectangle(x, 356, 148, 86, 4, 2) ;
			texto(g, t[k], x + 12, 366, 17, true, dim) ;
			texto(g, v[k], x + 12, 396, 26, true, tinta_) ;
		}
	}

	void clicPreset(juce::Point<int> p) {
		int x = p.x * 2, y = p.y * 2 ;   // (en las coordenadas de 640 x 448)
		if (y < 110 && x < 140) { proc_.PasoPreset(-1) ; repaint() ; return ; }
		if (y < 110 && x > 520) { proc_.PasoPreset(1) ; repaint() ; return ; }
		if (y < 300) { menuPresets() ; return ; }
		if (y < 350) return ;
		int k = (x - 14) / 155 ;
		if (k == 0) pedirNombre("Guardar el sonido", [this](juce::String n) {
			aviso_ = proc_.GuardarPreset(n.toStdString()) ? "guardado: " + n : "no se pudo guardar" ;
			repaint() ;
		}) ;
		else if (k == 1) enviar() ;
		else if (k == 2) traer() ;
		else if (k == 3) buscarConsola() ;
	}

	void menuPresets() {
		juce::PopupMenu m ;
		std::map<juce::String, juce::PopupMenu> sub ;
		for (int i = 0; i < proc_.NumPresets(); i++) {
			juce::String full = juce::String::fromUTF8(proc_.Preset(i).c_str()).replace("Sintes/", "") ;
			juce::String folder = full.upToLastOccurrenceOf("/", false, false) ;
			sub[folder].addItem(i + 1, full.fromLastOccurrenceOf("/", false, false), true, i == proc_.PresetActual()) ;
		}
		for (auto &s : sub) m.addSubMenu(s.first.isEmpty() ? "(sueltos)" : s.first, s.second) ;
		m.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(zonaPreset(14, 130, 612, 120)), [this](int r) {
			if (r > 0) { proc_.CargarPreset(proc_.Preset(r - 1)) ; repaint() ; }
		}) ;
	}

	void pedirNombre(const juce::String &titulo, std::function<void(juce::String)> hecho) {
		auto *aw = new juce::AlertWindow(titulo, "Nombre del sonido:", juce::MessageBoxIconType::NoIcon) ;
		juce::String nm = juce::String::fromUTF8(proc_.Actual().c_str()).fromLastOccurrenceOf("/", false, false) ;
		aw->addTextEditor("n", nm) ;
		aw->addButton("Listo", 1, juce::KeyPress(juce::KeyPress::returnKey)) ;
		aw->addButton("Cancelar", 0, juce::KeyPress(juce::KeyPress::escapeKey)) ;
		aw->enterModalState(true, juce::ModalCallbackFunction::create([aw, hecho](int r) {
			juce::String n = aw->getTextEditorContents("n").trim().removeCharacters("/\\:") ;
			if (r == 1 && n.isNotEmpty()) hecho(n) ;
		}), true) ;
	}

	// --- la consola por la red (lo que ya hace chancho.local: subir y bajar archivos)
	void enLaRed(std::function<void()> trabajo) { juce::Thread::launch(trabajo) ; }
	// (desde otro hilo: la ventana pudo haberse cerrado)
	static void avisarA(juce::Component::SafePointer<Ventana> self, const juce::String &s, int estado) {
		juce::MessageManager::callAsync([self, s, estado] {
			if (!self) return ;
			self->aviso_ = s ;
			if (estado != 0) self->estado_ = estado ;
			self->repaint() ;
		}) ;
	}
	void avisar(const juce::String &s, int estado) { avisarA(this, s, estado) ; }

	void buscarConsola() {
		auto *aw = new juce::AlertWindow("La consola", juce::String::fromUTF8("Dirección (sale en Proyecto de Chancho; el botón WEB prendido):"), juce::MessageBoxIconType::NoIcon) ;
		aw->addTextEditor("d", consola_) ;
		aw->addButton("Probar", 1, juce::KeyPress(juce::KeyPress::returnKey)) ;
		aw->addButton("Cancelar", 0, juce::KeyPress(juce::KeyPress::escapeKey)) ;
		juce::Component::SafePointer<Ventana> self(this) ;
		aw->enterModalState(true, juce::ModalCallbackFunction::create([aw, self](int r) {
			if (r != 1 || !self) return ;
			juce::String d = aw->getTextEditorContents("d").trim() ;
			if (d.isEmpty()) return ;
			self->consola_ = d ;
			archivoConsola().replaceWithText(d) ;
			self->probar() ;
		}), true) ;
	}

	void probar(bool callado = false) {
		juce::String dir = consola_ ;
		if (!callado) avisar("buscando " + dir + "...", 0) ;
		juce::Component::SafePointer<Ventana> self(this) ;
		enLaRed([self, dir, callado] {
			auto in = abrir(api(dir, "info")) ;
			juce::String r = in ? in->readEntireStreamAsString() : juce::String() ;
			if (r.contains("\"name\"")) avisarA(self, "consola " + dir, 1) ;
			else if (!callado) avisarA(self, "no contesta " + dir, -1) ;
		}) ;
	}

	void enviar() {
		pedirNombre("Enviar a la consola", [this](juce::String n) {
			if (!proc_.GuardarPreset(n.toStdString())) { avisar("no se pudo guardar", 0) ; return ; }
			juce::File f = ChanchoSinte::Raiz().getChildFile("presets").getChildFile("Sintes")
			                   .getChildFile("Mis sonidos").getChildFile(n).getChildFile("preset.xml") ;
			juce::String dir = consola_ ;
			avisar("enviando " + n + "...", 0) ;
			juce::Component::SafePointer<Ventana> self(this) ;
			enLaRed([self, f, n, dir] {
				juce::MemoryBlock mb ;
				f.loadFileAsData(mb) ;
				juce::String r = subir(dir, "presets/Sintes/Mis sonidos/" + n + "/preset.xml", mb) ;
				if (r.contains("\"ok\"")) avisarA(self, "enviado: " + n, 1) ;
				else avisarA(self, "no se pudo enviar", -1) ;
			}) ;
		}) ;
	}

	void traer() {
		juce::String dir = consola_ ;
		avisar("leyendo la consola...", 0) ;
		juce::Component::SafePointer<Ventana> self0(this) ;
		enLaRed([self0, dir] {
			// los presets de sinte de la consola: las carpetas que tienen preset.xml
			juce::StringArray found ;
			std::function<void(const juce::String &, int)> walk = [&](const juce::String &path, int depth) {
				auto in = abrir(api(dir, "ls").withParameter("path", path)) ;
				if (!in) return ;
				juce::var j = juce::JSON::parse(in->readEntireStreamAsString()) ;
				auto *e = j.getProperty("entries", juce::var()).getArray() ;
				if (!e) return ;
				bool isPreset = false ;
				for (auto &it : *e) if (it.getProperty("name", "").toString() == "preset.xml") isPreset = true ;
				if (isPreset) { found.add(path.fromFirstOccurrenceOf("presets/", false, false)) ; return ; }
				if (depth > 4) return ;
				for (auto &it : *e)
					if ((bool)it.getProperty("dir", false)) walk(path + "/" + it.getProperty("name", "").toString(), depth + 1) ;
			} ;
			walk("presets/Sintes", 0) ;
			juce::Component::SafePointer<Ventana> self = self0 ;
			juce::MessageManager::callAsync([self, found, dir] {
				if (!self) return ;
				if (found.isEmpty()) { self->aviso_ = "no contesta " + dir ; self->estado_ = -1 ; self->repaint() ; return ; }
				self->aviso_ = "" ;
				self->estado_ = 1 ;
				juce::PopupMenu m ;
				for (int i = 0; i < found.size(); i++) m.addItem(i + 1, found[i].replace("Sintes/", "")) ;
				m.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(self->zonaPreset(324, 356, 148, 86)), [self, found, dir](int r) {
					if (!self || r <= 0) return ;
					self->bajar(dir, found[r - 1]) ;
				}) ;
				self->repaint() ;
			}) ;
		}) ;
	}

	void bajar(const juce::String &dir, const juce::String &name) {
		avisar("trayendo " + name.fromLastOccurrenceOf("/", false, false) + "...", 0) ;
		juce::Component::SafePointer<Ventana> self(this) ;
		enLaRed([self, dir, name] {
			juce::MemoryBlock mb ;
			auto in = abrir(api(dir, "get").withParameter("path", "presets/" + name + "/preset.xml")) ;
			if (in) in->readIntoMemoryBlock(mb) ;
			juce::MessageManager::callAsync([self, mb, name] {
				if (!self) return ;
				if (mb.getSize() < 20) { self->aviso_ = "no se pudo traer" ; self->repaint() ; return ; }
				juce::File f = ChanchoSinte::Raiz().getChildFile("presets").getChildFile(name).getChildFile("preset.xml") ;
				f.getParentDirectory().createDirectory() ;
				f.replaceWithData(mb.getData(), mb.getSize()) ;
				self->proc_.RehacerLista() ;
				self->proc_.CargarPreset(name.toStdString()) ;
				self->aviso_ = "traido: " + name.fromLastOccurrenceOf("/", false, false) ;
				self->repaint() ;
			}) ;
		}) ;
	}
} ;

juce::AudioProcessorEditor *crearVentana(ChanchoSinte &p) { return new Ventana(p) ; }
