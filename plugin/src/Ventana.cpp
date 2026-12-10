// trk2als: la ventana de Chancho Sinte: todas las pantallas del sinte a la
// vez, tal cual las dibuja Chancho (en el orden de la flecha abajo), con lo
// de computadora encima: arriba la barra del preset y la consola; las cajas
// se mueven con el mouse (arriba / abajo, Shift fino) y con las flechas
// (← → de caja en caja, ↑ ↓ el valor); MOD se ve completo (las 4 fuentes y
// sus 8 destinos) y sus fuentes se arrastran a un parámetro; los ejes de los
// pads XY se arrastran a lo que mueve una palanca. La navegación de Chancho
// se ve apagada (no se usa aquí). La ventana se estira.

#include "Procesador.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <map>

namespace {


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


// los colores de las fuentes de MOD (como el Wavetable de Live; iguales en la
// consola): LFO 1 y 2 amarillos, ENV 2 celeste, VEL verde. Con fondo oscuro, más claros
juce::Colour colorFuente(int q, bool claro) {
	static const juce::uint32 c[4] = {0xffb88e00, 0xffc27600, 0xff158fc4, 0xff2b9a4a} ;
	static const juce::uint32 o[4] = {0xffffd84a, 0xffffb438, 0xff72d4ff, 0xff5fd98a} ;
	return juce::Colour(claro ? c[q & 3] : o[q & 3]) ;
}
const char *NOMBRE_FUENTE[4] = {"LFO 1", "LFO 2", "ENV 2", "VEL"} ;
enum { M_LEFT = 1, M_DOWN = 2, M_RIGHT = 4, M_UP = 8 } ;   // (EPBM_* de Chancho)
const int BARRA = 64, PIE = 34, G = 10 ;
const juce::Colour MARCO(0xff1d1d1f), NARANJA(0xffff8a1c) ;

struct Letra : public juce::LookAndFeel_V4 {
	Letra() {
		setColour(juce::TextButton::buttonColourId, juce::Colour(0xff3a3a3e)) ;
		setColour(juce::TextButton::textColourOffId, juce::Colour(0xfff1f1f3)) ;
		setColour(juce::TextButton::textColourOnId, juce::Colour(0xfff1f1f3)) ;
		setColour(juce::ComboBox::outlineColourId, juce::Colours::transparentBlack) ;
	}
	juce::Font getTextButtonFont(juce::TextButton &, int h) override {
		return juce::Font(juce::FontOptions(juce::jmin(20.0f, h * 0.5f), juce::Font::bold)) ;
	}
} ;

} // namespace

class Ventana : public juce::AudioProcessorEditor, private juce::Timer {
public:
	explicit Ventana(ChanchoSinte &p) : AudioProcessorEditor(p), proc_(p) {
		setLookAndFeel(&letra_) ;
		for (juce::TextButton *b : {&bAnt_, &bSig_, &bGuardar_, &bEnviar_, &bTraer_, &bConsola_}) {
			addAndMakeVisible(*b) ;
			b->setWantsKeyboardFocus(false) ;
		}
		bAnt_.onClick = [this] { proc_.PasoPreset(-1) ; repaint() ; } ;
		bSig_.onClick = [this] { proc_.PasoPreset(1) ; repaint() ; } ;
		bGuardar_.onClick = [this] {
			pedirNombre("Guardar el sonido", [this](juce::String n) {
				aviso_ = proc_.GuardarPreset(n.toStdString()) ? "guardado: " + n : "no se pudo guardar" ;
				repaint() ;
			}) ;
		} ;
		bEnviar_.onClick = [this] { enviar() ; } ;
		bTraer_.onClick = [this] { traer() ; } ;
		bConsola_.onClick = [this] { buscarConsola() ; } ;
		setResizable(true, true) ;
		setResizeLimits(720, 420, 5000, 3200) ;
		setSize(1400, 680) ;
		setWantsKeyboardFocus(true) ;
		setOpaque(true) ;
		startTimerHz(15) ;
		consola_ = direccionConsola() ;
		probar(true) ;   // calladito: si la consola contesta, el punto se pone verde
	}
	~Ventana() override { setLookAndFeel(nullptr) ; }

	void resized() override {
		auto r = getLocalBounds().removeFromTop(BARRA).reduced(G, 10) ;
		bAnt_.setBounds(r.removeFromLeft(48)) ;
		nombreArea_ = r.removeFromLeft(juce::jmin(340, r.getWidth() / 3)).reduced(8, 0) ;
		bSig_.setBounds(r.removeFromLeft(48)) ;
		bConsola_.setBounds(r.removeFromRight(190)) ;
		r.removeFromRight(8) ;
		bTraer_.setBounds(r.removeFromRight(170)) ;
		r.removeFromRight(8) ;
		bEnviar_.setBounds(r.removeFromRight(170)) ;
		r.removeFromRight(8) ;
		bGuardar_.setBounds(r.removeFromRight(110)) ;
		acomodar() ;
	}

	void paint(juce::Graphics &g) override {
		g.fillAll(MARCO) ;
		pintarNombre(g) ;
		if (!proc_.Vivo()) {
			g.setColour(juce::Colours::white) ;
			g.setFont(juce::Font(juce::FontOptions(22.0f))) ;
			g.drawText(juce::String::fromUTF8("Chancho no arrancó (revisa Documentos/Chancho)"), getLocalBounds(), juce::Justification::centred) ;
			return ;
		}
		g.setImageResamplingQuality(juce::Graphics::highResamplingQuality) ;
		for (int i = 0; i < (int)celdas_.size(); i++) {
			juce::Rectangle<int> r = celdas_[(size_t)i] ;
			if (i >= count_) { pintarAyuda(g, r) ; continue ; }
			if (esMod(i)) pintarMod(g, r) ;
			else {
				if (img_[i].isValid()) g.drawImage(img_[i], r.toFloat()) ;
				pintarEncima(g, i, r) ;
			}
		}
		// lo que se arrastra
		if (arr_ == A_FUENTE || arr_ == A_EJE) {
			juce::Colour c = arr_ == A_FUENTE ? colorFuente(fuente_, claro()) : NARANJA ;
			juce::String t = arr_ == A_FUENTE ? NOMBRE_FUENTE[fuente_] : juce::String::fromUTF8(eje_ & 1 ? "↕ palanca" : "↔ palanca") ;
			juce::Rectangle<float> e((float)raton_.x - 140, (float)raton_.y - 54, 120, 34) ;   // (arriba a la izquierda: no tapa a dónde va)
			g.setColour(c) ;
			g.fillRoundedRectangle(e, 7) ;
			g.setColour(claro() ? juce::Colours::white : juce::Colour(0xff141414)) ;
			g.setFont(juce::Font(juce::FontOptions(18.0f, juce::Font::bold))) ;
			g.drawText(t, e, juce::Justification::centred) ;
		}
		// el pie: lo que pasó / qué hacer
		g.setColour(juce::Colour(0xffe8e8ea)) ;
		g.setFont(juce::Font(juce::FontOptions(18.0f))) ;
		juce::String pie = aviso_.isNotEmpty() ? aviso_
		                 : juce::String::fromUTF8("← → otro parámetro · ↑ ↓ el valor (Shift: fino) · arrastra un LFO, ENV o VEL a un parámetro") ;
		g.drawText(pie, getLocalBounds().removeFromBottom(PIE).reduced(G + 6, 0), juce::Justification::centredLeft) ;
	}

	// --- teclado: ← → de parámetro en parámetro; ↑ ↓ cambian (Shift: fino)
	bool keyPressed(const juce::KeyPress &k) override {
		int c = k.getKeyCode() ;
		bool shift = k.getModifiers().isShiftDown() ;
		if (c == juce::KeyPress::leftKey || c == juce::KeyPress::rightKey) {
			moverCursor(c == juce::KeyPress::rightKey ? 1 : -1) ;
			return true ;
		}
		if (c == juce::KeyPress::upKey || c == juce::KeyPress::downKey) {
			const ChanchoWorld::Box *b = caja(curK_, curId_) ;
			if (!b) { moverCursor(0) ; b = caja(curK_, curId_) ; }
			if (!b) return true ;
			bool up = c == juce::KeyPress::upKey ;
			proc_.Mover(curK_, b->id, shift ? (up ? M_RIGHT : M_LEFT) : (up ? M_UP : M_DOWN), 1) ;
			aviso_ = juce::String::fromUTF8(b->name.c_str()) + (shift ? " (fino)" : "") ;
			return true ;
		}
		return false ;   // (lo demás es de Live: la barra espaciadora, etc.)
	}

	// --- el mouse
	void mouseMove(const juce::MouseEvent &e) override {
		raton_ = e.getPosition() ;
		int k ; juce::Point<float> l ;
		int pad = -1 ;
		if (enCelda(raton_, k, l) && !esMod(k)) {
			const auto &pads = vista_.pads[(size_t)k] ;
			for (int i = 0; i < (int)pads.size(); i++) {
				juce::Rectangle<float> pr((float)pads[(size_t)i].x - 30, (float)pads[(size_t)i].y - 40, (float)pads[(size_t)i].s + 60, (float)pads[(size_t)i].s + 80) ;
				if (pr.contains(l)) { pad = i ; padK_ = k ; }
			}
		}
		if (pad != padHover_) { padHover_ = pad ; repaint() ; }
		setMouseCursor(cursorPara(raton_)) ;
	}
	void mouseExit(const juce::MouseEvent &) override { if (padHover_ >= 0 && arr_ != A_EJE) { padHover_ = -1 ; repaint() ; } }

	void mouseDown(const juce::MouseEvent &e) override {
		grabKeyboardFocus() ;
		raton_ = e.getPosition() ;
		inicio_ = raton_ ;
		acum_ = 0 ;
		arr_ = A_NADA ;
		if (nombreArea_.contains(raton_)) { menuPresets() ; return ; }
		int k ; juce::Point<float> l ;
		if (!enCelda(raton_, k, l)) return ;
		if (esMod(k)) { downMod(k, l, e) ; return ; }
		// la puntita de una rayita de color: el monto
		for (auto &h : puntas_)
			if (h.k == k && h.r.expanded(4).contains(raton_.toFloat())) {
				arr_ = A_MONTO ; fuente_ = h.q ; dest_ = h.d ; monto0_ = vista_.mod.amt[h.q][h.d] ; anchoRaya_ = h.ancho ;
				return ;
			}
		// los ejes de un pad XY (al pasar encima)
		if (padHover_ >= 0 && padK_ == k) {
			const auto &p = vista_.pads[(size_t)k][(size_t)padHover_] ;
			juce::Rectangle<float> vert((float)p.x, (float)p.y - 36, (float)p.s, 32), hor((float)p.x, (float)p.y + p.s + 4, (float)p.s, 32) ;
			if (vert.contains(l) || hor.contains(l)) {
				arr_ = A_EJE ;
				eje_ = padHover_ * 2 + (vert.contains(l) ? 1 : 0) ;   // 0 izq X, 1 izq Y, 2 der X, 3 der Y
				aviso_ = juce::String::fromUTF8("suelta el eje en un parámetro que se prende") ;
				startTimerHz(30) ;
				repaint() ;
				return ;
			}
		}
		// una caja: el cursor ahí, y arrastrar cambia su valor
		const auto &bs = vista_.boxes[(size_t)k] ;
		for (auto &b : bs)
			if (b.id && usable(k) && juce::Rectangle<float>((float)b.x, (float)b.y, (float)b.w, (float)b.h).contains(l)) {
				curK_ = k ; curId_ = b.id ;
				arr_ = A_VALOR ;
				aviso_ = juce::String::fromUTF8(b.name.c_str()) ;
				startTimerHz(30) ;
				repaint() ;
				return ;
			}
	}

	void mouseDrag(const juce::MouseEvent &e) override {
		juce::Point<int> antes = raton_ ;
		raton_ = e.getPosition() ;
		bool fino = e.mods.isShiftDown() ;
		if (arr_ == A_VALOR) {
			const ChanchoWorld::Box *b = caja(curK_, curId_) ;
			if (!b) return ;
			float porPaso = pxPorPaso(*b) * (fino ? 5.0f : 1.0f) ;
			acum_ += (float)(antes.y - raton_.y) ;
			int n = (int)(acum_ / porPaso) ;
			if (n) {
				acum_ -= n * porPaso ;
				proc_.Mover(curK_, b->id, n > 0 ? M_RIGHT : M_LEFT, std::abs(n)) ;
				aviso_ = juce::String::fromUTF8(b->name.c_str()) + (fino ? " (fino)" : "") ;
			}
		} else if (arr_ == A_MONTO) {
			float dx = (float)(raton_.x - inicio_.x) ;
			int a = monto0_ + (int)std::lround(dx / juce::jmax(10.0f, anchoRaya_) * 100.0f * (fino ? 0.25f : 1.0f)) ;
			fijarMonto(fuente_, dest_, a, fino) ;
		} else if (arr_ == A_CELDA) {
			acum_ += (float)(antes.y - raton_.y) ;
			float porPaso = fino ? 10.0f : 2.5f ;
			int n = (int)(acum_ / porPaso) ;
			if (n) { acum_ -= n * porPaso ; fijarMonto(fuente_, dest_, vista_.mod.amt[fuente_][dest_] + n, fino) ; }
		} else if (arr_ == A_FORMA || arr_ == A_RITMO) {
			acum_ += (float)(antes.y - raton_.y) ;
			int n = (int)(acum_ / 14.0f) ;
			if (n) { acum_ -= n * 14.0f ; proc_.PasoMod(fuente_, arr_ == A_RITMO, n) ; }
		} else if (arr_ == A_FUENTE || arr_ == A_EJE) {
			destino_ = destinoBajo(raton_) ;
		}
		repaint() ;
	}

	void mouseUp(const juce::MouseEvent &) override {
		if (arr_ == A_FUENTE) {
			auto d = destinoBajo(raton_) ;
			if (d.first >= 0) {
				const ChanchoWorld::Box *b = caja(d.first, d.second) ;
				if (b && b->dest > 0) {
					int a = vista_.mod.amt[fuente_][b->dest] ;
					fijarMonto(fuente_, b->dest, a ? a : 50, false) ;
					aviso_ = juce::String(NOMBRE_FUENTE[fuente_]) + juce::String::fromUTF8(" → ") + juce::String::fromUTF8(b->name.c_str())
					         + juce::String::fromUTF8(": arrastra la puntita de su rayita para el monto") ;
				}
			} else aviso_ = juce::String::fromUTF8("no quedó: suéltalo en algo que se prende") ;
		} else if (arr_ == A_EJE) {
			auto d = destinoBajo(raton_) ;
			const ChanchoWorld::Box *b = d.first >= 0 ? caja(d.first, d.second) : nullptr ;
			if (b && b->pal) {
				static const char *en[4] = {"izq X", "izq Y", "der X", "der Y"} ;
				juce::String nm = juce::String::fromUTF8(b->name.c_str()), ej = en[eje_ & 3] ;
				juce::Component::SafePointer<Ventana> self(this) ;
				proc_.Palanca(eje_, b->id, [self, nm, ej](bool ok) {
					if (!self) return ;
					self->aviso_ = ok ? juce::String::fromUTF8("palanca ") + ej + juce::String::fromUTF8(" → ") + nm + juce::String::fromUTF8(" (desde / hasta en PALANCAS)")
					                  : juce::String::fromUTF8("esa palanca ya mueve 3: quita uno en PALANCAS") ;
					self->repaint() ;
				}) ;
			} else aviso_ = juce::String::fromUTF8("no quedó: suéltalo en algo que se prende") ;
			padHover_ = -1 ;
		}
		arr_ = A_NADA ;
		destino_ = {-1, 0} ;
		startTimerHz(15) ;
		repaint() ;
	}

	void mouseDoubleClick(const juce::MouseEvent &e) override {
		int k ; juce::Point<float> l ;
		if (!enCelda(e.getPosition(), k, l)) return ;
		if (esMod(k)) {
			int q, d ;
			if (celdaMod(l, q, d)) fijarMonto(q, d, 0, false) ;
			return ;
		}
		for (auto &h : puntas_)
			if (h.k == k && h.r.expanded(4).contains(e.getPosition().toFloat())) { fijarMonto(h.q, h.d, 0, false) ; return ; }
	}

	void mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &w) override {
		int k ; juce::Point<float> l ;
		if (!enCelda(e.getPosition(), k, l) || esMod(k) || !usable(k)) return ;
		for (auto &b : vista_.boxes[(size_t)k])
			if (b.id && juce::Rectangle<float>((float)b.x, (float)b.y, (float)b.w, (float)b.h).contains(l)) {
				rueda_ += w.deltaY * (e.mods.isShiftDown() ? 8.0f : 30.0f) ;
				int n = (int)rueda_ ;
				if (n) { rueda_ -= n ; proc_.Mover(k, b.id, n > 0 ? M_RIGHT : M_LEFT, std::abs(n)) ; }
				curK_ = k ; curId_ = b.id ;
				return ;
			}
	}

private:
	ChanchoSinte &proc_ ;
	Letra letra_ ;
	juce::TextButton bAnt_ {juce::String::fromUTF8("‹")}, bSig_ {juce::String::fromUTF8("›")}, bGuardar_ {"Guardar"},
	                 bEnviar_ {"Enviar a consola"}, bTraer_ {"Traer de consola"}, bConsola_ {"chancho.local"} ;
	juce::Rectangle<int> nombreArea_ ;
	juce::Image img_[8] ;
	int count_ = 0 ;
	ChanchoWorld::Panels vista_ ;   // (sin los pixeles: esos van a img_)
	std::vector<juce::Rectangle<int>> celdas_ ;
	unsigned serial_ = 0 ;
	juce::Colour fondo_ {0xfff4f3ef}, tinta_ {0xff141414} ;
	// el cursor: la caja (dibujo, variable)
	int curK_ = -1 ;
	uint32_t curId_ = 0 ;
	// arrastrar
	enum { A_NADA, A_VALOR, A_MONTO, A_CELDA, A_FUENTE, A_EJE, A_FORMA, A_RITMO } ;
	int arr_ = A_NADA ;
	juce::Point<int> raton_, inicio_ ;
	float acum_ = 0, anchoRaya_ = 1, rueda_ = 0 ;
	int fuente_ = 0, dest_ = 0, monto0_ = 0, eje_ = 0 ;
	std::pair<int, uint32_t> destino_ {-1, 0} ;
	int padHover_ = -1, padK_ = -1 ;
	struct Punta { int k, q, d ; juce::Rectangle<float> r ; float ancho ; } ;
	std::vector<Punta> puntas_ ;
	// la consola
	juce::String consola_ ;
	int estado_ = 0 ;   // la consola: 0 no se sabe, 1 contesta, -1 no contesta
	juce::String aviso_ ;

	bool claro() const { return fondo_.getPerceivedBrightness() > 0.5f ; }
	bool esMod(int k) const { return vista_.synth && k >= 0 && k < (int)vista_.kind.size() && vista_.kind[(size_t)k] == 5 ; }
	// las cajas que se mueven con el mouse (PALANCAS todavía no: su renglón)
	bool usable(int k) const { return k >= 0 && k < (int)vista_.kind.size() && !(vista_.synth && (vista_.kind[(size_t)k] == 5 || vista_.kind[(size_t)k] == 6)) ; }

	const ChanchoWorld::Box *caja(int k, uint32_t id) const {
		if (k < 0 || k >= (int)vista_.boxes.size()) return nullptr ;
		for (auto &b : vista_.boxes[(size_t)k]) if (b.id == id && id) return &b ;
		return nullptr ;
	}

	// cuántos pixeles por paso: todo su rango en unos 300 (la frecuencia, por octavas)
	static float pxPorPaso(const ChanchoWorld::Box &b) {
		if (b.log) return 6.0f ;
		float pasos = (float)(b.max - b.min) / (float)juce::jmax(1, b.step) ;
		return juce::jlimit(0.5f, 18.0f, 300.0f / juce::jmax(1.0f, pasos)) ;
	}

	void acomodar() {
		celdas_.clear() ;
		auto area = getLocalBounds().withTrimmedTop(BARRA).withTrimmedBottom(PIE) ;
		int n = count_ > 0 ? juce::jmin(count_ + 1, 9) : 0 ;
		if (n == 0) return ;
		int mejorC = 4, mejorW = 0 ;
		for (int cols = 2; cols <= 4; cols++) {
			int rows = (n + cols - 1) / cols ;
			int w = (area.getWidth() - G * (cols + 1)) / cols ;
			int h = (area.getHeight() - G * (rows + 1)) / rows ;
			int cw = juce::jmin(w, h * 640 / 448) ;
			if (cw > mejorW) { mejorW = cw ; mejorC = cols ; }
		}
		int cols = mejorC, rows = (n + cols - 1) / cols ;
		int cw = mejorW, ch = cw * 448 / 640 ;
		int x0 = area.getX() + (area.getWidth() - (cols * cw + (cols - 1) * G)) / 2 ;
		int y0 = area.getY() + juce::jmax(G, (area.getHeight() - (rows * ch + (rows - 1) * G)) / 2) ;
		for (int i = 0; i < n; i++) celdas_.push_back({x0 + (i % cols) * (cw + G), y0 + (i / cols) * (ch + G), cw, ch}) ;
	}

	// de la pantalla a un dibujo (y sus coordenadas de 640 x 448)
	bool enCelda(juce::Point<int> p, int &k, juce::Point<float> &l) const {
		for (int i = 0; i < (int)celdas_.size() && i < count_; i++)
			if (celdas_[(size_t)i].contains(p)) {
				k = i ;
				float s = 640.0f / celdas_[(size_t)i].getWidth() ;
				l = {(p.x - celdas_[(size_t)i].getX()) * s, (p.y - celdas_[(size_t)i].getY()) * s} ;
				return true ;
			}
		return false ;
	}
	juce::Rectangle<float> aPantalla(int k, float x, float y, float w, float h) const {
		auto r = celdas_[(size_t)k] ;
		float s = r.getWidth() / 640.0f ;
		return {r.getX() + x * s, r.getY() + y * s, w * s, h * s} ;
	}

	juce::MouseCursor cursorPara(juce::Point<int> p) const {
		int k ; juce::Point<float> l ;
		if (!enCelda(p, k, l)) return nombreArea_.contains(p) ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor ;
		for (auto &h : puntas_) if (h.k == k && h.r.expanded(4).contains(p.toFloat())) return juce::MouseCursor::LeftRightResizeCursor ;
		if (esMod(k)) {
			int q, d ;
			if (celdaMod(l, q, d)) return juce::MouseCursor::UpDownResizeCursor ;
			if (l.x >= 20 && l.x < 200 && l.y >= 52 && l.y < 52 + 4 * 64) return juce::MouseCursor::DraggingHandCursor ;
			return juce::MouseCursor::NormalCursor ;
		}
		if (usable(k))
			for (auto &b : vista_.boxes[(size_t)k])
				if (b.id && juce::Rectangle<float>((float)b.x, (float)b.y, (float)b.w, (float)b.h).contains(l)) return juce::MouseCursor::UpDownResizeCursor ;
		return juce::MouseCursor::NormalCursor ;
	}

	void moverCursor(int d) {
		std::vector<std::pair<int, uint32_t>> orden ;
		for (int k = 0; k < count_; k++)
			if (usable(k)) for (auto &b : vista_.boxes[(size_t)k]) if (b.id) orden.push_back({k, b.id}) ;
		if (orden.empty()) return ;
		int i = -1 ;
		for (int j = 0; j < (int)orden.size(); j++) if (orden[(size_t)j].first == curK_ && orden[(size_t)j].second == curId_) i = j ;
		i = i < 0 ? 0 : (i + d + (int)orden.size()) % (int)orden.size() ;
		curK_ = orden[(size_t)i].first ;
		curId_ = orden[(size_t)i].second ;
		if (const ChanchoWorld::Box *b = caja(curK_, curId_)) aviso_ = juce::String::fromUTF8(b->name.c_str()) ;
		repaint() ;
	}

	void fijarMonto(int q, int d, int a, bool fino) {
		a = juce::jlimit(-100, 100, a) ;
		if (q < 0 || q > 3 || d < 1 || d > 8) return ;
		if (vista_.mod.amt[q][d] == a) return ;
		vista_.mod.amt[q][d] = a ;   // (se ve ya; Chancho lo confirma al redibujar)
		proc_.Monto(q, d, a) ;
		aviso_ = juce::String(NOMBRE_FUENTE[q]) + juce::String::fromUTF8(" → ") + juce::String::fromUTF8(vista_.mod.dest[d].c_str()) + ": "
		         + (a > 0 ? "+" : "") + juce::String(a) + (fino ? " (fino)" : "") ;
		repaint() ;
	}

	// el parámetro bajo el mouse que se prende (fuente: destinos de MOD; eje: lo que mueve una palanca)
	std::pair<int, uint32_t> destinoBajo(juce::Point<int> p) const {
		int k ; juce::Point<float> l ;
		if (!enCelda(p, k, l) || !usable(k)) return {-1, 0} ;
		for (auto &b : vista_.boxes[(size_t)k]) {
			bool ok = arr_ == A_FUENTE ? b.dest > 0 : b.pal ;
			if (ok && juce::Rectangle<float>((float)b.x, (float)b.y, (float)b.w, (float)b.h).contains(l)) return {k, b.id} ;
		}
		return {-1, 0} ;
	}

	void timerCallback() override {
		actualizarConsola() ;
		proc_.PedirDibujos() ;
		auto v = proc_.vista() ;
		if (v->serial.load() == serial_) return ;
		serial_ = v->serial.load() ;
		int antes = count_ ;
		{
			std::lock_guard<std::mutex> g(v->m) ;
			count_ = std::min(v->p.count, 8) ;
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
				tinta_ = claro() ? juce::Colour(0xff141414) : juce::Colour(0xfff2f2ee) ;
			}
			// lo demás (cajas, pads, MOD), sin los pixeles; el monto que se está arrastrando no se pisa
			int guardado = (arr_ == A_MONTO || arr_ == A_CELDA) ? vista_.mod.amt[fuente_][dest_] : 0 ;
			vista_.count = v->p.count ;
			vista_.boxes = v->p.boxes ;
			vista_.pads = v->p.pads ;
			vista_.kind = v->p.kind ;
			vista_.mod = v->p.mod ;
			vista_.synth = v->p.synth ;
			if (arr_ == A_MONTO || arr_ == A_CELDA) vista_.mod.amt[fuente_][dest_] = guardado ;
		}
		if (count_ != antes) acomodar() ;
		if (curK_ < 0 || !caja(curK_, curId_)) {
			curK_ = -1 ;
			for (int k = 0; k < count_ && curK_ < 0; k++)
				if (usable(k)) for (auto &b : vista_.boxes[(size_t)k]) if (b.id) { curK_ = k ; curId_ = b.id ; break ; }
		}
		repaint() ;
	}

	// --- sobre un dibujo de Chancho: el cursor, las rayitas de MOD, lo que se prende, los ejes
	void pintarEncima(juce::Graphics &g, int k, juce::Rectangle<int> r) {
		float s = r.getWidth() / 640.0f ;
		if (k == 0) puntas_.clear() ;
		const auto &bs = vista_.boxes[(size_t)k] ;
		bool cl = claro() ;
		for (auto &b : bs) {
			juce::Rectangle<float> br = aPantalla(k, (float)b.x, (float)b.y, (float)b.w, (float)b.h) ;
			// las rayitas de color: cuánto la mueve cada fuente (la puntita es el monto)
			if (b.dest > 0) {
				int fila = 0 ;
				float fr = b.fr < 0 ? 0.5f : b.fr ;
				for (int q = 0; q < 4; q++) {
					int a = vista_.mod.amt[q][b.dest] ;
					if (!a) continue ;
					float m = a / 100.0f, lo = fr, hi = fr ;
					if (q < 2) { lo = fr - std::abs(m) ; hi = fr + std::abs(m) ; }
					else if (m > 0) hi = fr + m ; else lo = fr + m ;
					lo = juce::jlimit(0.0f, 1.0f, lo) ; hi = juce::jlimit(0.0f, 1.0f, hi) ;
					float y = (float)b.by + 7 + fila * 5.0f ;
					juce::Rectangle<float> raya = aPantalla(k, b.bx + b.bw * lo, y, juce::jmax(2.0f, b.bw * (hi - lo)), 3.5f) ;
					juce::Colour c = colorFuente(q, cl) ;
					g.setColour(c) ;
					g.fillRoundedRectangle(raya, 1.5f * s) ;
					float px = juce::jlimit(0.0f, 1.0f, fr + m) ;
					juce::Point<float> pc = aPantalla(k, b.bx + b.bw * px, y + 1.75f, 0, 0).getPosition() ;
					float rad = juce::jmax(4.0f, 6.0f * s) ;
					juce::Rectangle<float> pr(pc.x - rad, pc.y - rad, rad * 2, rad * 2) ;
					g.fillEllipse(pr) ;
					g.setColour(fondo_) ;
					g.drawEllipse(pr, 1.5f) ;
					puntas_.push_back({k, q, b.dest, pr, b.bw * s}) ;
					fila++ ;
				}
			}
			// arrastrando una fuente o un eje: se prende lo que puede, lo demás se apaga
			if (arr_ == A_FUENTE || arr_ == A_EJE) {
				bool ok = usable(k) && (arr_ == A_FUENTE ? b.dest > 0 : b.pal) ;
				juce::Colour c = arr_ == A_FUENTE ? colorFuente(fuente_, cl) : NARANJA ;
				if (ok) {
					bool encima = destino_.first == k && destino_.second == b.id ;
					g.setColour(c.withAlpha(encima ? 0.35f : 0.15f)) ;
					g.fillRoundedRectangle(br, 6 * s) ;
					g.setColour(c) ;
					g.drawRoundedRectangle(br, 6 * s, encima ? 4.0f : 2.5f) ;
				} else {
					g.setColour(fondo_.withAlpha(0.65f)) ;
					g.fillRect(br) ;
				}
			}
			// el cursor (el de Chancho no se dibuja en el plugin)
			if (k == curK_ && b.id == curId_ && b.id && arr_ != A_FUENTE && arr_ != A_EJE) {
				g.setColour(NARANJA) ;
				g.drawRoundedRectangle(br.expanded(2), 7 * s, 3.0f) ;
			}
		}
		// los pads XY: al pasar encima salen sus dos ejes para arrastrar
		if (padK_ == k && padHover_ >= 0 && padHover_ < (int)vista_.pads[(size_t)k].size()) {
			const auto &p = vista_.pads[(size_t)k][(size_t)padHover_] ;
			g.setFont(juce::Font(juce::FontOptions(juce::jmax(13.0f, 20.0f * s), juce::Font::bold))) ;
			for (int v = 0; v < 2; v++) {
				juce::Rectangle<float> hr = v ? aPantalla(k, (float)p.x, (float)p.y - 36, (float)p.s, 32) : aPantalla(k, (float)p.x, (float)p.y + p.s + 4, (float)p.s, 32) ;
				bool activo = arr_ == A_EJE && eje_ == padHover_ * 2 + v ;
				g.setColour(activo ? NARANJA : juce::Colour(0xff141414)) ;
				g.fillRoundedRectangle(hr, 6 * s) ;
				g.setColour(juce::Colours::white) ;
				g.drawText(juce::String::fromUTF8(v ? "↕ arrastra" : "↔ arrastra"), hr, juce::Justification::centred) ;
			}
		}
	}

	// --- MOD, todo a la vez: las 4 fuentes y sus 8 destinos (en 640 x 448)
	static float cxMod(int i) { return 226.0f + i * 51.0f ; }
	bool celdaMod(juce::Point<float> l, int &q, int &d) const {
		for (q = 0; q < 4; q++) {
			float y = 52.0f + q * 64.0f ;
			if (l.y < y + 6 || l.y > y + 50) continue ;
			for (int i = 0; i < 8; i++) if (std::abs(l.x - cxMod(i)) <= 23) { d = i + 1 ; return true ; }
		}
		return false ;
	}
	void downMod(int k, juce::Point<float> l, const juce::MouseEvent &) {
		(void)k ;
		int q, d ;
		if (celdaMod(l, q, d)) { arr_ = A_CELDA ; fuente_ = q ; dest_ = d ; startTimerHz(30) ; return ; }
		for (q = 0; q < 4; q++) {
			float y = 52.0f + q * 64.0f ;
			if (l.x < 20 || l.x >= 200 || l.y < y || l.y >= y + 56) continue ;
			fuente_ = q ;
			if (l.y < y + 30 || q == 3) {   // el nombre: agarrar la fuente
				arr_ = A_FUENTE ;
				aviso_ = juce::String::fromUTF8("suelta ") + NOMBRE_FUENTE[q] + juce::String::fromUTF8(" en un parámetro que se prende") ;
			} else arr_ = l.x < 112 ? A_FORMA : A_RITMO ;   // abajo: su forma y su ritmo
			startTimerHz(30) ;
			repaint() ;
			return ;
		}
	}
	void texto(juce::Graphics &g, const juce::String &t, float x, float y, float w, float h, float size, bool bold, juce::Colour c,
	           juce::Justification j = juce::Justification::centredLeft) {
		g.setColour(c) ;
		juce::Font f(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), size, bold ? juce::Font::bold : juce::Font::plain)) ;
		g.setFont(f) ;
		g.drawText(t, juce::Rectangle<float>(x, y, w, h), j, false) ;
	}
	void pintarMod(juce::Graphics &g, juce::Rectangle<int> r) {
		juce::Graphics::ScopedSaveState ss(g) ;
		g.reduceClipRegion(r) ;
		g.setColour(fondo_) ;
		g.fillRect(r) ;
		g.addTransform(juce::AffineTransform::scale(r.getWidth() / 640.0f).translated((float)r.getX(), (float)r.getY())) ;
		bool cl = claro() ;
		juce::Colour pantalla = fondo_.interpolatedWith(tinta_, 0.09f), dim = fondo_.interpolatedWith(tinta_, 0.55f) ;
		g.setColour(pantalla) ;
		g.fillRoundedRectangle(10, 12, 620, 300, 10) ;
		g.setColour(tinta_) ;
		g.drawRoundedRectangle(10, 12, 620, 300, 10, 3) ;
		for (int i = 0; i < 8; i++)
			texto(g, juce::String::fromUTF8(vista_.mod.dest[i + 1].c_str()).substring(0, 5), cxMod(i) - 26, 20, 52, 26, 15, true, dim, juce::Justification::centred) ;
		for (int q = 0; q < 4; q++) {
			float y = 52.0f + q * 64.0f ;
			juce::Colour c = colorFuente(q, cl), sobre = cl ? juce::Colours::white : juce::Colour(0xff141414) ;
			g.setColour(c) ;
			g.fillRoundedRectangle(20, y, 180, 56, 8) ;
			texto(g, NOMBRE_FUENTE[q], 32, y + 3, 160, 28, 22, true, sobre) ;
			texto(g, juce::String::fromUTF8("⠿"), 150, y + 3, 44, 28, 20, true, sobre.withAlpha(0.8f), juce::Justification::centredRight) ;
			if (q < 3) {
				texto(g, juce::String::fromUTF8(vista_.mod.forma[q].c_str()), 32, y + 30, 80, 24, 16, true, sobre.withAlpha(0.9f)) ;
				texto(g, juce::String::fromUTF8(vista_.mod.ritmo[q].c_str()), 114, y + 30, 84, 24, 16, true, sobre.withAlpha(0.9f)) ;
			} else texto(g, "velocity", 32, y + 30, 160, 24, 16, false, sobre.withAlpha(0.9f)) ;
			for (int i = 0; i < 8; i++) {
				int a = vista_.mod.amt[q][i + 1] ;
				juce::Rectangle<float> cr(cxMod(i) - 23, y + 6, 46, 44) ;
				g.setColour(a ? c.withAlpha(0.25f + std::abs(a) / 140.0f) : tinta_.withAlpha(0.06f)) ;
				g.fillRoundedRectangle(cr, 6) ;
				texto(g, a ? (a > 0 ? "+" : "") + juce::String(a) : juce::String::fromUTF8("·"), cr.getX(), cr.getY(), cr.getWidth(), cr.getHeight(),
				      a ? 19.0f : 18.0f, true, a ? tinta_ : dim, juce::Justification::centred) ;
			}
		}
		g.setColour(tinta_) ;
		g.fillRoundedRectangle(36, 318, 96, 30, 15) ;
		texto(g, "MOD", 36, 318, 96, 30, 18, true, fondo_, juce::Justification::centred) ;
		texto(g, juce::String::fromUTF8("Arrastra una fuente a un parámetro."), 24, 360, 600, 28, 19, true, tinta_) ;
		texto(g, juce::String::fromUTF8("Montos: arriba / abajo · Shift fino · doble clic: 0"), 24, 392, 600, 24, 16, false, dim) ;
		texto(g, juce::String::fromUTF8("Forma y ritmo: arrástralos arriba / abajo"), 24, 418, 600, 24, 16, false, dim) ;
	}

	void pintarAyuda(juce::Graphics &g, juce::Rectangle<int> r) {
		g.setColour(juce::Colour(0xff2a2a2d)) ;
		g.fillRoundedRectangle(r.toFloat(), 8) ;
		float s = r.getWidth() / 640.0f ;
		auto a = r.reduced((int)(28 * s)) ;
		g.setColour(juce::Colour(0xffe8e8ea)) ;
		g.setFont(juce::Font(juce::FontOptions(juce::jmax(20.0f, 30.0f * s), juce::Font::bold))) ;
		g.drawText("Teclas y mouse", a.removeFromTop((int)(46 * s)), juce::Justification::centredLeft) ;
		const char *l[] = {"← →  otro parámetro", "↑ ↓  cambia el valor (Shift: fino)", "Arrastra un valor arriba / abajo",
		                   "Arrastra LFO, ENV o VEL a un parámetro", "Pad XY: pásate encima y arrastra un eje", "Rayita de color: su puntita es el monto"} ;
		float tam = juce::jmax(15.0f, 23.0f * s) ;
		g.setFont(juce::Font(juce::FontOptions(tam))) ;
		for (auto *t : l) g.drawFittedText(juce::String::fromUTF8(t), a.removeFromTop((int)(tam * 2.1f)), juce::Justification::centredLeft, 2) ;
	}

	void pintarNombre(juce::Graphics &g) {
		juce::String nm = juce::String::fromUTF8(proc_.Actual().c_str()) ;
		juce::String corto = nm.fromLastOccurrenceOf("/", false, false) ;
		juce::String carpeta = nm.upToLastOccurrenceOf("/", false, false).replace("Sintes/", "").replace("Sintes", "") ;
		auto r = nombreArea_ ;
		g.setColour(juce::Colour(0xfff1f1f3)) ;
		g.setFont(juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 22.0f, juce::Font::bold))) ;
		g.drawText(corto.isEmpty() ? "(ninguno)" : corto, r.removeFromTop(r.getHeight() * 3 / 5), juce::Justification::bottomLeft, true) ;
		g.setColour(juce::Colour(0xffb4b4ba)) ;
		g.setFont(juce::Font(juce::FontOptions(16.0f))) ;
		g.drawText(carpeta + juce::String::fromUTF8(" ▾"), r, juce::Justification::topLeft, true) ;
	}

	// el botón de la consola: su dirección y si contesta
	void actualizarConsola() {
		bConsola_.setButtonText((estado_ > 0 ? juce::String::fromUTF8("● ") : estado_ < 0 ? juce::String::fromUTF8("○ ") : juce::String()) + consola_) ;
		bConsola_.setColour(juce::TextButton::textColourOffId, estado_ > 0 ? juce::Colour(0xff5fd98a) : estado_ < 0 ? juce::Colour(0xffff7a7a) : juce::Colour(0xfff1f1f3)) ;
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
		m.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(localAreaToGlobal(nombreArea_)), [this](int r) {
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
			self->actualizarConsola() ;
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
				m.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(self->bTraer_.getScreenBounds()), [self, found, dir](int r) {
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
