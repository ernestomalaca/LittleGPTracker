#ifndef _INSTRUMENT_VIEW_H_
#define _INSTRUMENT_VIEW_H_

class UIIntVarField ;
#include "ModalDialogs/PresetSaveDialog.h"
#include <map>
#include <vector>
#include <string>
#include "Application/Views/SoundLauncher.h"
#include "Application/FX/FxPrinter.h"
#include "BaseClasses/FieldView.h"
#include "Foundation/Observable.h"
#include "ViewData.h"
#include "Foundation/Variables/Variable.h"
#include <string>
#include "Application/Instruments/SampleInstrument.h"
#include "Application/Model/Clip.h"

class SampleInstrument ;

extern bool g_chanchoHost ;   // trk2als: Chancho corre dentro del plugin de Live

class InstrumentView: public FieldView, public I_Observer, public LaunchHost {
public:
	// trk2als: dentro del plugin de Live (g_chanchoHost): la navegación de
	// Chancho se ve apagada, sin el recuadro del cursor, y cada dibujo anota
	// dónde quedaron sus cajas y sus palancas (las mueve el mouse del plugin)
	struct HostBox { int x,y,w,h ; FourCC id ; std::string name ; int bx,by,bw ; float fr ; int min,max,step,val ; bool log ; } ;
	struct HostPad { int x,y,s ; int yTop,yLen,xLen ; } ;   // (yTop, yLen: el nombre del eje Y, de lado a la izquierda; xLen: el del X, abajo)
	// una envolvente (ENV VOLUMEN / ENV FILTRO): sus tres puntos y su escala
	struct HostEnv { int X,W,top,hh ; float msPerPx ; int nx[3],ny[3] ; bool filt ; int zx[3],zw[3],zmax[3] ; } ;
	static std::vector<HostEnv> *hostEnvs_ ;
	// MOD: dónde quedaron sus columnas (fuentes) y renglones (destinos)
	struct HostMod { int X,Y,W,H,nw,hh,cw,y0,rh ; } ;
	static std::vector<HostMod> *hostMods_ ;
	// el FILTRO: dónde corta (el punto que arrastra el mouse) y su escala
	struct HostFilt { int X,Y,W,H,cx,cy ; } ;
	static std::vector<HostFilt> *hostFilts_ ;
	// PALANCAS: dónde quedó cada renglón (i: cuál mapeo), su circulito (ax: su
	// centro) y sus dos valores (desde: lo, lw; hasta: hi, hw)
	struct HostPalRow { int x,y,w,h,i,ax,lo,lw,hi,hw ; } ;
	static std::vector<HostPalRow> *hostPalRows_ ;
	void HostPalSelect(int i) ;          // el renglón de las cajas de abajo
	int HostPalAxis(int i) ;             // al siguiente eje (-1: esa palanca ya mueve 3)
	void HostPalEdge(bool hi) ;          // el desde / hasta del elegido al extremo
	void HostPalInvert() ;
	void HostPalRemove(int i) ;
	static int HostPalBox(FourCC id) ;   // 0 EJE, 1 DESDE, 2 HASTA, 3 INVIERTE (-1: otra)
	void HostModSelect(int q,int d) ;   // la fuente (y su destino) que editan las cajas de abajo
	static std::vector<HostBox> *hostBoxes_ ;
	static std::vector<HostPad> *hostPads_ ;
	bool HostNudge(FourCC id,unsigned short mask,int times) ;   // como A + flecha sobre esa caja
	bool HostRange(FourCC id,int &min,int &max) ;
	std::string HostDestName(int d) { return modDestName(d) ; }
	int HostKinds(int *kd) ;
	static float HostShape(SampleInstrument *si,int k,float t) ;   // la forma de una fuente de MOD (-1..1)   // de qué es cada dibujo (5 MOD, 6 PALANCAS...)
	InstrumentView(GUIWindow &w,ViewData *data) ;
	virtual ~InstrumentView() ;
	void SurfaceToggleAutoRec() { toggleAutoRec() ; }   // trk2als: AUTO en el Maschine Mikro (como Y + Start)
	// trk2als: el plugin de Live muestra todos los dibujos del sinte a la vez:
	// cuántos hay en la columna (cur: el de ahora, -1 si no se está dibujando)
	// y dejar esta vista en el dibujo k con el instrumento de ahora
	int HostDrawings(int &cur) ;
	void HostPrepare(int k) ;
	void HostRefresh() { onInstrumentChange() ; SetDirty(true) ; }   // (le cargaron otro sonido)

	virtual void ProcessButtonMask(unsigned short mask,bool pressed) ;
	void processButtonMask(unsigned short mask,bool pressed) ;
	virtual void DrawView() ;
	virtual void OnPlayerUpdate(PlayerEventType,unsigned int) {} ;
	virtual void OnFocus() ;
	virtual bool Tick() ;
	virtual void AnimationUpdate() ;

protected:
	void warpToNext(int offset) ;
	bool ownedByTrack() ;
	bool sf2Pending_ ;   // trk2als: se eligió un .sf2: convertirlo al soltar A
	void convertSf2(bool refresh) ;
	bool sfMode_ ;       // instrumento soundfont (zonas)
	void drawZoneMap(SampleInstrument *si,int X,int Y,int W,int H) ;
	void onInstrumentChange() ;
	void fillSampleParameters() ;
	void fillMidiParameters() ;
	InstrumentType getInstrumentType() ;
	void Update(Observable &o,I_ObservableData *d) ;

private:
	Project *project_ ;
	FourCC lastFocusID_ ;
	I_Instrument *current_ ;
	int lastSampleIdx_ ;     // trk2als: para detectar el BPM al cambiar de sample
	GUIPoint bpmInfoPos_ ;   // trk2als: dónde dibujar '85>100 +2.8st'
	// trk2als: forma de onda del sample (picos precalculados por barra)
	void drawWaveform() ;
	void drawWaveformBody() ;
	std::string topInfo_ ;   // trk2als: va a la barra de arriba
	const char *helpText_ ; // y esto a la de abajo
	void resetFocusedField() ;
	int wfSample_ ;
	int wfSize_ ;
	int wfFrom_, wfTo_ ;    // trk2als: cuadros que muestra la onda (zoom a la región)
	enum { WF_BARS=76 } ;   // barras de 5 px cada 8 px = 608 px
	unsigned char wfPeaks_[WF_BARS] ;
	int playheadPx_ ;        // dónde se dibujó el cursor de reproducción (-1 = no)
	bool audioMode_ ;        // loop de pista de audio: pantalla simplificada
	bool gridMode_ ;         // trk2als: la rejilla de 8 (como las perillas del MiniLab)
	void drawGrid() ;
	void drawArc(int cx,int cy,int r,float from,float to,GUIColor c,int th) ;
	// trk2als: la rejilla en páginas (L / R): pestañas arriba de las cajas
	int page_[2] ;           // la página de cada pantalla: 0 clip de audio, 1 Sampler
	int pageCount_ ;
	const char *pageName_[5] ;
	int pageTap_ ;           // L o R tocado solo: al soltar, cambia de página
	void turnPage(int dir) ;
	// trk2als: las pestañas fijas del instrumento: una por pantalla (página y
	// fila donde empieza), con su nombre corto. Kit y clip de audio: no
	int fixedTabs(int *pg,int *row,const char **nm) ;
	int fixedTabNow(const int *pg,const int *row,int n) ;   // la de ahora
	bool tabsFijas() ;
	int drawCol() ;               // la columna de la caja del dibujo (-1: no hay)
	void setDrawCol(int kd,int col) ;
	int gridSlot(UIField &f) ;
	void gridBox(int k,int &x,int &y,int &w,int &h) ;
	bool oneRow() ;
public:
	virtual bool NoticePos(int &x,int &y,int &maxChars) ;
private:
	FourCC drawParam() ;
	int curveFromDraw_ ;   // la curva se abrió desde un dibujo (1 onda, 2 filtro, 10+ parte de la envolvente)
	int shownRow() ;
	bool simplerView_ ;      // Sampler estilo Simpler (pistas MIDI)
	int ampLabelRow_ ;       // dónde va el dibujo de la envolvente
	void drawSimplerWave(SampleInstrument *si,int X,int Y,int W,int H,int size,SoundSource *zsrc=0) ;
	// trk2als: una curva como las de automatización: trazo continuo, columna
	// por columna; [hiFrom,hiTo) más grueso (el tramo que se está editando)
	void drawCurveLine(const std::vector<int> &ys,int x0,GUIColor c,int hiFrom,int hiTo,int xmin=0,int xmax=640) ;
	void drawZoneStrip(SampleInstrument *si,int X,int Y,int W,int H,int cur) ;
	int labelCount_ ;        // etiquetas de los bloques de campos
	int labelRow_[8] ;
	const char *labelText_[8] ;
	// trk2als: presets (campos "cargar"/"guardar" al final del Sampler)
	Variable presetLoadVar_, presetSaveVar_ ;
	Variable hastaVar_ ;   // trk2als: el loop de audio: HASTA (DESDE + LOOP - 1), como en Live
	std::string presetFolder_ ;   // trk2als: categoría donde se guarda el preset
	Variable markVar_ ;      // trk2als: cursor de las marcas (slice manual)
	bool markTap_ ;
	bool manualPending_ ;   // llegó a slice manual con A apretada: al soltar entra a la onda
	// trk2als: slice manual, editar marcas sobre la onda
	bool waveEdit_ ;
	int waveZoom_ ;
	int waveSel_ ;            // 0 nada, 1 la marca agarrada (A), 2 todas, 3 marcando (Select, B)
	int waveAnchor_ ;         // marcando: desde dónde
	int waveFlag_ ;           // A sobre una bandera: 1 el inicio, 2 el final
	// la parada elegida en la onda (L / R): 0 el inicio, 3 el final; en
	// classic también 1 el decay y 2 el sustain
	int waveStop_ ;
	FourCC waveStopID() ;     // el parámetro de 'cómo' de esa parada (0: ninguno)
	int tapPending_ ;         // Start en slice: tras la precuenta suena desde aquí
	bool canMark() ;          // slice a mano: se pueden poner marcas
	bool waveAPut_ ;          // A en un lugar vacío: la marca se pone al soltar (o al moverla)
	void toggleDraw(bool porFila=false) ;   // porFila: al dibujo de la fila donde está el cursor (Select)
	void waveARelease() ;
	// trk2als: one-shot, página AMP: Select entra a los fades (L / R los
	// eligen; B + L / B + R con ← → los mueven y va sonando)
	bool fadeEdit_ ;
	int fadeSel_ ;            // 0 el fade in, 1 el fade out
	bool processFadeEdit(unsigned short mask,bool pressed) ;
	void fadeAudition() ;
	// trk2als: la envolvente (FILTRO, o AMP en classic / slice): Select entra;
	// L / R solos caminan por attack, decay, sustain y release; A + ← → el
	// tiempo, A + ↑ ↓ el nivel; B + L / B + R: directo al attack / release
	bool envEdit_ ;
	bool envFilter_ ;         // la del filtro (si no, la de volumen)
	int envSel_ ;             // 0 attack, 1 decay, 2 sustain, 3 release
	unsigned long envOffAt_ ; // cuándo se suelta la nota de la escucha (0: no suena)
	unsigned long audAt_ ;    // la última escucha (las repeticiones de una tecla no la reinician)
	int envCh_ ;
	int envNote_ ;            // C3; en slice, C1 (la primera rebanada)
	FourCC envID(int part) ;
	bool processEnvEdit(unsigned short mask,bool pressed) ;
	void envAudition(int holdMs=1000) ;
	bool clipSounding() ;     // la pista ya suena con las notas de su clip
	void envNoteOff() ;
	// trk2als: atajos contextuales: el gesto que mueve cada caja, dibujado en
	// ella (en los dibujos). Se apagan en el menú (ATAJOS=NO en config.xml)
	const char *boxGesture(FourCC id) ;
	int drawGesture(int xr,int cy,const char *g,GUIColor c,GUIColor bg) ;
	bool drawEditing() { return waveEdit_ || fadeEdit_ || envEdit_ || filtEdit_ || zoneEdit_ || synthEdit_ || outEdit_ || modEdit_ || palEdit_ ; }
	bool zoneEdit_ ;    // trk2als: multicapa (.sf2): parado en el mapa de zonas
	int zoneSel_ ;      // la zona elegida
	bool processZoneEdit(unsigned short mask,bool pressed) ;
	void zoneAudition() ;
	void drawZones(SampleInstrument *si,int X,int Y,int W,int H) ;
	bool filtEdit_ ;      // el dibujo del filtro (su curva de respuesta)
	FourCC filtBox_ ;     // la caja que se movió al último ahí
	bool processFiltEdit(unsigned short mask,bool pressed) ;
	// trk2als: el sinte: su dibujo (la onda que sale) y sus tres macros a la mano
	bool synthEdit_ ;
	FourCC synthBox_ ;    // la macro que se movió al último (su caja se marca)
	bool isSynth() ;
	bool palancasHere() ;   // trk2als: lleva palancas (sinte o Sampler; no kit ni multicapa)
	void drawPads(SampleInstrument *si,int X,int W,int PY,int S,int topLim) ;
	bool processSynthEdit(unsigned short mask,bool pressed) ;
	bool outEdit_ ;
public:
	static bool freshSynth_ ;   // un sinte recién creado: se llega a su motor
private:       // el sinte, MÁS: volumen, paneo, transporte y voces
	FourCC outBox_ ;
	bool processOutEdit(unsigned short mask,bool pressed) ;
	void drawSynthOut(SampleInstrument *si,int X,int Y,int W,int H) ;
	// trk2als: MOD: una fuente a la vez (L / R la eligen); su forma, su ritmo,
	// su destino y cuánto
	bool modEdit_ ;
	int builtAcid_ ;   // trk2als: las cajas se hicieron para el acid (1), otro motor (0) o no es sinte (-1)
	int modSrc_ ;          // 0 LFO 1, 1 LFO 2, 2 ENV 2, 3 velocity
	FourCC modBox_ ;       // la caja que se movió al último
	unsigned long modDrawAt_ ;
	bool processModEdit(unsigned short mask,bool pressed) ;
	void drawSynthMod(SampleInstrument *si,int X,int Y,int W,int H) ;
	bool modAny(SampleInstrument *si,int k) ;
	std::string modDestName(int dest) ;
	const char *modTag(FourCC id,int &amt,int &src) ;   // el destino id lo mueve una fuente: su nombre
	void drawSynth(SampleInstrument *si,int X,int Y,int W,int H,bool pads=false) ;
	void drawStickPad(int x,int y,int s,const char *yn,const char *yv,float yf,const char *xn,const char *xv,float xf,bool hot,int topLimit) ;
	int stickShown_[4] ;          // trk2als: las palancas como se dibujaron la última vez
	unsigned long stickDrawAt_ ;
	bool stickAnyShown_ ;   // la última vez se dibujó una caja movida por una palanca
	std::string stickParamName(SampleInstrument *si,FourCC id) ;
	std::string stickParamValue(SampleInstrument *si,FourCC id,int v) ;
public:
	void StickClick(int p,int track) ;   // trk2als: Select + clic de una palanca: mapear (lo manda AppWindow)
	bool StickDelete(int p) ;            // B + A + clic: fuera sus curvas
	const char *StickFixAny(int p,void *target,int track) ;   // (el aviso)
	void StickTickBackground(void *target,int track) ;   // las palancas en las demás pantallas: grabar o anotar para capturar   // clic con la palanca empujada: fijar (cualquier pantalla)
	// trk2als: lo de mapear que también usa la mixer (los envíos)
	static void DrawStickDialog(View &v,int state,int axis,const char *name,const char *line,const char *warn=0) ;
	static std::string StickAlready(SampleInstrument *si,int axis,FourCC id) ;
	static int StickPickAxis() ;
	static bool StickAddMap(View &v,SampleInstrument *si,int axis,FourCC id,int lo,int hi) ;
	static std::string StickNameOf(SampleInstrument *si,FourCC id) ;
private:
	// trk2als: el diálogo de mapear: 0 nada, 1 esperando la palanca, 2 confirmar
	// trk2als: PALANCAS: la lista de mapeos (L / R el renglón en su dibujo)
	bool palEdit_ ;
	int palRow_ ;
	FourCC palBox_ ;
	Variable *palVar_[4] ;   // EJE · DESDE · HASTA · INVIERTE del renglón elegido
	bool palLoad(SampleInstrument *si) ;
	int palShown_[2] ;   // desde / hasta como se cargaron (para saber cuál se movió)
	int stickBaseNow(SampleInstrument *si,const SampleInstrument::StickMap &m) ;
	bool processPalEdit(unsigned short mask,bool pressed) ;
	void drawStickList(SampleInstrument *si,int X,int Y,int W,int H) ;
public:
	void PalWrite() ;   // (las cajas de PALANCAS escriben en el mapeo)
private:
	int mapState_, mapAxis_, mapLo_, mapHi_ ;
	FourCC mapId_ ;
	std::string mapName_ ;
	void drawStickMapDialog() ;
	void stickArrows(int x,int y,bool horiz,GUIColor c) ;          // "se quedan": lo que falta para el siguiente paso
	int drawColumn(int *pg,int *kd,int &cur) ;
	void drawColumnHint(int X,int Y,int W,int H) ;
	void drawSynthEnv(SampleInstrument *si,int X,int Y,int W,int H,bool filt) ;
	void drawAcidEnv(SampleInstrument *si,int X,int Y,int W,int H) ;   // trk2als: el acid
	bool isAcidSynth() ;
	void drawFilterCurve(SampleInstrument *si,int X,int Y,int W,int H,GUIColor c) ;
	// deshacer / rehacer en la onda (Select + L / R): inicio, fin y marcas
	struct WaveSnap { int s,sf,e,ef,fi,fo,ak,dc,su,rl ; std::vector<int> marks ;
		bool operator==(const WaveSnap &o) const { return s==o.s && sf==o.sf && e==o.e && ef==o.ef && fi==o.fi && fo==o.fo &&
			ak==o.ak && dc==o.dc && su==o.su && rl==o.rl && marks==o.marks ; } } ;
	std::vector<WaveSnap> waveUndo_, waveRedo_ ;
	bool waveGesture_ ;       // ya se guardó la foto de este gesto
	WaveSnap waveNow() ;
	void wavePush() ;
	unsigned long lastAPress_ ;
	bool previewing_ ;
	int previewPos_ ;
	bool tapPlay_ ;           // suena toda la región: A marca
	bool songByTap_ ;         // la canción la arrancó la edición
	void startTapPlay(int from,bool countIn=true) ;
	void stopTapPlay() ;
	void enterWaveEdit(bool play=true) ;
	void drawKit(SampleInstrument *si) ;
	void hopDrawing(int dir) ;
	void drawCapture(FourCC id,int before) ;
	void beginTouchID(FourCC id) ;
	int drawRep_ ; unsigned short drawRepMask_ ;   // repeticiones de la misma tecla en un dibujo
	void autoDraw() ;
	bool boxMode_ ;   // Sampler: Select abrió las cajas (si no, se está en el dibujo)
	unsigned char kitWf_[80] ;   // la onda del pad elegido
	int kitWfIndex_, kitWfSize_ ;
	// trk2als: grabando un one shot: la toma (mono, 44100), del pad kitRecNote_
	bool kitRec_ ;
	int kitRecNote_ ;
	unsigned kitRecPos_ ;
	std::vector<short> kitRecData_ ;
	void kitRecFinish() ;
	void kitRecCancel() ;
	// trk2als: recortar la toma (pantalla completa): de dónde a dónde va al pad
	bool kitTrim_ ;
	bool takeSampler_ ;            // la toma es para el Sampler (no para un pad)
	bool samplerTakeHere() ;       // la estrella aquí graba audio (Sampler, pestaña SAMPLER)
	std::vector<short> kitTrimData_ ;
	std::vector<int> kitTrimHits_ ;
	int kitTrimS_, kitTrimE_ ;     // la región (muestras de la toma)
	int kitTrimSel_ ;              // 0 = la bandera del inicio, 1 = la del final
	int kitTrimFrom_ ;             // de dónde suena la escucha
	bool kitTrimB_ ;               // B sola (al soltarla descarta)
	int kitTrimRep_ ;              // la misma flecha sostenida: cuántas veces (acelera)
	unsigned short kitTrimRepMask_ ;
	void kitTrimStart(const std::vector<int> &hits) ;
	void kitTrimDiscard(const char *msg) ;
	bool kitTrimCommit() ;
	void kitTrimPlay(int from) ;
	void kitTrimMove(int dir, bool jump, int mult=1) ;
	bool processKitTake(unsigned short mask, bool pressed) ;
	void drawKitTake() ;
	void takeHint(int &x, int y, const char *key, const char *what) ;
	// los golpes de una grabación (donde puede empezar el pad), por sample
	std::vector<int> kitHits_ ;
	int kitHitsIndex_, kitHitsSize_ ;
	const std::vector<int> &padHits(int note) ;
	static void findHits(const short *d, int size, int ch, std::vector<int> &out) ;
	static bool isRecording(const std::string &wav) ;   // "grab01.wav"...
	unsigned long padHoldAt_ ;   // A apretada en un pad (sostenida: sale el +)
	bool padPlus_ ;
	bool padEdit_ ;              // kit, pestaña PAD: Select desbloqueó las cajas del pad
	int kitLitShown_ ;           // los pads prendidos que se dibujaron
	void waveNotice(FourCC id) ;
	void exitWaveEdit() ;
	bool processWaveEdit(unsigned short mask,bool pressed) ;
	void startPreview(int from=-1,int end=-1) ;
	void sliceAt(int frame,int &from,int &to) ;
	bool slicePlay_ ;          // suena una rebanada (sigue al soltar A)
	void stopPreview() ;
	int nearMark(const std::vector<int> &m) ;
	void openPresetLoad() ;
	void openPresetSave() ;
public:
	void OnPresetLoad(const std::string &name) ;
	void OnPresetSave(const std::string &name) ;
	void OnPresetReplace(bool yes) ;   // trk2als: ya existía: reemplazar u otro nombre
	std::string pendingSave_ ;
	void OnPresetFolder(const std::string &folder) ;
	// trk2als: la ventana de guardar (Select + A): lo elegido y lo que regresa
	PresetSaveState saveSt_ ;
	void reopenSave() ;
	void OnSaveDialog(int code) ;
	void OnSaveName(bool ok, const std::string &name) ;
	void OnSaveNewFolder(bool ok, const std::string &name) ;
	void OnPadImport(bool ok) ;
	void OnKitLoad(const std::string &name) ;
	// trk2als: grabar un one shot en el pad elegido (la estrella en el kit):
	// false si no es un kit (la estrella hace lo de siempre)
	bool KitRecToggle() ;
	void KitRecTick() ;        // (el timer del audio, cada 50 ms)
	bool KitRecording() const { return kitRec_ ; }
	bool KitTrimPlaying() ;    // (la escucha del recorte: su rayita camina)
	bool KitShown() const { return kitMode_ && gridMode_ ; }
	void OnBrowserClosed(bool kit) ;   // trk2als: se cerró un navegador que lanza
	// trk2als: los sonidos lanzados desde aquí (entran en el 1)
	virtual void LaunchBefore(int instrument, int track, bool firstOfVisit) ;
	virtual void LaunchAfter(int instrument, int track, const std::string &name, bool ok) ;
	virtual void LaunchPurged() ;
	virtual void LaunchNotify(const char *msg) ;
private:
	// trk2als: editor de kits: una rejilla de 4x4 pads (como el Move); los
	// campos editan el pad elegido y se escriben en 's pads' / 's zones'
	bool kitMode_ ;
	Variable padSelVar_, padSmpVar_, padGainVar_, padTuneVar_, padPanVar_,
	         padDecayVar_, padChokeVar_, padStartVar_, padDuckVar_ ;
	void setPadDuck(int note,bool on) ;
	bool padGridFocus() ;
public:
	static std::string PadAbbrev(const std::string &name) ;   // trk2als: "KCK", "SNA"...
private:   // trk2als: un solo pad en todo el proyecto dispara el DUCK
	int padShown_ ;          // el pad que muestran los campos
	bool padBusy_ ;          // cambiando el kit: no reconstruir a medias
	bool padImport_ ;        // el navegador se abrió para un pad
	int padImportPrev_ ;
	bool padClip_ ;          // hay un pad copiado
	std::string padClipWav_ ;
	PadParams padClipP_ ;
	int padNote() ;
	bool isPadField(FourCC id) ;
	void loadPadVars() ;
	void kitSync() ;
	void refreshKit() ;
	void previewPad() ;
	bool processKit(unsigned short mask) ;
	bool padShortcut(unsigned short mask) ;
	void openPadBrowser() ;
	bool padClipCut_ ;
	bool padAPending_ ;      // A en un pad vacío: el navegador se abre al soltarla       // lo de la mano salió de un corte
	// deshacer en el kit: fotos de todas sus variables
	std::vector<std::vector<std::string> > kitUndo_, kitRedo_ ;
	std::vector<std::string> kitState_ ;
	I_Instrument *kitOwner_ ;
	void kitTake(std::vector<std::string> &snap) ;
	void kitRestore(const std::vector<std::string> &snap) ;
	void kitTrack() ;
	void drawPadGrid(SampleInstrument *si,int X,int Y,int W,int H) ;
	// trk2als: automatización. Y + Start arma la grabación; A sostenido en un
	// parámetro escribe en la lane del clip que suena (como "touch" en Live);
	// un puntito marca lo automatizado y el valor se mueve mientras suena
	static bool automatable(FourCC id) ;
	// trk2als: lo automatizable puede ser del instrumento o de un efecto de la pista
	bool autoGet(FourCC id,int &av) ;
	Variable *autoVar(FourCC id) ;
	void autoSetVal(FourCC id,int v) ;
	void fxDropLanes(int slot,int oldType,const short *oldPar) ;
	int autoChannel() ;            // la pista dueña de este instrumento
	int laneIdNow(int ch) ;
	int autoClip(int ch) ;         // el clip que suena en ella (o el de la celda)
	void toggleAutoRec() ;
public:
	void ToggleAutoRec() { toggleAutoRec() ; }   // trk2als: la estrella
private:
	void beginTouch() ;
	void recordTouch() ;
	void takeOver() ;
	bool openCurve() ;
	void cancelTouch() ;
	void kitUndo(bool undo) ;
	void endTouch() ;
	bool deleteLane() ;           // B+A: quita la automatización del campo
	bool undoLane() ;
	void drawAutoMarks() ;
	bool touching_ ;
	FourCC touchID_ ;
	int touchCh_, touchClip_, touchLast_ ;
	AutoLane touchOld_ ;
	bool touchHadOld_ ;
	bool laneUndo_ ;               // hay una lane borrada que se puede recuperar
	int laneUndoClip_ ;
	unsigned long laneUndoTime_ ;
	bool selTap_ ;
	// trk2als: B + A sobre una caja actúa al soltar A (si en medio vino el
	// clic de una palanca, eso fue otra cosa: borrar las curvas de esa palanca)
	bool baFieldPending_ ;
	bool baStick_ ;
	FourCC baDrawID_ ;   // en un dibujo: la caja iluminada
	FourCC drawBoxID() ;
	bool deleteLaneID(FourCC id) ;
	void deleteStickLanes(int p) ;
	AutoLane laneUndoLane_ ;
	// deshacer / rehacer la automatización (Select + L / R): una foto de las
	// lanes del clip antes de cada toque grabado o lane borrada
	// (y el valor de la perilla que se movió, para que vuelva a donde estaba)
	struct LaneSnap { int clip ; std::vector<AutoLane> lanes ; FourCC var ; int value ; I_Instrument *instr ; int seq ; int fxSlot ; short fxPar[6] ; } ;
	// trk2als: deshacer los parámetros del instrumento (cajas, dibujos,
	// palancas): una foto de todo antes de cada gesto. Las dos pilas (esta y
	// la de la automatización) van numeradas: Select + L deshace lo último
	// (fxc: la cadena de FX que va en la foto: tipo, apagado y perillas de los dos lugares)
	struct ParamSnap { I_Instrument *instr ; std::vector<std::string> vals ; int track ; int send[2] ; int seq ;
	                   int fxc ; unsigned char ft[2], fo[2] ; short fp[2][6] ; } ;
	void fxTake(ParamSnap &s,int chain) ;
	std::vector<ParamSnap> paramUndo_, paramRedo_ ;
	int undoSeq_ ;
	int fxRep_ ; unsigned short fxRepMask_ ;   // FX: la flecha sostenida acelera
	// trk2als: Select + ↑ ↓ en la primera pantalla: sonidos parecidos (mismo
	// tipo; primero su etiqueta). Una racha de saltos es un paso de deshacer
	struct SoundSnap { I_Instrument *instr ; InstrumentPresets::Snapshot s ; std::string name ; int seq ; } ;
	std::vector<SoundSnap> soundUndo_, soundRedo_ ;
	int browseSeq_ ;            // el paso de la racha (si nada más se deshizo en medio)
	std::string browseName_ ;   // por dónde va
	std::string browseMsg_ ;    // el aviso al entrar ("bass · Bajo gordo · 3 de 12")
	std::string browsePending_ ;   // el que se va a lanzar cuando se deje de buscar
	unsigned long browseAt_ ;      // cuándo fue el último salto
	int browseFor_ ;               // a qué instrumento
	std::vector<std::string> browseList_ ;   // la lista de la racha (se lee una vez)
	bool padsHere() ;
	// trk2als: FX de la pista (Select + →)
	bool fxMode_ ;
	int fxInstrPage_ ;
	Variable *fxTypeVar_[2] ;
	Variable *fxParVar_[2][6] ;
	std::string fxFmt_[2][6] ;
	int fxChain() ;
	void swapFx() ;   // trk2als: FX 1 <-> FX 2
	bool undoLocal(int which,bool redo) ;
	struct KitHist { std::vector<std::vector<std::string> > u,r ; std::vector<std::string> state ; } ;
	std::map<I_Instrument *,KitHist> kitHist_ ;
	bool kitSkipNext_ ;
public:
	void SwapFxChain(int c) ;                              // (el núcleo; también lo usa el deshacer global)
	bool HasUndoSeq(int seq,bool redo) ;
	bool UndoGlobal(int owner,int instr,int seq,bool redo) ;   // false: ese paso ya no existe
	void KitFlush() { kitTrack() ; }                       // (cambios del kit aún sin anotar)
private:
	void buildFxFields(int slot) ;
	void fxSync() ;
	void setFxMode(bool on) ;
	void drawFxBody(int X,int Y,int W,int H) ;
public:
	void FxSyncNow() ;
private:
	void drawFxCard(int slot,int X,int Y,int W,int H) ;
	void drawFxCurve(int type,const short *p,int X,int Y,int W,int H) ;
	float fxMeterIn_[2], fxSpec_[2][12], fxHist_[2][64] ; int fxHistSeq_[2][64] ; unsigned long fxSpecAt_, fxHistAt_ ; float fxMeter_[2] ;
	bool showPads() ;
	void drawXYHint() ;
	bool padsShown_ ;
	int waveRow_ ;                 // la onda se abrió desde SAMPLER (0) o AMP (1)
	int browseTagN_ ;              // cuántos de la lista son de su etiqueta
	bool firstScreen() ;
	void browseSimilar(int dir) ;
	void browsePadSimilar(int dir) ;   // trk2als: el kit, sobre un pad: otro one shot del mismo tipo
	std::vector<std::string> padBrowseList_ ;
	std::string padBrowsePending_, padBrowseKind_ ;
	int padBrowsePos_, padBrowseNote_, padBrowseFor_ ;
	unsigned long padBrowseAt_ ;
	bool soundUndoStep(bool redo) ;
	bool gesturePending_ ;
	ParamSnap gestureSnap_ ;
	bool stickGesture_ ;
	ParamSnap snapNow() ;
	ParamSnap snapOf(I_Instrument *in,int track) ;
	bool sameSnap(const ParamSnap &a,const ParamSnap &b) ;
	void restoreSnap(const ParamSnap &s) ;
	void pushParamSnap(ParamSnap &s) ;
	bool paramUndoStep(bool redo) ;
	int preTouchVal_ ;   // la perilla antes de este toque
	std::vector<LaneSnap> autoUndo_, autoRedo_ ;
	void pushLaneSnap(int clip) ;
	// captura (R2, como Capture en Live): lo que se mueve sin grabar se anota
	// por tramos; al capturar, cada tramo se escribe en su lugar y el resto de
	// la curva queda como estaba
	// cómo se ve la curva de un parámetro en el clip (rango, formato...)
	struct CurveMeta { int instr, min, max, step, big, disp, listN ; bool log, time ; char name[24], fmt[24] ; char **list ; } ;
	void curveMeta(UIIntVarField *fld,CurveMeta &m) ;
	void applyCurveMeta(const CurveMeta &m) ;
	bool metaFor(FourCC id,CurveMeta &m) ;
	struct CapSeg { FourCC id ; int ch ; int clip ; int base ; unsigned long tEnd ; std::vector<AutoPoint> pts ; CurveMeta meta ; } ;
	std::vector<CapSeg> capSegs_ ;
	CapSeg capCur_ ;
	bool capping_ ;
	int capLast_ ;
	// trk2als: las palancas también se graban (con la grabación armada: un
	// tramo por parámetro que mueven, mientras se empujan) y, sin grabar, se
	// anotan para capturar con la estrella
	struct StickTake { FourCC id ; int ch, clip, last ; bool hadOld ; AutoLane old ; } ;
	std::vector<StickTake> stickRec_ ;
	std::vector<CapSeg> stickCap_ ;
	std::vector<int> stickCapLast_ ;
	void stickTick() ;
	void stickTickFor(SampleInstrument *si,int ch,bool rec) ;
	bool stickRecOn(int ch) ;
	I_Instrument *trackInstr(int ch) ;
	void stickRecEnd(size_t i,int pos) ;
	void stickCapEnd(size_t i) ;
	bool stickMetaFor(SampleInstrument *si,const SampleInstrument::StickMap &m,CurveMeta &cm) ;
	void capBegin() ;
	void capTick() ;
	void capEnd() ;
	void capWrite(const CapSeg &s) ;
public:
	virtual bool Undo(bool redo) ;
	// R2: escribe lo anotado; devuelve el aviso
	// la pista donde se movió algo por última vez (track no se usa)
	const char *CaptureAutomation(int track) ;
	unsigned long LastCaptureMove() ;   // trk2als: cuándo se movió algo por capturar (0 = nada)
private:
	std::vector<int> autoShown_ ;  // los valores en vivo que se dibujaron
	int recShown_ ;   // cómo se dibujó el REC (0 no, 1/3 parpadeo, 2 grabando)
} ;
#endif
