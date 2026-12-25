#ifndef _INSTRUMENT_PRESETS_H_
#define _INSTRUMENT_PRESETS_H_

#include "System/FileSystem/FileSystem.h"
#include <string>
#include <vector>

class SampleInstrument ;

// trk2als: presets de instrumento. Cada preset es una carpeta en
// root:presets/<nombre>/ con preset.xml (todos los parámetros, como en
// lgptsav.dat) y una copia del sample, para que funcione en cualquier proyecto.
namespace InstrumentPresets {
	// nombres de los presets guardados, en orden alfabético
	std::vector<std::string> List() ;
	// trk2als: categorías. Lo que hay en una carpeta de presets ("" = la
	// raíz, "Drums", "Drums/Kicks"...): subcarpetas y presets, cada uno en
	// orden alfabético. Los nombres de preset en Save/Load/Exists pueden
	// llevar su carpeta ("Drums/KICK1")
	void ListFolder(const std::string &folder, std::vector<std::string> &folders,
	                std::vector<std::string> &presets) ;
	// la última carpeta usada (para guardar donde se estaba buscando)
	std::string &LastFolder() ;
	// trk2als: qué es un preset: sample (Sampler de un sample), multicapa
	// (zonas/soundfont) o kit (16 pads); y si una carpeta tiene alguno de ese tipo
	enum Kind { PK_SAMPLE=0, PK_MULTI=1, PK_KIT=2, PK_SYNTH=3 } ;
	int KindOf(const std::string &name) ;
	bool FolderHas(const std::string &folder,int kind) ;
	const char *KindFolder(int kind) ;   // "Samples", "Multicapa", "Kits", "Sintes"
	// trk2als: la samplelib dentro del navegador, como una carpeta más de
	// Samples: "Samples/Librería/Drums/kick.wav" es samplelib/Drums/kick.wav.
	// Un .wav de ahí se carga como un preset de sample (tipo Simpler)
	std::string LibFolder() ;                     // "Samples/Librería"
	bool IsLib(const std::string &name) ;         // ¿es la librería o algo dentro?
	Path LibPath(const std::string &name) ;       // la ruta real
	bool LibExists() ;
	// what: LIB_WAV, LIB_SF2 o los dos (qué archivos cuentan)
	enum { LIB_WAV = 1, LIB_SF2 = 2 } ;
	void ListLib(const std::string &folder, std::vector<std::string> &folders,
	             std::vector<std::string> &files, int what = LIB_WAV) ;
	int CountLib(const std::string &folder, int what = LIB_WAV) ;   // archivos adentro (con subcarpetas)
	void ForgetLibCounts() ;                      // al abrir el navegador: se vuelven a contar
	bool Exists(const std::string &name) ;
	// guarda el instrumento (sobrescribe si ya existe). false si falló.
	// trk2als: todo lo que se guarda es custom (los de fábrica no lo llevan);
	// fxTrack >= 0: con los FX (fx) y los envíos (sends) de esa pista
	bool Save(SampleInstrument *instr, const std::string &name, int fxTrack = -1, bool fx = false, bool sends = false) ;
	// trk2als: los FX y envíos del preset, a la pista (si los trae). true si trajo algo
	bool ApplyTrack(const std::string &name, int track) ;
	bool IsCustom(const std::string &name) ;   // ¿lo guardó el usuario? (la marca)
	// trk2als: ¿se puede renombrar, mover, borrar? Todo menos lo de fábrica (DX,
	// salvo lo que guardó ahí el usuario) y la Librería
	bool CanEdit(const std::string &path) ;
	// (la carpeta User se probó y se quitó: lo que se movió ahí regresa a su
	// lugar, una vez, con sus rutas para canciones y favoritos)
	bool UndoUser() ;
	// trk2als: User: la carpeta del usuario (todo lo de adentro se mueve, se
	// renombra y se borra); lo de fuera es de fábrica
	const char *UserFolder() ;   // "User"
	bool IsUser(const std::string &path) ;   // User o algo dentro
	// una sola vez: lo del usuario que estaba fuera (todo menos Sintes/DX) a
	// User, con sus mismas carpetas. Los favoritos se acomodan. true si movió algo
	bool MigrateToUser() ;
	// dentro de User: renombrar (el último nombre), mover a otra carpeta,
	// borrar una carpeta con todo, cambiar la etiqueta. "" / false si no se pudo
	std::string RenameItem(const std::string &path, const std::string &leaf) ;
	std::string MoveItem(const std::string &path, const std::string &folder) ;
	bool RemoveFolder(const std::string &path) ;
	// trk2als: las canciones guardan la ruta de sus samples en los presets:
	// al mover o renombrar se anota de dónde a dónde (presets/.rutas.txt) y
	// una ruta vieja ("root:presets/...") se busca en la nueva
	void AddRedirect(const std::string &from, const std::string &to) ;
	std::string Redirect(const std::string &key) ;
	bool SetTag(const std::string &name, int tag) ;
	int CountIn(const std::string &folder) ;
	bool FolderExists(const std::string &folder) ;   // cuántos sonidos (con subcarpetas)
	// los favoritos cambian de ruta (al renombrar o mover): de -> a (también lo de adentro)
	void (*&FavMoved())(const std::string &from, const std::string &to) ;
	// el nombre para guardar sin pisar: "El espanto" -> "El espanto-1", "-2"...
	std::string CustomName(const std::string &folder, const std::string &base) ;
	// carga el preset en el instrumento; si el sample no está en el
	// proyecto, lo copia. false si falló
	bool Load(SampleInstrument *instr, const std::string &name) ;
	// trk2als: lo lento de Load (copiar e importar sus samples al proyecto),
	// sin tocar el instrumento: se puede hacer con la pista sonando y luego
	// Load solo aplica (rápido)
	bool Prepare(const std::string &name) ;
	// trk2als: lo que hace falta para mostrar y pre-escuchar un preset sin
	// cargarlo: tipo, cuántas zonas o pads, su carpeta, el sample principal
	// y los .wav de las zonas (en orden)
	struct Info {
		int kind ;
		int zones ;
		std::string dir ;      // la carpeta del preset (ruta completa)
		std::string sample ;
		std::vector<std::string> zoneFiles ;
		// trk2als: un sinte: su motor, sus macros (0..100), el patch y la
		// desafinación del dx y el transporte (para su pre-escucha)
		int synthEng, synthHarm, synthTimb, synthMorph, synthPatch, synthDet, transpose ;
		int tag ;   // trk2als: su etiqueta (-1: el preset no la trae)
		bool custom, hasFx, hasSends ;   // trk2als: lo guardó el usuario; trae FX / envíos
		Info() : kind(PK_SAMPLE), zones(0), synthEng(0), synthHarm(50), synthTimb(50), synthMorph(50),
		         synthPatch(0), synthDet(0), transpose(0), tag(-1), custom(false), hasFx(false), hasSends(false) {}
	} ;
	bool Describe(const std::string &name, Info &out) ;
	// trk2als: las etiquetas de los sonidos (bass, lead, pluck, keys, pad,
	// chord, fx, other). Cada preset trae la suya ("s tag"); los de fábrica sin
	// etiqueta la sacan de su carpeta (DX/Bajos: bass...); lo demás, other.
	// Los kits no llevan (son batería): -1
	enum { TAG_COUNT = 8, TAG_OTHER = 7 } ;
	const char *TagName(int tag) ;
	int TagOf(const std::string &name) ;
	// los presets (de cualquier carpeta, menos los kits y la samplelib) con esa
	// etiqueta (-1: todos); kind >= 0: solo de ese tipo. En orden por nombre
	void ListByTag(int tag, int kind, std::vector<std::string> &out) ;
	void ListKits(std::vector<std::string> &out) ;   // trk2als: todos los kits (Select + ↑ ↓ en el kit)
	// trk2als: borrar un preset (su carpeta entera). Los de fábrica (DX) no
	bool CanRemove(const std::string &name) ;
	bool Remove(const std::string &name) ;
	// trk2als: una foto del instrumento en memoria (para deshacer un cambio
	// de sonido); los samples siguen en el pool
	struct Snapshot {
		std::string sample ;   // por nombre: el índice cambia si se limpia el pool
		std::vector<std::pair<std::string, std::string> > params ;
		// trk2als: los FX y envíos de su pista (un preset puede traerlos)
		int fxTrack ;
		unsigned char ft[2], fo[2] ;
		short fp[2][6] ;
		int send[2] ;
		Snapshot() : fxTrack(-1) {}
	} ;
	void Capture(SampleInstrument *instr, Snapshot &out, int track = -1) ;
	void Restore(SampleInstrument *instr, const Snapshot &s) ;
	// trk2als: leer los samples de un preset en otro hilo, sin tocar nada del
	// proyecto (la interfaz y el audio siguen). Cuando Done(), Adopt() los
	// pasa al pool (rápido) y luego Load() ya no lee nada.
	struct Preload ;
	Preload *StartPreload(const std::string &name) ;   // 0 si el preset no sirve
	bool PreloadDone(Preload *p) ;
	int PreloadPermille(Preload *p) ;                   // cuánto lleva leído (0..1000)
	const std::string &PreloadName(Preload *p) ;
	// pasa lo leído al pool; false si no cupo (lo que no entró se descarta)
	bool PreloadAdopt(Preload *p) ;
	// ya no se necesita: si el hilo sigue, él lo borra al terminar
	void PreloadRelease(Preload *p) ;
	// nombre sugerido para guardar: el del sample, sin extensión
	std::string SuggestedName(SampleInstrument *instr) ;
	// el siguiente nombre libre en esa carpeta: "El espanto" -> "El espanto 2"
	// (si ya trae número, sigue desde ahí)
	std::string FreeName(const std::string &folder, const std::string &name) ;
}

#endif
