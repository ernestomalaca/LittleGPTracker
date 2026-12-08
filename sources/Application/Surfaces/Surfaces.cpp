#include "ControlSurface.h"
#include "LaunchpadMK2.h"
#include "MaschineMikroMK3.h"
#include "MidiCaptain.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

// trk2als: las superficies que Chancho conoce. Para agregar una: su clase y
// una línea aquí
static LaunchpadMK2 launchpadMK2 ;
static MaschineMikroMK3 maschineMikroMK3 ;
static MidiCaptain midiCaptain ;
static ControlSurface *all[] = {
	&launchpadMK2,
	&maschineMikroMK3,
	&midiCaptain,
	NULL
} ;

static ControlSurface *active = NULL ;

ControlSurface *Surfaces::Find(const char *usbId, const char *cardId) {
	for (int i = 0; all[i]; i++)
		if (all[i]->Matches(usbId ? usbId : "", cardId ? cardId : "")) return all[i] ;
	return NULL ;
}

ControlSurface *Surfaces::First() {
	// (pruebas: TRK_LP_NAME="MIDI Captain" elige otra que el Launchpad)
	const char *n = getenv("TRK_LP_NAME") ;
	if (n) for (int i = 0; all[i]; i++) if (!strcmp(all[i]->Name(), n)) return all[i] ;
	return all[0] ;
}
ControlSurface *Surfaces::Active() { return active ; }
void Surfaces::SetActive(ControlSurface *s) { active = s ; }

int Surfaces::Count() {
	int n = 0 ;
	while (all[n]) n++ ;
	return n ;
}

ControlSurface *Surfaces::Get(int i) {
	if (i < 0 || i >= Count()) return NULL ;
	ControlSurface *s = all[i] ;
	return (s == active || s->SelfManaged()) ? s : NULL ;
}

void Surfaces::ProjectChanged() {
	for (int i = 0; all[i]; i++) all[i]->ProjectChanged() ;
}

void Surfaces::StartAll() {
	for (int i = 0; all[i]; i++)
		if (all[i]->SelfManaged()) all[i]->Start() ;
}
