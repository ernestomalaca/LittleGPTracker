#ifndef _CONTROL_SURFACE_H_
#define _CONTROL_SURFACE_H_

// trk2als: superficies de control (como los Remote Scripts de Live). Cada
// controlador (Launchpad MK2, ...) es una clase aparte que:
//   - dice si un aparato es suyo (Matches: el id de USB y el nombre ALSA),
//   - responde a sus botones (Event) y pinta sus luces (Tick, cada cuadro),
//   - le dice a la pantalla qué recuadro marcar (Ring).
// Lo que puede hacer en Chancho lo pide a SurfaceHost (la Session). Para
// agregar otro controlador: una clase nueva en esta carpeta y una línea en
// Surfaces.cpp (la lista de las que hay).

#include <string>
#include "Application/Views/BaseClasses/View.h"   // ViewType

class ViewData ;

// lo que Chancho le ofrece a una superficie (lo implementa SongView)
class SurfaceHost {
public:
	virtual ~SurfaceHost() {}
	virtual ViewData *SurfData() = 0 ;
	virtual const unsigned char (*SurfTrackColors())[3] = 0 ;   // los colores de las pistas (r, g, b)
	virtual void SurfDirty() = 0 ;                     // redibujar la pantalla
	virtual void SurfSay(const char *text) = 0 ;        // el aviso de abajo
	virtual bool SurfBlink() = 0 ;                      // parpadeo parejo (lo que espera el 1)
	virtual bool SurfIsAudio(int track) = 0 ;
	virtual std::string SurfClipLabel(int track, unsigned char clip) = 0 ;   // "03" o el del loop
	// la Session: escenas, cursor
	virtual int SurfMaxOffset() = 0 ;                   // hasta dónde se puede bajar (8 a la vista)
	virtual void SurfScroll(int offset) = 0 ;           // el cursor se queda en su escena si sigue a la vista
	virtual void SurfSetCursor(int track, int row) = 0 ;
	virtual void SurfLaunchScene(int row) = 0 ;
	virtual void SurfShowView(ViewType vt) = 0 ;        // cambiar de pantalla
	// pistas
	virtual bool SurfSoloed(int track) = 0 ;
	virtual void SurfSolo(int track) = 0 ;              // como B + Start (una a la vez; otra vez: se quita)
	virtual void SurfToggleMute(int track) = 0 ;
	virtual bool SurfArmed(int track) = 0 ;             // la pista armada (es la del cursor)
	virtual void SurfArm(int track) = 0 ;               // arma esa (otra vez: desarma)
	virtual void SurfRecAt(int track, int row) = 0 ;    // como Y + Start en esa celda
	// celdas
	virtual void SurfCut(int track, int row) = 0 ;      // borra y queda para pegar
	virtual int SurfPaste(int track, int row, int fromCell, int &skipped) = 0 ;   // fromCell < 0: lo cortado
	virtual int SurfNewClip(int track, int row) = 0 ;   // un clip vacío de un compás ahí (-1: no hay)
	virtual bool SurfCellOff(int track, unsigned char d) = 0 ;   // desactivado
	virtual bool SurfToggleCellOff(int track, int row) = 0 ;
	// historia (Select + L)
	virtual void SurfHistory() = 0 ;                    // antes de editar
	virtual void SurfHistoryInstr(int track) = 0 ;      // (después de SurfHistory: también el sonido de la pista)
	virtual void SurfHistoryDone() = 0 ;
	virtual bool SurfUndo(bool redo) = 0 ;
	virtual void SurfCapture() = 0 ;                    // como R2: lo que tocaste se vuelve clip
	virtual bool SurfCanUndo(bool redo) = 0 ;           // ¿hay qué deshacer / rehacer?
	virtual void SurfAskDeleteTrack(int track) = 0 ;    // borrar una pista (pregunta en la pantalla: no se deshace)
	virtual void SurfNewTrack() = 0 ;                   // pista MIDI nueva (abre el navegador de sonidos)
	virtual void SurfAutoRec() = 0 ;                    // grabar automatización (como Y + Start en el instrumento)
	// la vista del clip (PATTERN): ClipView::SO_*; -1 si Chancho no la está mostrando
	virtual int SurfClip(int op, int arg) = 0 ;
	// la ventanita abierta en Chancho (borrar pista, ...): d = ±1, ok, cancelar. false si no hay
	virtual bool SurfModal(int d, bool ok, bool cancel) = 0 ;
	// las cabeceras de la Session (como en la consola): 0 entrar, ±1 moverse
	// (hasta el '+'), 2 A (el navegador; en el '+', pista nueva), 3 salir,
	// 4 ¿está ahí? (1 / 0), 5 el navegador de la pista elegida
	virtual int SurfHeaders(int op) = 0 ;
	virtual void SurfShowCursor(bool show) = 0 ;        // el cuadrito del cursor en la Session y la Mixer (lo esconde quien navega desde el control)
} ;

class ControlSurface {
public:
	virtual ~ControlSurface() {}
	virtual const char *Name() = 0 ;
	// ¿ese aparato es esta superficie? usbId "1235:0069", cardId el nombre ALSA ("MK2")
	virtual bool Matches(const char *usbId, const char *cardId) = 0 ;
	virtual void Tick(SurfaceHost &host) = 0 ;          // cada cuadro: las luces
	// un mensaje MIDI de la superficie; true: algo cambió (se redibuja)
	virtual bool Event(SurfaceHost &host, unsigned char status, unsigned char d1, unsigned char d2) = 0 ;
	virtual void ScreenChanged(SurfaceHost &host, ViewType vt) {}   // la pantalla cambió (desde la consola o desde aquí)
	// el recuadro en la Session: 0 nada, 1 la rejilla (8 x 8 desde el
	// desplazamiento), 2 las cabeceras de las pistas, 3 una celda (cell),
	// 4 un cuadro de 4 x 4 (cell = su esquina de arriba a la izquierda)
	virtual int Ring(SurfaceHost &host, int &cell) { return 0 ; }
	virtual bool Connected() = 0 ;
	// las que no son MIDI (USB HID: Maschine Mikro) buscan su aparato solas:
	// Start al arrancar; Poll, cuando su hilo avisa que llegó algo (true:
	// algo cambió, se redibuja la pantalla)
	virtual bool SelfManaged() { return false ; }
	virtual void Start() {}
	virtual bool Poll(SurfaceHost &host) { return false ; }
	// la Mixer de Chancho: la primera de las 4 pistas que marca (-1: ninguna)
	virtual int MixBox() { return -1 ; }
	// se cierra o se abre un proyecto: lo que recordaba (el cuadro, ...) vuelve al inicio
	virtual void ProjectChanged() {}
} ;

namespace Surfaces {
	ControlSurface *Find(const char *usbId, const char *cardId) ;   // la que reconoce ese aparato (o 0)
	ControlSurface *First() ;                                     // (pruebas: TRK_LP)
	ControlSurface *Active() ;                                    // la MIDI que está conectada (o 0)
	void SetActive(ControlSurface *s) ;
	// todas las que están en uso: la MIDI activa y las que se buscan solas
	int Count() ;
	ControlSurface *Get(int i) ;   // (0 si esa no está en uso)
	void StartAll() ;
	void ProjectChanged() ;   // (todas, conectadas o no)
}

#endif
