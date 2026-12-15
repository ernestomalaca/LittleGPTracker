#ifndef _MESSAGE_BOX_H_
#define _MESSAGE_BOX_H_

#include "Application/Views/BaseClasses/ModalView.h"
#include <string>

#ifdef MessageBox
#undef MessageBox
#endif

enum MessageBoxList {
	MBL_OK=0,
	MBL_YES,
	MBL_CANCEL,
	MBL_NO,
	MBL_LAST
} ; 

enum MessageBoxButtonFlag {
	MBBF_OK=1,
	MBBF_YES=2,
	MBBF_CANCEL=4,
	MBBF_NO=8
} ;

class MessageBox:public ModalView {
public:
	MessageBox(View &view,const char *message,int btnFlags=MBBF_OK) ;
	virtual ~MessageBox() ;

	virtual void DrawView() ;
	virtual bool KnobLeftRight() { return true ; }   // trk2als: Sí / No, lado a lado
	virtual void OnPlayerUpdate(PlayerEventType ,unsigned int currentTick) ;
	virtual void OnFocus() ;
	virtual void ProcessButtonMask(unsigned short mask,bool pressed) ;
	virtual bool UsesShapes() { return SupportsShapes() ; }
	// trk2als: título en el color de acento (si no, la primera línea de un
	// mensaje de varias líneas hace de título) y nombres propios a los botones
	MessageBox &Title(const char *t) { title_=t ; return *this ; }
	MessageBox &Label(int which,const char *text) ;
	// trk2als: elegir un valor con ← → (el texto de en medio lo da 'text');
	// A es Ok (el primer botón) y B el último (volver)
	MessageBox &Picker(int value,int lo,int hi,std::string (*text)(int)) ;
	int PickedValue() { return pickVal_ ; }
	// trk2als: un segundo valor debajo del primero, cada uno con su nombre:
	// arriba / abajo cambia de renglón, ← → el valor del renglón prendido
	MessageBox &Picker2(const char *label1,const char *label2,int value,int lo,int hi,std::string (*text)(int)) ;
	int PickedValue2() { return pick2Val_ ; }
private:
	int pickVal_, pickLo_, pickHi_ ;
	std::string (*pickText_)(int) ;
	int pick2Val_, pick2Lo_, pick2Hi_, pickRow_ ;
	std::string (*pick2Text_)(int) ;
	std::string pickLabel_[2] ;
	void drawTwoPickers() ;
	void drawShapes() ;
	std::string title_ ;
	std::string label_[MBL_LAST] ;
	std::string message_ ;	
	int button_[4] ;
	int buttonCount_ ;
	int selected_ ;
} ;
#endif