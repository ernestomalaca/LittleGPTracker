#ifndef _LAUNCHPAD_MK2_H_
#define _LAUNCHPAD_MK2_H_

// trk2als: Novation Launchpad MK2 (modo programador). Session (clips y
// escenas), Mixer (faders de 4, palancas XY, stop / mute / solo / rec arm),
// User 1 (secuenciador de batería y melódico), User 2 = Shift.

#include "ControlSurface.h"

class Clip ;
class I_Instrument ;
class ViewData ;

class LaunchpadMK2 : public ControlSurface {
public:
	LaunchpadMK2() : h_(0), viewData_(0), trackColors(0) {}
	virtual const char *Name() { return "Launchpad MK2" ; }
	virtual bool Matches(const char *usbId, const char *cardId) ;
	virtual void Tick(SurfaceHost &host) ;
	virtual bool Event(SurfaceHost &host, unsigned char status, unsigned char d1, unsigned char d2) ;
	virtual void ScreenChanged(SurfaceHost &host, ViewType vt) ;
	virtual int Ring(SurfaceHost &host, int &cell) ;
	virtual bool Connected() ;
private:
	SurfaceHost *h_ ;
	ViewData *viewData_ ;
	const unsigned char (*trackColors)[3] ;
	void lpSay(const char *fmt, ...) ;
	// el secuenciador (User 1)
	I_Instrument *lpMel(int c) ;
	bool lpCanSeq(int c) ;
	int lpSeqTrack() ;
	int lpSeqCell(int c) ;
	Clip *lpSeqClip(int c, unsigned char *idOut) ;
	Clip *lpSeqMake(int c, int pagesAtLeast) ;
	void lpSeqLights(int *want) ;
	void lpSeqVelocity(int d) ;
	void lpSeqNudge(int d) ;
	void lpSeqArrow(int d1) ;
	void lpScreenFocus(int c) ;
	void lpShowScreen() ;
	void lpBarPress(int c, int b, int key, bool mel) ;
	bool lpStepPress(int c, int st, int pitch, I_Instrument *in, bool mel) ;
	bool lpSeqPress(int r, int col) ;
	void lpSeqRelease(int r, int col) ;
} ;

#endif
