// trk2als: el motor "acid" del sinte: una TB-303 (Open303 de Robin Schmidt,
// MIT; la copia de ChooChooTracker). Una por instrumento: es monofónico,
// como la 303 (una nota encimada con la anterior se desliza)
#ifndef _ACID_VOICE_H_
#define _ACID_VOICE_H_

class AcidVoiceImpl ;

class AcidVoice {
public:
	AcidVoice() ;
	~AcidVoice() ;
	// todo 0..1: CORTE, RESO, ENV, DECAY, ACENTO, SLIDE; onda 0 sierra, 1 cuadrada
	void Set(float cutoff,float reso,float env,float decay,float accent,float slide,int wave) ;
	void Trigger(int note,bool accent) ;   // nota nueva (sin la anterior)
	void Slide(int note,bool accent) ;     // encimada con la anterior: se desliza
	void Release() ;
	void Kill() ;
	// la nota de ahora con decimales (lo de la MOD / transponer): lo que no es
	// entero va como pitch bend. Deja 'frames' samples de 16 bits (uno cada 'stride')
	void Render(float note,short *out,int frames,int stride) ;
	// lo mismo sin tocar la afinación: la nota que sonaba, tal cual
	void Hold(short *out,int frames,int stride) ;
	int Note() const ;   // la que está sonando (-1 ninguna)
private:
	AcidVoiceImpl *impl_ ;
} ;

#endif
