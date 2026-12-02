#include "ControlSurface.h"
#include "LaunchpadMK2.h"
#include <stddef.h>

// trk2als: las superficies que Chancho conoce. Para agregar una: su clase y
// una línea aquí
static LaunchpadMK2 launchpadMK2 ;
static ControlSurface *all[] = {
	&launchpadMK2,
	NULL
} ;

static ControlSurface *active = NULL ;

ControlSurface *Surfaces::Find(const char *usbId, const char *cardId) {
	for (int i = 0; all[i]; i++)
		if (all[i]->Matches(usbId ? usbId : "", cardId ? cardId : "")) return all[i] ;
	return NULL ;
}

ControlSurface *Surfaces::First() { return all[0] ; }
ControlSurface *Surfaces::Active() { return active ; }
void Surfaces::SetActive(ControlSurface *s) { active = s ; }
