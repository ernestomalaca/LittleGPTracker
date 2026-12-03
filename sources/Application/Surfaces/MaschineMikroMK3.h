#ifndef _MASCHINE_MIKRO_MK3_H_
#define _MASCHINE_MIKRO_MK3_H_

// trk2als: Native Instruments Maschine Mikro MK3. No es MIDI: se lee y se
// escribe directo por /dev/hidraw (botones, 16 pads con presión, la perilla,
// la tira táctil, sus luces y la pantallita de 128 x 32). El flujo se basa en
// el del script MMMk3 de Elton47 para Live (Pattern = clips, Scene, Group =
// pistas, Pad Mode = kit, Keyboard, Shift = editar), con lo de Chancho: Step =
// los 16 pasos, Events = los compases, Note Repeat, la palanca en la tira.
//
// Pruebas sin el aparato: TRK_MIKRO=<fifo> (los reportes que manda el Mikro,
// de 64 bytes) y TRK_MIKRO_OUT=<archivo> (lo que se le manda: luces y pantalla).

#include "ControlSurface.h"

class MaschineMikroMK3 : public ControlSurface {
public:
	virtual const char *Name() { return "Maschine Mikro MK3" ; }
	virtual bool Matches(const char *, const char *) { return false ; }   // (no es MIDI)
	virtual void Tick(SurfaceHost &host) ;
	virtual bool Event(SurfaceHost &, unsigned char, unsigned char, unsigned char) { return false ; }
	virtual void ScreenChanged(SurfaceHost &host, ViewType vt) ;
	virtual int Ring(SurfaceHost &host, int &cell) ;
	virtual bool Connected() ;
	virtual bool SelfManaged() { return true ; }
	virtual void Start() ;
	virtual bool Poll(SurfaceHost &host) ;
	virtual int MixBox() ;
	virtual void ProjectChanged() ;
} ;

#endif
