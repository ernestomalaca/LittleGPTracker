#ifndef _MIDI_CAPTAIN_H_
#define _MIDI_CAPTAIN_H_

// trk2als: Paint Audio MIDI Captain STD (pedalera de 10, con pantalla) como
// compañía de Chancho para tocar en vivo grabando. Corre un programa propio
// (pedalera/chancho.py, CircuitPython) que manda cada pedal como una nota
// en el canal 16 (0..9; nota apagada al soltar) y dibuja en su pantalla lo
// que Chancho le manda por SysEx (F0 7D 43 36 ... F7, texto separado por |).
//
//   1  escena arriba     2  pista <      3  pista >     4  deshacer    UP    escena (lanzar)
//   A  escena abajo      B  lanzar       C  grabar (*)  D  borrar      DOWN  play / parar
//
// Lanzar: la celda del cursor (vacía: detiene la pista), al pisar. UP: la
// escena donde estás. Borrar: sostenido (un toque no hace nada). Cambiar de
// pista la arma. El pedal de expresión 1 (CC 1) mueve el envío 1 de la
// pista donde estás.

#include "ControlSurface.h"
#include <string>

class MidiCaptain : public ControlSurface {
public:
	MidiCaptain() ;
	virtual const char *Name() { return "MIDI Captain" ; }
	virtual bool Matches(const char *usbId, const char *cardId) ;
	virtual void Tick(SurfaceHost &host) ;
	virtual bool Event(SurfaceHost &host, unsigned char status, unsigned char d1, unsigned char d2) ;
	virtual bool Connected() { return true ; }
	virtual void ProjectChanged() { sent_.clear() ; }
private:
	unsigned long down_[10] ;   // cuándo se pisó (0: suelto)
	bool held_[10] ;            // ya hizo lo de sostenido
	std::string sent_ ;         // lo último que se le mandó a la pantalla
	unsigned long sentAt_ ;
	void press(SurfaceHost &h, int k) ;
	void release(SurfaceHost &h, int k, unsigned long ms) ;
	void hold(SurfaceHost &h, int k) ;
	void moveTrack(SurfaceHost &h, int d) ;
	void moveScene(SurfaceHost &h, int d) ;
	void launch(SurfaceHost &h) ;
} ;

#endif
