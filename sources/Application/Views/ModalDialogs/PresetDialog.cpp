#include "Application/Mixer/MixerService.h"
#include "Application/Instruments/PlaitsVoice.h"
#include "Application/Instruments/SamplePool.h"
#include "PresetDialog.h"
#include "Application/Instruments/InstrumentPresets.h"
#include "Application/Instruments/SampleInstrument.h"
#include "Application/Instruments/InstrumentBank.h"
#include "Application/Model/Project.h"
#include "MessageBox.h"
#include "Application/Instruments/WavFile.h"
#include "Application/Instruments/WarpStretch.h"
#include "Application/Player/Player.h"
#include "Application/Utils/Latin1.h"
#include "NewProjectDialog.h"
#include "ImportSampleDialog.h"
#include "Application/Instruments/SF2Reader.h"
#include "System/FileSystem/FileSystem.h"
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <ctype.h>
#include <fstream>
#include <vector>
#include <algorithm>

#define PD_WIDTH 28
#define PD_ROWS 12
#define PREVIEW_WAIT 380   // ms quieto en un preset antes de que suene

static const char *previewTmp = "root:presetpreview.wav" ;

// trk2als: la pre-escucha se prende y apaga con X; vale para todos los
// proyectos (chancho6/preescucha.txt). Prendida de entrada
// (la misma de todo Chancho: L2 también la cambia)
static bool previewEnabled() { return View::AuditionOn() ; }
static void setPreviewEnabled(bool on) { View::SetAuditionOn(on) ; }

// trk2als: Y: cerrar el navegador al lanzar un sonido (se recuerda, como la pre-escucha)
static int autoCloseOn = -1 ;
// trk2als: Favoritos: los sonidos marcados con X (bin:favoritos.txt, uno por
// renglón con su carpeta). Una categoría más, la última de la izquierda
static const char *FAV = "*fav" ;   // (con * no puede ser una carpeta de verdad)
static const char *CUS = "*cus" ;   // trk2als: los que guardó el usuario (custom), de todas las carpetas

// trk2als: los presets custom de una carpeta (con sus subcarpetas); kind >= 0: solo de ese tipo
static void customIn(const std::string &path, int kind, std::vector<std::string> &out) {
	if (out.size() >= 400 || InstrumentPresets::IsLib(path)) return ;
	std::vector<std::string> folders, files ;
	InstrumentPresets::ListFolder(path, folders, files) ;
	for (size_t i = 0; i < files.size() && out.size() < 400; i++) {
		std::string p = path.empty() ? files[i] : path + "/" + files[i] ;
		if (!InstrumentPresets::IsCustom(p)) continue ;
		if (kind >= 0 && InstrumentPresets::KindOf(p) != kind) continue ;
		out.push_back(p) ;
	}
	for (size_t i = 0; i < folders.size(); i++) customIn(path.empty() ? folders[i] : path + "/" + folders[i], kind, out) ;
}
static const char *TAGV = "*tag" ;   // trk2als: todos los de una etiqueta
static const char *EMBV = "*emb" ;   // trk2als: lo que sale en el embudo (cada uno trae su carpeta)
static std::vector<std::string> &favs() {
	static std::vector<std::string> list ;
	static bool loaded = false ;
	if (!loaded) {
		loaded = true ;
		std::ifstream in(Path("bin:favoritos.txt").GetPath().c_str()) ;
		std::string line ;
		while (std::getline(in, line)) {
			while (!line.empty() && (line[line.size() - 1] == '\r' || line[line.size() - 1] == ' ')) line.erase(line.size() - 1) ;
			if (!line.empty()) list.push_back(line) ;
		}
	}
	return list ;
}
static bool isFav(const std::string &name) {
	std::vector<std::string> &f = favs() ;
	return std::find(f.begin(), f.end(), name) != f.end() ;
}
static bool toggleFav(const std::string &name) {   // true: quedó en favoritos
	std::vector<std::string> &f = favs() ;
	std::vector<std::string>::iterator it = std::find(f.begin(), f.end(), name) ;
	bool now = it == f.end() ;
	if (now) f.push_back(name) ; else f.erase(it) ;
	std::ofstream out(Path("bin:favoritos.txt").GetPath().c_str()) ;
	for (size_t i = 0; i < f.size(); i++) out << f[i] << "\n" ;
	return now ;
}
// trk2als: algo se renombró o se movió: sus favoritos (y lo de adentro) también
static void favMoved(const std::string &from, const std::string &to) {
	std::vector<std::string> &f = favs() ;
	bool ch = false ;
	for (size_t i = 0; i < f.size(); i++)
		if (f[i] == from || f[i].compare(0, from.size() + 1, from + "/") == 0) { f[i] = to + f[i].substr(from.size()) ; ch = true ; }
	if (!ch) return ;
	std::ofstream out(Path("bin:favoritos.txt").GetPath().c_str()) ;
	for (size_t i = 0; i < f.size(); i++) out << f[i] << "\n" ;
}
static void favGone(const std::string &p) {   // (se borró: fuera de favoritos, con lo de adentro)
	std::vector<std::string> &f = favs() ;
	size_t n0 = f.size() ;
	for (size_t i = f.size(); i-- > 0;)
		if (f[i] == p || f[i].compare(0, p.size() + 1, p + "/") == 0) f.erase(f.begin() + i) ;
	if (f.size() == n0) return ;
	std::ofstream out(Path("bin:favoritos.txt").GetPath().c_str()) ;
	for (size_t i = 0; i < f.size(); i++) out << f[i] << "\n" ;
}
// el tipo por la carpeta de arriba (dentro de User, la que sigue)
static int catKind(const std::string &path) ;
static int folderKind(const std::string &f) ;
static std::string leafOf(const std::string &n) {
	size_t p = n.rfind('/') ;
	return p == std::string::npos ? n : n.substr(p + 1) ;
}

static bool autoClose() {
	if (autoCloseOn < 0) {
		std::ifstream i(Path("bin:autocerrar.txt").GetPath().c_str()) ;
		int v = 0 ;
		if (!(i >> v)) v = 0 ;
		autoCloseOn = v ? 1 : 0 ;
	}
	return autoCloseOn == 1 ;
}
static void setAutoClose(bool on) {
	autoCloseOn = on ? 1 : 0 ;
	std::ofstream o(Path("bin:autocerrar.txt").GetPath().c_str()) ;
	o << autoCloseOn << "\n" ;
}

#ifdef SDL2
static Uint32 previewWake(Uint32, void *) {
	SDL_Event e ;
	memset(&e, 0, sizeof(e)) ;
	e.type = SDL_WINDOWEVENT ;
	e.window.event = SDL_WINDOWEVENT_EXPOSED ;
	SDL_PushEvent(&e) ;
	return 0 ;
}
#endif

PresetDialog::PresetDialog(View &view, bool forSave, int kind)
    : ModalView(view), forSave_(forSave), kind_(kind), selected_(0), top_(0),
      emptyOptions_(false), col_(1), treeSel_(0), treeTop_(0), previewAt_(0), diskGen_(-1) {
	launcher_ = 0 ;
	inClip_ = false ;
	menu_ = menuFolder_ = mark_ = false ;
	menuSel_ = 0 ;
	InstrumentPresets::FavMoved() = favMoved ;   // trk2als: renombrar / mover: los favoritos van con él
	bAt_ = 0 ;
	bHint_ = false ;
	marqLen_ = marqRoom_ = marqShown_ = 0 ;
	pick_ = PICK_NONE ;
	pickInstr_ = -1 ;
	tag_ = -1 ;
	bBack_ = bCombo_ = false ;
	emb_ = embList_ = embListPush_ = false ;
	embSel_ = -1 ;
	embFromSel_ = 0 ; embFromCol_ = 1 ;
	// trk2als: la fila de etiquetas y la columna de categorías ya no van (el
	// embudo con Select las sustituye); solo al guardar, para elegir dónde y la etiqueta
	tagsOn_ = forSave_ && kind_ != InstrumentPresets::PK_KIT ;
	InstrumentPresets::ForgetLibCounts() ;   // por si se agregaron samples (p. ej. desde chancho.local)
	folder_ = InstrumentPresets::LastFolder() ;   // se abre donde se quedó
	if (kind_ >= 0) {   // solo un tipo: en su carpeta (Kits...) si la hay
		const char *kf = InstrumentPresets::KindFolder(kind_) ;
		if (folder_.compare(0, strlen(kf), kf) != 0 || !InstrumentPresets::FolderHas(folder_, kind_))
			folder_ = InstrumentPresets::FolderHas(kf, kind_) || forSave_ ? kf : "" ;
		if (forSave_) {   // trk2als: se guarda en su categoría (se crea si no existe)
			Path base("root:presets") ;
			if (!base.Exists()) FileSystem::GetInstance()->MakeDir(base.GetPath().c_str()) ;
			Path cat = base.Descend(kf) ;
			if (!cat.Exists()) FileSystem::GetInstance()->MakeDir(cat.GetPath().c_str()) ;
			if (folder_.compare(0, strlen(kf), kf) != 0) folder_ = kf ;
		}
	}
	load() ;
	if (entries_.empty() && !folder_.empty()) {    // la carpeta ya no existe
		folder_ = "" ;
		load() ;
	}
	buildTree() ;
	// si la carpeta no es de ninguna categoría a la vista (p. ej. la raíz sin
	// sueltos), se abre la primera categoría
	if (!tree_.empty()) {
		const std::string &p = tree_[treeSel_].path ;
		bool inside = p.empty() ? folder_.empty()
		              : (folder_ == p || folder_.compare(0, p.size() + 1, p + "/") == 0) ;
		if (!inside) {
			folder_ = p ;
			load() ;
		}
	}
	// sin nada que elegir a la derecha, se empieza por las carpetas
	bool any = false ;
	for (size_t i = 0; i < entries_.size(); i++) if (entries_[i].kind != K_UP) any = true ;
	col_ = any ? 1 : 0 ;
	// trk2als: se abre en la etiqueta del sonido que tiene (al guardar: la fila
	// dice con cuál se guarda)
	if (tagsOn_) {
		SampleInstrument *si = curInstr() ;
		int tg = si && !si->IsKit() ? si->GetSimpler(SIP_S_TAG) : -1 ;
		if (forSave_) tag_ = tg < 0 ? (int)InstrumentPresets::TAG_OTHER : tg ;
		else if (tg >= 0) setTag(tg) ;
	}
}

void PresetDialog::SetLauncher(PresetLauncher *l) {
	launcher_ = l ;
	if (!l) return ;
	std::string cur = l->LaunchCurrent() ;
	// trk2als: se abre donde vive el sonido que tiene la pista (un sinte, en
	// sus Sintes; no en la última carpeta de otra pista), con él elegido
	if (!forSave_ && !pick_ && cur.find('/') != std::string::npos) {
		std::string f = cur.substr(0, cur.rfind('/')) ;
		if (InstrumentPresets::IsLib(f) || InstrumentPresets::FolderExists(f)) {
			folder_ = f ;
			load() ;
			for (size_t i = 0; i < entries_.size(); i++)
				if (entries_[i].kind == K_PRESET && full(entries_[i].name) == cur) selected_ = (int)i ;
			if (selected_ >= listRows()) top_ = selected_ - listRows() + 1 ;
		}
	} else if (!forSave_ && !pick_ && folder_ != TAGV) {   // (no se sabe cuál: la categoría de su tipo)
		int k = l->LaunchKind() ;
		if (k >= 0 && folderKind(folder_.substr(0, folder_.find('/'))) != k) {
			folder_ = InstrumentPresets::KindFolder(k) ;
			load() ;
		}
	}
	{   // trk2als: a la izquierda, la categoría donde se abrió (no la de la última vez)
		size_t best = 0 ;
		for (size_t i = 0; i < tree_.size(); i++) {
			const std::string &p = tree_[i].path ;
			bool prefix = p.empty() ? folder_.empty()
			              : (folder_ == p || folder_.compare(0, p.size() + 1, p + "/") == 0) ;
			if (prefix && p.size() + 1 > best) { best = p.size() + 1 ; treeSel_ = int(i) ; }
		}
	}
	// trk2als: la etiqueta del sonido que tiene esa pista (un kit: las carpetas)
	if (tagsOn_ && !forSave_ && cur.find('/') != std::string::npos) {
		int tg = InstrumentPresets::TagOf(cur) ;
		if (tg != tag_) setTag(tg) ;
	}
	if (folder_ != TAGV) return ;   // (en la etiqueta: el que tiene la pista, elegido)
	for (size_t i = 0; i < entries_.size(); i++)
		if (entries_[i].kind == K_PRESET && full(entries_[i].name) == cur) selected_ = (int)i ;
	if (selected_ >= listRows()) top_ = selected_ - listRows() + 1 ;
}

SampleInstrument *PresetDialog::curInstr() {
	if (!viewData_ || !viewData_->project_) return 0 ;
	I_Instrument *in = viewData_->project_->GetInstrumentBank()->GetInstrument(viewData_->currentInstrument_) ;
	return in && in->GetType() == IT_SAMPLE ? (SampleInstrument *)in : 0 ;
}

// otra etiqueta: -1 = "all" (las carpetas de siempre)
void PresetDialog::setTag(int t) {
	stopPreview() ;
	if (forSave_) {   // al guardar: la etiqueta del sonido
		tag_ = t < 0 ? 0 : t ;
		SampleInstrument *si = curInstr() ;
		if (si) si->FindVariable(SIP_S_TAG)->SetInt(tag_) ;
		return ;
	}
	if (tag_ < 0 && folder_ != TAGV) allFolder_ = folder_ ;
	tag_ = t ;
	if (t >= 0) folder_ = TAGV ;
	else {
		folder_ = allFolder_ ;
		buildTree() ;
	}
	load() ;
	// el que tiene la pista, elegido
	std::string cur = launcher_ ? launcher_->LaunchCurrent() : std::string() ;
	for (size_t i = 0; i < entries_.size(); i++)
		if (entries_[i].kind == K_PRESET && !cur.empty() && full(entries_[i].name) == cur) selected_ = (int)i ;
	if (selected_ >= listRows()) top_ = selected_ - listRows() + 1 ;
}

// la última carpeta de la samplelib (aparte de la de los presets)
static std::string &pickLast() {
	static std::string last ;
	return last ;
}

int PresetDialog::pickWhat() {
	using namespace InstrumentPresets ;
	return pick_ == PICK_SF2 ? LIB_SF2 : pick_ == PICK_ANY ? (LIB_WAV | LIB_SF2) : LIB_WAV ;
}

void PresetDialog::SetPick(int mode, int toInstr, int current) {
	pick_ = mode ;
	pickInstr_ = toInstr ;
	pickCurrent_.clear() ;
	tagsOn_ = false ;   // (la samplelib: archivos, sin etiquetas)
	tag_ = -1 ;
	// el archivo que tiene ahora, si viene de la samplelib: palomita y flechas
	SamplePool *pool = SamplePool::GetInstance() ;
	if (current >= 0 && current < pool->GetNameListSize()) {
		std::string src = pool->SourcePath(current) ;
		std::string lib = InstrumentPresets::LibPath(InstrumentPresets::LibFolder()).GetPath() ;
		if (src.size() > lib.size() && src.compare(0, lib.size() + 1, lib + "/") == 0)
			pickCurrent_ = InstrumentPresets::LibFolder() + src.substr(lib.size()) ;
	}
	folder_ = pickLast() ;
	if (!InstrumentPresets::IsLib(folder_) || !InstrumentPresets::LibPath(folder_).Exists())
		folder_ = InstrumentPresets::LibFolder() ;
	if (!pickCurrent_.empty())   // se abre donde está lo que tiene
		folder_ = pickCurrent_.substr(0, pickCurrent_.rfind('/')) ;
	load() ;
	if (entries_.empty() && folder_ != InstrumentPresets::LibFolder()) {   // ya no hay nada ahí
		folder_ = InstrumentPresets::LibFolder() ;
		load() ;
	}
	buildTree() ;
	for (size_t i = 0; i < entries_.size(); i++)
		if (entries_[i].kind == K_PRESET && full(entries_[i].name) == pickCurrent_) selected_ = int(i) ;
	if (selected_ >= listRows()) top_ = selected_ - listRows() + 1 ;
	col_ = entries_.empty() ? 0 : 1 ;
}

PresetDialog::~PresetDialog() {
	stopPreview() ;
}

// trk2als: un .sf2 con varios sonidos se abre como una carpeta: adentro, uno
// por renglón ("012 Marimba": el número es su lugar en el archivo)
static bool isSf2Name(const std::string &n) {
	if (n.size() < 5) return false ;
	std::string e = n.substr(n.size() - 4) ;
	for (size_t i = 0; i < e.size(); i++) e[i] = tolower(e[i]) ;
	return e == ".sf2" ;
}
// "Librería/x/banco.sf2/012 Marimba" -> el archivo y el número; false si no es de esos
static bool splitSf2(const std::string &full, std::string &file, int &idx) {
	size_t p = full.rfind('/') ;
	if (p == std::string::npos) return false ;
	file = full.substr(0, p) ;
	if (!isSf2Name(file)) return false ;
	idx = atoi(full.c_str() + p + 1) ;
	return true ;
}

std::string PresetDialog::full(const std::string &n) {
	if (folder_ == FAV || folder_ == CUS || folder_ == TAGV || folder_ == EMBV) return n ;   // en Favoritos (y en una etiqueta) cada uno trae su carpeta
	return folder_.empty() ? n : folder_ + "/" + n ;
}

bool PresetDialog::folderOk(const std::string &f) {
	return kind_ < 0 || forSave_ || InstrumentPresets::FolderHas(f, kind_) ;
}

static int depthOf(const std::string &f) {
	if (f.empty()) return 0 ;
	int d = 1 ;
	for (size_t i = 0; i < f.size(); i++) if (f[i] == '/') d++ ;
	return d ;
}

// la columna de carpetas: las de arriba, y abierta la que tiene la carpeta
// actual (con sus subcarpetas)
// trk2als: listar carpetas y leer los presets de la tarjeta es lento (cientos
// de ms en una carpeta con muchos): mientras, el mezclador no debe esperar al
// candado que tiene la interfaz al atender el botón (se oía un corte)
struct MixerYield {
	int depth ;
	MixerYield() : depth(MixerService::GetInstance()->ReleaseAll()) {}
	~MixerYield() { MixerService::GetInstance()->Reacquire(depth) ; }
} ;

void PresetDialog::buildTree() {
	MixerYield yieldMixer ;
	tree_.clear() ;
	if (pick_) {   // trk2als: la samplelib: su raíz y sus carpetas de arriba
		Node n ;
		std::string lf = InstrumentPresets::LibFolder() ;
		n.path = lf ; n.label = "Librería" ; n.depth = 0 ;
		tree_.push_back(n) ;
		std::vector<std::string> folders, files ;
		InstrumentPresets::ListLib(lf, folders, files, pickWhat()) ;
		for (size_t i = 0; i < folders.size(); i++) {
			if (!InstrumentPresets::CountLib(lf + "/" + folders[i], pickWhat())) continue ;
			n.path = lf + "/" + folders[i] ; n.label = folders[i] ; n.depth = 0 ;
			tree_.push_back(n) ;
		}
		treeSel_ = 0 ;
		size_t best = 0 ;
		for (size_t i = 0; i < tree_.size(); i++) {
			const std::string &p = tree_[i].path ;
			bool prefix = folder_ == p || folder_.compare(0, p.size() + 1, p + "/") == 0 ;
			if (prefix && p.size() + 1 > best) { best = p.size() + 1 ; treeSel_ = int(i) ; }
		}
		return ;
	}
	std::vector<std::string> folders, presets ;
	InstrumentPresets::ListFolder("", folders, presets) ;
	std::string topSel = folder_.substr(0, folder_.find('/')) ;
	Node n ;
	bool locked = forSave_ && kind_ >= 0 ;   // guardar: solo su categoría
	if (!presets.empty() && !forSave_) {   // presets sueltos en la raíz
		n.path = "" ; n.label = "Sueltos" ; n.depth = 0 ;
		tree_.push_back(n) ;
	}
	for (size_t i = 0; i < folders.size(); i++) {
		if (!folderOk(folders[i])) continue ;
		if (locked && folders[i] != InstrumentPresets::KindFolder(kind_)) continue ;
		if (folders[i] == InstrumentPresets::UserFolder()) continue ;   // trk2als: (al final, después de Favoritos)
		n.path = folders[i] ; n.label = folders[i] ; n.depth = 0 ;
		tree_.push_back(n) ;   // trk2als: solo las categorías; lo de adentro, a la derecha
	}
	// trk2als: Samples siempre que haya samplelib (aunque no haya presets de
	// sample): ahí están "Sample vacío" y la Librería
	const char *sf = InstrumentPresets::KindFolder(InstrumentPresets::PK_SAMPLE) ;
	if (!forSave_ && (kind_ < 0 || kind_ == InstrumentPresets::PK_SAMPLE) &&
	    std::find(folders.begin(), folders.end(), std::string(sf)) == folders.end() &&
	    InstrumentPresets::LibExists()) {
		n.path = sf ; n.label = sf ; n.depth = 0 ;
		tree_.push_back(n) ;
	}
	// trk2als: Sintes siempre (ahí está el sinte vacío, aunque no haya presets)
	const char *yf = InstrumentPresets::KindFolder(InstrumentPresets::PK_SYNTH) ;
	if ((kind_ < 0 || kind_ == InstrumentPresets::PK_SYNTH) &&
	    std::find(folders.begin(), folders.end(), std::string(yf)) == folders.end()) {
		n.path = yf ; n.label = yf ; n.depth = 0 ;
		tree_.push_back(n) ;
	}
	// trk2als: Favoritos, al fondo (siempre: ahí se explica cómo se llena)
	if (!forSave_) {
		n.path = FAV ; n.label = "Favoritos" ; n.depth = 0 ;
		tree_.push_back(n) ;
	}
	// trk2als: User, lo tuyo (todo lo de adentro se gestiona)
	if (std::find(folders.begin(), folders.end(), std::string(InstrumentPresets::UserFolder())) != folders.end() &&
	    folderOk(InstrumentPresets::UserFolder())) {
		n.path = InstrumentPresets::UserFolder() ; n.label = n.path ; n.depth = 0 ;
		tree_.push_back(n) ;
	}
	// el elegido: la carpeta actual o su antepasado más cercano en el árbol
	treeSel_ = 0 ;
	size_t best = 0 ;
	for (size_t i = 0; i < tree_.size(); i++) {
		const std::string &p = tree_[i].path ;
		bool prefix = p.empty() ? folder_.empty()
		              : (folder_ == p || folder_.compare(0, p.size() + 1, p + "/") == 0) ;
		if (prefix && p.size() + 1 > best) { best = p.size() + 1 ; treeSel_ = int(i) ; }
	}
}

void PresetDialog::load() {
	MixerYield yieldMixer ;
	// trk2als: la carpeta ya no está (se movió a User, se renombró, se borró):
	// a donde se fue; si no, la de arriba que sí exista
	if (!folder_.empty() && folder_[0] != '*' && !InstrumentPresets::IsLib(folder_) && !InstrumentPresets::FolderExists(folder_)) {
		std::string nk = InstrumentPresets::Redirect("root:presets/" + folder_) ;
		std::string to = nk.substr(std::string("root:presets/").size()) ;
		if (to != folder_ && InstrumentPresets::FolderExists(to)) folder_ = to ;
		while (!folder_.empty() && !InstrumentPresets::FolderExists(folder_)) {
			size_t sl = folder_.rfind('/') ;
			folder_ = sl == std::string::npos ? std::string() : folder_.substr(0, sl) ;
		}
	}
	std::vector<std::string> folders, presets ;
	entries_.clear() ;
	Entry e ;
	e.ptype = -1 ; e.zones = 0 ;
	if (folder_ == TAGV) {   // trk2als: todos los de la etiqueta, de cualquier carpeta
		std::vector<std::string> names ;
		InstrumentPresets::ListByTag(tag_, kind_, names) ;
		for (size_t i = 0; i < names.size(); i++) {
			InstrumentPresets::Info info ;
			if (!InstrumentPresets::Describe(names[i], info)) continue ;
			e.kind = K_PRESET ;
			e.name = names[i] ;
			e.ptype = info.kind ;
			e.zones = info.zones ;
			entries_.push_back(e) ;
		}
		selected_ = 0 ;
		top_ = 0 ;
		return ;
	}
	if (folder_ == CUS) {   // trk2als: los custom (los que guardó el usuario)
		std::vector<std::string> c ;
		if (!pick_) customIn("", kind_, c) ;
		for (size_t i = 0; i < c.size(); i++) {
			InstrumentPresets::Info info ;
			if (!InstrumentPresets::Describe(c[i], info)) continue ;
			e.kind = K_PRESET ;
			e.name = c[i] ;
			e.ptype = info.kind ;
			e.zones = info.zones ;
			entries_.push_back(e) ;
		}
		selected_ = 0 ;
		top_ = 0 ;
		return ;
	}
	if (folder_ == FAV) {   // los favoritos que todavía existen (y son del tipo que se busca)
		std::vector<std::string> &f = favs() ;
		for (size_t i = 0; i < f.size(); i++) {
			if (InstrumentPresets::IsLib(f[i])) {   // trk2als: un archivo de la samplelib (solo al elegir samples)
				if (!pick_) continue ;
				bool sf2 = isSf2Name(f[i]) ;
				if (pick_ == PICK_SF2 && !sf2) continue ;
				if ((pick_ == PICK_WAV || pick_ == PICK_LOOP) && sf2) continue ;
				if (!InstrumentPresets::LibPath(f[i]).Exists()) continue ;
				e.kind = K_PRESET ;
				e.name = f[i] ;
				e.ptype = sf2 ? InstrumentPresets::PK_MULTI : InstrumentPresets::PK_SAMPLE ;
				e.zones = 0 ;
				entries_.push_back(e) ;
				continue ;
			}
			if (pick_) continue ;   // (al elegir samples: solo samples)
			InstrumentPresets::Info info ;
			if (!InstrumentPresets::Describe(f[i], info)) continue ;
			if (kind_ >= 0 && info.kind != kind_) continue ;
			e.kind = K_PRESET ;
			e.name = f[i] ;
			e.ptype = info.kind ;
			e.zones = info.zones ;
			entries_.push_back(e) ;
		}
		selected_ = 0 ;
		top_ = 0 ;
		return ;
	}
	if (InstrumentPresets::IsLib(folder_) && isSf2Name(folder_)) {   // dentro de un .sf2: sus sonidos
		SF2File sf ;
		if (sf.Open(InstrumentPresets::LibPath(folder_).GetPath().c_str())) {
			const std::vector<SF2Preset> &ps = sf.Presets() ;
			for (size_t i = 0; i < ps.size(); i++) {
				char b[80] ;
				snprintf(b, sizeof(b), "%03d %s", int(i), ps[i].name.c_str()) ;
				e.kind = K_PRESET ;
				e.name = b ;
				e.ptype = InstrumentPresets::PK_MULTI ;
				e.zones = 0 ;
				entries_.push_back(e) ;
			}
		}
		selected_ = 0 ;
		top_ = 0 ;
		return ;
	}
	if (InstrumentPresets::IsLib(folder_)) {   // trk2als: dentro de la samplelib
		int what = pick_ ? pickWhat() : (int)InstrumentPresets::LIB_WAV ;
		InstrumentPresets::ListLib(folder_, folders, presets, what) ;
		for (size_t i = 0; i < folders.size(); i++) {
			e.kind = K_FOLDER ;
			e.name = folders[i] + "/" ;
			e.zones = InstrumentPresets::CountLib(full(folders[i]), what) ;
			if (e.zones) entries_.push_back(e) ;   // carpetas sin .wav: no estorban
		}
		for (size_t i = 0; i < presets.size(); i++) {   // cada .wav: como un preset de sample
			e.kind = K_PRESET ;
			e.name = presets[i] ;
			std::string low = presets[i] ;
			for (size_t k = 0; k < low.size(); k++) low[k] = tolower(low[k]) ;
			bool sf2 = low.size() > 4 && low.compare(low.size() - 4, 4, ".sf2") == 0 ;
			e.ptype = sf2 ? InstrumentPresets::PK_MULTI : InstrumentPresets::PK_SAMPLE ;
			e.zones = 0 ;
			if (sf2 && pick_) {   // un banco (varios sonidos): se entra como a una carpeta
				SF2File sf ;
				if (sf.Open(InstrumentPresets::LibPath(full(presets[i])).GetPath().c_str()) && sf.Presets().size() > 1) {
					e.kind = K_FOLDER ;
					e.name = presets[i] + "/" ;
					e.zones = int(sf.Presets().size()) ;
				}
			}
			entries_.push_back(e) ;
		}
		selected_ = 0 ;
		top_ = 0 ;
		return ;
	}
	InstrumentPresets::ListFolder(folder_, folders, presets) ;
	if (forSave_) {
		e.kind = K_HERE ;
		e.name = "[guardar aquí]" ;
		entries_.push_back(e) ;
		if (!folder_.empty()) {
			e.kind = K_NEWDIR ;
			e.name = "Nueva carpeta" ;
			entries_.push_back(e) ;
		}
	}
	// trk2als: la opción vacía de la categoría (Kits, Multicapa, Samples)
	if (emptyOptions_ && !forSave_ && depthOf(folder_) == 1) {
		std::string cat = folder_.substr(0, folder_.find('/')) ;
		int code = 0 ;
		if (cat == InstrumentPresets::KindFolder(InstrumentPresets::PK_KIT)) code = PD_EMPTY_KIT ;
		else if (cat == InstrumentPresets::KindFolder(InstrumentPresets::PK_MULTI)) code = PD_IMPORT_SF2 ;
		else if (cat == InstrumentPresets::KindFolder(InstrumentPresets::PK_SAMPLE)) code = PD_EMPTY_SAMPLE ;
		else if (cat == InstrumentPresets::KindFolder(InstrumentPresets::PK_SYNTH)) code = PD_EMPTY_SYNTH ;
		if (code) {
			e.kind = K_EMPTY ;
			e.zones = code ;
			e.name = code == PD_EMPTY_KIT ? "Kit vacío" : code == PD_IMPORT_SF2 ? "Importar .sf2" :
			         code == PD_EMPTY_SYNTH ? "Sinte vacío" : "Sample vacío" ;
			entries_.push_back(e) ;
		}
	}
	// trk2als: en Samples, la samplelib: cualquier .wav como instrumento
	if (!forSave_ && (kind_ < 0 || kind_ == InstrumentPresets::PK_SAMPLE) &&
	    folder_ == InstrumentPresets::KindFolder(InstrumentPresets::PK_SAMPLE) && InstrumentPresets::LibExists()) {
		e.kind = K_FOLDER ;
		std::string lf = InstrumentPresets::LibFolder() ;
		e.name = lf.substr(lf.find('/') + 1) + "/" ;
		e.zones = InstrumentPresets::CountLib(lf) ;
		entries_.push_back(e) ;
		e.zones = 0 ;
	}
	// trk2als: en la raíz, las categorías como carpetas (ya no hay columna a la izquierda)
	if (false && folder_.empty() && !forSave_) {   // trk2als: (ya no: las categorías están otra vez a la izquierda)
		if (tree_.empty()) buildTree() ;
		for (size_t i = 0; i < tree_.size(); i++) {
			const Node &nd = tree_[i] ;
			if (nd.depth != 0 || nd.path.empty() || nd.path[0] == '*') continue ;
			e.kind = K_FOLDER ;
			e.name = nd.path + "/" ;
			e.zones = countSounds(nd.path) ;
			entries_.push_back(e) ;
			e.zones = 0 ;
		}
	}
	// trk2als: en una categoría (Kits, Sintes...): lo tuyo de ese tipo, en User
	if (!forSave_ && !pick_ && depthOf(folder_) == 1 && folderKind(folder_) >= 0) {
		std::string mine = std::string(InstrumentPresets::UserFolder()) + "/" + folder_ ;
		if (InstrumentPresets::FolderExists(mine) && folderOk(mine)) {
			e.kind = K_FOLDER ;
			e.name = std::string(InstrumentPresets::UserFolder()) + "/" ;
			e.zones = countSounds(mine) ;
			entries_.push_back(e) ;
			e.zones = 0 ;
		}
	}
	// las subcategorías (en la raíz, las categorías están a la izquierda)
	if (depthOf(folder_) >= 1) {
		for (size_t i = 0; i < folders.size(); i++) {
			if (!folderOk(full(folders[i]))) continue ;
			e.kind = K_FOLDER ;
			e.name = folders[i] + "/" ;
			e.zones = countSounds(full(folders[i])) ;   // cuántos sonidos tiene
			entries_.push_back(e) ;
			e.zones = 0 ;
		}
	}
	if (!forSave_) {
		for (size_t i = 0; i < presets.size(); i++) {
			InstrumentPresets::Info info ;
			InstrumentPresets::Describe(full(presets[i]), info) ;
			if (kind_ >= 0 && info.kind != kind_) continue ;
			e.kind = K_PRESET ;
			e.name = presets[i] ;
			e.ptype = info.kind ;
			e.zones = info.zones ;
			entries_.push_back(e) ;
		}
	}
	selected_ = 0 ;
	top_ = 0 ;
}

// el nombre corto de un sonido (sin carpeta ni .wav)
static std::string SoundLauncherShort(const std::string &n) {
	std::string leaf = n.substr(n.rfind('/') == std::string::npos ? 0 : n.rfind('/') + 1) ;
	if (leaf.size() > 4 && (leaf.compare(leaf.size() - 4, 4, ".wav") == 0 || leaf.compare(leaf.size() - 4, 4, ".WAV") == 0))
		leaf = leaf.substr(0, leaf.size() - 4) ;
	return leaf ;
}

// trk2als: el sonido que ya tiene la pista: palomita (y en sus carpetas)
bool PresetDialog::isCurrent(const Entry &e) {
	if (pick_) return e.kind == K_PRESET && !pickCurrent_.empty() && full(e.name) == pickCurrent_ ;
	if (!launcher_ || e.kind != K_PRESET) return false ;
	std::string cur = launcher_->LaunchCurrent() ;
	if (cur.empty()) return false ;
	if (cur.find('/') == std::string::npos) return cur == e.name ;
	return cur == full(e.name) ;
}

bool PresetDialog::holdsCurrent(const std::string &folder) {
	if (folder.empty() || (!launcher_ && !pick_)) return false ;
	std::string cur = pick_ ? pickCurrent_ : launcher_->LaunchCurrent() ;
	return cur.size() > folder.size() && cur.compare(0, folder.size(), folder) == 0 && cur[folder.size()] == '/' ;
}

static void NewFolderCallback(View &v, ModalView &dialog) {
	if (dialog.GetReturnCode() > 0)
		((PresetDialog &)v).OnNewFolder(((NewProjectDialog &)dialog).GetName()) ;
}

void PresetDialog::OnNewFolder(const std::string &name) {
	if (name.empty()) return ;
	Path p(std::string("root:presets/") + full(name)) ;
	if (!p.Exists()) FileSystem::GetInstance()->MakeDir(p.GetPath().c_str()) ;
	folder_ = full(name) ;
	load() ;
	selected_ = 0 ;   // "Guardar aquí"
	isDirty_ = true ;
}

// cuántos sonidos hay en una carpeta (con lo de sus subcarpetas)
int PresetDialog::countSounds(const std::string &f) {
	std::vector<std::string> folders, presets ;
	InstrumentPresets::ListFolder(f, folders, presets) ;
	int n = 0 ;
	for (size_t i = 0; i < presets.size(); i++)
		if (kind_ < 0 || InstrumentPresets::KindOf(f + "/" + presets[i]) == kind_) n++ ;
	for (size_t i = 0; i < folders.size(); i++) n += countSounds(f + "/" + folders[i]) ;
	return n ;
}

// trk2als: atrás (← o B): a la carpeta de arriba, o a las categorías
void PresetDialog::goBack() {
	stopPreview() ;
	if (folder_ == TAGV) { col_ = 2 ; return ; }   // (en una etiqueta: arriba, a las etiquetas)
	if (depthOf(folder_) >= 2 && !(pick_ && folder_ == InstrumentPresets::LibFolder())) {
		size_t slash = folder_.find_last_of('/') ;
		std::string child = folder_.substr(slash + 1) + "/" ;
		folder_ = folder_.substr(0, slash) ;
		load() ;
		for (size_t i = 0; i < entries_.size(); i++)
			if (entries_[i].kind == K_FOLDER && entries_[i].name == child) selected_ = int(i) ;
		return ;
	}
	// trk2als: de una categoría (Kits, Sintes...), B sube a la raíz, donde
	// están todas; de la raíz, B sale del navegador
	if (false && !forSave_ && !pick_ && depthOf(folder_) == 1 && folder_[0] != '*') {   // (ya no: B va a la columna)
		std::string child = folder_ + "/" ;
		folder_ = "" ;
		load() ;
		for (size_t i = 0; i < entries_.size(); i++)
			if (entries_[i].kind == K_FOLDER && entries_[i].name == child) selected_ = int(i) ;
		if (selected_ >= listRows()) top_ = selected_ - listRows() + 1 ;
		return ;
	}
	if (false && !forSave_) {   // trk2als: (ya no: de la lista, B va a la columna; de la columna, B sale)
		if (pick_) pickLast() = folder_ ; else InstrumentPresets::LastFolder() = folder_ ;
		EndModal(launcher_ ? PD_CLOSED : 0) ;
		return ;
	}
	col_ = 0 ;
}

// --- la muestra ------------------------------------------------------------

void PresetDialog::schedulePreview() {
	stopPreview() ;
	if (forSave_ || col_ != 1 || entries_.empty() || !previewEnabled()) return ;
	// trk2als: la pre-escucha la decide X (también con la música andando:
	// los kits suenan a tempo y en fase; en un jam conviene apagarla)
	if (entries_[selected_].kind != K_PRESET) return ;
	previewAt_ = SDL_GetTicks() + PREVIEW_WAIT ;
#ifdef SDL2
	SDL_AddTimer(PREVIEW_WAIT + 20, previewWake, 0) ;
#endif
}

void PresetDialog::stopPreview() {
	previewAt_ = 0 ;
	SampleFilePreviewCancel() ;   // trk2als: la prueba en complex que se estiraba ya no
	if (inClip_) {
		inClip_ = false ;
		if (launcher_) launcher_->LaunchPreviewStop() ;
		playing_.clear() ;
	}
	if (!playing_.empty()) {
		Player::GetInstance()->StopStreaming() ;
		playing_.clear() ;
	}
}

static const unsigned long B_HOLD = 450 ;   // ms con B apretado: cierra (al soltar)

static bool bLong(unsigned long at) { return at && SDL_GetTicks() - at >= B_HOLD ; }

bool PresetDialog::Tick() {
	if (marqLen_ > marqRoom_ && marqRoom_ > 0 && marqueeOffset(marqLen_) != marqShown_) {
		isDirty_ = true ;   // la marquesina avanza
		return true ;
	}
	if (!bHint_ && bLong(bAt_)) {   // ya cuenta como largo: se avisa
		bHint_ = true ;
		isDirty_ = true ;
		return true ;
	}
	if (previewAt_ && SDL_GetTicks() >= previewAt_) {
		previewAt_ = 0 ;
		startPreview() ;
		return true ;
	}
	if (SampleFilePreviewTick()) return true ;   // trk2als: la prueba en complex ya está
	if (pick_ == PICK_LOOP && WarpDisk::Generation() != diskGen_) {   // se preparó algo: el puntito
		diskGen_ = WarpDisk::Generation() ;
		isDirty_ = true ;
		return true ;
	}
	return false ;
}

static void put16(std::ofstream &f, int v) { f.put(char(v & 255)) ; f.put(char((v >> 8) & 255)) ; }
static void put32(std::ofstream &f, long v) { put16(f, int(v & 0xFFFF)) ; put16(f, int((v >> 16) & 0xFFFF)) ; }

static bool hasWord(const std::string &name, const char *const *words) {
	std::string low(name) ;
	for (size_t i = 0; i < low.size(); i++) low[i] = tolower(low[i]) ;
	for (int i = 0; words[i]; i++) if (low.find(words[i]) != std::string::npos) return true ;
	return false ;
}

// trk2als: la pre-escucha a tempo: golpes sueltos, no un beat (que no
// enganche): "un baterista probando su batería"
struct Hit {
	std::string file ;
	double at ;       // en tiempos (negras) desde el inicio
	double pitch ;    // 1 = su altura; 2 = una octava arriba
} ;

static bool renderHits(const std::vector<Hit> &hits, int beats, int tempo, const std::string &out, bool exact) {
	const int SR = 44100 ;
	if (tempo < 20) tempo = 120 ;
	double beatF = SR * 60.0 / tempo ;
	long len = long(beatF * beats) + (exact ? 0 : SR / 2) ;   // en loop con la música: justo
	std::vector<int> mix(len * 2, 0) ;
	for (size_t h = 0; h < hits.size(); h++) {
		WavFile *w = WavFile::Open(hits[h].file.c_str()) ;
		if (!w) continue ;
		long n = w->GetSize(-1) ;
		int ch = w->GetChannelCount(-1), sr = w->GetSampleRate(-1) ;
		if (n <= 0 || sr <= 0 || !w->GetBuffer(0, n)) { delete w ; continue ; }
		short *src = (short *)w->GetSampleBuffer(-1) ;
		double rate = double(sr) / SR * hits[h].pitch ;   // cuadros del archivo por cuadro de salida
		long outN = long(double(n) / rate) ;
		long maxN = long(beatF * 0.95) ;   // cada golpe dura a lo más un tiempo
		if (outN > maxN) outN = maxN ;
		long at = long(hits[h].at * beatF) ;
		for (long i = 0; i < outN && at + i < len; i++) {
			long j = long(i * rate) ;
			if (j >= n) break ;
			int l = src[j * ch], r = src[j * ch + (ch > 1 ? 1 : 0)] ;
			long left = outN - i ;   // sin click al recortar
			if (left < 256) { l = int(l * left / 256) ; r = int(r * left / 256) ; }
			mix[(at + i) * 2] += l ;
			mix[(at + i) * 2 + 1] += r ;
		}
		delete w ;
	}
	std::ofstream f(out.c_str(), std::ios::binary) ;
	if (!f) return false ;
	long bytes = len * 4 ;
	f.write("RIFF", 4) ; put32(f, 36 + bytes) ; f.write("WAVEfmt ", 8) ;
	put32(f, 16) ; put16(f, 1) ; put16(f, 2) ; put32(f, SR) ; put32(f, SR * 4) ;
	put16(f, 4) ; put16(f, 16) ; f.write("data", 4) ; put32(f, bytes) ;
	for (long i = 0; i < len * 2; i++) {
		int v = mix[i] * 3 / 4 ;
		if (v > 32767) v = 32767 ;
		if (v < -32768) v = -32768 ;
		put16(f, v) ;
	}
	return true ;
}

// trk2als: un sinte no trae sample: sus notas (las mismas: 0, +7, +12, +7),
// hechas aquí con su motor y sus macros, cada una sostenida 3/4 de tiempo
static bool renderSynthNotes(const InstrumentPresets::Info &info, int beats, int tempo, const std::string &out, bool exact) {
	const int SR = 44100 ;
	if (tempo < 20) tempo = 120 ;
	double beatF = SR * 60.0 / tempo ;
	long len = long(beatF * beats) + (exact ? 0 : SR / 2) ;
	std::vector<short> mono(len, 0) ;
	PlaitsVoice v ;
	v.SetDxPatch(info.synthPatch) ;
	v.SetDxDetune(info.synthDet * 0.5f) ;
	static const int steps[4] = {0, 7, 12, 7} ;
	const int BLK = 256 ;
	for (int b = 0; b < beats; b++) {
		long at = long(b * beatF), end = long((b + 1) * beatF) ;
		if (end > len) end = len ;
		long gateOff = at + long(beatF * 0.75) ;
		long fade = info.synthEng == 16 ? long(beatF * 0.25) : long(beatF * 0.2) ;   // (el dx suelta con su propia cola: hasta el siguiente)
		v.Trigger() ;
		float note = 60.0f + steps[b % 4] + info.transpose ;
		for (long i = at; i < end; i += BLK) {
			int n = int(end - i < BLK ? end - i : BLK) ;
			v.SetGate(i < gateOff) ;
			v.Render(note, info.synthEng, info.synthHarm / 100.0f, info.synthTimb / 100.0f, info.synthMorph / 100.0f,
			         &mono[i], n, 1) ;
		}
		// sin envolvente propia (los que no son dx): se apaga al soltar, sin click
		for (long i = gateOff; i < end; i++) {
			long k = i - gateOff ;
			mono[i] = k < fade ? short(int(mono[i]) * (fade - k) / fade) : 0 ;
		}
		for (long i = at; i < at + 88 && i < end; i++) mono[i] = short(int(mono[i]) * (i - at) / 88) ;   // entra sin click
	}
	std::ofstream f(out.c_str(), std::ios::binary) ;
	if (!f) return false ;
	long bytes = len * 4 ;
	f.write("RIFF", 4) ; put32(f, 36 + bytes) ; f.write("WAVEfmt ", 8) ;
	put32(f, 16) ; put16(f, 1) ; put16(f, 2) ; put32(f, SR) ; put32(f, SR * 4) ;
	put16(f, 4) ; put16(f, 16) ; f.write("data", 4) ; put32(f, bytes) ;
	for (long i = 0; i < len; i++) {
		int s = mono[i] * 3 / 4 ;
		put16(f, s) ; put16(f, s) ;
	}
	return true ;
}

// un kit: bombo, bombo, caja, caja | hat-hat, hat-hat, tom, platillo (2 compases)
static int kitHits(const InstrumentPresets::Info &info, std::vector<Hit> &hits) {
	static const char *const kicks[] = {"kick", "bd", "bombo", "kik", 0} ;
	static const char *const snares[] = {"snare", "sd", "caja", "clap", "rim", 0} ;
	static const char *const hats[] = {"hat", "hh", "shaker", "maraca", "guira", 0} ;
	static const char *const toms[] = {"tom", "conga", "bongo", "perc", 0} ;
	static const char *const cyms[] = {"crash", "cymbal", "ride", "splash", "china", 0} ;
	const char *const *lists[5] = {kicks, snares, hats, toms, cyms} ;
	int nz = (int)info.zoneFiles.size() ;
	if (nz == 0) return 0 ;
	int pick[5] = {-1, -1, -1, -1, -1} ;
	for (int k = 0; k < 5; k++)
		for (int i = 0; i < nz && pick[k] < 0; i++)
			if (hasWord(info.zoneFiles[i], lists[k])) pick[k] = i ;
	for (int k = 0; k < 5; k++) if (pick[k] < 0) pick[k] = k < nz ? k : nz - 1 ;   // los nombres no ayudan: los primeros pads
	// 0 bombo, 1 caja, 2 hat, 3 tom, 4 platillo; en tiempos
	static const struct { int piece ; double at ; } seq[] = {
		{0, 0}, {0, 1}, {1, 2}, {1, 3}, {2, 4}, {2, 4.5}, {2, 5}, {2, 5.5}, {3, 6}, {4, 7}} ;
	for (size_t i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
		Hit h ;
		h.file = info.dir + "/" + info.zoneFiles[pick[seq[i].piece]] ;
		h.at = seq[i].at ;
		h.pitch = 1 ;
		hits.push_back(h) ;
	}
	return 8 ;
}

// multicapa: una zona grave, una media y una aguda; un sample: su nota, una
// quinta y una octava. Negras sueltas en un compás (no es una melodía)
static int noteHits(const InstrumentPresets::Info &info, std::vector<Hit> &hits) {
	Hit h ;
	h.pitch = 1 ;
	int nz = (int)info.zoneFiles.size() ;
	if (nz > 0) {
		int z[4] = {0, nz / 2, nz - 1, nz / 2} ;
		for (int i = 0; i < 4; i++) { h.file = info.dir + "/" + info.zoneFiles[z[i]] ; h.at = i ; hits.push_back(h) ; }
		return 4 ;
	}
	if (info.sample.empty()) return 0 ;
	h.file = info.dir + "/" + info.sample ;
	static const double p[4] = {1.0, 1.4983, 2.0, 1.4983} ;   // 0, +7, +12, +7 semitonos
	for (int i = 0; i < 4; i++) { h.at = i ; h.pitch = p[i] ; hits.push_back(h) ; }
	return 4 ;
}

void PresetDialog::startPreview() {
	if (entries_.empty() || entries_[selected_].kind != K_PRESET) return ;
	if (pick_) {   // trk2als: el archivo (un loop, a tempo y en fase; un .sf2, su C3)
		std::string sfFile ;
		int sfIdx = 0 ;
		if (splitSf2(full(entries_[selected_].name), sfFile, sfIdx))   // un sonido de un banco
			SampleFilePreview(InstrumentPresets::LibPath(sfFile), viewData_, pickInstr_, false, sfIdx) ;
		else
		SampleFilePreview(InstrumentPresets::LibPath(full(entries_[selected_].name)), viewData_, pickInstr_,
		                  pick_ == PICK_LOOP) ;
		playing_ = entries_[selected_].name ;
		isDirty_ = true ;
		return ;
	}
	std::string name = full(entries_[selected_].name) ;
	// 0. si en la pista suena un clip MIDI: el clip con este sonido
	if (launcher_ && launcher_->LaunchPreview(name)) {
		inClip_ = true ;
		playing_ = entries_[selected_].name ;
		isDirty_ = true ;
		return ;
	}
	InstrumentPresets::Info info ;
	if (!InstrumentPresets::Describe(name, info)) return ;
	Player *player = Player::GetInstance() ;
	// 1. su muestra, si la trae
	Path own(info.dir + "/preview.wav") ;
	if (own.Exists()) {
		player->StartStreaming(own) ;
		playing_ = entries_[selected_].name ;
		isDirty_ = true ;
		return ;
	}
	// 2. la prueba de sonido a tempo: un kit, sus piezas una por una; una
	// multicapa o un sample, unas notas sueltas. Un .wav de la librería, tal cual
	if (!InstrumentPresets::IsLib(name)) {
		std::vector<Hit> hits ;
		bool synth = info.kind == InstrumentPresets::PK_SYNTH ;
		int beats = synth ? 4 : info.kind == InstrumentPresets::PK_KIT ? kitHits(info, hits) : noteHits(info, hits) ;
		Path tmp(previewTmp) ;
		int tempo = viewData_->project_ ? viewData_->project_->GetTempo() : 120 ;
		bool running = player->IsRunning() ;
		if (beats && (synth ? renderSynthNotes(info, beats, tempo, tmp.GetPath(), running)
		                    : renderHits(hits, beats, tempo, tmp.GetPath(), running))) {
			double delay = 0 ;
			long next = running ? player->NextBeat(delay) : -1 ;
			if (next >= 0) {   // con la música andando: a tempo, en fase y en loop
				player->StartStreaming(tmp, 1.0, delay, double(next % beats) / beats, true) ;
			} else
				player->StartStreaming(tmp) ;
			playing_ = entries_[selected_].name ;
			isDirty_ = true ;
		}
		return ;
	}
	// 3. un .wav de la librería: el archivo. Si es un loop (dice sus bpm o
	// vive en una carpeta de loops), como en la pista de audio: a tempo, en
	// fase con la canción y entrando en el siguiente tiempo (antes sonaba tal
	// cual, de inmediato y a su velocidad: cruzado con lo que suena)
	Path p(info.dir + "/" + info.sample) ;
	if (!p.Exists()) return ;
	std::string low = p.GetPath() ;
	for (size_t i = 0 ; i < low.size() ; i++) low[i] = char(tolower((unsigned char)low[i])) ;
	if (low.find("bpm") != std::string::npos || low.find("loop") != std::string::npos)
		SampleFilePreview(p, viewData_, viewData_->currentInstrument_, true) ;
	else
		player->StartStreaming(p) ;
	playing_ = entries_[selected_].name ;
	isDirty_ = true ;
}

// --- dibujo ----------------------------------------------------------------

void PresetDialog::DrawView() {
	if (SupportsShapes()) { drawShapes() ; if (!emb_) drawManage() ; }
	else drawGrid() ;
}

void PresetDialog::drawGrid() {
	GUITextProperties props ;
	char line[PD_WIDTH + 8] ;
	std::string title = forSave_ ? "Guardar en: " : (kind_ == InstrumentPresets::PK_KIT ? "Cambiar de kit: " : "Cargar preset: ") ;
	title += folder_.empty() ? "/" : folder_ ;
	if (title.size() > PD_WIDTH - 2) title = "..." + title.substr(title.size() - (PD_WIDTH - 5)) ;
	int n = (int)entries_.size() ;
	int rows = n < PD_ROWS ? (n ? n : 1) : PD_ROWS ;
	SetWindow(PD_WIDTH, rows + 4) ;
	SetColor(CD_NORMAL) ;
	DrawString(1, 0, title.c_str(), props) ;
	if (selected_ < top_) top_ = selected_ ;
	if (selected_ >= top_ + PD_ROWS) top_ = selected_ - PD_ROWS + 1 ;
	for (int i = 0; i < rows && top_ + i < n; i++) {
		int k = top_ + i ;
		snprintf(line, sizeof(line), " %-*s", PD_WIDTH - 1, entries_[k].name.c_str()) ;
		line[PD_WIDTH] = 0 ;
		props.invert_ = (k == selected_) ;
		SetColor(k == selected_ ? CD_HILITE2 : (entries_[k].kind == K_PRESET ? CD_NORMAL : CD_HILITE1)) ;
		DrawString(0, 2 + i, line, props) ;
	}
	props.invert_ = false ;
	SetColor(CD_NORMAL) ;
	DrawString(1, rows + 3, "A: elegir   B: cancelar", props) ;
}

static GUIColor kindColor(int kind, bool dark) {
	// el tema puede darlos con ICONCOLORS="sample,kit,multicapa" (el oscuro sale solo)
	GUIColor t(0, 0, 0) ;
	int ti = kind == InstrumentPresets::PK_KIT ? 1 : kind == InstrumentPresets::PK_MULTI ? 2 : kind == InstrumentPresets::PK_SYNTH ? 3 : 0 ;
	if (View::ThemeColor("ICONCOLORS", t, ti))
		return dark ? GUIColor(t._r * 3 / 4, t._g * 3 / 4, t._b * 3 / 4) : t ;
	switch (kind) {
	case InstrumentPresets::PK_KIT: return dark ? GUIColor(0xB9, 0x77, 0x2F) : GUIColor(0xE8, 0xB8, 0x6D) ;
	case InstrumentPresets::PK_MULTI: return dark ? GUIColor(0x3D, 0x9C, 0x8C) : GUIColor(0x7F, 0xD1, 0xC2) ;
	case InstrumentPresets::PK_SYNTH: return dark ? GUIColor(0x5A, 0x63, 0xB8) : GUIColor(0x9A, 0xA6, 0xF2) ;
	default: return dark ? GUIColor(0xB0, 0x4F, 0x7C) : GUIColor(0xE5, 0x8F, 0xB4) ;
	}
}

// el tipo que hay en una carpeta de arriba (para su cuadrito)
static int folderKind(const std::string &f) {
	if (f == InstrumentPresets::KindFolder(InstrumentPresets::PK_KIT)) return InstrumentPresets::PK_KIT ;
	if (f == InstrumentPresets::KindFolder(InstrumentPresets::PK_MULTI)) return InstrumentPresets::PK_MULTI ;
	if (f == InstrumentPresets::KindFolder(InstrumentPresets::PK_SAMPLE)) return InstrumentPresets::PK_SAMPLE ;
	if (f == InstrumentPresets::KindFolder(InstrumentPresets::PK_SYNTH)) return InstrumentPresets::PK_SYNTH ;
	return -1 ;
}

static int catKind(const std::string &path) {
	std::string p = path ;
	if (InstrumentPresets::IsUser(p)) p = p.size() > 5 ? p.substr(5) : std::string() ;
	return folderKind(p.substr(0, p.find('/'))) ;
}

// trk2als: una estrellita de 15 x 15 (favoritos)
void PresetDialog::drawStar(int x, int y, GUIColor c) {
	static const char *rows[15] = {
		".......#.......",
		".......#.......",
		"......###......",
		"......###......",
		".....#####.....",
		"###############",
		".#############.",
		"...#########...",
		"....#######....",
		"....#######....",
		"...#########...",
		"...####.####...",
		"..####...####..",
		"..###.....###..",
		".##.........##.",
	} ;
	for (int r = 0; r < 15; r++) {
		int c0 = -1 ;
		for (int k = 0; k <= 15; k++) {
			bool on = k < 15 && rows[r][k] == '#' ;
			if (on && c0 < 0) c0 = k ;
			if (!on && c0 >= 0) { FillRect(x + c0, y + r, k - c0, 1, c) ; c0 = -1 ; }
		}
	}
}

// trk2als: una palomita en un circulito (el sonido que tiene la pista)
void PresetDialog::checkBadge(int bx, int by, GUIColor fg, GUIColor bg) {
	FillRect(bx - 2, by - 2, 19, 19, bg, 9) ;
	FillRect(bx, by, 15, 15, fg, 7) ;
	for (int k = 0; k < 3; k++) FillRect(bx + 3 + k, by + 7 + k, 2, 2, bg) ;
	for (int k = 0; k < 6; k++) FillRect(bx + 5 + k, by + 9 - k, 2, 2, bg) ;
}

// trk2als: la fila de etiquetas (all y las 8; al guardar, sin all). No caben
// todas con la letra grande: se ven las que caben alrededor de la elegida
void PresetDialog::drawTags(int y, GUIColor fg, GUIColor bg, GUIColor acc, GUIColor dim) {
	int x0 = 24, xr = 616 ;
	if (forSave_) { DrawText(x0, y + 7, "con:", dim, 1) ; x0 += 16 * 5 ; }
	int first = forSave_ ? 0 : -1, last = InstrumentPresets::TAG_COUNT - 1 ;
	const int gap = 6 ;
	// desde cuál se dibuja: la elegida, y hacia atrás mientras quepa con las de después
	int sel = tag_ < first ? first : tag_ ;
	int from = sel, used = 0 ;
	for (int t = sel; t <= last; t++) used += 16 * (int)strlen(t < 0 ? "all" : InstrumentPresets::TagName(t)) + 16 + gap ;
	int room = xr - x0 - 24 ;
	while (from > first) {
		int w = 16 * (int)strlen(from - 1 < 0 ? "all" : InstrumentPresets::TagName(from - 1)) + 16 + gap ;
		if (used + w > room) break ;
		used += w ;
		from-- ;
	}
	int x = x0 ;
	if (from > first) { DrawText(x, y + 7, "<", dim, 1) ; x += 20 ; }
	for (int t = from; t <= last; t++) {
		const char *nm = t < 0 ? "all" : InstrumentPresets::TagName(t) ;
		int w = 16 * (int)strlen(nm) + 16 ;
		if (x + w > xr - (t < last ? 20 : 0)) { DrawText(xr - 16, y + 7, ">", dim, 1) ; break ; }
		bool on = t == tag_ ;
		if (on) FillRect(x, y, w, 30, col_ == 2 ? acc : Mix(bg, fg, 80), 15) ;
		else FrameRect(x, y, w, 30, Mix(bg, fg, 30), 15, 2) ;
		DrawText(x + 8, y + 7, nm, on ? bg : dim, 1) ;
		x += w + gap ;
	}
}

void PresetDialog::drawShapes() {
	marqLen_ = marqRoom_ = 0 ;
	if (emb_) { drawEmb() ; return ; }   // trk2als: el embudo
	const int PX = 8, PY = 8, PW = 624, PH = 464 ;
	DrawPanel(PX, PY, PW, PH) ;
	GUIColor bg = ColorOf(CD_BACKGROUND), fg = ColorOf(CD_NORMAL) ;
	GUIColor acc = ColorOf(CD_HILITE2), dim = Mix(bg, fg, 50), card = Mix(bg, fg, 10) ;
	GUIColor colBg = Mix(bg, fg, 4), selBg = Mix(bg, acc, 18) ;

	// título y dónde estamos
	const char *t = pick_ == PICK_SF2 ? "SOUNDFONTS" : pick_ == PICK_LOOP ? "LOOPS" : pick_ ? "SAMPLES" :
	                forSave_ ? "GUARDAR EN" : (kind_ == InstrumentPresets::PK_KIT ? "KITS" : "SONIDOS") ;
	DrawText(32, 24, t, acc, 1) ;
	std::string where = folder_.empty() ? std::string("sueltos") : folder_ == FAV ? std::string("Favoritos") : folder_ == CUS ? std::string("custom") :
	                    folder_ == TAGV ? std::string("de todas las carpetas") : folder_ ;
	if (pick_ && InstrumentPresets::IsLib(where)) where = where.substr(where.find('/') + 1) ;   // "Librería/Drums"
	for (size_t i = 0; (i = where.find('/', i)) != std::string::npos; i += 3) where.replace(i, 1, " / ") ;
	{   // trk2als: grande, en lo que deja el título
		int room = (PX + PW - 24 - (32 + 16 * TextLen(t) + 24)) / 16 ;
		std::string lw = ToLatin1(where) ;
		if (room > 2 && (int)lw.size() > room) lw = ".." + lw.substr(lw.size() - (room - 2)) ;
		where = FromLatin1(lw) ;
		DrawText(PX + PW - 24 - 16 * TextLen(where), 24, where.c_str(), dim, 1) ;
	}

	// trk2als: las etiquetas, arriba
	int top0 = 56 ;
	if (tagsOn_) { drawTags(56, fg, bg, acc, dim) ; top0 = 100 ; }
	bool byTag = folder_ == TAGV ;   // (una etiqueta: sin carpetas)
	bool wide = byTag ;  // trk2als: vuelve la columna: el árbol a la izquierda, lo de cada carpeta a la derecha

	// columna de carpetas
	const int TX = 24, TY = top0, TW = 196, TH = tagsOn_ ? 296 : 340, TR = 40 ;
	if (!wide) FillRect(TX, TY, TW, TH, colBg, 8) ;
	if (treeSel_ < treeTop_) treeTop_ = treeSel_ ;
	if (treeSel_ >= treeTop_ + treeRows()) treeTop_ = treeSel_ - treeRows() + 1 ;
	for (int i = 0; !wide && i < treeRows() && treeTop_ + i < (int)tree_.size(); i++) {
		const Node &n = tree_[treeTop_ + i] ;
		int y = TY + 10 + i * TR ;
		bool sel = (treeTop_ + i == treeSel_) ;
		if (sel) {
			FillRect(TX + 6, y - 4, TW - 12, 30, col_ == 0 ? acc : selBg, 6) ;
		}
		std::string label = n.label ;
		int x = TX + 14 ;
		int fk = n.depth == 0 ? folderKind(n.path) : -1 ;
		if (fk >= 0) {
			FillRect(x, y + 3, 14, 14, kindColor(fk, false), 4) ;
			x += 22 ;
		} else if (n.path == FAV) {
			drawStar(x - 1, y + 2, sel && col_ == 0 ? bg : acc) ;
			x += 22 ;
		}
		if (n.depth > 0) x += 12 ;   // las de adentro, corridas
		int room = (TX + TW - (holdsCurrent(n.path) ? 30 : 10) - x) / 16 ;
		if (TextLen(label) > room) label = label.substr(0, room > 2 ? room - 2 : 1) + ".." ;
		GUIColor c = sel ? (col_ == 0 ? bg : acc) : (n.depth == 0 ? fg : dim) ;
		DrawText(x, y + 1, label.c_str(), c, 1) ;
		if (holdsCurrent(n.path))   // por aquí está lo que suena: una flechita (la palomita es solo del sonido)
			DrawText(TX + TW - 22, y + 1, ">", sel && col_ == 0 ? bg : acc, 1) ;
	}

	// la lista
	const int LX = wide ? 24 : 232, LW = wide ? 584 : 384, LY = top0, RH = 54 ;
	int n = (int)entries_.size() ;
	if (selected_ < top_) top_ = selected_ ;
	if (selected_ >= top_ + listRows()) top_ = selected_ - listRows() + 1 ;
	if (n == 0 && byTag) {
		DrawText(LX + 8, LY + 12, "Nada con esta etiqueta", fg, 1) ;
		DrawText(LX + 8, LY + 36, "guarda un sonido con ella", dim, 1) ;
	} else if (n == 0 && folder_ == FAV) {
		DrawText(LX + 8, LY + 12, "Todavía no hay", fg, 1) ;
		DrawText(LX + 8, LY + 36, "X en un sonido lo", dim, 1) ;
		DrawText(LX + 8, LY + 60, "agrega aquí", dim, 1) ;
	} else if (n == 0) {
		DrawText(LX + 8, LY + 12, kind_ == InstrumentPresets::PK_KIT ? "Todavía no hay kits aquí" : "Aquí no hay nada", fg, 1) ;
		DrawText(LX + 8, LY + 36, "mantén SEL para buscar", dim, 1) ;
	}
	for (int i = 0; i < listRows() && top_ + i < n; i++) {
		const Entry &e = entries_[top_ + i] ;
		int y = LY + i * RH ;
		bool sel = (top_ + i == selected_) ;
		if (sel) {
			FillRect(LX, y, LW, RH - 6, card, 8) ;
			if (col_ == 1) FrameRect(LX, y, LW, RH - 6, acc, 8, 2) ;
		}
		int sx = LX + 8, sy = y + 5, ss = 38 ;
		std::string name = e.name, sub ;
		bool folderHolds = false ;
		if (e.kind == K_PRESET) {
			GUIColor c1 = kindColor(e.ptype, false), c2 = kindColor(e.ptype, true) ;
			FillRect(sx, sy, ss, ss, c1, 7) ;
			FillRect(sx + 13, sy + 13, ss - 13, ss - 13, c2, 9) ;
			if (isCurrent(e)) checkBadge(sx + ss - 15, sy + ss - 15, fg, bg) ;   // el que tiene la pista
			if (mark_ && InstrumentPresets::CanEdit(full(e.name))) {   // trk2als: marcar varios: su cuadrito
				bool m = isMarked(full(e.name)) ;
				FillRect(sx + 7, sy + 7, 24, 24, m ? acc : Mix(bg, fg, 30), 6) ;
				if (m) DrawText(sx + 11, sy + 11, "x", bg, 1) ;
			}
			if (isFav(full(e.name))) {   // favorito: la estrellita arriba a la izquierda
				FillRect(sx - 4, sy - 4, 19, 19, bg, 9) ;
				drawStar(sx - 2, sy - 2, acc) ;
			}
			char b[32] ;
			if (e.ptype == InstrumentPresets::PK_KIT) snprintf(b, sizeof(b), "%d pads", e.zones) ;
			else if (e.ptype == InstrumentPresets::PK_MULTI) snprintf(b, sizeof(b), "%d zonas", e.zones) ;
			else b[0] = 0 ;   // un sample: ya lo dice su apartado
			sub = b ;
			if (folder_ == FAV || folder_ == CUS || byTag) {   // su nombre, y abajo de dónde es
				name = leafOf(e.name) ;
				if (name.size() > 4 && (name.compare(name.size() - 4, 4, ".wav") == 0 || name.compare(name.size() - 4, 4, ".WAV") == 0))
					name = name.substr(0, name.size() - 4) ;
				size_t sl = e.name.rfind('/') ;
				sub = sl == std::string::npos ? std::string("sueltos") : e.name.substr(0, sl) ;
				size_t s1 = sub.find('/') ;   // sin la categoría (ya la dice el color)
				if (s1 != std::string::npos) sub = sub.substr(s1 + 1) ;
				for (size_t k = 0; (k = sub.find('/', k)) != std::string::npos; k += 3) sub.replace(k, 1, " / ") ;
			} else if (InstrumentPresets::IsLib(folder_) && isSf2Name(folder_)) sub = "" ;   // un sonido del banco: su nombre y ya
			else if (InstrumentPresets::IsLib(folder_)) {   // un archivo de la samplelib
				if (name.size() > 4) name = name.substr(0, name.size() - 4) ;
				sub = e.ptype == InstrumentPresets::PK_MULTI ? "soundfont" : "" ;   // un sample: ya se sabe
			}
		} else if (e.kind == K_FOLDER || e.kind == K_NEWDIR) {
			// una carpetita, del color de su categoría
			int fk = catKind(folder_ + "/" + e.name) ;
			GUIColor c1 = fk >= 0 ? kindColor(fk, false) : Mix(bg, fg, 55) ;
			GUIColor c2 = fk >= 0 ? kindColor(fk, true) : Mix(bg, fg, 35) ;
			if (e.kind == K_NEWDIR) {   // la nueva: solo el contorno y un +
				FrameRect(sx + 2, sy + 4, 16, 10, c1, 3, 2) ;
				FrameRect(sx, sy + 10, ss, ss - 12, c1, 6, 2) ;
				DrawText(sx + 11, sy + 15, "+", c1, 1) ;
			} else {
				FillRect(sx + 2, sy + 4, 16, 10, c2, 3) ;
				FillRect(sx, sy + 10, ss, ss - 12, c1, 6) ;
				FillRect(sx, sy + 10, ss, 5, c2, 2) ;
				name = name.substr(0, name.size() - 1) ;
				char b[24] ;
				snprintf(b, sizeof(b), e.zones == 1 ? "1 sonido" : "%d sonidos", e.zones) ;
				sub = b ;
				if (holdsCurrent(full(name))) {   // aquí adentro está lo que suena: cuál
					folderHolds = true ;
					sub += std::string(" · ") + SoundLauncherShort(pick_ ? pickCurrent_ : launcher_->LaunchCurrent()) ;
				}
			}
			if (e.kind == K_NEWDIR) sub = "una subcategoría aquí" ;
		} else {
			FrameRect(sx, sy, ss, ss, dim, 7, 2) ;
			const char *ic = e.kind == K_UP ? "<" : e.kind == K_HERE ? ">" : "+" ;
			DrawText(sx + 11, sy + 11, ic, dim, 1) ;
			if (e.kind == K_UP) { name = "volver" ; sub = "carpeta de arriba" ; }
			if (e.kind == K_HERE) { name = "Guardar aquí" ; sub = folder_.empty() ? "presets" : folder_ ; }
			if (e.kind == K_EMPTY)
				sub = e.zones == PD_EMPTY_KIT ? "arma cada pad" :
				      e.zones == PD_IMPORT_SF2 ? "Carga soundfonts" :
				      e.zones == PD_EMPTY_SYNTH ? "desde cero" : "eliges el sample tú" ;
		}
		// trk2als: lanzado a la pista: cargando / esperando el 1 / sonando
		int lst = PresetLauncher::LS_NONE, lpm = 0 ;
		if (launcher_ && e.kind == K_PRESET) lst = launcher_->LaunchState(full(e.name), lpm) ;
		if (lst == PresetLauncher::LS_LOADING) sub = "cargando..." ;
		else if (lst == PresetLauncher::LS_WAITING) sub = "entra en el 1" ;
		else if (lst == PresetLauncher::LS_SOUNDING) sub = "en la pista" ;
		if (lst != PresetLauncher::LS_NONE) {
			GUIColor lc = lst == PresetLauncher::LS_SOUNDING ? fg : acc ;
			if (!sel) FrameRect(LX, y, LW, RH - 6, lst == PresetLauncher::LS_SOUNDING ? dim : acc, 8, 2) ;
			if (lst != PresetLauncher::LS_SOUNDING) {
				// la barrita, como la de un clip: lo que falta se va acortando
				int bx = sx + ss + 14, bw = LX + LW - 56 - bx, by = y + RH - 11 ;
				int done = bw * lpm / 1000 ;
				FillRect(bx, by, bw, 3, Mix(bg, fg, 18), 1) ;
				if (done > 0) FillRect(bx, by, done, 3, lc, 1) ;
			}
		}
		int nx = sx + ss + 14 ;
		int room = (LX + LW - 50 - nx) / 16 ;
		bool cus = e.kind == K_PRESET && InstrumentPresets::IsCustom(full(e.name)) ;   // trk2als: lo guardó el usuario
		if (cus) room -= 5 ;
		if (TextLen(name) > room) {
			// trk2als: el elegido, al quedarse quieto, pasa completo en marquesina
			std::string ln = ToLatin1(name) ;
			int off = (sel && col_ == 1) ? marqueeOffset((int)ln.size()) : 0 ;
			if (sel && col_ == 1) { marqLen_ = (int)ln.size() ; marqRoom_ = room ; marqShown_ = off ; }
			if (off > 0) {
				std::string loop = ln + "   " + ln ;
				name = FromLatin1(loop.substr(off, room)) ;
			} else name = FromLatin1(ln.substr(0, room - 2)) + ".." ;
		}
		DrawText(nx, sub.empty() ? y + (RH - 6 - 16) / 2 : y + 7, name.c_str(), fg, 1) ;   // sin subtítulo, al centro
		if (cus) customBadge(nx + 16 * TextLen(name) + 10, sub.empty() ? y + (RH - 6 - 20) / 2 : y + 5) ;
		// trk2als: un loop ya preparado en la tarjeta para este tempo (como
		// el .asd de Live): entra sin esperar. Un puntito verde
		// (un aro del mismo verde: preparado, pero para otro tempo)
		int ready = 0 ;
		if (pick_ == PICK_LOOP && e.kind == K_PRESET)
			ready = WarpDisk::Prepared(InstrumentPresets::LibPath(full(e.name)).GetPath().c_str(),
			                           viewData_->project_->GetTempo()) ;
		if (ready) {
			int dx = nx + 16 * TextLen(name) + 10 ;
			GUIColor green = LinkGreen() ;
			if (ready == 2) FillRect(dx, y + 15, 9, 9, green, 4) ;
			else FrameRect(dx, y + 15, 9, 9, green, 4, 2) ;
		}
		{
			int sroom = (LX + LW - 50 - nx) / 16 ;
			if (TextLen(sub) > sroom) sub = FromLatin1(ToLatin1(sub).substr(0, sroom)) ;
			DrawText(nx, y + 27, sub.c_str(), dim, 1) ;
		}
		if (lst == PresetLauncher::LS_SOUNDING && !(sel && col_ == 1)) {   // en la pista: el play de los clips
			int tx = LX + LW - 30, ty = y + 15 ;
			for (int k = 0; k < 9; k++) FillRect(tx + k, ty + k / 2, 1, 10 - (k / 2) * 2, fg) ;
		}
		if (folderHolds && !(sel && col_ == 1)) DrawText(LX + LW - 34, y + 14, ">", acc, 1) ;
		if (sel && col_ == 1) {
			int cx = LX + LW - 42, cy = y + 9 ;
			bool sounding = e.kind == K_PRESET && playing_ == e.name ;
			FillRect(cx, cy, 30, 30, acc, 15) ;
			if (lst == PresetLauncher::LS_SOUNDING || lst == PresetLauncher::LS_LOADING || lst == PresetLauncher::LS_WAITING) {
				// ya está en la pista (o va): A cierra, una palomita
				for (int k = 0; k < 5; k++) FillRect(cx + 8 + k, cy + 14 + k, 3, 3, bg) ;
				for (int k = 0; k < 9; k++) FillRect(cx + 12 + k, cy + 18 - k, 3, 3, bg) ;
			} else if (sounding) {   // sonando: dos barritas
				FillRect(cx + 9, cy + 8, 4, 14, bg) ;
				FillRect(cx + 17, cy + 8, 4, 14, bg) ;
			} else {
				for (int k = 0; k < 10; k++) {
					int hh = (10 - k) * 2 - 1 ;
					FillRect(cx + 11 + k, cy + 15 - hh / 2, 1, hh, bg) ;
				}
			}
		}
	}
	if (n > listRows()) {   // barrita de lugar
		int bh = listRows() * RH - 6, sy = LY + bh * top_ / n, sh = bh * listRows() / n ;
		if (sh < 12) sh = 12 ;
		FillRect(LX + LW + 4, LY, 3, bh, card, 1) ;
		FillRect(LX + LW + 4, sy, 3, sh, dim, 1) ;
	}

	// abajo: lo que suena y los botones
	const int BY = 410 ;
	// trk2als: todo con letra grande: ayudas cortas, y X / Y como palabras que
	// se prenden (acento) o se apagan (gris)
	const int R = 616 - 12 ;
	if (bHint_) {   // B apretado un rato
		FillRect(24, BY, 592, 34, Mix(bg, acc, 22), 6) ;
		DrawText(36, BY + 9, "suelta B: sale del navegador", acc, 1) ;
	} else if (!playing_.empty()) {
		const char *act = launcher_ ? "A lanza" : pick_ ? "A elige" : "A carga" ;
		std::string s = (inClip_ ? "en el clip: " : "sonando: ") + leafOf(playing_) ;
		int room = (R - 16 * 7 - 16 - 36) / 16 ;
		if (TextLen(s) > room) s = FromLatin1(ToLatin1(s).substr(0, room)) ;
		FillRect(24, BY, 592, 34, Mix(bg, acc, 14), 6) ;
		DrawText(36, BY + 9, s.c_str(), acc, 1) ;
		DrawText(R - 16 * 7, BY + 9, act, fg, 1) ;
	} else {
		const char *h ;
		if (forSave_) h = col_ == 0 ? "A entra · B cancela" : "A elige · < atrás" ;
		else if (launcher_) h = col_ == 0 ? "A entra · B cierra" : "A lanza · B atrás" ;
		else h = col_ == 0 ? "A entra · B cierra" : pick_ ? "A elige · < atrás" : "A carga · < atrás" ;
		if (col_ == 2) h = forSave_ ? "< > etiqueta · abajo: carpetas" : "< > etiqueta · abajo: sonidos" ;
		else if (col_ == 1 && !pick_ && !forSave_ && !entries_.empty() && entries_[selected_].kind == K_PRESET &&
		         InstrumentPresets::CanRemove(full(entries_[selected_].name)))
			h = launcher_ ? "A lanza · B+A borra" : "A carga · B+A borra" ;
		DrawText(32, BY + 9, h, dim, 1) ;
		if (!forSave_ && col_ != 2) {   // (en las etiquetas, la ayuda ocupa todo)
			int x = R ;
			{   // trk2als: Y sale a donde estabas; X: el elegido a favoritos (o fuera)
				x -= 16 * 6 ;
				DrawText(x, BY + 9, "Y sale", dim, 1) ;
				x -= 16 ;
				bool on = col_ == 1 && !entries_.empty() && entries_[selected_].kind == K_PRESET &&
				          isFav(full(entries_[selected_].name)) ;
				x -= 16 * 3 ;
				DrawText(x, BY + 9, "X", on ? acc : dim, 1) ;
				drawStar(x + 22, BY + 10, on ? acc : dim) ;
			}
		}
	}
}

// --- gestionar lo de User (B + X) --------------------------------------------

bool PresetDialog::isMarked(const std::string &p) {
	return std::find(marks_.begin(), marks_.end(), p) != marks_.end() ;
}

void PresetDialog::openMenu(const std::string &path, bool folder) {
	menuPath_ = path ;
	menuFolder_ = folder ;
	menuItems_.clear() ;
	menuItems_.push_back(MI_RENAME) ;
	menuItems_.push_back(MI_MOVE) ;
	if (!folder) {
		if (InstrumentPresets::KindOf(path) != InstrumentPresets::PK_KIT) menuItems_.push_back(MI_TAG) ;
		menuItems_.push_back(MI_MARK) ;
	}
	menuItems_.push_back(MI_DELETE) ;
	menuSel_ = 0 ;
	menu_ = true ;
	stopPreview() ;
	isDirty_ = true ;
}

static void MenuRenameCallback(View &v, ModalView &dialog) {
	((PresetDialog &)v).OnMenuRename(dialog.GetReturnCode() > 0, ((NewProjectDialog &)dialog).GetName()) ;
}
static void MoveDlgCallback(View &v, ModalView &dialog) {
	((PresetDialog &)v).OnMoveDialog(dialog.GetReturnCode()) ;
}
static void MoveNewFolderCallback(View &v, ModalView &dialog) {
	((PresetDialog &)v).OnMoveNewFolder(dialog.GetReturnCode() > 0, ((NewProjectDialog &)dialog).GetName()) ;
}
static void ManageDeleteCallback(View &v, ModalView &dialog) {
	if (dialog.GetReturnCode() == MBL_YES) ((PresetDialog &)v).OnManageDelete() ;
}

void PresetDialog::menuDo(int item) {
	switch (item) {
	case MI_RENAME: {
		std::string parent = menuPath_.substr(0, menuPath_.rfind('/')) ;
		NewProjectDialog *nd = new NewProjectDialog(*this, (std::string("root:presets/") + parent).c_str()) ;
		nd->SetPrefix("") ;
		nd->SetTitle(menuFolder_ ? "Nombre de la carpeta" : "Nombre del sonido") ;
		nd->SetInitialName(leafOf(menuPath_)) ;
		nd->SetAllowExisting(true) ;   // (si ya existe, le pone -1)
		DoModal(nd, MenuRenameCallback) ;
		return ;
	}
	case MI_MOVE: opList_.assign(1, menuPath_) ; openMove(PresetSaveState::M_MOVE) ; return ;
	case MI_TAG: opList_.assign(1, menuPath_) ; openMove(PresetSaveState::M_TAG) ; return ;
	case MI_MARK: mark_ = true ; marks_.assign(1, menuPath_) ; isDirty_ = true ; return ;
	case MI_DELETE: opList_.assign(1, menuPath_) ; startDelete() ; return ;
	}
}

// (después de cambiar algo: la carpeta actual, si ya no existe, la de arriba)
void PresetDialog::reloadKeep() {
	while (!folder_.empty() && folder_[0] != '*' && !InstrumentPresets::IsLib(folder_) &&
	       !InstrumentPresets::FolderExists(folder_)) {
		size_t sl = folder_.rfind('/') ;
		folder_ = sl == std::string::npos ? std::string() : folder_.substr(0, sl) ;
	}
	int keep = selected_ ;
	tree_.clear() ;
	buildTree() ;
	load() ;
	selected_ = entries_.empty() ? 0 : std::min(keep, (int)entries_.size() - 1) ;
	if (selected_ >= listRows()) top_ = selected_ - listRows() + 1 ;
	isDirty_ = true ;
}

void PresetDialog::OnMenuRename(bool ok, const std::string &name) {
	if (!ok || name.empty()) return ;
	std::string to = InstrumentPresets::RenameItem(menuPath_, name) ;
	if (to.empty()) { View::SetNotification("no se pudo renombrar") ; return ; }
	if (folder_ == menuPath_ || folder_.compare(0, menuPath_.size() + 1, menuPath_ + "/") == 0)
		folder_ = to + folder_.substr(menuPath_.size()) ;
	View::SetNotification(("ahora: " + leafOf(to)).c_str()) ;
	reloadKeep() ;
}

// las carpetas de User (con sus subcarpetas), menos las que se están moviendo
static void userFolders(const std::string &f, const std::vector<std::string> &skip, std::vector<std::string> &out, int d) {
	for (size_t i = 0; i < skip.size(); i++) if (f == skip[i]) return ;
	if (!InstrumentPresets::CanEdit(f)) return ;   // (las de fábrica no)
	out.push_back(f) ;
	if (d > 5 || out.size() > 80) return ;
	std::vector<std::string> fo, pr ;
	InstrumentPresets::ListFolder(f, fo, pr) ;
	for (size_t i = 0; i < fo.size(); i++) userFolders(f + "/" + fo[i], skip, out, d + 1) ;
}

void PresetDialog::openMove(int mode) {
	PresetSaveState &st = mvSt_ ;
	st = PresetSaveState() ;
	st.mode = mode ;
	char b[32] ;
	snprintf(b, sizeof(b), "%d sonidos", (int)opList_.size()) ;
	st.what = opList_.size() == 1 ? leafOf(opList_[0]) : std::string(b) ;
	if (mode == PresetSaveState::M_TAG) {
		st.tag = InstrumentPresets::TagOf(opList_[0]) ;
		if (st.tag < 0 || st.tag >= InstrumentPresets::TAG_COUNT) st.tag = InstrumentPresets::TAG_OTHER ;
	} else {
		st.root = opList_[0].substr(0, opList_[0].find('/')) ;   // (se queda en su categoría)
		userFolders(st.root, opList_, st.folders, 0) ;
		std::string here = opList_[0].substr(0, opList_[0].rfind('/')) ;
		for (size_t i = 0; i < st.folders.size(); i++) if (st.folders[i] == here) st.folder = (int)i ;
		st.nameEdited = true ;   // (al mover no hay nombre)
	}
	DoModal(new PresetSaveDialog(*this, &st), MoveDlgCallback) ;
}

void PresetDialog::OnMoveDialog(int code) {
	PresetSaveState &st = mvSt_ ;
	if (code == 3) {   // una carpeta nueva (dentro de User) para mover ahí
		NewProjectDialog *nd = new NewProjectDialog(*this, (std::string("root:presets/") + st.root).c_str()) ;
		nd->SetPrefix("") ;
		nd->SetTitle("Nueva carpeta") ;
		nd->SetInitialName("") ;
		DoModal(nd, MoveNewFolderCallback) ;
		return ;
	}
	if (code != 1) return ;
	int ok = 0 ;
	if (st.mode == PresetSaveState::M_TAG) {
		for (size_t i = 0; i < opList_.size(); i++) if (InstrumentPresets::SetTag(opList_[i], st.tag)) ok++ ;
		View::SetNotification(ok ? (std::string("etiqueta: ") + InstrumentPresets::TagName(st.tag)).c_str() : "no se pudo") ;
	} else {
		std::string dest = st.Folder() ;
		for (size_t i = 0; i < opList_.size(); i++) {
			const std::string &p = opList_[i] ;
			std::string to = InstrumentPresets::MoveItem(p, dest) ;
			if (to.empty()) continue ;
			ok++ ;
			if (folder_ == p || folder_.compare(0, p.size() + 1, p + "/") == 0) folder_ = to + folder_.substr(p.size()) ;
		}
		char b[48] ;
		snprintf(b, sizeof(b), ok == 1 ? "movido" : "movidos: %d", ok) ;
		View::SetNotification(ok ? b : "no se pudo mover") ;
	}
	mark_ = false ;
	marks_.clear() ;
	reloadKeep() ;
}

void PresetDialog::OnMoveNewFolder(bool ok, const std::string &name) {
	PresetSaveState &st = mvSt_ ;
	if (ok && !name.empty()) {
		std::string p = st.root + "/" + name ;
		Path dir((std::string("root:presets/") + p).c_str()) ;
		if (!dir.Exists()) FileSystem::GetInstance()->MakeDir(dir.GetPath().c_str()) ;
		int at = -1 ;
		for (size_t i = 0; i < st.folders.size(); i++) if (st.folders[i] == p) at = (int)i ;
		if (at < 0) { st.folders.push_back(p) ; at = (int)st.folders.size() - 1 ; }
		st.folder = at ;
	} else st.folder = 0 ;
	DoModal(new PresetSaveDialog(*this, &st), MoveDlgCallback) ;
}

void PresetDialog::startDelete() {
	stopPreview() ;
	std::string tt ;
	char b[96] ;
	if (opList_.size() == 1 && menuFolder_ && opList_[0] == menuPath_ && !mark_) {
		int n = InstrumentPresets::CountIn(opList_[0]) ;
		snprintf(b, sizeof(b), n == 1 ? "lleva 1 sonido" : "lleva %d sonidos", n) ;
		tt = "¿Borrar la carpeta " + leafOf(opList_[0]) + "?\n" + b + " · no se puede deshacer" ;
	} else if (opList_.size() == 1) {
		tt = "¿Borrar " + leafOf(opList_[0]) + "?\nno se puede deshacer" ;
	} else {
		snprintf(b, sizeof(b), "¿Borrar %d sonidos?", (int)opList_.size()) ;
		tt = std::string(b) + "\nno se puede deshacer" ;
	}
	MessageBox *mb = new MessageBox(*this, "", MBBF_YES | MBBF_NO) ;
	mb->Title(tt.c_str()).Label(MBL_YES, "Borrar").Label(MBL_NO, "No") ;
	DoModal(mb, ManageDeleteCallback) ;
}

void PresetDialog::OnManageDelete() {
	int ok = 0 ;
	for (size_t i = 0; i < opList_.size(); i++) {
		const std::string &p = opList_[i] ;
		bool done = InstrumentPresets::Exists(p) ? InstrumentPresets::Remove(p) : InstrumentPresets::RemoveFolder(p) ;
		if (done) { ok++ ; favGone(p) ; }
	}
	char b[40] ;
	snprintf(b, sizeof(b), ok == 1 ? "borrado" : "borrados: %d", ok) ;
	View::SetNotification(ok ? b : "no se pudo borrar") ;
	mark_ = false ;
	marks_.clear() ;
	menuFolder_ = false ;
	reloadKeep() ;
}

void PresetDialog::drawManage() {
	GUIColor bg = ColorOf(CD_BACKGROUND), fg = ColorOf(CD_NORMAL), acc = ColorOf(CD_HILITE2) ;
	GUIColor dim = Mix(bg, fg, 50), red = GUIColor(0xFF, 0x7B, 0x7B) ;
	const int BY = 410 ;
	if (mark_ && !menu_) {   // marcando varios: su pie
		FillRect(24, BY, 592, 34, bg, 6) ;
		DrawText(32, BY + 9, "A marca X todos", dim, 1) ;
		const char *b = "B+A borra B+X mueve" ;
		DrawText(616 - 8 - 16 * TextLen(b), BY + 9, b, acc, 1) ;
		char c[24] ;   // cuántos, junto al título
		snprintf(c, sizeof(c), "%d marcados", (int)marks_.size()) ;
		FillRect(32 + 16 * 8 + 8, 18, 8 + 624 - 24 - (32 + 16 * 8 + 8), 26, bg, 4) ;
		DrawText(8 + 624 - 24 - 16 * TextLen(c), 24, c, acc, 1) ;
	}
	if (!menu_) return ;
	const int MW = 320, MX = 8 + 624 - 24 - MW, MY = 70, IH = 40 ;
	int mh = 40 + IH * (int)menuItems_.size() + 8 ;
	FillRect(MX - 4, MY - 4, MW + 8, mh + 8, acc, 12) ;
	FillRect(MX, MY, MW, mh, Mix(bg, fg, 12), 10) ;
	std::string t = leafOf(menuPath_) ;
	if (TextLen(t) > 18) t = t.substr(0, 17) + ".." ;
	DrawText(MX + 16, MY + 12, t.c_str(), dim, 1) ;
	for (size_t i = 0; i < menuItems_.size(); i++) {
		int y = MY + 40 + IH * (int)i ;
		bool on = (int)i == menuSel_ ;
		int it = menuItems_[i] ;
		bool danger = it == MI_DELETE ;
		std::string lab, extra ;
		switch (it) {
		case MI_RENAME: lab = "Renombrar" ; break ;
		case MI_MOVE: lab = "Mover a..." ; break ;
		case MI_TAG: lab = "Etiqueta" ; extra = InstrumentPresets::TagName(InstrumentPresets::TagOf(menuPath_)) ; break ;
		case MI_MARK: lab = "Marcar varios" ; break ;
		case MI_DELETE: {
			lab = menuFolder_ ? "Borrar carpeta" : "Borrar" ;
			if (menuFolder_) { char b[16] ; snprintf(b, sizeof(b), "%d", InstrumentPresets::CountIn(menuPath_)) ; extra = b ; }
			break ;
		}
		}
		if (on) FillRect(MX + 4, y, MW - 8, IH - 4, danger ? red : fg, 6) ;
		GUIColor tc = on ? bg : (danger ? red : fg) ;
		DrawText(MX + 16, y + 10, lab.c_str(), tc, 1) ;
		if (!extra.empty()) DrawText(MX + MW - 16 - 16 * TextLen(extra), y + 10, extra.c_str(), on ? bg : dim, 1) ;
	}
}

// --- botones ---------------------------------------------------------------

void PresetDialog::OnPlayerUpdate(PlayerEventType, unsigned int) {
}

void PresetDialog::OnFocus() {
	schedulePreview() ;
}

static void DeleteCallback(View &v, ModalView &dialog) {
	if (dialog.GetReturnCode() == MBL_YES) ((PresetDialog &)v).OnDelete() ;
}

void PresetDialog::OnDelete() {
	if (delName_.empty()) return ;
	bool ok = InstrumentPresets::Remove(delName_) ;
	if (ok && isFav(delName_)) toggleFav(delName_) ;
	View::SetNotification(ok ? "borrado" : "no se pudo borrar") ;
	delName_.clear() ;
	int keep = selected_ ;
	load() ;
	selected_ = entries_.empty() ? 0 : std::min(keep, (int)entries_.size() - 1) ;
	if (selected_ >= listRows()) top_ = selected_ - listRows() + 1 ;
	if (entries_.empty()) col_ = folder_ == TAGV ? 2 : 0 ;
	isDirty_ = true ;
}

void PresetDialog::ProcessButtonMask(unsigned short mask, bool pressed) {
	// trk2als: el EMBUDO: mientras Select está sostenido (la ventana no recibe
	// Select en la máscara: se lee del botón físico)
	{
		bool selNow = (View::physMask_ & EPBM_SELECT) != 0 ;
		if (!emb_ && selNow && pressed && mask == 0 && !forSave_ && !HasModal()) { embStart() ; return ; }
		if (emb_ && !selNow) { embEnd() ; return ; }
		if (emb_) { if (pressed) embButton(mask) ; isDirty_ = true ; return ; }
	}
	// trk2als: el menú de gestionar (B + X), abierto
	if (menu_) {
		if (!pressed) return ;
		int mn = (int)menuItems_.size() ;
		if (mask == EPBM_UP) menuSel_ = (menuSel_ + mn - 1) % mn ;
		else if (mask == EPBM_DOWN) menuSel_ = (menuSel_ + 1) % mn ;
		else if (mask == EPBM_A) { menu_ = false ; menuDo(menuItems_[menuSel_]) ; }
		else if (mask & (EPBM_B | EPBM_Y | EPBM_LEFT)) menu_ = false ;
		bAt_ = 0 ; bCombo_ = true ;   // (B no sube ni cierra)
		isDirty_ = true ;
		return ;
	}
	// trk2als: B + X: el menú de lo de User (o, marcando varios, moverlos)
	if (pressed && (mask & EPBM_X) && (bAt_ || (mask & EPBM_B)) && col_ == 1 && !pick_ && !forSave_ && !entries_.empty()) {
		bCombo_ = true ; bHint_ = false ; bAt_ = 0 ; bBack_ = false ;
		isDirty_ = true ;
		if (mark_) {
			if (!marks_.empty()) { opList_ = marks_ ; openMove(PresetSaveState::M_MOVE) ; }
			return ;
		}
		Entry &e = entries_[selected_] ;
		if (e.kind != K_PRESET && e.kind != K_FOLDER) return ;
		std::string p = full(e.kind == K_FOLDER ? e.name.substr(0, e.name.size() - 1) : e.name) ;
		if (InstrumentPresets::CanEdit(p) && p.find('/') != std::string::npos) openMenu(p, e.kind == K_FOLDER) ;   // (lo de fábrica y las categorías: nada)
		return ;
	}
	// trk2als: marcando varios: A marca, X todos, B + A borra los marcados
	if (mark_ && pressed && col_ == 1) {
		if ((mask & EPBM_A) && (bAt_ || (mask & EPBM_B))) {
			bCombo_ = true ; bHint_ = false ; bAt_ = 0 ; bBack_ = false ;
			if (!marks_.empty()) { opList_ = marks_ ; startDelete() ; }
			isDirty_ = true ;
			return ;
		}
		if (mask == EPBM_A || mask == EPBM_X) {
			if (mask == EPBM_A) {
				if (!entries_.empty() && entries_[selected_].kind == K_PRESET) {
					std::string p = full(entries_[selected_].name) ;
					if (InstrumentPresets::CanEdit(p)) {
						std::vector<std::string>::iterator it = std::find(marks_.begin(), marks_.end(), p) ;
						if (it == marks_.end()) marks_.push_back(p) ; else marks_.erase(it) ;
					}
				}
			} else {   // todos (o ninguno, si ya estaban todos)
				std::vector<std::string> all ;
				for (size_t i = 0; i < entries_.size(); i++)
					if (entries_[i].kind == K_PRESET && InstrumentPresets::CanEdit(full(entries_[i].name))) all.push_back(full(entries_[i].name)) ;
				bool every = !all.empty() ;
				for (size_t i = 0; i < all.size(); i++) every = every && isMarked(all[i]) ;
				if (every) marks_.clear() ;
				else for (size_t i = 0; i < all.size(); i++) if (!isMarked(all[i])) marks_.push_back(all[i]) ;
			}
			isDirty_ = true ;
			return ;
		}
	}
	// trk2als: B + A sobre un sonido: borrarlo (antes pregunta; los de fábrica no)
	if (pressed && (mask & EPBM_A) && (bAt_ || (mask & EPBM_B)) && col_ == 1 && !pick_ && !forSave_ &&
	    !entries_.empty() && entries_[selected_].kind == K_PRESET) {
		bCombo_ = true ;
		bHint_ = false ;
		bAt_ = 0 ;        // (B ya se usó: ni sube ni cierra al soltarlo)
		bBack_ = false ;
		isDirty_ = true ;
		std::string nm = full(entries_[selected_].name) ;
		if (!InstrumentPresets::CanRemove(nm)) { View::SetNotification("los de fábrica no se borran") ; return ; }
		stopPreview() ;
		delName_ = nm ;
		MessageBox *mb = new MessageBox(*this, "", MBBF_YES | MBBF_NO) ;
		std::string tt = std::string("¿Borrar ") + leafOf(nm) + "?\nno se puede deshacer" ;
		mb->Title(tt.c_str()).Label(MBL_YES, "Borrar").Label(MBL_NO, "No") ;
		DoModal(mb, DeleteCallback) ;
		return ;
	}
	// trk2als: B apretado un rato y soltado: sale del navegador desde
	// cualquier carpeta (donde quedó se recuerda). En la lista, B solo sube
	// al soltarlo (así B + A puede borrar)
	if (!pressed) {
		if (bAt_ && !(mask & EPBM_B)) {
			bool hold = bLong(bAt_) ;
			bool combo = bCombo_, back = bBack_ ;
			bAt_ = 0 ;
			bHint_ = false ;
			bCombo_ = bBack_ = false ;
			isDirty_ = true ;
			if (combo || IsFinished()) return ;
			if (hold) {
				if (pick_) pickLast() = bFolder_ ; else InstrumentPresets::LastFolder() = bFolder_ ;
				stopPreview() ;
				EndModal(launcher_ ? PD_CLOSED : 0) ;
			} else if (back) {
				if (mark_) { mark_ = false ; marks_.clear() ; }   // trk2als: B sale de marcar varios
				else goBack() ;
			}
		}
		return ;   // soltar el botón que abrió la ventana no cuenta
	}
	if (mask & EPBM_B) {
		if (bAt_) return ;   // B sigue apretado (repetición): no sube más
		bAt_ = SDL_GetTicks() ;
		bFolder_ = folder_ ;
		if (!bAt_) bAt_ = 1 ;
#ifdef SDL2
		SDL_AddTimer(B_HOLD + 15, previewWake, 0) ;
#endif
	}
	isDirty_ = true ;
	int n = (int)entries_.size() ;
	if (mask == EPBM_Y && !forSave_) {   // trk2als: Y sale a donde estabas (lo que se cargó, se queda)
		stopPreview() ;
		if (pick_) pickLast() = folder_ ; else InstrumentPresets::LastFolder() = folder_ ;
		EndModal(launcher_ ? PD_CLOSED : 0) ;
		return ;
	}
	if (mask == EPBM_X && !forSave_) {   // trk2als: el sonido elegido, a favoritos (o fuera; samples también)
		if (col_ != 1 || entries_.empty() || entries_[selected_].kind != K_PRESET) return ;
		std::string name = full(entries_[selected_].name) ;
		bool now = toggleFav(name) ;
		View::SetNotification(now ? "a favoritos" : "fuera de favoritos") ;
		if (folder_ == FAV && !now) {   // se quita de la lista que se está viendo
			int keep = selected_ ;
			stopPreview() ;
			load() ;
			selected_ = entries_.empty() ? 0 : std::min(keep, (int)entries_.size() - 1) ;
			if (entries_.empty()) col_ = 0 ;
			else schedulePreview() ;
		}
		return ;
	}
	if (mask == EPBM_X && !forSave_) {   // pre-escucha sí / no
		setPreviewEnabled(!previewEnabled()) ;
		if (previewEnabled()) schedulePreview() ;
		else stopPreview() ;
		return ;
	}
	if (col_ == 2) {   // trk2als: las etiquetas
		if (mask & EPBM_B) {   // ya afuera: se cierra
			stopPreview() ;
			EndModal(launcher_ ? PD_CLOSED : 0) ;
			return ;
		}
		if (mask == EPBM_LEFT || mask == EPBM_RIGHT) {
			int first = forSave_ ? 0 : -1, cnt = InstrumentPresets::TAG_COUNT - first ;
			int k = (tag_ - first + (mask == EPBM_RIGHT ? 1 : cnt - 1)) % cnt ;
			setTag(k + first) ;
			return ;
		}
		if (mask == EPBM_DOWN || mask == EPBM_A) {
			if (!entries_.empty()) { col_ = 1 ; schedulePreview() ; }
			else if (folder_ != TAGV && !tree_.empty()) col_ = 0 ;
			return ;
		}
		return ;
	}
	if (col_ == 0) {   // las categorías
		if (mask & EPBM_B) {   // ya afuera: se cierra
			stopPreview() ;
			EndModal(launcher_ ? PD_CLOSED : 0) ;
			return ;
		}
		int tn = (int)tree_.size() ;
		if (tn == 0) { if (mask & EPBM_A) EndModal(0) ; return ; }
		if (mask == EPBM_UP && treeSel_ == 0 && tagsOn_) { col_ = 2 ; return ; }   // (arriba: las etiquetas)
		if (mask == EPBM_UP || mask == EPBM_DOWN) {
			treeSel_ = (treeSel_ + (mask == EPBM_UP ? tn - 1 : 1)) % tn ;
			folder_ = tree_[treeSel_].path ;
			load() ;
			stopPreview() ;
			return ;
		}
		if (mask == EPBM_RIGHT || mask == EPBM_A) {
			if (!entries_.empty()) { col_ = 1 ; schedulePreview() ; }
			return ;
		}
		return ;
	}
	// la lista
	if (mask == EPBM_LEFT) { goBack() ; return ; }
	if (mask == EPBM_B) { bBack_ = true ; return ; }   // (sube al soltarlo)
	if (n == 0) return ;
	if (mask == EPBM_UP && selected_ == 0 && tagsOn_) { stopPreview() ; col_ = 2 ; return ; }   // (arriba: las etiquetas)
	if (mask == EPBM_UP) { selected_ = (selected_ + n - 1) % n ; schedulePreview() ; return ; }
	if (mask == EPBM_DOWN) { selected_ = (selected_ + 1) % n ; schedulePreview() ; return ; }
	if (mask == EPBM_L) { selected_ = selected_ >= listRows() ? selected_ - listRows() : 0 ; schedulePreview() ; return ; }
	if (mask == EPBM_R) { selected_ = selected_ + listRows() < n ? selected_ + listRows() : n - 1 ; schedulePreview() ; return ; }
	if (mask == EPBM_RIGHT && entries_[selected_].kind == K_FOLDER) mask = EPBM_A ;   // → entra
	if (mask == EPBM_A) {
		Entry &e = entries_[selected_] ;
		switch (e.kind) {
		case K_UP:
			goBack() ;
			break ;
		case K_FOLDER:
			if (e.name == std::string(InstrumentPresets::UserFolder()) + "/" && depthOf(folder_) == 1 && folderKind(folder_) >= 0)
				folder_ = std::string(InstrumentPresets::UserFolder()) + "/" + folder_ ;   // trk2als: User/Kits
			else folder_ = full(e.name.substr(0, e.name.size() - 1)) ;
			load() ;
			schedulePreview() ;
			break ;
		case K_HERE:
			InstrumentPresets::LastFolder() = folder_ ;
			EndModal(1) ;
			return ;
		case K_NEWDIR: {
			NewProjectDialog *nd = new NewProjectDialog(*this, Path(std::string("root:presets/") + folder_)) ;
			nd->SetPrefix("") ;
			nd->SetTitle("Nueva subcategoría") ;
			DoModal(nd, NewFolderCallback) ;
			return ;
		}
		case K_EMPTY:
			stopPreview() ;
			InstrumentPresets::LastFolder() = folder_ ;
			EndModal(e.zones) ;
			return ;
		case K_PRESET:
			chosen_ = full(e.name) ;
			// la del clip sigue hasta que el sonido entre (se apaga después de lanzar)
			if (!(launcher_ && inClip_)) stopPreview() ;
			if (pick_) {   // trk2als: se importa y listo
				pickLast() = folder_ ;
				std::string msg ;
				std::string sfFile ;
				int sfIdx = 0 ;
				bool inBank = splitSf2(chosen_, sfFile, sfIdx) ;
				if (SampleFileImport(InstrumentPresets::LibPath(inBank ? sfFile : chosen_), viewData_, pickInstr_, msg, sfIdx)) {
					if (!msg.empty()) View::SetNotification(msg.c_str()) ;
					EndModal(1) ;
				} else {
					View::SetNotification(msg.c_str()) ;
				}
				return ;
			}
			if (launcher_) {
				// trk2als: como un clip: se lanza y el navegador sigue; A sobre
				// el que ya está (sonando o por entrar) cierra
				int pm ;
				int st = launcher_->LaunchState(chosen_, pm) ;
				if (st == PresetLauncher::LS_NONE) {
					InstrumentPresets::LastFolder() = folder_ ;
					launcher_->Launch(chosen_) ;
					stopPreview() ;
					if (!autoClose()) return ;
				}
				stopPreview() ;
				EndModal(PD_CLOSED) ;
				return ;
			}
			InstrumentPresets::LastFolder() = folder_ ;
			EndModal(1) ;
			return ;
		}
	}
}

std::string PresetDialog::GetSelected() {
	return chosen_ ;
}

// ===========================================================================
// trk2als: el EMBUDO (Select sostenido)
// ===========================================================================

static std::string embLeaf(const std::string &n) {
	std::string l = leafOf(n) ;
	if (l.size() > 4 && (l.compare(l.size() - 4, 4, ".wav") == 0 || l.compare(l.size() - 4, 4, ".WAV") == 0))
		l = l.substr(0, l.size() - 4) ;
	return l ;
}

void PresetDialog::embStart() {
	stopPreview() ;
	embFrom_ = folder_ ;
	embFromSel_ = selected_ ;
	embFromCol_ = col_ ;
	emb_ = true ;
	embList_ = false ;
	embTrail_.clear() ;
	embLv_.clear() ;
	embOptions(0) ;
	embSel_ = -1 ;
	entries_.clear() ;
	folder_ = EMBV ;
	selected_ = top_ = 0 ;
	// trk2als: de entrada, la categoría del sonido que tiene la pista (en un
	// sinte, Sintes) con sus resultados; vacío solo si la pista no tiene nada
	{
		int k = launcher_ ? launcher_->LaunchKind() : kind_ ;
		std::string want = k >= 0 ? std::string(InstrumentPresets::KindFolder(k)) : std::string() ;
		if (want.empty() && !embFrom_.empty() && embFrom_[0] != '*' && !InstrumentPresets::IsLib(embFrom_))
			want = embFrom_.substr(0, embFrom_.find('/')) ;
		if (pick_ && InstrumentPresets::IsLib(embFrom_)) want.clear() ;
		for (size_t i = 0; i < embOpts_.size() && !want.empty(); i++)
			if (embOpts_[i].path == want) { embSel_ = (int)i ; break ; }
		if (embSel_ >= 0) embResults() ;
	}
	isDirty_ = true ;
}

// las opciones: arriba, las categorías que acepta esta pista (las del árbol);
// adentro, sus subcarpetas; una carpeta sin subcarpetas pero con sonidos de
// varias etiquetas: las etiquetas
void PresetDialog::embOptions(const EmbOpt *in) {
	MixerYield yieldMixer ;
	embOpts_.clear() ;
	EmbOpt o ;
	o.tag = -1 ;
	if (!in) {
		if (tree_.empty()) buildTree() ;
		std::string lf = InstrumentPresets::LibFolder() ;
		for (size_t i = 0; i < tree_.size(); i++) {
			const Node &n = tree_[i] ;
			if (n.depth != 0 || n.path.empty()) continue ;          // (los sueltos, no)
			if (pick_ && n.path == lf) continue ;                     // (la raíz de la librería: ya son sus carpetas)
			if (n.path == FAV || n.path == InstrumentPresets::UserFolder()) continue ;   // (al final)
			o.label = n.label ; o.path = n.path ;
			embOpts_.push_back(o) ;
		}
		o.label = "* Favoritos" ; o.path = FAV ;
		embOpts_.push_back(o) ;
		for (size_t i = 0; i < tree_.size(); i++)   // (si quedó una carpeta User)
			if (tree_[i].path == InstrumentPresets::UserFolder()) { o.label = tree_[i].label ; o.path = tree_[i].path ; embOpts_.push_back(o) ; }
		if (!pick_) { o.label = "custom" ; o.path = CUS ; embOpts_.push_back(o) ; }   // trk2als: los que guardaste
		return ;
	}
	if (in->path == FAV || in->path == CUS) return ;   // (ya no hay más adentro)
	std::vector<std::string> folders, files ;
	// trk2als: con una etiqueta elegida: las carpetas que tienen sonidos con ella
	if (in->tag >= 0) {
		if (InstrumentPresets::IsLib(in->path)) return ;
		InstrumentPresets::ListFolder(in->path, folders, files) ;
		for (size_t i = 0; i < folders.size(); i++) {
			std::string p = in->path + "/" + folders[i] ;
			if (!folderOk(p)) continue ;
			std::vector<std::string> has ;
			embCollect(p, in->tag, has) ;
			if (has.empty()) continue ;
			o.label = folders[i] ; o.path = p ; o.tag = in->tag ;
			embOpts_.push_back(o) ;
		}
		return ;
	}
	// una categoría (no los kits, no la librería): primero sus etiquetas
	if (!InstrumentPresets::IsLib(in->path) && in->path.find('/') == std::string::npos &&
	    in->path != InstrumentPresets::KindFolder(InstrumentPresets::PK_KIT) && in->path != InstrumentPresets::UserFolder()) {
		std::vector<std::string> all ;
		embCollect(in->path, -2, all) ;   // (-2: solo sus presets, sin la librería)
		int cnt[InstrumentPresets::TAG_COUNT] ;
		for (int t = 0; t < InstrumentPresets::TAG_COUNT; t++) cnt[t] = 0 ;
		for (size_t i = 0; i < all.size() && i < 400; i++) {
			int tg = InstrumentPresets::TagOf(all[i]) ;   // (con la de su carpeta, si no trae)
			if (tg >= 0 && tg < InstrumentPresets::TAG_COUNT) cnt[tg]++ ;
		}
		for (int t = 0; t < InstrumentPresets::TAG_COUNT; t++) {
			if (!cnt[t]) continue ;
			o.label = InstrumentPresets::TagName(t) ; o.path = in->path ; o.tag = t ;
			embOpts_.push_back(o) ;
		}
		if (!embOpts_.empty()) {
			// (Samples: la librería de samples, que no lleva etiqueta, también va)
			if (in->path == InstrumentPresets::KindFolder(InstrumentPresets::PK_SAMPLE) && InstrumentPresets::LibExists()) {
				std::string lf = InstrumentPresets::LibFolder() ;
				o.label = leafOf(lf) ; o.path = lf ; o.tag = -1 ;
				embOpts_.push_back(o) ;
			}
			return ;
		}
		o.tag = -1 ;
	}
	if (InstrumentPresets::IsLib(in->path)) {
		int what = pick_ ? pickWhat() : (int)InstrumentPresets::LIB_WAV ;
		InstrumentPresets::ListLib(in->path, folders, files, what) ;
		for (size_t i = 0; i < folders.size(); i++) {
			std::string p = in->path + "/" + folders[i] ;
			if (!InstrumentPresets::CountLib(p, what)) continue ;
			o.label = folders[i] ; o.path = p ;
			embOpts_.push_back(o) ;
		}
		return ;
	}
	InstrumentPresets::ListFolder(in->path, folders, files) ;
	for (size_t i = 0; i < folders.size(); i++) {
		std::string p = in->path + "/" + folders[i] ;
		if (!folderOk(p)) continue ;
		o.label = folders[i] ; o.path = p ;
		embOpts_.push_back(o) ;
	}
	// (Samples: la librería de samples también es una opción)
	if (in->path == InstrumentPresets::KindFolder(InstrumentPresets::PK_SAMPLE) && InstrumentPresets::LibExists()) {
		std::string lf = InstrumentPresets::LibFolder() ;
		bool have = false ;
		for (size_t i = 0; i < embOpts_.size(); i++) have = have || embOpts_[i].path == lf ;
		if (!have) { o.label = leafOf(lf) ; o.path = lf ; embOpts_.push_back(o) ; }
	}
	if (!embOpts_.empty() || files.empty()) return ;
	// sin subcarpetas: ¿etiquetas?
	int seen[InstrumentPresets::TAG_COUNT] ;
	for (int t = 0; t < InstrumentPresets::TAG_COUNT; t++) seen[t] = 0 ;
	int kinds = 0 ;
	for (size_t i = 0; i < files.size() && i < 200; i++) {
		int tg = InstrumentPresets::TagOf(in->path + "/" + files[i]) ;
		if (tg >= 0 && tg < InstrumentPresets::TAG_COUNT && !seen[tg]++) kinds++ ;
	}
	if (kinds < 2) return ;
	for (int t = 0; t < InstrumentPresets::TAG_COUNT; t++) {
		if (!seen[t]) continue ;
		o.label = InstrumentPresets::TagName(t) ; o.path = in->path ; o.tag = t ;
		embOpts_.push_back(o) ;
	}
}

// los sonidos de path (con lo de sus subcarpetas); tag >= 0: solo esos
void PresetDialog::embCollect(const std::string &path, int tag, std::vector<std::string> &out) {
	const size_t CAP = 400 ;
	if (path == CUS) { customIn("", kind_, out) ; return ; }
	if (path == FAV) {
		std::vector<std::string> &f = favs() ;
		for (size_t i = 0; i < f.size() && out.size() < CAP; i++) {
			bool lib = InstrumentPresets::IsLib(f[i]) ;
			if (lib != (pick_ != 0)) continue ;   // (samples al elegir samples; si no, sonidos)
			if (lib) {
				bool sf2 = isSf2Name(f[i]) ;
				if (pick_ == PICK_SF2 && !sf2) continue ;
				if ((pick_ == PICK_WAV || pick_ == PICK_LOOP) && sf2) continue ;
			} else if (kind_ >= 0) {
				InstrumentPresets::Info info ;
				if (!InstrumentPresets::Describe(f[i], info) || info.kind != kind_) continue ;
			}
			out.push_back(f[i]) ;
		}
		return ;
	}
	std::vector<std::string> folders, files ;
	if (InstrumentPresets::IsLib(path)) {
		if (tag >= 0) return ;   // (los samples sueltos no llevan etiqueta)
		int what = pick_ ? pickWhat() : (int)InstrumentPresets::LIB_WAV ;
		InstrumentPresets::ListLib(path, folders, files, what) ;
		for (size_t i = 0; i < files.size() && out.size() < CAP; i++) out.push_back(path + "/" + files[i]) ;
		for (size_t i = 0; i < folders.size() && out.size() < CAP; i++) embCollect(path + "/" + folders[i], tag, out) ;
		return ;
	}
	InstrumentPresets::ListFolder(path, folders, files) ;
	for (size_t i = 0; i < files.size() && out.size() < CAP; i++) {
		std::string p = path.empty() ? files[i] : path + "/" + files[i] ;
		if (tag >= 0 && InstrumentPresets::TagOf(p) != tag) continue ;
		if (kind_ >= 0 && tag != -2) {
			InstrumentPresets::Info info ;
			if (!InstrumentPresets::Describe(p, info) || info.kind != kind_) continue ;
		}
		out.push_back(p) ;
	}
	for (size_t i = 0; i < folders.size() && out.size() < CAP; i++) {
		std::string p = path + "/" + folders[i] ;
		if (folderOk(p)) embCollect(p, tag, out) ;
	}
	// trk2als: una categoría (Kits, Sintes...): también lo de User de ese tipo
	int ck = path.find('/') == std::string::npos ? folderKind(path) : -1 ;
	if (ck >= 0 && !pick_) {
		std::vector<std::string> mine ;
		struct W {
			static void walk(const std::string &f, std::vector<std::string> &o, int d) {
				std::vector<std::string> fo, pr ;
				InstrumentPresets::ListFolder(f, fo, pr) ;
				for (size_t i = 0; i < pr.size(); i++) o.push_back(f + "/" + pr[i]) ;
				if (d < 5) for (size_t i = 0; i < fo.size(); i++) walk(f + "/" + fo[i], o, d + 1) ;
			}
		} ;
		W::walk(InstrumentPresets::UserFolder(), mine, 0) ;
		for (size_t i = 0; i < mine.size() && out.size() < CAP; i++) {
			if (InstrumentPresets::KindOf(mine[i]) != ck) continue ;
			if (tag >= 0 && InstrumentPresets::TagOf(mine[i]) != tag) continue ;
			out.push_back(mine[i]) ;
		}
	}
	// (Samples: también la librería)
	if (tag == -1 && path == InstrumentPresets::KindFolder(InstrumentPresets::PK_SAMPLE) && InstrumentPresets::LibExists() && out.size() < CAP)
		embCollect(InstrumentPresets::LibFolder(), tag, out) ;
}

void PresetDialog::embResults() {
	MixerYield yieldMixer ;
	stopPreview() ;
	entries_.clear() ;
	selected_ = top_ = 0 ;
	const EmbOpt *o = embSel_ >= 0 && embSel_ < (int)embOpts_.size() ? &embOpts_[embSel_] :
	                  (!embTrail_.empty() ? &embTrail_.back() : 0) ;
	if (!o) return ;   // sin criterio: nada
	std::vector<std::string> names ;
	embCollect(o->path, o->tag, names) ;
	Entry e ;
	e.kind = K_PRESET ;
	e.zones = 0 ;
	for (size_t i = 0; i < names.size(); i++) {
		e.name = names[i] ;
		e.ptype = InstrumentPresets::IsLib(names[i]) ? (isSf2Name(names[i]) ? InstrumentPresets::PK_MULTI : InstrumentPresets::PK_SAMPLE)
		          : InstrumentPresets::IsUser(names[i]) ? InstrumentPresets::KindOf(names[i]) : folderKind(names[i].substr(0, names[i].find('/'))) ;
		if (e.ptype < 0) e.ptype = InstrumentPresets::PK_SAMPLE ;
		entries_.push_back(e) ;
	}
}

bool PresetDialog::embButton(unsigned short mask) {
	int on = (int)embOpts_.size() ;
	int n = (int)entries_.size() ;
	if (embList_) {   // al final: los sonidos
		if (mask == EPBM_DOWN && n) { selected_ = (selected_ + 1) % n ; schedulePreview() ; return true ; }
		if (mask == EPBM_UP && selected_ > 0) { selected_-- ; schedulePreview() ; return true ; }
		if (mask == EPBM_UP || mask == EPBM_LEFT) {   // de regreso al paso de antes
			stopPreview() ;
			embList_ = false ;
			col_ = embFromCol_ ;
			if (!embListPush_) { embSel_ = -1 ; embResults() ; return true ; }   // (las opciones de este mismo paso)
			EmbOpt back = embTrail_.back() ;
			embTrail_.pop_back() ;
			if (!embLv_.empty()) { embOpts_ = embLv_.back() ; embLv_.pop_back() ; }
			else embOptions(embTrail_.empty() ? 0 : &embTrail_.back()) ;
			embSel_ = -1 ;
			for (int i = 0; i < (int)embOpts_.size(); i++)
				if (embOpts_[i].path == back.path && embOpts_[i].tag == back.tag) embSel_ = i ;
			embResults() ;
			return true ;
		}
		return true ;
	}
	if ((mask == EPBM_LEFT || mask == EPBM_RIGHT) && on) {
		if (embSel_ < 0) embSel_ = mask == EPBM_RIGHT ? 0 : on - 1 ;
		else embSel_ = (embSel_ + (mask == EPBM_RIGHT ? 1 : on - 1)) % on ;
		embResults() ;
		return true ;
	}
	if (mask == EPBM_DOWN) {
		if (embSel_ < 0) {   // sin elegir arriba: a los sonidos del camino
			if (!embTrail_.empty() && n) { embList_ = true ; embListPush_ = false ; col_ = 1 ; selected_ = 0 ; schedulePreview() ; }
			return true ;
		}
		EmbOpt in = embOpts_[embSel_] ;
		embTrail_.push_back(in) ;
		embLv_.push_back(embOpts_) ;   // (este renglón se queda arriba, con lo elegido)
		embOptions(&embTrail_.back()) ;
		embSel_ = -1 ;
		embResults() ;
		if (embOpts_.empty()) {   // fin del embudo: ya son sonidos
			embList_ = true ;
			embListPush_ = true ;
			col_ = 1 ;
			selected_ = 0 ;
			schedulePreview() ;
		}
		return true ;
	}
	if (mask == EPBM_UP && !embTrail_.empty()) {
		EmbOpt back = embTrail_.back() ;
		embTrail_.pop_back() ;
		if (!embLv_.empty()) { embOpts_ = embLv_.back() ; embLv_.pop_back() ; }
		else embOptions(embTrail_.empty() ? 0 : &embTrail_.back()) ;
		embSel_ = -1 ;
		for (int i = 0; i < (int)embOpts_.size(); i++)
			if (embOpts_[i].path == back.path && embOpts_[i].tag == back.tag) embSel_ = i ;
		embResults() ;
		return true ;
	}
	return true ;
}

// soltó Select
void PresetDialog::embEnd() {
	emb_ = false ;
	isDirty_ = true ;
	if (embList_ && !entries_.empty()) {   // sobre un sonido: se carga
		std::string chosen = entries_[selected_].name ;
		size_t sl = chosen.rfind('/') ;
		folder_ = sl == std::string::npos ? std::string("") : chosen.substr(0, sl) ;
		std::string leaf = sl == std::string::npos ? chosen : chosen.substr(sl + 1) ;
		load() ;
		buildTree() ;
		selected_ = 0 ;
		for (size_t i = 0; i < entries_.size(); i++) if (entries_[i].name == leaf) selected_ = int(i) ;
		col_ = 1 ;
		embList_ = false ;
		if (!entries_.empty() && entries_[selected_].name == leaf) ProcessButtonMask(EPBM_A, true) ;
		return ;
	}
	embList_ = false ;
	const EmbOpt *o = embSel_ >= 0 && embSel_ < (int)embOpts_.size() ? &embOpts_[embSel_] :
	                  (!embTrail_.empty() ? &embTrail_.back() : 0) ;
	if (!o) {   // no eligió nada: como estaba
		folder_ = embFrom_ ;
		load() ;
		selected_ = entries_.empty() ? 0 : std::min(embFromSel_, (int)entries_.size() - 1) ;
		col_ = embFromCol_ ;
		return ;
	}
	EmbOpt go = *o ;
	if (go.tag >= 0) { allFolder_ = go.path ; tag_ = -1 ; setTag(go.tag) ; col_ = entries_.empty() ? 2 : 1 ; return ; }
	folder_ = go.path ;
	load() ;
	buildTree() ;
	col_ = entries_.empty() ? 0 : 1 ;
	if (col_ == 1) schedulePreview() ;
}

// trk2als: la marca de los que guardó el usuario
void PresetDialog::customBadge(int x, int y) {
	GUIColor bg = ColorOf(CD_BACKGROUND), yel = ColorOf(CD_HILITE1) ;
	FillRect(x, y, 64, 20, yel, 10) ;
	DrawText(x + 8, y + 4, "CUSTOM", bg, 0) ;
}

void PresetDialog::drawEmb() {
	const int PX = 8, PY = 8, PW = 624, PH = 464 ;
	DrawPanel(PX, PY, PW, PH) ;
	GUIColor bg = ColorOf(CD_BACKGROUND), fg = ColorOf(CD_NORMAL) ;
	GUIColor acc = ColorOf(CD_HILITE2), dim = Mix(bg, fg, 50), card = Mix(bg, fg, 10) ;
	GUIColor chipBg = Mix(bg, fg, 14), yel = ColorOf(CD_HILITE1) ;
	// "SEL" sostenido y cuántos
	FillRect(PX + PW - 24 - 64, 18, 64, 28, yel, 12) ;
	DrawText(PX + PW - 24 - 56, 24, "SEL", bg, 1) ;
	if (!entries_.empty() || embSel_ >= 0 || !embTrail_.empty()) {
		char b[16] ;
		snprintf(b, sizeof(b), "%d", (int)entries_.size()) ;
		DrawText(PX + PW - 24 - 64 - 12 - 16 * (int)strlen(b), 24, b, yel, 1) ;
	}
	// los renglones del embudo, de arriba hacia abajo: los ya elegidos (lo
	// elegido marcado, lo demás apagado) y, si no es el final, el de ahora
	int y = 18 ;
	const int RIGHT = PX + PW - 24 - 64 - 60 ;   // (deja lugar a SEL y al número en el primero)
	int levels = (int)embLv_.size() + (embList_ ? 0 : 1) ;
	for (int lv = 0; lv < levels; lv++) {
		bool past = lv < (int)embLv_.size() ;
		const std::vector<EmbOpt> &opts = past ? embLv_[lv] : embOpts_ ;
		const EmbOpt *pick = past ? &embTrail_[lv] : 0 ;
		int x = 24 ;
		int right = lv == 0 ? RIGHT : PX + PW - 24 ;
		for (int i = 0; i < (int)opts.size(); i++) {
			std::string l = opts[i].label ;
			bool star = opts[i].path == FAV ;
			if (star) l = "Favoritos" ;
			int w = 16 * (int)TextLen(l) + 24 + (star ? 22 : 0) ;
			if (x + w > right && x > 24) { x = 24 ; y += 38 ; right = PX + PW - 24 ; }
			bool chosen = past ? (opts[i].path == pick->path && opts[i].tag == pick->tag) : i == embSel_ ;
			GUIColor b0 = past ? (chosen ? Mix(bg, acc, 55) : Mix(bg, fg, 6)) : (chosen ? fg : chipBg) ;
			GUIColor t0 = past ? (chosen ? fg : Mix(bg, fg, 30)) : (chosen ? bg : fg) ;
			FillRect(x, y, w, 30, b0, 14) ;
			int tx = x + 12 ;
			if (star) { drawStar(tx, y + 7, t0) ; tx += 22 ; }
			DrawText(tx, y + 7, l.c_str(), t0, 1) ;
			x += w + 8 ;
		}
		y += 38 ;
	}
	y += 6 ;
	// los sonidos
	int n = (int)entries_.size() ;
	const int RH = 46, LX = 24, LW = PW - 32 ;
	int rows = (PY + PH - 50 - y) / RH ;
	if (rows < 1) rows = 1 ;
	if (n == 0) {
		const char *m = (embSel_ < 0 && embTrail_.empty()) ? "elige con < >" : "nada aqui" ;
		DrawText(PX + PW / 2 - 8 * (int)strlen(m), y + 40, m, dim, 1) ;
	}
	if (selected_ < top_) top_ = selected_ ;
	if (selected_ >= top_ + rows) top_ = selected_ - rows + 1 ;
	for (int i = 0; i < rows && top_ + i < n; i++) {
		const Entry &e = entries_[top_ + i] ;
		int ry = y + i * RH ;
		bool sel = embList_ && top_ + i == selected_ ;
		if (sel) { FillRect(LX, ry, LW, RH - 6, card, 8) ; FrameRect(LX, ry, LW, RH - 6, acc, 8, 2) ; }
		GUIColor c1 = kindColor(e.ptype, false), c2 = kindColor(e.ptype, true) ;
		if (!embList_) { c1 = Mix(bg, c1, 45) ; c2 = Mix(bg, c2, 45) ; }
		FillRect(LX + 8, ry + 5, 30, 30, c1, 6) ;
		FillRect(LX + 18, ry + 15, 20, 20, c2, 7) ;
		std::string nm = embLeaf(e.name) ;
		bool cus = InstrumentPresets::IsCustom(e.name) ;
		int mx = cus ? 25 : 30 ;
		if (TextLen(nm) > mx) nm = nm.substr(0, mx - 1) + ".." ;
		DrawText(LX + 50, ry + 4, nm.c_str(), embList_ ? fg : dim, 1) ;
		if (cus) customBadge(LX + 50 + 16 * TextLen(nm) + 10, ry + 2) ;
		std::string sub = e.name.substr(0, e.name.rfind('/') == std::string::npos ? 0 : e.name.rfind('/')) ;
		size_t s1 = sub.find('/') ;
		if (s1 != std::string::npos) sub = sub.substr(s1 + 1) ;
		for (size_t k = 0; (k = sub.find('/', k)) != std::string::npos; k += 3) sub.replace(k, 1, " / ") ;
		if (TextLen(sub) > 60) sub = ".." + sub.substr(sub.size() - 58) ;
		DrawText(LX + 50, ry + 24, sub.c_str(), dim, 0) ;
		if (isFav(e.name)) drawStar(LX + LW - 30, ry + 12, acc) ;
	}
	// el pie
	const int BY = PY + PH - 40 ;
	if (embList_) DrawText(32, BY + 9, "v^ recorre <sale", dim, 1) ;
	else DrawText(32, BY + 9, "<> elige v entra ^sale", dim, 1) ;
	const char *rel = embList_ ? "suelta SEL: carga" : "suelta SEL" ;
	DrawText(PX + PW - 24 - 16 * (int)TextLen(rel), BY + 9, rel, acc, 1) ;
}
