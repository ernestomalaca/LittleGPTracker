// trk2als: la ventana de Chancho Sinte: todas las pantallas del sinte a la
// vez, tal cual las dibuja Chancho (en el orden de la flecha abajo), de orilla
// a orilla (MOD a doble ancho), con lo de computadora encima, en la letra de
// Chancho: arriba la barra del preset y la consola; las cajas
// se mueven con el mouse (arriba / abajo, Shift fino) y con las flechas
// (← → de caja en caja, ↑ ↓ el valor); MOD se ve completo (las 4 fuentes y
// sus 8 destinos) y sus fuentes se arrastran a un parámetro; los ejes de los
// pads XY se arrastran a lo que mueve una palanca; los puntos de las
// envolventes se arrastran. La navegación de Chancho se ve apagada (no se usa
// aquí). La ventana se estira guardando su proporción (sin bandas vacías).

#include "Procesador.h"
#include "BinaryData.h"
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
// todo se mide en "puntos" de Chancho: 4 pantallas de 640 de ancho, 2 pisos de
// 448, la barra de arriba y la de abajo. La ventana guarda esa proporción
const float ANCHO = 2560, BARRA = 0, PIE = 46 ;   // (lo de la barra de arriba vive en el octavo lugar: PRESET)
const juce::Colour NARANJA(0xffff8a1c) ;

// la letra de Chancho (DejaVu Sans Mono Bold, la de fábrica de la consola)
juce::Font letraChancho(float h) {
	static juce::Typeface::Ptr tf = juce::Typeface::createSystemTypefaceFor(BinaryData::DejaVuSansMonoBold_ttf, BinaryData::DejaVuSansMonoBold_ttfSize) ;
	return juce::Font(juce::FontOptions(tf).withHeight(h)) ;
}

} // namespace

class Ventana : public juce::AudioProcessorEditor, private juce::Timer {
public:
	explicit Ventana(ChanchoSinte &p) : AudioProcessorEditor(p), proc_(p) {
		setResizable(true, true) ;
		setResizeLimits(900, 300, 6000, 3000) ;
		altoPuntos_ = BARRA + 2 * 448 + PIE ;
		if (auto *c = getConstrainer()) c->setFixedAspectRatio(ANCHO / altoPuntos_) ;
		setSize(1400, (int)std::lround(1400 * altoPuntos_ / ANCHO)) ;
		setWantsKeyboardFocus(true) ;
		setOpaque(true) ;
		startTimerHz(15) ;
		consola_ = direccionConsola() ;
		if (proc_.Vivo()) temaActual_ = juce::String::fromUTF8(proc_.TemaActual().c_str()) ;
		probar(true) ;   // calladito: si la consola contesta, el punto se pone verde
	}

	void resized() override { acomodar() ; }

	void paint(juce::Graphics &g) override {
		g.fillAll(fondo_) ;
		float u = escala() ;
		botones_.clear() ;
		if (!proc_.Vivo()) {
			g.setColour(tinta_) ;
			g.setFont(letraChancho(32 * u)) ;
			g.drawText(juce::String::fromUTF8("Chancho no arrancó (revisa Documentos/Chancho)"), getLocalBounds(), juce::Justification::centred) ;
			return ;
		}
		g.setImageResamplingQuality(juce::Graphics::highResamplingQuality) ;
		puntas_.clear() ;
		for (int i = 0; i < (int)celdas_.size() && i < count_; i++) {
			juce::Rectangle<float> r = celdas_[(size_t)i] ;
			g.setOpacity(1.0f) ;   // (drawImage usa la opacidad del color de antes)
			if (img_[i].isValid()) g.drawImage(img_[i], r) ;
			pintarEncima(g, i, r) ;
			g.setColour(tinta_.withAlpha(0.12f)) ;   // (la rayita entre pantallas)
			g.drawRect(r, 1.0f) ;
		}
		if (!celdaPreset_.isEmpty()) pintarPreset(g, celdaPreset_) ;
		// lo que se arrastra
		if (arr_ == A_FUENTE || arr_ == A_EJE) {
			juce::Colour c = arr_ == A_FUENTE ? colorFuente(fuente_, claro()) : NARANJA ;
			juce::String t = arr_ == A_FUENTE ? NOMBRE_FUENTE[fuente_] : juce::String("palanca ") + EJES[eje_ & 3] ;
			g.setFont(letraChancho(juce::jmax(15.0f, 30 * u))) ;
			float w = g.getCurrentFont().getStringWidthFloat(t) + 24 ;
			juce::Rectangle<float> e((float)raton_.x - w - 16, (float)raton_.y - 54, w, 36) ;   // (arriba a la izquierda: no tapa a dónde va)
			g.setColour(c) ;
			g.fillRoundedRectangle(e, 8) ;
			g.setColour(claro() ? juce::Colours::white : juce::Colour(0xff141414)) ;
			g.drawText(t, e, juce::Justification::centred) ;
		}
		pintarPie(g, u) ;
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
			avisar(juce::String::fromUTF8(b->name.c_str()), shift ? "fino" : "") ;
			return true ;
		}
		return false ;   // (lo demás es de Live: la barra espaciadora, etc.)
	}

	// --- el mouse
	void mouseMove(const juce::MouseEvent &e) override {
		raton_ = e.getPosition() ;
		int k ; juce::Point<float> l ;
		int pad = -1, nodo = -1 ;
		if (enCelda(raton_, k, l) && !esMod(k)) {
			const auto &pads = vista_.pads[(size_t)k] ;
			for (int i = 0; i < (int)pads.size(); i++) {
				juce::Rectangle<float> pr((float)pads[(size_t)i].x - 30, (float)pads[(size_t)i].y - 40, (float)pads[(size_t)i].s + 60, (float)pads[(size_t)i].s + 80) ;
				if (pr.contains(l)) { pad = i ; padK_ = k ; }
			}
			nodo = nodoBajo(k, l) ;
			if (nodo >= 0) nodoK_ = k ;
		}
		if (pad != padHover_ || nodo != nodoHover_) { padHover_ = pad ; nodoHover_ = nodo ; repaint() ; }
		juce::String h = botonBajo(raton_) ;
		if (h != botonHover_) { botonHover_ = h ; repaint() ; }
		setMouseCursor(cursorPara(raton_)) ;
	}
	void mouseExit(const juce::MouseEvent &) override {
		if (arr_ == A_NADA) { padHover_ = -1 ; nodoHover_ = -1 ; botonHover_ = {} ; repaint() ; }
	}

	void mouseDown(const juce::MouseEvent &e) override {
		grabKeyboardFocus() ;
		raton_ = e.getPosition() ;
		inicio_ = raton_ ;
		acum_ = 0 ;
		arr_ = A_NADA ;
		// la barra de arriba
		juce::String b = botonBajo(raton_) ;
		if (b == "ant") { proc_.PasoPreset(-1) ; repaint() ; return ; }
		if (b == "sig") { proc_.PasoPreset(1) ; repaint() ; return ; }
		if (b == "nombre") { menuPresets() ; return ; }
		if (b == "tema") { menuTemas() ; return ; }
		if (b.startsWith("p")) { proc_.CargarPreset(proc_.Preset(b.substring(1).getIntValue())) ; repaint() ; return ; }
		if (b == "guardar") {
			pedirNombre("Guardar el sonido", [this](juce::String n) {
				avisar(proc_.GuardarPreset(n.toStdString()) ? "guardado" : "no se pudo guardar", n) ;
			}) ;
			return ;
		}
		if (b == "enviar") { enviar() ; return ; }
		if (b == "traer") { traer() ; return ; }
		if (b == "consola") { buscarConsola() ; return ; }
		int k ; juce::Point<float> l ;
		if (!enCelda(raton_, k, l)) return ;
		if (esMod(k) && downMod(k, l)) return ;
		// la puntita de una rayita de color: el monto
		for (auto &h : puntas_)
			if (h.k == k && h.r.expanded(4).contains(raton_.toFloat())) {
				arr_ = A_MONTO ; fuente_ = h.q ; dest_ = h.d ; monto0_ = vista_.mod.amt[h.q][h.d] ; anchoRaya_ = h.ancho ;
				return ;
			}
		// un punto de una envolvente
		int nodo = nodoBajo(k, l) ;
		if (nodo >= 0) {
			const auto &en = vista_.envs[(size_t)k][0] ;
			arr_ = A_NODO ; nodoK_ = k ; nodoHover_ = nodo ;
			altoNodo_ = (float)en.hh ;
			idNodo_ = en.id[nodo == 2 ? 3 : nodo] ;
			valNodo_ = (float)valor(k, idNodo_) ;
			susNodo_ = (float)valor(k, en.id[2]) ;
			startTimerHz(30) ;
			return ;
		}
		// los ejes de un pad XY (al pasar encima)
		if (padHover_ >= 0 && padK_ == k) {
			const auto &p = vista_.pads[(size_t)k][(size_t)padHover_] ;
			juce::Rectangle<float> vert((float)p.x, (float)p.y - 36, (float)p.s, 32), hor((float)p.x, (float)p.y + p.s + 4, (float)p.s, 32) ;
			if (vert.contains(l) || hor.contains(l)) {
				arr_ = A_EJE ;
				eje_ = padHover_ * 2 + (vert.contains(l) ? 1 : 0) ;   // 0 izq X, 1 izq Y, 2 der X, 3 der Y
				avisar(juce::String("palanca ") + EJES[eje_ & 3], juce::String::fromUTF8("suéltala en un parámetro que se prende")) ;
				startTimerHz(30) ;
				repaint() ;
				return ;
			}
		}
		// una caja: el cursor ahí, y arrastrar cambia su valor
		for (auto &bx : vista_.boxes[(size_t)k])
			if (bx.id && usable(k) && juce::Rectangle<float>((float)bx.x, (float)bx.y, (float)bx.w, (float)bx.h).contains(l)) {
				curK_ = k ; curId_ = bx.id ;
				arr_ = A_VALOR ;
				avisar(juce::String::fromUTF8(bx.name.c_str()), "") ;
				startTimerHz(30) ;
				repaint() ;
				return ;
			}
	}

	void mouseDrag(const juce::MouseEvent &e) override {
		juce::Point<int> antes = raton_ ;
		raton_ = e.getPosition() ;
		bool fino = e.mods.isShiftDown() ;
		float pp = puntosPorPixel(nodoK_) ;
		if (arr_ == A_VALOR) {
			const ChanchoWorld::Box *b = caja(curK_, curId_) ;
			if (!b) return ;
			float porPaso = pxPorPaso(*b) * (fino ? 5.0f : 1.0f) ;
			acum_ += (float)(antes.y - raton_.y) ;
			int n = (int)(acum_ / porPaso) ;
			if (n) {
				acum_ -= n * porPaso ;
				proc_.Mover(curK_, b->id, n > 0 ? M_RIGHT : M_LEFT, std::abs(n)) ;
				avisar(juce::String::fromUTF8(b->name.c_str()), fino ? "fino" : "") ;
			}
		} else if (arr_ == A_NODO) {
			// de lado: el tiempo (attack, decay, release), en su tramo (como lo dibuja
			// Chancho: log, de 0 a su máximo); arriba / abajo: el sustain
			float f = fino ? 0.2f : 1.0f ;
			const auto &ev = vista_.envs[(size_t)nodoK_][0] ;
			int z = nodoHover_ ;
			float zw = (float)juce::jmax(1, ev.zw[z]), zm = (float)juce::jmax(1, ev.zmax[z]) ;
			float L = std::log(1.0f + zm / 5.0f) ;
			float pos = zw * std::log(1.0f + valNodo_ / 5.0f) / L ;   // dónde va el punto en su tramo
			pos = juce::jlimit(0.0f, zw, pos + (raton_.x - antes.x) * pp * f) ;
			valNodo_ = juce::jlimit(0.0f, zm, 5.0f * (std::exp(pos / zw * L) - 1.0f)) ;
			proc_.Fijar(idNodo_, (int)std::lround(valNodo_)) ;
			juce::String txt = juce::String((int)std::lround(valNodo_)) + " ms" ;
			if (nodoHover_ == 1) {
				// el sustain en dB, siguiendo la altura (de 0 dB arriba a -60 abajo)
				float g = std::pow(10.0f, susNodo_ / 20.0f) ;
				g -= (raton_.y - antes.y) * pp / juce::jmax(1.0f, altoNodo_) * f ;
				g = juce::jlimit(0.001f, 1.0f, g) ;
				susNodo_ = juce::jlimit(-60.0f, 0.0f, 20.0f * std::log10(g)) ;
				const auto &en = vista_.envs[(size_t)nodoK_][0] ;
				proc_.Fijar(en.id[2], (int)std::lround(susNodo_)) ;
				txt += juce::String::fromUTF8(" · SUSTAIN ") + juce::String((int)std::lround(susNodo_)) + " dB" ;
			}
			static const char *nom[3] = {"ATTACK", "DECAY", "RELEASE"} ;
			avisar(nom[nodoHover_ & 3], txt + (fino ? " (fino)" : "")) ;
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
		if (arr_ == A_FUENTE && raton_.getDistanceFrom(inicio_) < 6) {
			avisar(NOMBRE_FUENTE[fuente_], juce::String::fromUTF8("elegida: sus cajas abajo (FORMA, RITMO...) · arrástrala a un parámetro para modular")) ;
		} else if (arr_ == A_FUENTE) {
			auto d = destinoBajo(raton_) ;
			const ChanchoWorld::Box *b = d.first >= 0 ? caja(d.first, d.second) : nullptr ;
			if (b && b->dest > 0) {
				int a = vista_.mod.amt[fuente_][b->dest] ;
				fijarMonto(fuente_, b->dest, a ? a : 50, false) ;
				avisar(juce::String(NOMBRE_FUENTE[fuente_]) + juce::String::fromUTF8(" → ") + juce::String::fromUTF8(b->name.c_str()),
				       juce::String::fromUTF8("arrastra la puntita de su rayita para el monto")) ;
			} else avisar(juce::String::fromUTF8("no quedó"), juce::String::fromUTF8("suéltalo en algo que se prende")) ;
		} else if (arr_ == A_EJE) {
			auto d = destinoBajo(raton_) ;
			const ChanchoWorld::Box *b = d.first >= 0 ? caja(d.first, d.second) : nullptr ;
			if (b && b->pal) {
				juce::String nm = juce::String::fromUTF8(b->name.c_str()), ej = EJES[eje_ & 3] ;
				juce::Component::SafePointer<Ventana> self(this) ;
				proc_.Palanca(eje_, b->id, [self, nm, ej](bool ok) {
					if (!self) return ;
					if (ok) self->avisar(juce::String("palanca ") + ej + juce::String::fromUTF8(" → ") + nm, "desde / hasta en PALANCAS") ;
					else self->avisar(juce::String("palanca ") + ej, juce::String::fromUTF8("ya mueve 3: quita uno en PALANCAS")) ;
				}) ;
			} else avisar(juce::String::fromUTF8("no quedó"), juce::String::fromUTF8("suéltala en algo que se prende")) ;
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
			if (celdaMod(k, l, q, d)) { fijarMonto(q, d, 0, false) ; return ; }
		}
		for (auto &h : puntas_)
			if (h.k == k && h.r.expanded(4).contains(e.getPosition().toFloat())) { fijarMonto(h.q, h.d, 0, false) ; return ; }
	}

	void mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &w) override {
		if (celdaPreset_.contains(e.position)) {   // en PRESET: la rueda pasa de sonido
			rueda_ += w.deltaY * 6.0f ;
			int n = (int)rueda_ ;
			if (n) { rueda_ -= n ; proc_.PasoPreset(n > 0 ? -1 : 1) ; repaint() ; }
			return ;
		}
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
	juce::Image img_[8] ;
	int count_ = 0 ;
	ChanchoWorld::Panels vista_ ;   // (sin los pixeles: esos van a img_)
	std::vector<juce::Rectangle<float>> celdas_ ;
	std::vector<int> anchoCelda_ ;   // 640 o 1280 (MOD)
	juce::Rectangle<float> celdaPreset_ ;
	juce::String temaActual_ ;
	float altoPuntos_ = 0 ;
	unsigned serial_ = 0 ;
	juce::Colour fondo_ {0xfff4f3ef}, tinta_ {0xff141414} ;
	// el cursor: la caja (dibujo, variable)
	int curK_ = -1 ;
	uint32_t curId_ = 0 ;
	// arrastrar
	enum { A_NADA, A_VALOR, A_MONTO, A_CELDA, A_FUENTE, A_EJE, A_FORMA, A_RITMO, A_NODO } ;
	int arr_ = A_NADA ;
	juce::Point<int> raton_, inicio_ ;
	float acum_ = 0, anchoRaya_ = 1, rueda_ = 0 ;
	int fuente_ = 0, dest_ = 0, monto0_ = 0, eje_ = 0 ;
	std::pair<int, uint32_t> destino_ {-1, 0} ;
	int padHover_ = -1, padK_ = -1, nodoHover_ = -1, nodoK_ = -1 ;
	uint32_t idNodo_ = 0 ;
	float valNodo_ = 0, susNodo_ = 0, altoNodo_ = 1 ;
	struct Punta { int k, q, d ; juce::Rectangle<float> r ; float ancho ; } ;
	std::vector<Punta> puntas_ ;
	// la barra de arriba: dónde quedó cada cosa
	std::map<juce::String, juce::Rectangle<float>> botones_ ;
	juce::String botonHover_ ;
	// la consola
	juce::String consola_ ;
	int estado_ = 0 ;   // la consola: 0 no se sabe, 1 contesta, -1 no contesta
	juce::String aviso_, avisoTxt_ ;
	static constexpr const char *EJES[4] = {"izq X", "izq Y", "der X", "der Y"} ;

	float escala() const { return getWidth() / ANCHO ; }
	bool claro() const { return fondo_.getPerceivedBrightness() > 0.5f ; }
	bool esMod(int k) const { return vista_.synth && k >= 0 && k < (int)vista_.kind.size() && vista_.kind[(size_t)k] == 5 ; }
	// las cajas que se mueven con el mouse (PALANCAS todavía no: su renglón)
	bool usable(int k) const { return k >= 0 && k < (int)vista_.kind.size() && !(vista_.synth && vista_.kind[(size_t)k] == 6) ; }
	void avisar(const juce::String &que, const juce::String &txt) { aviso_ = que ; avisoTxt_ = txt ; repaint() ; }
	void actualizarConsola() { repaint() ; }

	int valor(int k, uint32_t id) const {
		for (auto &kk : vista_.boxes) for (auto &b : kk) if (b.id == id) return b.val ;
		(void)k ;
		return 0 ;
	}
	int nodoBajo(int k, juce::Point<float> l) const {
		if (k < 0 || k >= (int)vista_.envs.size() || vista_.envs[(size_t)k].empty() || !usable(k)) return -1 ;
		const auto &en = vista_.envs[(size_t)k][0] ;
		for (int i = 0; i < 3; i++)
			if (l.getDistanceFrom({(float)en.nx[i], (float)en.ny[i]}) < 22) return i ;
		return -1 ;
	}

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

	// las pantallas en pisos de 4 (MOD ocupa dos), de orilla a orilla
	void acomodar() {
		celdas_.clear() ;
		anchoCelda_.clear() ;
		float u = escala() ;
		int col = 0, fila = 0 ;
		for (int i = 0; i < count_; i++) {
			int w = 1 ;   // (MOD también: el mismo dibujo que en la consola)
			if (col + w > 4) { col = 0 ; fila++ ; }
			celdas_.push_back({col * 640 * u, (BARRA + fila * 448) * u, w * 640 * u, 448 * u}) ;
			anchoCelda_.push_back(w * 640) ;
			col += w ;
		}
		// el octavo lugar: el preset y la consola (lo de computadora)
		celdaPreset_ = {} ;
		if (count_ > 0) {
			if (col + 1 > 4) { col = 0 ; fila++ ; }
			celdaPreset_ = {col * 640 * u, (BARRA + fila * 448) * u, 640 * u, 448 * u} ;
		}
		float alto = BARRA + (fila + 1) * 448 + PIE ;
		if (count_ > 0 && std::abs(alto - altoPuntos_) > 1) {   // (otro número de pisos: otra proporción)
			altoPuntos_ = alto ;
			if (auto *c = getConstrainer()) c->setFixedAspectRatio(ANCHO / altoPuntos_) ;
			setSize(getWidth(), (int)std::lround(getWidth() * altoPuntos_ / ANCHO)) ;
		}
	}
	float puntosPorPixel(int k) const {
		if (k < 0 || k >= (int)celdas_.size()) return 1.0f ;
		return anchoCelda_[(size_t)k] / celdas_[(size_t)k].getWidth() ;
	}

	// de la pantalla a un dibujo (y sus coordenadas de 640 x 448, o 1280 x 448 en MOD)
	bool enCelda(juce::Point<int> p, int &k, juce::Point<float> &l) const {
		for (int i = 0; i < (int)celdas_.size() && i < count_; i++)
			if (celdas_[(size_t)i].contains(p.toFloat())) {
				k = i ;
				float s = puntosPorPixel(i) ;
				l = {(p.x - celdas_[(size_t)i].getX()) * s, (p.y - celdas_[(size_t)i].getY()) * s} ;
				return true ;
			}
		return false ;
	}
	juce::Rectangle<float> aPantalla(int k, float x, float y, float w, float h) const {
		auto r = celdas_[(size_t)k] ;
		float s = 1.0f / puntosPorPixel(k) ;
		return {r.getX() + x * s, r.getY() + y * s, w * s, h * s} ;
	}

	juce::MouseCursor cursorPara(juce::Point<int> p) const {
		if (botonBajo(p).isNotEmpty()) return juce::MouseCursor::PointingHandCursor ;
		int k ; juce::Point<float> l ;
		if (!enCelda(p, k, l)) return juce::MouseCursor::NormalCursor ;
		for (auto &h : puntas_) if (h.k == k && h.r.expanded(4).contains(p.toFloat())) return juce::MouseCursor::LeftRightResizeCursor ;
		if (esMod(k)) {
			int q, d ;
			if (celdaMod(k, l, q, d)) return juce::MouseCursor::UpDownResizeCursor ;
			if (fuenteMod(k, l, q)) return juce::MouseCursor::DraggingHandCursor ;
		}
		if (nodoBajo(k, l) >= 0) return juce::MouseCursor::DraggingHandCursor ;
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
		if (const ChanchoWorld::Box *b = caja(curK_, curId_)) avisar(juce::String::fromUTF8(b->name.c_str()), "") ;
		repaint() ;
	}

	void fijarMonto(int q, int d, int a, bool fino) {
		a = juce::jlimit(-100, 100, a) ;
		if (q < 0 || q > 3 || d < 1 || d > 8) return ;
		if (vista_.mod.amt[q][d] == a) return ;
		vista_.mod.amt[q][d] = a ;   // (se ve ya; Chancho lo confirma al redibujar)
		proc_.Monto(q, d, a) ;
		avisar(juce::String(NOMBRE_FUENTE[q]) + juce::String::fromUTF8(" → ") + juce::String::fromUTF8(vista_.mod.dest[d].c_str()),
		       (a > 0 ? "+" : "") + juce::String(a) + (fino ? " (fino)" : "")) ;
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
		proc_.PedirDibujos() ;
		auto v = proc_.vista() ;
		if (v->serial.load() == serial_) return ;
		serial_ = v->serial.load() ;
		int antes = count_ ;
		std::vector<int> kindAntes = vista_.kind ;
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
			fondo_ = juce::Colour(0xFF000000u | v->p.bg) ;   // (los colores del tema de Chancho)
			tinta_ = juce::Colour(0xFF000000u | v->p.fg) ;
			// lo demás (cajas, pads, MOD), sin los pixeles; el monto que se está arrastrando no se pisa
			int guardado = (arr_ == A_MONTO || arr_ == A_CELDA) ? vista_.mod.amt[fuente_][dest_] : 0 ;
			vista_.count = v->p.count ;
			vista_.boxes = v->p.boxes ;
			vista_.pads = v->p.pads ;
			vista_.envs = v->p.envs ;
			vista_.modGeom = v->p.modGeom ;
			vista_.kind = v->p.kind ;
			vista_.mod = v->p.mod ;
			vista_.synth = v->p.synth ;
			if (arr_ == A_MONTO || arr_ == A_CELDA) vista_.mod.amt[fuente_][dest_] = guardado ;
		}
		if (count_ != antes || vista_.kind != kindAntes) acomodar() ;
		if (curK_ < 0 || !caja(curK_, curId_)) {
			curK_ = -1 ;
			for (int k = 0; k < count_ && curK_ < 0; k++)
				if (usable(k)) for (auto &b : vista_.boxes[(size_t)k]) if (b.id) { curK_ = k ; curId_ = b.id ; break ; }
		}
		repaint() ;
	}

	// --- la barra de arriba, en la letra de Chancho: ‹ el sonido › ... GUARDAR ENVIAR TRAER · la consola
	juce::String botonBajo(juce::Point<int> p) const {
		for (auto &b : botones_) if (b.second.contains(p.toFloat())) return b.first ;
		return {} ;
	}
	// --- el octavo lugar, PRESET, como una pantalla de Chancho: la lista de
	// sonidos (clic: ese; la rueda: pasar; la carpeta: el menú), y abajo sus
	// cajas: GUARDAR, ENVIAR, TRAER, la CONSOLA
	void pintarPreset(juce::Graphics &g, juce::Rectangle<float> r) {
		float s = r.getWidth() / 640.0f ;
		auto P = [&](float x, float y, float w, float h) { return juce::Rectangle<float>(r.getX() + x * s, r.getY() + y * s, w * s, h * s) ; } ;
		juce::Colour pantalla = fondo_.interpolatedWith(tinta_, 0.09f), dim = fondo_.interpolatedWith(tinta_, 0.5f) ;
		g.setColour(fondo_) ;
		g.fillRect(r) ;
		g.setColour(pantalla) ;
		g.fillRoundedRectangle(P(10, 12, 620, 288), 10 * s) ;
		g.setColour(tinta_) ;
		g.drawRoundedRectangle(P(10, 12, 620, 288), 10 * s, 3 * s) ;
		// la carpeta (el menú)
		int cur = proc_.PresetActual(), n = proc_.NumPresets() ;
		juce::String nm = juce::String::fromUTF8(proc_.Actual().c_str()) ;
		juce::String carpeta = nm.upToLastOccurrenceOf("/", false, false).replace("Sintes/", "").replace("Sintes", "").toLowerCase() ;
		g.setFont(letraChancho(20 * s)) ;
		g.setColour(botonHover_ == "nombre" ? tinta_ : dim) ;
		juce::String cf = carpeta + juce::String::fromUTF8(" ▾") ;
		g.drawText(cf, P(28, 18, 360, 34), juce::Justification::centredLeft) ;
		botones_["nombre"] = P(20, 16, 380, 36) ;
		// el tema (los de Chancho, como en Proyecto)
		g.setColour(botonHover_ == "tema" ? tinta_ : dim) ;
		g.drawText(juce::String::fromUTF8("tema: ") + temaActual_ + juce::String::fromUTF8(" ▾"), P(400, 18, 210, 34), juce::Justification::centredRight) ;
		botones_["tema"] = P(400, 16, 220, 36) ;
		// la lista: dos antes, el de ahora, dos después
		for (int i = -2; i <= 2; i++) {
			int idx = cur + i ;
			float y = 176 + i * 46 - 22 ;
			juce::Rectangle<float> rr = P(20, y, 600, 44) ;
			if (idx < 0 || idx >= n) continue ;
			juce::String t = juce::String::fromUTF8(proc_.Preset(idx).c_str()).fromLastOccurrenceOf("/", false, false) ;
			if (i == 0) {
				g.setColour(tinta_) ;
				g.fillRoundedRectangle(rr, 6 * s) ;
				g.setColour(fondo_) ;
				g.setFont(letraChancho(30 * s)) ;
				g.drawText(juce::String::fromUTF8("‹  ") + t, rr.withTrimmedLeft(14 * s), juce::Justification::centredLeft) ;
				g.drawText(juce::String::fromUTF8("›"), rr.withTrimmedRight(18 * s), juce::Justification::centredRight) ;
				botones_["ant"] = rr.withWidth(60 * s) ;
				botones_["sig"] = rr.withTrimmedLeft(rr.getWidth() - 60 * s) ;
			} else {
				juce::String id = "p" + juce::String(idx) ;
				g.setColour(botonHover_ == id ? tinta_ : dim) ;
				g.setFont(letraChancho(24 * s)) ;
				g.drawText(t, rr.withTrimmedLeft(46 * s), juce::Justification::centredLeft) ;
				botones_[id] = rr ;
			}
		}
		// la pestaña
		g.setColour(tinta_) ;
		g.fillRoundedRectangle(P(30, 308, 120, 30), 15 * s) ;
		g.setColour(fondo_) ;
		g.setFont(letraChancho(18 * s)) ;
		g.drawText("PRESET", P(30, 308, 120, 30), juce::Justification::centred) ;
		// las cajas, como las de Chancho
		struct C { const char *id, *nombre ; juce::String valor ; } cs[4] = {
			{"guardar", "GUARDAR", "nuevo"}, {"enviar", "ENVIAR", "a consola"}, {"traer", "TRAER", "de consola"}, {"consola", "CONSOLA", consola_}} ;
		for (int i = 0; i < 4; i++) {
			juce::Rectangle<float> bx = P(10.0f + i * 155.0f, 348, 148, 92) ;
			bool hot = botonHover_ == cs[i].id ;
			if (hot) { g.setColour(NARANJA) ; g.drawRoundedRectangle(bx, 7 * s, 3.0f) ; }
			g.setColour(dim) ;
			g.setFont(letraChancho(21 * s)) ;
			g.drawText(cs[i].nombre, P(22.0f + i * 155.0f, 352, 130, 28), juce::Justification::centredLeft) ;
			g.setColour(tinta_) ;
			float tam = i == 3 ? 21.0f : 27.0f ;
			g.setFont(letraChancho(tam * s)) ;
			juce::Rectangle<float> vr = P(22.0f + i * 155.0f, 384, 130, 34) ;
			if (i == 3) {
				juce::Colour pc = estado_ > 0 ? juce::Colour(0xff2b9a4a) : estado_ < 0 ? juce::Colour(0xffd23c3c) : dim ;
				g.setColour(pc) ;
				g.fillEllipse(P(22.0f + i * 155.0f, 394, 14, 14)) ;
				g.setColour(tinta_) ;
				vr = vr.withTrimmedLeft(22 * s) ;
			}
			g.drawFittedText(cs[i].valor, vr.toNearestInt(), juce::Justification::centredLeft, 1, 0.7f) ;
			botones_[cs[i].id] = bx ;
		}
	}

	// la barra de abajo: lo que pasó (en naranja, qué) o los tips
	void pintarPie(juce::Graphics &g, float u) {
		float y0 = getHeight() - PIE * u ;
		g.setColour(fondo_) ;
		g.fillRect(0.0f, y0, (float)getWidth(), PIE * u) ;
		g.setColour(tinta_) ;
		g.fillRect(0.0f, y0, (float)getWidth(), 3 * u) ;
		g.setFont(letraChancho(25 * u)) ;
		float x = 18 * u ;
		if (aviso_.isNotEmpty()) {
			float w = g.getCurrentFont().getStringWidthFloat(aviso_) + 20 * u ;
			juce::Rectangle<float> r(x, y0 + 9 * u, w, PIE * u - 14 * u) ;
			g.setColour(NARANJA) ;
			g.fillRoundedRectangle(r, 6 * u) ;
			g.setColour(juce::Colour(0xff141414)) ;
			g.drawText(aviso_, r, juce::Justification::centred) ;
			x = r.getRight() + 14 * u ;
		}
		g.setColour(tinta_.withAlpha(0.85f)) ;
		juce::String t = aviso_.isNotEmpty() ? avisoTxt_
		               : juce::String::fromUTF8("← → otro parámetro · ↑ ↓ el valor (Shift: fino) · arrastra un LFO, ENV o VEL a un parámetro · los puntos de las envolventes también") ;
		g.drawText(t, juce::Rectangle<float>(x, y0 + 3 * u, getWidth() - x - 18 * u, PIE * u - 3 * u), juce::Justification::centredLeft, true) ;
	}

	// --- sobre un dibujo de Chancho: el cursor, las rayitas de MOD, lo que se prende, los ejes, los puntos
	void pintarEncima(juce::Graphics &g, int k, juce::Rectangle<float> r) {
		float s = r.getWidth() / 640.0f ;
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
		// los puntos de la envolvente: se encienden al pasar
		if (nodoK_ == k && nodoHover_ >= 0 && k < (int)vista_.envs.size() && !vista_.envs[(size_t)k].empty()) {
			const auto &en = vista_.envs[(size_t)k][0] ;
			juce::Point<float> c = aPantalla(k, (float)en.nx[nodoHover_], (float)en.ny[nodoHover_], 0, 0).getPosition() ;
			float rad = 18 * s ;
			g.setColour(NARANJA.withAlpha(0.3f)) ;
			g.fillEllipse(c.x - rad, c.y - rad, rad * 2, rad * 2) ;
			g.setColour(NARANJA) ;
			g.drawEllipse(c.x - rad, c.y - rad, rad * 2, rad * 2, 3.0f) ;
		}
		// los pads XY: al pasar encima salen sus dos ejes para arrastrar
		if (padK_ == k && padHover_ >= 0 && padHover_ < (int)vista_.pads[(size_t)k].size()) {
			const auto &p = vista_.pads[(size_t)k][(size_t)padHover_] ;
			g.setFont(letraChancho(juce::jmax(12.0f, 20.0f * s))) ;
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

	// --- MOD: el mismo dibujo que en la consola. Arriba las fuentes (clic: la
	// elige para las cajas de abajo; arrastrarla: modula), abajo los destinos
	// (arriba / abajo: el monto; doble clic: 0)
	bool celdaMod(int k, juce::Point<float> l, int &q, int &d) const {
		if (k < 0 || k >= (int)vista_.modGeom.size() || !vista_.modGeom[(size_t)k].ok) return false ;
		const auto &m = vista_.modGeom[(size_t)k] ;
		if (l.y < m.y0 || l.y >= m.y0 + 8 * m.rh || l.x < m.X + m.nw || l.x >= m.X + m.nw + 4 * m.cw) return false ;
		q = (int)((l.x - m.X - m.nw) / m.cw) ;
		d = 1 + (int)((l.y - m.y0) / m.rh) ;
		return q >= 0 && q < 4 && d >= 1 && d <= 8 ;
	}
	bool fuenteMod(int k, juce::Point<float> l, int &q) const {
		if (k < 0 || k >= (int)vista_.modGeom.size() || !vista_.modGeom[(size_t)k].ok) return false ;
		const auto &m = vista_.modGeom[(size_t)k] ;
		if (l.y < m.Y || l.y >= m.Y + m.hh + 4 || l.x < m.X + m.nw || l.x >= m.X + m.nw + 4 * m.cw) return false ;
		q = (int)((l.x - m.X - m.nw) / m.cw) ;
		return q >= 0 && q < 4 ;
	}
	bool downMod(int k, juce::Point<float> l) {
		int q, d ;
		if (celdaMod(k, l, q, d)) {
			arr_ = A_CELDA ; fuente_ = q ; dest_ = d ;
			proc_.ElegirMod(k, q, d) ;   // (las cajas de abajo: esa fuente, ese destino)
			startTimerHz(30) ;
			return true ;
		}
		if (fuenteMod(k, l, q)) {
			fuente_ = q ;
			arr_ = A_FUENTE ;
			proc_.ElegirMod(k, q, 0) ;
			startTimerHz(30) ;
			repaint() ;
			return true ;
		}
		return false ;   // (las cajas de abajo: como las demás)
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
		m.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(localAreaToGlobal(botones_["nombre"].toNearestInt())), [this](int r) {
			if (r > 0) { proc_.CargarPreset(proc_.Preset(r - 1)) ; repaint() ; }
		}) ;
	}

	void menuTemas() {
		juce::PopupMenu m ;
		auto ts = proc_.Temas() ;
		for (int i = 0; i < (int)ts.size(); i++) m.addItem(i + 1, juce::String::fromUTF8(ts[(size_t)i].c_str()), true, temaActual_ == juce::String::fromUTF8(ts[(size_t)i].c_str())) ;
		m.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(localAreaToGlobal(botones_["tema"].toNearestInt())), [this, ts](int r) {
			if (r <= 0) return ;
			temaActual_ = juce::String::fromUTF8(ts[(size_t)(r - 1)].c_str()) ;
			proc_.CambiarTema(ts[(size_t)(r - 1)]) ;
			avisar("TEMA", temaActual_) ;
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
			self->aviso_ = "CONSOLA" ;
			self->avisoTxt_ = s ;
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
				if (found.isEmpty()) { self->aviso_ = "CONSOLA" ; self->avisoTxt_ = "no contesta " + dir ; self->estado_ = -1 ; self->repaint() ; return ; }
				self->aviso_ = "" ; self->avisoTxt_ = "" ;
				self->estado_ = 1 ;
				juce::PopupMenu m ;
				for (int i = 0; i < found.size(); i++) m.addItem(i + 1, found[i].replace("Sintes/", "")) ;
				m.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(self->localAreaToGlobal(self->botones_["traer"].toNearestInt())), [self, found, dir](int r) {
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
				if (mb.getSize() < 20) { self->aviso_ = "CONSOLA" ; self->avisoTxt_ = "no se pudo traer" ; self->repaint() ; return ; }
				juce::File f = ChanchoSinte::Raiz().getChildFile("presets").getChildFile(name).getChildFile("preset.xml") ;
				f.getParentDirectory().createDirectory() ;
				f.replaceWithData(mb.getData(), mb.getSize()) ;
				self->proc_.RehacerLista() ;
				self->proc_.CargarPreset(name.toStdString()) ;
				self->aviso_ = juce::String::fromUTF8("TRAÍDO") ; self->avisoTxt_ = name.fromLastOccurrenceOf("/", false, false) ;
				self->repaint() ;
			}) ;
		}) ;
	}
} ;

juce::AudioProcessorEditor *crearVentana(ChanchoSinte &p) { return new Ventana(p) ; }
