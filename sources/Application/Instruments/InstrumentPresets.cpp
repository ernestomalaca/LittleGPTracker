#include "Application/Mixer/MixerService.h"
#include "Application/Mixer/InsertFx.h"
#include "Application/Model/Mixer.h"
#include "InstrumentPresets.h"
#include <stdio.h>
#include <fstream>
#include "SampleInstrument.h"
#include "SamplePool.h"
#include "Externals/TinyXML/tinyxml.h"
#include "System/FileSystem/FileSystem.h"
#include "System/Console/Trace.h"
#include <algorithm>
#include <map>
#include <ctype.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>   // trk2als: (usleep, también fuera de Linux)

#define PRESET_DIR "root:presets"
#define PRESET_FILE "preset.xml"

// parámetros que dependen del proyecto: no viajan en el preset
static bool skipParam(const char *name) {
	return !strcmp(name, "table") || !strcmp(name, "table automation") ;
}

static bool copyFile(const std::string &from, const std::string &to) {
	FileSystem *fs = FileSystem::GetInstance() ;
	I_File *fin = fs->Open(from.c_str(), "r") ;
	if (!fin) return false ;
	I_File *fout = fs->Open(to.c_str(), "w") ;
	if (!fout) {
		fin->Close() ;
		delete fin ;
		return false ;
	}
	fin->Seek(0, SEEK_END) ;
	long size = fin->Tell() ;
	fin->Seek(0, SEEK_SET) ;
	char buffer[4096] ;
	while (size > 0) {
		int n = size > (long)sizeof(buffer) ? (int)sizeof(buffer) : (int)size ;
		fin->Read(buffer, 1, n) ;
		fout->Write(buffer, 1, n) ;
		size -= n ;
	}
	fin->Close() ;
	fout->Close() ;
	delete fin ;
	delete fout ;
	return true ;
}

// Path con alias ("root:...") no sabe si existe: hay que resolverlo antes
static Path resolved(const Path &p) {
	return Path(p.GetPath()) ;
}

static bool isWav(const std::string &n) {
	if (n.size() < 5) return false ;
	std::string e = n.substr(n.size() - 4) ;
	for (size_t i = 0; i < e.size(); i++) e[i] = tolower(e[i]) ;
	return e == ".wav" ;
}

static Path presetPath(const std::string &name) {
	// "Drums/KICK1": una carpeta por cada parte
	Path p(PRESET_DIR) ;
	size_t start=0 ;
	while (start<name.size()) {
		size_t slash=name.find('/',start) ;
		std::string part=name.substr(start,slash==std::string::npos?std::string::npos:slash-start) ;
		if (!part.empty()) p=p.Descend(part) ;
		if (slash==std::string::npos) break ;
		start=slash+1 ;
	}
	return resolved(p) ;
}


// trk2als: en orden alfabético como se lee (sin mayúsculas ni acentos: "Órganos"
// va entre la N y la P, no al final)
static std::string sortKey(const std::string &n) {
	std::string k ;
	for (size_t i=0;i<n.size();i++) {
		unsigned char c=(unsigned char)n[i] ;
		if (c==0xC3 && i+1<n.size()) {
			unsigned char d=(unsigned char)n[i+1] ;
			const char *from="\x81\x89\x8D\x93\x9A\x91\xA1\xA9\xAD\xB3\xBA\xB1\x9C\xBC" ;
			const char *to="aeiounaeiounuu" ;
			const char *f=strchr(from,(char)d) ;
			if (f && d) { k+=to[f-from] ; if (d==0x91 || d==0xB1) k+='~' ; i++ ; continue ; }
		}
		k+=(char)((c>='A' && c<='Z')?c-'A'+'a':c) ;
	}
	return k ;
}
static bool byName(const std::string &a,const std::string &b) {
	std::string ka=sortKey(a), kb=sortKey(b) ;
	return ka!=kb?ka<kb:a<b ;
}

/************************************************************
 trk2als: etiquetas (y borrar)
 ************************************************************/

static int tagCacheGen = 0 ;   // cambia al guardar o borrar: se vuelve a leer
struct TagInfo { int tag, kind, gen ; bool custom ; } ;
static std::map<std::string, TagInfo> &tagCache() {
	static std::map<std::string, TagInfo> c ;
	return c ;
}

const char *InstrumentPresets::TagName(int tag) {
	static const char *names[TAG_COUNT] = {"bass", "lead", "pluck", "keys", "pad", "chord", "fx", "other"} ;
	return tag >= 0 && tag < TAG_COUNT ? names[tag] : "" ;
}

// los de fábrica (sin etiqueta): por su carpeta ("Sintes/DX/Bajos/...")
static int tagFromFolder(const std::string &name) {
	std::string low = sortKey(name) ;
	struct M { const char *word ; int tag ; } ms[] = {
		{"/bajos/", 0}, {"/metales/", 1}, {"/pulsadas/", 2}, {"/pianos/", 3}, {"/organos/", 3},
		{"/campanas/", 3}, {"/pads/", 4}, {"/cuerdas/", 4}, {"/raros/", 6},
		{"/analogos/", 1}, {"/percusion/", 6},   // (los análogos del DX: lead; su percusión: fx)
		{"/bass/", 0}, {"/lead/", 1}, {"/pluck/", 2}, {"/keys/", 3}, {"/pad/", 4}, {"/chord/", 5}, {"/fx/", 6},
	} ;
	low = "/" + low ;
	for (size_t i = 0; i < sizeof(ms) / sizeof(ms[0]); i++)
		if (low.find(ms[i].word) != std::string::npos) return ms[i].tag ;
	return InstrumentPresets::TAG_OTHER ;
}

static bool tagLookup(const std::string &name, int &tag, int &kind, bool *custom = 0) {
	std::map<std::string, TagInfo> &c = tagCache() ;
	std::map<std::string, TagInfo>::iterator it = c.find(name) ;
	if (it != c.end() && it->second.gen == tagCacheGen) {
		tag = it->second.tag ; kind = it->second.kind ;
		if (custom) *custom = it->second.custom ;
		return true ;
	}
	InstrumentPresets::Info info ;
	if (!InstrumentPresets::Describe(name, info)) return false ;
	kind = info.kind ;
	tag = kind == InstrumentPresets::PK_KIT ? -1 : (info.tag >= 0 ? info.tag : tagFromFolder(name)) ;
	TagInfo ti ;
	ti.tag = tag ; ti.kind = kind ; ti.gen = tagCacheGen ; ti.custom = info.custom ;
	c[name] = ti ;
	if (custom) *custom = info.custom ;
	return true ;
}

bool InstrumentPresets::IsCustom(const std::string &name) {
	int tag, kind ;
	bool cus = false ;
	if (IsLib(name)) return false ;
	return tagLookup(name, tag, kind, &cus) && cus ;
}

bool InstrumentPresets::CanEdit(const std::string &p) {
	if (p.empty() || p[0] == '*' || IsLib(p)) return false ;
	std::string k = sortKey(p + "/") ;
	if (k.find("sintes/dx/") == 0) return Exists(p) && IsCustom(p) ;   // (de fábrica, salvo lo tuyo)
	return true ;
}

const char *InstrumentPresets::UserFolder() { return "User" ; }

bool InstrumentPresets::IsUser(const std::string &p) {
	const std::string u = UserFolder() ;
	return p == u || (p.size() > u.size() && p.compare(0, u.size(), u) == 0 && p[u.size()] == '/') ;
}

void (*&InstrumentPresets::FavMoved())(const std::string &, const std::string &) {
	static void (*cb)(const std::string &, const std::string &) = 0 ;
	return cb ;
}

// (el nombre de un archivo o carpeta, sin lo que rompe rutas)
static std::string cleanLeaf(const std::string &s) {
	std::string o ;
	for (size_t i = 0; i < s.size(); i++) o += (s[i] == '/' || s[i] == '\\') ? '-' : s[i] ;
	while (!o.empty() && o[0] == '.') o.erase(0, 1) ;
	return o ;
}

static bool moveDir(const std::string &from, const std::string &to) {
	bool ok = rename(presetPath(from).GetPath().c_str(), presetPath(to).GetPath().c_str()) == 0 ;
	if (ok) InstrumentPresets::AddRedirect(from, to) ;
	return ok ;
}

static std::vector<std::pair<std::string, std::string> > &redirects() {
	static std::vector<std::pair<std::string, std::string> > r ;
	static bool loaded = false ;
	if (!loaded) {
		loaded = true ;
		std::ifstream in(Path(PRESET_DIR "/.rutas.txt").GetPath().c_str()) ;
		std::string line ;
		while (std::getline(in, line)) {
			if (!line.empty() && line[line.size() - 1] == '\r') line.erase(line.size() - 1) ;
			size_t t = line.find('\t') ;
			if (t != std::string::npos) r.push_back(std::make_pair(line.substr(0, t), line.substr(t + 1))) ;
		}
	}
	return r ;
}

void InstrumentPresets::AddRedirect(const std::string &from, const std::string &to) {
	redirects().push_back(std::make_pair(from, to)) ;
	std::ofstream out(Path(PRESET_DIR "/.rutas.txt").GetPath().c_str(), std::ios::app) ;
	out << from << "\t" << to << "\n" ;
}

std::string InstrumentPresets::Redirect(const std::string &key) {
	const std::string pre = PRESET_DIR "/" ;
	if (key.compare(0, pre.size(), pre) != 0) return key ;
	std::string k = key.substr(pre.size()) ;
	std::vector<std::pair<std::string, std::string> > &r = redirects() ;
	std::vector<std::string> seen(1, k) ;
	for (int pass = 0; pass < 12; pass++) {   // (pudo moverse varias veces, y regresar)
		bool hit = false ;
		for (size_t i = r.size(); i-- > 0;) {   // (lo último primero)
			const std::string &f = r[i].first ;
			if (k.size() > f.size() && k.compare(0, f.size(), f) == 0 && k[f.size()] == '/') {
				std::string nk = r[i].second + k.substr(f.size()) ;
				if (std::find(seen.begin(), seen.end(), nk) != seen.end()) continue ;
				k = nk ;
				hit = true ;
				break ;
			}
		}
		if (!hit) break ;
		seen.push_back(k) ;
		if (presetPath(k).Exists()) return pre + k ;
	}
	return pre + k ;
}

static void ensureFolder(const std::string &name) {
	FileSystem *fs = FileSystem::GetInstance() ;
	Path root = resolved(Path(PRESET_DIR)) ;
	if (!root.Exists()) fs->MakeDir(root.GetPath().c_str()) ;
	std::string acc ;
	size_t start = 0 ;
	while (start <= name.size()) {
		size_t sl = name.find('/', start) ;
		acc = name.substr(0, sl == std::string::npos ? name.size() : sl) ;
		Path p = presetPath(acc) ;
		if (!p.Exists()) fs->MakeDir(p.GetPath().c_str()) ;
		if (sl == std::string::npos) break ;
		start = sl + 1 ;
	}
}

static std::string freeLeaf(const std::string &folder, const std::string &leaf) {
	std::string pre = folder.empty() ? "" : folder + "/" ;
	if (!presetPath(pre + leaf).Exists()) return leaf ;
	for (int i = 1; i < 1000; i++) {
		char n[16] ;
		snprintf(n, sizeof(n), "-%d", i) ;
		if (!presetPath(pre + leaf + n).Exists()) return leaf + n ;
	}
	return leaf ;
}

std::string InstrumentPresets::RenameItem(const std::string &path, const std::string &leaf) {
	std::string l = cleanLeaf(leaf) ;
	if (!CanEdit(path) || l.empty()) return "" ;
	size_t sl = path.rfind('/') ;
	std::string folder = path.substr(0, sl) ;
	if (path.substr(sl + 1) == l) return path ;
	std::string to = folder + "/" + freeLeaf(folder, l) ;
	if (!moveDir(path, to)) return "" ;
	tagCacheGen++ ;
	if (FavMoved()) FavMoved()(path, to) ;
	return to ;
}

std::string InstrumentPresets::MoveItem(const std::string &path, const std::string &folder) {
	if (!CanEdit(path) || !CanEdit(folder)) return "" ;
	if (folder == path || folder.compare(0, path.size() + 1, path + "/") == 0) return "" ;   // (dentro de sí mismo no)
	size_t sl = path.rfind('/') ;
	if (path.substr(0, sl) == folder) return path ;
	ensureFolder(folder) ;
	std::string to = folder + "/" + freeLeaf(folder, path.substr(sl + 1)) ;
	if (!moveDir(path, to)) return "" ;
	tagCacheGen++ ;
	if (FavMoved()) FavMoved()(path, to) ;
	return to ;
}

static void removeTree(const Path &p) {
	FileSystem *fs = FileSystem::GetInstance() ;
	I_Dir *dir = fs->Open(p.GetPath().c_str()) ;
	if (dir) {
		dir->GetContent((char *)"*") ;
		IteratorPtr<Path> it(dir->GetIterator()) ;
		std::vector<Path> files, dirs ;
		for (it->Begin(); !it->IsDone(); it->Next()) {
			Path c = it->CurrentItem() ;
			std::string n = c.GetName() ;
			if (n == "." || n == "..") continue ;
			if (c.IsDirectory()) dirs.push_back(c) ; else files.push_back(c) ;
		}
		delete dir ;
		for (size_t i = 0; i < files.size(); i++) fs->Delete(files[i].GetPath().c_str()) ;
		for (size_t i = 0; i < dirs.size(); i++) removeTree(dirs[i]) ;
	}
	fs->Delete(p.GetPath().c_str()) ;
}

bool InstrumentPresets::RemoveFolder(const std::string &path) {
	if (!CanEdit(path) || path.find('/') == std::string::npos) return false ;   // (las categorías no)
	Path p = presetPath(path) ;
	if (!p.Exists()) return false ;
	removeTree(p) ;
	tagCacheGen++ ;
	return !p.Exists() ;
}

bool InstrumentPresets::FolderExists(const std::string &folder) {
	return presetPath(folder).Exists() ;
}

int InstrumentPresets::CountIn(const std::string &folder) {
	std::vector<std::string> folders, presets ;
	ListFolder(folder, folders, presets) ;
	int n = (int)presets.size() ;
	for (size_t i = 0; i < folders.size(); i++) n += CountIn(folder + "/" + folders[i]) ;
	return n ;
}

bool InstrumentPresets::SetTag(const std::string &name, int tag) {
	static const char *tags[8] = {"bass", "lead", "pluck", "keys", "pad", "chord", "fx", "other"} ;
	if (!CanEdit(name) || tag < 0 || tag >= TAG_COUNT) return false ;
	std::string file = presetPath(name).Descend(PRESET_FILE).GetPath() ;
	TiXmlDocument doc(file) ;
	if (!doc.LoadFile()) return false ;
	TiXmlElement *top = doc.FirstChildElement("LGPTPRESET") ;
	TiXmlElement *data = top ? top->FirstChildElement("INSTRUMENT") : 0 ;
	if (!data) return false ;
	TiXmlElement *found = 0 ;
	for (TiXmlElement *p = data->FirstChildElement("PARAM"); p; p = p->NextSiblingElement("PARAM")) {
		const char *n = p->Attribute("NAME") ;
		if (n && !strcmp(n, "s tag")) { found = p ; break ; }
	}
	if (found) found->SetAttribute("VALUE", tags[tag]) ;
	else {
		TiXmlElement p("PARAM") ;
		p.SetAttribute("NAME", "s tag") ;
		p.SetAttribute("VALUE", tags[tag]) ;
		data->InsertEndChild(p) ;
	}
	bool ok = doc.SaveFile() ;
	tagCacheGen++ ;
	return ok ;
}

bool InstrumentPresets::UndoUser() {
	std::string user = UserFolder() ;
	if (!presetPath(user).Exists()) return false ;
	std::vector<std::pair<std::string, std::string> > r = redirects() ;   // (copia: moveDir agrega)
	std::vector<std::pair<std::string, std::string> > moved ;
	for (size_t i = r.size(); i-- > 0;) {
		const std::string &from = r[i].first, &to = r[i].second ;
		if (!IsUser(to) || IsUser(from)) continue ;
		if (!presetPath(to).Exists() || presetPath(from).Exists()) continue ;
		size_t sl = from.rfind('/') ;
		if (sl != std::string::npos) ensureFolder(from.substr(0, sl)) ;
		if (moveDir(to, from)) moved.push_back(std::make_pair(to, from)) ;
	}
	if (CountIn(user) == 0) removeTree(presetPath(user)) ;   // (ya vacía: fuera)
	tagCacheGen++ ;
	if (!moved.empty()) {   // los favoritos, de regreso
		std::string favFile = Path("bin:favoritos.txt").GetPath() ;
		std::ifstream in(favFile.c_str()) ;
		std::vector<std::string> lines ;
		std::string line ;
		while (std::getline(in, line)) {
			while (!line.empty() && (line[line.size() - 1] == '\r' || line[line.size() - 1] == ' ')) line.erase(line.size() - 1) ;
			if (line.empty()) continue ;
			for (size_t m = 0; m < moved.size(); m++) {
				const std::string &f = moved[m].first ;
				if (line == f || line.compare(0, f.size() + 1, f + "/") == 0) { line = moved[m].second + line.substr(f.size()) ; break ; }
			}
			lines.push_back(line) ;
		}
		in.close() ;
		if (!lines.empty()) {
			std::ofstream out(favFile.c_str()) ;
			for (size_t i = 0; i < lines.size(); i++) out << lines[i] << "\n" ;
		}
	}
	Trace::Log("PRESETS", "de User a su lugar: %d cosas", (int)moved.size()) ;
	return !moved.empty() ;
}

bool InstrumentPresets::MigrateToUser() {
	Path root = resolved(Path(PRESET_DIR)) ;
	if (!root.Exists()) return false ;
	std::string user = UserFolder() ;
	if (presetPath(user).Exists()) return false ;   // (ya se hizo)
	FileSystem::GetInstance()->MakeDir(presetPath(user).GetPath().c_str()) ;
	std::vector<std::pair<std::string, std::string> > moved ;
	std::vector<std::string> folders, presets ;
	ListFolder("", folders, presets) ;
	for (size_t i = 0; i < presets.size(); i++)   // (los sueltos de la raíz)
		if (moveDir(presets[i], user + "/" + presets[i])) moved.push_back(std::make_pair(presets[i], user + "/" + presets[i])) ;
	for (size_t i = 0; i < folders.size(); i++) {
		const std::string &r = folders[i] ;
		if (r == user) continue ;
		std::vector<std::string> fo, pr ;
		ListFolder(r, fo, pr) ;
		std::vector<std::string> all(fo) ;
		all.insert(all.end(), pr.begin(), pr.end()) ;
		for (size_t k = 0; k < all.size(); k++) {
			std::string from = r + "/" + all[k] ;
			if (sortKey(from + "/").find("sintes/dx/") == 0 || IsLib(from)) {   // (de fábrica)
				// ...pero lo que guardó el usuario ahí adentro (con la marca) sí se va
				struct D {
					static void walk(const std::string &f, std::vector<std::string> &o, int d) {
						std::vector<std::string> fo, pr ;
						InstrumentPresets::ListFolder(f, fo, pr) ;
						for (size_t i = 0; i < pr.size(); i++) {
							InstrumentPresets::Info inf ;
							if (InstrumentPresets::Describe(f + "/" + pr[i], inf) && inf.custom) o.push_back(f + "/" + pr[i]) ;
						}
						if (d < 5) for (size_t i = 0; i < fo.size(); i++) walk(f + "/" + fo[i], o, d + 1) ;
					}
				} ;
				std::vector<std::string> mine ;
				if (!IsLib(from)) {
					if (Exists(from)) { Info inf ; if (Describe(from, inf) && inf.custom) mine.push_back(from) ; }
					else D::walk(from, mine, 0) ;
				}
				for (size_t m = 0; m < mine.size(); m++) {
					std::string to = user + "/" + mine[m] ;
					ensureFolder(to.substr(0, to.rfind('/'))) ;
					if (moveDir(mine[m], to)) moved.push_back(std::make_pair(mine[m], to)) ;
				}
				continue ;
			}
			ensureFolder(user + "/" + r) ;
			std::string to = user + "/" + from ;
			if (moveDir(from, to)) moved.push_back(std::make_pair(from, to)) ;
			else Trace::Log("PRESETS", "no se pudo mover %s a User", from.c_str()) ;
		}
	}
	tagCacheGen++ ;
	// los favoritos, a sus rutas nuevas
	if (!moved.empty()) {
		std::string favFile = Path("bin:favoritos.txt").GetPath() ;
		std::ifstream in(favFile.c_str()) ;
		std::vector<std::string> lines ;
		std::string line ;
		while (std::getline(in, line)) {
			while (!line.empty() && (line[line.size() - 1] == '\r' || line[line.size() - 1] == ' ')) line.erase(line.size() - 1) ;
			if (line.empty()) continue ;
			for (size_t m = 0; m < moved.size(); m++) {
				const std::string &f = moved[m].first ;
				if (line == f || line.compare(0, f.size() + 1, f + "/") == 0) { line = moved[m].second + line.substr(f.size()) ; break ; }
			}
			lines.push_back(line) ;
		}
		in.close() ;
		if (!lines.empty()) {
			std::ofstream out(favFile.c_str()) ;
			for (size_t i = 0; i < lines.size(); i++) out << lines[i] << "\n" ;
		}
	}
	Trace::Log("PRESETS", "a User: %d cosas", (int)moved.size()) ;
	return !moved.empty() ;
}

int InstrumentPresets::TagOf(const std::string &name) {
	int tag, kind ;
	if (IsLib(name)) return TAG_OTHER ;
	return tagLookup(name, tag, kind) ? tag : (int)TAG_OTHER ;
}

static void listTagged(const std::string &folder, int tag, int kind, std::vector<std::string> &out) {
	std::vector<std::string> folders, presets ;
	InstrumentPresets::ListFolder(folder, folders, presets) ;
	for (size_t i = 0; i < presets.size(); i++) {
		std::string n = folder.empty() ? presets[i] : folder + "/" + presets[i] ;
		int t, k ;
		if (!tagLookup(n, t, k) || t < 0) continue ;   // (los kits no)
		if (kind >= 0 && k != kind) continue ;
		if (tag >= 0 && t != tag) continue ;
		out.push_back(n) ;
	}
	for (size_t i = 0; i < folders.size(); i++) {
		if (folder.empty() && folders[i] == InstrumentPresets::KindFolder(InstrumentPresets::PK_KIT)) continue ;
		listTagged(folder.empty() ? folders[i] : folder + "/" + folders[i], tag, kind, out) ;
	}
}

static bool byLeaf(const std::string &a, const std::string &b) {
	size_t pa = a.rfind('/'), pb = b.rfind('/') ;
	return byName(pa == std::string::npos ? a : a.substr(pa + 1), pb == std::string::npos ? b : b.substr(pb + 1)) ;
}

void InstrumentPresets::ListByTag(int tag, int kind, std::vector<std::string> &out) {
	out.clear() ;
	listTagged("", tag, kind, out) ;
	std::stable_sort(out.begin(), out.end(), byLeaf) ;
}

static void listKitsIn(const std::string &folder, std::vector<std::string> &out, int depth) {
	std::vector<std::string> folders, presets ;
	InstrumentPresets::ListFolder(folder, folders, presets) ;
	for (size_t i = 0; i < presets.size(); i++) out.push_back(folder + "/" + presets[i]) ;
	if (depth < 3) for (size_t i = 0; i < folders.size(); i++) listKitsIn(folder + "/" + folders[i], out, depth + 1) ;
}

// trk2als: los kits que hay dentro de User (estén en la carpeta que estén)
static void userKind(const std::string &folder, int kind, std::vector<std::string> &out, int depth) {
	std::vector<std::string> folders, presets ;
	InstrumentPresets::ListFolder(folder, folders, presets) ;
	for (size_t i = 0; i < presets.size(); i++) {
		std::string p = folder + "/" + presets[i] ;
		if (InstrumentPresets::KindOf(p) == kind) out.push_back(p) ;
	}
	if (depth < 5) for (size_t i = 0; i < folders.size(); i++) userKind(folder + "/" + folders[i], kind, out, depth + 1) ;
}

void InstrumentPresets::ListKits(std::vector<std::string> &out) {
	out.clear() ;
	listKitsIn(KindFolder(PK_KIT), out, 0) ;
	userKind(UserFolder(), PK_KIT, out, 0) ;
	std::stable_sort(out.begin(), out.end(), byLeaf) ;
}

bool InstrumentPresets::CanRemove(const std::string &name) {
	if (name.empty() || IsLib(name) || !Exists(name)) return false ;
	return CanEdit(name) ;   // (los de fábrica no; lo tuyo dentro de DX sí)
}

bool InstrumentPresets::Remove(const std::string &name) {
	if (!CanRemove(name)) return false ;
	Path folder = presetPath(name) ;
	FileSystem *fs = FileSystem::GetInstance() ;
	I_Dir *dir = fs->Open(folder.GetPath().c_str()) ;
	if (dir) {   // lo de adentro (preset.xml, sus .wav, la muestra)
		dir->GetContent((char *)"*") ;
		IteratorPtr<Path> it(dir->GetIterator()) ;
		std::vector<std::string> files ;
		for (it->Begin(); !it->IsDone(); it->Next()) {
			Path p = it->CurrentItem() ;
			std::string n = p.GetName() ;
			if (n == "." || n == ".." || p.IsDirectory()) continue ;
			files.push_back(p.GetPath()) ;
		}
		delete dir ;
		for (size_t i = 0; i < files.size(); i++) fs->Delete(files[i].c_str()) ;
	}
	fs->Delete(folder.GetPath().c_str()) ;   // (la carpeta, ya vacía)
	tagCacheGen++ ;
	return !folder.Exists() ;
}

std::string &InstrumentPresets::LastFolder() {
	static std::string last ;
	return last ;
}

void InstrumentPresets::ListFolder(const std::string &folder, std::vector<std::string> &folders,
                                   std::vector<std::string> &presets) {
	folders.clear() ;
	presets.clear() ;
	Path root=presetPath(folder) ;
	if (!root.Exists()) return ;
	I_Dir *dir=FileSystem::GetInstance()->Open(root.GetPath().c_str()) ;
	if (!dir) return ;
	dir->GetContent((char *)"*") ;
	IteratorPtr<Path> it(dir->GetIterator()) ;
	for (it->Begin(); !it->IsDone(); it->Next()) {
		Path p=it->CurrentItem() ;
		std::string n=p.GetName() ;
		if (n.empty() || n[0]=='.' || !p.IsDirectory()) continue ;
		if (Path(p).Descend(PRESET_FILE).Exists()) presets.push_back(n) ;
		else folders.push_back(n) ;
	}
	delete dir ;
	std::sort(folders.begin(),folders.end(),byName) ;
	std::sort(presets.begin(),presets.end(),byName) ;
}

std::vector<std::string> InstrumentPresets::List() {
	std::vector<std::string> names ;
	Path root = resolved(Path(PRESET_DIR)) ;
	if (!root.Exists()) return names ;
	I_Dir *dir = FileSystem::GetInstance()->Open(root.GetPath().c_str()) ;
	if (!dir) return names ;
	dir->GetContent((char *)"*") ;
	IteratorPtr<Path> it(dir->GetIterator()) ;
	for (it->Begin(); !it->IsDone(); it->Next()) {
		Path p = it->CurrentItem() ;
		std::string n = p.GetName() ;
		if (n.empty() || n[0] == '.') continue ;
		if (p.IsDirectory() && Path(p).Descend(PRESET_FILE).Exists()) {
			names.push_back(n) ;
		}
	}
	delete dir ;
	std::sort(names.begin(), names.end(),byName) ;
	return names ;
}

bool InstrumentPresets::Exists(const std::string &name) {
	return presetPath(name).Descend(PRESET_FILE).Exists() ;
}

std::string InstrumentPresets::FreeName(const std::string &folder, const std::string &name) {
	std::string base = name ;
	size_t sp = base.find_last_of(' ') ;
	if (sp != std::string::npos && sp + 1 < base.size() && base.find_first_not_of("0123456789", sp + 1) == std::string::npos)
		base = base.substr(0, sp) ;   // ("El espanto 2" -> "El espanto")
	std::string pre = folder.empty() ? "" : folder + "/" ;
	for (int i = 2; i < 1000; i++) {
		char n[16] ;
		snprintf(n, sizeof(n), " %d", i) ;
		if (!Exists(pre + base + n)) return base + n ;
	}
	return base ;
}

std::string InstrumentPresets::CustomName(const std::string &folder, const std::string &name) {
	std::string base = name ;
	size_t dash = base.find_last_of('-') ;
	if (dash != std::string::npos && dash > 0 && dash + 1 < base.size() && base.find_first_not_of("0123456789", dash + 1) == std::string::npos)
		base = base.substr(0, dash) ;   // ("El espanto-2" -> "El espanto")
	std::string pre = folder.empty() ? "" : folder + "/" ;
	for (int i = 1; i < 1000; i++) {
		char n[16] ;
		snprintf(n, sizeof(n), "-%d", i) ;
		if (!Exists(pre + base + n)) return base + n ;
	}
	return base ;
}

std::string InstrumentPresets::SuggestedName(SampleInstrument *instr) {
	int index = instr->GetSampleIndex() ;
	if (index < 0) return "preset" ;
	std::string n = SamplePool::GetInstance()->GetNameList()[index] ;
	if (instr->IsZoned()) n = instr->ZoneSetName() ;   // soundfont: "marimba" 
	if (instr->IsKit() && *instr->FindVariable(SIP_S_KITNAME)->GetString())
		n = instr->FindVariable(SIP_S_KITNAME)->GetString() ;   // kit: su nombre
	size_t dot = n.find_last_of('.') ;
	if (dot != std::string::npos) n = n.substr(0, dot) ;
	// solo lo que se puede escribir con el teclado de la consola
	std::string out ;
	for (size_t i = 0; i < n.size(); i++) {
		char c = n[i] ;
		if (c >= 'a' && c <= 'z') c = c - 'a' + 'A' ;
		if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) out += c ;
		else if (c == '_' || c == '-' || c == ' ') out += '_' ;
	}
	if (out.empty()) out = "PRESET" ;
	return out ;
}

bool InstrumentPresets::Save(SampleInstrument *instr, const std::string &name, int fxTrack, bool fx, bool sends) {
	if (name.empty()) return false ;
	FileSystem *fs = FileSystem::GetInstance() ;
	Path root = resolved(Path(PRESET_DIR)) ;
	if (!root.Exists() && fs->MakeDir(root.GetPath().c_str()).Failed()) {
		Trace::Error("No se pudo crear %s", root.GetPath().c_str()) ;
		return false ;
	}
	// las carpetas de la categoría ("Drums/Kicks/...") si faltan
	for (size_t slash=name.find('/'); slash!=std::string::npos; slash=name.find('/',slash+1)) {
		Path cat=presetPath(name.substr(0,slash)) ;
		if (!cat.Exists()) fs->MakeDir(cat.GetPath().c_str()) ;
	}
	Path folder = presetPath(name) ;
	if (!folder.Exists() && fs->MakeDir(folder.GetPath().c_str()).Failed()) {
		Trace::Error("No se pudo crear %s", folder.GetPath().c_str()) ;
		return false ;
	}

	// la copia del sample va junto al preset (en un soundfont, la de cada zona)
	std::vector<std::string> samples ;
	int index = instr->GetSampleIndex() ;
	if (index >= 0) samples.push_back(SamplePool::GetInstance()->GetNameList()[index]) ;
	if (instr->IsZoned()) {
		const std::vector<ZoneSource::Zone> &zones = instr->Zones() ;
		for (size_t i = 0; i < zones.size(); i++) {
			if (std::find(samples.begin(), samples.end(), zones[i].name) == samples.end())
				samples.push_back(zones[i].name) ;
		}
	}
	for (size_t i = 0; i < samples.size(); i++) {
		Path src(SamplePool::GetInstance()->SourcePath(SamplePool::GetInstance()->IndexOf(samples[i].c_str()))) ;
		Path dst = Path(folder).Descend(samples[i]) ;
		if (src.GetPath() == dst.GetPath()) continue ;   // ya vive ahí (se actualiza el preset)
		if (!copyFile(src.GetPath(), dst.GetPath())) {
			Trace::Error("No se pudo copiar %s", src.GetPath().c_str()) ;
			return false ;
		}
	}

	if (instr->IsKit()) {   // el kit se llama como su preset
		size_t sl = name.find_last_of('/') ;
		instr->FindVariable(SIP_S_KITNAME)->SetString((sl == std::string::npos ? name : name.substr(sl + 1)).c_str()) ;
	}
	Path file = Path(folder).Descend(PRESET_FILE) ;
	TiXmlDocument doc(file.GetPath()) ;
	TiXmlElement top("LGPTPRESET") ;
	top.SetAttribute("VERSION", "1") ;
	top.SetAttribute("CUSTOM", "1") ;   // trk2als: lo guardó el usuario (los de fábrica no)
	TiXmlElement data("INSTRUMENT") ;
	data.SetAttribute("TYPE", "SAMPLE") ;
	IteratorPtr<Variable> it(instr->GetIterator()) ;
	for (it->Begin(); !it->IsDone(); it->Next()) {
		Variable &v = it->CurrentItem() ;
		if (skipParam(v.GetName())) continue ;
		TiXmlElement param("PARAM") ;
		param.SetAttribute("NAME", v.GetName()) ;
		param.SetAttribute("VALUE", v.GetString()) ;
		data.InsertEndChild(param) ;
	}
	top.InsertEndChild(data) ;
	// trk2als: los FX y los envíos de la pista (los FX solo si hay alguno)
	if (fxTrack >= 0 && fxTrack < Mixer::FX_CHAINS && (fx || sends)) {
		Mixer *mx = Mixer::GetInstance() ;
		TiXmlElement trk("TRACK") ;
		bool any = false ;
		if (fx && (mx->GetFxType(fxTrack, 0) || mx->GetFxType(fxTrack, 1))) {
			for (int k = 0; k < 2; k++) {
				TiXmlElement f("FX") ;
				f.SetAttribute("SLOT", k) ;
				f.SetAttribute("TYPE", mx->GetFxType(fxTrack, k)) ;
				f.SetAttribute("OFF", mx->GetFxOff(fxTrack, k) ? 1 : 0) ;
				char b[96] ;
				snprintf(b, sizeof(b), "%d,%d,%d,%d,%d,%d", mx->GetFxPar(fxTrack, k, 0), mx->GetFxPar(fxTrack, k, 1),
				         mx->GetFxPar(fxTrack, k, 2), mx->GetFxPar(fxTrack, k, 3), mx->GetFxPar(fxTrack, k, 4), mx->GetFxPar(fxTrack, k, 5)) ;
				f.SetAttribute("P", b) ;
				trk.InsertEndChild(f) ;
			}
			any = true ;
		}
		if (sends && fxTrack < SONG_CHANNEL_COUNT) {
			TiXmlElement s("SENDS") ;
			s.SetAttribute("ECO", mx->GetSend(0, fxTrack)) ;
			s.SetAttribute("REV", mx->GetSend(1, fxTrack)) ;
			trk.InsertEndChild(s) ;
			any = true ;
		}
		if (any) top.InsertEndChild(trk) ;
	}
	doc.InsertEndChild(top) ;
	tagCacheGen++ ;   // (la etiqueta de este pudo cambiar)
	return doc.SaveFile() ;
}

bool InstrumentPresets::Load(SampleInstrument *instr, const std::string &name) {
	if (IsLib(name)) {   // trk2als: un .wav de la samplelib: el instrumento de sample con ese archivo
		Path p = LibPath(name) ;
		if (!isWav(name) || !p.Exists()) return false ;
		int idx = SamplePool::GetInstance()->Acquire(p) ;
		if (idx < 0) return false ;
		instr->Purge() ;
		instr->SetZones("") ;
		instr->AssignSample(idx) ;
		return true ;
	}
	Path folder = presetPath(name) ;
	Path file = Path(folder).Descend(PRESET_FILE) ;
	TiXmlDocument doc(file.GetPath()) ;
	if (!doc.LoadFile()) {
		Trace::Error("No se pudo leer %s", file.GetPath().c_str()) ;
		return false ;
	}
	TiXmlElement *top = doc.FirstChildElement("LGPTPRESET") ;
	TiXmlElement *data = top ? top->FirstChildElement("INSTRUMENT") : 0 ;
	if (!data) return false ;

	// primero el sample: si el proyecto no lo tiene, se copia desde el preset
	std::string sample, zones ;
	bool synth = false ;
	for (TiXmlElement *p = data->FirstChildElement("PARAM"); p; p = p->NextSiblingElement("PARAM")) {
		const char *n = p->Attribute("NAME") ;
		const char *v = p->Attribute("VALUE") ;
		if (n && v && !strcmp(n, "sample")) sample = v ;
		if (n && v && !strcmp(n, "s zones")) zones = v ;
		if (n && v && !strcmp(n, "s mode") && !strcmp(v, "sinte")) synth = true ;
	}
	// trk2als: un sinte no lee su sample (si el preset trae uno, es de antes): no hace falta
	if (synth && zones.empty()) sample = "" ;
	SamplePool *pool = SamplePool::GetInstance() ;
	// trk2als: cada .wav del preset se usa desde su carpeta (sin copiarlo al
	// proyecto); si en el proyecto otro sample se llama igual, entra con
	// otro nombre y las zonas se reescriben con ese nombre
	std::string newZones ;
	if (!zones.empty()) {
		size_t pos = 0 ;
		while (pos < zones.size()) {
			size_t end = zones.find(';', pos) ;
			if (end == std::string::npos) end = zones.size() ;
			std::string item = zones.substr(pos, end - pos) ;
			pos = end + 1 ;
			size_t comma = std::string::npos ;
			int commas = 0 ;
			for (size_t c = 0; c < item.size(); c++) {
				if (item[c] == ',' && ++commas == 6) { comma = c ; break ; }
			}
			if (comma == std::string::npos) continue ;
			std::string wav = item.substr(comma + 1) ;
			Path src = Path(folder).Descend(wav) ;
			int idx = src.Exists() ? pool->Acquire(src) : pool->IndexOf(wav.c_str()) ;
			if (idx < 0) {
				Trace::Error("Falta el sample %s del preset", wav.c_str()) ;
				return false ;
			}
			if (!newZones.empty()) newZones += ";" ;
			newZones += item.substr(0, comma + 1) + pool->GetNameList()[idx] ;
		}
		zones = newZones ;
	}
	int index = -1 ;
	if (!sample.empty() && sample != "(null)") {
		Path src = Path(folder).Descend(sample) ;
		index = src.Exists() ? pool->Acquire(src) : pool->IndexOf(sample.c_str()) ;
		if (index < 0) {
			Trace::Error("Falta el sample %s del preset", sample.c_str()) ;
			return false ;
		}
	}

	// el sample primero: cambiarlo reinicia start/end/loop del instrumento
	if (index >= 0) {
		instr->AssignSample(index) ;
		instr->RefreshSample() ;
	}

	// lo del kit anterior no se queda si el preset no lo trae
	instr->FindVariable(SIP_S_PADS)->SetString("") ;
	instr->FindVariable(SIP_S_KITNAME)->SetString("") ;
	instr->FindVariable(SIP_S_KIT)->SetInt(0) ;
	// trk2als: MOD: lo que el preset no traiga queda de fábrica (si no, la
	// modulación del sonido anterior seguía en el nuevo)
	for (int k = 0; k < MOD_SOURCES; k++) {
		instr->FindVariable(SIP_M_SHAPE(k))->Reset() ;
		instr->FindVariable(SIP_M_RATE(k))->Reset() ;
		instr->FindVariable(SIP_M_DEST(k))->Reset() ;
		instr->FindVariable(SIP_M_AMT(k))->Reset() ;
		for (int d = 1; d < MD_COUNT; d++) instr->FindVariable(SIP_M_DAMT(k, d))->Reset() ;
	}
	instr->FindVariable(SIP_S_SDET)->Reset() ;
	instr->FindVariable(SIP_P_MAP)->SetString("") ;   // trk2als: palancas: las de fábrica si el preset no trae
	{   // trk2als: la etiqueta: la del preset; si no trae, la de su carpeta (o other)
		int tg = TagOf(name) ;
		instr->FindVariable(SIP_S_TAG)->SetInt(tg < 0 ? (int)TAG_OTHER : tg) ;
	}
	// luego todos los parámetros (los que este instrumento conozca)
	bool newFilter = false ;
	for (TiXmlElement *p = data->FirstChildElement("PARAM"); p; p = p->NextSiblingElement("PARAM")) {
		const char *n = p->Attribute("NAME") ;
		const char *v = p->Attribute("VALUE") ;
		if (!n || !v || !strcmp(n, "sample") || skipParam(n)) continue ;
		if (!strcmp(n, "s filter v")) newFilter = true ;
		IteratorPtr<Variable> it(instr->GetIterator()) ;
		for (it->Begin(); !it->IsDone(); it->Next()) {
			Variable &var = it->CurrentItem() ;
			if (!strcmp(var.GetName(), n)) {
				var.SetString(v) ;
				break ;
			}
		}
	}
	// las zonas, ya con sus samples en el pool (vacío = un solo sample)
	instr->SetZones(zones) ;
	if (instr->GetSimpler(SIP_S_KIT) && !*instr->FindVariable(SIP_S_KITNAME)->GetString()) {
		size_t sl = name.find_last_of('/') ;   // kit sin nombre: el de su carpeta
		instr->FindVariable(SIP_S_KITNAME)->SetString((sl == std::string::npos ? name : name.substr(sl + 1)).c_str()) ;
	}
	// presets de antes del filtro nuevo: se convierte como al abrir un proyecto
	if (!newFilter) {
		instr->FindVariable(SIP_S_FVER)->SetInt(0) ;
		instr->InitSimpler() ;
	}
	return true ;
}

/************************************************************
 trk2als: tipos de preset
 ************************************************************/

int InstrumentPresets::KindOf(const std::string &name) {
	{   // trk2als: con la caché de etiquetas (leer cada preset.xml es lento)
		int t, k ;
		if (!IsLib(name) && tagLookup(name, t, k)) return k ;
	}
	Path file=presetPath(name).Descend(PRESET_FILE) ;
	TiXmlDocument doc(file.GetPath()) ;
	if (!doc.LoadFile()) return PK_SAMPLE ;
	TiXmlElement *top=doc.FirstChildElement("LGPTPRESET") ;
	TiXmlElement *data=top?top->FirstChildElement("INSTRUMENT"):0 ;
	if (!data) return PK_SAMPLE ;
	bool kit=false, zones=false, synth=false ;
	for (TiXmlElement *p=data->FirstChildElement("PARAM");p;p=p->NextSiblingElement("PARAM")) {
		const char *n=p->Attribute("NAME") ;
		const char *v=p->Attribute("VALUE") ;
		if (!n || !v) continue ;
		if (!strcmp(n,"s kit") && strcmp(v,"0") && *v) kit=true ;
		if (!strcmp(n,"s zones") && *v) zones=true ;
		if (!strcmp(n,"s mode") && (!strcmp(v,"sinte") || !strcmp(v,"3"))) synth=true ;
	}
	return kit?PK_KIT:(zones?PK_MULTI:(synth?PK_SYNTH:PK_SAMPLE)) ;
}

bool InstrumentPresets::FolderHas(const std::string &folder,int kind) {
	std::vector<std::string> folders, presets ;
	ListFolder(folder,folders,presets) ;
	for (size_t i=0;i<presets.size();i++)
		if (KindOf(folder.empty()?presets[i]:folder+"/"+presets[i])==kind) return true ;
	for (size_t i=0;i<folders.size();i++)
		if (FolderHas(folder.empty()?folders[i]:folder+"/"+folders[i],kind)) return true ;
	return false ;
}

// --- trk2als: la samplelib ----------------------------------------------------

std::string InstrumentPresets::LibFolder() {
	return std::string(KindFolder(PK_SAMPLE)) + "/Librería" ;
}

bool InstrumentPresets::IsLib(const std::string &name) {
	std::string lf = LibFolder() ;
	return name == lf || (name.size() > lf.size() && name.compare(0, lf.size() + 1, lf + "/") == 0) ;
}

Path InstrumentPresets::LibPath(const std::string &name) {
	Path p(Path("root:samplelib").GetPath()) ;
	std::string lf = LibFolder() ;
	std::string rel = name.size() > lf.size() ? name.substr(lf.size() + 1) : "" ;
	size_t start = 0 ;
	while (start < rel.size()) {
		size_t slash = rel.find('/', start) ;
		std::string part = rel.substr(start, slash == std::string::npos ? std::string::npos : slash - start) ;
		if (!part.empty()) p = p.Descend(part) ;
		if (slash == std::string::npos) break ;
		start = slash + 1 ;
	}
	return Path(p.GetPath()) ;
}

bool InstrumentPresets::LibExists() { return LibPath(LibFolder()).Exists() ; }

static bool isSf2(const std::string &n) {
	if (n.size() < 5) return false ;
	std::string e = n.substr(n.size() - 4) ;
	for (size_t i = 0; i < e.size(); i++) e[i] = tolower(e[i]) ;
	return e == ".sf2" ;
}

void InstrumentPresets::ListLib(const std::string &folder, std::vector<std::string> &folders,
                                std::vector<std::string> &wavs, int what) {
	folders.clear() ;
	wavs.clear() ;
	Path root = LibPath(folder) ;
	if (!root.Exists()) return ;
	I_Dir *dir = FileSystem::GetInstance()->Open(root.GetPath().c_str()) ;
	if (!dir) return ;
	dir->GetContent((char *)"*") ;
	IteratorPtr<Path> it(dir->GetIterator()) ;
	for (it->Begin(); !it->IsDone(); it->Next()) {
		Path p = it->CurrentItem() ;
		std::string n = p.GetName() ;
		if (n.empty() || n[0] == '.') continue ;
		if (p.IsDirectory()) folders.push_back(n) ;
		else if (((what & LIB_WAV) && isWav(n)) || ((what & LIB_SF2) && isSf2(n))) wavs.push_back(n) ;
	}
	delete dir ;
	std::sort(folders.begin(), folders.end(),byName) ;
	std::sort(wavs.begin(), wavs.end(),byName) ;
}

// se recuerda mientras el navegador está abierto: recorrer la tarjeta cada
// vez que se entra a una carpeta sería lento
static std::map<std::string, int> libCount ;
void InstrumentPresets::ForgetLibCounts() { libCount.clear() ; }

int InstrumentPresets::CountLib(const std::string &folder, int what) {
	std::map<std::string, int> &cache = libCount ;
	std::string key = std::string(1, char('0' + what)) + folder ;
	std::map<std::string, int>::iterator c = cache.find(key) ;
	if (c != cache.end()) return c->second ;
	std::vector<std::string> folders, wavs ;
	ListLib(folder, folders, wavs, what) ;
	int n = (int)wavs.size() ;
	for (size_t i = 0; i < folders.size(); i++) n += CountLib(folder + "/" + folders[i], what) ;
	cache[key] = n ;
	return n ;
}

const char *InstrumentPresets::KindFolder(int kind) {
	switch (kind) {
		case PK_KIT: return "Kits" ;
		case PK_MULTI: return "Multicapa" ;
		case PK_SYNTH: return "Sintes" ;
		default: return "Samples" ;
	}
}

bool InstrumentPresets::Describe(const std::string &name, Info &out) {
	out = Info() ;
	if (IsLib(name)) {   // trk2als: un .wav de la samplelib: un sample suelto
		Path p = LibPath(name) ;
		if (!isWav(name) || !p.Exists()) return false ;
		std::string full = p.GetPath() ;
		size_t slash = full.find_last_of('/') ;
		out.dir = full.substr(0, slash) ;
		out.sample = full.substr(slash + 1) ;
		out.kind = PK_SAMPLE ;
		return true ;
	}
	Path folder = presetPath(name) ;
	out.dir = folder.GetPath() ;
	TiXmlDocument doc(Path(folder).Descend(PRESET_FILE).GetPath()) ;
	if (!doc.LoadFile()) return false ;
	TiXmlElement *top = doc.FirstChildElement("LGPTPRESET") ;
	TiXmlElement *data = top ? top->FirstChildElement("INSTRUMENT") : 0 ;
	if (!data) return false ;
	{
		const char *cu = top->Attribute("CUSTOM") ;
		out.custom = cu && !strcmp(cu, "1") ;
		TiXmlElement *trk = top->FirstChildElement("TRACK") ;
		out.hasFx = trk && trk->FirstChildElement("FX") ;
		out.hasSends = trk && trk->FirstChildElement("SENDS") ;
	}
	bool kit = false, synth = false ;
	std::string zones ;
	for (TiXmlElement *p = data->FirstChildElement("PARAM"); p; p = p->NextSiblingElement("PARAM")) {
		const char *n = p->Attribute("NAME") ;
		const char *v = p->Attribute("VALUE") ;
		if (!n || !v) continue ;
		if (!strcmp(n, "sample")) out.sample = v ;
		if (!strcmp(n, "s kit") && strcmp(v, "0") && *v) kit = true ;
		if (!strcmp(n, "s zones")) zones = v ;
		if (!strcmp(n, "s mode") && (!strcmp(v, "sinte") || !strcmp(v, "3"))) synth = true ;
		if (!strcmp(n, "s motor")) out.synthEng = atoi(v) ;
		if (!strcmp(n, "s armonicos")) out.synthHarm = atoi(v) ;
		if (!strcmp(n, "s timbre")) out.synthTimb = atoi(v) ;
		if (!strcmp(n, "s morph")) out.synthMorph = atoi(v) ;
		if (!strcmp(n, "s patch")) out.synthPatch = atoi(v) ;
		if (!strcmp(n, "s desafina")) out.synthDet = atoi(v) ;
		if (!strcmp(n, "s transpose")) out.transpose = atoi(v) ;
		if (!strcmp(n, "s tag")) {
			for (int k = 0; k < TAG_COUNT; k++) if (!strcmp(v, TagName(k))) out.tag = k ;
		}
	}
	size_t pos = 0 ;
	while (pos < zones.size()) {
		size_t end = zones.find(';', pos) ;
		if (end == std::string::npos) end = zones.size() ;
		std::string item = zones.substr(pos, end - pos) ;
		pos = end + 1 ;
		int commas = 0 ;
		for (size_t c = 0; c < item.size(); c++) {
			if (item[c] == ',' && ++commas == 6) {
				out.zoneFiles.push_back(item.substr(c + 1)) ;
				break ;
			}
		}
	}
	out.zones = (int)out.zoneFiles.size() ;
	out.kind = kit ? PK_KIT : (out.zones ? PK_MULTI : (synth ? PK_SYNTH : PK_SAMPLE)) ;
	return true ;
}

void InstrumentPresets::Capture(SampleInstrument *instr, Snapshot &out, int track) {
	out.params.clear() ;
	out.fxTrack = (track >= 0 && track < SONG_CHANNEL_COUNT && track < Mixer::FX_CHAINS) ? track : -1 ;
	if (out.fxTrack >= 0) {   // trk2als: los FX y envíos de la pista (un preset puede cambiarlos)
		Mixer *mx = Mixer::GetInstance() ;
		for (int k = 0; k < 2; k++) {
			out.ft[k] = (unsigned char)mx->GetFxType(track, k) ;
			out.fo[k] = mx->GetFxOff(track, k) ? 1 : 0 ;
			for (int j = 0; j < 6; j++) out.fp[k][j] = (short)mx->GetFxPar(track, k, j) ;
		}
		out.send[0] = mx->GetSend(0, track) ;
		out.send[1] = mx->GetSend(1, track) ;
	}
	int idx = instr->GetSampleIndex() ;
	// (un índice que ya no está en el pool, o sin nombre: como sin sample)
	SamplePool *pool = SamplePool::GetInstance() ;
	const char *sn = (idx >= 0 && idx < pool->GetNameListSize()) ? pool->GetNameList()[idx] : 0 ;
	out.sample = sn ? sn : "" ;
	IteratorPtr<Variable> it(instr->GetIterator()) ;
	for (it->Begin(); !it->IsDone(); it->Next()) {
		Variable &v = it->CurrentItem() ;
		if (!strcmp(v.GetName(), "sample") || skipParam(v.GetName())) continue ;
		out.params.push_back(std::make_pair(std::string(v.GetName()), std::string(v.GetString()))) ;
	}
}

void InstrumentPresets::Restore(SampleInstrument *instr, const Snapshot &s) {
	int idx = s.sample.empty() ? -1 : SamplePool::GetInstance()->IndexOf(s.sample.c_str()) ;
	if (idx >= 0) {
		instr->AssignSample(idx) ;
		instr->RefreshSample() ;
	} else {
		instr->FindVariable(SIP_SAMPLE)->SetInt(-1) ;
	}
	std::string zones ;
	for (size_t i = 0; i < s.params.size(); i++) {
		const std::string &n = s.params[i].first ;
		if (n == "s zones") { zones = s.params[i].second ; continue ; }
		IteratorPtr<Variable> it(instr->GetIterator()) ;
		for (it->Begin(); !it->IsDone(); it->Next()) {
			Variable &var = it->CurrentItem() ;
			if (n == var.GetName()) { var.SetString(s.params[i].second.c_str()) ; break ; }
		}
	}
	instr->SetZones(zones) ;
	if (s.fxTrack >= 0) {   // trk2als: los FX y envíos de la pista, como estaban
		Mixer *mx = Mixer::GetInstance() ;
		bool typeCh = false ;
		for (int k = 0; k < 2; k++) {
			if (mx->GetFxType(s.fxTrack, k) != s.ft[k]) { mx->SetFxType(s.fxTrack, k, s.ft[k]) ; typeCh = true ; }
			for (int j = 0; j < 6; j++) mx->SetFxPar(s.fxTrack, k, j, s.fp[k][j]) ;
			mx->SetFxOff(s.fxTrack, k, s.fo[k] != 0) ;
		}
		mx->SetSend(0, s.fxTrack, s.send[0]) ;
		mx->SetSend(1, s.fxTrack, s.send[1]) ;
		if (typeCh) InsertFx::Reset(s.fxTrack) ;
	}
}

bool InstrumentPresets::ApplyTrack(const std::string &name, int track) {
	if (track < 0 || track >= SONG_CHANNEL_COUNT || track >= Mixer::FX_CHAINS || IsLib(name)) return false ;
	TiXmlDocument doc(presetPath(name).Descend(PRESET_FILE).GetPath()) ;
	if (!doc.LoadFile()) return false ;
	TiXmlElement *top = doc.FirstChildElement("LGPTPRESET") ;
	TiXmlElement *trk = top ? top->FirstChildElement("TRACK") : 0 ;
	if (!trk) return false ;   // (los de antes: los FX de la pista se quedan)
	Mixer *mx = Mixer::GetInstance() ;
	MixerService::GetInstance()->Lock() ;
	bool typeCh = false ;
	for (TiXmlElement *f = trk->FirstChildElement("FX"); f; f = f->NextSiblingElement("FX")) {
		int k = 0, t = 0, off = 0 ;
		f->Attribute("SLOT", &k) ; f->Attribute("TYPE", &t) ; f->Attribute("OFF", &off) ;
		if (k < 0 || k > 1 || t < 0 || t >= InsertFx::TYPES) continue ;
		if (mx->GetFxType(track, k) != t) { mx->SetFxType(track, k, t) ; typeCh = true ; }
		int p[6] = {0, 0, 0, 0, 0, 0} ;
		const char *ps = f->Attribute("P") ;
		if (ps) sscanf(ps, "%d,%d,%d,%d,%d,%d", &p[0], &p[1], &p[2], &p[3], &p[4], &p[5]) ;
		for (int j = 0; j < 6; j++) mx->SetFxPar(track, k, j, p[j]) ;
		mx->SetFxOff(track, k, off != 0) ;
	}
	TiXmlElement *s = trk->FirstChildElement("SENDS") ;
	if (s) {
		int e = 0, r = 0 ;
		s->Attribute("ECO", &e) ; s->Attribute("REV", &r) ;
		mx->SetSend(0, track, e) ;
		mx->SetSend(1, track, r) ;
	}
	if (typeCh) InsertFx::Reset(track) ;
	MixerService::GetInstance()->Unlock() ;
	return true ;
}

// trk2als: Prepare corre en un hilo de baja prioridad (de CPU y de disco),
// que el sistema atiende después del audio: en la consola, copiar a la
// tarjeta con prioridad normal dejaba al audio sin turno (huecos). La
// interfaz espera a que termine.
extern volatile bool g_importGentle ;
int g_prepareHeld = -1 ;
int g_prepareDepth = 0 ; unsigned long g_prepareOwner = 0, g_prepareSelf = 0 ;   // para el log: cuántas veces se soltó el candado
struct PrepareJob { std::string name ; bool ok ; } ;

static bool prepareNow(const std::string &name) {
	InstrumentPresets::Info info ;
	if (!InstrumentPresets::Describe(name, info)) return false ;
	SamplePool *pool = SamplePool::GetInstance() ;
	std::vector<std::string> files(info.zoneFiles) ;
	if (!info.sample.empty()) files.push_back(info.sample) ;
	for (size_t i = 0; i < files.size(); i++) {
		Path src(info.dir + "/" + files[i]) ;
		if (!src.Exists()) continue ;   // Load avisa lo que falte
		if (pool->Acquire(src) < 0) return false ;   // solo se lee (sin copiar)
	}
	return true ;
}

#if defined(__linux__)
#include <pthread.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
static void *prepareThread(void *arg) {
	PrepareJob *job = (PrepareJob *)arg ;
	pid_t tid = (pid_t)syscall(SYS_gettid) ;
	setpriority(PRIO_PROCESS, tid, 19) ;                       // CPU: lo último
#ifdef SYS_ioprio_set
	syscall(SYS_ioprio_set, 1 /*IOPRIO_WHO_PROCESS*/, tid, 3 << 13 /*IDLE*/) ;   // disco: lo último
#endif
	g_importGentle = true ;
	if (getenv("TRK_SLOWPREP")) usleep(atoi(getenv("TRK_SLOWPREP")) * 1000) ;   // pruebas
	job->ok = prepareNow(job->name) ;
	g_importGentle = false ;
	return 0 ;
}
#endif

// --- trk2als: lectura por detrás ---------------------------------------------
struct InstrumentPresets::Preload {
	std::string name ;
	std::vector<std::string> paths ;     // lo que falta leer
	std::vector<long> sizes ;
	std::vector<WavFile *> wavs ;
	long total ;
	volatile long done ;                 // bytes leídos
	volatile bool finished ;
	bool released ;
	SDL_mutex *m ;
} ;

static void preloadFree(InstrumentPresets::Preload *p) {
	for (size_t i = 0; i < p->wavs.size(); i++) delete p->wavs[i] ;
	SDL_DestroyMutex(p->m) ;
	delete p ;
}

static void *preloadThread(void *arg) {
	InstrumentPresets::Preload *p = (InstrumentPresets::Preload *)arg ;
#if defined(__linux__)
	pid_t tid = (pid_t)syscall(SYS_gettid) ;
	setpriority(PRIO_PROCESS, tid, 19) ;
#endif
	int slow = getenv("TRK_SLOWPREP") ? atoi(getenv("TRK_SLOWPREP")) : 0 ;   // pruebas
	for (size_t i = 0; i < p->paths.size(); i++) {
		if (slow) usleep(slow * 1000 / (p->paths.size() ? p->paths.size() : 1)) ;
		WavFile *w = WavFile::Open(p->paths[i].c_str()) ;
		if (w) {
			w->GetBuffer(0, w->GetSize(-1)) ;
			w->Close() ;
		}
		p->wavs[i] = w ;
		p->done += p->sizes[i] ;
	}
	SDL_LockMutex(p->m) ;
	p->finished = true ;
	bool orphan = p->released ;
	SDL_UnlockMutex(p->m) ;
	if (orphan) preloadFree(p) ;
	return 0 ;
}

InstrumentPresets::Preload *InstrumentPresets::StartPreload(const std::string &name) {
	Info info ;
	if (!Describe(name, info)) return 0 ;
	Preload *p = new Preload ;
	p->name = name ;
	p->total = 0 ;
	p->done = 0 ;
	p->finished = false ;
	p->released = false ;
	p->m = SDL_CreateMutex() ;
	SamplePool *pool = SamplePool::GetInstance() ;
	std::vector<std::string> files(info.zoneFiles) ;
	if (!info.sample.empty()) files.push_back(info.sample) ;
	for (size_t i = 0; i < files.size(); i++) {
		Path src(info.dir + "/" + files[i]) ;
		if (!src.Exists() || pool->HasSource(src)) continue ;
		std::string full = src.GetPath() ;
		if (std::find(p->paths.begin(), p->paths.end(), full) != p->paths.end()) continue ;
		long sz = 1 ;
		I_File *f = FileSystem::GetInstance()->Open(full.c_str(), (char *)"r") ;
		if (f) { f->Seek(0, SEEK_END) ; sz = f->Tell() ; f->Close() ; delete f ; if (sz < 1) sz = 1 ; }
		p->paths.push_back(full) ;
		p->sizes.push_back(sz) ;
		p->total += sz ;
	}
	p->wavs.resize(p->paths.size(), (WavFile *)0) ;
	if (p->paths.empty()) { p->finished = true ; return p ; }
#if defined(__linux__)
	pthread_t th ;
	if (pthread_create(&th, 0, preloadThread, p) == 0) {
		pthread_detach(th) ;
		return p ;
	}
#endif
	preloadThread(p) ;   // sin hilos: aquí mismo
	return p ;
}

bool InstrumentPresets::PreloadDone(Preload *p) { return p && p->finished ; }

int InstrumentPresets::PreloadPermille(Preload *p) {
	if (!p) return 0 ;
	if (p->finished || p->total <= 0) return 1000 ;
	long v = (long)((double)p->done * 1000.0 / (double)p->total) ;
	return v > 999 ? 999 : (int)v ;
}

const std::string &InstrumentPresets::PreloadName(Preload *p) { return p->name ; }

bool InstrumentPresets::PreloadAdopt(Preload *p) {
	if (!p || !p->finished) return false ;
	SamplePool *pool = SamplePool::GetInstance() ;
	bool ok = true ;
	for (size_t i = 0; i < p->paths.size(); i++) {
		if (!p->wavs[i]) continue ;   // no se pudo leer: Load avisa
		int at = pool->AdoptLoaded(Path(p->paths[i]), p->wavs[i]) ;
		if (at < 0) { ok = false ; continue ; }   // sigue siendo nuestro: se borra al soltar
		p->wavs[i] = 0 ;   // ya es del pool (o se borró por repetido)
	}
	return ok ;
}

void InstrumentPresets::PreloadRelease(Preload *p) {
	if (!p) return ;
	SDL_LockMutex(p->m) ;
	bool fin = p->finished ;
	p->released = true ;
	SDL_UnlockMutex(p->m) ;
	if (fin) preloadFree(p) ;
}

bool InstrumentPresets::Prepare(const std::string &name) {
#if defined(__linux__)
	PrepareJob job ;
	job.name = name ;
	job.ok = false ;
	pthread_t th ;
	if (pthread_create(&th, 0, prepareThread, &job) == 0) {
		MixerService *ms = MixerService::GetInstance() ;
		ms->Debug(g_prepareDepth, g_prepareOwner) ;
		g_prepareSelf = (unsigned long)SDL_ThreadID() ;
		int held = ms->ReleaseAll() ;   // el audio sigue mientras se lee
		pthread_join(th, 0) ;
		ms->Reacquire(held) ;
		g_prepareHeld = held ;
		return job.ok ;
	}
#endif
	return prepareNow(name) ;
}
