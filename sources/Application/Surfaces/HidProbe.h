#ifndef _HID_PROBE_H_
#define _HID_PROBE_H_

#include <string>

// trk2als: diagnóstico de controladores USB que no son MIDI (Native
// Instruments: Maschine Mikro MK3, ...). Cada 2 s busca aparatos de NI; al
// encontrar uno anota en log.txt lo que ve (ids, interfaces, hidraw, si se
// puede abrir) y los primeros mensajes que manda al tocarlo.
namespace HidProbe {
	void Start() ;
	bool TakeMessage(std::string &out) ;   // un aviso para la pantalla (hilo principal)
}

#endif
