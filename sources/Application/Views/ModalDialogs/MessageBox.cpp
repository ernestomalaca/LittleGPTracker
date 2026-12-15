#include "MessageBox.h"
#include "Application/Utils/Latin1.h"
#include <vector>
#include <string>
#include <string.h>

static const char *buttonText[MBL_LAST] = {
	"Ok",
	"Sí",
	"Cancelar",
	"No"
} ;

MessageBox::MessageBox(View &view,const char *message,int btnFlags):
	ModalView(view),
	message_(message) {

	buttonCount_=0 ;
	for (int i=0;i<MBL_LAST;i++) {
		if (btnFlags&(1<<(i))) {
			button_[buttonCount_]=i ;
			buttonCount_++ ;
		}
	}
	selected_=buttonCount_-1 ;
	NAssert(buttonCount_!=0) ;
	pickVal_=pickLo_=pickHi_=0 ;
	pickText_=0 ;
	pick2Val_=pick2Lo_=pick2Hi_=pickRow_=0 ;
	pick2Text_=0 ;
	for (int i=0;i<MBL_LAST;i++) label_[i]=buttonText[i] ;
} ;

MessageBox &MessageBox::Label(int which,const char *text) {
	if (which>=0 && which<MBL_LAST) label_[which]=text ;
	return *this ;
}

MessageBox &MessageBox::Picker(int value,int lo,int hi,std::string (*text)(int)) {
	pickLo_=lo ; pickHi_=hi ; pickText_=text ;
	pickVal_=value<lo?lo:(value>hi?hi:value) ;
	if (pickText_) message_=pickText_(pickVal_) ;
	selected_=0 ;   // (A: Ok)
	return *this ;
}

MessageBox &MessageBox::Picker2(const char *label1,const char *label2,int value,int lo,int hi,std::string (*text)(int)) {
	pickLabel_[0]=label1 ; pickLabel_[1]=label2 ;
	pick2Lo_=lo ; pick2Hi_=hi ; pick2Text_=text ;
	pick2Val_=value<lo?lo:(value>hi?hi:value) ;
	pickRow_=0 ;
	if (pickText_ && pick2Text_)   // (sin formas: los dos renglones como texto)
		message_=pickLabel_[0]+": "+pickText_(pickVal_)+"\n"+pickLabel_[1]+": "+pick2Text_(pick2Val_) ;
	return *this ;
}

MessageBox::~MessageBox() {
} ;

void MessageBox::DrawView() {
	if (SupportsShapes()) { drawShapes() ; return ; }
// message size (trk2als: puede tener varias líneas, separadas por '\n')
	std::vector<std::string> lines ;
	{
		std::string rest=message_ ;
		size_t nl ;
		while ((nl=rest.find('\n'))!=std::string::npos) {
			lines.push_back(rest.substr(0,nl)) ;
			rest=rest.substr(nl+1) ;
		}
		lines.push_back(rest) ;
	}
	int size=0 ;
	for (size_t i=0;i<lines.size();i++) if ((int)lines[i].size()>size) size=lines[i].size() ;

// compute space needed for buttons
// and set window size

	int btnSize=5 ;
	int width=buttonCount_*(btnSize+1)+1 ;
	width=(size>width)?size:width ;
	SetWindow(width,2+lines.size()) ;

// draw text

	int y=0 ;
	GUITextProperties props ;
	SetColor(CD_NORMAL) ;
	for (size_t i=0;i<lines.size();i++) {
		int x=(width-lines[i].size())/2;
		DrawString(x,y++,lines[i].c_str(),props) ;
	}
	
	y=lines.size()+1 ;
	int x ;
	int offset=width/(buttonCount_+1) ;

	for (int i=0;i<buttonCount_;i++) {
		const char *text=label_[button_[i]].c_str() ;
		x=offset*(i+1)-strlen(text)/2 ;
		props.invert_=(i==selected_)?true:false ;
		DrawString(x,y,text,props) ;
	}	
} ;

void MessageBox::OnPlayerUpdate(PlayerEventType ,unsigned int currentTick) {
} ;
void MessageBox::OnFocus() {
} ;
void MessageBox::ProcessButtonMask(unsigned short mask,bool pressed) {
	if (!pressed) return ; // trk2als: soltar botones que abrieron el diálogo no lo cierra
	if (pickText_) {   // trk2als: ← → cambian el valor; A Ok, B volver
		if (mask&EPBM_A) { EndModal(button_[0]) ; return ; }
		if (mask&EPBM_B) { EndModal(button_[buttonCount_-1]) ; return ; }
		if (pick2Text_) {   // dos renglones: arriba / abajo el renglón, ← → su valor
			if (mask&(EPBM_UP|EPBM_DOWN)) { pickRow_=(mask&EPBM_DOWN)?1:0 ; isDirty_=true ; return ; }
			int d2=(mask&EPBM_RIGHT)?1:(mask&EPBM_LEFT)?-1:0 ;
			if (!d2) return ;
			if (pickRow_==0) {
				pickVal_+=d2 ;
				if (pickVal_<pickLo_) pickVal_=pickLo_ ;
				if (pickVal_>pickHi_) pickVal_=pickHi_ ;
			} else {
				pick2Val_+=d2 ;
				if (pick2Val_<pick2Lo_) pick2Val_=pick2Lo_ ;
				if (pick2Val_>pick2Hi_) pick2Val_=pick2Hi_ ;
			}
			message_=pickLabel_[0]+": "+pickText_(pickVal_)+"\n"+pickLabel_[1]+": "+pick2Text_(pick2Val_) ;
			isDirty_=true ;
			return ;
		}
		int d=(mask&(EPBM_RIGHT|EPBM_UP))?1:(mask&(EPBM_LEFT|EPBM_DOWN))?-1:0 ;
		if (d) {
			pickVal_+=d ;
			if (pickVal_<pickLo_) pickVal_=pickLo_ ;
			if (pickVal_>pickHi_) pickVal_=pickHi_ ;
			message_=pickText_(pickVal_) ;
			isDirty_=true ;
		}
		return ;
	}
	if (mask&EPBM_A) {
		EndModal(button_[selected_]) ;
	}
	// trk2als: izquierda / derecha como se ven los botones
	if (mask&EPBM_RIGHT) {
		selected_=(selected_+1) ;
		if (selected_>=buttonCount_) {
			selected_=0 ;
		}
	} 
	if (mask&EPBM_LEFT) {
		selected_=(selected_-1) ;
		if (selected_<0) {
			selected_=buttonCount_-1 ;
		}
	} 
	isDirty_=true ;
} ;


// trk2als: la ventana como la de la ayuda: fondo oscuro, borde claro, el
// título en el color de acento, el texto en claro y los botones como
// pastillas (la elegida, rellena)
void MessageBox::drawShapes() {
	if (pickText_ && pick2Text_) { drawTwoPickers() ; return ; }
	std::vector<std::string> lines ;
	{
		std::string rest=message_ ;
		size_t nl ;
		while ((nl=rest.find('\n'))!=std::string::npos) {
			lines.push_back(rest.substr(0,nl)) ;
			rest=rest.substr(nl+1) ;
		}
		lines.push_back(rest) ;
	}
	std::string title=title_ ;
	if (!title.empty() && message_.empty()) lines.clear() ;   // solo el título
	if (title.empty() && lines.size()>1) {
		title=lines[0] ;
		lines.erase(lines.begin()) ;
	}
	const int PAD=32, LINE=24, BH=36, GAP=16 ;
	// el título puede tener varias líneas (todas en el color de acento)
	std::vector<std::string> tl ;
	{
		std::string rest=title ;
		size_t nl ;
		while ((nl=rest.find('\n'))!=std::string::npos) { tl.push_back(rest.substr(0,nl)) ; rest=rest.substr(nl+1) ; }
		if (!rest.empty()) tl.push_back(rest) ;
	}
	int textW=0 ;
	for (size_t i=0;i<tl.size();i++) if (TextLen(tl[i])*16>textW) textW=TextLen(tl[i])*16 ;
	for (size_t i=0;i<lines.size();i++)
		if (TextLen(lines[i])*16>textW) textW=TextLen(lines[i])*16 ;
	int bw[4], btnW=0 ;
	for (int i=0;i<buttonCount_;i++) {
		bw[i]=(TextLen(label_[button_[i]])+2)*16 ;
		if (bw[i]<96) bw[i]=96 ;
		btnW+=bw[i]+(i?GAP:0) ;
	}
	int w=(textW>btnW?textW:btnW)+2*PAD ;
	if (w<352) w=352 ;
	if (w>624) w=624 ;
	int h=PAD+(tl.empty()?0:(int)tl.size()*LINE+8)+(int)lines.size()*LINE+16+BH+PAD ;
	int x=(640-w)/2, y=(480-h)/2 ;
	DrawPanel(x,y,w,h) ;

	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL) ;
	GUIColor acc=ColorOf(CD_HILITE2), dim=Mix(bg,fg,40) ;
	int ty=y+PAD ;
	for (size_t i=0;i<tl.size();i++) {
		DrawText(x+(w-TextLen(tl[i])*16)/2,ty,tl[i].c_str(),acc,1) ;
		ty+=LINE ;
	}
	if (!tl.empty()) ty+=8 ;
	for (size_t i=0;i<lines.size();i++) {
		DrawText(x+(w-TextLen(lines[i])*16)/2,ty,lines[i].c_str(),fg,1) ;
		ty+=LINE ;
	}
	// todo centrado: título, texto y botones
	int bx=x+(w-btnW)/2, by=y+h-PAD-BH ;
	for (int i=0;i<buttonCount_;i++) {
		const std::string &t=label_[button_[i]] ;
		int tx=bx+(bw[i]-TextLen(t)*16)/2, tyb=by+(BH-16)/2 ;
		if (i==selected_) {
			FillRect(bx,by,bw[i],BH,acc,6) ;
			DrawText(tx,tyb,t.c_str(),bg,1) ;
		} else {
			FrameRect(bx,by,bw[i],BH,dim,6,2) ;
			DrawText(tx,tyb,t.c_str(),fg,1) ;
		}
		bx+=bw[i]+GAP ;
	}
}


// trk2als: dos valores, uno sobre otro (enviar MIDI / recibir MIDI de): el
// nombre de cada uno y debajo su valor; el renglón prendido lleva el nombre
// en el color de acento, su valor en una franja y las flechas < >
void MessageBox::drawTwoPickers() {
	const int PAD=24, LINE=24, BH=36, GAP=16, ROWH=28 ;
	std::string val[2] ;
	val[0]=pickText_(pickVal_) ;
	val[1]=pick2Text_(pick2Val_) ;
	int textW=TextLen(title_)*16 ;
	for (int r=0;r<2;r++) {
		if (TextLen(pickLabel_[r])*16>textW) textW=TextLen(pickLabel_[r])*16 ;
		if ((TextLen(val[r])+6)*16>textW) textW=(TextLen(val[r])+6)*16 ;
	}
	int bw[4], btnW=0 ;
	for (int i=0;i<buttonCount_;i++) {
		bw[i]=(TextLen(label_[button_[i]])+2)*16 ;
		if (bw[i]<96) bw[i]=96 ;
		btnW+=bw[i]+(i?GAP:0) ;
	}
	int w=(textW>btnW?textW:btnW)+2*PAD ;
	if (w<352) w=352 ;
	if (w>624) w=624 ;
	int h=PAD+LINE+2*(12+LINE+ROWH)+20+BH+PAD ;
	int x=(640-w)/2, y=(480-h)/2 ;
	DrawPanel(x,y,w,h) ;
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL) ;
	GUIColor acc=ColorOf(CD_HILITE2), dim=Mix(bg,fg,40) ;
	int ty=y+PAD ;
	DrawText(x+(w-TextLen(title_)*16)/2,ty,title_.c_str(),fg,1) ;
	ty+=LINE ;
	for (int r=0;r<2;r++) {
		bool on=(r==pickRow_) ;
		ty+=12 ;
		DrawText(x+(w-TextLen(pickLabel_[r])*16)/2,ty,pickLabel_[r].c_str(),on?acc:dim,1) ;
		ty+=LINE ;
		if (on) {
			FillRect(x+14,ty,w-28,ROWH,Mix(bg,acc,22),4) ;
			DrawText(x+24,ty+6,"<",fg,1) ;
			DrawText(x+w-24-16,ty+6,">",fg,1) ;
		}
		DrawText(x+(w-TextLen(val[r])*16)/2,ty+6,val[r].c_str(),on?fg:dim,1) ;
		ty+=ROWH ;
	}
	int bx=x+(w-btnW)/2, by=y+h-PAD-BH ;
	for (int i=0;i<buttonCount_;i++) {
		const std::string &t=label_[button_[i]] ;
		int tx=bx+(bw[i]-TextLen(t)*16)/2, tyb=by+(BH-16)/2 ;
		if (i==selected_) {
			FillRect(bx,by,bw[i],BH,acc,6) ;
			DrawText(tx,tyb,t.c_str(),bg,1) ;
		} else {
			FrameRect(bx,by,bw[i],BH,dim,6,2) ;
			DrawText(tx,tyb,t.c_str(),fg,1) ;
		}
		bx+=bw[i]+GAP ;
	}
}
