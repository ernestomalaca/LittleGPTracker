#include "View.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "System/Console/Trace.h"
#include "Application/Player/Player.h"
#include "Application/Utils/char.h"
#include "Application/AppWindow.h"
#include "System/FileSystem/FileSystem.h"
#include <fstream>
#include "Application/Model/Config.h"
#include "Application/Utils/Latin1.h"
#include "ModalView.h"
#include "Application/Views/MidiCapture.h"
#include "Application/Views/ModalDialogs/MessageBox.h"
#include "Application/Model/Scale.h"
#include "Application/Instruments/SampleInstrument.h"
#include "Application/Views/ViewData.h"

bool View::initPrivate_=false ;

// trk2als: modo tocar
bool View::tocarOn_=false ;
int View::tocarOct_=3, View::tocarBank_=0, View::tocarLit_=0, View::tocarLast_=-1 ;
bool View::tocarChord_=false ;
int View::tocarStrum_=0 ;
int View::noteVel_=100 ;

std::string View::TocarName(ViewData *vd, int pitch, bool withOct) {
	if (!vd || !vd->project_) return "-" ;
	int scale=vd->project_->GetScale() ;
	if (scale<=0) scale=1 ;
	return SpellPitch(scale,vd->project_->GetScaleRoot(),pitch,withOct) ;
}

bool View::TocarTriad(ViewData *vd, int ch, int k, int out[3], char *name) {
	bool kit ;
	int n0=TocarNote(vd,ch,k,&kit) ;
	if (n0<0 || kit) return false ;
	Project *p=vd->project_ ;
	int scale=p->GetScale() ;
	if (scale<=0) scale=1 ;
	int root=((p->GetScaleRoot()%12)+12)%12 ;
	int base=12*(tocarOct_+2)+root ;
	for (int j=0;j<3;j++) out[j]=ScaleShift(scale,root,base,k+2*j) ;
	if (name) {   // (la raíz escrita como en la escala: Bb, no A#)
		int t=((out[1]-out[0])%12+12)%12, f=((out[2]-out[0])%12+12)%12 ;
		const char *q=(t==3&&f==6)?"°":(t==4&&f==8)?"+":(t==3)?"m":"" ;
		sprintf(name,"%s%s",SpellPitch(scale,root,out[0],false).c_str(),q) ;
	}
	return true ;
}

int View::TocarNote(ViewData *vd, int ch, int k, bool *kit) {
	if (kit) *kit=false ;
	if (!vd || !vd->project_ || k<0 || k>7 || ch<0 || ch>=SONG_CHANNEL_COUNT) return -1 ;
	Project *p=vd->project_ ;
	int owner=p->GetTrackInstrument(ch) ;
	if (owner<0) return -1 ;
	I_Instrument *in=p->GetInstrumentBank()->GetInstrument(owner) ;
	if (!in) return -1 ;
	if (in->GetType()==IT_SAMPLE && ((SampleInstrument *)in)->IsKit()) {   // los pads 1..8 (o 9..16)
		if (kit) *kit=true ;
		int n=((SampleInstrument *)in)->KitBase()+tocarBank_*8+k ;
		return n>127?127:n ;
	}
	// melódico: los grados de la escala del proyecto desde la raíz (en Off, la mayor)
	int scale=p->GetScale() ;
	if (scale<=0) scale=1 ;
	int root=((p->GetScaleRoot()%12)+12)%12 ;
	int base=12*(tocarOct_+2)+root ;   // (C3 = 60)
	return ScaleShift(scale,root,base,k) ;
}

int View::margin_=0 ;
int View::songRowCount_; //=21 sets screen height among other things
bool View::miniLayout_=false ;
int View::altRowNumber_ = 4;

View::View(GUIWindow &w,ViewData *viewData):
	w_(w),
	modalView_(0),
	modalViewCallback_(0),
	hasFocus_(false),
	topTab_(-2),
	topRunning_(false),
	topLinks_(-1),
	topTempo_(0),
	topCtxRoom_(0),
	topCtxLen_(0),
	topMarq_(0),
	topIdleShown_(false)
{
  for (int k=0;k<12;k++) topHeld_[k]=-1 ;   // trk2als
  if (!initPrivate_) 
  {
	   GUIRect rect=w.GetRect() ;
     miniLayout_=(rect.Width()<320);
	   View::margin_=0 ;
		// trk2als: la Session es una rejilla de bloques grandes de 8 escenas
		// (SESSIONROWS en config.xml: 8 o 12)
		{
			const char *sr=Config::GetInstance()->GetValue("SESSIONROWS") ;
			int rows=sr?atoi(sr):8 ;
			if (rows!=12) rows=8 ;
			songRowCount_ = miniLayout_ ? 16:rows;
		}

		const char *altRowStr = Config::GetInstance()->GetValue("ALTROWNUMBER");
		if (altRowStr) {
			altRowNumber_ = atoi(altRowStr);
		}

     initPrivate_=true ;
  }
	mask_=0 ;
	viewMode_=VM_NORMAL ;
	locked_=false ;
	viewData_=viewData;
	NOTIFICATION_TIMEOUT = 1500;
	displayNotification_ = "";
	noticePending_ = false;
    // Initialize VU meter inertia tracking
    for (int i = 0; i < 8; i++) {
        prevLeftVU_[i] = 0;
        prevRightVU_[i] = 0;
    }
} ;

GUIPoint View::GetAnchor() {
	int width=40 ;
	int height=30 ;
	return GUIPoint((width-SONG_CHANNEL_COUNT*3)/2+2,(height-View::songRowCount_)/2) ;
}

GUIPoint View::GetTitlePosition() {
#ifndef PLATFORM_CAANOO
	return GUIPoint(0,0) ;
#else
	return GUIPoint(0,1) ;
#endif
} ;

bool View::Lock() {
	if (locked_) return false ;
	locked_=true ;
	return true ;
} ;

void View::WaitForObject() {
	while (locked_) {} ;
}

void View::Unlock() {
	locked_=false ;
}

void View::drawMap() {
    // trk2als: el mapa de pantallas se quitó para ganar espacio;
    // SCREENMAP=YES en config.xml lo vuelve a mostrar
    static int showMap=-1 ;
    if (showMap<0) {
        const char *s=Config::GetInstance()->GetValue("SCREENMAP") ;
        showMap=(s && !strcmp(s,"YES"))?1:0 ;
    }
    if (!showMap) return ;
    if (!miniLayout_) {
        GUIPoint anchor=GetAnchor() ;
		GUIPoint pos(View::margin_,anchor._y);
    	GUITextProperties props ;

		//draw entire map
		SetColor(CD_HILITE1) ;
    	char buffer[5] ;
		props.invert_=true ;
		//row1
		sprintf(buffer,"P G ");
        DrawString(pos._x,pos._y,buffer,props) ;
		pos._y++ ;		
		//row2
		sprintf(buffer,"SCPI");
        DrawString(pos._x,pos._y,buffer,props) ;
		pos._y++ ;		
		//row3
        sprintf(buffer, " MTT");
        DrawString(pos._x,pos._y,buffer,props) ;

		//draw current screen on map
		SetColor(CD_HILITE2) ;
		pos._y = anchor._y;
		switch(viewType_)
		{
		case VT_PROJECT:
	        DrawString(pos._x,pos._y,"P",props) ;
			break;
		case VT_INSTRUMENT:
			pos._x+=3;
			pos._y+=1;
	        DrawString(pos._x,pos._y,"I",props) ;
			break;
		case VT_TABLE: //under phrase
			pos._x+=2;
			pos._y+=2;
	        DrawString(pos._x,pos._y,"T",props) ;
			break;
		case VT_TABLE2: //under instrument
			pos._x+=3;
			pos._y+=2;
	        DrawString(pos._x,pos._y,"T",props) ;
			break;
		case VT_GROOVE:
			pos._x+=2;
	        DrawString(pos._x,pos._y,"G",props) ;
			break;
        case VT_MIXER:
            pos._x+=1;
			pos._y+=2;
	        DrawString(pos._x,pos._y,"M",props) ;
			break;
		default: //VT_SONG
			pos._y+=1;
	        DrawString(pos._x,pos._y,"S",props) ;
			int foo=0;
		}

	}//!minilayout
}

void View::drawNotes(int x0, int dx) {

    if (!miniLayout_) {

		refreshTopBar() ;
		GUIPoint anchor=GetAnchor() ;
		int initialX = (x0 >= 0) ? x0 : View::margin_+10 ;
		int initialY = anchor._y+23 ;
		GUIPoint pos(initialX,initialY) ;
		GUITextProperties props ;

        Player *player=Player::GetInstance() ;
		
		//column banger refactor
		props.invert_= true;
        for (int i=0;i<SONG_CHANNEL_COUNT;i++) {
			if (i==viewData_->songX_) {
				SetColor(CD_HILITE2) ;
			} else {
				SetColor(CD_HILITE1) ;
			}
			if (player->IsRunning() && viewData_->playMode_ != PM_AUDITION) {
				DrawString(pos._x,pos._y,player->GetPlayedNote(i),props) ; //row for the note values
				pos._y++ ;
				DrawString(pos._x,pos._y,player->GetPlayedOctive(i),props) ; //row for the octive values
				// trk2als: el número de instrumento ya no (la pista lo dice)
			} else {
				DrawString(pos._x,pos._y,"  ",props) ; //row for the note values
				pos._y++ ;
				DrawString(pos._x,pos._y,"  ",props) ; //row for the octive values
			}
			pos._y = initialY ;
			pos._x+= dx;
		}
     }
}

void View::DoModal(ModalView *view,ModalViewCallback cb) {
	modalView_=view ;
	modalView_->OnFocus() ;
	modalViewCallback_=cb ;
	isDirty_=true ;
} ;

void View::Redraw() {
	AppWindow &aw=(AppWindow &)w_ ;
	int layer=aw.ShapeLayer() ;
	if (modalView_) {
		if (isDirty_) {
			ClearShapes() ;
			DrawView() ;
		}
		// trk2als: la ventana dibuja sus figuras en su propia capa, encima
		aw.SetShapeLayer(layer+1) ;
		modalView_->Redraw() ;
		aw.SetShapeLayer(layer) ;
	} else {
		ClearShapes() ;   // trk2als: cada vista vuelve a poner sus figuras
		DrawView() ;
		aw.TrimShapeLayers(layer) ;   // las ventanas que ya se cerraron
	}
	isDirty_=false ;
} ;

bool View::TickChain() {
	bool d=Tick() ;
	if (modalView_ && modalView_->TickChain()) d=true ;
	return d ;
}

bool View::ModalChainShapes() {
	if (!modalView_) return true ;
	return modalView_->UsesShapes() && modalView_->ModalChainShapes() ;
}

void View::SetDirty(bool isDirty) {
	isDirty_=true ;
} ;

void View::ProcessButton(unsigned short mask, bool pressed) {
	isDirty_=false ;
	if (modalView_) {
		modalView_->ProcessButton(mask,pressed);
		modalView_->isDirty_;
		if (modalView_->IsFinished()) {
			// process callback sending the modal dialog
			// trk2als: el callback puede abrir otra ventana (DoModal): esa se queda
			ModalView *done=modalView_ ;
			if (modalViewCallback_) {
				modalViewCallback_(*this,*done) ;
			}
			if (modalView_==done) modalView_=0 ;
			delete done ;
			isDirty_=true ;
		}
	} else {
		ProcessButtonMask(mask,pressed);
	}
	if (isDirty_) ((AppWindow &)w_).SetDirty() ;
} ;

void View::Clear() {
	((AppWindow &)w_).Clear() ;
}

void View::SetColor(ColorDefinition cd) {
	((AppWindow &)w_).SetColor(cd) ;
} ;

void View::ClearRect(int x,int y,int w,int h) {
	GUIRect rect(x,y,(x+w),(y+h)) ;
	w_.ClearRect(rect) ;
} ;

// trk2als: pinceles
bool View::SupportsShapes() { return ((AppWindow &)w_).SupportsShapes(); }
void View::ClearShapes() { ((AppWindow &)w_).ClearShapes(); }
void View::FillRect(int x, int y, int w, int h, GUIColor c, int radius) {
	((AppWindow &)w_).AddRect(x, y, w, h, c, radius, 0);
}
void View::FrameRect(int x, int y, int w, int h, GUIColor c, int radius, int thick) {
	((AppWindow &)w_).AddRect(x, y, w, h, c, radius, thick < 1 ? 1 : thick);
}
void View::DrawText(int x, int y, const char *txt, GUIColor c, int scale) {
	((AppWindow &)w_).AddText(x, y, txt, c, scale);
}
void View::DrawTextUp(int x, int y, const char *txt, GUIColor c) {
	((AppWindow &)w_).AddText(x, y, txt, c, 1 | TEXT_UP);
}
// un color del tema en config.xml ("RRGGBB"; con idx, el n-ésimo de una lista "a,b,c")
bool View::ThemeColor(const char *key, GUIColor &out, int idx) {
	const char *v = Config::GetInstance()->GetValue(key) ;
	if (!v) return false ;
	while (idx-- > 0) { v = strchr(v, ',') ; if (!v) return false ; v++ ; }
	while (*v == ' ') v++ ;
	char *end ;
	unsigned long c = strtoul(v, &end, 16) ;
	if (end - v != 6) return false ;
	out = GUIColor((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF) ;
	return true ;
}

GUIColor View::LinkGreen() {   // el verde de Link (y de "suena"); el tema lo cambia con GREENCOLOR
	static int gen = -1 ;
	static GUIColor c(0x3E, 0xCF, 0xAA) ;
	if (gen != Config::Generation()) {
		gen = Config::Generation() ;
		c = GUIColor(0x3E, 0xCF, 0xAA) ;
		ThemeColor("GREENCOLOR", c) ;
	}
	return c ;
}

int View::GridPct(int p) {
	GUIColor bg = ColorOf(CD_BACKGROUND) ;
	bool light = bg._r * 77 + bg._g * 151 + bg._b * 28 > 150 * 256 ;
	return light ? (p * 2 < p + 14 ? p * 2 : p + 14) : p ;
}

bool View::panelOn_ = false;
GUIColor View::panelBg_(0, 0, 0), View::panelFg_(255, 255, 255);
GUIColor View::ColorOf(ColorDefinition cd) {
	if (panelOn_ && cd == CD_BACKGROUND) return panelBg_;
	if (panelOn_ && cd == CD_NORMAL) return panelFg_;
	return ((AppWindow &)w_).GetColor(cd);
}
GUIColor View::Mix(GUIColor a, GUIColor b, int t) {
	// t en porcentaje: 0 = a, 100 = b
	return GUIColor((a._r * (100 - t) + b._r * t) / 100, (a._g * (100 - t) + b._g * t) / 100,
	                (a._b * (100 - t) + b._b * t) / 100);
}

void View::DrawString(int x,int y,const char *txt,GUITextProperties &props) {
	GUIPoint pos(x,y) ;
	w_.DrawString(txt,pos,props) ;
} ;

/*
	Displays the saved notification for 1 second
*/
void View::EnableNotification() {
	// trk2als: con figuras, el aviso va abajo en letras blancas, en el mismo
	// lugar que en la Session (en todas las pantallas)
	if (SupportsShapes() && !miniLayout_) return ;   // lo pinta AppWindow encima de todo (NoticeText)
	if ((SDL_GetTicks() - notificationTime_) <= NOTIFICATION_TIMEOUT) {
		SetColor(CD_NORMAL);
		GUITextProperties props;
        int xOffset = 4;
        // support single-line or two-line notifications separated by '\n'
        size_t nl = displayNotification_.find('\n');
		if (nl == std::string::npos) {
			DrawString(xOffset, notiDistY_, displayNotification_.c_str(), props);
		} else {
			std::string line1 = displayNotification_.substr(0, nl);
			std::string line2 = displayNotification_.substr(nl + 1);
			DrawString(xOffset, notiDistY_, line1.c_str(), props);
			DrawString(xOffset, notiDistY_ + 1, line2.c_str(), props);
		}
    } else {
		displayNotification_ = "";
	}
}

/*
    Set displayed notification
    Saves the current time
    Optionally set display y offset if not in a project (default == 2)
    Allows negative offsets, use with care!
*/
void View::SetNotification(const char *notification, int offset) {
    notificationTime_ = SDL_GetTicks();
    displayNotification_ = notification;
    notiDistY_ = offset;
    isDirty_ = true;
    noticePending_ = true;
    // que se borre solo aunque no se toque nada
    struct W { static Uint32 wake(Uint32, void *) {
        SDL_Event e; memset(&e, 0, sizeof(e));
        e.type = SDL_WINDOWEVENT; e.window.event = SDL_WINDOWEVENT_EXPOSED;
        SDL_PushEvent(&e); return 0; } };
    SDL_AddTimer(NOTIFICATION_TIMEOUT + 40, W::wake, 0);
}

// el aviso que se está viendo (con figuras: AppWindow lo pinta abajo)
bool View::NoticeText(std::string &out) {
    if (miniLayout_ || displayNotification_.empty() ||
        (SDL_GetTicks() - notificationTime_) > NOTIFICATION_TIMEOUT) return false;
    out = ToLatin1(displayNotification_.c_str());
    size_t nl = out.find('\n');
    if (nl != std::string::npos) out = out.substr(0, nl) + " " + out.substr(nl + 1);
    return true;
}

bool View::NoticeExpired() {
    if (!noticePending_ || (SDL_GetTicks() - notificationTime_) <= NOTIFICATION_TIMEOUT) return false;
    noticePending_ = false;
    return true;
}

void View::drawVUMeter(uint8_t leftBars, uint8_t rightBars, GUIPoint pos,
                       GUITextProperties props, int vuIndex, bool forceRedraw) {
    // Clamp bars to VU meter height
    leftBars = (leftBars > VU_METER_HEIGHT) ? VU_METER_HEIGHT : leftBars;
    rightBars = (rightBars > VU_METER_HEIGHT) ? VU_METER_HEIGHT : rightBars;

    // Apply inertia effect: fast rise, slow fall
    const int maxStepUp = 2;    // fast rise (up to 2 bars per update)
    const int maxStepDown = 1;  // slow fall (only 1 bar per update)

    // Left channel inertia
    if (leftBars > prevLeftVU_[vuIndex]) {
        // Rising: allow faster response (up to maxStepUp)
        int diff = leftBars - prevLeftVU_[vuIndex];
        if (diff > maxStepUp) {
            leftBars = prevLeftVU_[vuIndex] + maxStepUp;
        }
    } else if (leftBars < prevLeftVU_[vuIndex]) {
        // Falling: limit to maxStepDown for inertia
        int diff = prevLeftVU_[vuIndex] - leftBars;
        if (diff > maxStepDown) {
            leftBars = prevLeftVU_[vuIndex] - maxStepDown;
        }
    }

    // Right channel inertia
    if (rightBars > prevRightVU_[vuIndex]) {
        int diff = rightBars - prevRightVU_[vuIndex];
        if (diff > maxStepUp) {
            rightBars = prevRightVU_[vuIndex] + maxStepUp;
        }
    } else if (rightBars < prevRightVU_[vuIndex]) {
        int diff = prevRightVU_[vuIndex] - rightBars;
        if (diff > maxStepDown) {
            rightBars = prevRightVU_[vuIndex] - maxStepDown;
        }
    }

    // Skip redraw if values unchanged (unless forced)
    if (!forceRedraw && leftBars == prevLeftVU_[vuIndex] &&
        rightBars == prevRightVU_[vuIndex]) {
        return;
    }

    // Store current values for next update
    prevLeftVU_[vuIndex] = leftBars;
    prevRightVU_[vuIndex] = rightBars;

    // Draw the VU meter bars (simple bar representation)
    std::string bar = "";
    for (int i = 0; i < VU_METER_HEIGHT; i++) {
        if (i < leftBars) {
            bar += "|";
        } else {
            bar += " ";
        }
    }
    bar += " ";
    for (int i = 0; i < VU_METER_HEIGHT; i++) {
        if (i < rightBars) {
            bar += "|";
        } else {
            bar += " ";
        }
    }
    DrawString(pos._x, pos._y, bar.c_str(), props);
}


/************************************************************
 trk2als: pinceles compartidos: barra superior y barra de ayuda
 ************************************************************/

std::string View::projectName_ ;
unsigned short View::pressedButton_=0 ;
unsigned short View::physMask_=0 ;
bool View::selChord_=false ;

// trk2als: la marquesina: quieto 1.5 s, el texto que no cabe avanza una letra
// cada 250 ms (y da la vuelta)
unsigned long View::lastInputMs_=0 ;
int View::marqueeOffset(int len, int delay) {
	unsigned long now=System::GetInstance()->GetClock() ;
	unsigned long idle=now-lastInputMs_ ;
	if (idle<(unsigned long)delay) return 0 ;
	return int(((idle-delay)/250)%(unsigned long)(len+3)) ;
}

// trk2als: la pila y el calor de la consola, para la barra de arriba. Se leen
// del sistema cada 5 s (son dos archivitos); -1 = no se sabe (no se dibuja).
// TRK_FAKEBATT="35,1,83" (pila, cargando, grados) para probar sin consola
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
static int battPct_=-1, battCharging_=0, heatC_=-1 ;

// trk2als: las pre-escuchas, prendidas de entrada; se recuerdan en un archivo
static int auditionOn_=-1 ;
bool View::AuditionOn() {
	if (auditionOn_<0) {
		int v=1 ;
		std::ifstream i(Path("bin:preescucha.txt").GetPath().c_str()) ;
		if (!(i>>v)) v=1 ;
		auditionOn_=v?1:0 ;
	}
	return auditionOn_==1 ;
}
void View::SetAuditionOn(bool on) {
	auditionOn_=on?1:0 ;
	std::ofstream o(Path("bin:preescucha.txt").GetPath().c_str()) ;
	o<<auditionOn_<<"\n" ;
}
static int battDrawn_=-2, heatDrawn_=-2, chargeDrawn_=-2 ;
static unsigned long battReadMs_=0 ;
static bool battReadOnce_=false ;

static bool readSmall(const char *path, char *buf, int n) {
	int fd=open(path,O_RDONLY) ;
	if (fd<0) return false ;
	int got=(int)read(fd,buf,n-1) ;
	close(fd) ;
	if (got<=0) return false ;
	buf[got]=0 ;
	return true ;
}

static void pollBattery() {
	unsigned long now=System::GetInstance()->GetClock() ;
	if (battReadOnce_ && now-battReadMs_<5000) return ;
	battReadOnce_=true ;
	battReadMs_=now ;
	const char *fake=getenv("TRK_FAKEBATT") ;
	if (fake) { sscanf(fake,"%d,%d,%d",&battPct_,&battCharging_,&heatC_) ; return ; }
	char buf[64], path[300] ;
	battPct_=-1 ; battCharging_=0 ;
	DIR *d=opendir("/sys/class/power_supply") ;
	if (d) {
		struct dirent *e ;
		while ((e=readdir(d))!=NULL) {
			if (e->d_name[0]=='.') continue ;
			snprintf(path,sizeof(path),"/sys/class/power_supply/%s/capacity",e->d_name) ;
			if (!readSmall(path,buf,sizeof(buf))) continue ;
			battPct_=atoi(buf) ;
			if (battPct_<0) battPct_=0 ;
			if (battPct_>100) battPct_=100 ;
			snprintf(path,sizeof(path),"/sys/class/power_supply/%s/status",e->d_name) ;
			if (readSmall(path,buf,sizeof(buf))) battCharging_=(buf[0]=='C' || buf[0]=='F') ;   // Charging / Full
			break ;
		}
		closedir(d) ;
	}
	heatC_=-1 ;
	if (readSmall("/sys/class/thermal/thermal_zone0/temp",buf,sizeof(buf))) {
		int t=atoi(buf) ;
		heatC_=t>1000?t/1000:t ;
	}
	// trk2als: al registro cada 30 s (cada sexta lectura): la temperatura y la pila
	static int polls=0 ;
	if (heatC_>=0 && (polls++%6)==0) {
		printf("[TEMP] %d C, pila %d%%%s\n",heatC_,battPct_,battCharging_?" cargando":"") ;
		fflush(stdout) ;
	}
}

// 0 bien, 1 tibia (75), 2 caliente (80): los mismos escalones con que el warp se modera
static int heatStep() { return heatC_>=80?2:(heatC_>=75?1:0) ; }
// la pila se redibuja al cambiar de escalón de 5%
static int battStep() { return battPct_<0?-1:battPct_/5 ; }

void View::refreshTopBar() {
	pollBattery() ;
	if (topTab_>=-1 && (battStep()!=battDrawn_ || heatStep()!=heatDrawn_ || battCharging_!=chargeDrawn_)) {
		std::string ctx=topCtx_ ;
		drawTopBar(topTab_,ctx.c_str()) ;
		return ;
	}
	if (topTab_<-1) return ;
	bool idleNow=!topCtxIdle_.empty() && System::GetInstance()->GetClock()-lastInputMs_>=1500 ;
	if (idleNow!=topIdleShown_ || (topCtxRoom_>0 && topCtxLen_>topCtxRoom_ && marqueeOffset(topCtxLen_,topIdleShown_?3000:1500)!=topMarq_)) {
		std::string ctx=topCtx_ ;
		drawTopBar(topTab_,ctx.c_str()) ;
		return ;
	}
	Player *player=Player::GetInstance() ;
	bool running=player && player->IsRunning() ;
	int links=(player && player->LinkOn())?player->LinkPeers():-1 ;
	int held[12] ;
	MidiCapture::HeldClasses(held) ;
	bool pianoChanged=memcmp(held,topHeld_,sizeof(held))!=0 ;
	if (running!=topRunning_ || viewData_->project_->GetTempo()!=topTempo_ || links!=topLinks_ || pianoChanged) {
		std::string ctx=topCtx_ ;
		drawTopBar(topTab_,ctx.c_str()) ;
	}
}

bool View::drawTopBar(int tab, const char *context) {
	if (miniLayout_ || !SupportsShapes()) { topTab_=-2 ; return false ; }
	topTab_=tab ;
	topCtx_=context?context:"" ;
	((AppWindow &)w_).ClearShapesAbove(32) ;   // la barra anterior (si no, se apilaban)
	// trk2als: barra de 32 px (dos renglones de la rejilla) con la letra
	// grande: 16 px por letra, 40 letras a lo ancho
	GUIColor bg=ColorOf(CD_BACKGROUND) ;
	GUIColor fg=ColorOf(CD_NORMAL) ;
	GUIColor hi2=ColorOf(CD_HILITE2) ;
	GUIColor dim=Mix(bg,fg,55) ;
	const int H=32 ;
	const int TY=8 ;   // renglón del texto
	FillRect(0,0,640,H-2,Mix(bg,fg,10)) ;
	FillRect(0,H-2,640,2,Mix(bg,fg,20)) ;
	int x=8 ;
	// el proyecto (8 letras)
	std::string set=projectName_.empty()?"CHANCHO6":projectName_ ;
	for (size_t i=0;i<set.size();i++) if (set[i]>='a' && set[i]<='z') set[i]=set[i]-'a'+'A' ;
	// trk2als: en el Proyecto (tab<0) va el nombre completo y sin pestañas
	if (set.size()>(tab<0?26u:8u)) set=set.substr(0,tab<0?26:8) ;
	DrawText(x,TY,set.c_str(),hi2,1) ;
	x+=16*int(set.size())+12 ;
	// pestañas de tres letras
	// trk2als: el 4º lugar es FX (a la derecha del instrumento); en la mixer (abajo) dice MIX
	const char *tabs[4]={"SES","CLP","INS",tab==TAB_MIX?"MIX":"FX"} ;
	int on=tab==TAB_FX?TAB_MIX:tab ;
	for (int t=0;t<4 && tab>=0;t++) {
		int w=16*3+8 ;
		if (t==on) {
			FillRect(x,3,w,H-8,hi2,3) ;
			DrawText(x+4,TY,tabs[t],bg,1) ;
		} else {
			DrawText(x+4,TY,tabs[t],dim,1) ;
		}
		x+=w+2 ;
	}
	x+=8 ;
	// a la derecha: tempo y reproducción
	Player *player=Player::GetInstance() ;
	char right[16] ;
	snprintf(right,sizeof(right),"%d",viewData_->project_->GetTempo()) ;
	int rx=640-8-16*int(strlen(right)) ;
	bool running=player && player->IsRunning() ;
	topRunning_=running ;
	topTempo_=viewData_->project_->GetTempo() ;
	int px=rx-20 ;
	if (running) {   // triángulo de play
		for (int k=0;k<12;k++) FillRect(px+k,9+k/2,1,13-k,LinkGreen()) ;   // verde, como el play de Live
	} else {         // cuadrado de stop
		FillRect(px,10,11,11,dim) ;
	}
	DrawText(rx,TY,right,fg,1) ;
	// trk2als: Ableton Link: "1 LINK" en verde cuando hay alguien; si está
	// prendido y buscando, solo el contorno
	topLinks_=-1 ;
	if (player && player->LinkOn()) {
		int n=player->LinkPeers() ;
		topLinks_=n ;
		char lk[16] ;
		if (n>0) snprintf(lk,sizeof(lk),"%d LINK%s",n,n==1?"":"S") ;
		else snprintf(lk,sizeof(lk),"LINK") ;
		int lw=8*int(strlen(lk))+14 ;
		px-=lw+10 ;
		if (n>0) {
			FillRect(px,6,lw,19,LinkGreen(),4) ;
			DrawText(px+7,TY+2,lk,bg,0) ;
		} else {
			FrameRect(px,6,lw,19,Mix(bg,LinkGreen(),55),4,2) ;
			DrawText(px+7,TY+2,lk,Mix(bg,LinkGreen(),70),0) ;
		}
	}
	// trk2als: el pianito (una octava, como el del M8): las notas que tocas en
	// el teclado MIDI, prendidas del color de la pista, sin importar la octava
	{
		int held[12] ;
		MidiCapture::HeldClasses(held) ;
		for (int k=0;k<12;k++) topHeld_[k]=held[k] ;
		const int PW=56, PH=20 ;
		px-=PW+14 ;
		int ky=5 ;
		static const int wk[7]={0,2,4,5,7,9,11}, bk[5]={1,3,6,8,10}, bkAfter[5]={0,1,3,4,5} ;
		int ww=PW/7 ;
		for (int i=0;i<7;i++) {
			int c=held[wk[i]] ;
			FillRect(px+i*ww,ky,ww-1,PH,c>=0?TrackColor(c):Mix(bg,fg,58),1) ;
		}
		for (int i=0;i<5;i++) {
			int c=held[bk[i]] ;
			int bx=px+(bkAfter[i]+1)*ww-ww/3-1 ;
			FillRect(bx,ky,ww*2/3+1,PH*3/5,c>=0?TrackColor(c):Mix(bg,fg,14),1) ;
		}
	}
	// trk2als: la pila: un dibujito que se vacía (sin número); verde cargando,
	// rojo cuando queda poco. Y el calor solo cuando importa: un punto naranja
	// (tibia) o rojo (caliente: el warp se modera)
	pollBattery() ;
	battDrawn_=battStep() ; heatDrawn_=heatStep() ; chargeDrawn_=battCharging_ ;
	if (battPct_>=0) {
		const int BW=24, BH=13 ;
		px-=BW+3+12 ;
		int by=9 ;
		bool low=battPct_<=15 && !battCharging_ ;
		GUIColor red(0xE5,0x48,0x4D) ;   // fijos: que avisen igual en cualquier tema
		GUIColor edge=low?red:Mix(bg,fg,60) ;
		FrameRect(px,by,BW,BH,edge,2,2) ;
		FillRect(px+BW,by+4,3,BH-8,edge) ;   // el polo
		int fw=(BW-6)*battPct_/100 ;
		if (fw<2) fw=2 ;
		FillRect(px+3,by+3,fw,BH-6,low?red:(battCharging_?LinkGreen():Mix(bg,fg,75))) ;
	}
	if (AuditionOn()) {   // las pre-escuchas prendidas (L2): unos audífonos azules; apagadas, nada
		px-=22 ;
		GUIColor ic(0x4C,0x8D,0xF6) ;   // (fijo: igual en cualquier tema)
		FillRect(px+3,5,8,2,ic) ;                                  // la diadema
		FillRect(px+1,7,2,2,ic) ; FillRect(px+11,7,2,2,ic) ;
		FillRect(px,9,2,5,ic) ; FillRect(px+12,9,2,5,ic) ;
		FillRect(px-1,13,5,8,ic,2) ; FillRect(px+10,13,5,8,ic,2) ;  // las copas
	}
	if (heatStep()>0) {
		px-=16 ;
		FillRect(px,10,11,11,heatStep()>=2?GUIColor(0xE5,0x48,0x4D):GUIColor(0xF5,0xA6,0x23),5) ;
	}
	// el contexto (p. ej. el clip), con letra grande en lo que queda; si no
	// cabe, al quedarse quieto pasa como marquesina
	topMarq_=0 ;
	topCtxRoom_=0 ;
	topIdleShown_=!topCtxIdle_.empty() && System::GetInstance()->GetClock()-lastInputMs_>=1500 ;
	if (topIdleShown_) context=topCtxIdle_.c_str() ;
	if (context && *context) {
		int room=(px-8-x)/16 ;
		std::string c=ToLatin1(context) ;
		topCtxRoom_=room ;
		topCtxLen_=(int)c.size() ;
		if (room>0 && (int)c.size()>room) {
			topMarq_=marqueeOffset((int)c.size(),topIdleShown_?3000:1500) ;
			std::string loop=c+"   "+c ;
			c=loop.substr(topMarq_,room) ;
		}
		if (room>0) DrawText(x,TY,FromLatin1(c).c_str(),fg,1) ;
	}
	return true ;
}

bool View::Outline() {
	static int gen = -1 ;
	static bool v = false ;
	if (gen != Config::Generation()) {
		gen = Config::Generation() ;
		const char *s = Config::GetInstance()->GetValue("OUTLINE") ;
		v = s && atoi(s) > 0 ;
	}
	return v ;
}

int View::ColorTint() {
	static int gen = -1, v = 0 ;
	if (gen != Config::Generation()) {
		gen = Config::Generation() ;
		const char *s = Config::GetInstance()->GetValue("COLORTINT") ;
		v = s ? atoi(s) : 0 ;
		if (v < 0) v = 0 ;
		if (v > 60) v = 60 ;
	}
	return v ;
}

GUIColor View::Tint(GUIColor base, int track, int mult) {
	int t = ColorTint() * mult ;
	if (t <= 0) return base ;
	if (t > 85) t = 85 ;
	return Mix(base, TrackColor(track), t) ;
}

bool View::drawHelpBar(const char *items) {
	// trk2als: ya no se dibuja abajo; AppWindow la muestra como recuadro
	// cuando uno se queda quieto (HELPIDLE en config.xml)
	if (miniLayout_ || !SupportsShapes() || !items) return false ;
	helpItems_=items ;
	return true ;
}

/******************************************************
 trk2als: Fit to Scale. Al volver a la Song o al piano roll después de
 cambiar la escala o la raíz, si hay notas fuera de la nueva escala se
 pregunta si se pasan a la nota más cercana (no se puede deshacer)
 ******************************************************/

static void FitScaleCallback(View &v, ModalView &dialog) {
    v.FitScaleAnswer(dialog.GetReturnCode() == MBL_YES);
}

void View::checkScaleChange() {
    Project *project = viewData_->project_;
    if (!project || !project->ScaleChanged() || modalView_) return;
    int n = project->OutOfScaleNotes();
    if (n == 0) {
        project->AcceptScale();
        return;
    }
    int scale = project->GetScale(), root = project->GetScaleRoot();
    char buf[160];
    snprintf(buf, sizeof(buf), "¿Pasar las notas a %s %s?\n%d notas quedaron fuera\nNo se puede deshacer",
             scaleNotes[root], scaleNames[scale], n);
    MessageBox *mb = new MessageBox(*this, buf, MBBF_YES | MBBF_NO);
    DoModal(mb, FitScaleCallback);
}

void View::FitScaleAnswer(bool yes) {
    Project *project = viewData_->project_;
    if (yes) {
        int n = project->FitToScale();
        char buf[48];
        snprintf(buf, sizeof(buf), "%d notas ajustadas", n);
        View::SetNotification(buf);
    }
    project->AcceptScale();
    isDirty_ = true;
}

// trk2als: los colores de las pistas (los mismos de la Session); se pueden
// cambiar en config.xml: <TRACKCOLORS value="E0B24A,E8955A,..."/>
GUIColor View::TrackColor(int track) {
	static unsigned char tc[8][3] = {
		{0xFF, 0x3B, 0x30}, {0x20, 0xE0, 0xE0}, {0xFF, 0xE8, 0x1A}, {0x9B, 0x4B, 0xFF},
		{0x2E, 0xE8, 0x4A}, {0xFF, 0x7A, 0x1A}, {0x3A, 0x6B, 0xFF}, {0xFF, 0x3F, 0xB0}} ;
	static const unsigned char def[8][3] = {
		{0xFF, 0x3B, 0x30}, {0x20, 0xE0, 0xE0}, {0xFF, 0xE8, 0x1A}, {0x9B, 0x4B, 0xFF},
		{0x2E, 0xE8, 0x4A}, {0xFF, 0x7A, 0x1A}, {0x3A, 0x6B, 0xFF}, {0xFF, 0x3F, 0xB0}} ;
	static int gen = -1 ;   // se vuelven a leer si cambia el tema
	if (gen != Config::Generation()) {
		gen = Config::Generation() ;
		memcpy(tc, def, sizeof(tc)) ;
		const char *v = Config::GetInstance()->GetValue("TRACKCOLORS") ;
		for (int i = 0; v && i < 8 && *v; i++) {
			unsigned int c ;
			if (sscanf(v, "%6x", &c) != 1) break ;
			tc[i][0] = (c >> 16) & 0xFF ; tc[i][1] = (c >> 8) & 0xFF ; tc[i][2] = c & 0xFF ;
			const char *comma = strchr(v, ',') ;
			if (!comma) break ;
			v = comma + 1 ;
		}
	}
	int i = track < 0 ? 0 : track % 8 ;
	if (track >= 0 && viewData_ && viewData_->project_) i = viewData_->project_->GetTrackColor(track) ;
	return GUIColor(tc[i][0], tc[i][1], tc[i][2]) ;
}

// trk2als: la ventanita (borrar pista, preguntas, ...) desde una superficie
bool View::SurfaceModal(int d, bool ok, bool cancel) {
	if (!modalView_) return false ;
	unsigned short m = 0 ;
	if (ok) m = EPBM_A ;
	else if (cancel) m = EPBM_B ;
	else if (d) m = modalView_->KnobLeftRight() ? (d > 0 ? EPBM_RIGHT : EPBM_LEFT) : (d > 0 ? EPBM_DOWN : EPBM_UP) ;
	if (!m) return true ;
	ProcessButton(m, true) ;
	ProcessButton(0, false) ;   // (soltar: ya no queda nada apretado)
	isDirty_ = true ;
	return true ;
}
