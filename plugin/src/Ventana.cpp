// trk2als: la ventana de Chancho Sinte: todas las pantallas del sinte a la
// vez, tal cual las dibuja Chancho (en el orden de la flecha abajo), de orilla
// a orilla, con lo de computadora encima, en la letra de Chancho: arriba la
// barra (el logo, el preset y su carpeta, guardar, la consola, el tema); en el
// octavo lugar, qué es esto (una frase al azar) y de dónde viene. Las cajas se
// mueven con el mouse (arriba / abajo, Shift fino) y con las flechas (← → de
// caja en caja, ↑ ↓ el valor); MOD se ve completo y sus fuentes se arrastran a
// un parámetro; los pads XY: su punto es la palanca y las barras de sus ejes
// se arrastran a lo que mueve una palanca; los puntos de las envolventes y el
// del filtro se arrastran. La navegación de Chancho se ve apagada (no se usa
// aquí). La ventana se estira guardando su proporción (sin bandas vacías).

#include "Procesador.h"
#include "BinaryData.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <map>
#include <random>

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
const float ANCHO = 2560, BARRA = 74, PIE = 46 ;
const juce::Colour NARANJA(0xffff8a1c), ROSA(0xfff2a0b8) ;

// la letra de Chancho (DejaVu Sans Mono Bold, la de fábrica de la consola)
juce::Font letraChancho(float h) {
	static juce::Typeface::Ptr tf = juce::Typeface::createSystemTypefaceFor(BinaryData::DejaVuSansMonoBold_ttf, BinaryData::DejaVuSansMonoBold_ttfSize) ;
	return juce::Font(juce::FontOptions(tf).withHeight(h)) ;
}

// --- el octavo lugar: una frase al azar cada vez que se abre (frases.txt, en
// la carpeta de Chancho: "TIPO: texto" por renglón; *así* va en naranja)
const char *FRASES_DE_FABRICA =
	"# Las frases de la caja de abajo a la derecha de Chancho Sinte.\n"
	"# Una por renglón: TIPO: texto. Lo que va entre *asteriscos* sale en naranja.\n"
	"# Los renglones que empiezan con # no salen. Cambia, quita o pon las tuyas.\n"
	"QUÉ ES: El sinte de *Chancho 6*, el tracker de bolsillo. Diseña aquí, toca en la consola: *suena igual*.\n"
	"QUÉ ES: Diseña con el mouse. Toca en la consola. *Suena igual.*\n"
	"QUÉ ES: Hecho con código abierto: *Plaits*, *Open303* y *Rings*, juntos en tu bolsillo.\n"
	"TIP: *Shift* + arrastrar: ajuste fino.\n"
	"TIP: Doble clic en un monto de MOD: regresa a *0*.\n"
	"TIP: Arrastra *LFO 1* a FREQ y tienes wobble.\n"
	"TIP: En el pad XY, arrastra el punto: *es la palanca*.\n"
	"TIP: *a consola* manda este sonido a tu RG353V.\n"
	"TIP: ← → otro parámetro. ↑ ↓ el valor.\n"
	"TIP: El punto del filtro: ← → FREQ, ↑ ↓ RESO.\n"
	"TIP: Clic en una fuente del MOD la elige. *Arrástrala* para modular.\n"
	"TIP: Sobre una celda del MOD, arrastra ↑ ↓: *el monto*.\n"
	"TIP: Cada eje de una palanca mueve hasta *3 parámetros*.\n"
	"TIP: La *rueda del mouse* también cambia valores.\n"
	"TIP: *de consola* trae el sonido que tienes en la RG353V.\n"
	"TIP: Los puntos de las envolventes se arrastran. *Shift: fino.*\n"
	"A LOS CHANCHOS LES GUSTA: *El lodo.* Casi no sudan: así se refrescan.\n"
	"A LOS CHANCHOS LES GUSTA: *Las trufas.* Las encuentran con el hocico.\n"
	"A LOS CHANCHOS LES GUSTA: Los *bajos gordos*. Prueba el motor acid.\n"
	"A LOS CHANCHOS LES GUSTA: El *doble seis*. Por eso se llama Chancho 6.\n"
	"A LOS CHANCHOS LES GUSTA: Rascarse la espalda en un árbol. *Y en una reverb larga.*\n"
	"A LOS CHANCHOS LES GUSTA: La siesta. *Pero no a media canción.*\n"
	"A LOS CHANCHOS LES GUSTA: *Jugar.* Con pelotas, con paja, con lo que sea.\n"
	"A LOS CHANCHOS LES GUSTA: *Dormir juntitos*, acurrucados.\n"
	"A LOS CHANCHOS LES GUSTA: Platicar: usan *más de 20 sonidos* distintos.\n"
	"A LOS CHANCHOS LES GUSTA: Las mamás gruñen *con ritmo* al amamantar. Su primera canción.\n"
	"A LOS CHANCHOS LES GUSTA: Aprenderse *su nombre*. Son muy listos.\n"
	"A LOS CHANCHOS LES GUSTA: Un *groove que entra en el 1*.\n"
	"A LOS CHANCHOS LES GUSTA: Capturar ideas *con la estrella*.\n"
	"A LOS CHANCHOS LES GUSTA: El *acid a medianoche*.\n"
	"A LOS CHANCHOS LES GUSTA: Las palancas que *regresan al centro*.\n" ;

struct Frase { juce::String tipo, texto ; } ;
std::vector<Frase> leerFrases() {
	juce::File f = ChanchoSinte::Raiz().getChildFile("frases.txt") ;
	if (!f.existsAsFile()) f.replaceWithText(juce::String::fromUTF8(FRASES_DE_FABRICA)) ;
	std::vector<Frase> v ;
	juce::StringArray ls ;
	ls.addLines(f.loadFileAsString()) ;
	for (auto l : ls) {
		l = l.trim() ;
		if (l.isEmpty() || l.startsWith("#") || !l.contains(":")) continue ;
		Frase fr { l.upToFirstOccurrenceOf(":", false, false).trim().toUpperCase(), l.fromFirstOccurrenceOf(":", false, false).trim() } ;
		if (fr.texto.isNotEmpty()) v.push_back(fr) ;
	}
	if (v.empty()) v.push_back({"QUÉ ES", juce::String::fromUTF8("El sinte de *Chancho 6*.")}) ;
	return v ;
}

// de dónde viene: cada caja abre la página de su proyecto
struct Origen { const char *etiqueta, *valor, *quien, *url ; } ;
const Origen ORIGENES[4] = {
	{"MOTORES", "Plaits", "Plaits · Mutable Instruments (Émilie Gillet) · clic: abre su página", "https://github.com/pichenettes/eurorack"},
	{"ACID", "Open303", "Open303 · Robin Schmidt · clic: abre su página", "https://sourceforge.net/projects/open303/"},
	{"REVERB", "Rings", "Rings · Mutable Instruments (Émilie Gillet) · clic: abre su página", "https://github.com/pichenettes/eurorack"},
	{"LICENCIA", "GPLv3", "Chancho 6 · código abierto (GPLv3) · clic: abre su página", "https://github.com/ernestomalaca/LittleGPTracker"},
} ;

// --- guardar (o mandar a la consola): el nombre y la carpeta, como en la
// consola. Empieza en la carpeta del sonido; "+ carpeta nueva" la crea ahí
class Dialogo : public juce::Component {
public:
	std::function<void(juce::String carpeta, juce::String nombre, int etiqueta)> hecho ;
	std::function<bool(juce::String carpeta, juce::String nombre)> existe ;     // (ya hay uno así: avisa)
	std::function<juce::String(juce::String carpeta, juce::String nombre)> libre ;   // "X" -> "X 2"
	juce::Colour fondo, tinta ;

	Dialogo(const juce::String &titulo, const juce::String &nombre, const std::vector<std::string> &carpetas, const juce::String &actual, int etiqueta)
		: titulo_(titulo), tag_(juce::jlimit(0, 7, etiqueta)) {
		for (auto &c : carpetas) carpetas_.add(juce::String::fromUTF8(c.c_str())) ;
		sel_ = juce::jmax(0, carpetas_.indexOf(actual)) ;
		if (carpetas_.indexOf(actual) < 0) sel_ = juce::jmax(0, carpetas_.indexOf("Mis sonidos")) ;
		for (auto *e : {&nombre_, &nueva_}) {
			addChildComponent(*e) ;
			e->onReturnKey = [this] { if (!choca_) listo() ; } ;   // (reemplazar: solo con su botón)
			e->onEscapeKey = [this] { cerrar() ; } ;
			e->onTextChange = [this] { revisar() ; } ;
		}
		nombre_.setText(nombre, false) ;
		nombre_.setVisible(true) ;
		nueva_.setTextToShowWhenEmpty(juce::String::fromUTF8("nombre de la carpeta"), juce::Colours::grey) ;
	}

	void estilo(float u) {
		u_ = u ;
		juce::Colour pantalla = fondo.interpolatedWith(tinta, 0.09f) ;
		for (auto *e : {&nombre_, &nueva_}) {
			e->setFont(letraChancho(34 * u)) ;
			e->setColour(juce::TextEditor::backgroundColourId, fondo) ;
			e->setColour(juce::TextEditor::textColourId, tinta) ;
			e->setColour(juce::TextEditor::outlineColourId, fondo.interpolatedWith(tinta, 0.35f)) ;
			e->setColour(juce::TextEditor::focusedOutlineColourId, NARANJA) ;
			e->setColour(juce::TextEditor::highlightColourId, NARANJA.withAlpha(0.45f)) ;
			e->setColour(juce::CaretComponent::caretColourId, tinta) ;
			e->setIndents((int)(14 * u), (int)(8 * u)) ;
			e->applyFontToAllText(letraChancho(34 * u)) ;
			e->applyColourToAllText(tinta) ;
		}
		(void)pantalla ;
		resized() ;
	}

	void resized() override {
		float u = u_ ;
		caja_ = juce::Rectangle<float>(900 * u, (float)(Y0 + ex() + 64 * (carpetas_.size() + 1)) * u + 150 * u)
		            .withCentre({getWidth() / 2.0f, juce::jmin(getHeight() / 2.0f, getHeight() * 0.48f)}) ;
		caja_.setY(juce::jmax(10.0f, caja_.getY())) ;
		nombre_.setBounds(juce::Rectangle<float>(caja_.getX() + 34 * u, caja_.getY() + 70 * u, caja_.getWidth() - 68 * u, 62 * u).toNearestInt()) ;
		juce::Rectangle<float> nr = fila(carpetas_.size()) ;
		nueva_.setBounds(nr.reduced(4 * u, 4 * u).toNearestInt()) ;
	}

	void paint(juce::Graphics &g) override {
		float u = u_ ;
		g.fillAll(juce::Colours::black.withAlpha(0.55f)) ;
		juce::Colour pantalla = fondo.interpolatedWith(tinta, 0.09f), dim = fondo.interpolatedWith(tinta, 0.55f) ;
		g.setColour(pantalla) ;
		g.fillRoundedRectangle(caja_, 10 * u) ;
		g.setColour(tinta) ;
		g.drawRoundedRectangle(caja_, 10 * u, 3 * u) ;
		g.setFont(letraChancho(24 * u)) ;
		g.setColour(dim) ;
		g.drawText(titulo_, juce::Rectangle<float>(caja_.getX() + 34 * u, caja_.getY() + 24 * u, 800 * u, 36 * u), juce::Justification::centredLeft) ;
		g.drawText(juce::String::fromUTF8("ETIQUETA"), juce::Rectangle<float>(caja_.getX() + 34 * u, caja_.getY() + (148 + ex()) * u, 800 * u, 36 * u), juce::Justification::centredLeft) ;
		g.drawText(juce::String::fromUTF8("EN LA CARPETA"), juce::Rectangle<float>(caja_.getX() + 34 * u, caja_.getY() + (Y0 + ex() - 42) * u, 800 * u, 36 * u), juce::Justification::centredLeft) ;
		// ya existe uno con ese nombre ahí: el aviso naranja
		if (choca_) {
			juce::Rectangle<float> av(caja_.getX() + 34 * u, caja_.getY() + 144 * u, caja_.getWidth() - 68 * u, 84 * u) ;
			g.setColour(NARANJA.withAlpha(0.16f)) ;
			g.fillRoundedRectangle(av, 8 * u) ;
			g.setColour(NARANJA) ;
			g.drawRoundedRectangle(av, 8 * u, 2 * u) ;
			g.setColour(tinta) ;
			g.setFont(letraChancho(26 * u)) ;
			juce::String nn = nombre_.getText().trim(), cc = carpetaElegida() ;
			g.drawText(juce::String::fromUTF8("ya existe «") + nn + juce::String::fromUTF8("» en ") + cc,
			           av.withTrimmedLeft(18 * u).withTrimmedRight(18 * u).withHeight(42 * u).translated(0, 3 * u), juce::Justification::centredLeft, true) ;
			g.setColour(fondo.interpolatedWith(tinta, 0.7f)) ;
			g.drawText(juce::String::fromUTF8("si guardas, lo reemplazas"),
			           av.withTrimmedLeft(18 * u).withTrimmedTop(40 * u).withHeight(38 * u), juce::Justification::centredLeft) ;
		}
		// las etiquetas: dos renglones de 4
		g.setFont(letraChancho(28 * u)) ;
		for (int i = 0; i < 8; i++) {
			juce::Rectangle<float> r = chip(i) ;
			bool on = i == tag_ ;
			g.setColour(on ? NARANJA : i == chipHover_ ? fondo.interpolatedWith(tinta, 0.18f) : fondo) ;
			g.fillRoundedRectangle(r, r.getHeight() / 2) ;
			g.setColour(on ? NARANJA : fondo.interpolatedWith(tinta, 0.35f)) ;
			g.drawRoundedRectangle(r, r.getHeight() / 2, 2 * u) ;
			g.setColour(on ? juce::Colour(0xff141414) : tinta) ;
			g.drawText(ChanchoSinte::NombreEtiqueta(i), r, juce::Justification::centred) ;
		}
		for (int i = 0; i <= carpetas_.size(); i++) {
			juce::Rectangle<float> r = fila(i) ;
			bool nueva = i == carpetas_.size() ;
			if (nueva && nueva_.isVisible()) {
				if (sel_ == i) { g.setColour(NARANJA) ; g.drawRoundedRectangle(r, 8 * u, 2 * u) ; }
				continue ;
			}
			if (i == sel_) { g.setColour(tinta) ; g.fillRoundedRectangle(r, 8 * u) ; }
			else if (i == hover_) { g.setColour(fondo.interpolatedWith(tinta, 0.18f)) ; g.fillRoundedRectangle(r, 8 * u) ; }
			g.setColour(nueva ? NARANJA : i == sel_ ? fondo : tinta) ;
			g.drawText(nueva ? juce::String::fromUTF8("+ carpeta nueva") : carpetas_[i], r.withTrimmedLeft(18 * u), juce::Justification::centredLeft) ;
		}
		// los botones
		boton(g, cancelar(), juce::String::fromUTF8("cancelar"), false) ;
		if (choca_) {
			boton(g, otro(), juce::String::fromUTF8("otro nombre"), false) ;
			juce::Rectangle<float> r = guardar() ;   // (en rojo: guardar encima es a propósito)
			g.setColour(juce::Colour(0xffd23c3c)) ;
			g.fillRoundedRectangle(r, 8 * u) ;
			g.setColour(juce::Colours::white) ;
			g.setFont(letraChancho(28 * u)) ;
			g.drawText(juce::String::fromUTF8("reemplazar"), r, juce::Justification::centred) ;
		} else boton(g, guardar(), juce::String::fromUTF8("guardar"), true) ;
	}

	void mouseMove(const juce::MouseEvent &e) override {
		int h = filaBajo(e.position), c = chipBajo(e.position) ;
		if (h != hover_ || c != chipHover_) { hover_ = h ; chipHover_ = c ; repaint() ; }
	}
	void mouseDown(const juce::MouseEvent &e) override {
		if (!caja_.contains(e.position)) { cerrar() ; return ; }
		if (cancelar().contains(e.position)) { cerrar() ; return ; }
		if (guardar().contains(e.position)) { listo() ; return ; }
		if (choca_ && otro().contains(e.position)) {   // el siguiente libre: "X 2"
			if (libre) nombre_.setText(libre(carpetaElegida(), nombre_.getText().trim()), true) ;
			nombre_.grabKeyboardFocus() ;
			nombre_.moveCaretToEnd() ;
			return ;
		}
		int c = chipBajo(e.position) ;
		if (c >= 0) { tag_ = c ; repaint() ; return ; }
		int i = filaBajo(e.position) ;
		if (i < 0) return ;
		sel_ = i ;
		if (i == carpetas_.size()) { nueva_.setVisible(true) ; nueva_.grabKeyboardFocus() ; }
		revisar() ;
		repaint() ;
	}

	void abrir() { revisar() ; nombre_.grabKeyboardFocus() ; nombre_.selectAll() ; }

private:
	juce::String titulo_ ;
	juce::StringArray carpetas_ ;
	int tag_ = 7, chipHover_ = -1 ;
	static constexpr float Y0 = 360 ;   // (donde empiezan las carpetas: arriba van el nombre y las etiquetas)
	int sel_ = 0, hover_ = -1 ;
	float u_ = 0.5f ;
	juce::Rectangle<float> caja_ ;
	juce::TextEditor nombre_, nueva_ ;
	bool choca_ = false ;
	float ex() const { return choca_ ? 96.0f : 0.0f ; }   // (lo que baja todo con el aviso)
	juce::String carpetaElegida() const { return sel_ < carpetas_.size() ? carpetas_[sel_] : nueva_.getText().trim().removeCharacters("/\\:") ; }
	void revisar() {
		juce::String n = nombre_.getText().trim().removeCharacters("/\\:"), c = carpetaElegida() ;
		bool ch = existe && n.isNotEmpty() && c.isNotEmpty() && existe(c, n) ;
		if (ch != choca_) { choca_ = ch ; resized() ; }
		repaint() ;
	}

	juce::Rectangle<float> fila(int i) const {
		return {caja_.getX() + 30 * u_, caja_.getY() + (Y0 + ex() + 64.0f * i) * u_, caja_.getWidth() - 60 * u_, 56 * u_} ;
	}
	juce::Rectangle<float> chip(int i) const {
		float w = (caja_.getWidth() - 68 * u_ - 3 * 12 * u_) / 4 ;
		return {caja_.getX() + 34 * u_ + (i % 4) * (w + 12 * u_), caja_.getY() + (190 + ex() + (i / 4) * 60.0f) * u_, w, 50 * u_} ;
	}
	int chipBajo(juce::Point<float> p) const {
		for (int i = 0; i < 8; i++) if (chip(i).contains(p)) return i ;
		return -1 ;
	}
	int filaBajo(juce::Point<float> p) const {
		for (int i = 0; i <= carpetas_.size(); i++) if (fila(i).contains(p)) return i ;
		return -1 ;
	}
	juce::Rectangle<float> guardar() const { float w = choca_ ? 250.0f : 196.0f ; return {caja_.getRight() - (34 + w) * u_, caja_.getBottom() - 90 * u_, w * u_, 60 * u_} ; }
	juce::Rectangle<float> otro() const { return {guardar().getX() - 276 * u_, caja_.getBottom() - 90 * u_, 260 * u_, 60 * u_} ; }
	juce::Rectangle<float> cancelar() const { float x = (choca_ ? otro() : guardar()).getX() ; return {x - 226 * u_, caja_.getBottom() - 90 * u_, 210 * u_, 60 * u_} ; }
	void boton(juce::Graphics &g, juce::Rectangle<float> r, const juce::String &t, bool fuerte) {
		g.setColour(fuerte ? NARANJA : fondo) ;
		g.fillRoundedRectangle(r, 8 * u_) ;
		g.setColour(fuerte ? NARANJA : fondo.interpolatedWith(tinta, 0.35f)) ;
		g.drawRoundedRectangle(r, 8 * u_, 2 * u_) ;
		g.setColour(fuerte ? juce::Colour(0xff141414) : tinta) ;
		g.setFont(letraChancho(28 * u_)) ;
		g.drawText(t, r, juce::Justification::centred) ;
	}
	void listo() {
		juce::String n = nombre_.getText().trim().removeCharacters("/\\:") ;
		juce::String c = sel_ < carpetas_.size() ? carpetas_[sel_] : nueva_.getText().trim().removeCharacters("/\\:") ;
		if (n.isEmpty()) { nombre_.grabKeyboardFocus() ; return ; }
		if (c.isEmpty() || c == "DX") { nueva_.setVisible(true) ; nueva_.grabKeyboardFocus() ; return ; }
		auto h = hecho ;
		int tg = tag_ ;
		cerrar() ;
		if (h) h(c, n, tg) ;
	}
	void cerrar() {
		juce::Component::SafePointer<Dialogo> self(this) ;
		juce::MessageManager::callAsync([self] { if (self) delete self.getComponent() ; }) ;
		setVisible(false) ;
	}
} ;

// --- borrar: siempre pregunta antes (no se puede deshacer)
class Pregunta : public juce::Component {
public:
	std::function<void()> si ;
	juce::Colour fondo, tinta ;
	Pregunta(const juce::String &titulo, const juce::String &que, const juce::String &detalle, const juce::String &boton)
		: titulo_(titulo), que_(que), detalle_(detalle), boton_(boton) { setWantsKeyboardFocus(true) ; }
	void estilo(float u) { u_ = u ; repaint() ; }
	void paint(juce::Graphics &g) override {
		float u = u_ ;
		g.fillAll(juce::Colours::black.withAlpha(0.55f)) ;
		caja_ = juce::Rectangle<float>(760 * u, 300 * u).withCentre({getWidth() / 2.0f, getHeight() * 0.45f}) ;
		g.setColour(fondo.interpolatedWith(tinta, 0.09f)) ;
		g.fillRoundedRectangle(caja_, 10 * u) ;
		g.setColour(tinta) ;
		g.drawRoundedRectangle(caja_, 10 * u, 3 * u) ;
		juce::Colour dim = fondo.interpolatedWith(tinta, 0.55f) ;
		g.setColour(dim) ;
		g.setFont(letraChancho(24 * u)) ;
		g.drawText(titulo_, juce::Rectangle<float>(caja_.getX() + 34 * u, caja_.getY() + 24 * u, 700 * u, 36 * u), juce::Justification::centredLeft) ;
		g.setColour(tinta) ;
		g.setFont(letraChancho(38 * u)) ;
		g.drawFittedText(que_, juce::Rectangle<float>(caja_.getX() + 34 * u, caja_.getY() + 66 * u, 690 * u, 50 * u).toNearestInt(), juce::Justification::centredLeft, 1, 0.7f) ;
		g.setColour(dim) ;
		g.setFont(letraChancho(24 * u)) ;
		g.drawText(detalle_, juce::Rectangle<float>(caja_.getX() + 34 * u, caja_.getY() + 122 * u, 690 * u, 34 * u), juce::Justification::centredLeft) ;
		boton(g, no(), juce::String::fromUTF8("cancelar"), false) ;
		boton(g, aceptar(), boton_, true) ;
	}
	void mouseDown(const juce::MouseEvent &e) override {
		if (aceptar().contains(e.position)) { auto f = si ; cerrar() ; if (f) f() ; return ; }
		cerrar() ;   // (cancelar, o fuera de la caja)
	}
	bool keyPressed(const juce::KeyPress &k) override {
		if (k.getKeyCode() == juce::KeyPress::escapeKey) { cerrar() ; return true ; }
		return true ;
	}
private:
	juce::String titulo_, que_, detalle_, boton_ ;
	float u_ = 0.5f ;
	juce::Rectangle<float> caja_ ;
	juce::Rectangle<float> aceptar() const { return {caja_.getRight() - 230 * u_, caja_.getBottom() - 90 * u_, 196 * u_, 60 * u_} ; }
	juce::Rectangle<float> no() const { return {caja_.getRight() - 456 * u_, caja_.getBottom() - 90 * u_, 210 * u_, 60 * u_} ; }
	void boton(juce::Graphics &g, juce::Rectangle<float> r, const juce::String &t, bool fuerte) {
		juce::Colour rojo(0xffd23c3c) ;
		g.setColour(fuerte ? rojo : fondo) ;
		g.fillRoundedRectangle(r, 8 * u_) ;
		g.setColour(fuerte ? rojo : fondo.interpolatedWith(tinta, 0.35f)) ;
		g.drawRoundedRectangle(r, 8 * u_, 2 * u_) ;
		g.setColour(fuerte ? juce::Colours::white : tinta) ;
		g.setFont(letraChancho(28 * u_)) ;
		g.drawText(t, r, juce::Justification::centred) ;
	}
	void cerrar() {
		juce::Component::SafePointer<Pregunta> self(this) ;
		juce::MessageManager::callAsync([self] { if (self) delete self.getComponent() ; }) ;
		setVisible(false) ;
	}
} ;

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
		frases_ = leerFrases() ;
		otraFrase() ;
		probar(true) ;   // calladito: si la consola contesta, el punto se pone verde
	}
	~Ventana() override {
		if (gesto_) proc_.Cerrar() ;
		if (teclas_) proc_.Cerrar() ;
		if (padArr_ >= 0 && !proc_.PadFijo(padArr_)) { proc_.Empujar(padArr_ * 2, 0) ; proc_.Empujar(padArr_ * 2 + 1, 0) ; }
		if (dialogo_) delete dialogo_.getComponent() ;
	}

	void resized() override {
		acomodar() ;
		if (dialogo_) { dialogo_->setBounds(getLocalBounds()) ; dialogo_->estilo(escala()) ; }
	}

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
		if (!celdaInfo_.isEmpty()) pintarInfo(g, celdaInfo_) ;
		pintarBarra(g, u) ;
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
		if (k.getModifiers().isCommandDown() && (c == 'Z' || c == 'z' || c == 'Y' || c == 'y')) {   // ⌘Z, ⇧⌘Z (⌘Y)
			deshacer(shift || c == 'Y' || c == 'y') ;
			return true ;
		}
		if (c == juce::KeyPress::leftKey || c == juce::KeyPress::rightKey) {
			moverCursor(c == juce::KeyPress::rightKey ? 1 : -1) ;
			return true ;
		}
		if (c == juce::KeyPress::upKey || c == juce::KeyPress::downKey) {
			const ChanchoWorld::Box *b = caja(curK_, curId_) ;
			if (!b) { moverCursor(0) ; b = caja(curK_, curId_) ; }
			if (!b) return true ;
			bool up = c == juce::KeyPress::upKey ;
			abrirTeclas() ;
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
		int pad = -1, nodo = -1, barra = -1 ;
		bool filt = false ;
		if (enCelda(raton_, k, l) && !esMod(k)) {
			const auto &pads = vista_.pads[(size_t)k] ;
			for (int i = 0; i < (int)pads.size(); i++)
				if (zonaPad(pads[(size_t)i]).contains(l)) {
					pad = i ; padK_ = k ;
					barra = barraBajo(pads[(size_t)i], l) ;
				}
			nodo = nodoBajo(k, l) ;
			if (nodo >= 0) nodoK_ = k ;
			int pf, pp ;
			if (palBajo(k, l, pf, pp)) { if (palK_ != k || palFila_ != pf || palParte_ != pp) { palK_ = k ; palFila_ = pf ; palParte_ = pp ; repaint() ; } }
			else if (palK_ >= 0) { palK_ = -1 ; palFila_ = -1 ; palParte_ = -1 ; repaint() ; }
			if (filtroBajo(k, l)) { filt = true ; filtK_ = k ; }
		}
		if (pad != padHover_ || nodo != nodoHover_ || barra != barraHover_ || filt != filtHover_) {
			padHover_ = pad ; nodoHover_ = nodo ; barraHover_ = barra ; filtHover_ = filt ; repaint() ;
		}
		juce::String h = botonBajo(raton_) ;
		if (h != botonHover_) {
			botonHover_ = h ;
			pista_ = {} ;
			if (h.startsWith("o")) pista_ = juce::String::fromUTF8(ORIGENES[h.substring(1).getIntValue() & 3].quien) + juce::String::fromUTF8(" ↗") ;
			repaint() ;
		}
		setMouseCursor(cursorPara(raton_)) ;
	}
	void mouseExit(const juce::MouseEvent &) override {
		if (arr_ == A_NADA) { padHover_ = -1 ; nodoHover_ = -1 ; barraHover_ = -1 ; filtHover_ = false ; botonHover_ = {} ; pista_ = {} ; palK_ = palFila_ = palParte_ = -1 ; repaint() ; }
	}

	void mouseDown(const juce::MouseEvent &e) override {
		grabKeyboardFocus() ;
		raton_ = e.getPosition() ;
		inicio_ = raton_ ;
		acum_ = 0 ;
		arr_ = A_NADA ;
		// la barra de arriba y la caja de abajo a la derecha
		juce::String b = botonBajo(raton_) ;
		if (b == "ant") { proc_.PasoPreset(-1) ; repaint() ; return ; }
		if (b == "sig") { proc_.PasoPreset(1) ; repaint() ; return ; }
		if (b == "nombre" || b == "carpeta") { menuPresets() ; return ; }
		if (b == "tema") { menuTemas() ; return ; }
		if (b == "guardar") { abrirDialogo(false) ; return ; }
		if (b == "borrar") { preguntarBorrar() ; return ; }
		if (b == "enviar") { abrirDialogo(true) ; return ; }
		if (b == "traer") { traer() ; return ; }
		if (b == "consola") { buscarConsola() ; return ; }
		if (b == "frase") { otraFrase() ; repaint() ; return ; }
		if (b == "deshacer" || b == "rehacer") { deshacer(b == "rehacer") ; return ; }
		if (b.startsWith("o")) { juce::URL(ORIGENES[b.substring(1).getIntValue() & 3].url).launchInDefaultBrowser() ; return ; }
		int k ; juce::Point<float> l ;
		if (!enCelda(raton_, k, l)) return ;
		abrirGesto() ;   // (lo que cambie hasta soltar: un paso de deshacer)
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
		// el punto del filtro: ← → FREQ, ↑ ↓ RESO
		if (filtroBajo(k, l)) {
			const auto &f = vista_.filts[(size_t)k][0] ;
			arr_ = A_FILTRO ; filtK_ = k ; filtHover_ = true ;
			posFiltro_ = (float)(f.cx - f.X) / (float)juce::jmax(1, f.W - 1) ;
			resoFiltro_ = (float)valor(k, f.q) ;
			startTimerHz(30) ;
			repaint() ;
			return ;
		}
		// los pads XY: las barras de sus ejes se arrastran a un parámetro; el punto es la palanca
		if (padHover_ >= 0 && padK_ == k) {
			const auto &p = vista_.pads[(size_t)k][(size_t)padHover_] ;
			int br = barraBajo(p, l) ;
			if (br >= 0) {
				arr_ = A_EJE ;
				eje_ = padHover_ * 2 + br ;   // 0 izq X, 1 izq Y, 2 der X, 3 der Y
				avisar(juce::String("palanca ") + EJES[eje_ & 3], juce::String::fromUTF8("suéltala en un parámetro que se prende")) ;
				startTimerHz(30) ;
				repaint() ;
				return ;
			}
			if (cuadroPad(p).contains(l)) {
				arr_ = A_PAD ;
				padArr_ = padHover_ ;
				padPos_ = {(l.x - (p.x + p.s / 2.0f)) / (p.s / 2.0f), -(l.y - (p.y + p.s / 2.0f)) / (p.s / 2.0f)} ;
				empujar() ;
				startTimerHz(30) ;
				return ;
			}
		}
		// PALANCAS: un renglón (elegirlo), su circulito (el eje), su desde / hasta
		// (arrastrarlos, como sus cajas) o su × (quitarlo; ↶ lo regresa)
		{
			int pf, pp ;
			if (palBajo(k, l, pf, pp)) {
				const auto &r = vista_.pal[(size_t)k][(size_t)pf] ;
				juce::String nm = juce::String::fromUTF8(r.name.c_str()) ;
				if (pp == P_QUITA) {
					if (juce::Time::getMillisecondCounter() - quitadoEn_ < 500) return ;   // (el segundo clic de un doble clic: no otro)
					quitadoEn_ = juce::Time::getMillisecondCounter() ;
					proc_.PalQuitar(k, r.i) ;
					avisar(nm, juce::String::fromUTF8("ya no lo mueve la palanca · ↶ lo regresa")) ;
					palK_ = palFila_ = palParte_ = -1 ;
					repaint() ;
					return ;
				}
				if (pp == P_EJE) { ejePal(k, r.i, nm) ; return ; }
				proc_.PalElegir(k, r.i) ;
				uint32_t id = pp == P_DESDE ? cajaPal(k, 1) : pp == P_HASTA ? cajaPal(k, 2) : 0 ;
				if (id) {
					curK_ = k ; curId_ = id ;
					arr_ = A_VALOR ;
					avisar(nm, pp == P_DESDE ? "desde" : "hasta") ;
					startTimerHz(30) ;
				} else avisar(nm, "sus cajas abajo") ;
				repaint() ;
				return ;
			}
		}
		// una caja: el cursor ahí, y arrastrar cambia su valor
		for (auto &bx : vista_.boxes[(size_t)k])
			if (bx.id && usable(k) && juce::Rectangle<float>((float)bx.x, (float)bx.y, (float)bx.w, (float)bx.h).contains(l)) {
				int pb = ChanchoWorld::PalBox(bx.id) ;   // (PALANCAS: EJE e INVIERTE, con un clic)
				if (pb == 0) { curK_ = k ; curId_ = bx.id ; ejePal(k, -1, "") ; repaint() ; return ; }
				if (pb == 3) { curK_ = k ; curId_ = bx.id ; proc_.PalInvertir(k) ; avisar("INVIERTE", "") ; repaint() ; return ; }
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
		} else if (arr_ == A_FILTRO) {
			// de lado: la frecuencia (por octavas, como la dibuja Chancho); arriba / abajo: la resonancia
			float f = fino ? 0.2f : 1.0f ;
			float pf = puntosPorPixel(filtK_) ;
			const auto &fl = vista_.filts[(size_t)filtK_][0] ;
			posFiltro_ = juce::jlimit(0.0f, 1.0f, posFiltro_ + (raton_.x - antes.x) * pf * f / (float)juce::jmax(1, fl.W - 1)) ;
			resoFiltro_ = juce::jlimit(0.0f, 100.0f, resoFiltro_ - (raton_.y - antes.y) * pf * f * 100.0f / (fl.H * 0.6f)) ;
			int hz = (int)std::lround(30.0f * std::pow(22000.0f / 30.0f, posFiltro_)) ;
			proc_.Fijar(fl.hz, hz) ;
			proc_.Fijar(fl.q, (int)std::lround(resoFiltro_)) ;
			juce::String fq = hz >= 10000 ? juce::String((int)std::lround(hz / 1000.0)) + " kHz" : hz >= 1000 ? juce::String(hz / 1000.0, 1) + " kHz" : juce::String(hz) + " Hz" ;
			avisar("FREQ", fq + juce::String::fromUTF8(" · RESO ") + juce::String((int)std::lround(resoFiltro_)) + " %" + (fino ? " (fino)" : "")) ;
		} else if (arr_ == A_PAD) {
			int k = padK_ ;
			if (k >= 0 && k < (int)vista_.pads.size() && padArr_ < (int)vista_.pads[(size_t)k].size()) {
				const auto &p = vista_.pads[(size_t)k][(size_t)padArr_] ;
				float s = puntosPorPixel(k) / (p.s / 2.0f) ;
				if (fino) padPos_ += juce::Point<float>((raton_.x - antes.x) * s * 0.2f, -(raton_.y - antes.y) * s * 0.2f) ;
				else {   // (el punto va donde está el mouse, aunque salga del pad: se queda en la orilla)
					juce::Rectangle<float> c = celdas_[(size_t)k] ;
					float pk = puntosPorPixel(k) ;
					juce::Point<float> l((raton_.x - c.getX()) * pk, (raton_.y - c.getY()) * pk) ;
					padPos_ = {(l.x - (p.x + p.s / 2.0f)) / (p.s / 2.0f), -(l.y - (p.y + p.s / 2.0f)) / (p.s / 2.0f)} ;
				}
				empujar() ;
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
		} else if (arr_ == A_PAD) {
			// se suelta: como la palanca de la consola (regresa sola); un pad
			// fijo (doble clic) se queda donde se suelta
			if (padArr_ >= 0 && !proc_.PadFijo(padArr_)) { proc_.Empujar(padArr_ * 2, 0) ; proc_.Empujar(padArr_ * 2 + 1, 0) ; }
			padArr_ = -1 ;
		}
		arr_ = A_NADA ;
		destino_ = {-1, 0} ;
		if (gesto_) { gesto_ = false ; proc_.Cerrar() ; }
		startTimerHz(15) ;
		repaint() ;
	}

	void mouseDoubleClick(const juce::MouseEvent &e) override {
		int k ; juce::Point<float> l ;
		if (!enCelda(e.getPosition(), k, l)) return ;
		cerrarTeclas() ;
		proc_.Abrir() ;
		dobleClic(k, l, e) ;
		proc_.Cerrar() ;
		repaint() ;
	}
	void dobleClic(int k, juce::Point<float> l, const juce::MouseEvent &e) {
		// un pad XY: se queda donde lo sueltas / regresa al centro (otro doble clic)
		if (!esMod(k) && k < (int)vista_.pads.size())
			for (int i = 0; i < (int)vista_.pads[(size_t)k].size() && i < 2; i++) {
				const auto &p = vista_.pads[(size_t)k][(size_t)i] ;
				if (!cuadroPad(p).contains(l)) continue ;
				bool on = !proc_.PadFijo(i) ;
				proc_.FijarPad(i, on) ;
				if (on) {   // (ahí donde se hizo el doble clic)
					padArr_ = i ;
					padPos_ = {(l.x - (p.x + p.s / 2.0f)) / (p.s / 2.0f), -(l.y - (p.y + p.s / 2.0f)) / (p.s / 2.0f)} ;
					empujado_[i * 2] = empujado_[i * 2 + 1] = 9 ;   // (que se mande aunque no se movió)
					empujar() ;
					padArr_ = -1 ;
				} else {
					proc_.Empujar(i * 2, 0) ;
					proc_.Empujar(i * 2 + 1, 0) ;
					empujado_[i * 2] = empujado_[i * 2 + 1] = 0 ;
				}
				avisar(juce::String("palanca ") + (i ? "der" : "izq"),
				       on ? juce::String::fromUTF8("se queda donde la sueltas (doble clic: regresa)") : juce::String::fromUTF8("regresa al centro al soltarla")) ;
				repaint() ;
				return ;
			}
		if (esMod(k)) {
			int q, d ;
			if (celdaMod(k, l, q, d)) { fijarMonto(q, d, 0, false) ; return ; }
		}
		for (auto &h : puntas_)
			if (h.k == k && h.r.expanded(4).contains(e.getPosition().toFloat())) { fijarMonto(h.q, h.d, 0, false) ; return ; }
		// PALANCAS: el desde / hasta (en el renglón o en su caja) al extremo
		{
			int pf, pp ;
			if (palBajo(k, l, pf, pp) && (pp == P_DESDE || pp == P_HASTA)) {
				const auto &r = vista_.pal[(size_t)k][(size_t)pf] ;
				proc_.PalElegir(k, r.i) ;
				proc_.PalExtremo(k, pp == P_HASTA) ;
				avisar(juce::String::fromUTF8(r.name.c_str()), pp == P_HASTA ? "hasta: el máximo" : juce::String::fromUTF8("desde: el mínimo")) ;
				return ;
			}
			for (auto &bx : vista_.boxes[(size_t)k]) {
				int pb = bx.id ? ChanchoWorld::PalBox(bx.id) : -1 ;
				if ((pb == 1 || pb == 2) && juce::Rectangle<float>((float)bx.x, (float)bx.y, (float)bx.w, (float)bx.h).contains(l)) {
					proc_.PalExtremo(k, pb == 2) ;
					avisar(pb == 2 ? "HASTA" : "DESDE", pb == 2 ? juce::String::fromUTF8("el máximo") : juce::String::fromUTF8("el mínimo")) ;
					return ;
				}
				if (pb == 0 || pb == 3) {
					if (juce::Rectangle<float>((float)bx.x, (float)bx.y, (float)bx.w, (float)bx.h).contains(l)) return ;   // (ya cambió con el clic)
				}
			}
			if (palBajo(k, l, pf, pp)) return ;   // (el circulito, la ×: ya lo hizo el clic)
		}
		// una caja: a su valor por defecto
		if (usable(k))
			for (auto &bx : vista_.boxes[(size_t)k])
				if (bx.id && juce::Rectangle<float>((float)bx.x, (float)bx.y, (float)bx.w, (float)bx.h).contains(l)) {
					proc_.PorDefecto(bx.id) ;
					avisar(juce::String::fromUTF8(bx.name.c_str()), juce::String::fromUTF8("a su valor por defecto")) ;
					return ;
				}
	}

	void mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &w) override {
		juce::String b = botonBajo(e.getPosition()) ;
		if (b == "nombre" || b == "carpeta" || b == "ant" || b == "sig") {   // en el nombre: la rueda pasa de sonido
			rueda_ += w.deltaY * 6.0f ;
			int n = (int)rueda_ ;
			if (n) { rueda_ -= n ; proc_.PasoPreset(n > 0 ? -1 : 1) ; repaint() ; }
			return ;
		}
		int k ; juce::Point<float> l ;
		if (!enCelda(e.getPosition(), k, l) || esMod(k) || !usable(k)) return ;
		{   // PALANCAS: la rueda en el desde / hasta de un renglón
			int pf, pp ;
			if (palBajo(k, l, pf, pp) && (pp == P_DESDE || pp == P_HASTA)) {
				uint32_t id = cajaPal(k, pp == P_DESDE ? 1 : 2) ;
				rueda_ += w.deltaY * (e.mods.isShiftDown() ? 8.0f : 30.0f) ;
				int n = (int)rueda_ ;
				if (id && n) {
					rueda_ -= n ;
					abrirTeclas() ;
					proc_.PalElegir(k, vista_.pal[(size_t)k][(size_t)pf].i) ;
					proc_.Mover(k, id, n > 0 ? M_RIGHT : M_LEFT, std::abs(n)) ;
				}
				return ;
			}
		}
		for (auto &bx : vista_.boxes[(size_t)k])
			if (bx.id && juce::Rectangle<float>((float)bx.x, (float)bx.y, (float)bx.w, (float)bx.h).contains(l)) {
				rueda_ += w.deltaY * (e.mods.isShiftDown() ? 8.0f : 30.0f) ;
				int n = (int)rueda_ ;
				if (n) { rueda_ -= n ; abrirTeclas() ; proc_.Mover(k, bx.id, n > 0 ? M_RIGHT : M_LEFT, std::abs(n)) ; }
				curK_ = k ; curId_ = bx.id ;
				return ;
			}
	}

private:
	ChanchoSinte &proc_ ;
	juce::Image img_[8] ;
	int count_ = 0 ;
	ChanchoWorld::Panels vista_ ;   // (sin los pixeles: esos van a img_)
	std::vector<juce::Rectangle<float>> celdas_ ;
	std::vector<int> anchoCelda_ ;   // 640
	juce::Rectangle<float> celdaInfo_ ;
	juce::String temaActual_ ;
	float altoPuntos_ = 0 ;
	unsigned serial_ = 0 ;
	juce::Colour fondo_ {0xfff4f3ef}, tinta_ {0xff141414} ;
	// el cursor: la caja (dibujo, variable)
	int curK_ = -1 ;
	uint32_t curId_ = 0 ;
	// arrastrar
	enum { A_NADA, A_VALOR, A_MONTO, A_CELDA, A_FUENTE, A_EJE, A_FORMA, A_RITMO, A_NODO, A_FILTRO, A_PAD } ;
	int arr_ = A_NADA ;
	juce::Point<int> raton_, inicio_ ;
	float acum_ = 0, anchoRaya_ = 1, rueda_ = 0 ;
	int fuente_ = 0, dest_ = 0, monto0_ = 0, eje_ = 0 ;
	std::pair<int, uint32_t> destino_ {-1, 0} ;
	int padHover_ = -1, padK_ = -1, barraHover_ = -1, nodoHover_ = -1, nodoK_ = -1, filtK_ = -1, padArr_ = -1 ;
	bool filtHover_ = false ;
	juce::Point<float> padPos_ ;
	float empujado_[4] = {} ;
	float posFiltro_ = 0, resoFiltro_ = 0 ;
	uint32_t idNodo_ = 0 ;
	float valNodo_ = 0, susNodo_ = 0, altoNodo_ = 1 ;
	struct Punta { int k, q, d ; juce::Rectangle<float> r ; float ancho ; } ;
	std::vector<Punta> puntas_ ;
	// la barra de arriba (y la caja de abajo a la derecha): dónde quedó cada cosa
	std::map<juce::String, juce::Rectangle<float>> botones_ ;
	juce::String botonHover_, pista_ ;
	// la frase de la caja de abajo a la derecha
	std::vector<Frase> frases_ ;
	int frase_ = -1 ;
	juce::Component::SafePointer<Dialogo> dialogo_ ;
	// la consola
	juce::String consola_ ;
	int estado_ = 0 ;   // la consola: 0 no se sabe, 1 contesta, -1 no contesta
	juce::String aviso_, avisoTxt_ ;
	static constexpr const char *EJES[4] = {"izq X", "izq Y", "der X", "der Y"} ;

	float escala() const { return getWidth() / ANCHO ; }
	bool claro() const { return fondo_.getPerceivedBrightness() > 0.5f ; }
	bool esMod(int k) const { return vista_.synth && k >= 0 && k < (int)vista_.kind.size() && vista_.kind[(size_t)k] == 5 ; }
	// las cajas que se mueven con el mouse (PALANCAS todavía no: su renglón)
	bool usable(int k) const { return k >= 0 && k < (int)vista_.kind.size() ; }
	// --- PALANCAS: qué parte de un renglón está bajo el mouse (fila: en vista_.pal[k];
	// parte: 0 el renglón, 1 el circulito del eje, 2 el desde, 3 el hasta, 4 la ×)
	enum { P_FILA, P_EJE, P_DESDE, P_HASTA, P_QUITA } ;
	bool palBajo(int k, juce::Point<float> l, int &fila, int &parte) const {
		if (k < 0 || k >= (int)vista_.pal.size()) return false ;
		const auto &rs = vista_.pal[(size_t)k] ;
		for (int i = 0; i < (int)rs.size(); i++) {
			const auto &r = rs[(size_t)i] ;
			if (!juce::Rectangle<float>((float)r.x, (float)r.y, (float)r.w, (float)r.h).contains(l)) continue ;
			fila = i ;
			float cy = r.y + r.h / 2.0f ;
			if (quitaPal(r).contains(l)) parte = P_QUITA ;
			else if (std::abs(l.x - r.ax) <= 16 && std::abs(l.y - cy) <= 16) parte = P_EJE ;
			else if (l.x >= r.lo - 6 && l.x <= r.lo + r.lw + 4) parte = P_DESDE ;
			else if (l.x >= r.hi - 4 && l.x <= r.hi + r.hw + 6) parte = P_HASTA ;
			else parte = P_FILA ;
			return true ;
		}
		return false ;
	}
	static juce::Rectangle<float> quitaPal(const ChanchoWorld::PalRow &r) { return {(float)(r.x + r.w - 44), (float)r.y + 2, 38.0f, (float)r.h - 4} ; }
	uint32_t cajaPal(int k, int cual) const {   // (1 DESDE, 2 HASTA: el id de su caja abajo)
		if (k < 0 || k >= (int)vista_.boxes.size()) return 0 ;
		for (auto &b : vista_.boxes[(size_t)k]) if (b.id && ChanchoWorld::PalBox(b.id) == cual) return b.id ;
		return 0 ;
	}
	int palK_ = -1, palFila_ = -1, palParte_ = -1 ;
	juce::uint32 quitadoEn_ = 0 ;
	void ejePal(int k, int i, const juce::String &nm) {
		int e = proc_.PalEje(k, i) ;
		if (e >= 0) avisar(juce::String("palanca ") + EJES[e & 3], nm) ;
		else avisar("esa palanca ya mueve 3", juce::String::fromUTF8("quita uno con la × o elige otro eje")) ;
	}
	void avisar(const juce::String &que, const juce::String &txt) { aviso_ = que ; avisoTxt_ = txt ; repaint() ; }
	// deshacer: un clic (hasta soltar) es un paso; las teclas y la rueda seguidas,
	// también (se cierra a los 0.7 s sin tocar nada)
	bool gesto_ = false, teclas_ = false ;
	juce::uint32 teclasHasta_ = 0 ;
	void abrirGesto() { cerrarTeclas() ; if (!gesto_) { gesto_ = true ; proc_.Abrir() ; } }
	void abrirTeclas() {
		if (!teclas_ && !gesto_) { teclas_ = true ; proc_.Abrir() ; }
		teclasHasta_ = juce::Time::getMillisecondCounter() + 700 ;
		startTimerHz(15) ;
	}
	void cerrarTeclas() { if (teclas_) { teclas_ = false ; proc_.Cerrar() ; repaint() ; } }
	void deshacer(bool re) {
		cerrarTeclas() ;
		if (gesto_) return ;   // (a medio arrastre, no)
		if (proc_.Deshacer(re)) avisar(re ? "rehecho" : "deshecho", re ? juce::String::fromUTF8("⌘Z deshace") : juce::String::fromUTF8("⇧⌘Z rehace")) ;
		else avisar(re ? "nada que rehacer" : "nada que deshacer", "") ;
		repaint() ;
	}
	void actualizarConsola() { repaint() ; }

	void otraFrase() {
		if (frases_.empty()) return ;
		static std::mt19937 rng((unsigned)juce::Time::currentTimeMillis()) ;
		int n = (int)frases_.size(), i = frase_ ;
		for (int t = 0; t < 8 && (i == frase_ || i < 0); t++) i = (int)(rng() % (unsigned)n) ;
		frase_ = i ;
	}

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
	bool filtroBajo(int k, juce::Point<float> l) const {
		if (k < 0 || k >= (int)vista_.filts.size() || vista_.filts[(size_t)k].empty() || !usable(k)) return false ;
		const auto &f = vista_.filts[(size_t)k][0] ;
		return l.getDistanceFrom({(float)f.cx, (float)f.cy}) < 26 ;
	}
	// un pad XY: el cuadro (el punto), sus dos barras (X abajo, Y a la izquierda) y todo junto
	static juce::Rectangle<float> cuadroPad(const ChanchoWorld::Pad &p) { return {(float)p.x, (float)p.y, (float)p.s, (float)p.s} ; }
	static juce::Rectangle<float> barraX(const ChanchoWorld::Pad &p) { return {(float)p.x - 4, (float)p.y + p.s + 4, (float)juce::jmax(p.s, p.xLen) + 34, 28} ; }
	static juce::Rectangle<float> barraY(const ChanchoWorld::Pad &p) { return {(float)p.x - 28, (float)p.yTop - 30, 24, (float)p.yLen + 34} ; }
	static juce::Rectangle<float> zonaPad(const ChanchoWorld::Pad &p) {
		return cuadroPad(p).getUnion(barraX(p)).getUnion(barraY(p)).expanded(6) ;
	}
	static int barraBajo(const ChanchoWorld::Pad &p, juce::Point<float> l) {
		if (barraX(p).expanded(2).contains(l)) return 0 ;
		if (barraY(p).expanded(2).contains(l)) return 1 ;
		return -1 ;
	}
	void empujar() {
		padPos_.x = juce::jlimit(-1.0f, 1.0f, padPos_.x) ;
		padPos_.y = juce::jlimit(-1.0f, 1.0f, padPos_.y) ;
		float v[2] = {padPos_.x, padPos_.y} ;
		for (int a = 0; a < 2; a++) {
			int ax = padArr_ * 2 + a ;
			if (ax < 0 || ax > 3 || std::abs(empujado_[ax] - v[a]) < 0.004f) continue ;
			empujado_[ax] = v[a] ;
			proc_.Empujar(ax, v[a]) ;
		}
		avisar(juce::String("palanca ") + (padArr_ ? "der" : "izq"),
		       "X " + juce::String((int)std::lround(padPos_.x * 100)) + juce::String::fromUTF8("  ·  Y ") + juce::String((int)std::lround(padPos_.y * 100))
		       + (proc_.PadFijo(padArr_) ? juce::String::fromUTF8("  (se queda)") : juce::String::fromUTF8("  (al soltar, regresa)"))) ;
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

	// las pantallas en pisos de 4, de orilla a orilla, debajo de la barra
	void acomodar() {
		celdas_.clear() ;
		anchoCelda_.clear() ;
		float u = escala() ;
		int col = 0, fila = 0 ;
		for (int i = 0; i < count_; i++) {
			if (col + 1 > 4) { col = 0 ; fila++ ; }
			celdas_.push_back({col * 640 * u, (BARRA + fila * 448) * u, 640 * u, 448 * u}) ;
			anchoCelda_.push_back(640) ;
			col++ ;
		}
		// el octavo lugar: qué es esto y de dónde viene
		celdaInfo_ = {} ;
		if (count_ > 0) {
			if (col + 1 > 4) { col = 0 ; fila++ ; }
			celdaInfo_ = {col * 640 * u, (BARRA + fila * 448) * u, 640 * u, 448 * u} ;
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

	// de la pantalla a un dibujo (y sus coordenadas de 640 x 448)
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
		if (nodoBajo(k, l) >= 0 || filtroBajo(k, l)) return juce::MouseCursor::DraggingHandCursor ;
		{
			int pf, pp ;
			if (palBajo(k, l, pf, pp)) return pp == P_DESDE || pp == P_HASTA ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::PointingHandCursor ;
		}
		if (k == padK_ && padHover_ >= 0 && padHover_ < (int)vista_.pads[(size_t)k].size()) {
			const auto &pd = vista_.pads[(size_t)k][(size_t)padHover_] ;
			if (barraBajo(pd, l) >= 0) return juce::MouseCursor::DraggingHandCursor ;
			if (cuadroPad(pd).contains(l)) return juce::MouseCursor::CrosshairCursor ;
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
		if (teclas_ && juce::Time::getMillisecondCounter() > teclasHasta_) cerrarTeclas() ;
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
			juce::Colour f = juce::Colour(0xFF000000u | v->p.bg), t = juce::Colour(0xFF000000u | v->p.fg) ;
			if (f != fondo_ || t != tinta_) {
				fondo_ = f ;   // (los colores del tema de Chancho)
				tinta_ = t ;
				if (dialogo_) { dialogo_->fondo = f ; dialogo_->tinta = t ; dialogo_->estilo(escala()) ; dialogo_->repaint() ; }
			}
			// lo demás (cajas, pads, MOD), sin los pixeles; el monto que se está arrastrando no se pisa
			int guardado = (arr_ == A_MONTO || arr_ == A_CELDA) ? vista_.mod.amt[fuente_][dest_] : 0 ;
			vista_.count = v->p.count ;
			vista_.boxes = v->p.boxes ;
			vista_.pads = v->p.pads ;
			vista_.envs = v->p.envs ;
			vista_.filts = v->p.filts ;
			vista_.modGeom = v->p.modGeom ;
			vista_.pal = v->p.pal ;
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

	juce::String botonBajo(juce::Point<int> p) const {
		if (dialogo_) return {} ;
		for (auto &b : botones_) if (b.second.contains(p.toFloat())) return b.first ;
		return {} ;
	}

	// --- la barra de arriba, en la letra de Chancho: el logo · ‹ el sonido (su
	// carpeta ▾) › ... guardar · a consola · de consola · la consola · el tema
	void pintarBarra(juce::Graphics &g, float u) {
		juce::Rectangle<float> r(0, 0, (float)getWidth(), BARRA * u) ;
		juce::Colour pantalla = fondo_.interpolatedWith(tinta_, 0.09f), borde = fondo_.interpolatedWith(tinta_, 0.2f), dim = fondo_.interpolatedWith(tinta_, 0.55f) ;
		g.setColour(fondo_) ;
		g.fillRect(r) ;
		g.setColour(borde) ;
		g.fillRect(0.0f, r.getBottom() - 3 * u, r.getWidth(), 3 * u) ;
		float cy = (BARRA - 3) * u / 2.0f ;
		// el logo: la ficha del doble seis, acostada, y el nombre
		float fx = 12 * u, fw = 98 * u, fh = 44 * u, fy = cy - fh / 2 ;
		juce::Colour ink = tinta_.interpolatedWith(fondo_, 0.06f) ;
		g.setColour(ink) ;
		g.drawRoundedRectangle(fx, fy, fw, fh, 7 * u, 3 * u) ;
		g.fillRoundedRectangle(fx + fw / 2 - 1.6f * u, fy + 6 * u, 3.2f * u, fh - 12 * u, 1.5f * u) ;
		for (int h = 0; h < 2; h++)
			for (int c = 0; c < 3; c++)
				for (int f = 0; f < 2; f++) {
					float px = fx + (h ? fw / 2 + 13 * u : 13 * u) + c * 11.5f * u, py = fy + (f ? fh - 12 * u : 12 * u) ;
					g.fillEllipse(px - 4.2f * u, py - 4.2f * u, 8.4f * u, 8.4f * u) ;
				}
		g.setFont(letraChancho(34 * u)) ;
		float x = fx + fw + 14 * u ;
		juce::String nm = "CHANCHO 6" ;
		float w = g.getCurrentFont().getStringWidthFloat(nm) ;
		g.drawText(nm, juce::Rectangle<float>(x, 0, w + 4, (BARRA - 3) * u), juce::Justification::centredLeft) ;
		x += w + 12 * u ;
		g.setFont(letraChancho(22 * u)) ;
		g.setColour(dim) ;
		w = g.getCurrentFont().getStringWidthFloat("SINTE") ;
		g.drawText("SINTE", juce::Rectangle<float>(x, 0, w + 4, (BARRA - 3) * u), juce::Justification::centredLeft) ;
		x += w + 18 * u ;
		g.setColour(borde) ;
		g.fillRect(x, 8 * u, 3 * u, (BARRA - 19) * u) ;
		x += 14 * u ;
		// ‹ el sonido (su carpeta ▾) ›
		float bh = 54 * u, by = cy - bh / 2 ;
		auto boton = [&](const juce::String &id, juce::Rectangle<float> br, const juce::String &t, float tam) {
			bool hot = botonHover_ == id ;
			g.setColour(pantalla) ;
			g.fillRoundedRectangle(br, 8 * u) ;
			g.setColour(hot ? NARANJA : borde) ;
			g.drawRoundedRectangle(br, 8 * u, 2 * u) ;
			g.setColour(tinta_) ;
			g.setFont(letraChancho(tam * u)) ;
			g.drawText(t, br, juce::Justification::centred) ;
			botones_[id] = br ;
		} ;
		boton("ant", {x, by, 46 * u, bh}, juce::String::fromUTF8("‹"), 30) ;
		x += 46 * u + 14 * u ;
		juce::String actual = juce::String::fromUTF8(proc_.Actual().c_str()) ;
		juce::String sonido = actual.fromLastOccurrenceOf("/", false, false) ;
		juce::String carpeta = actual.upToLastOccurrenceOf("/", false, false).replace("Sintes/", "").replace("Sintes", "") ;
		if (sonido.isEmpty()) sonido = juce::String::fromUTF8("(sin nombre)") ;
		g.setFont(letraChancho(36 * u)) ;
		w = g.getCurrentFont().getStringWidthFloat(sonido) ;
		g.setColour(botonHover_ == "nombre" ? NARANJA : tinta_) ;
		g.drawText(sonido, juce::Rectangle<float>(x, 0, w + 4, (BARRA - 3) * u), juce::Justification::centredLeft) ;
		botones_["nombre"] = {x, by, w + 4, bh} ;
		x += w + 16 * u ;
		// su etiqueta (bass, lead...): clic, los sonidos por etiqueta
		juce::String cf = juce::String(ChanchoSinte::NombreEtiqueta(proc_.EtiquetaActual())) + juce::String::fromUTF8(" ▾") ;
		(void)carpeta ;
		g.setFont(letraChancho(24 * u)) ;
		w = g.getCurrentFont().getStringWidthFloat(cf) + 26 * u ;
		juce::Rectangle<float> pill(x, cy - 17 * u, w, 34 * u) ;
		g.setColour(botonHover_ == "carpeta" ? NARANJA : tinta_.interpolatedWith(fondo_, 0.2f)) ;
		g.fillRoundedRectangle(pill, 17 * u) ;
		g.setColour(fondo_) ;
		g.drawText(cf, pill, juce::Justification::centred) ;
		botones_["carpeta"] = pill.withY(by).withHeight(bh) ;
		x += w + 14 * u ;
		boton("sig", {x, by, 46 * u, bh}, juce::String::fromUTF8("›"), 30) ;
		x += 46 * u + 26 * u ;
		// ↶ ↷ deshacer / rehacer (apagados si no hay nada)
		for (int i = 0; i < 2; i++) {
			const char *id = i ? "rehacer" : "deshacer" ;
			juce::Rectangle<float> br(x, by, 54 * u, bh) ;
			bool hay = proc_.HayDeshacer(i == 1) ;
			g.setColour(pantalla) ;
			g.fillRoundedRectangle(br, 8 * u) ;
			g.setColour(hay && botonHover_ == id ? NARANJA : borde) ;
			g.drawRoundedRectangle(br, 8 * u, 2 * u) ;
			juce::Path a ;   // (una flecha curva; la de rehacer, al espejo)
			float cxx = br.getCentreX() + 2 * u, cyy = br.getCentreY() + 2 * u, rr = 11 * u ;
			const float pi = juce::MathConstants<float>::pi ;
			a.addCentredArc(cxx, cyy, rr, rr, 0, pi * 0.8f, -pi * 0.5f, true) ;   // (de abajo a la derecha, por arriba, a la izquierda)
			juce::Path punta ;   // (en la punta izquierda, hacia abajo)
			punta.addTriangle(cxx - rr - 8 * u, cyy - 3 * u, cxx - rr + 8 * u, cyy - 3 * u, cxx - rr, cyy + 8 * u) ;
			if (i) {
				auto espejo = juce::AffineTransform::scale(-1, 1, cxx, cyy) ;
				a.applyTransform(espejo) ;
				punta.applyTransform(espejo) ;
			}
			juce::Colour cc = hay ? tinta_ : borde ;
			g.setColour(cc) ;
			g.strokePath(a, juce::PathStrokeType(3.2f * u, juce::PathStrokeType::curved, juce::PathStrokeType::rounded)) ;
			g.fillPath(punta) ;
			if (hay) botones_[id] = br ;
			x += 54 * u + 10 * u ;
		}
		// a la derecha: guardar · a consola · de consola · la consola · el tema
		struct B { const char *id ; juce::String t ; } bs[6] = {
			{"tema", juce::String::fromUTF8("tema: ") + temaActual_ + juce::String::fromUTF8(" ▾")},
			{"consola", "   " + consola_},
			{"traer", "de consola"}, {"enviar", "a consola"}, {"borrar", "borrar"}, {"guardar", "guardar"}} ;
		float xr = r.getRight() - 10 * u ;
		g.setFont(letraChancho(26 * u)) ;
		bool borrable = proc_.SePuedeBorrar() ;
		for (int i = 0; i < 6; i++) {
			float bw = g.getCurrentFont().getStringWidthFloat(bs[i].t) + 40 * u ;
			juce::Rectangle<float> br(xr - bw, by, bw, bh) ;
			if (!strcmp(bs[i].id, "borrar")) {   // (en rojo; apagado con los de fábrica)
				g.setColour(pantalla) ;
				g.fillRoundedRectangle(br, 8 * u) ;
				g.setColour(borrable && botonHover_ == "borrar" ? juce::Colour(0xffd23c3c) : borde) ;
				g.drawRoundedRectangle(br, 8 * u, 2 * u) ;
				g.setColour(borrable ? juce::Colour(0xffe05a5a) : borde) ;
				g.drawText(bs[i].t, br, juce::Justification::centred) ;
				if (borrable) botones_["borrar"] = br ;
				xr -= bw + 10 * u ;
				continue ;
			}
			boton(bs[i].id, br, bs[i].t, 26) ;
			if (!strcmp(bs[i].id, "consola")) {   // el puntito: verde si contesta
				juce::Colour pc = estado_ > 0 ? juce::Colour(0xff2ee84a) : estado_ < 0 ? juce::Colour(0xffd23c3c) : dim ;
				g.setColour(pc) ;
				float tw = g.getCurrentFont().getStringWidthFloat(bs[i].t) ;
				g.fillEllipse(br.getCentreX() - tw / 2 + 2 * u, cy - 7 * u, 14 * u, 14 * u) ;
			}
			xr -= bw + 10 * u ;
		}
	}

	// --- el octavo lugar, como una pantalla de Chancho: una frase al azar (clic:
	// otra), y abajo de dónde viene (clic: su página)
	void pintarInfo(juce::Graphics &g, juce::Rectangle<float> r) {
		float s = r.getWidth() / 640.0f ;
		auto P = [&](float x, float y, float w, float h) { return juce::Rectangle<float>(r.getX() + x * s, r.getY() + y * s, w * s, h * s) ; } ;
		juce::Colour pantalla = fondo_.interpolatedWith(tinta_, 0.09f), dim = fondo_.interpolatedWith(tinta_, 0.5f) ;
		g.setColour(fondo_) ;
		g.fillRect(r) ;
		juce::Rectangle<float> scr = P(8, 10, 622, 288) ;
		g.setColour(pantalla) ;
		g.fillRoundedRectangle(scr, 8 * s) ;
		g.setColour(botonHover_ == "frase" ? NARANJA : tinta_) ;
		g.drawRoundedRectangle(scr, 8 * s, 3 * s) ;
		botones_["frase"] = scr ;
		if (frase_ >= 0 && frase_ < (int)frases_.size()) {
			const Frase &f = frases_[(size_t)frase_] ;
			// la etiqueta: QUÉ ES (tinta), TIP (naranja), lo demás (rosa)
			bool que = f.tipo.startsWith(juce::String::fromUTF8("QUÉ")) || f.tipo.startsWith("QUE") ;
			bool tip = f.tipo.startsWith("TIP") ;
			juce::Colour tc = que ? dim : tip ? NARANJA : ROSA ;
			g.setFont(letraChancho(20 * s)) ;
			float tw = g.getCurrentFont().getStringWidthFloat(f.tipo) + 26 * s ;
			juce::Rectangle<float> tag(scr.getX() + 24 * s, scr.getY() + 22 * s, tw, 32 * s) ;
			g.setColour(tc) ;
			g.fillRoundedRectangle(tag, 16 * s) ;
			g.setColour(que && !claro() ? juce::Colour(0xff141414) : que ? juce::Colours::white : juce::Colour(0xff141414)) ;
			g.drawText(f.tipo, tag, juce::Justification::centred) ;
			// el texto (lo de *asteriscos* en naranja)
			juce::AttributedString as ;
			as.setWordWrap(juce::AttributedString::byWord) ;
			as.setLineSpacing(6 * s) ;
			juce::StringArray partes ;
			partes.addTokens(f.texto, "*", "") ;
			for (int i = 0; i < partes.size(); i++)
				if (partes[i].isNotEmpty()) as.append(partes[i], letraChancho(32 * s), i % 2 ? NARANJA : tinta_) ;
			juce::TextLayout tl ;
			juce::Rectangle<float> tr(scr.getX() + 24 * s, tag.getBottom() + 18 * s, scr.getWidth() - 48 * s, scr.getBottom() - tag.getBottom() - 60 * s) ;
			tl.createLayout(as, tr.getWidth()) ;
			tl.draw(g, tr) ;
			g.setFont(letraChancho(19 * s)) ;
			g.setColour(botonHover_ == "frase" ? NARANJA : dim) ;
			g.drawText(juce::String::fromUTF8("clic: otro ↻"), P(400, 262, 214, 28), juce::Justification::centredRight) ;
		}
		// la pestaña
		g.setColour(tinta_) ;
		g.fillRoundedRectangle(P(30, 308, 210, 30), 15 * s) ;
		g.setColour(fondo_) ;
		g.setFont(letraChancho(18 * s)) ;
		g.drawText(juce::String::fromUTF8("DE DÓNDE VIENE"), P(30, 308, 210, 30), juce::Justification::centred) ;
		// las cajas, como las de Chancho: cada una abre la página de su proyecto
		for (int i = 0; i < 4; i++) {
			juce::String id = "o" + juce::String(i) ;
			juce::Rectangle<float> bx = P(8.0f + i * 156.0f, 348, 150, 92) ;
			bool hot = botonHover_ == id ;
			if (hot) { g.setColour(fondo_.interpolatedWith(tinta_, 0.12f)) ; g.fillRoundedRectangle(bx, 7 * s) ; }
			g.setColour(dim) ;
			g.setFont(letraChancho(20 * s)) ;
			g.drawText(ORIGENES[i].etiqueta, P(20.0f + i * 156.0f, 354, 132, 28), juce::Justification::centredLeft) ;
			g.setColour(hot ? NARANJA : tinta_) ;
			g.setFont(letraChancho(29 * s)) ;
			juce::Rectangle<float> vr = P(20.0f + i * 156.0f, 386, 132, 36) ;
			g.drawFittedText(ORIGENES[i].valor, vr.toNearestInt(), juce::Justification::centredLeft, 1, 0.7f) ;
			if (hot) g.fillRect(vr.getX(), vr.getBottom(), g.getCurrentFont().getStringWidthFloat(ORIGENES[i].valor), 2.5f * s) ;
			botones_[id] = bx ;
		}
	}

	// la barra de abajo: lo que pasó (en naranja, qué), de quién es la caja de
	// abajo a la derecha, o los tips
	void pintarPie(juce::Graphics &g, float u) {
		float y0 = getHeight() - PIE * u ;
		g.setColour(fondo_) ;
		g.fillRect(0.0f, y0, (float)getWidth(), PIE * u) ;
		g.setColour(tinta_) ;
		g.fillRect(0.0f, y0, (float)getWidth(), 3 * u) ;
		g.setFont(letraChancho(25 * u)) ;
		float x = 18 * u ;
		if (pista_.isNotEmpty()) {
			g.setColour(NARANJA) ;
			g.drawText(pista_, juce::Rectangle<float>(x, y0 + 3 * u, getWidth() - x - 18 * u, PIE * u - 3 * u), juce::Justification::centredLeft, true) ;
			return ;
		}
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
		               : juce::String::fromUTF8("← → otro parámetro · ↑ ↓ el valor (Shift: fino) · arrastra un LFO, ENV o VEL a un parámetro · los puntos también se arrastran") ;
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
		// el punto del filtro: siempre se ve (como los de las envolventes); se enciende al pasar
		if (k < (int)vista_.filts.size() && !vista_.filts[(size_t)k].empty() && usable(k)) {
			const auto &f = vista_.filts[(size_t)k][0] ;
			juce::Point<float> c = aPantalla(k, (float)f.cx, (float)f.cy, 0, 0).getPosition() ;
			bool hot = filtK_ == k && (filtHover_ || arr_ == A_FILTRO) ;
			if (hot) {
				float rad = 18 * s ;
				g.setColour(NARANJA.withAlpha(0.3f)) ;
				g.fillEllipse(c.x - rad, c.y - rad, rad * 2, rad * 2) ;
				g.setColour(NARANJA) ;
				g.drawEllipse(c.x - rad, c.y - rad, rad * 2, rad * 2, 3.0f) ;
			}
			float rad = 7.5f * s ;
			g.setColour(fondo_.interpolatedWith(tinta_, 0.09f)) ;
			g.fillEllipse(c.x - rad, c.y - rad, rad * 2, rad * 2) ;
			g.setColour(tinta_) ;
			g.drawEllipse(c.x - rad, c.y - rad, rad * 2, rad * 2, 3.0f * s) ;
		}
		// los pads XY: al pasar encima salen las barras de sus ejes, cada una en su eje
		if (padK_ == k && padHover_ >= 0 && padHover_ < (int)vista_.pads[(size_t)k].size() && arr_ != A_PAD) {
			const auto &p = vista_.pads[(size_t)k][(size_t)padHover_] ;
			for (int v = 0; v < 2; v++) {
				juce::Rectangle<float> pr = v ? barraY(p) : barraX(p) ;
				juce::Rectangle<float> hr = aPantalla(k, pr.getX(), pr.getY(), pr.getWidth(), pr.getHeight()) ;
				bool activo = (arr_ == A_EJE && eje_ == padHover_ * 2 + v) || (arr_ == A_NADA && barraHover_ == v) ;
				g.setColour(activo ? NARANJA.withAlpha(0.35f) : tinta_.withAlpha(0.06f)) ;
				g.fillRoundedRectangle(hr, 6 * s) ;
				g.setColour(activo ? NARANJA : tinta_.withAlpha(0.45f)) ;
				g.drawRoundedRectangle(hr, 6 * s, 2.0f) ;
				// la flechita, en la punta: ↔ a la derecha de X, ↕ arriba de Y
				g.setColour(NARANJA) ;
				g.setFont(letraChancho(juce::jmax(11.0f, 22.0f * s))) ;
				juce::Rectangle<float> ar = v ? juce::Rectangle<float>(hr.getX(), hr.getY(), hr.getWidth(), 28 * s)
				                              : juce::Rectangle<float>(hr.getRight() - 30 * s, hr.getY(), 30 * s, hr.getHeight()) ;
				g.drawText(juce::String::fromUTF8(v ? "↕" : "↔"), ar, juce::Justification::centred) ;
			}
		}
		// un pad fijo (doble clic): su marco en naranja, y dónde se quedó
		if (k < (int)vista_.pads.size())
			for (int i = 0; i < (int)vista_.pads[(size_t)k].size() && i < 2; i++) {
				if (!proc_.PadFijo(i)) continue ;
				const auto &p = vista_.pads[(size_t)k][(size_t)i] ;
				juce::Rectangle<float> pr = aPantalla(k, (float)p.x - 3, (float)p.y - 3, (float)p.s + 6, (float)p.s + 6) ;
				g.setColour(NARANJA) ;
				g.drawRoundedRectangle(pr, 4 * s, 3.0f) ;
				float px = p.x + p.s / 2.0f + proc_.Empujado(i * 2) * p.s / 2.0f, py = p.y + p.s / 2.0f - proc_.Empujado(i * 2 + 1) * p.s / 2.0f ;
				juce::Point<float> c = aPantalla(k, px, py, 0, 0).getPosition() ;
				float rad = 11 * s ;
				g.drawEllipse(c.x - rad, c.y - rad, rad * 2, rad * 2, 2.5f) ;
			}
		// PALANCAS: el renglón bajo el mouse: su × (quitar) y lo que se puede tocar
		if (palK_ == k && palFila_ >= 0 && k < (int)vista_.pal.size() && palFila_ < (int)vista_.pal[(size_t)k].size()) {
			const auto &r = vista_.pal[(size_t)k][(size_t)palFila_] ;
			juce::Rectangle<float> q = quitaPal(r) ;
			juce::Rectangle<float> qr = aPantalla(k, q.getX(), q.getY(), q.getWidth(), q.getHeight()) ;
			bool hq = palParte_ == P_QUITA ;
			g.setColour(hq ? juce::Colour(0xffd23c3c) : fondo_.interpolatedWith(tinta_, 0.12f)) ;
			g.fillRoundedRectangle(qr, 5 * s) ;
			g.setColour(hq ? juce::Colours::white : juce::Colour(0xffe05a5a)) ;
			g.setFont(letraChancho(juce::jmax(12.0f, 30.0f * s))) ;
			g.drawText(juce::String::fromUTF8("×"), qr, juce::Justification::centred) ;
			juce::Rectangle<float> hr ;
			float cy = r.y + r.h / 2.0f ;
			if (palParte_ == P_EJE) hr = aPantalla(k, (float)r.ax - 15, cy - 15, 30, 30) ;
			else if (palParte_ == P_DESDE) hr = aPantalla(k, (float)r.lo - 6, (float)r.y + 3, (float)r.lw + 10, (float)r.h - 6) ;
			else if (palParte_ == P_HASTA) hr = aPantalla(k, (float)r.hi - 4, (float)r.y + 3, (float)r.hw + 10, (float)r.h - 6) ;
			if (!hr.isEmpty()) {
				g.setColour(NARANJA) ;
				if (palParte_ == P_EJE) g.drawEllipse(hr, 3.0f) ;
				else g.drawRoundedRectangle(hr, 5 * s, 3.0f) ;
			}
		}
		// empujando un pad: donde está el mouse
		if (arr_ == A_PAD && padK_ == k && padArr_ >= 0 && padArr_ < (int)vista_.pads[(size_t)k].size()) {
			const auto &p = vista_.pads[(size_t)k][(size_t)padArr_] ;
			float px = p.x + p.s / 2.0f + padPos_.x * p.s / 2.0f, py = p.y + p.s / 2.0f - padPos_.y * p.s / 2.0f ;
			juce::Point<float> c = aPantalla(k, px, py, 0, 0).getPosition() ;
			float rad = 14 * s ;
			g.setColour(NARANJA.withAlpha(0.3f)) ;
			g.fillEllipse(c.x - rad, c.y - rad, rad * 2, rad * 2) ;
			g.setColour(NARANJA) ;
			g.drawEllipse(c.x - rad, c.y - rad, rad * 2, rad * 2, 3.0f) ;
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

	// los sonidos por etiqueta: los de la suya arriba; las demás, cada una en su menú
	void menuPresets() {
		juce::PopupMenu m ;
		int cur = proc_.EtiquetaActual() ;
		juce::PopupMenu sub[8] ;
		int cuantos[8] = {} ;
		for (int i = 0; i < proc_.NumPresets(); i++) {
			juce::String full = juce::String::fromUTF8(proc_.Preset(i).c_str()).replace("Sintes/", "") ;
			juce::String nm = full.fromLastOccurrenceOf("/", false, false) ;
			juce::String folder = full.upToLastOccurrenceOf("/", false, false) ;
			int tg = juce::jlimit(0, 7, proc_.Etiqueta(i)) ;
			juce::String label = nm + (folder.isEmpty() ? juce::String() : juce::String::fromUTF8("   · ") + folder) ;
			sub[tg].addItem(i + 1, label, true, i == proc_.PresetActual()) ;
			cuantos[tg]++ ;
		}
		m.addSectionHeader(juce::String(ChanchoSinte::NombreEtiqueta(cur)).toUpperCase()) ;
		if (cuantos[cur]) {
			// (los de su etiqueta, aquí mismo)
			juce::PopupMenu::MenuItemIterator it(sub[cur]) ;
			while (it.next()) m.addItem(it.getItem()) ;
		}
		m.addSeparator() ;
		for (int tg = 0; tg < 8; tg++)
			if (tg != cur) m.addSubMenu(juce::String(ChanchoSinte::NombreEtiqueta(tg)) + "  (" + juce::String(cuantos[tg]) + ")", sub[tg], cuantos[tg] > 0) ;
		m.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(localAreaToGlobal(botones_["carpeta"].toNearestInt())), [this](int r) {
			if (r > 0) { proc_.CargarPreset(proc_.Preset(r - 1)) ; repaint() ; }
		}) ;
	}

	void preguntarBorrar() {
		if (dialogo_ || !proc_.SePuedeBorrar()) return ;
		juce::String full = juce::String::fromUTF8(proc_.Actual().c_str()).replace("Sintes/", "") ;
		juce::String nm = full.fromLastOccurrenceOf("/", false, false), folder = full.upToLastOccurrenceOf("/", false, false) ;
		auto *p = new Pregunta(juce::String::fromUTF8("BORRAR SONIDO"), nm,
		                       juce::String(ChanchoSinte::NombreEtiqueta(proc_.EtiquetaActual())) + juce::String::fromUTF8(" · ") + folder + juce::String::fromUTF8(" · no se puede deshacer"),
		                       juce::String::fromUTF8("borrar")) ;
		p->fondo = fondo_ ;
		p->tinta = tinta_ ;
		juce::Component::SafePointer<Ventana> self(this) ;
		p->si = [self, nm] {
			if (!self) return ;
			bool ok = self->proc_.BorrarPreset() ;
			self->avisar(ok ? "borrado" : "no se pudo borrar", nm) ;
		} ;
		addAndMakeVisible(p) ;
		p->setBounds(getLocalBounds()) ;
		p->estilo(escala()) ;
		p->grabKeyboardFocus() ;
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

	// guardar (o mandar a la consola): el nombre y la carpeta
	void abrirDialogo(bool aConsola) {
		if (dialogo_) return ;
		juce::String nm = juce::String::fromUTF8(proc_.Actual().c_str()).fromLastOccurrenceOf("/", false, false) ;
		juce::String actual = juce::String::fromUTF8(proc_.CarpetaActual().c_str()) ;
		auto *d = new Dialogo(aConsola ? juce::String::fromUTF8("MANDAR A LA CONSOLA") : juce::String::fromUTF8("GUARDAR SONIDO"), nm, proc_.Carpetas(), actual, proc_.EtiquetaActual()) ;
		d->fondo = fondo_ ;
		d->tinta = tinta_ ;
		juce::Component::SafePointer<Ventana> self(this) ;
		d->existe = [self](juce::String c, juce::String n) { return self && self->proc_.ExistePreset(c.toStdString(), n.toStdString()) ; } ;
		d->libre = [self](juce::String c, juce::String n) { return self ? juce::String::fromUTF8(self->proc_.NombreLibre(c.toStdString(), n.toStdString()).c_str()) : n ; } ;
		d->hecho = [self, aConsola](juce::String carpeta, juce::String n, int etiqueta) {
			if (!self) return ;
			bool ok = self->proc_.GuardarPreset(carpeta.toStdString(), n.toStdString(), etiqueta) ;
			if (!ok) { self->avisar("no se pudo guardar", n) ; return ; }
			if (aConsola) self->enviar(carpeta, n) ;
			else self->avisar("guardado", n + " · " + ChanchoSinte::NombreEtiqueta(etiqueta) + " · " + carpeta) ;
		} ;
		addAndMakeVisible(d) ;
		d->setBounds(getLocalBounds()) ;
		d->estilo(escala()) ;
		dialogo_ = d ;
		d->abrir() ;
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

	// (ya guardado aquí) el mismo sonido, a la misma carpeta de la consola
	void enviar(const juce::String &carpeta, const juce::String &n) {
		juce::File f = ChanchoSinte::Raiz().getChildFile("presets").getChildFile("Sintes")
		                   .getChildFile(carpeta).getChildFile(n).getChildFile("preset.xml") ;
		juce::String dir = consola_ ;
		avisar("enviando " + n + "...", 0) ;
		juce::Component::SafePointer<Ventana> self(this) ;
		enLaRed([self, f, n, dir, carpeta] {
			juce::MemoryBlock mb ;
			f.loadFileAsData(mb) ;
			juce::String r = subir(dir, "presets/Sintes/" + carpeta + "/" + n + "/preset.xml", mb) ;
			if (r.contains("\"ok\"")) avisarA(self, "enviado: " + n + " en " + carpeta, 1) ;
			else avisarA(self, "no se pudo enviar", -1) ;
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
