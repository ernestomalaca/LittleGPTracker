#include "Application/Instruments/WarpStretch.h"
#include "Application/Player/AudioIO.h"
#include "InstrumentView.h"
#include "MidiCapture.h"
#include "Application/Mixer/MixerService.h"
#include "Application/Mixer/InsertFx.h"
#include "Application/Model/Mixer.h"
#include "Application/Instruments/SF2Import.h"
#include "Application/Instruments/SoundFontPreset.h"
#include "Application/AppWindow.h"
#include <math.h>
#include "Application/Utils/Latin1.h"
#include <ctype.h>
#include <stdlib.h>


// trk2als: campo sample que se salta los .wav de las zonas de un soundfont
// (son partes internas de ese instrumento, no samples para usar sueltos)
class UISampleField: public UIIntVarField {
public:
	UISampleField(GUIPoint &p,Variable &v,int max,const std::vector<bool> &hidden)
		:UIIntVarField(p,v,"sample: %s",0,max,1,0x10),hidden_(hidden) {}
	virtual void ProcessArrow(unsigned short mask) {
		int value=src_.GetInt() ;
		int step=0 ;
		switch (mask) {
			case EPBM_UP: step=yOffset_ ; break ;
			case EPBM_DOWN: step=-yOffset_ ; break ;
			case EPBM_LEFT: step=-xOffset_ ; break ;
			case EPBM_RIGHT: step=xOffset_ ; break ;
		}
		if (!step) return ;
		int dir=step>0?1:-1 ;
		int target=value+step ;
		if (target<min_) target=min_ ;
		if (target>max_) target=max_ ;
		// si cae en uno escondido, sigue en la misma dirección
		while (target>=min_ && target<=max_ && isHidden(target)) target+=dir ;
		if (target<min_ || target>max_) return ;
		src_.SetInt(target) ;
	}
private:
	bool isHidden(int i) { return i>=0 && i<(int)hidden_.size() && hidden_[i] ; }
	std::vector<bool> hidden_ ;
} ;

// trk2als: en un instrumento soundfont el campo sample muestra el nombre y
// cuántas zonas tiene, y no se recorre con las flechas (A,A abre el
// navegador solo con .sf2)
class UISoundfontField: public UIIntVarField {
public:
	UISoundfontField(GUIPoint &p,Variable &v,const std::string &label,int idx,bool fixed=false)
		:UIIntVarField(p,v,"sample: %s",idx,idx,1,1),label_(label),fixed_(fixed) {}
	// trk2als: el sonido de una pista se elige en su cabecera: aquí solo se
	// muestra (no se puede posar el cursor)
	virtual bool IsStatic() { return fixed_ ; }
	virtual void Draw(GUIWindow &w,int offset=0) {
		GUITextProperties props ;
		GUIPoint position=GetPosition() ;
		position._y+=offset ;
		if (focus_) {
			((AppWindow&)w).SetColor(CD_HILITE2) ;
			props.invert_=true ;
		} else {
			((AppWindow&)w).SetColor(CD_NORMAL) ;
		}
		std::string t=(label_.compare(0,5,"kit: ")==0?"":"sample: ")+label_ ;
		w.DrawString(t.c_str(),position,props) ;
	}
	virtual void ProcessArrow(unsigned short) {}
private:
	std::string label_ ;
	bool fixed_ ;
} ;

#include <stdio.h>
#include <string.h>
#include <algorithm>
#include <vector>
#include "Application/Instruments/MidiInstrument.h"
#include "Application/Instruments/SampleInstrument.h"
#include "Application/Instruments/PlaitsVoice.h"
#include "Application/Instruments/AcidVoice.h"
#include "Application/Instruments/Sticks.h"
#include "Application/Model/Mixer.h"
#include <strings.h>
#include "Application/Instruments/SamplePool.h"
#include "Application/Player/SyncMaster.h"
#include "Application/Model/Config.h"
#include "BaseClasses/UIBigHexVarField.h"
#include "BaseClasses/UIIntVarOffField.h"
#include "BaseClasses/UINoteVarField.h"
#include "BaseClasses/UIStaticField.h"
#include "Foundation/Variables/Variable.h"
#include "ModalDialogs/ImportSampleDialog.h"
#include "ModalDialogs/MessageBox.h"
#include "ModalDialogs/NewProjectDialog.h"
#include "ModalDialogs/PresetDialog.h"
#include "Application/Instruments/InstrumentPresets.h"
#include "System/System/System.h"
#include "Services/Audio/Audio.h"

bool g_chanchoHost=false ;
std::vector<InstrumentView::HostBox> *InstrumentView::hostBoxes_=0 ;
std::vector<InstrumentView::HostPad> *InstrumentView::hostPads_=0 ;
std::vector<InstrumentView::HostEnv> *InstrumentView::hostEnvs_=0 ;
std::vector<InstrumentView::HostFilt> *InstrumentView::hostFilts_=0 ;
std::vector<InstrumentView::HostPalRow> *InstrumentView::hostPalRows_=0 ;
std::vector<InstrumentView::HostMod> *InstrumentView::hostMods_=0 ;

// trk2als: un color por fuente de MOD, el mismo que en el plugin de Live
// (como el Wavetable de Live: los LFO amarillos, la envolvente celeste, la
// velocity verde); con fondo oscuro, más claros
static GUIColor modInk(int q,GUIColor bg) {
	static const unsigned char claro[MOD_SOURCES][3]={{0xB8,0x8E,0x00},{0xC2,0x76,0x00},{0x15,0x8F,0xC4},{0x2B,0x9A,0x4A}} ;
	static const unsigned char oscuro[MOD_SOURCES][3]={{0xFF,0xD8,0x4A},{0xFF,0xB4,0x38},{0x72,0xD4,0xFF},{0x5F,0xD9,0x8A}} ;
	bool light=bg._r*77+bg._g*151+bg._b*28>128*256 ;
	const unsigned char *c=light?claro[q&3]:oscuro[q&3] ;
	return GUIColor(c[0],c[1],c[2]) ;
}


// trk2als: frecuencia de corte en Hz. A+izq/der: un semitono; A+arr/aba:
// una octava. Se muestra en Hz o kHz
// trk2als: rebanadas del Sampler en un solo campo: "slices: 8" (partes
// iguales) o "slices: manual" (marcas a mano, como Slice by: Manual de
// Simpler). Por debajo de 2 pasa a manual; desde manual, → regresa a partes
// iguales. Es el campo de "slice by" para la vista (GetVariableID)
class UISlicesField : public UIIntVarField {
public:
	UISlicesField(GUIPoint &p, Variable &by, Variable &count) : UIIntVarField(p,by,"",0,1,1,1), count_(count) {}
	virtual void Draw(GUIWindow &w,int offset=0) {
		GUITextProperties props ;
		GUIPoint position=GetPosition() ;
		position._y+=offset ;
		if (focus_) {
			((AppWindow&)w).SetColor(CD_HILITE2) ;
			props.invert_=true ;
		} else {
			((AppWindow&)w).SetColor(CD_NORMAL) ;
		}
		char buffer[32] ;
		if (src_.GetInt()==SSB_MANUAL) strcpy(buffer,"slices: manual") ;
		else sprintf(buffer,"slices: %d",count_.GetInt()) ;
		w.DrawString(buffer,position,props) ;
	}
	virtual void ProcessArrow(unsigned short mask) {
		int n=count_.GetInt() ;
		if (n<2) n=2 ;
		if (src_.GetInt()==SSB_MANUAL) {
			if (mask==EPBM_RIGHT || mask==EPBM_UP) src_.SetInt(SSB_REGION) ;
			return ;
		}
		switch (mask) {
			case EPBM_RIGHT: n+=1 ; break ;
			case EPBM_LEFT:  n-=1 ; break ;
			case EPBM_UP:    n+=4 ; break ;
			case EPBM_DOWN:  n-=4 ; break ;
			default: return ;
		}
		if (n<2) {                    // menos de 2: marcas a mano
			src_.SetInt(SSB_MANUAL) ;
			return ;
		}
		if (n>64) n=64 ;
		count_.SetInt(n) ;
	}
private:
	Variable &count_ ;
} ;

bool InstrumentView::freshSynth_=false ;

// trk2als: la primera macro del sinte (ARMONIA y sus nombres por motor; en
// el dx, FUERZA: su patch se elige en el navegador, Sintes / DX)
class UIHarmField : public UIIntVarField {
public:
	UIHarmField(GUIPoint &p, Variable &v, I_Instrument *inst) :
		UIIntVarField(p,v,"ARMONIA: %d",0,100,1,10) {}
} ;

// al llegar al dx su FUERZA empieza en 80 (en 0 casi no suena); al irse,
// la primera macro vuelve a su punto de partida (0 ct donde es desafinación)
static void synthEngineChanged(I_Instrument *inst,int was,int now) {
	if (was==now || (was!=16 && now!=16)) return ;
	Variable *h=inst->FindVariable(SIP_S_SHARM) ;
	if (!h) return ;
	if (now==16) h->SetInt(80) ;
	else h->SetInt((now==0 || now==10 || now==11)?0:50) ;
}

// trk2als: MOTOR del sinte: las flechas recorren solo los que se ofrecen
class UIMotorField : public UIIntVarField {
public:
	UIMotorField(GUIPoint &p, Variable &v, I_Instrument *inst=0) : UIIntVarField(p,v,"MOTOR: %d",0,PlaitsVoice::ENGINES-1,1,1), inst_(inst) {}
	virtual void ProcessArrow(unsigned short mask) {
		int dir=(mask==EPBM_RIGHT || mask==EPBM_UP)?1:(mask==EPBM_LEFT || mask==EPBM_DOWN)?-1:0 ;
		if (dir) {
			int was=src_.GetInt() ;
			src_.SetInt(PlaitsVoice::NextEngine(was,dir)) ;
			if (inst_) synthEngineChanged(inst_,was,src_.GetInt()) ;
		}
	}
	I_Instrument *inst_ ;
} ;

// trk2als: PALANCAS: las cajas del renglón elegido (no son del instrumento)
#define PAL_EJE MAKE_FOURCC('Q','P','E','J')
#define PAL_LO  MAKE_FOURCC('Q','P','L','O')
#define PAL_HI  MAKE_FOURCC('Q','P','H','I')
#define PAL_INV MAKE_FOURCC('Q','P','I','N')
// trk2als: FX: el tipo de cada lugar y sus perillas (viven en el Mixer)
#define FX_TYPE_ID(s) MAKE_FOURCC('F','X','T',(char)('0'+(s)))
#define FX_PAR_ID(s,p) MAKE_FOURCC('F','X',(char)('0'+(s)),(char)('0'+(p)))
static bool fxTypeId(FourCC id,int &s) { for (s=0;s<2;s++) if (id==(FourCC)FX_TYPE_ID(s)) return true ; return false ; }
static bool fxParId(FourCC id,int &s,int &p) { for (s=0;s<2;s++) for (p=0;p<6;p++) if (id==(FourCC)FX_PAR_ID(s,p)) return true ; return false ; }

// trk2als: lo de la pista (envío o perilla de FX) como está en el Mixer
static bool trackBase(int ch,FourCC id,int &v) {
	if (ch<0 || ch>=SONG_CHANNEL_COUNT) return false ;
	int fs,fp ;
	if (InsertFx::IsParamId(id,fs,fp)) { v=Mixer::GetInstance()->GetFxPar(ch,fs,fp) ; return true ; }
	if (id==(FourCC)SIP_P_SEND0 || id==(FourCC)SIP_P_SEND1) { v=Mixer::GetInstance()->GetSend(id==(FourCC)SIP_P_SEND1?1:0,ch) ; return true ; }
	return false ;
}

// lo que suena de la pista con las palancas (envío o perilla de FX)
static bool trackStickNow(SampleInstrument *si,int ch,FourCC id,int &v) {
	if (ch<0 || ch>=SONG_CHANNEL_COUNT) return false ;
	int fs,fp ;
	if (InsertFx::IsParamId(id,fs,fp)) { v=InsertFx::Value(ch,fs,fp) ; return true ; }
	if (id==(FourCC)SIP_P_SEND0 || id==(FourCC)SIP_P_SEND1) {
		int w=(id==(FourCC)SIP_P_SEND1)?1:0 ;
		float s4[4]={chanchoStickSm[0],chanchoStickSm[1],chanchoStickSm[2],chanchoStickSm[3]} ;
		v=int(si->StickSend(w,InsertFx::SendBase(ch,w)/100.0f,s4)*100.0f+0.5f) ;
		return true ;
	}
	return false ;
}

static int g_fxNameChain=0 ;   // (StickNameOf no sabe de qué pista: la última que se vio)

class UIPalField : public UIIntVarField {
public:
	UIPalField(GUIPoint &p,Variable &v,const char *fmt,int lo,int hi,InstrumentView *iv,bool lg=false)
	  : UIIntVarField(p,v,fmt,lo,hi,1,1), iv_(iv), log_(lg) {
		int r=hi-lo ;
		xOffset_=r>=200?r/100:1 ;
		yOffset_=r>=20?r/10:1 ;
	}
	virtual void ProcessArrow(unsigned short mask) {
		if (log_ && (mask==EPBM_LEFT || mask==EPBM_RIGHT || mask==EPBM_UP || mask==EPBM_DOWN)) {
			int was=src_.GetInt() ;
			float f=(mask==EPBM_RIGHT)?1.0595f:(mask==EPBM_LEFT)?0.9439f:(mask==EPBM_UP)?2.0f:0.5f ;
			int n=int(was*f+0.5f) ;
			if (n==was) n+=(mask==EPBM_RIGHT || mask==EPBM_UP)?1:-1 ;
			if (n<min_) n=min_ ;
			if (n>max_) n=max_ ;
			src_.SetInt(n) ;
		} else UIIntVarField::ProcessArrow(mask) ;
		if (iv_) iv_->PalWrite() ;
	}
private:
	InstrumentView *iv_ ;
	bool log_ ;
} ;

// trk2als: un campo que elige de una lista de arriba abajo (DESTINO):
// ↑ sube en la lista, igual que en el dibujo
class UIListField : public UIIntVarField {
public:
	UIListField(GUIPoint &p, Variable &v, const char *fmt, int lo, int hi) : UIIntVarField(p,v,fmt,lo,hi,1,1) {}
	virtual void ProcessArrow(unsigned short mask) {
		if (mask==EPBM_UP) mask=EPBM_DOWN ;
		else if (mask==EPBM_DOWN) mask=EPBM_UP ;
		UIIntVarField::ProcessArrow(mask) ;
	}
} ;

// trk2als: el MODO del Sampler. A + ← → cambia de modo; en slice, A + ↑ ↓
// elige cómo se rebana ahí mismo: 2, 4, 8 o a mano (lo último hacia arriba)
class UIModeField : public UIIntVarField {
public:
	UIModeField(GUIPoint &p, Variable &mode, Variable &by, Variable &count, I_Instrument *inst) :
		UIIntVarField(p,mode,"MODO: %s",0,2,1,1), by_(by), count_(count), inst_(inst) {}   // (classic, one-shot, slice: el Sampler no se vuelve sinte; un sinte es otro preset)
	static Variable *fresh_ ;   // el modo que acaba de llegar a slice (aún sin rebanar)
	virtual void ProcessArrow(unsigned short mask) {
		if (mask!=EPBM_UP && mask!=EPBM_DOWN) {
			int before=src_.GetInt() ;
			UIIntVarField::ProcessArrow(mask) ;
			// recién llegado a slice: solo "slice", todavía no se rebana nada
			if (src_.GetInt()!=before) fresh_=(src_.GetInt()==SM_SLICE)?&src_:0 ;
			return ;
		}
		if (src_.GetInt()!=SM_SLICE) return ;
		if (fresh_==&src_) {   // la primera vez: fades de fábrica y a 2 rebanadas
			fresh_=0 ;
			Variable *fi=inst_->FindVariable(SIP_S_FIN), *fo=inst_->FindVariable(SIP_S_FOUT) ;
			if (fi) fi->SetInt(0) ;
			if (fo) fo->SetInt(0) ;
			by_.SetInt(SSB_REGION) ;
			count_.SetInt(2) ;
			return ;
		}
		int n=count_.GetInt() ;
		int idx=(by_.GetInt()==SSB_MANUAL)?3:(n<=2)?0:(n<=4)?1:2 ;
		idx+=(mask==EPBM_UP)?1:-1 ;
		if (idx<0) idx=0 ;
		if (idx>3) idx=3 ;
		static const int counts[3]={2,4,8} ;
		if (idx==3) by_.SetInt(SSB_MANUAL) ;
		else { by_.SetInt(SSB_REGION) ; count_.SetInt(counts[idx]) ; }
	}
private:
	Variable &by_ ;
	Variable &count_ ;
	I_Instrument *inst_ ;
} ;
Variable *UIModeField::fresh_=0 ;

// trk2als: VOCES: A + ← → cuántas notas a la vez; con 1 (mono) A + ↑ ↓ mueve
// ahí mismo el glide (como las rebanadas dentro de MODO)
class UIVoicesField : public UIIntVarField {
public:
	UIVoicesField(GUIPoint &p, Variable &poly, Variable &glide) :
		UIIntVarField(p,poly,"VOCES: %d",1,4,1,1), glide_(glide) {}
	virtual void ProcessArrow(unsigned short mask) {
		if (mask!=EPBM_UP && mask!=EPBM_DOWN) { UIIntVarField::ProcessArrow(mask) ; return ; }
		if (src_.GetInt()!=1) return ;
		int g=glide_.GetInt() ;
		int st=(g>=200)?50:10 ;
		if (mask==EPBM_DOWN && g==200) st=10 ;
		g+=(mask==EPBM_UP)?st:-st ;
		if (g<0) g=0 ;
		if (g>2000) g=2000 ;
		glide_.SetInt(g) ;
	}
private:
	Variable &glide_ ;
} ;

class UIFreqVarField : public UIIntVarField {
public:
	UIFreqVarField(GUIPoint &p, Variable &v) : UIIntVarField(p,v,"freq: %d",30,22000,1,12) {}
	virtual bool IsLog() { return true ; }
	virtual void Draw(GUIWindow &w,int offset=0) {
		GUITextProperties props ;
		GUIPoint position=GetPosition() ;
		position._y+=offset ;
		if (focus_) {
			((AppWindow&)w).SetColor(CD_HILITE2) ;
			props.invert_=true ;
		} else {
			((AppWindow&)w).SetColor(CD_NORMAL) ;
		}
		char buffer[32] ;
		int hz=src_.GetInt() ;
		if (hz>=10000) sprintf(buffer,"freq: %dkHz",(hz+500)/1000) ;
		else if (hz>=1000) sprintf(buffer,"freq: %d.%dkHz",hz/1000,(hz%1000+50)/100>9?9:(hz%1000+50)/100) ;
		else sprintf(buffer,"freq: %dHz",hz) ;
		drawnLen_=int(strlen(buffer)) ;
		w.DrawString(buffer,position,props) ;
	}
	virtual void ProcessArrow(unsigned short mask) {
		float hz=float(src_.GetInt()) ;
		float f=1.0f ;
		switch (mask) {
			case EPBM_RIGHT: f=1.0594631f ; break ;
			case EPBM_LEFT:  f=1.0f/1.0594631f ; break ;
			case EPBM_UP:    f=2.0f ; break ;
			case EPBM_DOWN:  f=0.5f ; break ;
			default: return ;
		}
		int v=int(hz*f+0.5f) ;
		if (v==src_.GetInt()) v+=(f>1)?1:-1 ;
		if (v<min_) v=min_ ;
		if (v>max_) v=max_ ;
		src_.SetInt(v) ;
	}
} ;

void ImportSampleDialogCallback(View &v, ModalView &dialog) {
    ((InstrumentView &)v).OnFocus();
}

static void KitLoadCallback(View &v, ModalView &dialog) {
    if (dialog.GetReturnCode()==1)
        ((InstrumentView &)v).OnKitLoad(((PresetDialog &)dialog).GetSelected());
    else if (dialog.GetReturnCode()==PD_CLOSED)
        ((InstrumentView &)v).OnBrowserClosed(true);
}

static void PadImportCallback(View &v, ModalView &dialog) {
    ((InstrumentView &)v).OnPadImport(dialog.GetReturnCode()==1);
}

#define IV_PRESET_LOAD MAKE_FOURCC('P','R','S','L')
#define IV_PRESET_SAVE MAKE_FOURCC('P','R','S','S')
#define IV_MARK MAKE_FOURCC('M','R','K','C')
// trk2als: campos del editor de kits (no son del instrumento: se copian a él)
#define IV_PADSEL MAKE_FOURCC('P','D','S','L')
#define IV_PADSMP MAKE_FOURCC('P','D','S','M')
#define IV_PADGAIN MAKE_FOURCC('P','D','G','N')
#define IV_PADTUNE MAKE_FOURCC('P','D','T','N')
#define IV_PADPAN MAKE_FOURCC('P','D','P','N')
#define IV_PADDEC MAKE_FOURCC('P','D','D','C')
#define IV_PADCHK MAKE_FOURCC('P','D','C','K')
#define IV_PADDUCK MAKE_FOURCC('P','D','D','K')   // trk2als: el pad dispara el DUCK
#define IV_PADST MAKE_FOURCC('P','D','S','T')

static const char *noteNames[12]={"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"} ;
static std::string padNoteName(int n) {
	char b[8] ;
	snprintf(b,sizeof(b),"%s%d",noteNames[n%12],n/12-2) ;   // 36 = C1, como en Live
	return b ;
}

// trk2als: campos del kit que se dibujan distinto: el pad (nota y sample),
// el sample del pad (toda la lista del pool), decay (0 = completo) y choke
// trk2als: el largo del golpe de un pad. 0 = todo, que es lo más largo: hacia
// la derecha / arriba se alarga hasta 'todo', hacia la izquierda se acorta
static const int padLongs[]={0,5000,3000,2000,1500,1000,750,500,400,300,250,200,150,100,75,50,40,30,20,10} ;
static int padLongStep(int cur,int steps) {   // steps > 0: más corto
	const int n=sizeof(padLongs)/sizeof(int) ;
	int k=0 ;
	if (cur>0) { k=1 ; while (k<n-1 && padLongs[k]>cur) k++ ; }
	k+=steps ;
	if (k<0) k=0 ;
	if (k>n-1) k=n-1 ;
	return padLongs[k] ;
}
class UILargoField : public UIIntVarField {
public:
	UILargoField(GUIPoint &p,Variable &v) : UIIntVarField(p,v,"LARGO: %dms",0,5000,10,100) {}
	virtual void ProcessArrow(unsigned short mask) {
		int st=(mask==EPBM_LEFT)?1:(mask==EPBM_RIGHT)?-1:(mask==EPBM_DOWN)?3:(mask==EPBM_UP)?-3:0 ;
		if (st) src_.SetInt(padLongStep(src_.GetInt(),st)) ;
	}
} ;

class UIPadField : public UIIntVarField {
public:
	enum Kind { PAD, SAMPLE, DECAY, CHOKE } ;
	UIPadField(GUIPoint &p,Variable &v,Kind k,SampleInstrument *si,int min,int max,int xo,int yo)
		:UIIntVarField(p,v,"",min,max,xo,yo),kind_(k),si_(si) {}
	virtual void Draw(GUIWindow &w,int offset=0) {
		if (kind_==PAD) return ;   // es la rejilla: la dibuja InstrumentView
		GUITextProperties props ;
		GUIPoint position=GetPosition() ;
		position._y+=offset ;
		if (focus_) {
			((AppWindow&)w).SetColor(CD_HILITE2) ;
			props.invert_=true ;
		} else {
			((AppWindow&)w).SetColor(CD_NORMAL) ;
		}
		char buf[64] ;
		int v=src_.GetInt() ;
		switch (kind_) {
			case PAD: {
				int note=si_->KitBase()+v ;
				std::string n=si_->PadName(note) ;
				snprintf(buf,sizeof(buf),"pad %2d: %s %s",v+1,padNoteName(note).c_str(),n.empty()?"(vacío)":n.c_str()) ;
				break ;
			}
			case SAMPLE: {
				SamplePool *sp=SamplePool::GetInstance() ;
				const char *n=(v>=0 && v<sp->GetNameListSize())?sp->GetNameList()[v]:0 ;
				snprintf(buf,sizeof(buf),"sample: %.30s",n?n:"(vacío)") ;
				break ;
			}
			case DECAY:
				if (v<=0) strcpy(buf,"decay: todo") ;
				else snprintf(buf,sizeof(buf),"decay: %dms",v) ;
				break ;
			case CHOKE:
				if (v<=0) strcpy(buf,"choke: no") ;
				else snprintf(buf,sizeof(buf),"choke: %d",v) ;
				break ;
		}
		w.DrawString(buf,position,props) ;
	}
	virtual void ProcessArrow(unsigned short mask) {
		int v=src_.GetInt() ;
		switch (mask) {
			case EPBM_UP: v+=yOffset_ ; break ;
			case EPBM_DOWN: v-=yOffset_ ; break ;
			case EPBM_LEFT: v-=xOffset_ ; break ;
			case EPBM_RIGHT: v+=xOffset_ ; break ;
			default: return ;
		}
		if (kind_==SAMPLE) max_=SamplePool::GetInstance()->GetNameListSize()-1 ;
		if (v<min_) v=min_ ;
		if (v>max_) v=max_ ;
		src_.SetInt(v) ;
	}
private:
	Kind kind_ ;
	SampleInstrument *si_ ;
} ;

static void PresetLoadCallback(View &v, ModalView &dialog) {
	if (dialog.GetReturnCode()==1) {
		((InstrumentView &)v).OnPresetLoad(((PresetDialog &)dialog).GetSelected()) ;
	} else if (dialog.GetReturnCode()==PD_CLOSED) {
		((InstrumentView &)v).OnBrowserClosed(false) ;
	}
}

static void PresetFolderCallback(View &v, ModalView &dialog) {
	if (dialog.GetReturnCode()==1) {
		((InstrumentView &)v).OnPresetFolder(((PresetDialog &)dialog).GetFolder()) ;
	}
}

static void PresetReplaceCallback(View &v, ModalView &dialog) {
	((InstrumentView &)v).OnPresetReplace(dialog.GetReturnCode()==MBL_YES) ;
}

static void PresetSaveDlgCallback(View &v, ModalView &dialog) {
	((InstrumentView &)v).OnSaveDialog(dialog.GetReturnCode()) ;
}

static void PresetSaveNameCallback(View &v, ModalView &dialog) {
	((InstrumentView &)v).OnSaveName(dialog.GetReturnCode()>0,((NewProjectDialog &)dialog).GetName()) ;
}

static void PresetSaveFolderCallback(View &v, ModalView &dialog) {
	((InstrumentView &)v).OnSaveNewFolder(dialog.GetReturnCode()>0,((NewProjectDialog &)dialog).GetName()) ;
}

static void PresetSaveCallback(View &v, ModalView &dialog) {
	if (dialog.GetReturnCode()>0) {
		((InstrumentView &)v).OnPresetSave(((NewProjectDialog &)dialog).GetName()) ;
	}
}

InstrumentView::InstrumentView(GUIWindow &w,ViewData *data):FieldView(w,data),
	presetLoadVar_("preset load",IV_PRESET_LOAD,(int)0,0),
	presetSaveVar_("preset save",IV_PRESET_SAVE,(int)0,0),
	hastaVar_("hasta",MAKE_FOURCC('H','S','T','A'),(int)1,0),
	markVar_("mark",IV_MARK,(int)0,0),
	padSelVar_("pad",IV_PADSEL,(int)0,0),
	padSmpVar_("pad sample",IV_PADSMP,(int)-1,0),
	padGainVar_("pad volume",IV_PADGAIN,(int)0,0),
	padTuneVar_("pad tune",IV_PADTUNE,(int)0,0),
	padPanVar_("pad pan",IV_PADPAN,(int)0,0),
	padDecayVar_("pad decay",IV_PADDEC,(int)0,0),
	padChokeVar_("pad choke",IV_PADCHK,(int)0,0),
	padDuckVar_("pad duck",IV_PADDUCK,(int)0,0),
	padBrowsePos_(-1),padBrowseNote_(-1),padBrowseFor_(-1),padBrowseAt_(0),
	padStartVar_("pad start",IV_PADST,(int)0,0) {
	kitMode_=false ;
	padShown_=-1 ;
	padBusy_=false ;
	padImport_=false ;
	padImportPrev_=-1 ;
	padClip_=false ;
	padClipCut_=false ;
	padAPending_=false ;
	kitOwner_=0 ;
	touching_=false ;   // trk2als: automatización
	touchID_=0 ;
	touchCh_=touchClip_=touchLast_=-1 ;
	touchHadOld_=false ;
	laneUndo_=false ;
	preTouchVal_=0 ;
	laneUndoClip_=-1 ;
	laneUndoTime_=0 ;
	selTap_=false ;
	capping_=false ;
	capLast_=-1 ;
	recShown_=0 ;
	markTap_=false ;
	manualPending_=false ;
	kitWfIndex_=-1 ; kitWfSize_=0 ;
	kitRec_=false ; kitRecNote_=-1 ; kitRecPos_=0 ; kitHitsIndex_=-1 ; kitHitsSize_=0 ;
	kitTrim_=false ; takeSampler_=false ; kitTrimS_=kitTrimE_=0 ; kitTrimSel_=0 ; kitTrimFrom_=0 ; kitTrimB_=false ; kitTrimRep_=0 ; kitTrimRepMask_=0 ;
	padHoldAt_=0 ; padPlus_=false ; kitLitShown_=0 ; padEdit_=false ; boxMode_=false ; curveFromDraw_=0 ; zoneEdit_=false ; zoneSel_=-1 ;
	drawRep_=0 ; drawRepMask_=0 ;
	waveEdit_=false ;
	waveZoom_=1 ;
	waveSel_=0 ;
	waveAnchor_=0 ;
	waveFlag_=0 ;
	waveStop_=0 ;
	fadeEdit_=false ;
	fadeSel_=0 ;
	envEdit_=false ; filtEdit_=false ;
	synthEdit_=false ; synthBox_=SIP_S_STIMB ;
	outEdit_=false ; outBox_=SIP_S_VOL ;
	modEdit_=false ; modSrc_=0 ; builtAcid_=-1 ; modBox_=0 ; modDrawAt_=0 ;
	for (int k=0;k<4;k++) stickShown_[k]=0 ;
	stickDrawAt_=0 ; stickAnyShown_=false ;
	mapState_=0 ; mapAxis_=-1 ; mapLo_=mapHi_=0 ; mapId_=0 ;
	palEdit_=false ; palRow_=0 ; palBox_=0 ; palShown_[0]=palShown_[1]=0 ;
	undoSeq_=0 ; kitSkipNext_=false ; fxRep_=0 ; fxRepMask_=0 ; browseSeq_=-1 ; browseAt_=0 ; browseFor_=0 ; browseTagN_=0 ; waveRow_=0 ; padsShown_=false ;
	fxMode_=false ; fxInstrPage_=0 ; fxMeter_[0]=fxMeter_[1]=0 ; fxMeterIn_[0]=fxMeterIn_[1]=0 ; memset(fxSpec_,0,sizeof(fxSpec_)) ; fxSpecAt_=fxHistAt_=0 ;
	for (int a=0;a<2;a++) for (int b=0;b<64;b++) { fxHist_[a][b]=0 ; fxHistSeq_[a][b]=0 ; }
	for (int s=0;s<2;s++) {
		fxTypeVar_[s]=new Variable("fx tipo",FX_TYPE_ID(s),0,0) ;
		for (int k=0;k<6;k++) fxParVar_[s][k]=new Variable("fx perilla",FX_PAR_ID(s,k),0,0) ;
	} gesturePending_=false ; stickGesture_=false ; baFieldPending_=false ; baStick_=false ; baDrawID_=0 ;
	palVar_[0]=new Variable("p eje",PAL_EJE,0) ;
	palVar_[1]=new Variable("p desde",PAL_LO,0) ;
	palVar_[2]=new Variable("p hasta",PAL_HI,0) ;
	palVar_[3]=new Variable("p invierte",PAL_INV,0) ;
	envFilter_=false ;
	audAt_=0 ;
	envSel_=0 ;
	envOffAt_=0 ;
	envCh_=0 ;
	envNote_=60 ;
	tapPending_=-1 ;
	waveGesture_=false ;
	waveAPut_=false ;
	lastAPress_=0 ;
	previewing_=false ;
	previewPos_=-1 ;
	tapPlay_=false ;
	songByTap_=false ;
	slicePlay_=false ;

	project_=data->project_ ;
	lastFocusID_=0 ;
	current_=0 ;
	lastSampleIdx_=-2 ;
	sf2Pending_=false ;
	sfMode_=false ;
	wfSample_=-1 ;
	wfSize_=0 ;
	wfFrom_=wfTo_=0 ;
	simplerView_=false ;
	ampLabelRow_=-1 ;
	playheadPx_=-1 ;
	audioMode_=false ;
	gridMode_=false ;
	page_[0]=page_[1]=0 ;
	pageCount_=0 ;
	pageTap_=0 ;
	labelCount_=0 ;
	onInstrumentChange() ;
}

InstrumentView::~InstrumentView() {
}

InstrumentType InstrumentView::getInstrumentType() {
	int i=viewData_->currentInstrument_ ;
	InstrumentBank *bank=viewData_->project_->GetInstrumentBank() ;
	I_Instrument *instrument=bank->GetInstrument(i) ;
    return instrument->GetType() ;
} ;

// trk2als: los modos de warp se recorren en el orden de Live: beats, tonos,
// re-pitch, complex (por dentro siguen con su número de siempre, así los
// proyectos guardados no cambian)
static const int g_warpOrder[4]={2,3,0,1} ;                                          // clips de audio
static const int g_sWarpOrder[5]={SW_OFF,SW_BEATS,SW_TONES,SW_REPITCH,SW_COMPLEX} ;  // Sampler

void InstrumentView::onInstrumentChange() {

	ClearFocus() ;

	I_Instrument *old=current_ ;

	int i=viewData_->currentInstrument_ ;
	InstrumentBank *bank=viewData_->project_->GetInstrumentBank() ;
	current_=bank->GetInstrument(i) ;

	// trk2als: al cambiar el sample de este instrumento, detectar el BPM del loop
	if (current_->GetType()==IT_SAMPLE) {
		SampleInstrument *si=(SampleInstrument *)current_ ;
		int idx=si->GetSampleIndex() ;
		if (current_==old && lastSampleIdx_!=-2 && idx!=lastSampleIdx_ && idx>=0 && !si->IsKit()) {
			// 0 si no parece un loop: así no arrastra el BPM del sample anterior
			si->FindVariable(SIP_LOOPBPM)->SetInt(si->DetectLoopBpm()) ;
			// el warp con el que arranca (DEFAULTWARP en config.xml; auto: los
			// loops con complex y su bpm, lo demás sin warp)
			if (!audioMode_ && si->FindVariable(SIP_LOOPMODE)->GetInt()!=SILM_LOOPSYNC) {
				int bpm=0 ;
				si->FindVariable(SIP_S_WARP)->SetInt(si->DefaultWarp(&bpm)) ;
				si->FindVariable(SIP_S_BPM)->SetInt(bpm>0?bpm:si->GuessSimplerBpm()) ;
			}
			// las marcas del slice manual eran del sample anterior
			si->SetMarks(std::vector<int>()) ;
			markVar_.SetInt(0) ;
			if (waveEdit_) exitWaveEdit() ;
		}
		lastSampleIdx_=idx ;
		// trk2als: un instrumento de .sf2 elegido de la lista (o de antes) se
		// convierte a zonas, para que tenga ADSR y todo el Sampler. Al elegirlo
		// se espera a soltar A (si no, recorrer la lista convertiría todo)
		SoundSource *src=(idx>=0)?SamplePool::GetInstance()->GetSource(idx):0 ;
		sf2Pending_=(src && src->IsMulti()) ;
		if (sf2Pending_ && current_!=old) convertSf2(false) ;   // abrir uno de antes
	} else {
		lastSampleIdx_=-2 ;
		sf2Pending_=false ;
	}

	if (current_!=old) {
		current_->RemoveObserver(*this) ;
	} ;
	T_SimpleList<UIField>::Empty() ;

	InstrumentType it=getInstrumentType() ;

    switch (it) {
		case IT_MIDI:
			fillMidiParameters() ;
			break ;
		case IT_SAMPLE:
			fillSampleParameters() ;
			break ;
	} ;

	SetFocus(T_SimpleList<UIField>::GetFirst()) ;
	{   // trk2als: si el primero es solo para mirar, el primero que se edita
		IteratorPtr<UIField> it3(T_SimpleList<UIField>::GetIterator()) ;
		for (it3->Begin();!it3->IsDone();it3->Next())
			if (!it3->CurrentItem().IsStatic()) { SetFocus(&it3->CurrentItem()) ; break ; }
	}
	IteratorPtr<UIField> it2(T_SimpleList<UIField>::GetIterator()) ;
	for (it2->Begin();!it2->IsDone();it2->Next()) {
        if (it2->CurrentItem().IsStatic()) continue ;   // trk2als: etiquetas, no son de variable
        UIIntVarField &field=(UIIntVarField &)it2->CurrentItem() ;
        if (field.GetVariableID()==lastFocusID_) {
            SetFocus(&field) ;
            break ;
        }
    } ;
	if (current_!=old) {
		current_->AddObserver(*this) ;
	}
} ;

void InstrumentView::fillSampleParameters() {
	gridMode_=false ;

	// trk2als: pantalla dibujada con pinceles: arriba (filas 1-9) la forma de
	// onda; los campos en dos columnas (x=1 y x=21) por bloques con etiqueta.
	// Hay dos variantes:
	//  - loop de una pista de audio: LOOP primero (compases, length, warp);
	//    no hay loop mode, root note, detune ni ajuste fino (ahí no hacen nada)
	//  - pista de tracker: los campos de LGPT de siempre, LOOP al final; bars
	//    y bpm solo en looper sync
	// "church wet / pad" ya no se muestra. Todo sigue guardado en el proyecto.
	int i=viewData_->currentInstrument_ ;
	InstrumentBank *bank=viewData_->project_->GetInstrumentBank() ;
	I_Instrument *instr=bank->GetInstrument(i) ;
	SampleInstrument *instrument=(SampleInstrument *)instr  ;
	audioMode_=viewData_->project_->IsAudioInstrument(i) ;
	bool sync=instrument->FindVariable(SIP_LOOPMODE)->GetInt()==SILM_LOOPSYNC ;
	const int L=1, R=21 ;
	// el Sampler deja dos renglones más (presets y pestañas de envolvente):
	// la onda es un poco más baja
	int row=(!audioMode_ && !sync)?8:10 ;
	if (!audioMode_ && !sync && instrument->IsKit()) row=2 ;   // kit: el nombre arriba y abajo la rejilla
	labelCount_=0 ;
	Variable *v ;
	UIIntVarField *f1 ;
	GUIPoint pt ;
	bpmInfoPos_=GUIPoint(-1,-1) ;
#define ADD(f) T_SimpleList<UIField>::Insert(f)
#define AT(x) (pt=GUIPoint(x,row))
	// un renglón vacío antes de cada bloque
	int gaps=4 ;
#define LABEL(t) { if (gaps>0) { row++ ; gaps-- ; } \
                   labelRow_[labelCount_]=row ; labelText_[labelCount_++]=t ; row++ ; }

	// el primero de la lista (A en él = vaciar instrumento)
	v=instrument->FindVariable(SIP_SAMPLE) ;
	SamplePool *sp=SamplePool::GetInstance() ;
	kitMode_=!audioMode_ && !sync && instrument->IsKit() ;
	sfMode_=!audioMode_ && !sync && (instrument->IsZoned() || kitMode_) ;
	if (sfMode_) {   // trk2als: soundfont
		char label[48] ;
		bool kit=instrument->IsKit() ;   // trk2als: kit de batería
		const char *kn=instrument->FindVariable(SIP_S_KITNAME)->GetString() ;
		std::string shown=(kit && kn && *kn)?std::string(kn):
		                  (instrument->ZoneCount()?instrument->ZoneSetName():std::string("kit nuevo")) ;
		if (kit && !(kn && *kn) && ownedByTrack())   // kits de antes: el nombre de la pista
			shown=viewData_->project_->GetTrackName(viewData_->songX_) ;
		if (kit) shown="kit: "+shown ;
		snprintf(label,sizeof(label),"%s (%d %s%s)",shown.c_str(),
		         instrument->ZoneCount(),kit?"pad":"zona",instrument->ZoneCount()==1?"":"s") ;
		f1=new UISoundfontField(AT(L),*v,label,v->GetInt(),ownedByTrack()) ;
	} else {
		// los .wav de las zonas de cualquier soundfont del proyecto no salen
		std::vector<bool> hidden(sp->GetNameListSize(),false) ;
		for (int k=0;k<MAX_SAMPLEINSTRUMENT_COUNT;k++) {
			I_Instrument *other=bank->GetInstrument(k) ;
			if (!other || other->GetType()!=IT_SAMPLE) continue ;
			const char *zs=((SampleInstrument *)other)->FindVariable(SIP_S_ZONES)->GetString() ;
			if (!zs || !*zs) continue ;
			std::string all=zs ;
			size_t pos=0 ;
			while (pos<all.size()) {
				size_t end=all.find(';',pos) ;
				if (end==std::string::npos) end=all.size() ;
				std::string item=all.substr(pos,end-pos) ;
				pos=end+1 ;
				int commas=0 ;
				for (size_t c=0;c<item.size();c++) {
					if (item[c]==',' && ++commas==6) {
						int idx=sp->IndexOf(item.substr(c+1).c_str()) ;
						if (idx>=0) hidden[idx]=true ;
						break ;
					}
				}
			}
		}
		f1=new UISampleField(AT(L),*v,sp->GetNameListSize()-1,hidden) ;
	}
	ADD(f1) ;
	f1->SetFocus() ;
	row++ ;

	// Sampler estilo Simpler: el instrumento de las pistas MIDI (salvo los
	// viejos en looper sync, que siguen con la pantalla de LGPT)
	simplerView_=!audioMode_ && !sync ;
	if (!simplerView_ && !audioMode_) fxMode_=false ;   // (las pistas de audio también llevan FX)
	if ((simplerView_ || audioMode_) && fxMode_) {   // trk2als: FX de la pista: FX 1 · FX 2
		kitMode_=false ;
		sfMode_=false ;
		gridMode_=true ;
		T_SimpleList<UIField>::Remove(*f1,true) ;
		pageCount_=0 ;
		pageName_[pageCount_++]="FX 1" ;
		pageName_[pageCount_++]="FX 2" ;
		int &pg=page_[1] ;
		if (pg<0 || pg>=pageCount_) pg=0 ;
		buildFxFields(pg) ;
		return ;
	}
	if (simplerView_) {
		instrument->InitSimpler() ;
		int mode=instrument->GetSimpler(SIP_S_MODE) ;
		gaps=4 ;
		if (kitMode_) {
			// trk2als: kit: la rejilla de arriba es el editor (un solo campo:
			// las flechas van de pad en pad); abajo, lo de todo el kit
			loadPadVars() ;
			if (SupportsShapes()) {
				// trk2als: el kit en la rejilla, como el Sampler: los 16 pads y la
				// onda del pad elegido arriba; abajo PAD (lo de ese golpe),
				// FILTRO y KIT (lo de todo el kit). Las flechas recorren pads y
				// cajas como una sola rejilla
				gridMode_=true ;
				T_SimpleList<UIField>::Remove(*f1,true) ;   // el kit se cambia desde la cabecera
				pageCount_=0 ;
				pageName_[pageCount_++]="PAD" ;   // trk2als: (sin FILTRO: el color va en los FX de la pista)
				pageName_[pageCount_++]="KIT" ;
				int &pg=page_[1] ;
				if (pg<0 || pg>=pageCount_) pg=0 ;
				// PAD: las cajas se ven, pero la cruz solo anda por los pads;
				// Select las desbloquea (y Select otra vez regresa a los pads)
				// (FILTRO igual que PAD: se llega a los pads. KIT: solo sus cajas)
				if (lastFocusID_==0) lastFocusID_=IV_PADSEL ;
				if (pg==0 && padEdit_ && lastFocusID_==IV_PADSEL) lastFocusID_=IV_PADTUNE ;
				if (pg==0 && !padEdit_) lastFocusID_=IV_PADSEL ;
				if (pg==1 && lastFocusID_==IV_PADSEL) lastFocusID_=SIP_S_VOL ;
				const int KX[4]={1,11,21,31}, KY[2]={20,26} ;
				#define KAT(k) (pt=GUIPoint(KX[(k)%4],KY[(k)/4]))
				pt=GUIPoint(1,12) ;
				ADD(new UIPadField(pt,padSelVar_,UIPadField::PAD,instrument,0,15,1,4)) ;
				if (pg==0) {
					// arriba lo fuerte: PAD · AFINA · VOLUMEN · LARGO; abajito lo demás
					ADD(new UIIntVarField(KAT(1),padTuneVar_,"AFINA: %+dst",-24,24,1,12)) ;
					ADD(new UIIntVarField(KAT(2),padGainVar_,"VOLUMEN: %+ddB",-36,12,1,6)) ;
					ADD(new UILargoField(KAT(3),padDecayVar_)) ;
					ADD(new UIIntVarField(KAT(4),padStartVar_,"INICIO: %d%%",0,99,1,10)) ;
					ADD(new UIIntVarField(KAT(5),padPanVar_,"PAN: %+d",-50,50,1,10)) ;
					ADD(new UIIntVarField(KAT(6),padChokeVar_,"CHOKE: %d",0,16,1,1)) ;
					ADD(new UIIntVarField(KAT(7),padDuckVar_,"DUCK: %s",0,1,1,1)) ;   // trk2als: sus golpes agachan (X sobre el pad)
				} else {
					v=instrument->FindVariable(SIP_S_VOL) ;
					ADD(new UIIntVarField(KAT(0),*v,"VOLUMEN: %+ddB",-36,6,1,6)) ;
					v=instrument->FindVariable(SIP_S_TRANSP) ;
					ADD(new UIIntVarField(KAT(1),*v,"AFINA: %+dst",-48,48,1,12)) ;
					v=instrument->FindVariable(SIP_S_PAN) ;
					ADD(new UIIntVarField(KAT(2),*v,"PAN: %+d",-50,50,1,10)) ;
				}
				#undef KAT
				return ;
			}
			if (lastFocusID_==0 || (isPadField(lastFocusID_) && lastFocusID_!=IV_PADSEL)) lastFocusID_=IV_PADSEL ;
			{
				int keep=row ;
				row=7 ;
				ADD(new UIPadField(AT(L),padSelVar_,UIPadField::PAD,instrument,0,15,1,4)) ;
				row=keep ;
			}
			row=15 ;
			gaps=1 ;
			LABEL("KIT") ;
			v=instrument->FindVariable(SIP_S_VOL) ;
			ADD(new UIIntVarField(AT(L),*v,"volume: %+ddB",-36,6,1,6)) ;
			v=instrument->FindVariable(SIP_S_PAN) ;
			ADD(new UIIntVarField(AT(R),*v,"pan: %+d",-50,50,1,10)) ;
			row++ ;
			v=instrument->FindVariable(SIP_S_FTYPE) ;
			ADD(new UIIntVarField(AT(L),*v,"filter: %s",0,2,1,1)) ;
			v=instrument->FindVariable(SIP_S_FHZ) ;
			ADD(new UIFreqVarField(AT(R),*v)) ;
			row++ ;
			v=instrument->FindVariable(SIP_S_FQ) ;
			ADD(new UIIntVarField(AT(L),*v,"res: %d%%",0,100,1,10)) ;
			v=instrument->FindVariable(SIP_S_TRANSP) ;
			ADD(new UIIntVarField(AT(R),*v,"transpose: %+d",-48,48,1,12)) ;
			row++ ;
			ADD(new UIIntVarField(AT(L),presetSaveVar_,"> guardar preset",0,0,1,1)) ;
			row++ ;
			return ;
		}
		if (SupportsShapes()) {
			// trk2als: el Sampler en la rejilla de 8, por páginas (L / R).
			// SONIDO (la región y el tono), WARP, FILTRO (con su envolvente) y
			// AMP. Un multicapa no tiene región ni warp
			gridMode_=true ;
			T_SimpleList<UIField>::Remove(*f1,true) ;   // el sonido: se cambia desde la cabecera
			pageCount_=0 ;
			// SAMPLER (la región, el tono, volumen y pan), FILTRO (con su
			// envolvente) y MÁS (warp, rebanadas, glide, voces, guardar). La
			// envolvente de volumen se edita sobre la onda (Select); solo un
			// multicapa, que no tiene onda editable, conserva AMP
			// (un multicapa: AMP · FILTRO · ZONAS, que es su "SAMPLER" al final)
			if (sfMode_) pageName_[pageCount_++]="AMP" ;
			else pageName_[pageCount_++]="SAMPLER" ;
			pageName_[pageCount_++]="FILTRO" ;
			if (!sfMode_ && mode==SM_SYNTH) pageName_[pageCount_++]="MOD" ;   // trk2als: el sinte: sus modulaciones
			if (!sfMode_) pageName_[pageCount_++]="PALANCAS" ;   // trk2als: lo que mueven las palancas (sinte y Sampler)
			if (sfMode_) pageName_[pageCount_++]="SAMPLER" ;
			else pageName_[pageCount_++]="MÁS" ;
			int &pg=page_[1] ;
			if (pg<0 || pg>=pageCount_) pg=0 ;
			const char *pn=pageName_[pg] ;
			bool fpage=!strcmp(pn,"FILTRO") ;
			// trk2als: el acid tiene otras cajas: si cambia el motor, se rehacen
			builtAcid_=(mode==SM_SYNTH && !sfMode_) ? (instrument->GetSimpler(SIP_S_SENG)==PlaitsVoice::ACID ? 1 : 0) : -1 ;
			// la curva de arriba: la del filtro en FILTRO, la de volumen en lo demás
			if (instrument->GetSimpler(SIP_S_ETAB)!=(fpage?1:0))
				instrument->FindVariable(SIP_S_ETAB)->SetInt(fpage?1:0) ;
			bool warped=instrument->GetSimpler(SIP_S_WARP)!=SW_OFF ;
			const int GX[4]={1,11,21,31}, GY[3]={20,26,29} ;
			#define GAT(k) (pt=GUIPoint(GX[(k)%4],GY[(k)/4]))
			if (!strcmp(pn,"SAMPLER") && !sfMode_ && mode==SM_SYNTH) {
				// trk2als: el sinte: arriba lo que le da el sonido (MOTOR y sus
				// tres macros); luego su envolvente; y al fondo lo general
				if (instrument->GetSimpler(SIP_S_SENG)==16) {
					// el dx es un sinte aparte (sus sonidos, en el navegador):
					// sin MOTOR; FUERZA · BRILLO · TIEMPO · DESAFINA
					v=instrument->FindVariable(SIP_S_SHARM) ;
					ADD(new UIHarmField(GAT(0),*v,instrument)) ;
					v=instrument->FindVariable(SIP_S_STIMB) ;
					ADD(new UIIntVarField(GAT(1),*v,"TIMBRE: %d",0,100,1,10)) ;
					v=instrument->FindVariable(SIP_S_SMORPH) ;
					ADD(new UIIntVarField(GAT(2),*v,"MORPH: %d",0,100,1,10)) ;
					v=instrument->FindVariable(SIP_S_SDET) ;
					ADD(new UIIntVarField(GAT(3),*v,"DESAFINA: %d",0,100,1,10)) ;
					if (synthBox_==SIP_S_SENG) synthBox_=SIP_S_SHARM ;
				} else {
				v=instrument->FindVariable(SIP_S_SENG) ;
				ADD(new UIMotorField(GAT(0),*v,instrument)) ;
				v=instrument->FindVariable(SIP_S_SHARM) ;
				ADD(new UIHarmField(GAT(1),*v,instrument)) ;
				v=instrument->FindVariable(SIP_S_STIMB) ;
				ADD(new UIIntVarField(GAT(2),*v,"TIMBRE: %d",0,100,1,10)) ;
				v=instrument->FindVariable(SIP_S_SMORPH) ;
				ADD(new UIIntVarField(GAT(3),*v,"MORPH: %d",0,100,1,10)) ;
				}
				if (instrument->GetSimpler(SIP_S_SENG)==PlaitsVoice::ACID) {
					// trk2als: el acid (la 303) trae su envolvente: DECAY ·
					// ACENTO · SLIDE · ONDA en vez del ADSR (y sin COLOR)
					v=instrument->FindVariable(SIP_S_ADEC) ;
					ADD(new UIIntVarField(GAT(4),*v,"DECAY: %d",0,100,1,10)) ;
					v=instrument->FindVariable(SIP_S_AACC) ;
					ADD(new UIIntVarField(GAT(5),*v,"ACENTO: %d",0,100,1,10)) ;
					v=instrument->FindVariable(SIP_S_ASLD) ;
					ADD(new UIIntVarField(GAT(6),*v,"SLIDE: %d",0,100,1,10)) ;
					v=instrument->FindVariable(SIP_S_AWAV) ;
					ADD(new UIIntVarField(GAT(7),*v,"ONDA: %s",0,1,1,1)) ;
				} else {
				v=instrument->FindVariable(SIP_S_ATK) ;
				ADD(new UIIntVarField(GAT(4),*v,"ATTACK: %dms",0,5000,5,100)) ;
				v=instrument->FindVariable(SIP_S_DEC) ;
				ADD(new UIIntVarField(GAT(5),*v,"DECAY: %dms",0,10000,10,100)) ;
				v=instrument->FindVariable(SIP_S_SUS) ;
				ADD(new UIIntVarField(GAT(6),*v,"SUSTAIN: %ddB",-60,0,1,6)) ;
				v=instrument->FindVariable(SIP_S_REL) ;
				ADD(new UIIntVarField(GAT(7),*v,"RELEASE: %dms",0,10000,10,100)) ;
				v=instrument->FindVariable(SIP_S_SCOLOR) ;   // la envolvente también cierra el brillo
				ADD(new UIIntVarField(GAT(8),*v,"COLOR: %d%%",0,100,1,10)) ;
				}
				// (lo de salida, MODO y guardar: en MÁS)
			} else if (!strcmp(pn,"MOD") && !sfMode_ && mode==SM_SYNTH) {
				// trk2als: MOD: la fuente elegida (L / R en su dibujo): FORMA ·
				// RITMO · DESTINO · CANTIDAD (el ENV 2: ATAQUE · CAÍDA; la
				// velocity solo DESTINO · CANTIDAD)
				int k=modSrc_<0?0:(modSrc_>=MOD_SOURCES?MOD_SOURCES-1:modSrc_) ;
				if (k<2) {
					v=instrument->FindVariable(SIP_M_SHAPE(k)) ;
					ADD(new UIIntVarField(GAT(0),*v,"FORMA: %d",0,SampleInstrument::ModShapes()-1,1,1)) ;
					v=instrument->FindVariable(SIP_M_RATE(k)) ;
					ADD(new UIIntVarField(GAT(1),*v,"RITMO: %d",0,SampleInstrument::ModRates()-1,1,1)) ;
				} else if (k==2) {
					v=instrument->FindVariable(SIP_M_SHAPE(k)) ;
					ADD(new UIIntVarField(GAT(0),*v,"ATTACK: %d",0,SampleInstrument::ModEnvSteps()-1,1,3)) ;
					v=instrument->FindVariable(SIP_M_RATE(k)) ;
					ADD(new UIIntVarField(GAT(1),*v,"DECAY: %d",0,SampleInstrument::ModEnvSteps()-1,1,3)) ;
				}
				// (la cantidad de antes, de un solo destino, pasa a su celda)
				for (int q=0;q<MOD_SOURCES;q++) {
					Variable *va=instrument->FindVariable(SIP_M_AMT(q)) ;
					if (!va->GetInt()) continue ;
					int dq=instrument->FindVariable(SIP_M_DEST(q))->GetInt() ;
					if (dq>MD_NONE && dq<MD_COUNT) {
						Variable *vc=instrument->FindVariable(SIP_M_DAMT(q,dq)) ;
						int n=vc->GetInt()+va->GetInt() ;
						vc->SetInt(n>100?100:(n<-100?-100:n),false) ;
					}
					va->SetInt(0,false) ;
				}
				v=instrument->FindVariable(SIP_M_DEST(k)) ;
				if (v->GetInt()<1) v->SetInt(1,false) ;
				int dk=v->GetInt() ;
				ADD(new UIListField(GAT(2),*v,"DESTINO: %d",1,MD_COUNT-1)) ;
				v=instrument->FindVariable(SIP_M_DAMT(k,dk)) ;   // la celda del destino que se ve
				ADD(new UIIntVarField(GAT(3),*v,"CANTIDAD: %d",-100,100,1,10)) ;
			} else if (!strcmp(pn,"PALANCAS") && !sfMode_) {
				// trk2als: el renglón elegido: EJE · DESDE · HASTA · INVIERTE
				if (palLoad(instrument)) {
					const SampleInstrument::StickMap *mp ;
					instrument->StickMaps(mp) ;
					const SampleInstrument::StickMap &m=mp[palRow_] ;
					bool lg=SampleInstrument::StickIsLog(m.id) ;
					ADD(new UIPalField(GAT(0),*palVar_[0],"EJE: %d",0,3,this)) ;
					ADD(new UIPalField(GAT(1),*palVar_[1],"DESDE: %d",m.min,m.max,this,lg)) ;
					ADD(new UIPalField(GAT(2),*palVar_[2],"HASTA: %d",m.min,m.max,this,lg)) ;
					ADD(new UIPalField(GAT(3),*palVar_[3],"INVIERTE: %d",0,1,this)) ;
				}
			} else if (!strcmp(pn,"MÁS") && !sfMode_ && mode==SM_SYNTH) {
				// el sinte, MÁS: arriba lo que se mueve en su dibujo (cómo sale);
				// abajito guardar
				v=instrument->FindVariable(SIP_S_VOL) ;
				ADD(new UIIntVarField(GAT(0),*v,"VOLUMEN: %+ddB",-36,6,1,6)) ;
				v=instrument->FindVariable(SIP_S_PAN) ;
				ADD(new UIIntVarField(GAT(1),*v,"PAN: %+d",-50,50,1,10)) ;
				v=instrument->FindVariable(SIP_S_TRANSP) ;
				ADD(new UIIntVarField(GAT(2),*v,"TRANSP: %+dst",-48,48,1,12)) ;
				if (instrument->GetSimpler(SIP_S_SENG)!=PlaitsVoice::ACID) {   // (el acid es mono: su SLIDE es el glide)
					v=instrument->FindVariable(SIP_S_POLY) ;
					ADD(new UIVoicesField(GAT(3),*v,*instrument->FindVariable(SIP_S_GLIDE))) ;
				}
				// (sin MODO: un sinte se queda sinte; para un Sampler, otro preset)
				// (guardar el preset: Select + A en cualquier pantalla)
			} else if (!strcmp(pn,"SAMPLER")) {
				int r2=4 ;
				if (!sfMode_) {
					v=instrument->FindVariable(SIP_S_MODE) ;
					ADD(new UIModeField(GAT(0),*v,*instrument->FindVariable(SIP_S_SLICEBY),
					                    *instrument->FindVariable(SIP_S_SLICES),instrument)) ;
					if (mode==SM_SYNTH) {   // trk2als: el sinte (provisional): su motor
						v=instrument->FindVariable(SIP_S_SENG) ;
						ADD(new UIMotorField(GAT(1),*v,instrument)) ;
					} else if (mode==SM_CLASSIC) {   // classic no tiene trigger: ahí va su loop
						v=instrument->FindVariable(SIP_S_LOOP) ;
						ADD(new UIIntVarField(GAT(1),*v,"LOOP: %s",0,1,1,1)) ;
					} else {
						v=instrument->FindVariable(SIP_S_TRIG) ;
						ADD(new UIIntVarField(GAT(1),*v,"TRIGGER: %s",0,1,1,1)) ;
					}
					// una fila a la vez: arriba lo fuerte (MODO · LOOP · VOLUMEN ·
					// TRANSP); abajito INICIO · FIN · DETUNE · PAN
					v=instrument->FindVariable(SIP_S_VOL) ;
					ADD(new UIIntVarField(GAT(2),*v,"VOLUMEN: %+ddB",-36,6,1,6)) ;
					v=instrument->FindVariable(SIP_S_TRANSP) ;
					ADD(new UIIntVarField(GAT(3),*v,"TRANSP: %+dst",-48,48,1,12)) ;
					if (mode==SM_SYNTH) {   // el sinte: sus tres macros (no hay región)
						v=instrument->FindVariable(SIP_S_SHARM) ;
						ADD(new UIHarmField(GAT(8),*v,instrument)) ;
						v=instrument->FindVariable(SIP_S_STIMB) ;
						ADD(new UIIntVarField(GAT(9),*v,"TIMBRE: %d",0,100,1,10)) ;
						v=instrument->FindVariable(SIP_S_SMORPH) ;
						ADD(new UIIntVarField(GAT(10),*v,"MORPH: %d",0,100,1,10)) ;
						v=instrument->FindVariable(SIP_S_PAN) ;
						ADD(new UIIntVarField(GAT(11),*v,"PAN: %+d",-50,50,1,10)) ;
					} else {
						// trk2als: AMP (2a fila): INICIO · FIN y lo de volumen; en
						// one-shot sus fades, y abajito DETUNE · PAN. En classic su
						// envolvente es la pestaña ENV (3a fila)
						v=instrument->FindVariable(SIP_S_START) ;
						ADD(new UIIntVarField(GAT(4),*v,"INICIO: %d%%",0,99,1,10)) ;
						v=instrument->FindVariable(SIP_S_END) ;
						ADD(new UIIntVarField(GAT(5),*v,"FIN: %d%%",1,100,1,10)) ;
						int dp=(mode==SM_ONESHOT)?8:6 ;
						if (mode==SM_ONESHOT) {
							v=instrument->FindVariable(SIP_S_FIN) ;
							ADD(new UIIntVarField(GAT(6),*v,"FADE IN: %dms",0,2000,5,50)) ;
							v=instrument->FindVariable(SIP_S_FOUT) ;
							ADD(new UIIntVarField(GAT(7),*v,"FADE OUT: %dms",0,2000,5,50)) ;
						}
						v=instrument->FindVariable(SIP_S_DETUNE) ;
						ADD(new UIIntVarField(GAT(dp),*v,"DETUNE: %+dct",-50,50,1,10)) ;
						v=instrument->FindVariable(SIP_S_PAN) ;
						ADD(new UIIntVarField(GAT(dp+1),*v,"PAN: %+d",-50,50,1,10)) ;
					}
					if (mode==SM_CLASSIC || mode==SM_SYNTH) {
						int e=(mode==SM_SYNTH)?4:8 ;
						v=instrument->FindVariable(SIP_S_ATK) ;
						ADD(new UIIntVarField(GAT(e),*v,"ATTACK: %dms",0,5000,5,100)) ;
						v=instrument->FindVariable(SIP_S_DEC) ;
						ADD(new UIIntVarField(GAT(e+1),*v,"DECAY: %dms",0,10000,10,100)) ;
						v=instrument->FindVariable(SIP_S_SUS) ;
						ADD(new UIIntVarField(GAT(e+2),*v,"SUSTAIN: %ddB",-60,0,1,6)) ;
						v=instrument->FindVariable(SIP_S_REL) ;
						ADD(new UIIntVarField(GAT(e+3),*v,"RELEASE: %dms",0,10000,10,100)) ;
					}
				} else {   // multicapa: el tono arriba
					r2=0 ;
					v=instrument->FindVariable(SIP_S_TRANSP) ;
					ADD(new UIIntVarField(GAT(r2),*v,"TRANSP: %+dst",-48,48,1,12)) ;
					v=instrument->FindVariable(SIP_S_DETUNE) ;
					ADD(new UIIntVarField(GAT(r2+1),*v,"DETUNE: %+dct",-50,50,1,10)) ;
					v=instrument->FindVariable(SIP_S_VOL) ;
					ADD(new UIIntVarField(GAT(r2+2),*v,"VOLUMEN: %+ddB",-36,6,1,6)) ;
					v=instrument->FindVariable(SIP_S_PAN) ;
					ADD(new UIIntVarField(GAT(r2+3),*v,"PAN: %+d",-50,50,1,10)) ;
				}
				(void)r2 ;
				if (sfMode_) {
					v=instrument->FindVariable(SIP_S_GLIDE) ;
					ADD(new UIIntVarField(GAT(4),*v,"GLIDE: %dms",0,2000,10,100)) ;
					v=instrument->FindVariable(SIP_S_POLY) ;
					ADD(new UIIntVarField(GAT(5),*v,"VOCES: %d",1,4,1,1)) ;
				}
			} else if (!strcmp(pn,"MÁS")) {
				// arriba: WARP · SNAP · VOCES (con 1, ahí mismo el glide) · guardar.
				// Abajito lo que sobra: el bpm del warp y lo del modo (el largo
				// del loop, o los fades de las rebanadas)
				if (mode!=SM_SYNTH) {   // (el sinte no tiene sample que estirar ni marcas)
				v=instrument->FindVariable(SIP_S_WARP) ;
				{ UIIntVarField *wf=new UIIntVarField(GAT(0),*v,"WARP: %s",0,4,1,1) ; wf->SetOrder(g_sWarpOrder,5) ; ADD(wf) ; }
				v=instrument->FindVariable(SIP_S_SNAP) ;
				ADD(new UIIntVarField(GAT(1),*v,"SNAP: %s",0,1,1,1)) ;
				}
				if (mode!=SM_SLICE) {   // VOCES: notas a la vez; con 1 es mono y actúa el glide
					v=instrument->FindVariable(SIP_S_POLY) ;
					ADD(new UIVoicesField(GAT(2),*v,*instrument->FindVariable(SIP_S_GLIDE))) ;
				}
				if (warped) {
					if (instrument->GetSimpler(SIP_S_BPM)<=0)
						instrument->FindVariable(SIP_S_BPM)->SetInt(instrument->GuessSimplerBpm()) ;
					v=instrument->FindVariable(SIP_S_BPM) ;
					ADD(new UIIntVarField(GAT(4),*v,"BPM: %d",40,300,1,10)) ;
				}
				if (mode==SM_CLASSIC && instrument->GetSimpler(SIP_S_LOOP)) {
					v=instrument->FindVariable(SIP_S_LLEN) ;
					ADD(new UIIntVarField(GAT(5),*v,"LARGO: %d%%",1,100,1,10)) ;
				} else if (mode==SM_SLICE) {   // los fades de las rebanadas (los mismos para todas)
					v=instrument->FindVariable(SIP_S_FIN) ;
					ADD(new UIIntVarField(GAT(5),*v,"FADE IN: %dms",0,2000,5,50)) ;
					v=instrument->FindVariable(SIP_S_FOUT) ;
					ADD(new UIIntVarField(GAT(6),*v,"FADE OUT: %dms",0,2000,5,50)) ;
				}
			} else if (fpage) {
				v=instrument->FindVariable(SIP_S_FTYPE) ;
				ADD(new UIIntVarField(GAT(0),*v,"FILTRO: %s",0,2,1,1)) ;
				v=instrument->FindVariable(SIP_S_FHZ) ;
				ADD(new UIFreqVarField(GAT(1),*v)) ;
				v=instrument->FindVariable(SIP_S_FQ) ;
				ADD(new UIIntVarField(GAT(2),*v,"RESO: %d%%",0,100,1,10)) ;
				v=instrument->FindVariable(SIP_S_FST) ;
				ADD(new UIIntVarField(GAT(3),*v,"ENV: %+dst",-72,72,1,12)) ;
				v=instrument->FindVariable(SIP_S_FATK) ;
				ADD(new UIIntVarField(GAT(4),*v,"ATTACK: %dms",0,5000,5,100)) ;
				v=instrument->FindVariable(SIP_S_FDEC) ;
				ADD(new UIIntVarField(GAT(5),*v,"DECAY: %dms",0,10000,10,100)) ;
				v=instrument->FindVariable(SIP_S_FSUS) ;
				ADD(new UIIntVarField(GAT(6),*v,"SUSTAIN: %ddB",-60,0,1,6)) ;
				v=instrument->FindVariable(SIP_S_FREL) ;
				ADD(new UIIntVarField(GAT(7),*v,"RELEASE: %dms",0,10000,10,100)) ;
			} else {   // AMP (solo multicapa)
				v=instrument->FindVariable(SIP_S_ATK) ;
				ADD(new UIIntVarField(GAT(0),*v,"ATTACK: %dms",0,5000,5,100)) ;
				v=instrument->FindVariable(SIP_S_DEC) ;
				ADD(new UIIntVarField(GAT(1),*v,"DECAY: %dms",0,10000,10,100)) ;
				v=instrument->FindVariable(SIP_S_SUS) ;
				ADD(new UIIntVarField(GAT(2),*v,"SUSTAIN: %ddB",-60,0,1,6)) ;
				v=instrument->FindVariable(SIP_S_REL) ;
				ADD(new UIIntVarField(GAT(3),*v,"RELEASE: %dms",0,10000,10,100)) ;
			}
			#undef GAT
			return ;
		}
		if (sfMode_) {
			// soundfont: cada tecla con su sample entero, sin región, slices
			// ni warp (en Live es un Sampler con zonas)
			ADD(new UIStaticField(AT(L),instrument->IsKit()?"mode: kit":"mode: soundfont")) ;
			row++ ;
		}
		if (!sfMode_) {   // mode, warp y PLAYBACK: solo con un sample
		v=instrument->FindVariable(SIP_S_MODE) ;
		ADD(new UIIntVarField(AT(L),*v,"mode: %s",0,2,1,1)) ;
		// warp como en Simpler (también en slice: las rebanadas van a tempo)
		bool warped=instrument->GetSimpler(SIP_S_WARP)!=SW_OFF ;
		v=instrument->FindVariable(SIP_S_WARP) ;
		ADD(new UIIntVarField(AT(R),*v,"warp: %s",0,2,1,1)) ;
		if (warped && instrument->GetSimpler(SIP_S_BPM)<=0) {
			instrument->FindVariable(SIP_S_BPM)->SetInt(instrument->GuessSimplerBpm()) ;
		}
		row++ ;

		LABEL("PLAYBACK") ;
		if (mode==SM_SLICE) {
			// partes iguales o marcas a mano (en manual se editan en la onda)
			ADD(new UISlicesField(AT(L),*instrument->FindVariable(SIP_S_SLICEBY),
			                      *instrument->FindVariable(SIP_S_SLICES))) ;
			v=instrument->FindVariable(SIP_S_TRIG) ;
			ADD(new UIIntVarField(AT(R),*v,"trigger: %s",0,1,1,1)) ;
			row++ ;
		}
		v=instrument->FindVariable(SIP_S_START) ;
		ADD(new UIIntVarField(AT(L),*v,"start: %d%%",0,99,1,10)) ;
		v=instrument->FindVariable(SIP_S_END) ;
		ADD(new UIIntVarField(AT(R),*v,"end: %d%%",1,100,1,10)) ;
		row++ ;
		if (mode==SM_CLASSIC) {
			v=instrument->FindVariable(SIP_S_LOOP) ;
			ADD(new UIIntVarField(AT(L),*v,"loop: %s",0,1,1,1)) ;
			if (instrument->GetSimpler(SIP_S_LOOP)) {
				v=instrument->FindVariable(SIP_S_LLEN) ;
				ADD(new UIIntVarField(AT(R),*v,"loop len: %d%%",1,100,1,10)) ;
			}
			row++ ;
			if (warped) {
				v=instrument->FindVariable(SIP_S_BPM) ;
				ADD(new UIIntVarField(AT(L),*v,"bpm: %d",40,300,1,10)) ;
				row++ ;
			}
		} else if (mode==SM_SLICE) {
			if (warped) {
				v=instrument->FindVariable(SIP_S_BPM) ;
				ADD(new UIIntVarField(AT(L),*v,"bpm: %d",40,300,1,10)) ;
				row++ ;
			}
		} else if (mode==SM_ONESHOT) {
			v=instrument->FindVariable(SIP_S_TRIG) ;
			ADD(new UIIntVarField(AT(L),*v,"trigger: %s",0,1,1,1)) ;
			if (warped) {
				v=instrument->FindVariable(SIP_S_BPM) ;
				ADD(new UIIntVarField(AT(R),*v,"bpm: %d",40,300,1,10)) ;
			}
			row++ ;
		}

		}   // !sfMode_
		LABEL("PITCH") ;
		v=instrument->FindVariable(SIP_S_TRANSP) ;
		ADD(new UIIntVarField(AT(L),*v,"transpose: %+d",-48,48,1,12)) ;
		v=instrument->FindVariable(SIP_S_DETUNE) ;
		ADD(new UIIntVarField(AT(R),*v,"detune: %+dct",-50,50,1,10)) ;
		row++ ;
		v=instrument->FindVariable(SIP_S_GLIDE) ;
		ADD(new UIIntVarField(AT(L),*v,"glide: %dms",0,2000,10,100)) ;
		// 2 voces: la nota anterior termina su cola en vez de cortarse
		v=instrument->FindVariable(SIP_S_POLY) ;
		ADD(new UIIntVarField(AT(R),*v,"voices: %d",1,4,1,1)) ;
		row++ ;

		LABEL("FILTER") ;
		v=instrument->FindVariable(SIP_S_FTYPE) ;
		ADD(new UIIntVarField(AT(L),*v,"type: %s",0,2,1,1)) ;
		v=instrument->FindVariable(SIP_S_FHZ) ;
		ADD(new UIFreqVarField(AT(R),*v)) ;     // pasos de semitono / octava
		row++ ;
		v=instrument->FindVariable(SIP_S_FQ) ;
		ADD(new UIIntVarField(AT(L),*v,"res: %d%%",0,100,1,10)) ;
		row++ ;

		// envolventes como pestañas (como en Simpler): el mismo orden en las
		// dos para que el ADSR quede en su lugar al cambiar
		bool ftab=(instrument->GetSimpler(SIP_S_ETAB)==1) ;
		LABEL(ftab?"FILTER ENVELOPE":"AMP") ;
		ampLabelRow_=row-1 ;
		v=instrument->FindVariable(SIP_S_ETAB) ;
		ADD(new UIIntVarField(AT(L),*v,"envelope: %s",0,1,1,1)) ;
		if (ftab) {
			v=instrument->FindVariable(SIP_S_FST) ;
			ADD(new UIIntVarField(AT(R),*v,"amount: %+dst",-72,72,1,12)) ;
		}
		row++ ;
		if (ftab) {
			v=instrument->FindVariable(SIP_S_FATK) ;
			ADD(new UIIntVarField(AT(L),*v,"attack: %dms",0,5000,5,100)) ;
			v=instrument->FindVariable(SIP_S_FDEC) ;
			ADD(new UIIntVarField(AT(R),*v,"decay: %dms",0,10000,10,100)) ;
			row++ ;
			v=instrument->FindVariable(SIP_S_FSUS) ;
			ADD(new UIIntVarField(AT(L),*v,"sustain: %ddB",-60,0,1,6)) ;
			v=instrument->FindVariable(SIP_S_FREL) ;
			ADD(new UIIntVarField(AT(R),*v,"release: %dms",0,10000,10,100)) ;
			row++ ;
			v=instrument->FindVariable(SIP_S_FKEY) ;
			ADD(new UIIntVarField(AT(L),*v,"key: %d%%",0,100,1,10)) ;
			v=instrument->FindVariable(SIP_S_FVEL) ;
			ADD(new UIIntVarField(AT(R),*v,"velocity: %d%%",0,100,1,10)) ;
			row++ ;
		} else if (mode==SM_ONESHOT) {
			v=instrument->FindVariable(SIP_S_FIN) ;
			ADD(new UIIntVarField(AT(L),*v,"fade in: %dms",0,2000,5,50)) ;
			v=instrument->FindVariable(SIP_S_FOUT) ;
			ADD(new UIIntVarField(AT(R),*v,"fade out: %dms",0,2000,5,50)) ;
			row++ ;
			row++ ;   // en one-shot no hay decay/sustain: el renglón queda vacío
		} else {
			v=instrument->FindVariable(SIP_S_ATK) ;
			ADD(new UIIntVarField(AT(L),*v,"attack: %dms",0,5000,5,100)) ;
			v=instrument->FindVariable(SIP_S_DEC) ;
			ADD(new UIIntVarField(AT(R),*v,"decay: %dms",0,10000,10,100)) ;
			row++ ;
			v=instrument->FindVariable(SIP_S_SUS) ;
			ADD(new UIIntVarField(AT(L),*v,"sustain: %ddB",-60,0,1,6)) ;
			v=instrument->FindVariable(SIP_S_REL) ;
			ADD(new UIIntVarField(AT(R),*v,"release: %dms",0,10000,10,100)) ;
			row++ ;
		}
		if (!ftab) {   // volumen y pan al final, donde la pestaña filter tiene key/velocity
			v=instrument->FindVariable(SIP_S_VOL) ;
			ADD(new UIIntVarField(AT(L),*v,"volume: %+ddB",-36,6,1,6)) ;
			v=instrument->FindVariable(SIP_S_PAN) ;
			ADD(new UIIntVarField(AT(R),*v,"pan: %+d",-50,50,1,10)) ;
			row++ ;
		}
		// presets: A abre la lista o el nombre
		// el instrumento de una pista se cambia desde su cabecera: aquí solo se
		// guarda (en proyectos de antes, sin dueño, también se carga)
		bool owned=false ;
		for (int ch=0;ch<SONG_CHANNEL_COUNT;ch++) {
			if (viewData_->project_->GetTrackInstrument(ch)==i) owned=true ;
		}
		if (owned) {
			ADD(new UIIntVarField(AT(L),presetSaveVar_,"> guardar preset",0,0,1,1)) ;
		} else {
			ADD(new UIIntVarField(AT(L),presetLoadVar_,"> cargar preset",0,0,1,1)) ;
			ADD(new UIIntVarField(AT(R),presetSaveVar_,"> guardar preset",0,0,1,1)) ;
		}
		row++ ;
		return ;
	}

	// trk2als: clip de audio, como la vista de clip de Live: CLIP, WARP y GAIN.
	// Lo de LGPT (crush, filtro, feedback, tabla...) no existe en un clip de
	// Live; el volumen y el pan son de la pista
	gridMode_=false ;
	if (audioMode_ && SupportsShapes()) {
		// trk2als: la rejilla de 8 (2 x 4, como las perillas del MiniLab), en
		// páginas: CLIP (la región, el warp y el gain) y ARCHIVO (su bpm y
		// guardar el preset). El nombre del sample va en la barra de arriba
		instrument->InitAudioClip() ;
		gridMode_=true ;
		pageCount_=0 ;
		pageName_[pageCount_++]="CLIP" ;
		pageName_[pageCount_++]="ARCHIVO" ;
		if (page_[0]<0 || page_[0]>=pageCount_) page_[0]=0 ;
		const int GX[4]={1,11,21,31}, GY[2]={20,26} ;
		#define GAT(k) (pt=GUIPoint(GX[(k)%4],GY[(k)/4]))
		T_SimpleList<UIField>::Remove(*f1,true) ;   // el sample: se cambia desde la Session
		if (page_[0]==0) {
			// trk2als: DESDE · HASTA como en Live (el loop del 3.1.1 al 6.4.4);
			// mover DESDE corre el loop entero, HASTA cambia su largo
			v=instrument->FindVariable(SIP_FROMBAR) ;
			ADD(new UIIntVarField(GAT(0),*v,"DESDE: %d.1.1",1,64,1,4)) ;
			hastaVar_.SetInt(v->GetInt()+instrument->FindVariable(SIP_LOOPBARS)->GetInt()-1,false) ;
			ADD(new UIIntVarField(GAT(1),hastaVar_,"HASTA: %d.4.4",1,64,1,4)) ;
			// LARGO: el largo del loop (HASTA - DESDE + 1); moverlo corre HASTA
			// (y DESDE, si el loop ya no cabe antes del final del archivo)
			v=instrument->FindVariable(SIP_LOOPBARS) ;
			ADD(new UIIntVarField(GAT(2),*v,"LARGO: %dcomp",1,16,1,4)) ;
			v=instrument->FindVariable(SIP_WARP) ;
			{ UIIntVarField *wf=new UIIntVarField(GAT(3),*v,"WARP: %s",0,3,1,1) ; wf->SetOrder(g_warpOrder,4) ; ADD(wf) ; }
			if (instrument->FindVariable(SIP_WARP)->GetInt()>=1) {   // (complex y beats: el tono no lo cambia el tempo)
				v=instrument->FindVariable(SIP_TRANSPOSE) ;
				ADD(new UIIntVarField(GAT(4),*v,"TRANSP: %+dst",-24,24,1,12)) ;
				v=instrument->FindVariable(SIP_A_DET) ;
				ADD(new UIIntVarField(GAT(5),*v,"DETUNE: %+dct",-50,50,1,10)) ;
			} else {   // re-pitch: la altura la decide el tempo (como en Live)
				ADD(new UIStaticField(GAT(4),"TRANSP: --")) ;
				ADD(new UIStaticField(GAT(5),"DETUNE: --")) ;
			}
			v=instrument->FindVariable(SIP_A_GAIN) ;
			ADD(new UIIntVarField(GAT(6),*v,"GAIN: %+ddB",-36,6,1,6)) ;
			v=instrument->FindVariable(SIP_A_FADE) ;
			ADD(new UIIntVarField(GAT(7),*v,"FADE: %s",0,1,1,1)) ;
		} else {
			v=instrument->FindVariable(SIP_LOOPBPM) ;
			ADD(new UIIntVarField(GAT(0),*v,"BPM: %d",0,300,1,10)) ;
		}
		#undef GAT
		return ;
	}
	if (audioMode_) {
		instrument->InitAudioClip() ;
		LABEL("CLIP") ;
		v=instrument->FindVariable(SIP_FROMBAR) ;
		ADD(new UIIntVarField(AT(L),*v,"from bar: %d",1,64,1,4)) ;
		v=instrument->FindVariable(SIP_LOOPBARS) ;
		ADD(new UIIntVarField(AT(R),*v,"loop: %d bars",1,16,1,4)) ;
		row++ ;

		LABEL("WARP") ;
		bool complex=(instrument->FindVariable(SIP_WARP)->GetInt()==1 || instrument->FindVariable(SIP_WARP)->GetInt()==3) ;   // (complex o tonos)
		v=instrument->FindVariable(SIP_WARP) ;
		{ UIIntVarField *wf=new UIIntVarField(AT(L),*v,"warp: %s",0,3,1,1) ; wf->SetOrder(g_warpOrder,4) ; ADD(wf) ; }
		v=instrument->FindVariable(SIP_LOOPBPM) ;
		ADD(new UIIntVarField(AT(R),*v,"bpm: %3d",0,300,1,10)) ;
		// complex: "124>120" junto al bpm; re-pitch: cuánto sube o baja la
		// altura por el tempo, en el lugar de detune
		bpmInfoPos_=complex?GUIPoint(R+9,row):GUIPoint(R,row+1) ;
		row++ ;
		if (complex) {
			v=instrument->FindVariable(SIP_TRANSPOSE) ;
			ADD(new UIIntVarField(AT(L),*v,"transpose: %+dst",-24,24,1,12)) ;
			v=instrument->FindVariable(SIP_A_DET) ;
			ADD(new UIIntVarField(AT(R),*v,"detune: %+dct",-50,50,1,10)) ;
		} else {
			// en re-pitch la altura la decide el tempo (como en Live)
			ADD(new UIStaticField(AT(L),"transpose: --")) ;
		}
		row++ ;

		LABEL("GAIN") ;
		v=instrument->FindVariable(SIP_A_GAIN) ;
		ADD(new UIIntVarField(AT(L),*v,"gain: %+ddB",-36,6,1,6)) ;
		v=instrument->FindVariable(SIP_A_FADE) ;
		ADD(new UIIntVarField(AT(R),*v,"fade: %s",0,1,1,1)) ;
		row++ ;
		row++ ;
		// el instrumento de una pista se cambia desde su cabecera: aquí solo se
		// guarda (en proyectos de antes, sin dueño, también se carga)
		bool owned=false ;
		for (int ch=0;ch<SONG_CHANNEL_COUNT;ch++) {
			if (viewData_->project_->GetTrackInstrument(ch)==i) owned=true ;
		}
		if (owned) {
			ADD(new UIIntVarField(AT(L),presetSaveVar_,"> guardar preset",0,0,1,1)) ;
		} else {
			ADD(new UIIntVarField(AT(L),presetLoadVar_,"> cargar preset",0,0,1,1)) ;
			ADD(new UIIntVarField(AT(R),presetSaveVar_,"> guardar preset",0,0,1,1)) ;
		}
		row++ ;
		return ;
	}

	LABEL("SOUND") ;
	v=instrument->FindVariable(SIP_VOLUME) ;
	ADD(new UIIntVarField(AT(L),*v,"volume: %d [%2.2X]",0,255,1,10)) ;
	v=instrument->FindVariable(SIP_PAN) ;
	ADD(new UIIntVarField(AT(R),*v,"pan: %2.2X",0,0xFE,1,0x10)) ;
	row++ ;
	if (!audioMode_) {
		v=instrument->FindVariable(SIP_ROOTNOTE) ;
		ADD(new UINoteVarField(AT(L),*v,"root note: %s",0,0x7F,1,0x0C)) ;
		v=instrument->FindVariable(SIP_FINETUNE) ;
		ADD(new UIIntVarField(AT(R),*v,"detune: %2.2X",0,255,1,0x10)) ;
		row++ ;
	}

	LABEL("COLOR / FILTER") ;
	v=instrument->FindVariable(SIP_CRUSH) ;
	ADD(new UIIntVarField(AT(L),*v,"crush: %d",1,0x10,1,4)) ;
	v=instrument->FindVariable(SIP_CRUSHVOL) ;
	ADD(new UIIntVarField(AT(L+10),*v,"drive: %2.2X",0,0xFF,1,0x10)) ;
	v=instrument->FindVariable(SIP_DOWNSMPL) ;
	ADD(new UIIntVarField(AT(R),*v,"downsample: %d",0,8,1,4)) ;
	row++ ;
	ADD(new UIStaticField(AT(L),"flt cut/res:")) ;
	v=instrument->FindVariable(SIP_FILTCUTOFF) ;
	ADD(new UIIntVarField(AT(L+13),*v,"%2.2X",0,0xFF,1,0x10)) ;
	v=instrument->FindVariable(SIP_FILTRESO) ;
	ADD(new UIIntVarField(AT(L+16),*v,"%2.2X",0,0xFF,1,0x10)) ;
	v=instrument->FindVariable(SIP_FILTMIX) ;
	ADD(new UIIntVarField(AT(R),*v,"type: %2.2X",0,0xFF,1,0x10)) ;
	row++ ;
	v=instrument->FindVariable(SIP_FILTMODE) ;
	ADD(new UIIntVarField(AT(L),*v,"mode: %s",0,2,1,1)) ;
	v=instrument->FindVariable(SIP_ATTENUATE) ;
	ADD(new UIIntVarField(AT(R),*v,"atten: %d [%2.2X]",1,0xFF,1,0x10)) ;
	row++ ;
	ADD(new UIStaticField(AT(L),"fb tune/mix:")) ;
	v=instrument->FindVariable(SIP_FBTUNE) ;
	ADD(new UIIntVarField(AT(L+13),*v,"%2.2X",0,0xFF,1,0x10)) ;
	v=instrument->FindVariable(SIP_FBMIX) ;
	ADD(new UIIntVarField(AT(L+16),*v,"%2.2X",0,0xFF,1,0x10)) ;
	v=instrument->FindVariable(SIP_INTERPOLATION) ;
	ADD(new UIIntVarField(AT(R),*v,"interp: %s",0,1,1,1)) ;
	row++ ;

	if (!audioMode_) {
		LABEL("LOOP") ;
		v=instrument->FindVariable(SIP_LOOPMODE) ;
		ADD(new UIIntVarField(AT(L),*v,"loop mode: %s",0,SILM_LAST-1,1,1)) ;
		v=instrument->FindVariable(SIP_SLICES) ;
		ADD(new UIIntVarField(AT(28),*v,"slices: %2.2X",1,0xFF,1,0x10)) ;
		row++ ;
		if (sync) {
			v=instrument->FindVariable(SIP_LOOPBARS) ;
			ADD(new UIIntVarField(AT(L),*v,"bars: %d",1,16,1,4)) ;
			v=instrument->FindVariable(SIP_LOOPBPM) ;
			ADD(new UIIntVarField(AT(L+10),*v,"bpm: %3d",0,300,1,10)) ;
			bpmInfoPos_=GUIPoint(R,row) ;
			row++ ;
		}
		int last=instrument->GetSampleSize()-1 ;
		v=instrument->FindVariable(SIP_START) ;
		ADD(new UIBigHexVarField(AT(L),*v,7,"start: %7.7X",0,last,16)) ;
		v=instrument->FindVariable(SIP_LOOPSTART) ;
		ADD(new UIBigHexVarField(AT(R),*v,7,"lp start: %7.7X",0,last,16)) ;
		row++ ;
		v=instrument->FindVariable(SIP_END) ;
		ADD(new UIBigHexVarField(AT(L),*v,7,"loop end: %7.7X",0,last,16)) ;
		row++ ;
	}

	LABEL("TABLE") ;
	v=instrument->FindVariable(SIP_TABLEAUTO) ;
	ADD(new UIIntVarField(AT(L),*v,"automation: %s",0,1,1,1)) ;
	// el último de la lista (A en él = quitar la tabla)
	v=instrument->FindVariable(SIP_TABLE) ;
	ADD(new UIIntVarOffField(AT(R),*v,"table: %2.2X",0x00,0x7F,1,0x10)) ;
#undef ADD
#undef AT
#undef LABEL
} ;

void InstrumentView::fillMidiParameters() {
	gridMode_=false ;

	int i=viewData_->currentInstrument_ ;
	InstrumentBank *bank=viewData_->project_->GetInstrumentBank() ;
	I_Instrument *instr=bank->GetInstrument(i) ;
	MidiInstrument *instrument=(MidiInstrument *)instr  ;
	GUIPoint position=GetAnchor() ;

	Variable *v=instrument->FindVariable(MIP_CHANNEL) ;
	UIIntVarField* f1=new UIIntVarField(position,*v,"channel: %2.2d",0,0x0F,1,0x04,1) ;
	T_SimpleList<UIField>::Insert(f1) ;
	f1->SetFocus() ;

	position._y+=1;
	v=instrument->FindVariable(MIP_VOLUME) ;
	f1=new UIIntVarField(position,*v,"volume: %2.2X",0,0xFF,1,0x10) ;
	T_SimpleList<UIField>::Insert(f1) ;

	position._y+=1;
	v=instrument->FindVariable(MIP_NOTELENGTH) ;
	f1=new UIIntVarField(position,*v,"length: %2.2X",0,0xFF,1,0x10) ;
	T_SimpleList<UIField>::Insert(f1) ;

	v=instrument->FindVariable(MIP_TABLEAUTO) ;
	position._y+=2 ;
	UIIntVarField *f2=new UIIntVarField(position,*v,"automation: %s",0,1,1,1) ;
	T_SimpleList<UIField>::Insert(f2) ;

	position._y+=1;
	v=instrument->FindVariable(MIP_TABLE) ;
	f1=new UIIntVarOffField(position,*v,"table: %2.2X",0,0x7F,1,0x10) ;
	T_SimpleList<UIField>::Insert(f1) ;

} ;




// trk2als: ¿el instrumento que se ve es el de una pista? Entonces solo se
// cambia desde la cabecera de la pista, en la Song
// trk2als: la pista que toca este instrumento (-1 si ninguna)
static int ownerTrack(ViewData *vd) {
	for (int ch=0;ch<SONG_CHANNEL_COUNT;ch++)
		if (vd->project_->GetTrackInstrument(ch)==vd->currentInstrument_) return ch ;
	return -1 ;
}

bool InstrumentView::ownedByTrack() {
	Project *p=viewData_->project_ ;
	for (int ch=0;ch<SONG_CHANNEL_COUNT;ch++) {
		if (p->GetTrackInstrument(ch)==viewData_->currentInstrument_) return true ;
	}
	return false ;
}

void InstrumentView::warpToNext(int offset) {
	// el instrumento es de su pista, o es un clip de audio: B + flechas no hace nada (ni avisa)
	if (ownedByTrack() || audioMode_) return ;
	int instrument=viewData_->currentInstrument_+offset ;
	if (instrument>=MAX_INSTRUMENT_COUNT) {
		instrument=instrument-MAX_INSTRUMENT_COUNT ;
	} ;
	if (instrument<0) {
		instrument=MAX_INSTRUMENT_COUNT+instrument ;
	} ;
	viewData_->currentInstrument_=instrument ;
	onInstrumentChange() ;
	autoDraw() ;
	isDirty_=true ;
} ;

static FourCC focusID(FieldView &fv) ;

// trk2als: FX: al terminar de atender el botón, lo de las cajas pasa al
// Mixer (y a las tarjetas) en ese mismo momento, no hasta el siguiente cuadro
struct FxSyncAlSalir {
	InstrumentView *v ;
	FxSyncAlSalir(InstrumentView *x):v(x) {}
	~FxSyncAlSalir() { v->FxSyncNow() ; }
} ;

void InstrumentView::FxSyncNow() { fxSync() ; }

void InstrumentView::ProcessButtonMask(unsigned short mask,bool pressed) {
	FxSyncAlSalir fxs(this) ;
	// trk2als: FX: B + Select (el gesto de mutear) apaga / prende el efecto
	// encendido, para comparar con y sin él
	// trk2als: el loop de audio: ↑ en la primera fila: la onda sola ↔ la onda + pads XY
	if (audioMode_ && gridMode_ && !fxMode_ && pressed && mask==EPBM_UP && shownRow()==0 && palancasHere()) {
		padsShown_=!padsShown_ ;
		isDirty_=true ;
		return ;
	}
	// trk2als: en el kit, sobre los pads: B + Select mutea el pad, B + Start lo
	// solea (el gesto de la Session, como LSDJ); otra vez lo quita
	bool bSolo=(View::physMask_&(EPBM_B|EPBM_START))==(EPBM_B|EPBM_START) ;   // (como lo lee la Session)
	bool bMute=(View::physMask_&(EPBM_B|EPBM_SELECT))==(EPBM_B|EPBM_SELECT) ;
	if (kitMode_ && padGridFocus() && pressed && current_ && current_->GetType()==IT_SAMPLE && !kitRec_ && !kitTrim_ &&
	    (mask&(EPBM_R|EPBM_START|EPBM_SELECT)) && (bSolo || bMute || mask==(EPBM_R|EPBM_B))) {
		selTap_=false ;
		SampleInstrument *si=(SampleInstrument *)current_ ;
		int note=si->KitBase()+padSelVar_.GetInt() ;
		char b[48] ;
		if (bSolo) {   // solo (no se guarda, como en el Mikro)
			si->kitSolo_=si->kitSolo_==note?-1:note ;
			snprintf(b,sizeof(b),si->kitSolo_>=0?"solo: pad %d":"sin solo",padSelVar_.GetInt()+1) ;
		} else {
			PadParams pp=si->GetPad(note) ;
			pp.mute=pp.mute?0:1 ;
			si->SetPad(note,pp) ;
			snprintf(b,sizeof(b),pp.mute?"pad %d silenciado":"pad %d con sonido",padSelVar_.GetInt()+1) ;
		}
		View::SetNotification(b) ;
		isDirty_=true ;
		return ;
	}
	if (fxMode_ && pressed && (mask==(EPBM_R|EPBM_B) || mask==(EPBM_B|EPBM_SELECT))) {   // (B y luego Select llega como R + B, el mute de la Session)
		selTap_=false ;
		Mixer *mx=Mixer::GetInstance() ;
		int c=fxChain(), s=page_[1]<0?0:page_[1]>1?1:page_[1] ;
		if (mx->GetFxType(c,s)!=InsertFx::NONE) {
			bool off=!mx->GetFxOff(c,s) ;
			mx->SetFxOff(c,s,off) ;
			View::SetNotification(off?"FX apagado":"FX prendido") ;
			isDirty_=true ;
		}
		return ;
	}
	// trk2als: en FX, B + ◀ ▶: el efecto se mueve al otro lugar (FX 1 y FX 2
	// cambian, con sus curvas), como arrastrar un device en Live. Select + ↑ ↓
	// queda para los presets de FX (después, con el Chancho core)
	if (fxMode_ && pressed && (mask==(EPBM_B|EPBM_LEFT) || mask==(EPBM_B|EPBM_RIGHT)) && !HasModal()) {
		int s=page_[1]<0?0:page_[1]>1?1:page_[1] ;
		if ((s==0 && mask==(EPBM_B|EPBM_RIGHT)) || (s==1 && mask==(EPBM_B|EPBM_LEFT))) swapFx() ;
		return ;
	}
	// trk2als: Select + ↑ ↓ (llega como R + ↑ ↓) en la primera pantalla: el
	// sonido parecido de antes / de después (en el dibujo o en las cajas)
	if (pressed && (mask==(EPBM_R|EPBM_UP) || mask==(EPBM_R|EPBM_DOWN)) && !kitRec_ && !kitTrim_
	    && (firstScreen() || (kitMode_ && gridMode_ && !fxMode_ && !HasModal()))) {   // (el kit: otros kits)
		selTap_=false ;   // (al soltar Select no cambia entre dibujo y cajas)
		UIField *ff=GetFocus() ;
		if (kitMode_ && ff && !ff->IsStatic() && ((UIIntVarField *)ff)->GetVariableID()==IV_PADSEL)
			browsePadSimilar((mask&EPBM_DOWN)?1:-1) ;   // (arriba, en un pad: solo ese pad)
		else browseSimilar((mask&EPBM_DOWN)?1:-1) ;   // (abajo: todo el kit)
		return ;
	}
	// trk2als: Select + A en cualquier pantalla del instrumento: guardar el
	// preset (en el kit, sobre un pad es pegar el pad; los FX del master no)
	if (pressed && mask==(EPBM_SELECT|EPBM_A) && !kitRec_ && !kitTrim_ && !HasModal()
	    && !(kitMode_ && padGridFocus()) && !(fxMode_ && viewData_->fxChainOverride_>=0)) {
		selTap_=false ;
		openPresetSave() ;
		return ;
	}
	// trk2als: grabando o recortando un one shot: la pantalla es solo eso
	if (kitRec_ || kitTrim_) {
		if (processKitTake(mask,pressed)) kitTrack() ;   // (lo que entró al pad se puede deshacer)
		isDirty_=true ;
		return ;
	}
	if (!pressed && baFieldPending_ && !(View::physMask_&EPBM_A)) {   // soltaste A: lo de B + A sobre la caja
		baFieldPending_=false ;
		if (baStick_) {}   // (fue B + A + clic de una palanca)
		else if (baDrawID_) {   // en un dibujo: solo la curva de la caja iluminada
			if (!deleteLaneID(baDrawID_)) View::SetNotification("sin automatización") ;
			isDirty_=true ;
		} else if (GetFocus() && !GetFocus()->IsStatic()) {
			if (!deleteLane()) resetFocusedField() ;
			isDirty_=true ;
		}
		baDrawID_=0 ;
	}
	// trk2als: deshacer: una foto al empezar a apretar; al soltar todo, si
	// algo cambió, se guarda (el kit y la onda tienen su propio deshacer)
	if (current_ && current_->GetType()==IT_SAMPLE && !kitMode_ && !waveEdit_) {
		if (pressed && !gesturePending_ && !(View::physMask_&EPBM_SELECT)) { gestureSnap_=snapNow() ; gesturePending_=true ; }
		else if (!pressed && gesturePending_ && View::physMask_==0) {
			gesturePending_=false ;
			ParamSnap now=snapNow() ;
			if (!sameSnap(now,gestureSnap_)) pushParamSnap(gestureSnap_) ;
		}
	}
	// trk2als: mapear a una palanca: B deshace; A deja el mapeo
	if (mapState_) {
		if (!pressed) return ;
		if (mask&EPBM_B) {
			mapState_=0 ; chanchoStickPaused=false ;
			DrawView() ;
		} else if (mask==EPBM_A && mapState_==2 && current_ && current_->GetType()==IT_SAMPLE) {
			SampleInstrument *si=(SampleInstrument *)current_ ;
			if (StickAddMap(*this,si,mapAxis_,mapId_,mapLo_,mapHi_)) palRow_=0 ;
			mapState_=0 ; chanchoStickPaused=false ;
			DrawView() ;
		}
		return ;
	}
	// trk2als: Select tocado solo (sin nada más): de las cajas al dibujo y de
	// regreso, como notas <-> curva en el clip
	if (pressed) selTap_=(mask==EPBM_SELECT) ;
	else if (selTap_ && mask==0 && !View::selChord_) {
		// (Sampler: del dibujo a las cajas, y ahí se queda hasta otro Select)
		selTap_=false ;
		bool was=drawEditing() ;
		FourCC land=0 ;
		if (oneRow() && was) land=envEdit_?envID(envSel_):filtEdit_?filtBox_:synthEdit_?synthBox_:outEdit_?outBox_:
		                          fadeEdit_?(FourCC)(fadeSel_?SIP_S_FOUT:SIP_S_FIN):(waveEdit_ && waveRow_==1)?(FourCC)SIP_S_START:(FourCC)SIP_S_MODE ;
		toggleDraw(true) ;
		if (!kitMode_) boxMode_=was ;
		if (land) {   // a la fila que se estaba viendo
			UIField *first=0, *hit=0 ;
			IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
			for (it->Begin();!it->IsDone();it->Next()) {
				UIField &f=it->CurrentItem() ;
				if (f.IsStatic() || f.GetPosition()._y<20) continue ;
				if (!first || gridSlot(f)<gridSlot(*first)) first=&f ;
				if (((UIIntVarField &)f).GetVariableID()==land) hit=&f ;
			}
			if (!hit) hit=first ;
			if (hit) { ClearFocus() ; SetFocus(hit) ; lastFocusID_=((UIIntVarField *)hit)->GetVariableID() ; }
		}
		isDirty_=true ;
		return ;
	}
	// trk2als: L o R solos (tocar y soltar, sin nada más): la página de al lado
	if (gridMode_ && pageCount_>1 && !drawEditing()) {
		if (pressed) pageTap_=(mask==EPBM_L)?-1:(mask==EPBM_R)?1:0 ;
		else if (pageTap_ && mask==0) { int d=pageTap_ ; pageTap_=0 ; turnPage(d) ; return ; }
	}
	// en la onda, L / R solos (tocar y soltar): la parada de al lado.
	// One-shot y slice por región: el inicio / el final. Classic: inicio,
	// decay, sustain, final. Slice a mano: de rebanada en rebanada
	if (waveEdit_ && current_ && current_->GetType()==IT_SAMPLE) {
		if (pressed) pageTap_=(mask==EPBM_L)?-1:(mask==EPBM_R)?1:0 ;
		else if (pageTap_ && mask==0) {
			SampleInstrument *si=(SampleInstrument *)current_ ;
			int dir=pageTap_ ;
			pageTap_=0 ;
			waveSel_=0 ;
			isDirty_=true ;
			int smode=si->GetSimpler(SIP_S_MODE) ;
			if (canMark()) {
				int fs=si->RegionPoint(true), fe=si->RegionPoint(false), c=markVar_.GetInt() ;
				std::vector<int> pts, m=si->GetMarks() ;
				pts.push_back(fs) ;
				for (size_t i=0;i<m.size();i++) if (m[i]>fs && m[i]<fe) pts.push_back(m[i]) ;
				pts.push_back(fe) ;
				int to=-1 ;
				for (size_t i=0;i<pts.size();i++) {
					if (dir>0 && pts[i]>c && (to<0 || pts[i]<to)) to=pts[i] ;
					if (dir<0 && pts[i]<c && pts[i]>to) to=pts[i] ;
				}
				if (to>=0) {
					markVar_.SetInt(to) ;
					if (to<fe) { int f,t ; sliceAt(to,f,t) ; startPreview(to,t) ; }   // suena esa rebanada
				}
				return ;
			}
			if (smode==SM_CLASSIC) {
				waveStop_+=dir ;
				if (waveStop_<0) waveStop_=0 ;
				if (waveStop_>3) waveStop_=3 ;
			} else waveStop_=(dir<0)?0:3 ;
			markVar_.SetInt(si->RegionPoint(waveStop_!=3)) ;
			if (smode==SM_ONESHOT) { fadeSel_=(waveStop_==3)?1:0 ; fadeAudition() ; }   // la nota, con sus fades
			else if (smode==SM_CLASSIC && (waveStop_==1 || waveStop_==2)) envAudition() ;
			else { waveFlag_=(waveStop_==3)?2:1 ; waveARelease() ; }   // el sample: desde el inicio, o el último segundo
			return ;
		}
	}
	// en un dibujo (sinte, filtro, envolvente, salida, fades): B + A, al soltar
	// A, quita la curva de la caja iluminada; con el clic de una palanca en
	// medio, las curvas de esa palanca
	if (pressed && mask==(EPBM_B|EPBM_A) && (synthEdit_ || filtEdit_ || envEdit_ || outEdit_ || fadeEdit_)) {
		baFieldPending_=true ;
		baStick_=false ;
		baDrawID_=drawBoxID() ;
		isDirty_=true ;
		return ;
	}
	if (fadeEdit_ && processFadeEdit(mask,pressed)) return ;
	if (!pressed && mask==0 && drawEditing()) {   // soltó todo en un dibujo: termina el tramo
		if (capping_) capEnd() ;
		if (touching_) endTouch() ;
	}
	// cuántas veces seguidas va la misma tecla en un dibujo (mantenerla la
	// repite): donde un gesto no tiene su par grueso, empieza fino y acelera
	if (drawEditing()) {
		// (al soltar cualquier tecla se empieza de nuevo: con A sostenida,
		// cada toque de flecha es un paso; antes contaba como repetición y
		// los toques segundo y tercero no hacían nada)
		if (!pressed) { drawRep_=0 ; drawRepMask_=0 ; }
		else if (mask==drawRepMask_) drawRep_++ ;
		else { drawRepMask_=mask ; drawRep_=0 ; }
	}
	// A + L en un dibujo: la curva de lo que ahí se está moviendo
	if (pressed && mask==(EPBM_A|EPBM_L) && drawEditing()) { openCurve() ; return ; }
	// trk2als: automatización (también desde los dibujos del filtro)
	if (pressed && mask==(EPBM_Y|EPBM_START)) { toggleAutoRec() ; return ; }
	if (zoneEdit_ && processZoneEdit(mask,pressed)) return ;
	if (filtEdit_ && processFiltEdit(mask,pressed)) return ;
	if (synthEdit_ && processSynthEdit(mask,pressed)) return ;
	if (outEdit_ && processOutEdit(mask,pressed)) return ;
	if (modEdit_ && processModEdit(mask,pressed)) return ;
	if (palEdit_ && processPalEdit(mask,pressed)) return ;
	if (envEdit_ && processEnvEdit(mask,pressed)) return ;
	// A + gatillo L: la curva de este parámetro en el clip (si no se
	// automatiza, o no hay clip, no pasa nada)
	if (pressed && mask==(EPBM_A|EPBM_L)) { openCurve() ; return ; }
	if (!pressed && touching_ && !(mask&EPBM_A)) endTouch() ;
	if (kitMode_ && padHoldAt_) {   // A sostenida en un pad: salió el +; al soltar, el navegador
		if (pressed && mask!=EPBM_A) { padHoldAt_=0 ; padPlus_=false ; }
		else if (!pressed && !(mask&EPBM_A)) {
			bool plus=padPlus_ ;
			padHoldAt_=0 ; padPlus_=false ;
			isDirty_=true ;
			if (plus) { openPadBrowser() ; return ; }
		}
	}
	if (kitMode_ && padAPending_) {   // A tocada sola en un pad vacío (sin flechas)
		if (pressed && mask!=EPBM_A) padAPending_=false ;
		else if (!pressed && !(mask&EPBM_A)) {
			padAPending_=false ;
			openPadBrowser() ;
			return ;
		}
	}
	if (pressed && kitMode_ && processKit(mask)) { kitTrack() ; return ; }
	// A + flechas en un parámetro automatizado: se toma desde lo que suena
	if (pressed && (mask&EPBM_A) && !(mask&EPBM_B) && !touching_) {   // para deshacer: cómo estaba la perilla
		FourCC id=focusID(*this) ;
		Variable *v=(current_ && id) ? autoVar(id) : 0 ;
		preTouchVal_=v ? v->GetInt() : 0 ;
	}
	if (pressed && (mask&EPBM_A) && (mask&(EPBM_LEFT|EPBM_RIGHT|EPBM_UP|EPBM_DOWN)) && !(mask&EPBM_B))
		takeOver() ;
	if (!pressed && capping_ && !(mask&EPBM_A)) capEnd() ;
	// trk2als: en las cajas del Sampler, cada cambio de valor suena (la nota,
	// un segundo), salvo que el clip de la pista ya esté sonando con notas
	Variable *audV=0 ;
	int audBefore=0 ;
	if (pressed && (mask&EPBM_A) && !(mask&EPBM_B) && gridMode_ && simplerView_ && !kitMode_ && !audioMode_ &&
	    GetFocus() && !GetFocus()->IsStatic() && current_ && current_->GetType()==IT_SAMPLE) {
		audV=&((UIIntVarField *)GetFocus())->GetVariable() ;
		audBefore=audV->GetInt() ;
		if (audV->GetID()==presetSaveVar_.GetID()) audV=0 ;
	}
	int audID=audV?audV->GetID():0 ;
	processButtonMask(mask,pressed) ;
	if (audID && current_ && current_->GetType()==IT_SAMPLE) {
		Variable *v=current_->FindVariable(audID) ;   // (la pantalla pudo rearmarse)
		if (v && v->GetInt()!=audBefore && !waveEdit_) envAudition() ;
	}
	// sin grabar: lo que se mueve con A + flechas se anota para la captura
	if (pressed && (mask&EPBM_A) && (mask&(EPBM_LEFT|EPBM_RIGHT|EPBM_UP|EPBM_DOWN)) && !(mask&EPBM_B) &&
	    !Player::GetInstance()->IsAutoRec()) {
		if (!capping_ && !drawEditing()) capBegin() ;   // (los dibujos anotan lo suyo: drawCapture)
		if (capping_) capTick() ;
	}
	if (pressed) { kitSync() ; kitTrack() ; }
	// A sostenido en un parámetro mientras se graba: se escribe la lane
	if (pressed && (mask&EPBM_A) && !(mask&EPBM_B) && Player::GetInstance()->IsAutoRec()) {
		if (!touching_) beginTouch() ;
		if (touching_) recordTouch() ;
	}
}

void InstrumentView::processButtonMask(unsigned short mask,bool pressed) {

	// trk2als: slice manual: con "slice by: manual" se edita la onda
	// (processWaveEdit). Se entra al elegir manual o con A sobre "manual"
	if (waveEdit_) {
		if (processWaveEdit(mask,pressed)) return ;
	}
	bool onSliceBy=GetFocus() && !GetFocus()->IsStatic() &&
	            ((UIIntVarField *)GetFocus())->GetVariableID()==SIP_S_SLICEBY &&
	            current_ && current_->GetType()==IT_SAMPLE &&
	            ((SampleInstrument *)current_)->GetSimpler(SIP_S_SLICEBY)==SSB_MANUAL ;
	if (!pressed) {
		if (sf2Pending_ && !(mask&EPBM_A)) {   // trk2als: soltó A sobre un .sf2
			convertSf2(true) ;
			return ;
		}
		if (markTap_ && !(mask&EPBM_A)) {
			markTap_=false ;
			enterWaveEdit(false) ;
			isDirty_=true ;
		}
		// soltó A habiendo llegado a manual (y sigue ahí): a la onda, sin tocar nada
		if (manualPending_ && !(mask&EPBM_A)) {
			manualPending_=false ;
			if (current_ && current_->GetType()==IT_SAMPLE &&
			    ((SampleInstrument *)current_)->GetSimpler(SIP_S_MODE)==SM_SLICE &&
			    ((SampleInstrument *)current_)->GetSimpler(SIP_S_SLICEBY)==SSB_MANUAL) {
				if (gridMode_ && page_[1]!=0) { page_[1]=0 ; lastFocusID_=0 ; onInstrumentChange() ; }
				enterWaveEdit(false) ;
			}
			isDirty_=true ;
		}
		return ;
	}
	markTap_=onSliceBy && mask==EPBM_A ;

	isDirty_=false ;

	// trk2als: en los campos de presets, A abre la ventana; lo demás, igual
	if (GetFocus() && !GetFocus()->IsStatic()) {
		FourCC fid=((UIIntVarField *)GetFocus())->GetVariableID() ;
		if (fid==IV_PRESET_LOAD || fid==IV_PRESET_SAVE) {
			viewMode_=VM_NORMAL ;
			if (mask==EPBM_A) {
				if (fid==IV_PRESET_LOAD && ownedByTrack()) {
					View::SetNotification("se carga en la cabecera de la pista") ;
				} else if (fid==IV_PRESET_LOAD) openPresetLoad() ; else openPresetSave() ;
				return ;
			}
		}
	}

	if (viewMode_==VM_NEW) {
		if (mask==EPBM_A) {
			UIIntVarField *field=(UIIntVarField *)GetFocus() ;
			Variable &v=field->GetVariable() ;
			switch(v.GetID()) {
				case SIP_SAMPLE:
				 {
                    // First check if the samplelib exists

					 Path sampleLib(SamplePool::GetInstance()->GetSampleLib()) ;
					 if (FileSystem::GetInstance()->GetFileType(sampleLib.GetPath().c_str())!=FT_DIR) {
						 MessageBox *mb=new MessageBox(*this,"Can't access the samplelib",MBBF_OK) ;
						 DoModal(mb) ;
					 } else { ;
						// Go to import sample

						// trk2als: el navegador nuevo (la samplelib, con pre-escucha)
						 PresetDialog *pd=new PresetDialog(*this) ;
						 pd->SetPick(sfMode_?PresetDialog::PICK_SF2:PresetDialog::PICK_ANY,
						             viewData_->currentInstrument_,v.GetInt()) ;
                         DoModal(pd, ImportSampleDialogCallback);
                     }
                    break ;
				 }
				case SIP_TABLE:
				 {
					int next=TableHolder::GetInstance()->GetNext() ;
					if (next!=NO_MORE_TABLE) {
						v.SetInt(next) ;
						isDirty_=true ;
					}
					break ;
                }
                case SIP_PRINTFX: {
                    FxPrinter printer(viewData_);
                    isDirty_ = printer.Run();
                    View::SetNotification(printer.GetNotification());
                    break;
                }
                default:
                    break ;
			}
			mask&=(0xFFFF-EPBM_A) ;
		}
	}

	if (viewMode_==VM_CLONE) {
        if ((mask&EPBM_A)&&(mask&EPBM_SELECT)) {
			UIIntVarField *field=(UIIntVarField *)GetFocus() ;
			mask&=(0xFFFF-EPBM_A) ;
			Variable &v=field->GetVariable() ;
			int current=v.GetInt() ;
			if (current==-1) return ;

			int next=TableHolder::GetInstance()->Clone(current) ;
			if (next!=NO_MORE_TABLE) {
				v.SetInt(next) ;
				isDirty_=true ;
			}
		}
		mask&=(0xFFFF-(EPBM_A|EPBM_SELECT)) ;
	} ;

	if (viewMode_==VM_SELECTION) {
	} else {
		viewMode_=VM_NORMAL ;
	}

	// trk2als: si cambian "from bar" o "bars", la región salta a esos compases
	FourCC editedID=0 ;
	int editedBefore=0 ;
	if (GetFocus() && current_ && current_->GetType()==IT_SAMPLE) {
		UIIntVarField *ff=(UIIntVarField *)GetFocus() ;
		if (!ff->IsStatic()) {
			editedID=ff->GetVariableID() ;
			editedBefore=ff->GetVariable().GetInt() ;
		}
	}
	int sliceByBefore=(current_ && current_->GetType()==IT_SAMPLE)?current_->FindVariable(SIP_S_SLICEBY)->GetInt():-1 ;
	// trk2als: FX: la flecha sostenida (con A) empieza fina y acelera
	UIIntVarField *fxAcc=0 ;
	int fxX=0, fxY=0 ;
	{
		int fs, fp ;
		if (!pressed) { fxRep_=0 ; fxRepMask_=0 ; }
		else if (fxMode_ && editedID && InsertFx::IsParamId(editedID,fs,fp) &&
		         (mask&EPBM_A) && (mask&(EPBM_LEFT|EPBM_RIGHT|EPBM_UP|EPBM_DOWN))) {
			if (mask==fxRepMask_) fxRep_++ ;
			else { fxRepMask_=mask ; fxRep_=0 ; }
			bool lr=(mask&(EPBM_LEFT|EPBM_RIGHT))!=0 ;
			int mult=lr ? (fxRep_<3?1:fxRep_<8?3:8) : (fxRep_<4?1:fxRep_<10?2:4) ;
			if (mult>1) {
				fxAcc=(UIIntVarField *)GetFocus() ;
				fxX=fxAcc->GetStep() ; fxY=fxAcc->GetBigStep() ;
				fxAcc->SetSteps(fxX*mult,fxY*mult) ;
			}
		}
	}
	FieldView::ProcessButtonMask(mask) ;
	if (fxAcc) fxAcc->SetSteps(fxX,fxY) ;
	if (audioMode_ && editedID==hastaVar_.GetID() && hastaVar_.GetInt()!=editedBefore) {
		// trk2als: HASTA: el largo del loop (si pasa a DESDE, DESDE baja con él)
		SampleInstrument *si=(SampleInstrument *)current_ ;
		Variable *fb=si->FindVariable(SIP_FROMBAR), *lb=si->FindVariable(SIP_LOOPBARS), *len=si->FindVariable(SIP_CLIPBARS) ;
		int to=hastaVar_.GetInt(), from=fb->GetInt() ;
		int total=si->FileBars() ;
		if (to>total) to=total ;
		if (to<from) from=to ;
		if (to-from+1>16) from=to-15 ;
		int oldBars=lb->GetInt() ;
		fb->SetInt(from) ;
		lb->SetInt(to-from+1) ;
		(void)oldBars ;
		len->SetInt(to-from+1) ;   // (la celda dura lo que el loop)
		si->ApplyBarRegion() ;
		hastaVar_.SetInt(fb->GetInt()+lb->GetInt()-1,false) ;
		isDirty_=true ;
	}
	if (audioMode_ && (editedID==SIP_FROMBAR || editedID==SIP_LOOPBARS) &&
	    current_->FindVariable(editedID)->GetInt()!=editedBefore) {
		SampleInstrument *si=(SampleInstrument *)current_ ;
		Variable *fb=si->FindVariable(SIP_FROMBAR), *lb=si->FindVariable(SIP_LOOPBARS) ;
		if (editedID==SIP_LOOPBARS) {   // LARGO: si ya no cabe, DESDE se recorre hacia atrás
			int total=si->FileBars() ;
			int bars=lb->GetInt() ;
			if (total>0 && bars>total) { bars=total ; lb->SetInt(bars) ; }
			if (total>0 && fb->GetInt()-1+bars>total) fb->SetInt(total-bars+1) ;
		}
		si->ApplyBarRegion() ;
		si->FindVariable(SIP_CLIPBARS)->SetInt(lb->GetInt()) ;   // (la celda dura lo que el loop)
		hastaVar_.SetInt(fb->GetInt()+lb->GetInt()-1,false) ;
		isDirty_=true ;
	}
	// trk2als: complex apagado: la caja WARP se lo salta (re-pitch <-> beats)
	if (!WarpStretch::Available() && current_ && current_->GetType()==IT_SAMPLE) {
		if (editedID==SIP_WARP) {
			Variable *wv=current_->FindVariable(SIP_WARP) ;
			if (wv->GetInt()==1 && editedBefore!=1) wv->SetInt(editedBefore<1?2:0) ;
		}
		if (editedID==SIP_S_WARP) {
			Variable *wv=current_->FindVariable(SIP_S_WARP) ;
			if (wv->GetInt()==SW_COMPLEX && editedBefore!=SW_COMPLEX) wv->SetInt(editedBefore<SW_COMPLEX?SW_BEATS:SW_REPITCH) ;
		}
	}
	// cambiar el warp muestra u oculta 'transpose'
	// ... y el loop mode (en pistas de tracker) muestra u oculta bars y bpm
	bool toManual=(sliceByBefore>=0 && sliceByBefore!=SSB_MANUAL && current_ && current_->GetType()==IT_SAMPLE &&
	     current_->FindVariable(SIP_S_SLICEBY)->GetInt()==SSB_MANUAL &&
	     current_->FindVariable(SIP_S_MODE)->GetInt()==SM_SLICE) ;
	if (editedID==SIP_S_MODE) isDirty_=true ;
	if (editedID==SIP_S_MODE && current_ && current_->GetType()==IT_SAMPLE &&
	    ((SampleInstrument *)current_)->GetSimpler(SIP_S_MODE)==SM_SYNTH) boxMode_=true ;   // el sinte: en sus cajas (su dibujo vendrá)   // (el número de rebanadas se ve en su caja)
	if ((editedID==SIP_WARP || editedID==SIP_LOOPMODE || editedID==SIP_S_MODE ||
	     editedID==SIP_S_LOOP || editedID==SIP_S_WARP || editedID==SIP_S_ETAB ||
	     editedID==SIP_S_SLICEBY) &&
	    current_->FindVariable(editedID)->GetInt()!=editedBefore) {
		lastFocusID_=editedID ;
		onInstrumentChange() ;
		isDirty_=true ;
	}
	if (toManual) { markTap_=false ; manualPending_=true ; isDirty_=true ; }   // al soltar A, a la onda

    Player *player=Player::GetInstance() ;
	// B Modifier

    if (mask & EPBM_B) {
        if (mask&EPBM_LEFT) warpToNext(-1) ;
		if (mask&EPBM_RIGHT) warpToNext(+1);
		if (mask&EPBM_DOWN) warpToNext(-16) ;
		if (mask&EPBM_UP) warpToNext(+16);
		if (mask&EPBM_A) { // Allow cut instrument
		   // trk2als: solo sobre el campo del sample (con cajas ya no existe: la
		   // primera caja de la página es un parámetro más, y B+A sobre ella
		   // vaciaba el instrumento entero)
		   bool onSample=!gridMode_ && GetFocus() && !GetFocus()->IsStatic() &&
		       ((UIIntVarField *)GetFocus())->GetVariableID()==SIP_SAMPLE ;
		   if (getInstrumentType()==IT_SAMPLE) {
                if (onSample) {
	               int i=viewData_->currentInstrument_ ;
	               InstrumentBank *bank=viewData_->project_->GetInstrumentBank() ;
	               I_Instrument *instr=bank->GetInstrument(i) ;
					instr->Purge() ;
//                   Variable *v=instr->FindVariable(SIP_SAMPLE) ;
//                   v->SetInt(-1) ;
                   isDirty_=true ;
                }
           }

		   // Check if on table
		   bool onTable=!GetFocus()->IsStatic() &&
		       ((UIIntVarField *)GetFocus())->GetVariableID()==SIP_TABLE ;
		   if (onTable) {
	            int i=viewData_->currentInstrument_ ;
	            InstrumentBank *bank=viewData_->project_->GetInstrumentBank() ;
	            I_Instrument *instr=bank->GetInstrument(i) ;
                Variable *v=instr->FindVariable(SIP_TABLE) ;
                v->SetInt(-1) ;
                isDirty_=true ;
		   } ;

		   // trk2als: B+A en cualquier otro campo lo regresa a su valor por defecto
		   if (!onSample && !onTable && !GetFocus()->IsStatic()) {
				// trk2als: si está automatizado, B+A quita la automatización
				// (al soltar A: con B + A sostenidos, el clic de una palanca borra
				// las curvas de esa palanca y la caja no se toca)
				baFieldPending_=true ;
				baStick_=false ;
				baDrawID_=0 ;
		   }
        }
        if (mask&EPBM_SELECT) {
            viewMode_=VM_CLONE ;
        } ;
    } else {

        // A modifier

        if (mask == EPBM_A) {
            FourCC varID = ((UIIntVarField *)GetFocus())->GetVariableID();
            if ((varID == SIP_TABLE) || (varID == MIP_TABLE) ||
                (varID == SIP_SAMPLE) || (varID == SIP_PRINTFX)) {
                viewMode_ = VM_NEW;
			}
        } else {

            // R Modifier

            if (mask & EPBM_R) {
                if ((mask & EPBM_LEFT) && fxMode_ && viewData_->fxFromMixer_) {   // trk2als: se vino de la mixer: de vuelta a ella
                    viewData_->fxFromMixer_=false ;
                    setFxMode(false) ;
                    ViewType vt=VT_MIXER ;
                    ViewEvent ve(VET_SWITCH_VIEW,&vt) ;
                    SetChanged() ;
                    NotifyObservers(&ve) ;
                    return ;
                }
                if ((mask & EPBM_LEFT) && fxMode_) { setFxMode(false) ; return ; }   // trk2als: de FX al instrumento
                if ((mask & EPBM_RIGHT) && !fxMode_ && (simplerView_ || audioMode_)) { setFxMode(true) ; return ; }   // trk2als: a FX
                if (mask & EPBM_LEFT) {
                    // trk2als: si vino de un loop de la song, regresa a la song
                    // (un loop de audio: a su vista de detalle, como el clip MIDI)
                    ViewType vt = (viewData_->instrumentFromSong_ && !audioMode_) ? VT_SONG : VT_CLIP;
                    viewData_->instrumentFromSong_ = false;
                    ViewEvent ve(VET_SWITCH_VIEW, &vt);
                    SetChanged();
                    NotifyObservers(&ve);
                }

                // trk2als: las tablas de LGPT ya no tienen puerta (R + abajo no hace nada)

                // if (mask&EPBM_RIGHT) {

                //	// Go to import sample

                //		ViewType vt=VT_IMPORT ;
                //		ViewEvent ve(VET_SWITCH_VIEW,&vt) ;
                //		SetChanged();
                //		NotifyObservers(&ve) ;
                //}

                if (mask & EPBM_START) {
                    player->OnStartButton(PM_PHRASE, viewData_->songX_, true,
                                          viewData_->chainRow_);
                }
            } else {
                // No modifier: como en la Session (trk2als)
                if (mask & EPBM_START) {
                    player->EditorStart(viewData_->songX_, viewData_->songY_ + viewData_->songOffset_);
                }
            }
        }
    }

    UIIntVarField *field = (UIIntVarField *)GetFocus();
    if (field) {
	   lastFocusID_=field->GetVariableID() ;
    }

} ;

/************************************************************
 trk2als: regresar el campo con el foco a su valor por defecto (B+A)
 ************************************************************/

void InstrumentView::resetFocusedField() {
	UIIntVarField *field=(UIIntVarField *)GetFocus() ;
	Variable &v=field->GetVariable() ;
	FourCC id=v.GetID() ;
	if (current_->GetType()==IT_SAMPLE) {
		SampleInstrument *si=(SampleInstrument *)current_ ;
		switch (id) {
			case SIP_LOOPBPM:       // el bpm se vuelve a detectar
				v.SetInt(si->DetectLoopBpm()) ;
				isDirty_=true ;
				return ;
			case SIP_LOOPBARS: {    // de 'from bar' hasta el final del sample
				float total=si->GetSampleBars() ;
				if (total>0) {
					v.SetInt(int(total+0.5f)-si->FindVariable(SIP_FROMBAR)->GetInt()+1) ;
					si->ApplyBarRegion() ;
					isDirty_=true ;
					return ;
				}
				break ;
			}
			case SIP_END:           // el final del sample, no 0
				v.SetInt(si->GetSampleSize()) ;
				isDirty_=true ;
				return ;
			default:
				break ;
		}
	}
	v.Reset() ;
	v.SetInt(v.GetInt()) ;          // Reset() no avisa; así se entera quien escucha
	if (current_->GetType()==IT_SAMPLE && (id==SIP_FROMBAR || id==SIP_LOOPBARS)) {
		((SampleInstrument *)current_)->ApplyBarRegion() ;
	}
	isDirty_=true ;
}

void InstrumentView::DrawView() {
	if (audioMode_ && current_ && current_->GetType()==IT_SAMPLE) {   // trk2als: HASTA, al día (la vista de detalle también lo mueve)
		SampleInstrument *si=(SampleInstrument *)current_ ;
		hastaVar_.SetInt(si->FindVariable(SIP_FROMBAR)->GetInt()+si->FindVariable(SIP_LOOPBARS)->GetInt()-1,false) ;
	}
	// trk2als: las palancas mueven el sinte que se ve aquí (y lo siguen
	// moviendo al salir, hasta que se vea otro instrumento)

	// trk2als: MOD: la caja CANTIDAD es la celda del destino que se ve; si
	// DESTINO cambió (en el dibujo o en las cajas), se rehacen las cajas para
	// que apunte a la celda nueva (las variables de MOD no avisan al cambiar)
	// trk2als: se cambió de motor a acid (o de acid a otro): sus cajas son otras
	if (isSynth() && gridMode_ && builtAcid_>=0 && current_) {
		int acidNow=((SampleInstrument *)current_)->GetSimpler(SIP_S_SENG)==PlaitsVoice::ACID ? 1 : 0 ;
		static bool rebuildingAcid=false ;
		if (acidNow!=builtAcid_ && !rebuildingAcid) {
			rebuildingAcid=true ;
			FourCC foc=focusID(*this) ;
			onInstrumentChange() ;
			IteratorPtr<UIField> it2(GetIterator()) ;
			for (it2->Begin();!it2->IsDone();it2->Next()) {
				UIField &f=it2->CurrentItem() ;
				if (!f.IsStatic() && ((UIIntVarField &)f).GetVariableID()==foc) { SetFocus(&f) ; break ; }
			}
			rebuildingAcid=false ;
		}
	}
	if (isSynth() && gridMode_ && pageCount_>0 && page_[1]<pageCount_ && !strcmp(pageName_[page_[1]],"MOD")) {
		SampleInstrument *si=(SampleInstrument *)current_ ;
		int k=modSrc_ ;
		FourCC want=SIP_M_DAMT(k,si->GetSimpler(SIP_M_DEST(k))) ;
		bool stale=false ;
		IteratorPtr<UIField> fit(GetIterator()) ;
		for (fit->Begin();!fit->IsDone();fit->Next()) {
			UIField &f=fit->CurrentItem() ;
			if (f.IsStatic()) continue ;
			FourCC id=((UIIntVarField &)f).GetVariableID() ;
			bool cell=false ;
			for (int d=1;d<MD_COUNT;d++) if (id==(FourCC)SIP_M_DAMT(k,d)) cell=true ;
			if (cell && id!=want) stale=true ;
		}
		static bool rebuilding=false ;
		if (stale && !rebuilding) {
			rebuilding=true ;
			FourCC foc=focusID(*this) ;
			for (int d=1;d<MD_COUNT;d++) if (foc==(FourCC)SIP_M_DAMT(k,d)) foc=want ;   // en CANTIDAD: la nueva
			onInstrumentChange() ;
			// (la caja donde se estaba, otra vez)
			IteratorPtr<UIField> it2(GetIterator()) ;
			for (it2->Begin();!it2->IsDone();it2->Next()) {
				UIField &f=it2->CurrentItem() ;
				if (!f.IsStatic() && ((UIIntVarField &)f).GetVariableID()==foc) { SetFocus(&f) ; break ; }
			}
			rebuilding=false ;
		}
	}

	Clear() ;
	ClearShapes() ; // trk2als
    View::EnableNotification();

    GUITextProperties props;
    GUIPoint pos = GetTitlePosition();

    // Draw title

    char title[20];
    SetColor(CD_NORMAL);
    sprintf(title, simplerView_ ? "Sampler %2.2X" : (audioMode_ ? "Clip %2.2X" : "Instrument %2.2X"),
            viewData_->currentInstrument_);
    if (!SupportsShapes()) DrawString(pos._x, pos._y, title, props);

    // Draw fields
    // trk2als: lo automatizado se ve con el valor que va sonando
    std::vector<Variable *> tmpVar ;
    std::vector<Variable *> stickVar ;   // trk2als: las que mueve una palanca (se ponen y se quitan en silencio)
    std::vector<int> stickOld ;
    std::vector<int> tmpOld ;
    autoShown_.clear() ;
    if (current_ && current_->GetType()==IT_SAMPLE && Player::GetInstance()->IsRunning()) {
        IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
        for (it->Begin();!it->IsDone();it->Next()) {
            UIField &f=it->CurrentItem() ;
            if (f.IsStatic()) continue ;
            Variable &v=((UIIntVarField &)f).GetVariable() ;
            int av ;
            if (!automatable(v.GetID()) || !autoGet(v.GetID(),av)) continue ;
            if (touching_ && v.GetID()==touchID_) continue ;   // lo que se está moviendo
            tmpVar.push_back(&v) ;
            tmpOld.push_back(v.GetInt()) ;
            v.SetInt(av) ;
            autoShown_.push_back(av) ;
        }
    }
    // trk2als: lo que mueve una palanca ("regresan"): la caja dice lo que suena
    // mientras se empuja (con su marca); al soltar, vuelve sola
    stickAnyShown_=false ;
    if (current_ && current_->GetType()==IT_SAMPLE && chanchoStickTarget==(void *)(SampleInstrument *)current_) {
        SampleInstrument *si=(SampleInstrument *)current_ ;
        IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
        for (it->Begin();!it->IsDone();it->Next()) {
            UIField &f=it->CurrentItem() ;
            if (f.IsStatic()) continue ;
            Variable &v=((UIIntVarField &)f).GetVariable() ;
            int sv ;
            if (!si->StickMoving(v.GetID(),sv)) continue ;
            // (sin avisarle a nadie, ni al ponerlo ni al quitarlo: cada aviso
            // reacomodaba el sinte, 15 a 30 veces por segundo, y tronaba)
            stickVar.push_back(&v) ;
            stickOld.push_back(v.GetInt()) ;
            v.SetInt(sv,false) ;
            stickAnyShown_=true ;
        }
    }
    if (gridMode_) {
        if (GetFocus()==0) SetFocus(T_SimpleList<UIField>::GetFirst()) ;
        drawGrid() ;
    } else FieldView::Redraw();
    for (size_t k=stickVar.size();k-->0;) stickVar[k]->SetInt(stickOld[k],false) ;   // (las de las palancas: en silencio)
    for (size_t k=tmpVar.size();k-->0;) tmpVar[k]->SetInt(tmpOld[k]) ;   // (al revés: si una lo tocó dos veces, queda el de verdad)
    recShown_=Player::GetInstance()->AutoRecState() ;
    if (tapPending_>=0) recShown_=0 ;   // precuenta para rebanar: no graba nada
    if (recShown_==1) recShown_=(System::GetInstance()->GetClock()/250)%2 ? 1 : 3 ;
    drawMap() ;

    // trk2als: cuánto se acelera o frena el loop para ir al tempo del proyecto
    if (current_ && current_->GetType()==IT_SAMPLE) {
        SampleInstrument *si=(SampleInstrument *)current_ ;
        int bpm=si->FindVariable(SIP_LOOPBPM)->GetInt() ;
        int bars=si->FindVariable(SIP_LOOPBARS)->GetInt() ;
        float secs=si->GetLoopSeconds() ;
        bool sync=bpmInfoPos_._x>=0 && (audioMode_ ||
                  si->FindVariable(SIP_LOOPMODE)->GetInt()==SILM_LOOPSYNC) ;
        if (sync && !gridMode_ && bpm>0 && secs>0 && bars>0) {
            int tempo=viewData_->project_->GetTempo() ;
            float ratio=secs/(bars*240.0f/tempo) ; // >1 = se acelera
            char info[32] ;
            if (audioMode_ && si->FindVariable(SIP_WARP)->GetInt()>=1) {
                sprintf(info,"%d>%d",bpm,tempo) ;   // complex: el tono no cambia
            } else {
                sprintf(info,"%d>%d %+.1fst",bpm,tempo,12.0f*log2f(ratio)) ;
            }
            SetColor(CD_HILITE1) ;
            DrawString(bpmInfoPos_._x,bpmInfoPos_._y,info,props) ;
            SetColor(CD_NORMAL) ;
        }
    }
    drawWaveform() ; // trk2als
    if (gridMode_ && drawEditing() && !kitMode_ && !audioMode_ && current_ && current_->GetType()==IT_SAMPLE) {
        const int X=8, Y=44, W=WF_BARS*8+16 ;
        int H=(oneRow()?282:186)+8 ;
        (void)X ; (void)Y ; (void)W ; (void)H ;   // (los puntitos: ahora lo dice la fila de pestañas)
    }
    if (mapState_) drawStickMapDialog() ;   // trk2als: mapear a una palanca
    if (kitRec_ || kitTrim_) drawKitTake() ;   // trk2als: grabando / recortando un one shot
} ;

/************************************************************
 trk2als: la rejilla de 8 cajas, en páginas (como las 8 perillas del
 MiniLab). Arriba las pestañas (L / R); cada caja dice solo dos cosas: el
 nombre y el valor (el número grande, su unidad al lado). Una rayita abajo
 dice cuánto va. El cursor: marco; moviéndolo (A apretada): en negativo
 ************************************************************/

void InstrumentView::drawArc(int cx,int cy,int r,float from,float to,GUIColor c,int th) {
	// sin primitiva de arco: puntitos cada ~4 px a lo largo del aro
	float len=(to-from)*3.14159f/180.0f*r ;
	int n=int(len/3.0f)+1 ;
	for (int i=0;i<=n;i++) {
		float a=(from+(to-from)*i/(n?n:1))*3.14159f/180.0f ;
		int x=cx+int(cosf(a)*r+0.5f), y=cy+int(sinf(a)*r+0.5f) ;
		FillRect(x-th/2,y-th/2,th,th,c,th/2) ;
	}
}

static const int GRID_TABS_Y0=250, GRID_Y0=284, GRID_W=150, GRID_H=92, GRID_GAP=4, GRID_X=8 ;
// trk2als: el Sampler enseña UNA fila de cajas (la del dibujo donde se está)
// y la onda crece: las pestañas y las cajas bajan
#define GRID_TABS_Y (oneRow()?346:GRID_TABS_Y0)
#define GRID_Y (oneRow()?380:GRID_Y0)

// trk2als: los avisos, abajo a la izquierda de la onda (escritos encima)
bool InstrumentView::NoticePos(int &x,int &y,int &maxChars) {
	if (!gridMode_) return false ;
	if (kitMode_) { x=316 ; y=40+294-24 ; maxChars=19 ; return true ; }   // la onda del pad
	int H=oneRow()?282:186 ;
	x=24 ; y=48+H-24 ; maxChars=36 ;
	return true ;
}

bool InstrumentView::oneRow() {
	return gridMode_ && (audioMode_ || simplerView_ || kitMode_) ;   // (el clip de audio también)
}

// la fila que se ve: en el dibujo, la de sus parámetros (la envolvente del
// filtro: su ADSR); en las cajas, la del cursor
int InstrumentView::shownRow() {
	if (!oneRow()) return -1 ;
	if (envEdit_) {
		IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
		for (it->Begin();!it->IsDone();it->Next()) {
			UIField &f=it->CurrentItem() ;
			if (!f.IsStatic() && ((UIIntVarField &)f).GetVariableID()==envID(envSel_==4?4:0)) return gridSlot(f)/4 ;
		}
		return 0 ;
	}
	if (waveEdit_ && !sfMode_ && !isSynth()) return waveRow_ ;   // (la onda de SAMPLER o la de AMP)
	if (fadeEdit_) return 1 ;
	if (drawEditing()) return 0 ;
	UIField *f=GetFocus() ;
	return (f && f->GetPosition()._y>=20)?gridSlot(*f)/4:0 ;
}


int InstrumentView::gridSlot(UIField &f) {
	GUIPoint p=f.GetPosition() ;
	int col=(p._x-1)/10 ;
	if (col<0) col=0 ;
	if (col>3) col=3 ;
	return col+((p._y>=29)?8:(p._y>=26)?4:0) ;
}

void InstrumentView::gridBox(int k,int &x,int &y,int &w,int &h) {
	w=GRID_W ;
	h=GRID_H ;
	x=GRID_X+(k%4)*(GRID_W+GRID_GAP) ;
	y=GRID_Y+(oneRow()?0:(k/4)*(GRID_H+GRID_GAP)) ;
}

// trk2als: pestañas fijas (una por pantalla: SINTE · AMP · FLTR · FLTR ENV ·
// MOD · XY · MÁS). Siempre las mismas y del mismo tamaño: no se recorren
bool InstrumentView::tabsFijas() {
	if (g_chanchoHost) return false ;   // (el plugin: después, como lo decida la consola)
	if (fxMode_) return false ;   // trk2als: en FX las pestañas son FX 1 · FX 2 (con las del Sampler, R no pasaba a FX 2)
	return gridMode_ && !kitMode_ && !audioMode_ && current_ && current_->GetType()==IT_SAMPLE ;
}

int InstrumentView::fixedTabs(int *pg,int *row,const char **nm) {
	int n=0 ;
	for (int i=0;i<pageCount_ && n<10;i++) {
		const char *p=pageName_[i] ;
		if (!strcmp(p,"SAMPLER")) {
			if (isSynth()) { pg[n]=i ; row[n]=0 ; nm[n++]="SINTE" ; pg[n]=i ; row[n]=1 ; nm[n++]="AMP" ; }
			else if (sfMode_) { pg[n]=i ; row[n]=0 ; nm[n++]="ZONAS" ; }
			else {   // trk2als: SAMPLER · AMP (INICIO, FIN, fades...) · ENV (classic)
				pg[n]=i ; row[n]=0 ; nm[n++]="SAMPLER" ;
				pg[n]=i ; row[n]=1 ; nm[n++]="AMP" ;
				if (current_ && ((SampleInstrument *)current_)->GetSimpler(SIP_S_MODE)==SM_CLASSIC) { pg[n]=i ; row[n]=2 ; nm[n++]="ENV" ; }
			}
		} else if (!strcmp(p,"FILTRO")) {
			pg[n]=i ; row[n]=0 ; nm[n++]="FLTR" ;
			pg[n]=i ; row[n]=1 ; nm[n++]="FLTR ENV" ;
		} else if (!strcmp(p,"PALANCAS")) { pg[n]=i ; row[n]=0 ; nm[n++]="XY" ; }
		else { pg[n]=i ; row[n]=0 ; nm[n++]=p ; }   // (AMP, MOD, MÁS)
	}
	return n ;
}

int InstrumentView::fixedTabNow(const int *pg,const int *row,int n) {
	int r=shownRow() ;
	if (r<0) r=0 ;
	if (filtEdit_ || synthEdit_ || outEdit_ || modEdit_ || palEdit_ || zoneEdit_) r=0 ;
	if (waveEdit_) r=waveRow_ ;   // (la onda: de SAMPLER o de AMP, según de dónde se entró)
	if (fadeEdit_) r=1 ;
	if (envEdit_ && !envFilter_ && !isSynth() && sfMode_) r=0 ;   // (multicapa: AMP es su página)
	int best=-1 ;
	for (int k=0;k<n;k++)
		if (pg[k]==page_[1] && row[k]<=r) best=k ;
	return best ;
}

void InstrumentView::turnPage(int dir) {
	int kind=(audioMode_ && !fxMode_)?0:1 ;   // (FX 1 · FX 2 siempre van en page_[1])
	int slot=(GetFocus() && GetFocus()->GetPosition()._y>=20)?gridSlot(*GetFocus()):0 ;
	if (tabsFijas()) {   // de pestaña en pestaña (AMP y FLTR ENV son filas de su página)
		int tp[10], tr[10] ;
		const char *tn[10] ;
		int n=fixedTabs(tp,tr,tn) ;
		int cur=fixedTabNow(tp,tr,n) ;
		if (n>0 && cur>=0) {
			int t=(cur+dir+n)%n ;
			int col=slot%4 ;
			if (tp[t]!=page_[kind]) { page_[kind]=tp[t] ; lastFocusID_=0 ; onInstrumentChange() ; }
			UIField *best=0, *rowFirst=0 ;
			IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
			for (it->Begin();!it->IsDone();it->Next()) {
				UIField &f=it->CurrentItem() ;
				if (f.IsStatic() || f.GetPosition()._y<20) continue ;
				int s=gridSlot(f) ;
				if (s/4!=tr[t]) continue ;
				if (!rowFirst || s<gridSlot(*rowFirst)) rowFirst=&f ;
				if (s%4==col) best=&f ;
			}
			if (!best) best=rowFirst ;
			if (best) { ClearFocus() ; SetFocus(best) ; lastFocusID_=((UIIntVarField *)best)->GetVariableID() ; }
			isDirty_=true ;
			return ;
		}
	}
	page_[kind]=(page_[kind]+dir+pageCount_)%pageCount_ ;
	lastFocusID_=0 ;
	onInstrumentChange() ;
	// el cursor se queda en la misma caja (si en esta página hay algo ahí)
	UIField *best=0 ;
	IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
	for (it->Begin();!it->IsDone();it->Next()) {
		UIField &f=it->CurrentItem() ;
		if (f.IsStatic()) continue ;
		if (kitMode_) {   // kit: PAD y FILTRO, en los pads (o sus cajas si están abiertas); KIT, sus cajas
			bool pads=(f.GetPosition()._y<20) ;
			bool wantPads=(page_[kind]<2 && !padEdit_) ;
			if (pads!=wantPads) continue ;
			if (pads) { best=&f ; break ; }
		}
		if (!best) best=&f ;
		if (gridSlot(f)==slot) { best=&f ; break ; }
	}
	if (best) { ClearFocus() ; SetFocus(best) ; }
	UIField *f=GetFocus() ;
	if (f && !f->IsStatic()) lastFocusID_=((UIIntVarField *)f)->GetVariableID() ;
	isDirty_=true ;
}

// trk2als: MOD: ¿de qué fuente es esta variable? (-1: de ninguna)
static int modSrcOf(FourCC id) {
	for (int k=0;k<MOD_SOURCES;k++) {
		if (id==(FourCC)SIP_M_SHAPE(k) || id==(FourCC)SIP_M_RATE(k) || id==(FourCC)SIP_M_DEST(k) || id==(FourCC)SIP_M_AMT(k)) return k ;
		for (int d=1;d<MD_COUNT;d++) if (id==(FourCC)SIP_M_DAMT(k,d)) return k ;
	}
	return -1 ;
}

void InstrumentView::drawGrid() {
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL) ;
	GUIColor card=bg, dim=Mix(bg,fg,50) ;   // sin cajita: del color del fondo
	bool aHeld=(View::physMask_&EPBM_A)!=0 ;
	UIField *focus=GetFocus() ;
	// dibujando: el cursor sobre una bandera enciende su caja (INICIO / FIN)
	FourCC flagID=0 ;
	if (waveEdit_ && current_ && current_->GetType()==IT_SAMPLE) {
		int ra,rb ;
		if (((SampleInstrument *)current_)->SimplerRegion(ra,rb)) {
			int c=markVar_.GetInt() ;
			SampleInstrument *fsi=(SampleInstrument *)current_ ;
			(void)ra ; (void)rb ;
			if (!canMark()) flagID=(waveStop_==0)?SIP_S_START:(waveStop_==3)?(FourCC)SIP_S_END:0 ;
			else if (waveFlag_==1 || c==fsi->RegionPoint(true)) flagID=SIP_S_START ;
			else if (waveFlag_==2 || c==fsi->RegionPoint(false)) flagID=SIP_S_END ;
		}
	}

	// las pestañas
	int kind=(audioMode_ && !fxMode_)?0:1 ;   // (FX 1 · FX 2 siempre van en page_[1])
	int tx=10 ;
	// trk2als: dibujando, en vez de las pestañas (que brincaban de lado al
	// bajar): el dibujo de ahora en su globo, y a los lados a dónde llevan ↑ y ↓
	int colPg[10], colKd[10], colCur=-1, colN=0 ;
	if (kind==1 && tabsFijas()) {
		// trk2als: las pestañas fijas: una por pantalla, siempre las mismas y del
		// mismo tamaño; solo se enciende la de ahora (la puntita: arriba el
		// dibujo, abajo las cajas)
		int tp[10], tr[10] ;
		const char *tn[10] ;
		int n=fixedTabs(tp,tr,tn) ;
		int cur=fixedTabNow(tp,tr,n) ;
		bool up=drawEditing() ;
		int x=10 ;
		for (int k=0;k<n;k++) {
			int nl=0 ;
			for (const char *q=tn[k];*q;q++) if ((*q&0xC0)!=0x80) nl++ ;
			int w=16*nl+12 ;
			if (k==cur) {
				FillRect(x,GRID_TABS_Y,w,28,fg,14) ;
				DrawText(x+6,GRID_TABS_Y+6,tn[k],bg,1) ;
				int px=x+w/2 ;
				for (int q=0;q<8;q++) {
					int tw=2*q+2 ;
					if (up) FillRect(px-tw/2,GRID_TABS_Y-8+q,tw,1,fg) ;
					else FillRect(px-tw/2,GRID_TABS_Y+28+(7-q),tw,1,fg) ;
				}
			} else DrawText(x+6,GRID_TABS_Y+6,tn[k],up?Mix(bg,fg,18):dim,1) ;
			x+=w+4 ;
		}
		if (!up && n>1 && x<=640-10-16*3-4) DrawText(640-10-16*3,GRID_TABS_Y+6,"L·R",dim,1) ;   // (si cabe)
		colN=-1 ;   // (ya están: ni el globo ni las de antes)
	}
	if (colN==0 && drawEditing() && kind==1 && !kitMode_) colN=drawColumn(colPg,colKd,colCur) ;
	if (colN>1 && colCur>=0) {
		std::string nm[10] ;
		for (int k=0;k<colN;k++) {
			const char *pn=pageName_[colPg[k]] ;
			if (colKd[k]==2) nm[k]="SINTE" ;
			else if (colKd[k]==3) nm[k]=isAcidSynth()?"303":"ENV VOLUMEN" ;
			else if (colKd[k]==4) nm[k]="MÁS" ;
			else if (colKd[k]==5) nm[k]="MOD" ;
			else if (colKd[k]==6) nm[k]="PALANCAS" ;
			else if (colKd[k]==1) nm[k]="FILTRO" ;
			else if (!strcmp(pn,"FILTRO")) nm[k]="ENV FILTRO" ;
			else if (sfMode_ && !strcmp(pn,"SAMPLER")) nm[k]="ZONAS" ;
			else if (!strcmp(pn,"AMP")) nm[k]="ENV VOLUMEN" ;
			else nm[k]=pn ;
		}
		// solo el de ahora, en su globo; a su lado ▲ y ▼ (encendidas si hay
		// a dónde ir), como un menú que corre hacia arriba y hacia abajo
		// (las flechas a la izquierda, siempre en el mismo lugar: si iban
		// después del globo, se movían con lo largo del nombre)
		GUIColor off=Mix(bg,fg,18) ;
		int ax=18 ;
		GUIColor cu=(colCur>0 && !g_chanchoHost)?fg:off, cd=(colCur<colN-1 && !g_chanchoHost)?fg:off ;
		for (int q=0;q<9;q++) { int tw=2*q+1 ; FillRect(ax-tw/2,GRID_TABS_Y+1+q,tw,1,cu) ; }        // ▲
		for (int q=0;q<9;q++) { int tw=2*q+1 ; FillRect(ax-tw/2,GRID_TABS_Y+26-q,tw,1,cd) ; }       // ▼
		int x=36 ;
		int nl=0 ;
		for (const char *q=nm[colCur].c_str();*q;q++) if ((*q&0xC0)!=0x80) nl++ ;
		int w=16*nl+24 ;
		FillRect(x,GRID_TABS_Y,w,28,fg,14) ;
		DrawText(x+12,GRID_TABS_Y+6,nm[colCur].c_str(),bg,1) ;
		for (int q=0;q<8;q++) { int tw=2*q+2 ; FillRect(x+w/2-tw/2,GRID_TABS_Y-8+q,tw,1,fg) ; }   // la puntita: hacia el dibujo
	}
	for (int i=0;i<pageCount_ && colN>=0 && !(colN>1 && colCur>=0);i++) {
		// (multicapa: su primera pestaña son las zonas)
		const char *pname=(sfMode_ && kind==1 && !strcmp(pageName_[i],"SAMPLER"))?"ZONAS":pageName_[i] ;
		if (kind==1 && isSynth() && !strcmp(pageName_[i],"SAMPLER")) pname="SINTE" ;
		if (kind==1 && !strcmp(pageName_[i],"AMP")) pname="ENV VOLUMEN" ;   // (multicapa: como en su dibujo)
		// la página de ahora se llama como la fila que se ve: los mismos
		// nombres que en el dibujo (SINTE / VOLUMEN, FILTRO / ENV FILTRO)
		if (kind==1 && i==page_[kind] && shownRow()==1) {
			if (isSynth() && !strcmp(pageName_[i],"SAMPLER")) pname="ENV VOLUMEN" ;
			else if (!strcmp(pageName_[i],"FILTRO")) pname="ENV FILTRO" ;
		}
		int nl=0 ;
		for (const char *q=pname;*q;q++) if ((*q&0xC0)!=0x80) nl++ ;
		int w=16*nl+24 ;
		// (en el dibujo: la pestaña donde se está sigue encendida; las otras, apagadas)
		if (drawEditing() && i!=page_[kind]) DrawText(tx+12,GRID_TABS_Y+6,pname,Mix(bg,fg,18),1) ;
		else if (i==page_[kind]) {
			FillRect(tx,GRID_TABS_Y,w,28,fg,14) ;
			DrawText(tx+12,GRID_TABS_Y+6,pname,bg,1) ;
			// la puntita del globo: hacia dónde va lo que se mueve. Arriba, el
			// dibujo (o los pads del kit); abajo, las cajas
			bool up=drawEditing() ;
			if (kitMode_) {
				UIField *kf=GetFocus() ;
				up=kf && !kf->IsStatic() && ((UIIntVarField *)kf)->GetVariableID()==IV_PADSEL ;
			}
			int px=tx+w/2 ;
			for (int q=0;q<8;q++) {
				int tw=2*q+2 ;
				if (up) FillRect(px-tw/2,GRID_TABS_Y-8+q,tw,1,fg) ;
				else FillRect(px-tw/2,GRID_TABS_Y+28+(7-q),tw,1,fg) ;
			}
		} else DrawText(tx+12,GRID_TABS_Y+6,pname,dim,1) ;
		tx+=w+8 ;
	}
	if (pageCount_>1 && !drawEditing() && colN>=0) DrawText(640-10-16*3,GRID_TABS_Y+6,"L·R",dim,1) ;
	// la bandera donde se está: su valor aquí (su caja queda en la fila de abajito)
	if (oneRow() && waveEdit_ && flagID && !tabsFijas()) {
		char fn[24] ;
		snprintf(fn,sizeof(fn),"%s %d%%",flagID==SIP_S_START?"INICIO":"FIN",current_->FindVariable(flagID)->GetInt()) ;
		DrawText(640-10-14-12-16*int(strlen(fn)),GRID_TABS_Y+6,fn,fg,1) ;
	}
	bool used[12]={false,false,false,false,false,false,false,false,false,false,false,false} ;
	int row=shownRow() ;
	bool rows[3]={false,false,false} ;
	IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
	for (it->Begin();!it->IsDone();it->Next()) {
		UIField &f=it->CurrentItem() ;
		if (f.GetPosition()._y<20) continue ;   // (los pads del kit: los dibuja drawKit)
		int k=gridSlot(f) ;
		rows[k/4]=true ;
		if (row>=0 && k/4!=row) continue ;   // una fila a la vez
		used[k]=true ;
		int cx,cy,cw,ch ;
		gridBox(k,cx,cy,cw,ch) ;
		char text[96] ;
		if (f.IsStatic()) snprintf(text,sizeof(text),"%s",((UIStaticField &)f).Text()) ;
		else ((UIIntVarField &)f).Text(text,sizeof(text)) ;
		std::string all(text), name, value ;
		size_t c=all.find(": ") ;
		if (c==std::string::npos) { name=all ; value="" ; }
		else { name=all.substr(0,c) ; value=all.substr(c+2) ; }
		// los que se dibujan a su manera
		if (!f.IsStatic()) {
			UIIntVarField &vf=(UIIntVarField &)f ;
			FourCC id=vf.GetVariableID() ;
			int iv=vf.GetVariable().GetInt() ;
			char b[24] ;
			int fs=0, fp=0 ;
			if (fxTypeId(id,fs)) value=InsertFx::TypeName(iv) ;
			else if (fxParId(id,fs,fp)) {
				InsertFx::ParamText(Mixer::GetInstance()->GetFxType(fxChain(),fs),fp,iv,b,sizeof(b)) ;
				value=b ;
			} else
			if (id==(FourCC)PAL_EJE || id==(FourCC)PAL_LO || id==(FourCC)PAL_HI || id==(FourCC)PAL_INV) {
				// trk2als: PALANCAS: en su idioma
				static const char *an[4]={"izq X","izq Y","der X","der Y"} ;
				const SampleInstrument::StickMap *mp ;
				int nm=((SampleInstrument *)current_)->StickMaps(mp) ;
				if (id==(FourCC)PAL_EJE) value=an[iv&3] ;
				else if (id==(FourCC)PAL_INV) value=iv?"sí":"no" ;
				else if (palRow_>=0 && palRow_<nm) value=stickParamValue((SampleInstrument *)current_,mp[palRow_].id,iv) ;
			} else if ((id==SIP_S_SHARM || id==SIP_S_STIMB || id==SIP_S_SMORPH) && isSynth()) {
				// el sinte: cada motor nombra sus macros a su manera
				int eng=current_->FindVariable(SIP_S_SENG)->GetInt() ;
				name=PlaitsVoice::MacroName(eng,id==SIP_S_SHARM?0:id==SIP_S_STIMB?1:2) ;
				if (id==SIP_S_SHARM && (eng==0 || eng==10 || eng==11)) {   // analogo, cuerdas, chip: desafinación en cents
					snprintf(b,sizeof(b),"%dct",(iv+1)/2) ;
					value=b ;
				}
				if (id==SIP_S_SMORPH && eng==11) value=PlaitsVoice::ChipShapeName(iv) ;   // chip: la forma por su nombre
			} else if (isSynth() && modSrcOf(id)>=0) {
				// trk2als: MOD: por su nombre
				int k=modSrcOf(id) ;
				if (id==(FourCC)SIP_M_SHAPE(k)) {
					if (k<2) value=SampleInstrument::ModShapeName(iv) ;
					else { snprintf(b,sizeof(b),"%dms",SampleInstrument::ModEnvMs(iv)) ; value=b ; }
				} else if (id==(FourCC)SIP_M_RATE(k)) {
					if (k<2) value=SampleInstrument::ModRateName(iv) ;
					else { snprintf(b,sizeof(b),"%dms",SampleInstrument::ModEnvMs(iv)) ; value=b ; }
				} else if (id==(FourCC)SIP_M_DEST(k)) value=modDestName(iv) ;
				else { snprintf(b,sizeof(b),"%+d",iv) ; value=b ; }   // cuánto (la celda)
			} else if (id==SIP_S_SDET) {   // dx: en cents
				snprintf(b,sizeof(b),"%dct",(iv+1)/2) ;
				value=b ;
			} else if (id==SIP_S_FHZ) {
				name="FREQ" ;
				if (iv>=10000) snprintf(b,sizeof(b),"%dkHz",(iv+500)/1000) ;
				else if (iv>=1000) snprintf(b,sizeof(b),"%d.%dkHz",iv/1000,(iv%1000)/100) ;
				else snprintf(b,sizeof(b),"%dHz",iv) ;
				value=b ;
			} else if (id==SIP_S_SLICEBY) {
				name="SLICES" ;
				if (iv==SSB_MANUAL) value="manual" ;
				else { snprintf(b,sizeof(b),"%d",current_->FindVariable(SIP_S_SLICES)->GetInt()) ; value=b ; }
			} else if (id==SIP_S_MODE && iv==SM_SLICE) {   // cómo se rebana (A + ↑ ↓)
				if (UIModeField::fresh_==current_->FindVariable(SIP_S_MODE)) value="slice" ;   // recién llegado: aún no se elige
				else if (current_->FindVariable(SIP_S_SLICEBY)->GetInt()==SSB_MANUAL) value="manual" ;   // (slice, a mano: no cabe más)
				else { snprintf(b,sizeof(b),"slice %d",current_->FindVariable(SIP_S_SLICES)->GetInt()) ; value=b ; }
			} else if (id==SIP_S_SENG) value=PlaitsVoice::EngineName(iv) ;
			else if ((id==SIP_S_PAN || id==IV_PADPAN) && iv==0) value="C" ;
			else if (id==IV_PADDEC && iv==0) value="todo" ;
			else if (id==IV_PADCHK && iv==0) value="--" ;
			else if (id==IV_PADDUCK) value=iv?"sí":"no" ;
			else if (id==SIP_S_GLIDE && current_->FindVariable(SIP_S_POLY)->GetInt()>1) value="--" ;   // el glide es del mono
			else if (id==SIP_S_GLIDE && iv==0) value="off" ;
			// un segundo o más: en segundos, así el número cabe grande
			if (value.size()>2 && value.compare(value.size()-2,2,"ms")==0) {
				int ms=atoi(value.c_str()) ;
				if (ms>=1000) {
					snprintf(b,sizeof(b),"%d.%ds",ms/1000,(ms%1000)/100) ;
					value=b ;
				}
			}
		}
		bool flagBox=flagID && !f.IsStatic() && ((UIIntVarField &)f).GetVariableID()==flagID ;
		if (fadeEdit_) flagBox=!f.IsStatic() && ((UIIntVarField &)f).GetVariableID()==(FourCC)(fadeSel_?SIP_S_FOUT:SIP_S_FIN) ;
		if (envEdit_) flagBox=!f.IsStatic() && ((UIIntVarField &)f).GetVariableID()==envID(envSel_) ;
		if (filtEdit_) flagBox=!f.IsStatic() && ((UIIntVarField &)f).GetVariableID()==filtBox_ ;
		if (synthEdit_) flagBox=!f.IsStatic() && ((UIIntVarField &)f).GetVariableID()==synthBox_ ;
		if (outEdit_) flagBox=!f.IsStatic() && ((UIIntVarField &)f).GetVariableID()==outBox_ ;
		if (modEdit_) flagBox=!f.IsStatic() && ((UIIntVarField &)f).GetVariableID()==modBox_ ;
		if (palEdit_) flagBox=!f.IsStatic() && ((UIIntVarField &)f).GetVariableID()==palBox_ ;
		bool here=drawEditing()?flagBox:(&f==focus) ;
		if (g_chanchoHost) here=false ;   // (el cursor es el del plugin)
		bool moving=here && aHeld && !f.IsStatic() ;
		GUIColor box=moving?fg:card, ink=moving?bg:fg, soft=Mix(box,ink,55) ;
		bool off=false ;
		if (drawEditing()) {   // en el dibujo: solo lo que ahí se mueve sigue vivo
			FourCC bid=f.IsStatic()?0:((UIIntVarField &)f).GetVariableID() ;
			if (zoneEdit_) off=true ;
			else if (waveEdit_) off=(bid!=SIP_S_START && bid!=SIP_S_END) ;
			else if (fadeEdit_) off=(bid!=SIP_S_FIN && bid!=SIP_S_FOUT) ;
			else if (filtEdit_) off=!(bid==SIP_S_FTYPE || bid==SIP_S_FHZ || bid==SIP_S_FQ) ;
			else if (synthEdit_) off=!(bid==SIP_S_SENG || bid==SIP_S_SHARM || bid==SIP_S_STIMB || bid==SIP_S_SMORPH || bid==SIP_S_SDET) ;
			else if (outEdit_) off=!(bid==SIP_S_VOL || bid==SIP_S_PAN || bid==SIP_S_TRANSP || bid==SIP_S_POLY) ;
			else if (modEdit_) off=false ;   // (las cuatro de la fuente se mueven ahí)
			else if (palEdit_) off=false ;   // (las cuatro del renglón se mueven ahí)
			else off=!(bid==envID(0) || bid==envID(1) || bid==envID(2) || bid==envID(3) || (bid==SIP_S_SCOLOR && envID(4)==SIP_S_SCOLOR)) ;
			if (off) { ink=Mix(bg,fg,45) ; soft=Mix(bg,fg,32) ; }   // se leen, pero en gris (como las del kit)
		}
		// kit, pestaña PAD sin desbloquear (Select): se leen, pero en gris
		// (las que tienen atajo se mueven desde la rejilla: se ven vivas)
		if (kitMode_ && page_[1]==0 && !padEdit_ && !moving
		    && (f.IsStatic() || !boxGesture(((UIIntVarField &)f).GetVariableID()))) { ink=Mix(bg,fg,45) ; soft=Mix(bg,fg,32) ; }
		if (moving) FillRect(cx,cy,cw,ch,box,7) ;
		if (here && !moving) FrameRect(cx,cy,cw,ch,fg,7,3) ;
		DrawText(cx+12,cy+10,name.c_str(),soft,1) ;
		if (value.empty()) continue ;
		// el número (con signo y punto) grande; lo que sigue, su unidad
		size_t n=0 ;
		while (n<value.size() && (isdigit((unsigned char)value[n]) || value[n]=='+' || value[n]=='-' || value[n]=='.')) n++ ;
		bool number=false ;   // al menos un dígito ('--' es palabra)
		for (size_t q=0;q<n;q++) if (isdigit((unsigned char)value[q])) number=true ;
		GUIColor vc=f.IsStatic()?soft:ink ;
		if (number) {
			std::string num=value.substr(0,n), unit=value.substr(n) ;
			if (24*int(num.size())+16*int(unit.size())+20>cw) {   // (la letra de 32 avanza 24)   // no cabe: todo a 16
				DrawText(cx+12,cy+42,value.c_str(),vc,1) ;
			} else {
				DrawText(cx+12,cy+32,num.c_str(),vc,2) ;
				if (!unit.empty()) DrawText(cx+16+24*int(num.size()),cy+48,unit.c_str(),vc,1) ;
			}
		} else if (24*int(value.size())+24<=cw) {   // palabra corta (sí, no, LP, C, --): grande
			DrawText(cx+12,cy+32,value.c_str(),vc,2) ;
		} else {
			DrawText(cx+12,cy+42,value.c_str(),vc,1) ;
		}
		if (!f.IsStatic() && ((UIIntVarField &)f).GetVariableID()==SIP_S_POLY && oneRow() && !sfMode_
		    && ((UIIntVarField &)f).GetVariable().GetInt()==1) {   // mono: ahí mismo su glide (A + ↑ ↓)
			int g=current_->FindVariable(SIP_S_GLIDE)->GetInt() ;
			char gb[16] ;
			if (g<=0) snprintf(gb,sizeof(gb),"off") ;
			else if (g>=1000) snprintf(gb,sizeof(gb),"%d.%ds",g/1000,(g%1000)/100) ;
			else snprintf(gb,sizeof(gb),"%dms",g) ;
			DrawText(cx+48,cy+30,"glide",soft,1) ;
			DrawText(cx+48,cy+48,gb,vc,1) ;
		}
		if (!f.IsStatic() && ((UIIntVarField &)f).GetVariableID()==SIP_S_FTYPE) {
			// su forma, al lado: LP (plano y cae), BP (loma), HP (sube y plano)
			int ft=((UIIntVarField &)f).GetVariable().GetInt() ;
			const int ix=cx+74, iy=cy+34, iw=60, ih=26 ;
			for (int k=0;k<=iw;k+=2) {
				float t=float(k)/iw, yv ;
				if (ft==0) yv=(t<0.55f)?1.0f:1.0f-(t-0.55f)/0.45f ;
				else if (ft==2) yv=(t>0.45f)?1.0f:t/0.45f ;
				else yv=(t<0.5f)?t/0.5f:1.0f-(t-0.5f)/0.5f ;
				FillRect(ix+k,iy+int((1.0f-yv)*(ih-4)),4,4,vc,2) ;
			}
		}
		// trk2als: el atajo de esta caja (abajo a la derecha); la rayita se acorta
		int gw=0 ;
		if (!f.IsStatic() && (drawEditing() || (kitMode_ && gridMode_ && padGridFocus()))) {   // trk2als: (el kit: con la cruz en los pads)
			const char *g=boxGesture(((UIIntVarField &)f).GetVariableID()) ;
			if (g) gw=drawGesture(cx+cw-10,cy+ch-10,g,g_chanchoHost?Mix(bg,fg,16):off?Mix(bg,fg,28):(flagBox?ink:Mix(box,ink,55)),box)+8 ;
		}
		if (hostBoxes_) {
			HostBox hb ;
			hb.x=cx ; hb.y=cy ; hb.w=cw ; hb.h=ch ;
			hb.id=f.IsStatic()?0:((UIIntVarField &)f).GetVariableID() ;
			hb.name=name ; hb.bx=cx+12 ; hb.by=cy+ch-12 ; hb.bw=cw-24-gw ; hb.fr=-1 ;
			hb.min=f.IsStatic()?0:((UIIntVarField &)f).Min() ; hb.max=f.IsStatic()?0:((UIIntVarField &)f).Max() ;
			hb.val=f.IsStatic()?0:((UIIntVarField &)f).GetVariable().GetInt() ;
			hb.step=f.IsStatic()?1:((UIIntVarField &)f).GetStep() ; hb.log=!f.IsStatic() && ((UIIntVarField &)f).IsLog() ;
			if (!f.IsStatic() && number) {
				UIIntVarField &vf=(UIIntVarField &)f ;
				if (vf.GetVariable().GetType()==Variable::INT && vf.Max()>vf.Min()) {
					float fr=float(vf.GetVariable().GetInt()-vf.Min())/float(vf.Max()-vf.Min()) ;
					if (vf.GetVariableID()==SIP_S_FHZ) fr=logf(float(vf.GetVariable().GetInt())/vf.Min())/logf(float(vf.Max())/vf.Min()) ;
					hb.fr=fr<0?0:fr>1?1:fr ;
				}
			}
			hostBoxes_->push_back(hb) ;
		}
		// la rayita: cuánto va (solo los números con rango)
		if (!f.IsStatic() && number) {
			UIIntVarField &vf=(UIIntVarField &)f ;
			if (vf.GetVariable().GetType()==Variable::INT && vf.Max()>vf.Min()) {
				float fr=float(vf.GetVariable().GetInt()-vf.Min())/float(vf.Max()-vf.Min()) ;
				if (vf.GetVariableID()==SIP_S_FHZ)   // la frecuencia, en octavas
					fr=logf(float(vf.GetVariable().GetInt())/vf.Min())/logf(float(vf.Max())/vf.Min()) ;
				if (fr<0) fr=0 ;
				if (fr>1) fr=1 ;
				int bx=cx+12, bw=cw-24-gw, by=cy+ch-12 ;
				FillRect(bx,by,bw,5,off?Mix(bg,fg,8):Mix(box,ink,20),2) ;
				if (fr>0) FillRect(bx,by,int(bw*fr)<5?5:int(bw*fr),5,ink,2) ;
				// trk2als: MOD: si una fuente la mueve, hasta dónde (una rayita
				// abajo) en las de 0..100
				int mamt=0, msrc=0 ;
				FourCC mid=vf.GetVariableID() ;
				if (modTag(mid,mamt,msrc) && (mid==SIP_S_SHARM || mid==SIP_S_STIMB || mid==SIP_S_SMORPH || mid==SIP_S_FQ)) {
					float lo=fr, hi=fr, a=mamt/100.0f ;
					if (msrc<2) { lo=fr-(a<0?-a:a) ; hi=fr+(a<0?-a:a) ; }
					else if (a>0) hi=fr+a ; else lo=fr+a ;
					if (lo<0) lo=0 ;
					if (hi>1) hi=1 ;
					if (hi>lo && !g_chanchoHost) FillRect(bx+int(bw*lo),by+6,int(bw*(hi-lo))<3?3:int(bw*(hi-lo)),2,modInk(msrc,bg),1) ;   // (en el plugin: las rayitas de todas, las dibuja él)
				}
			}
		}
		// trk2als: MOD: la etiquetita de la fuente que la mueve (lfo1, env2, vel)
		if (!f.IsStatic() && isSynth()) {
			int mamt=0, msrc=0 ;
			const char *tg=modTag(((UIIntVarField &)f).GetVariableID(),mamt,msrc) ;
			if (tg && !g_chanchoHost) {
				int tw=8*int(strlen(tg))+10 ;
				// junto al nombre si cabe; si no (MATERIAL, FEEDBACK...), a la
				// derecha del número, para no encimarse
				int ty=cy+9 ;
				if (cx+12+16*TextLen(name)+6>cx+cw-tw-8) ty=cy+38 ;
				FillRect(cx+cw-tw-8,ty,tw,16,off?Mix(bg,fg,30):modInk(msrc,bg),8) ;
				DrawText(cx+cw-tw-3,ty+2,tg,box,0) ;
			}
		}
	}
	(void)used ;
	// hay otra fila abajito (o arriba): dos rayitas, encendida la que se ve
	// (dibujando no: ahí ↑ ↓ cambian de dibujo, y eso lo dicen los puntitos
	// del panel; las rayitas hacían creer que movían de fila)
	if (row>=0 && rows[0] && rows[1] && !drawEditing() && !tabsFijas()) {
		int ix=640-10-16*3-26 ;
		int nr=rows[2]?3:2 ;
		for (int r=0;r<nr;r++)
			FillRect(ix,GRID_TABS_Y+(nr==3?4:7)+r*(nr==3?8:9),14,5,(r==row)?fg:Mix(bg,fg,30),2) ;
	}
}

// trk2als: la cruz está en la rejilla de pads del kit
bool InstrumentView::padGridFocus() {
	UIField *f=GetFocus() ;
	return f && !f->IsStatic() && ((UIIntVarField *)f)->GetVariableID()==IV_PADSEL ;
}

// trk2als: qué gesto mueve esta caja en el dibujo donde se está (0: ninguno)
const char *InstrumentView::boxGesture(FourCC id) {
	const char *h=Config::GetInstance()->GetValue("ATAJOS") ;
	if (h && !strcasecmp(h,"NO")) return 0 ;
	if (kitMode_ && gridMode_) {   // trk2als: el kit: lo que se mueve desde la rejilla de pads
		if (id==IV_PADGAIN) return "A^v" ;
		if (id==IV_PADDEC) return "A<>" ;
		if (id==IV_PADST) return "L<>" ;
		if (id==IV_PADDUCK) return "X" ;
		return 0 ;
	}
	if (filtEdit_) {
		if (id==SIP_S_FTYPE) return "LR" ;
		if (id==SIP_S_FHZ) return "<>" ;
		if (id==SIP_S_FQ) return "A^v" ;
		return 0 ;
	}
	if (outEdit_) {   // el sinte, MÁS: cómo sale
		if (id==SIP_S_VOL) return "<>" ;
		if (id==SIP_S_PAN) return "A<>" ;
		if (id==SIP_S_TRANSP) return "A^v" ;
		if (id==SIP_S_POLY) return "LR" ;
		return 0 ;
	}
	if (palEdit_) {   // PALANCAS: ← → hasta, A + ← → desde, A + ↑ ↓ el eje, X + ← → invierte
		if (id==(FourCC)PAL_HI) return "<>" ;
		if (id==(FourCC)PAL_LO) return "A<>" ;
		if (id==(FourCC)PAL_EJE) return "A^v" ;
		if (id==(FourCC)PAL_INV) return "X<>" ;
		return 0 ;
	}
	if (modEdit_) {   // MOD: X la forma, A + ← → el ritmo, A + ↑ ↓ el destino, ← → cuánto
		int k=modSrc_ ;
		if (id==(FourCC)SIP_M_SHAPE(k)) return "X<>" ;
		if (id==(FourCC)SIP_M_RATE(k)) return "A<>" ;
		if (id==(FourCC)SIP_M_DEST(k)) return "A^v" ;
		if (modSrcOf(id)==k) return "<>" ;   // (la celda: cuánto)
		return 0 ;
	}
	if (synthEdit_) {   // el sinte: sus tres macros y el motor
		if (id==SIP_S_SENG) return "LR" ;
		if (id==SIP_S_SDET) return "X<>" ;
		if (id==SIP_S_STIMB) return "<>" ;
		if (id==SIP_S_SMORPH) return "A<>" ;
		if (id==SIP_S_SHARM) return "A^v" ;
		return 0 ;
	}
	if (envEdit_) {   // L / R eligen la parte; <> su tiempo; A + ↑ ↓ el sustain
		if (id==SIP_S_SCOLOR && envID(4)==SIP_S_SCOLOR) return (envSel_==4)?"<>":"LR" ;
		if (id!=envID(0) && id!=envID(1) && id!=envID(2) && id!=envID(3)) return 0 ;
		if (id==envID(2)) return (envSel_==2)?"A^v":"LR" ;   // (A + ↑ ↓ solo con el sustain elegido)
		return (id==envID(envSel_))?"<>":"LR" ;
	}
	return 0 ;
}

// los botones, dibujados (no letras chicas): las flechas como triangulitos,
// A como el botón redondo, L y R como teclitas. 'xr' es el borde derecho y
// 'cy' el centro; devuelve lo que ocupó
int InstrumentView::drawGesture(int xr,int cy,const char *g,GUIColor c,GUIColor bg) {
	int x=xr ;
	bool arrowsH=strstr(g,"<>")!=0, arrowsV=strstr(g,"^v")!=0 ;
	if (arrowsH || arrowsV) {
		for (int k=0;k<2;k++) {   // la segunda flecha (derecha / abajo) primero: se dibuja de derecha a izquierda
			int ax=x-7 ;
			for (int i=0;i<6;i++) {
				int len=12-2*i ;
				if (arrowsH) {
					int col=(k==0)?ax+i-3:ax-i+3 ;   // k 0: ▶ (punta a la derecha), 1: ◀
					FillRect(col,cy-len/2,1,len,c) ;
				} else {
					int row=(k==0)?cy+i-3:cy-i+3 ;   // k 0: ▼, 1: ▲
					FillRect(ax-len/2,row,len,1,c) ;
				}
			}
			x-=17 ;
		}
	}
	if (g[0]=='A' || g[0]=='X') {   // el botón A (o X)
		FillRect(x-20,cy-10,20,20,c,10) ;
		DrawText(x-18,cy-8,g[0]=='A'?"A":"X",bg,1) ;
		x-=24 ;
	}
	if (g[0]=='L' && g[1]!='R') {   // trk2als: el gatillo L solo (L + flechas)
		FillRect(x-22,cy-9,22,18,c,5) ;
		DrawText(x-19,cy-8,"L",bg,1) ;
		x-=26 ;
	}
	if (!strcmp(g,"LR")) {
		FillRect(x-22,cy-9,22,18,c,5) ;
		DrawText(x-19,cy-8,"R",bg,1) ;
		FillRect(x-48,cy-9,22,18,c,5) ;
		DrawText(x-45,cy-8,"L",bg,1) ;
		x-=52 ;
	}
	return xr-x ;
}

/************************************************************
 trk2als: forma de onda con los pinceles, a todo lo ancho (filas 1-9).
 Compases numerados (si hay bpm), la región del loop en naranja con su marco,
 rayitas de cada tiempo dentro de la región y una línea verde donde arranca.
 También dibuja las etiquetas de los bloques de campos.
 ************************************************************/

void InstrumentView::drawWaveform() {
	topInfo_.clear() ;
	helpText_=0 ;
	drawWaveformBody() ;
	drawXYHint() ;   // trk2als
	// trk2als: las barras de los pinceles, encima de todo
	std::string ctx ;
	if (ownedByTrack()) {
		ctx=viewData_->project_->GetTrackName(viewData_->songX_) ;
	} else {
		char t[20] ;
		sprintf(t,simplerView_ ? "Sampler %2.2X" : (audioMode_ ? "Clip %2.2X" : "Instrument %2.2X"),
		        viewData_->currentInstrument_) ;
		ctx=t ;
	}
	if (gridMode_ && current_ && current_->GetType()==IT_SAMPLE) {
		// trk2als: en la rejilla, arriba solo el nombre del sonido (sin la extensión)
		SampleInstrument *si=(SampleInstrument *)current_ ;
		std::string nm ;
		if (kitMode_) nm=topInfo_ ;   // el sonido del pad donde está la cruz
		else if (sfMode_ && si->ZoneCount()) nm=si->ZoneSetName() ;
		else {
			int idx=si->GetSampleIndex() ;
			SamplePool *sp=SamplePool::GetInstance() ;
			if (idx>=0 && idx<sp->GetNameListSize()) nm=sp->GetNameList()[idx] ;
			size_t dot=nm.rfind('.') ;
			if (dot!=std::string::npos && dot+5>=nm.size()) nm=nm.substr(0,dot) ;
		}
		if (!nm.empty()) ctx=nm ;
	} else if (!topInfo_.empty()) ctx+="  "+topInfo_ ;
	drawTopBar(fxMode_?(viewData_->fxChainOverride_>=0?TAB_MIX:TAB_FX):TAB_INST,ctx.c_str()) ;
	if (gridMode_) {
		// trk2als: la ayuda (L2 + R2) de la rejilla: lo que hacen los botones
		// donde se está ahora. Atajos de hasta 7 letras, para que quepa el texto
		const char *gh ;
		bool rec=Player::GetInstance()->AutoRecState()!=0 ;
		if (kitMode_) {
			UIField *kf=GetFocus() ;
			bool onPad=kf && !kf->IsStatic() && ((UIIntVarField *)kf)->GetVariableID()==IV_PADSEL ;
			if (onPad) gh=(page_[1]==0)
				? "flechas:de pad en pad;A:tocar el pad;A larga:cambiar su sonido;A+^v:volumen del pad;A+<>:largo del pad;L+<>:inicio;X:DUCK sí / no;B+SEL:mutear el pad;B+START:solo del pad;B:copiar el pad;B+A:cortarlo;SEL+A:pegarlo;SEL:las cajas del pad;L/R:otra pestaña;SEL+<>:otra pantalla"
				: "flechas:de pad en pad;A:tocar el pad;A larga:cambiar su sonido;A+^v:volumen del pad;A+<>:largo del pad;B:copiar el pad;B+A:cortarlo;SEL+A:pegarlo;SEL:las cajas del filtro;L/R:otra pestaña;SEL+<>:otra pantalla" ;
			else gh=(page_[1]<2)
				? "flechas:mover la cruz;^v:la otra fila;A+<>:cambia el valor;A+^v:lo cambia de a mucho;Y+<>^v:otro pad, misma caja;SEL:de vuelta a los pads;L/R:otra pestaña;SEL+<>:otra pantalla"
				: "flechas:mover la cruz;A+<>:cambia el valor;A+^v:lo cambia de a mucho;L/R:otra pestaña;SEL+<>:otra pantalla" ;
		} else if (waveEdit_ && canMark()) {
			gh="<>:mover el cursor;L/R:de rebanada en rebanada;A:pone o agarra la marca;A+<>:mueve la marca (suena);B+A:borra la marca;SEL,B:marcar varias;B+L/R:inicio / fin aquí;B+^v:zoom;START:tocar todo;L+START:rebanar al vuelo;^v:otro dibujo;SEL:a las cajas;SEL+L/R:deshacer / rehacer" ;
		} else if (waveEdit_) {
			gh="L/R:elige la bandera;<>:mueve la bandera;A+<>:fade o envolvente;A+^v:sustain;B+<>:salto grande;B+^v:zoom;B+A:bandera a su lugar;^v:otro dibujo;START:play / stop;SEL+*:capturar lo movido;SEL:a las cajas;SEL+L/R:deshacer / rehacer;SEL+<>:otra pantalla" ;
		} else if (zoneEdit_) {
			gh="<>:de zona en zona (suena);A:tocarla otra vez;^v:otro dibujo;START:play / stop;SEL:a las cajas;SEL+<>:otra pantalla" ;
		} else if (synthEdit_) {
			gh="L/R:otro motor;<>:timbre;A+<>:morph;A+^v:armonia;^v:otro dibujo;START:play / stop;A+L:su curva en el clip;SEL+*:capturar lo movido;*:grabar;SEL:a las cajas;SEL+<>:otra pantalla" ;
		} else if (palEdit_) {
			gh="L/R:otro renglón;<>:hasta;A+<>:desde;A+^v:otra palanca o eje;X+<>:invierte;B+A:quita el mapeo;^v:otro dibujo;START:play / stop;SEL:a las cajas;SEL+<>:otra pantalla" ;
		} else if (modEdit_) {
			gh="L/R:otra fuente;<>:cantidad;A+<>:ritmo;A+^v:destino;B+A:quitar ese destino;X+<>:forma;^v:otro dibujo;START:play / stop;SEL:a las cajas;SEL+<>:otra pantalla" ;
		} else if (outEdit_) {
			gh="<>:volumen;A+<>:paneo;A+^v:transporte;L/R:voces;^v:otro dibujo;START:play / stop;A+L:su curva en el clip;SEL+*:capturar lo movido;*:grabar;SEL:a las cajas;SEL+<>:otra pantalla" ;
		} else if (filtEdit_) {
			gh=rec ? "<>:corte (se graba);A+<>:corte, fino;A+^v:resonancia;L/R:tipo: LP, BP, HP;^v:otro dibujo;Y+START:dejar de grabar;SEL:a las cajas"
			       : "<>:corte;A+<>:corte, fino;A+^v:resonancia;L/R:tipo: LP, BP, HP;^v:otro dibujo;START:play / stop;A+L:su curva en el clip;SEL+*:capturar lo movido;*:grabar;SEL:a las cajas;SEL+<>:otra pantalla" ;
		} else if (envEdit_) {
			gh="L/R:elige la parte;<>:su tiempo;A+<>:su tiempo, fino;A+^v:sustain;^v:otro dibujo;START:play / stop;A+L:su curva en el clip;SEL+*:capturar lo movido;*:grabar;SEL:a las cajas;SEL+<>:otra pantalla" ;
		} else {
			gh=rec ? "flechas:mover la cruz;A+<>:mantenida, se graba;L/R:otra pestaña;Y+START:dejar de grabar;SEL:al dibujo"
			       : "flechas:mover la cruz;A+<>:cambia el valor;A+^v:lo cambia de a mucho;L/R:otra pestaña;A+L:su curva en el clip;B+A:de fábrica / sin curva;SEL+*:capturar lo movido;*:grabar;SEL:al dibujo;SEL+<>:otra pantalla" ;
		}
		drawHelpBar(gh) ;
		drawAutoMarks() ;
		return ;
	}
	const char *help=helpText_?helpText_:"A+<>:valor;A+^v:valor x16;SEL+<>:pantalla" ;
	if (kitMode_ && GetFocus() && !GetFocus()->IsStatic() &&
	    isPadField(((UIIntVarField *)GetFocus())->GetVariableID()))
		help="A:oír;AA:sample;X:vol/decay;Y:tono/pan;L:inicio/choke" ;
	if (kitMode_ && GetFocus() && !GetFocus()->IsStatic() &&
	    ((UIIntVarField *)GetFocus())->GetVariableID()==SIP_SAMPLE)
		help="A:cambiar de kit;B+A:vaciar el instrumento" ;
	if (!helpText_ && GetFocus() && !GetFocus()->IsStatic() &&
	    automatable(((UIIntVarField *)GetFocus())->GetVariableID()))
		help=Player::GetInstance()->AutoRecState() ? "A sostenido+<>:grabar;Y+START:dejar de grabar"
		                                        : "A+<>:valor;SEL+*:capturar;*:grabar;B+A:borrarla" ;
	drawHelpBar(help) ;
	drawAutoMarks() ;   // trk2als
}

// trk2als: FX: la pista de este instrumento (sus efectos son de la pista)
int InstrumentView::fxChain() {
	if (fxMode_ && viewData_->fxChainOverride_>=0) {   // trk2als: los FX del master (desde la mixer)
		g_fxNameChain=viewData_->fxChainOverride_ ;
		return viewData_->fxChainOverride_ ;
	}
	int tr=ownerTrack(viewData_) ;
	if (tr<0) tr=viewData_->songX_ ;
	if (tr<0 || tr>=SONG_CHANNEL_COUNT) tr=0 ;
	g_fxNameChain=tr ;
	return tr ;
}

// las cajas del lugar: TIPO y sus perillas (arriba 3, abajo las demás)
void InstrumentView::buildFxFields(int slot) {
	Mixer *mx=Mixer::GetInstance() ;
	int c=fxChain() ;
	int type=mx->GetFxType(c,slot) ;
	const int GX[4]={1,11,21,31}, GY[3]={20,26,29} ;
	GUIPoint pt ;
	fxTypeVar_[slot]->SetInt(type,false) ;
	pt=GUIPoint(GX[0],GY[0]) ;
	T_SimpleList<UIField>::Insert(new UIIntVarField(pt,*fxTypeVar_[slot],"TIPO: %d",0,InsertFx::TYPES-1,1,1)) ;
	int n=InsertFx::ParamCount(type) ;
	for (int k=0;k<n;k++) {
		int g=k+1 ;
		if (type==InsertFx::EQ) {   // trk2als: arriba GRAVES · MEDIOS · AGUDOS; abajo, FREQ justo bajo MEDIOS
			static const int EQG[6]={1,2,6,3,5,7} ;
			g=EQG[k] ;
		} else if (type==InsertFx::DUCK) {   // trk2als: arriba TECHO · RATIO · MAKEUP; abajo ATAQUE · REGRESO · CLIPPER
			static const int DKG[6]={1,4,5,2,3,6} ;
			g=DKG[k] ;
		}
		fxParVar_[slot][k]->SetInt(mx->GetFxPar(c,slot,k),false) ;
		char fmt[32] ;
		snprintf(fmt,sizeof(fmt),"%s: %%d",InsertFx::ParamName(type,k)) ;
		fxFmt_[slot][k]=fmt ;
		pt=GUIPoint(GX[g%4],GY[g/4]) ;
		T_SimpleList<UIField>::Insert(new UIIntVarField(pt,*fxParVar_[slot][k],fxFmt_[slot][k].c_str(),
		                              InsertFx::ParamMin(type,k),InsertFx::ParamMax(type,k),
		                              InsertFx::ParamStep(type,k),InsertFx::ParamBigStep(type,k))) ;
	}
}

// lo que se movió en las cajas pasa al Mixer (lo oye el audio); si cambió el
// TIPO, sus perillas de fábrica y las cajas de nuevo
void InstrumentView::fxSync() {
	if (!fxMode_ || !current_) return ;
	Mixer *mx=Mixer::GetInstance() ;
	int c=fxChain(), s=page_[1] ;
	if (s<0 || s>1) return ;
	int t=fxTypeVar_[s]->GetInt() ;
	if (t!=mx->GetFxType(c,s)) {
		short old[6] ;
		for (int k=0;k<6;k++) old[k]=(short)mx->GetFxPar(c,s,k) ;
		int oldT=mx->GetFxType(c,s) ;
		mx->SetFxType(c,s,t) ;
		fxDropLanes(s,oldT,old) ;   // sus curvas eran de otras perillas
		lastFocusID_=FX_TYPE_ID(s) ;
		onInstrumentChange() ;
		isDirty_=true ;   // (el nombre ya sale grande en su tarjeta)
		return ;
	}
	int n=InsertFx::ParamCount(t) ;
	for (int k=0;k<n;k++) {
		int v=fxParVar_[s][k]->GetInt() ;
		if (v!=mx->GetFxPar(c,s,k)) { mx->SetFxPar(c,s,k,v) ; isDirty_=true ; }
	}
}

// otro TIPO: las curvas de ese lugar (en los clips de la pista) ya no
// significan nada; se borran de una vez y Select + L las regresa con el tipo
// trk2als: FX 1 <-> FX 2: tipo, perillas, apagado y las curvas de sus perillas
// en los clips de la pista; la cruz se va con el efecto que estaba
void InstrumentView::swapFx() {
	Mixer *mx=Mixer::GetInstance() ;
	int c=fxChain() ;
	if (c<0) return ;
	if (mx->GetFxType(c,0)==InsertFx::NONE && mx->GetFxType(c,1)==InsertFx::NONE) { View::SetNotification("no hay efectos") ; return ; }
	if (touching_) endTouch() ;
	if (capping_) capEnd() ;
	SwapFxChain(c) ;
	viewData_->UndoDid(ViewData::U_SWAP,c) ;   // (Select + L lo regresa, desde donde sea)
	turnPage(1) ;   // (la cruz, con el efecto que movió)
	View::SetNotification("FX 1 <-> FX 2") ;
	isDirty_=true ;
}

void InstrumentView::SwapFxChain(int c) {
	Mixer *mx=Mixer::GetInstance() ;
	{
		int t0=mx->GetFxType(c,0), t1=mx->GetFxType(c,1) ;
		bool o0=mx->GetFxOff(c,0), o1=mx->GetFxOff(c,1) ;
		short p0[6], p1[6] ;
		for (int j=0;j<6;j++) { p0[j]=mx->GetFxPar(c,0,j) ; p1[j]=mx->GetFxPar(c,1,j) ; }
		// (SetFxType pone perillas de fábrica; luego van las de verdad)
		mx->SetFxType(c,0,t1) ; mx->SetFxType(c,1,t0) ;
		for (int j=0;j<6;j++) { mx->SetFxPar(c,0,j,p1[j]) ; mx->SetFxPar(c,1,j,p0[j]) ; }
		mx->SetFxOff(c,0,o1) ; mx->SetFxOff(c,1,o0) ;
		for (int s=0;s<InsertFx::SLOTS;s++) for (int p=0;p<InsertFx::PARAMS;p++) { InsertFx::ClearAuto(c,s,p) ; InsertFx::ClearStick(c,s,p) ; }
		InsertFx::Reset(c) ;
	}
	// las curvas: FX0p <-> FX1p en los clips de esta pista
	if (c<SONG_CHANNEL_COUNT) {
		Song *song=viewData_->song_ ;
		bool audio=viewData_->project_->IsAudioChannel(c) ;
		std::vector<int> done ;
		for (int row=0;row<SONG_ROW_COUNT;row++) {
			int id=song->data_[c+SONG_CHANNEL_COUNT*row] ;
			if (id>=CLIP_COUNT) continue ;
			if (audio) id+=AUDIO_LANE_BASE ;
			bool seen=false ;
			for (size_t k=0;k<done.size() && !seen;k++) seen=(done[k]==id) ;
			if (seen) continue ;
			done.push_back(id) ;
			Clip &cl=song->LaneClip(id) ;
			for (size_t l=0;l<cl.lanes.size();l++) {
				int fs, fp ;
				if (cl.lanes[l].pad<0 && InsertFx::IsParamId(cl.lanes[l].target,fs,fp)) cl.lanes[l].target=InsertFx::ParamId(1-fs,fp) ;
			}
		}
	}
	if (fxMode_ && fxChain()==c) onInstrumentChange() ;   // (las cajas, con lo nuevo)
	isDirty_=true ;
}

void InstrumentView::fxDropLanes(int slot,int oldType,const short *oldPar) {
	int c=fxChain() ;
	if (c<0 || c>=SONG_CHANNEL_COUNT) return ;   // (el master no tiene clips con curvas)
	Song *song=viewData_->song_ ;
	std::vector<int> clips ;
	bool audio=viewData_->project_->IsAudioChannel(c) ;
	for (int row=0;row<SONG_ROW_COUNT;row++) {
		int id=song->data_[c+SONG_CHANNEL_COUNT*row] ;
		if (id>=CLIP_COUNT) continue ;
		if (audio) id+=AUDIO_LANE_BASE ;   // (los loops de audio guardan sus curvas aparte)
		bool seen=false ;
		for (size_t k=0;k<clips.size() && !seen;k++) seen=(clips[k]==id) ;
		if (seen) continue ;
		Clip &cl=song->LaneClip(id) ;
		for (size_t l=0;l<cl.lanes.size();l++) {
			int fs, fp ;
			if (cl.lanes[l].pad<0 && InsertFx::IsParamId(cl.lanes[l].target,fs,fp) && fs==slot) { clips.push_back(id) ; break ; }
		}
	}
	if (clips.empty()) return ;
	if (touching_) endTouch() ;
	if (capping_) capEnd() ;
	int seq=0 ;
	for (size_t k=0;k<clips.size();k++) {
		pushLaneSnap(clips[k]) ;
		LaneSnap &sn=autoUndo_.back() ;
		if (k==0) {
			seq=sn.seq ;
			sn.fxSlot=slot ;
			sn.value=oldType ;
			for (int j=0;j<6;j++) sn.fxPar[j]=oldPar[j] ;
		}
		sn.seq=seq ;
	}
	MixerService::GetInstance()->Lock() ;   // el audio lee las lanes
	for (size_t k=0;k<clips.size();k++) {
		std::vector<AutoLane> &ls=song->LaneClip(clips[k]).lanes ;
		for (size_t l=0;l<ls.size();) {
			int fs, fp ;
			if (ls[l].pad<0 && InsertFx::IsParamId(ls[l].target,fs,fp) && fs==slot) ls.erase(ls.begin()+l) ;
			else l++ ;
		}
	}
	MixerService::GetInstance()->Unlock() ;
	View::SetNotification("curvas del FX borradas · Select+L") ;
}

// entrar / salir de FX (Select + → / Select + ←)
void InstrumentView::setFxMode(bool on) {
	if (on==fxMode_) return ;
	if (!on) { InsertFx::Watch(-1) ; viewData_->fxChainOverride_=-1 ; if (g_fxNameChain>=SONG_CHANNEL_COUNT) g_fxNameChain=0 ; }   // (los del master solo mientras se ven)   // (las gráficas: el audio ya no guarda nada)
	if (on) { fxInstrPage_=page_[1] ; page_[1]=0 ; }
	else page_[1]=fxInstrPage_ ;
	fxMode_=on ;
	exitWaveEdit() ;
	envEdit_=filtEdit_=zoneEdit_=synthEdit_=outEdit_=modEdit_=palEdit_=fadeEdit_=false ;
	lastFocusID_=on?FX_TYPE_ID(0):0 ;
	onInstrumentChange() ;
	isDirty_=true ;
}

// trk2als: FX, arriba: los dos lugares lado a lado (tarjetas). Cada uno con
// su curva, lo que sale (medidor) y lo que está haciendo ahora; el encendido
// es el de las cajas de abajo
void InstrumentView::drawFxBody(int X,int Y,int W,int H) {
	int w=(W-12)/2 ;
	// trk2als: las gráficas: el audio solo guarda lo de esta cadena, y mientras se ve
	int c=fxChain() ;
	InsertFx::Watch(c) ;
	unsigned long now=System::GetInstance()->GetClock() ;
	if (now-fxSpecAt_>=80) {   // las barras: unas 12 veces por segundo
		fxSpecAt_=now ;
		Mixer *mx=Mixer::GetInstance() ;
		for (int s=0;s<2;s++) {
			int t=mx->GetFxOff(c,s)?InsertFx::NONE:mx->GetFxType(c,s) ;
			float b[InsertFx::BANDS] ;
			if (t==InsertFx::EQ || t==InsertFx::FILTRO) InsertFx::Spectrum(s,b) ;
			else memset(b,0,sizeof(b)) ;
			bool playing=Player::GetInstance()->IsRunning() || fxMeter_[s]>0.01f ;
			for (int k=0;k<InsertFx::BANDS;k++) {
				float v=playing?b[k]:0.0f ;
				fxSpec_[s][k]=v>fxSpec_[s][k]?v:fxSpec_[s][k]*0.8f ;   // sube rápido, cae suave
			}
		}
	}
	drawFxCard(0,X-4,Y,w,H) ;
	drawFxCard(1,X-4+w+12,Y,w,H) ;
	// (se mueve con lo que suena: unas 12 veces por segundo bastan; a todo lo
	// que daba, la pantalla se llevaba un cuarto de núcleo y calentaba)
}

void InstrumentView::drawFxCurve(int t,const short *p,int X,int Y,int W,int H) {
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL) ;
	GUIColor faint=Mix(bg,fg,18) ;
	int top=Y, h=H, mid=top+h/2 ;
	// una curva: N puntos (x de 0 a 1) -> y de -1 a 1
	const int N=(W-16)/3>2?(W-16)/3:2 ;   // (una columna de 3 px por punto: la línea seguida)
	int py=-1 ;
	FillRect(X,mid,W,1,faint) ;
	for (int i=0;i<N;i++) {
		float f=float(i)/(N-1), y=0.0f ;
		if (t==InsertFx::FILTRO) {
			float cut=p[0]/100.0f, x=f*2.0f-1.0f ;   // (de graves a agudos)
			if (cut<0) { float e=1.0f+cut ; y=(x<e*2-1)?0.6f:0.6f-(x-(e*2-1))*2.5f ; }
			else if (cut>0) { float e=cut ; y=(x>e*2-1)?0.6f:0.6f-((e*2-1)-x)*2.5f ; }
			else y=0.6f ;
			if (y<-1) y=-1 ;
		} else if (t==InsertFx::EQ) {
			float fm=log10f(120.0f*powf(7500.0f/120.0f,p[2]/100.0f)/20.0f)/3.0f ;
			y=(p[0]/15.0f)/(1.0f+expf((f-0.23f)*30.0f))+(p[1]/12.0f)*expf(-powf((f-fm)/0.08f,2))+(p[3]/15.0f)/(1.0f+expf(-(f-0.8f)*30.0f)) ;
			y*=0.8f ;
		} else if (t==InsertFx::SATURA) {
			float x=(f*2-1)*2.0f, g=powf(10.0f,p[0]*0.3f/20.0f) ;
			y=tanhf(x*g)/sqrtf(g)*1.6f ;
			float ce=powf(10.0f,p[2]/20.0f)*0.9f ;
			if (y>ce) y=ce ; if (y<-ce) y=-ce ;
		} else if (t==InsertFx::DUCK) {
			float ph=fmodf(f*4.0f,1.0f), fl=powf(10.0f,p[0]*(1.0f-1.0f/float(p[3]<0?2:p[3]>0?10:4))/20.0f) ;
			float att=p[1]/250.0f, rel=p[2]/1000.0f*0.25f+0.02f ;
			float e=(ph<att)?ph/(att>0?att:1):expf(-(ph-att)/rel) ;
			y=0.8f-1.6f*e*(1.0f-fl) ;
		} else if (t==InsertFx::CRUSH) {
			float st=2.0f/float(1<<p[0]) ;
			float hold=1.0f/(p[1]>0?p[1]:1)*2.0f ;
			float fq=floorf(f/hold*44.0f/44.0f*hold*40.0f)/(40.0f*hold) ;
			y=floorf(sinf(fq*float(M_PI)*4)*0.8f/st+0.5f)*st ;
			(void)hold ;
		} else if (t==InsertFx::CHORUS) {
			y=sinf(f*float(M_PI)*(2.0f+p[1]/10.0f))*(0.15f+p[0]/140.0f) ;
		}
		int x=X+8+int(f*(W-16)) ;
		int yy=mid-int(y*(h/2-4)) ;
		if (py<0) py=yy ;
		int a=py<yy?py:yy, b=py<yy?yy:py ;
		FillRect(x,a-1,3,b-a+3,fg) ;
		py=yy ;
	}
}

void InstrumentView::drawFxCard(int s,int X,int Y,int W,int H) {
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL) ;
	GUIColor dim=Mix(bg,fg,45), card=Mix(bg,fg,7) ;
	Mixer *mx=Mixer::GetInstance() ;
	int c=fxChain() ;
	bool on=(page_[1]==s) ;
	int t=mx->GetFxType(c,s) ;
	short p[6] ;
	for (int k=0;k<6;k++) p[k]=(short)InsertFx::Value(c,s,k) ;   // (con lo que mueven las curvas)
	FillRect(X,Y,W,H,card,8) ;
	if (on) FrameRect(X,Y,W,H,fg,8,3) ;
	else if (Outline()) FrameRect(X,Y,W,H,fg,8,1) ;   // trk2als: tema con borde de tinta
	char b[40] ;
	snprintf(b,sizeof(b),"FX %d",s+1) ;
	DrawText(X+12,Y+10,b,dim,1) ;
	if (t==InsertFx::NONE) {
		DrawText(X+12,Y+40,"vacío",on?fg:dim,2) ;
		DrawText(X+12,Y+H-60,"A + flechas",dim,1) ;
		DrawText(X+12,Y+H-36,"en TIPO",dim,1) ;
		return ;
	}
	bool off=mx->GetFxOff(c,s) ;
	DrawText(X+12,Y+40,InsertFx::TypeName(t),off?Mix(bg,fg,35):on?fg:Mix(bg,fg,75),2) ;
	if (off) {   // apagado: la tarjeta en gris, sin medidor
		DrawText(X+W-12-16*7,Y+12,"apagado",ColorOf(CD_HILITE1),1) ;
		DrawText(X+12,Y+H-84,"B+Select: prende",dim,1) ;
		return ;
	}
	if (t==InsertFx::DUCK) {   // trk2als: de dónde viene su sidechain (o comprime su pista)
		char sc[40] ;
		bool src=InsertFx::DuckSource() ;
		if (src) {
			snprintf(sc,sizeof(sc),"< %s (%s)",InsertFx::DuckPadLabel(),InsertFx::DuckTrackLabel()) ;
			if (strlen(sc)*16>(size_t)(W-24)) snprintf(sc,sizeof(sc),"< sidechain %s",InsertFx::DuckPadLabel()) ;
		} else snprintf(sc,sizeof(sc),"compresor") ;
		DrawText(X+12,Y+75,sc,src?GUIColor(0xFF,0xCC,0x00):Mix(bg,fg,55),1) ;
	}
	// la curva y, a la derecha, el medidor de lo que sale
	int cx=X+20, cw=W-44, cy=Y+86, ch=H-196 ;   // (entre los dos medidores)
	float pk=0, red=0 ;
	InsertFx::Meter(c,s,pk,red) ;
	float pin=InsertFx::PeakIn(c,s) ;
	float &hold=fxMeter_[s] ;
	hold=pk>hold?pk:hold*0.82f ;
	float &holdIn=fxMeterIn_[s] ;
	holdIn=pin>holdIn?pin:holdIn*0.82f ;
	GUIColor hot=ColorOf(CD_HILITE1) ;
	if (t==InsertFx::EQ || t==InsertFx::FILTRO) {
		// trk2als: doce barras anchas detrás de la curva: lo que sale, de graves a agudos
		static const float FC[InsertFx::BANDS]={40,70,120,200,350,600,1000,1800,3000,5000,9000,16000} ;
		int bw=(cw-16)/InsertFx::BANDS ;
		for (int k=0;k<InsertFx::BANDS;k++) {
			float f=log10f(FC[k]/20.0f)/3.0f ;   // (la misma escala de la curva: 20 Hz .. 20 kHz)
			int bx=cx+8+int(f*(cw-16))-bw/2 ;
			int bh=int(fxSpec_[s][k]*(ch-4)) ;
			if (bh>0) FillRect(bx+1,cy+ch-bh,bw-2,bh,Mix(bg,hot,38),2) ;
		}
	}
	if (t==InsertFx::DUCK) {
		// trk2als: su historia: la línea avanza y dibuja cada agachada (abajo, los golpes)
		unsigned long now=System::GetInstance()->GetClock() ;
		static unsigned long histAt[2]={0,0} ;
		if (now-histAt[s]>=40) {
			histAt[s]=now ;
			for (int k=0;k<63;k++) { fxHist_[s][k]=fxHist_[s][k+1] ; fxHistSeq_[s][k]=fxHistSeq_[s][k+1] ; }
			fxHist_[s][63]=red ;
			fxHistSeq_[s][63]=InsertFx::DuckSeq() ;
		}
		float flDb=-float(p[0])*(1.0f-1.0f/float(p[3]<0?2:p[3]>0?10:4)) ; if (flDb<1) flDb=1 ;   // (hasta dónde baja un golpe a tope)
		int ty=cy+6+int(float(ch-22)) ;
		for (int x0=cx+8;x0<cx+cw-8;x0+=12) FillRect(x0,ty,6,2,hot) ;   // el TECHO
		int py=-1 ;
		for (int k=0;k<64;k++) {
			float d=fxHist_[s][k]/flDb ; if (d>1) d=1 ; if (d<0) d=0 ;
			int x=cx+8+k*(cw-16)/63, yy=cy+6+int(d*(ch-22)) ;
			if (py<0) py=yy ;
			int a=py<yy?py:yy, b2=py<yy?yy:py ;
			FillRect(x,a-1,3,b2-a+3,fg) ;
			py=yy ;
			if (k>0 && fxHistSeq_[s][k]!=fxHistSeq_[s][k-1]) FillRect(x-1,cy+ch-10,4,10,dim) ;   // un golpe
		}
	} else drawFxCurve(t,p,cx,cy,cw,ch) ;
	if (t==InsertFx::SATURA) {
		// trk2als: un punto en la curva: por dónde va el sonido que entra (naranja: pegó en el techo)
		float g=powf(10.0f,p[0]*0.3f/20.0f), xin=holdIn>2.0f?2.0f:holdIn ;
		float y=tanhf(xin*g)/sqrtf(g)*1.6f, ce=powf(10.0f,p[2]/20.0f)*0.9f ;
		bool top=y>=ce || red>0.5f ;
		if (y>ce) y=ce ;
		float f=(xin/2.0f+1.0f)/2.0f ;
		int dx=cx+8+int(f*(cw-16)), dy=cy+ch/2-int(y*(ch/2-4)) ;
		FillRect(dx-5,dy-5,12,12,top?GUIColor(0xFF,0x8A,0x1F):GUIColor(0x2E,0xE0,0xE0),6) ;
	}
	if (t==InsertFx::EQ) {
		// trk2als: una flechita donde está FREQ (el centro de MEDIOS)
		float fm=log10f(120.0f*powf(7500.0f/120.0f,p[2]/100.0f)/20.0f)/3.0f ;
		int ax=cx+8+int(fm*(cw-16)) ;
		for (int r=0;r<7;r++) FillRect(ax-r,cy+ch-2+r,2*r+1,1,hot) ;
	}
	// a los lados de la gráfica: a la izquierda lo que entra, a la derecha lo que sale
	int mh=ch ;
	int mi=X+6, mo=X+W-18 ;
	FillRect(mi,cy,9,mh,Mix(bg,fg,18),2) ;
	FillRect(mo,cy,9,mh,Mix(bg,fg,18),2) ;
	// (en dB, de -48 a 0: en lineal un sonido normal apenas levantaba la barra)
	float dIn=holdIn>0.004f?(20.0f*log10f(holdIn)+48.0f)/48.0f:0.0f, dOut=hold>0.004f?(20.0f*log10f(hold)+48.0f)/48.0f:0.0f ;
	int li=int((dIn>1.0f?1.0f:dIn)*mh) ;
	if (li>0) FillRect(mi,cy+mh-li,9,li,holdIn>0.95f?GUIColor(0xFF,0x5A,0x3A):GUIColor(0x2E,0xE0,0x84),2) ;
	int lv=int((dOut>1.0f?1.0f:dOut)*mh) ;
	if (lv>0) FillRect(mo,cy+mh-lv,9,lv,hold>0.95f?GUIColor(0xFF,0x5A,0x3A):GUIColor(0x2E,0xE0,0x84),2) ;
	// lo que está haciendo ahora
	b[0]=0 ;
	if (t==InsertFx::DUCK || t==InsertFx::SATURA) {
		int db=int(red+0.5f) ;
		snprintf(b,sizeof(b),"%s %d dB",t==InsertFx::DUCK?(InsertFx::DuckSource()?"agacha":"comprime"):"limita",db) ;
		int gw=W-24 ;
		FillRect(X+12,Y+H-76,gw,8,Mix(bg,fg,18),3) ;
		int rw=int(gw*(red>24.0f?1.0f:red/24.0f)) ;
		if (rw>0) FillRect(X+12+gw-rw,Y+H-76,rw,8,ColorOf(CD_HILITE1),3) ;
		DrawText(X+12,Y+H-100,b,on?fg:dim,1) ;
	} else {
		if (t==InsertFx::FILTRO) {
			if (p[0]==0) snprintf(b,sizeof(b),"no corta") ;
			else {
				float hz=(p[0]<0)?22000.0f*powf(60.0f/22000.0f,-p[0]/100.0f):20.0f*powf(8000.0f/20.0f,p[0]/100.0f) ;
				if (hz>=1000) snprintf(b,sizeof(b),"%s %.1fk",p[0]<0?"corta arriba":"corta abajo",hz/1000.0f) ;
				else snprintf(b,sizeof(b),"%s %dHz",p[0]<0?"corta arriba":"corta abajo",int(hz)) ;
			}
		} else if (t==InsertFx::EQ) {
			char f[16] ;
			InsertFx::ParamText(t,2,p[2],f,sizeof(f)) ;
			snprintf(b,sizeof(b),"medios en %s",f) ;
		} else if (t==InsertFx::CRUSH) snprintf(b,sizeof(b),"%d bits a %dkHz",p[0],p[1]) ;
		else if (t==InsertFx::CHORUS) snprintf(b,sizeof(b),"ondula %d%%",p[1]) ;
		DrawText(X+12,Y+H-84,b,on?fg:dim,1) ;
	}
	// sus valores (los tres primeros)
	int n=InsertFx::ParamCount(t) ;
	if (n>3) n=3 ;
	// (uno tras otro, con espacio: "LP 28%" ya no cabía en su tercio)
	std::string line ;
	for (int k=0;k<n;k++) {
		char v[16] ;
		int kk=(t==InsertFx::EQ && k==2)?3:k ;   // (el EQ: graves, medios, agudos)
		if (t==InsertFx::DUCK && k>0) kk=k+2 ;   // (el DUCK: techo, ratio, makeup)
		InsertFx::ParamText(t,kk,p[kk],v,sizeof(v)) ;
		if (k) line+="  " ;
		line+=v ;
	}
	DrawText(X+12,Y+H-40,line.c_str(),on?fg:dim,1) ;
}

// trk2als: en el primer dibujo (SINTE / SAMPLER), a la derecha: ▲ XY
// (↑ abre / cierra los pads de las palancas)
void InstrumentView::drawXYHint() {
	bool aud=audioMode_ && gridMode_ && !fxMode_ && palancasHere() && shownRow()==0 ;   // (el loop de audio: en la primera fila)
	if (!aud) {
		if (!gridMode_ || !tabsFijas() || !palancasHere() || strcmp(pageName_[page_[1]],"SAMPLER")) return ;
		bool first=isSynth()?synthEdit_:(waveEdit_ && waveRow_==0) ;
		if (!first) return ;
	}
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL) ;
	const int X=16, Y=48, W=WF_BARS*8, H=oneRow()?282:186 ;
	int bw=16*2+28, bh=24 ;
	int bx=X+W-bw, by=Y+H/2-bh/2 ;
	FillRect(bx-4,by-4,bw+8,bh+8,Mix(bg,fg,9),8) ;   // un fondito: legible sobre la onda
	int ax=bx+8, ay=by+bh/2-4 ;
	for (int r=0;r<7;r++) FillRect(ax-r,ay+r,2*r+1,1,fg) ;
	DrawText(bx+20,by+4,"XY",padsShown_?fg:Mix(bg,fg,60),1) ;
}

void InstrumentView::drawWaveformBody() {
	if (!SupportsShapes() || !current_ || current_->GetType()!=IT_SAMPLE) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;

	GUIColor bg=ColorOf(CD_BACKGROUND) ;
	GUIColor fg=ColorOf(CD_NORMAL) ;
	GUIColor hi=ColorOf(CD_HILITE1) ;
	GUIColor hi2=ColorOf(CD_HILITE2) ;
	GUIColor dim=Mix(bg,fg,27) ;
	GUIColor dim2=Mix(bg,fg,55) ;

	// etiquetas de los bloques
	for (int i=0;i<labelCount_;i++) {
		DrawText(16,labelRow_[i]*16+4,labelText_[i],dim2,0) ;
	}

	const int X=16, Y=gridMode_?48:(kitMode_?56:34), W=WF_BARS*8 ;
	int H=gridMode_?((oneRow() && !kitMode_)?282:186):(kitMode_?144:(simplerView_?80:112)) ;
	// trk2als: el sinte como en Wavetable (si el tema trae WAVEBG): panel oscuro y onda amarilla
	struct PanelGuard { ~PanelGuard() { View::panelOn_=false ; } } panelGuard ;
	GUIColor wbg(0,0,0), wfg(0,0,0) ;
	bool darkSyn=isSynth() && gridMode_ && !fxMode_ && ThemeColor("WAVEBG",wbg) ;
	if (darkSyn && !ThemeColor("WAVEFG",wfg)) wfg=GUIColor(242,200,30) ;
	if (darkSyn) FillRect(X-8,Y-4,W+16,H+8,wbg,8) ;
	else if (!(kitMode_ && gridMode_)) FillRect(X-8,Y-4,W+16,H+8,fxMode_?Mix(bg,fg,9):Tint(Mix(bg,fg,9),viewData_->songX_),8) ;   // (con tema que tiñe: del color del clip; en FX, sin teñir)
	if (darkSyn) { View::panelBg_=wbg ; View::panelFg_=wfg ; View::panelOn_=true ; }
	if (gridMode_ && drawEditing()) FrameRect(X-8,Y-4,W+16,H+8,fg,8,3) ;   // dibujando: el marco pasa aquí

	if (fxMode_) { drawFxBody(X,Y,W,H) ; return ; }   // trk2als: FX de la pista
	if (kitMode_) {   // trk2als: kit: la rejilla de pads
		if (gridMode_) drawKit(si) ;
		else drawPadGrid(si,X,Y,W,H) ;
		return ;
	}
	if (sfMode_ && si->IsZoned()) {   // trk2als: soundfont: el mapa de zonas
		if (!gridMode_) { drawZoneMap(si,X,Y,W,H) ; return ; }
		// en la rejilla: el mapa de zonas (la onda de la elegida, y el teclado)
		drawZones(si,X,Y,W,H) ;
		return ;
	}

	// trk2als: el sinte no tiene sample: sus envolventes (volumen en SINTE,
	// la del corte en FILTRO) se dibujan solas, en su propia escala de tiempo
	if (isSynth() && gridMode_ && envEdit_) {
		if (!envFilter_ && isAcidSynth()) drawAcidEnv(si,X,Y,W,H) ;   // trk2als: el acid
		else drawSynthEnv(si,X,Y,W,H,envFilter_) ;
		return ;
	}
	// trk2als: en las cajas, en la fila de una envolvente (AMP, o la del
	// FILTRO): esa envolvente, no la onda
	if (isSynth() && gridMode_ && !drawEditing() && shownRow()>=1) {   // (AMP: también su COLOR, abajo)
		bool fp=!strcmp(pageName_[page_[1]],"FILTRO") ;
		if ((fp && shownRow()==1) || !strcmp(pageName_[page_[1]],"SAMPLER")) {
			if (!fp && isAcidSynth()) drawAcidEnv(si,X,Y,W,H) ;
			else drawSynthEnv(si,X,Y,W,H,fp) ;
			return ;
		}
	}
	if (isSynth() && gridMode_ && outEdit_) {
		drawSynthOut(si,X,Y,W,H) ;
		return ;
	}
	if (palancasHere() && gridMode_ && !strcmp(pageName_[page_[1]],"PALANCAS")) {   // trk2als: PALANCAS
		drawStickList(si,X,Y,W,H) ;
		return ;
	}
	if (isSynth() && gridMode_ && !strcmp(pageName_[page_[1]],"MOD")) {   // trk2als: MOD
		drawSynthMod(si,X,Y,W,H) ;
		return ;
	}
	// trk2als: el sinte: en SINTE, la onda que sale (en FILTRO y lo demás, sus
	// curvas de siempre, sin onda detrás)
	if (isSynth() && gridMode_ && !filtEdit_ && !envEdit_ && strcmp(pageName_[page_[1]],"FILTRO")) {
		drawSynth(si,X,Y,W,H,!outEdit_ && !strcmp(pageName_[page_[1]],"SAMPLER") && showPads()) ;
		return ;
	}

	int index=si->GetSampleIndex() ;
	// (un sinte sin sample no tiene onda que poner detrás: el filtro, solo su curva)
	if (isSynth() && gridMode_ && !envEdit_ && !strcmp(pageName_[page_[1]],"FILTRO")) {
		drawFilterCurve(si,X,Y,W,H,fg) ;
		return ;
	}
	if (index<0) {   // (un Sampler sin sample: los pads sí)
		if (simplerView_ && gridMode_ && oneRow() && padsHere())
			drawPads(si,X,W,Y+104,156,Y+100) ;
		return ;
	}
	SoundSource *src=SamplePool::GetInstance()->GetSource(index) ;
	if (!src) return ;
	int size=src->GetSize(-1) ;
	short *data=(short *)src->GetSampleBuffer(-1) ;
	int channels=src->GetChannelCount(-1) ;
	if (size<=0 || !data || channels<1) return ;

	// trk2als: en el Sampler la onda hace zoom a la región start..end (con
	// un margen a cada lado) para que se vea lo que suena
	int vFrom=0, vTo=size ;
	if (simplerView_) {
		int a=si->RegionPoint(true) ;
		int b=si->RegionPoint(false) ;
		if (b<=a) b=a+1 ;
		int margin=(b-a)/10 ;
		vFrom=a-margin ;
		vTo=b+margin ;
		int minLen=src->GetSampleRate(-1)/20 ;        // al menos 50 ms a la vista
		if (vTo-vFrom<minLen) { int c=(a+b)/2 ; vFrom=c-minLen/2 ; vTo=c+minLen/2 ; }
		if (vFrom<0) { vTo-=vFrom ; vFrom=0 ; }
		if (vTo>size) { vFrom-=vTo-size ; vTo=size ; if (vFrom<0) vFrom=0 ; }
		if (vTo-vFrom>size*8/10) { vFrom=0 ; vTo=size ; } // casi todo: la onda completa
		if (waveEdit_) { vFrom=0 ; vTo=size ; }   // dibujando: el sample entero, para elegir inicio y fin
		// editando marcas: zoom alrededor del cursor
		if (waveEdit_ && waveZoom_>1) {
			int len=(vTo-vFrom)/waveZoom_ ;
			if (len<64) len=64 ;
			int c=markVar_.GetInt() ;
			vFrom=c-len/2 ;
			if (vFrom<0) vFrom=0 ;
			vTo=vFrom+len ;
			if (vTo>size) { vTo=size ; vFrom=(size-len>0)?size-len:0 ; }
		}
	}
	if (index!=wfSample_ || size!=wfSize_ || vFrom!=wfFrom_ || vTo!=wfTo_) {
		for (int b=0;b<WF_BARS;b++) {
			int from=vFrom+int((long long)(vTo-vFrom)*b/WF_BARS) ;
			int to=vFrom+int((long long)(vTo-vFrom)*(b+1)/WF_BARS) ;
			int step=(to-from)/200+1 ;      // basta con unas 200 lecturas por barra
			int peak=0 ;
			for (int i=from;i<to;i+=step) {
				int v=data[i*channels] ;
				if (v<0) v=-v ;
				if (v>peak) peak=v ;
			}
			wfPeaks_[b]=(unsigned char)(peak>>7) ;   // 0..255
		}
		wfSample_=index ;
		wfSize_=size ;
		wfFrom_=vFrom ;
		wfTo_=vTo ;
	}

	if (simplerView_) {
		// trk2als: en SAMPLER, la onda arriba (bajita) y los pads de las palancas abajo
		if (gridMode_ && oneRow() && padsHere()) {
			drawSimplerWave(si,X,Y,W,86,size) ;
			drawPads(si,X,W,Y+104,156,Y+100) ;
			return ;
		}
		drawSimplerWave(si,X,Y,W,H,size) ;
		return ;
	}

	// trk2als: el loop de audio: ↑ en la primera fila abre la onda + los pads XY
	bool audPads=audioMode_ && gridMode_ && !fxMode_ && padsShown_ && palancasHere() ;
	if (audPads) H=86 ;
	int st=si->FindVariable(SIP_START)->GetInt() ;
	int ls=si->FindVariable(SIP_LOOPSTART)->GetInt() ;
	int le=si->FindVariable(SIP_END)->GetInt() ;
	if (le<=0 || le>size) le=size ;
	if (ls<0 || ls>=le) ls=0 ;
	int s0=X+int((long long)ls*W/size) ;
	int s1=X+int((long long)le*W/size) ;
	if (s1<s0+2) s1=s0+2 ;
	int sx=X+int((long long)st*W/size) ;
	// en una pista de tracker: one-shot = suena de start a end, sin región
	// de loop; los compases solo con looper sync
	int lm=si->FindVariable(SIP_LOOPMODE)->GetInt() ;
	bool oneShot=(!audioMode_ && lm==SILM_ONESHOT) ;
	bool showBars=(audioMode_ || lm==SILM_LOOPSYNC) ;
	int sound0=oneShot?sx:((!audioMode_ && sx<s0)?sx:s0) ;   // desde dónde suena

	// duración y compases arriba a la derecha
	float bar=showBars?si->GetBarSamples():0 ;
	int rate=src->GetSampleRate(-1) ;
	if (rate>0) {
		char info[32] ;
		int cs=int((long long)size*100/rate) ;
		if (bar>0) {
			sprintf(info,"%d.%02ds  %d bars",cs/100,cs%100,int(size/bar+0.5f)) ;
		} else {
			sprintf(info,"%d.%02ds",cs/100,cs%100) ;
		}
		topInfo_=info ;
	}

	// región del loop (fondo)
	if (!oneShot) FillRect(s0,Y-4,s1-s0,H+8,Mix(bg,hi,20),8) ;

	// barras de la onda
	int mid=Y+20+(H-20)/2 ;
	if (audioMode_) {
		// trk2als: el loop de audio: la onda fina, como en su vista de detalle
		static short fine[512] ; static int fineIdx=-1, fineSize=-1 ;   // (los picos se calculan una vez por archivo)
		if (fineIdx!=index || fineSize!=size) {
			fineIdx=index ; fineSize=size ;
			for (int px=0;px<W && px/2<512;px+=2) {
				int from=int((long long)size*px/W), to=int((long long)size*(px+2)/W) ;
				if (to<=from) to=from+1 ;
				int step=(to-from)/64+1, peak=0 ;
				for (int i=from;i<to && i<size;i+=step) {
					int v=data[i*channels] ;
					if (v<0) v=-v ;
					if (v>peak) peak=v ;
				}
				fine[px/2]=(short)(peak>32767?32767:peak) ;
			}
		}
		for (int px=0;px<W && px/2<512;px+=2) {
			int peak=fine[px/2] ;
			int h=int((long long)peak*(H-30)/32768) ;
			if (h<2) h=2 ;
			bool inLoop=(X+px>=sound0 && X+px<s1) ;
			FillRect(X+px,mid-h/2,1,h,inLoop?hi:dim) ;
		}
	} else
	for (int b=0;b<WF_BARS;b++) {
		int c=X+b*8+4 ;
		bool inLoop=(c>=sound0 && c<s1) ;
		int h=(wfPeaks_[b]*(H-30))/255 ;
		if (h<4) h=4 ;
		FillRect(c-3,mid-h/2,5,h,inLoop?hi:dim,2) ;
	}

	// compases: líneas, números y tiempos dentro de la región
	if (bar>0) {
		float px=bar*W/size ;                     // ancho de un compás en pixeles
		int total=int(size/bar+0.999f) ;
		int every=1 ;                             // numerar sin amontonar
		while (px*every<(gridMode_?44:22)) every*=2 ;
		for (int i=0;i<total;i++) {
			int x=X+int(i*px) ;
			if (x>=X+W) break ;
			if (i>0) FillRect(x,Y+18,1,H-20,Mix(bg,fg,28)) ;
			if (i%every==0) {
				char num[8] ;
				sprintf(num,"%d",i+1) ;
				int pos=int(i*bar) ;
				bool sel=(pos>=ls && pos<le) ;
				DrawText(x+5,gridMode_?Y+H-22:Y+1,num,sel?hi2:dim2,gridMode_?1:0) ;
			}
		}
		if (px/4>=4) {                            // rayitas de los tiempos
			for (float t=ls+bar/4;t<le-1;t+=bar/4) {
				if (int((t-ls)/(bar/4)+0.5f)%4==0) continue ;
				int x=X+int((long long)t*W/size) ;
				FillRect(x,Y+H-8,1,6,hi2) ;
			}
		}
	}

	if (!oneShot) FrameRect(s0,Y-4,s1-s0,H+8,hi,8,2) ;
	// dónde arranca el sample (en las pistas de audio siempre es loop start)
	if (!audioMode_ && (oneShot || st!=ls)) {
		FillRect(sx-1,Y-4,2,H+8,hi2) ;
		DrawText(sx+5,Y+1,"start",hi2,0) ;
	}
	// cursor de reproducción: la línea verde sigue a la voz que suena
	playheadPx_=-1 ;
	int pos=si->GetPlayPosition() ;
	if (pos>=0 && pos<=size) {
		playheadPx_=X+int((long long)pos*W/size) ;
		FillRect(playheadPx_-1,Y-4,3,H+8,ColorOf(CD_PLAY),1) ;
	}
	if (audPads) drawPads(si,X,W,Y+104,156,Y+100) ;
}

// trk2als: onda del Sampler: start/end, región del loop (classic), rebanadas
// (slice), la envolvente junto a la etiqueta AMP y el cursor de reproducción
void InstrumentView::drawSimplerWave(SampleInstrument *si,int X,int Y,int W,int H,int size,SoundSource *zsrc) {
	GUIColor bg=ColorOf(CD_BACKGROUND) ;
	GUIColor fg=ColorOf(CD_NORMAL) ;
	GUIColor hi=ColorOf(CD_HILITE1) ;
	GUIColor hi2=ColorOf(CD_HILITE2) ;
	GUIColor dim=Mix(bg,fg,22) ;
	GUIColor dim2=Mix(bg,fg,55) ;
	GUIColor ghost=Mix(bg,hi,28) ;
	GUIColor panel=Mix(bg,fg,9) ;
	int mode=si->GetSimpler(SIP_S_MODE) ;
	// cuadro del sample -> px, con el zoom de la onda
	int vLen=(wfTo_>wfFrom_)?wfTo_-wfFrom_:size ;
	#define FPX(f) (X+int((long long)((f)-wfFrom_)*W/vLen))
	int a=FPX((long long)(zsrc?0:si->RegionPoint(true))) ;
	int b=FPX((long long)(zsrc?size:si->RegionPoint(false))) ;
	if (b<=a) b=a+2 ;
	// con zoom: abajo, una barrita con la parte del sample que se ve
	if (vLen<size) {
		int sy=Y+H+1 ;
		FillRect(X,sy,W,2,Mix(bg,fg,18)) ;
		FillRect(X+int((long long)wfFrom_*W/size),sy,int((long long)vLen*W/size)+2,2,dim2) ;
	}

	SoundSource *src=zsrc?zsrc:SamplePool::GetInstance()->GetSource(si->GetSampleIndex()) ;
	int rate=src?src->GetSampleRate(-1):0 ;
	bool warped=!zsrc && (si->GetSimpler(SIP_S_WARP)!=SW_OFF) ;
	if (rate>0) {
		char info[48] ;
		int cs=int((long long)size*100/rate) ;
		sprintf(info,"%d.%02ds",cs/100,cs%100) ;
		// con warp: cuántos compases dura la región a su tempo
		int bpm=si->GetSimpler(SIP_S_BPM) ;
		if (warped && bpm>0) {
			float bars=float(size)*(si->GetSimpler(SIP_S_END)-si->GetSimpler(SIP_S_START))/100.0f/rate*bpm/240.0f ;
			int b10=int(bars*10+0.5f) ;
			sprintf(info+strlen(info)," %d.%d bar%s",b10/10,b10%10,b10==10?"":"s") ;
		}
		strcat(info," a C3") ;   // la envolvente dibujada es la de la nota original
		if (!waveEdit_) topInfo_=info ;
	}

	bool loop=(mode==SM_CLASSIC && si->GetSimpler(SIP_S_LOOP)) ;
	int l0=b-int((long long)size*si->GetSimpler(SIP_S_LLEN)/100*W/vLen) ;
	if (l0<a) l0=a ;
	if (loop) FillRect(l0,Y-4,b-l0,H+8,Mix(bg,hi,16),8) ;
	// slice: los bordes de cada rebanada en px (partes iguales o marcas)
	std::vector<int> slPx ;
	if (mode==SM_SLICE) {
		std::vector<int> bounds ;
		si->SliceBounds(bounds) ;
		for (size_t i=0;i<bounds.size();i++) slPx.push_back(FPX(bounds[i])) ;
		if (slPx.size()>=2) { slPx.front()=a ; slPx.back()=b ; }
	}
	int nSl=(slPx.size()>=2)?int(slPx.size())-1:1 ;
	if (slPx.size()<2) {             // sin región todavía: un solo borde a..b
		slPx.clear() ;
		slPx.push_back(a) ;
		slPx.push_back(b) ;
	}
	// slice: la rebanada que está sonando, iluminada
	if (mode==SM_SLICE && nSl>0 && slPx.size()>=2) {
		int pos=si->GetPlayPosition() ;
		if (pos>=0) {
			int px=FPX(pos) ;
			for (int k=0;k<nSl;k++) {
				if (px>=slPx[k] && px<slPx[k+1]) {
					FillRect(slPx[k],Y-4,slPx[k+1]-slPx[k],H+8,Mix(bg,hi,22),4) ;
					break ;
				}
			}
		}
	}

	// --- la envolvente de volumen sobre la onda, calculada a C3 ---
	// px -> milisegundos: cuadros del sample por ms de salida (con warp, al
	// tempo del proyecto)
	float framesPerMs=rate/1000.0f ;
	if (warped && rate>0) {
		int bpm=si->GetSimpler(SIP_S_BPM) ;
		float tick=SyncMaster::GetInstance()->GetTickSampleCount() ;
		if (bpm>0 && tick>0) framesPerMs=(rate*60.0f/bpm/(24.0f*tick))*44.1f ;
	}
	float msPerPx=(framesPerMs>0)?float(vLen)/W/framesPerMs:0 ;
	bool oneShot=!zsrc && (mode==SM_ONESHOT || mode==SM_SLICE) ;   // fades (como Simpler)
	float atk=float(oneShot?si->GetSimpler(SIP_S_FIN):si->GetSimpler(SIP_S_ATK)) ;
	float dec=oneShot?0:float(si->GetSimpler(SIP_S_DEC)) ;
	float rel=float(si->GetSimpler(oneShot?SIP_S_FOUT:SIP_S_REL)) ;
	float sus=1.0f ;
	if (!oneShot) {
		int db=si->GetSimpler(SIP_S_SUS) ;
		sus=(db<=-60)?0:powf(10.0f,db/20.0f) ;
	}
	// ganancia en el px x (dentro de la región; en slice, cada rebanada empieza
	// su propia envolvente)
	#define ENV_AT(xx,out) { \
		int s0=a, s1=b ; \
		if (nSl>1) { for (int kk=0;kk<nSl;kk++) if ((xx)>=slPx[kk] && (xx)<slPx[kk+1]) \
		             { s0=slPx[kk] ; s1=slPx[kk+1] ; break ; } } \
		float t=((xx)-s0)*msPerPx ; float gg ; \
		if (t<atk) gg=(atk<1)?1:t/atk ; \
		else if (t<atk+dec) gg=1.0f-(1.0f-sus)*(t-atk)/dec ; \
		else gg=sus ; \
		if (oneShot && rel>=1) { float left=(s1-(xx))*msPerPx ; if (left<rel) gg*=left/rel ; } \
		out=(gg<0)?0:(gg>1?1:gg) ; }

	int mid=Y+12+(H-12)/2 ;
	for (int k=0;k<WF_BARS;k++) {
		int c=X+k*8+4 ;
		int h=(wfPeaks_[k]*(H-24))/255 ;
		if (h<4) h=4 ;
		if (c>=a && c<b) {
			float g ;
			ENV_AT(c,g)
			FillRect(c-3,mid-h/2,5,h,ghost,2) ;          // la onda original, tenue
			int he=int(h*g) ;
			if (he>=2) FillRect(c-3,mid-he/2,5,he,hi,2) ; // lo que suena
		} else {
			FillRect(c-3,mid-h/2,5,h,dim,2) ;
		}
	}
	// pestaña filter: la curva es la envolvente del corte (en otro color) y
	// arriba, de dónde a dónde se mueve
	bool ftab=(si->GetSimpler(SIP_S_ETAB)==1) ;
	if (ftab) {
		atk=float(si->GetSimpler(SIP_S_FATK)) ;
		dec=float(si->GetSimpler(SIP_S_FDEC)) ;
		rel=float(si->GetSimpler(SIP_S_FREL)) ;
		int db=si->GetSimpler(SIP_S_FSUS) ;
		sus=(db<=-60)?0:powf(10.0f,db/20.0f) ;
		oneShot=false ;   // la del filtro siempre es ADSR
		hi2=fg ;
		int hz=si->GetSimpler(SIP_S_FHZ) ;
		int amt=si->GetSimpler(SIP_S_FST) ;
		int top=int(hz*powf(2.0f,amt/12.0f)) ;
		if (top>20000) top=20000 ;
		if (top<20) top=20 ;
		char txt[48], fa[12], fb[12] ;
		#define HZTXT(buf,v) { if ((v)>=1000) sprintf(buf,"%d.%dk",(v)/1000,((v)%1000)/100) ; else sprintf(buf,"%d",(v)) ; }
		HZTXT(fa,hz)
		HZTXT(fb,top)
		#undef HZTXT
		sprintf(txt,"corte %sHz > %sHz",fa,fb) ;
		if (!gridMode_) DrawText(a+16,Y+1,txt,fg,0) ;
	}
	// la curva encima de las barras
	if (gridMode_) {
		// trk2als: como las curvas de automatización: un trazo continuo sobre
		// el sonido, con sus puntos; el tramo que se edita, más grueso
		GUIColor cc=TrackColor(viewData_->songX_) ;
		int top=Y+8, hh=H-18 ;
		std::vector<int> ys ;
		for (int x=a;x<b;x++) {
			float g ;
			ENV_AT(x,g)
			ys.push_back(top+int((1.0f-g)*hh)) ;
		}
		// el release después del final (empieza al soltar la nota)
		bool tail=(mode==SM_CLASSIC || ftab || zsrc) && rel>=1 && msPerPx>0 && sus>0 ;
		int tl=0 ;
		if (tail) {
			tl=int(rel/msPerPx) ;
			if (tl>X+W-b) tl=X+W-b ;
			for (int x=0;x<tl;x++) {
				float g=sus*(1.0f-float(x)/(rel/msPerPx)) ;
				ys.push_back(top+int((1.0f-(g<0?0:g))*hh)) ;
			}
		}
		// los quiebres: fin del attack, fin del decay, el final (suelta)
		int xa=(msPerPx>0)?a+int(atk/msPerPx):a, xd=(msPerPx>0)?xa+int(dec/msPerPx):a ;
		if (xa>b) xa=b ;
		if (xd>b) xd=b ;
		FourCC fid=focusID(*this) ;
		if (fadeEdit_) fid=fadeSel_?SIP_S_FOUT:SIP_S_FIN ;
		if (waveEdit_ && !zsrc && !ftab) fid=canMark()?0:waveStopID() ;   // en la onda: el tramo de la parada
		if (envEdit_) fid=envID(envSel_) ;
		int h0=-1, h1=-1 ;
		if (fid==SIP_S_ATK || fid==SIP_S_FATK || fid==SIP_S_FIN) { h0=a ; h1=xa ; }
		else if (fid==SIP_S_DEC || fid==SIP_S_FDEC) { h0=xa ; h1=xd ; }
		else if (fid==SIP_S_SUS || fid==SIP_S_FSUS) { h0=xd ; h1=b ; }
		else if (fid==SIP_S_REL || fid==SIP_S_FREL || fid==SIP_S_FOUT) { h0=oneShot?b-int(msPerPx>0?rel/msPerPx:0):b ; h1=b+tl ; }
		if (filtEdit_) drawFilterCurve(si,X,Y,W,H,cc) ;
		else if (!(mode==SM_SLICE && !ftab && !zsrc)) drawCurveLine(ys,a,cc,h0,h1,X,X+W) ;
		int nodes[3]={xa,xd,b} ;
		int nn=(oneShot || filtEdit_)?0:3 ;
		for (int k=0;k<nn;k++) {
			int nx=nodes[k] ;
			if (nx<a || nx-a>=int(ys.size()) || nx<X || nx>X+W) continue ;
			int ny=ys[nx-a] ;
			FillRect(nx-10,ny-10,20,20,cc,10) ;
			FillRect(nx-5,ny-5,10,10,bg,5) ;
		}
	} else
	for (int x=a;x<b;x+=3) {
		float g ;
		ENV_AT(x,g)
		FillRect(x,Y+6+int((1.0f-g)*(H-14)),3,2,hi2) ;
	}
	// classic (o la del filtro): el release después del final (empieza
	// cuando sueltas la nota)
	if (!gridMode_ && (mode==SM_CLASSIC || ftab) && rel>=1 && msPerPx>0 && sus>0) {
		int len=int(rel/msPerPx) ;
		if (len>X+W-b) len=X+W-b ;
		for (int x=0;x<len;x+=4) {
			float g=sus*(1.0f-float(x)/(rel/msPerPx)) ;
			FillRect(b+x,Y+6+int((1.0f-g)*(H-14)),2,2,Mix(panel,hi2,int(90*(1.0f-float(x)/len)))) ;
		}
	}
	#undef ENV_AT

	hi2=ColorOf(CD_HILITE2) ;
	// banderas: start y end apuntan hacia la parte que suena
	// dibujando: la bandera donde está el cursor (L / R) se prende: llena, más
	// grande y con la línea gruesa; la otra queda hueca
	int selFlag=0 ;
	if (waveEdit_ && !zsrc) {
		int wc=markVar_.GetInt() ;
		if (!canMark()) selFlag=(waveStop_==0)?1:(waveStop_==3)?2:0 ;   // la parada elegida
		else if (waveFlag_==1 || wc==si->RegionPoint(true)) selFlag=1 ;
		else if (waveFlag_==2 || wc==si->RegionPoint(false)) selFlag=2 ;
	}
	GUIColor fpanel=Mix(bg,fg,9) ;
	#define FLAG(xx,dir) { bool fsel=(selFlag==((dir)>0?1:2)) ; bool hollow=waveEdit_ && !fsel ; \
		int fh=fsel?28:(gridMode_?20:10), lw=fsel?6:2 ; \
		FillRect((xx)-lw/2,Y-4,lw,H+8,hi2) ; \
		for (int q=0;q<fh;q++) { int w=(q<fh/2)?2*q+3:2*(fh-q)+1 ; \
			FillRect((dir)>0?(xx):(xx)-w,Y-4+q,w,1,hi2) ; \
			if (hollow && w>8 && q>2 && q<fh-3) FillRect((dir)>0?(xx)+2:(xx)-w+4,Y-4+q,w-6,1,fpanel) ; } }
	if (mode==SM_SLICE) {
		int lastName=-1000 ;
		for (int k=0;k<nSl;k++) {
			int x=slPx[k] ;
			FillRect(x-2,Y-4,4,H+8,hi2) ;
			if (x-lastName>=(gridMode_?56:30)) {   // nombres sin amontonar
				lastName=x ;
				char num[8] ;
				// la nota que dispara la rebanada (C1 = la primera, como en Simpler)
				static const char *names[12]={"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"} ;
				int note=36+k ;
				sprintf(num,"%s%d",names[note%12],note/12-2) ;
				int cw=gridMode_?16:8 ;
				FillRect(x+2,Y,cw*int(strlen(num))+4,gridMode_?20:13,bg) ;   // legible sobre la envolvente
				DrawText(x+4,Y+1,num,hi2,gridMode_?1:0) ;
			}
		}
		FillRect(b-1,Y-4,2,H+8,hi2) ;
		if (selFlag==1) FillRect(a-3,Y-4,6,H+8,hi2) ;   // el inicio / el fin elegido (L / R)
		if (selFlag==2) FillRect(b-3,Y-4,6,H+8,hi2) ;
		// slice manual, editando: las marcas seleccionadas y el cursor
		if (waveEdit_ && si->GetSimpler(SIP_S_SLICEBY)==SSB_MANUAL) {
			int ca,cb ;
			si->SimplerRegion(ca,cb) ;
			std::vector<int> m=si->GetMarks() ;
			int cpos=markVar_.GetInt() ;   // (el cursor puede estar fuera de la región)
			int near=nearMark(m) ;
			for (size_t i=0;i<m.size();i++) {
				int rlo=waveAnchor_<cpos?waveAnchor_:cpos, rhi=waveAnchor_<cpos?cpos:waveAnchor_ ;
				bool sel=(waveSel_==2) || (waveSel_==1 && int(i)==near) || (waveSel_==3 && m[i]>=rlo && m[i]<=rhi) ;
				if (sel) {
					int mx=FPX(m[i]) ;
					if (mx>=X && mx<=X+W) FillRect(mx-5,Y-4,10,H+8,ColorOf(CD_PLAY)) ;   // agarrada / marcada
				}
			}
			// el cursor: línea gruesa con un triángulo grande arriba y otro abajo
			int cx=FPX(cpos) ;
			GUIColor curC=(waveSel_==1)?ColorOf(CD_PLAY):fg ;
			FillRect(cx-2,Y-4,5,H+8,curC) ;
			for (int q=0;q<14;q++) {
				FillRect(cx-(13-q),Y-4+q,2*(13-q)+1,1,curC) ;
				FillRect(cx-q,Y+H+4-13+q,2*q+1,1,curC) ;
			}
			char tag[48] ;
			SoundSource *cs=si->currentSource() ;
			int size=cs?cs->GetSize(-1):0 ;
			int pm=size>0?int((long long)cpos*1000/size):0 ;
			sprintf(tag,"marcas %d  %d.%d%%  zoom x%d",int(m.size()),pm/10,pm%10,waveZoom_) ;
			if (!gridMode_) DrawText(X+4,Y+H-12,tag,fg,0) ;   // con cajas: va al aviso de abajo
			{
				const char *help=tapPlay_?"sonando: A marca  START para  L+START de nuevo" :
				                         "START toca  A escucha  AA marca  B+<> mueve  A+^v zoom" ;
				helpText_=help ;
			}
			// lo que suena al escuchar (A)
			if (previewing_) {
				int sp=Player::GetInstance()->GetStreamPosition() ;
				if (sp>=wfFrom_ && sp<=wfFrom_+vLen) FillRect(FPX(sp)-1,Y-4,3,H+8,ColorOf(CD_PLAY),1) ;
			}
		}
	} else {
		if (!zsrc) { FLAG(a,1) FLAG(b,-1) }   // multicapa: suena el sample entero
		if (loop) FrameRect(l0,Y-4,b-l0,H+8,hi,8,2) ;
	}
	#undef FLAG
	// dibujando (classic, one-shot o slice por región): el cursor
	if (waveEdit_ && !zsrc && !(mode==SM_SLICE && si->GetSimpler(SIP_S_SLICEBY)==SSB_MANUAL)) {
		int cpos=markVar_.GetInt() ;
		int cx=FPX(cpos) ;
		if (cx>=X && cx<=X+W) {
			FillRect(cx-1,Y-4,2,H+8,fg) ;
			for (int q=0;q<6;q++) FillRect(cx-q,Y+H+4+q,2*q+1,1,fg) ;
		}
		char tag[96] ;
		SoundSource *cs=si->currentSource() ;
		int size=cs?cs->GetSize(-1):0 ;
		int pm=size>0?int((long long)cpos*1000/size):0 ;
		char fz[40]="" ;
		FourCC sid=waveStopID() ;   // el 'cómo' de esta parada (A + flechas)
		if (sid) {
			int sv=si->GetSimpler(sid) ;
			const char *sn=(sid==SIP_S_FIN)?"fade in":(sid==SIP_S_FOUT)?"fade out":(sid==SIP_S_ATK)?"attack":
			               (sid==SIP_S_DEC)?"decay":(sid==SIP_S_SUS)?"sustain":"release" ;
			if (sid==SIP_S_SUS) sprintf(fz,"  %s %ddB",sn,sv) ;
			else if (sv>=1000) sprintf(fz,"  %s %d.%ds",sn,sv/1000,(sv%1000)/100) ;
			else sprintf(fz,"  %s %dms",sn,sv) ;
		}
		if (waveZoom_>1) sprintf(tag,"%d.%d%%%s  zoom x%d",pm/10,pm%10,fz,waveZoom_) ;
		else sprintf(tag,"%d.%d%%%s",pm/10,pm%10,fz) ;
		if (!gridMode_) DrawText(X+4,Y+H-22,tag,fg,1) ;   // con cajas: va al aviso de abajo
	}

	// cursor de reproducción
	playheadPx_=-1 ;
	int pos=si->GetPlayPosition() ;
	if (pos>=wfFrom_ && pos<=wfFrom_+vLen) {
		playheadPx_=FPX(pos) ;
		FillRect(playheadPx_-1,Y-4,3,H+8,ColorOf(CD_PLAY),1) ;
	}
	#undef FPX
}

void InstrumentView::drawCurveLine(const std::vector<int> &ys,int x0,GUIColor c,int hiFrom,int hiTo,int xmin,int xmax) {
	// de dos en dos px, y los tramos iguales seguidos (lo plano) en un solo
	// rectángulo: antes era uno por px (600 figuras por curva) y cada
	// repintada de la consola las dibujaba todas
	int n=int(ys.size()) ;
	int rx=-1, rw=0, ry=0, rh=0 ;
	for (int i=0;i<n;i+=2) {
		int x=x0+i ;
		if (x<xmin || x>xmax) continue ;   // con zoom: solo lo que cae en la onda
		int th=(x>=hiFrom && x<hiTo)?11:6 ;   // gruesa: en la consola lo delgado se pierde
		int lo=ys[i], hi=ys[i] ;
		for (int k=i-1;k<=i+1;k++) {
			if (k<0 || k>=n) continue ;
			if (ys[k]<lo) lo=ys[k] ;
			if (ys[k]>hi) hi=ys[k] ;
		}
		int y=lo-th/2, h=hi-lo+th ;
		int w=(i+1<n && x+1<=xmax)?2:1 ;
		if (rx>=0 && rx+rw==x && y==ry && h==rh) { rw+=w ; continue ; }
		if (rx>=0) FillRect(rx,ry,rw,rh,c) ;
		rx=x ; rw=w ; ry=y ; rh=h ;
	}
	if (rx>=0) FillRect(rx,ry,rw,rh,c) ;
}

// trk2als: multicapa: las zonas en una tira (solo el rango que usan), cada
// una con su nota; la que suena, en negativo
void InstrumentView::drawZoneStrip(SampleInstrument *si,int X,int Y,int W,int H,int cur) {
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL) ;
	const std::vector<ZoneSource::Zone> &zones=si->Zones() ;
	if (zones.empty()) return ;
	int lo=127, hi=0 ;
	for (size_t i=0;i<zones.size();i++) { if (zones[i].lo<lo) lo=zones[i].lo ; if (zones[i].hi>hi) hi=zones[i].hi ; }
	int span=hi-lo+1 ;
	if (span<1) span=1 ;
	for (size_t i=0;i<zones.size();i++) {
		const ZoneSource::Zone &z=zones[i] ;
		int x0=X+int((long long)(z.lo-lo)*W/span), x1=X+int((long long)(z.hi-lo+1)*W/span) ;
		int w=x1-x0-4 ;
		if (w<2) w=2 ;
		bool on=(int(i)==cur) ;
		FillRect(x0+2,Y,w,H,on?fg:Mix(bg,fg,18),6) ;
		int r=(z.root>=0)?z.root:z.lo ;
		std::string nm=padNoteName(r) ;
		if (16*int(nm.size())+8<=w) DrawText(x0+2+(w-16*int(nm.size()))/2,Y+(H-16)/2,nm.c_str(),on?bg:fg,1) ;
	}
}

// trk2als: ~25 veces por segundo; si el cursor se movió, redibujar las figuras
bool InstrumentView::Tick() {
	if (capping_) capTick() ;
	if (!HasModal()) stickTick() ;   // las palancas: grabar o anotar para capturar
	if (!touching_ || HasModal()) return false ;
	recordTouch() ;
	return !touching_ ;   // se acabó: a redibujar
}

void InstrumentView::AnimationUpdate() {
	fxSync() ;   // trk2als: FX: lo de las cajas al audio
	if (fxMode_) {   // las tarjetas de FX se repintan unas 12 veces por segundo
		static unsigned long fxDrawAt=0 ;
		unsigned long nowFx=System::GetInstance()->GetClock() ;
		if (nowFx-fxDrawAt>=80) { fxDrawAt=nowFx ; DrawView() ; return ; }
	}
	// la nota de la escucha de la envolvente: se suelta al segundo
	if (envOffAt_ && System::GetInstance()->GetClock()>=envOffAt_) envNoteOff() ;
	// trk2als: Select + ↑ ↓: el sonido elegido se lanza cuando ya no se busca
	if (!browsePending_.empty() && System::GetInstance()->GetClock()-browseAt_>=600) {
		SoundLauncher *l=SoundLauncher::Current() ;
		if (l) { l->Open(browseFor_,this) ; l->Launch(browsePending_) ; }
		browsePending_.clear() ;
	}
	// trk2als: el one shot elegido entra al pad cuando ya no se busca
	if (!padBrowsePending_.empty() && System::GetInstance()->GetClock()-padBrowseAt_>=600) {
		std::string want=padBrowsePending_ ;
		padBrowsePending_.clear() ;
		if (current_ && kitMode_ && viewData_->currentInstrument_==padBrowseFor_) {
			SampleInstrument *ksi=(SampleInstrument *)current_ ;
			Path wp(want.c_str()) ;
			int idx=SamplePool::GetInstance()->ImportSample(wp) ;
			SamplePool *sp=SamplePool::GetInstance() ;
			if (idx>=0 && idx<sp->GetNameListSize()) {
				kitTrack() ;   // (lo de antes, por si acaso)
				padBusy_=true ;
				ksi->SetPadSample(padBrowseNote_,sp->GetNameList()[idx]) ;
				padBusy_=false ;
				refreshKit() ;
				kitTrack() ;   // un paso de deshacer (Select + L)
				isDirty_=true ;
			} else View::SetNotification("no se pudo cargar el sample") ;
		}
	}
	if (!current_ || current_->GetType()!=IT_SAMPLE || HasModal()) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	// trk2als: mapeando: la palanca que se mueva (la que más) y hacia dónde
	if (mapState_) {
		int best=StickPickAxis() ;
		if (best>=0 && (best!=mapAxis_ || mapState_!=2)) { mapAxis_=best ; mapState_=2 ; DrawView() ; }
		return ;
	}
	// trk2als: las palancas: su dibujo en SINTE (unas 25 veces por segundo, no más)
	// trk2als: "se quedan": cada empujón se deshace de una vez
	if (chanchoStickMode==1 && chanchoStickTarget==(void *)(SampleInstrument *)current_ && !kitMode_) {
		bool any=chanchoStick[0]!=0 || chanchoStick[1]!=0 || chanchoStick[2]!=0 || chanchoStick[3]!=0 ;
		if (any && !stickGesture_) { stickGesture_=true ; gestureSnap_=snapNow() ; }
		else if (!any && stickGesture_) {
			stickGesture_=false ;
			ParamSnap now=snapNow() ;
			if (!sameSnap(now,gestureSnap_)) pushParamSnap(gestureSnap_) ;
		}
	}
	if (chanchoStickTarget==(void *)(SampleInstrument *)current_) {   // (sinte o Sampler)
		int now[4] ; bool moved=false ;
		// ("se quedan": los valores de las cajas caminan mientras se empuja)
		if (chanchoStickMode==1) for (int k=0;k<4;k++) if (chanchoStick[k]!=0) moved=true ;
		for (int k=0;k<4;k++) { now[k]=int(chanchoStick[k]*64.0f) ; if (now[k]!=stickShown_[k]) moved=true ; }
		if (si->StickAnyOn()!=stickAnyShown_) moved=true ;   // (empezó o terminó de mover una caja)
		if (moved) {
			bool shown=gridMode_ ;   // (los recuadros de SINTE, o las cajas que mueve, en cualquier página)
			unsigned long t=System::GetInstance()->GetClock() ;
			if (!shown) { for (int k=0;k<4;k++) stickShown_[k]=now[k] ; }
			else if (t-stickDrawAt_>=66) {   // (unas 15 veces por segundo: cada repintada entera le quita aire al audio)
				stickDrawAt_=t ;
				for (int k=0;k<4;k++) stickShown_[k]=now[k] ;
				DrawView() ;
				return ;
			}
		}
	}
	// trk2als: MOD: el punto del LFO camina (unas 8 veces por segundo, no más)
	bool lfoCut=false ;   // en FILTRO: un LFO mueve el corte (se ve caminar)
	if (isSynth() && gridMode_ && pageCount_>0 && page_[1]<pageCount_ && !strcmp(pageName_[page_[1]],"FILTRO"))
		for (int k=0;k<2;k++)
			if (si->ModAmount(k,MD_CUT)) lfoCut=true ;
	if (isSynth() && gridMode_ && pageCount_>0 && page_[1]<pageCount_ &&
	    ((!strcmp(pageName_[page_[1]],"MOD") && modSrc_<2 && modAny(si,modSrc_)) || lfoCut)) {
		unsigned long t=System::GetInstance()->GetClock() ;
		if (t-modDrawAt_>=120) { modDrawAt_=t ; DrawView() ; return ; }
	}
	if (kitMode_ && gridMode_) {   // los pads que suenan, y el + de A sostenida
		unsigned long now=System::GetInstance()->GetClock() ;
		int lit=0, base=si->KitBase() ;
		for (int k=0;k<16;k++) { unsigned long h=si->PadHit(base+k) ; if (h && now>=h && now-h<160) lit|=1<<k ; }
		bool redraw=(lit!=kitLitShown_) ;
		if (padHoldAt_ && !padPlus_ && now-padHoldAt_>450) { padPlus_=true ; redraw=true ; }
		if (redraw) { kitLitShown_=lit ; DrawView() ; return ; }
	}
	// trk2als: redibujar si cambió algún valor automatizado (o la grabación).
	// Lo que se graba mientras se sostiene A va en Tick: aquí se está dibujando
	// (candado de dibujo) y grabar toma el del mezclador: en ese orden, con el
	// audio tomándolos al revés, se trababan
	{
		std::vector<int> now ;
		if (Player::GetInstance()->IsRunning()) {
			IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
			for (it->Begin();!it->IsDone();it->Next()) {
				UIField &f=it->CurrentItem() ;
				if (f.IsStatic()) continue ;
				FourCC id=((UIIntVarField &)f).GetVariableID() ;
				int av ;
				if (automatable(id) && autoGet(id,av) && !(touching_ && id==touchID_)) now.push_back(av) ;
			}
		}
		int rs=Player::GetInstance()->AutoRecState() ;
		if (tapPending_>=0) rs=0 ;
		if (rs==1) rs=(System::GetInstance()->GetClock()/250)%2 ? 1 : 3 ;   // parpadea
		// (a lo más unas 20 veces por segundo: una curva que se mueve en cada
		// rebanada redibujaba la pantalla a todo lo que daba)
		static unsigned long lastAuto=0 ;
		unsigned long t=System::GetInstance()->GetClock() ;
		if ((now!=autoShown_ && t-lastAuto>=50) || recShown_!=rs) {
			lastAuto=t ;
			DrawView() ;
			return ;
		}
	}
	if (tapPending_>=0) {
		Player *player=Player::GetInstance() ;
		if (!player->IsRunning()) { tapPending_=-1 ; songByTap_=false ; }
		else if (player->AutoRecState()==0) {   // ya pasó la precuenta: el uno
			int from=tapPending_ ;
			tapPending_=-1 ;
			int ra,rb ;
			si->SimplerRegion(ra,rb) ;
			markVar_.SetInt(from) ;
			startPreview(from,rb) ;
			slicePlay_=false ;
			tapPlay_=previewing_ ;
		}
	}
	// (el sinte no tiene cabezal: su "sample" es un segundo que da vueltas;
	// seguirlo redibujaba toda la pantalla a cada cuadro y le quitaba
	// tiempo al audio)
	int pos=isSynth()?-1:si->GetPlayPosition() ;
	int px=-1 ;
	if (pos>=wfFrom_ && wfTo_>wfFrom_ && pos<=wfTo_) {
		px=16+int((long long)(pos-wfFrom_)*(WF_BARS*8)/(wfTo_-wfFrom_)) ;
	}
	// editando marcas: el cabezal de la escucha
	if (previewing_) {
		int sp=Player::GetInstance()->GetStreamPosition() ;
		int ra,rb ;
		if (tapPlay_ && (sp==-1 || (sp>=0 && si->SimplerRegion(ra,rb) && sp>=rb))) {
			stopTapPlay() ;
			if (gridMode_) DrawView() ;   // la rejilla también es de figuras
			else { ClearShapes() ; drawWaveform() ; }
			return ;
		}
		if (sp==-1 && !tapPlay_) {
			previewing_=false ;
			slicePlay_=false ;
			px=-2 ;
		}
		if (sp>=0 && sp!=previewPos_) {
			previewPos_=sp ;
			px=-2 ;
		}
	}
	if (fxMode_) return ;   // trk2als: en FX no hay cabezal (sus tarjetas llevan su propio paso; esto repintaba a cada cuadro)
	if (px!=playheadPx_) {
		// trk2als: el cabezal, unas 12 veces por segundo: cada repintada es la
		// pantalla entera, y a 25 se llevaba un cuarto de núcleo (calor)
		static unsigned long headAt=0 ;
		unsigned long tn=System::GetInstance()->GetClock() ;
		if (tn-headAt<80) return ;
		headAt=tn ;
		if (gridMode_) DrawView() ;   // la rejilla también es de figuras
		else { ClearShapes() ; drawWaveform() ; }
	}
}

// trk2als: suena la nota (C3) con sus fades, sin clip: el fade in desde el
// inicio; el fade out, desde un poco antes de donde empieza a bajar
void InstrumentView::fadeAudition() {
	if (!current_ || current_->GetType()!=IT_SAMPLE) return ;
	if (clipSounding()) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	int hold=1000 ;
	if (fadeSel_==1) {
		int a,b ;
		SoundSource *src=si->currentSource() ;
		if (src && si->SimplerRegion(a,b)) {
			int rate=src->GetSampleRate(-1) ;
			int from=b-int((si->GetSimpler(SIP_S_FOUT)+600)*(rate/1000.0f)) ;
			if (from>a) si->AuditionFrom(from) ;
			hold=si->GetSimpler(SIP_S_FOUT)+800 ;   // que alcance a oírse entero
		}
	}
	envAudition(hold) ;
}

// la pista ya suena con las notas de su clip: ahí se oye el cambio, no hace
// falta (ni conviene) tocarle una nota encima
bool InstrumentView::clipSounding() {
	Player *player=Player::GetInstance() ;
	if (!player->IsRunning()) return false ;
	int ch=viewData_->songX_ ;
	if (ch<0 || ch>=SONG_CHANNEL_COUNT) return false ;
	if (player->ClipTickPos(ch)<0) return false ;
	unsigned char c=viewData_->currentPlayChain_[ch] ;
	if (c>=CLIP_COUNT) return false ;
	return !viewData_->song_->clips_->Get(c).notes.empty() ;
}

// trk2als: los pads XY abajo de la onda: en la pestaña SAMPLER (no en AMP / ENV)
bool InstrumentView::padsHere() {
	if (!palancasHere() || strcmp(pageName_[page_[1]],"SAMPLER") || envEdit_ || filtEdit_ || fadeEdit_ || !showPads()) return false ;
	if (waveEdit_) return waveRow_==0 ;
	return shownRow()<=0 ;
}

FourCC InstrumentView::envID(int part) {
	static const FourCC amp[4]={SIP_S_ATK,SIP_S_DEC,SIP_S_SUS,SIP_S_REL} ;
	static const FourCC flt[4]={SIP_S_FATK,SIP_S_FDEC,SIP_S_FSUS,SIP_S_FREL} ;
	if (part<0) part=0 ;
	if (!envFilter_ && isAcidSynth()) {   // trk2als: el acid: DECAY · ACENTO · SLIDE · ONDA
		static const FourCC acid[4]={SIP_S_ADEC,SIP_S_AACC,SIP_S_ASLD,SIP_S_AWAV} ;
		return acid[part>3?3:part] ;
	}
	if (part==4 && !envFilter_ && isSynth()) return SIP_S_SCOLOR ;   // el sinte: COLOR, la quinta parte
	if (part>3) part=3 ;
	return envFilter_?flt[part]:amp[part] ;
}

void InstrumentView::envNoteOff() {
	if (!envOffAt_) return ;
	envOffAt_=0 ;
	MixerService *ms=MixerService::GetInstance() ;
	ms->Lock() ;
	Player::GetInstance()->LiveNoteOff(envCh_,envNote_) ;
	ms->Unlock() ;
}

// suena la nota (C3) un segundo y se suelta: se oyen el sustain y el release
void InstrumentView::envAudition(int holdMs) {
	if (!current_ || current_->GetType()!=IT_SAMPLE) return ;
	if (!View::AuditionOn()) return ;   // L2 las apagó
	if (clipSounding()) return ;
	// el sinte: si la nota de prueba sigue sonando, mover sus macros (o
	// mantener la tecla) no la vuelve a tocar: se queda sonando mientras
	// cambia, como girar una perilla con la tecla apretada. Volver a tocarla
	// a cada repetición (30 veces por segundo) eran los tronidos. Solo las
	// envolventes, con un toque suelto, la reinician para oír el cambio
	{
		unsigned long now=System::GetInstance()->GetClock() ;
		int ch=viewData_->songX_ ;
		if (ch<0 || ch>=SONG_CHANNEL_COUNT) ch=0 ;
		bool repeat=(now-audAt_<150) ;
		audAt_=now ;
		if (isSynth() && envOffAt_ && envCh_==ch && now<envOffAt_) {
			FourCC f=envEdit_?envID(envSel_):focusID(*this) ;
			bool envParam=(f==SIP_S_ATK || f==SIP_S_DEC || f==SIP_S_SUS || f==SIP_S_REL ||
			               f==SIP_S_FATK || f==SIP_S_FDEC || f==SIP_S_FSUS || f==SIP_S_FREL) ;
			if (!envParam || repeat) { envOffAt_=now+holdMs ; return ; }
		}
	}
	if (previewing_) stopPreview() ;
	envNoteOff() ;
	int ch=viewData_->songX_ ;
	if (ch<0 || ch>=SONG_CHANNEL_COUNT) ch=0 ;
	envCh_=ch ;
	SampleInstrument *asi=(SampleInstrument *)current_ ;
	envNote_=(!sfMode_ && asi->GetSimpler(SIP_S_MODE)==SM_SLICE)?36:60 ;
	MixerService *ms=MixerService::GetInstance() ;
	ms->Lock() ;
	Player::GetInstance()->LiveNoteOn(ch,current_,envNote_,100) ;
	ms->Unlock() ;
	envOffAt_=System::GetInstance()->GetClock()+holdMs ;
}

// trk2als: multicapa: suena la zona elegida, en su nota (medio segundo)
void InstrumentView::zoneAudition() {
	if (!current_ || current_->GetType()!=IT_SAMPLE) return ;
	if (!View::AuditionOn()) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	const std::vector<ZoneSource::Zone> &zones=si->Zones() ;
	if (zoneSel_<0 || zoneSel_>=int(zones.size())) return ;
	if (clipSounding()) return ;
	if (previewing_) stopPreview() ;
	envNoteOff() ;
	const ZoneSource::Zone &z=zones[zoneSel_] ;
	int note=z.root ;
	if (note<z.lo || note>z.hi) note=(z.lo+z.hi)/2 ;
	int ch=viewData_->songX_ ;
	if (ch<0 || ch>=SONG_CHANNEL_COUNT) ch=0 ;
	envCh_=ch ;
	envNote_=note ;
	MixerService *ms=MixerService::GetInstance() ;
	ms->Lock() ;
	Player::GetInstance()->LiveNoteOn(ch,current_,envNote_,100) ;
	ms->Unlock() ;
	envOffAt_=System::GetInstance()->GetClock()+600 ;
}

// el mapa de zonas: ← → de zona en zona (suena), A la vuelve a tocar, ↑ ↓ el
// otro dibujo. Nada se edita aquí
bool InstrumentView::processZoneEdit(unsigned short mask,bool pressed) {
	bool ok=current_ && current_->GetType()==IT_SAMPLE && gridMode_ && sfMode_ && ((SampleInstrument *)current_)->IsZoned() ;
	if (!ok) { zoneEdit_=false ; return false ; }
	const unsigned short arrows=EPBM_UP|EPBM_DOWN|EPBM_LEFT|EPBM_RIGHT ;
	if ((mask&(EPBM_SELECT|EPBM_R)) && (mask&arrows) && !(mask&EPBM_B)) {   // cambiar de pantalla: sale
		envNoteOff() ;
		zoneEdit_=false ;
		return false ;
	}
	if (mask&EPBM_SELECT) return false ;
	if (!pressed) return true ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	int n=int(si->Zones().size()) ;
	if (mask==EPBM_UP || mask==EPBM_DOWN) { hopDrawing(mask==EPBM_DOWN?1:-1) ; return true ; }
	if (mask==EPBM_LEFT || mask==EPBM_RIGHT) {
		int z=zoneSel_+((mask==EPBM_RIGHT)?1:-1) ;
		if (z<0) z=0 ;
		if (z>n-1) z=n-1 ;
		if (z!=zoneSel_) { zoneSel_=z ; zoneAudition() ; isDirty_=true ; }
		return true ;
	}
	if (mask==EPBM_A) { zoneAudition() ; isDirty_=true ; return true ; }
	if (mask==EPBM_START) {
		envNoteOff() ;
		Player::GetInstance()->EditorStart(viewData_->songX_,viewData_->songY_+viewData_->songOffset_) ;
		isDirty_=true ;
		return true ;
	}
	return true ;
}

// una nota -> su lugar en un teclado de teclas blancas iguales
static float keyPos(int note) {
	static const float off[12]={0,0.5f,1,1.5f,2,3,3.5f,4,4.5f,5,5.5f,6} ;
	return (note/12)*7+off[note%12] ;
}

void InstrumentView::drawZones(SampleInstrument *si,int X,int Y,int W,int H) {
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL), dim=Mix(bg,fg,50) ;
	const std::vector<ZoneSource::Zone> &zones=si->Zones() ;
	if (zones.empty()) return ;
	if (zoneSel_<0 || zoneSel_>=int(zones.size())) {   // la de la última nota (o la del C3)
		int last=si->LastNote() ;
		if (last<0) last=60 ;
		int best=1000 ;
		for (size_t i=0;i<zones.size();i++) {
			int d=(last<zones[i].lo)?zones[i].lo-last:(last>zones[i].hi)?last-zones[i].hi:0 ;
			if (d<best) { best=d ; zoneSel_=int(i) ; }
		}
	}
	const ZoneSource::Zone &sel=zones[zoneSel_] ;
	// (el mapa solo en ZONAS; en AMP y FILTRO, la onda entera con su envolvente)
	bool map=!strcmp(pageName_[page_[1]],"SAMPLER") ;
	const int WH=map?H-144:H ;                 // la onda de la zona
	const int IY=Y+WH+6, BY=IY+24, BH=30, KY=BY+BH+6, KH=Y+H-KY ;
	SoundSource *zs=sel.src ;
	if (zs) {
		int size=zs->GetSize(-1) ;
		short *data=(short *)zs->GetSampleBuffer(-1) ;
		int channels=zs->GetChannelCount(-1) ;
		if (size>0 && data && channels>=1) {
			int key=-1000-zoneSel_ ;
			if (key!=wfSample_ || size!=wfSize_ || wfFrom_!=0 || wfTo_!=size) {
				for (int b=0;b<WF_BARS;b++) {
					int from=int((long long)size*b/WF_BARS), to=int((long long)size*(b+1)/WF_BARS) ;
					int step=(to-from)/200+1, peak=0 ;
					for (int i=from;i<to;i+=step) { int v=data[i*channels] ; if (v<0) v=-v ; if (v>peak) peak=v ; }
					wfPeaks_[b]=(unsigned char)(peak>>7) ;
				}
				wfSample_=key ; wfSize_=size ; wfFrom_=0 ; wfTo_=size ;
			}
			drawSimplerWave(si,X,Y,W,WH,size,zs) ;
		}
	}
	if (!map) return ;
	{   // qué zona es
		char t[24] ;
		snprintf(t,sizeof(t),"ZONA %d/%d",zoneSel_+1,int(zones.size())) ;
		DrawText(X+4,IY,t,fg,1) ;
		int tx=X+4+16*(int(strlen(t))+1) ;
		std::string r=padNoteName(sel.lo)+"-"+padNoteName(sel.hi) ;
		DrawText(tx,IY,r.c_str(),dim,1) ;
		tx+=16*(int(r.size())+2) ;
		std::string nn=std::string("nota ")+padNoteName(sel.root>=0?sel.root:sel.lo) ;
		DrawText(tx,IY,nn.c_str(),dim,1) ;
		tx+=16*(int(nn.size())+2) ;
		if (sel.loopStart>=0 && tx+64<=X+W) DrawText(tx,IY,"loop",dim,1) ;
	}
	// el teclado: de la zona más grave a la más aguda, en octavas completas
	int lo=127, hi=0 ;
	for (size_t i=0;i<zones.size();i++) { if (zones[i].lo<lo) lo=zones[i].lo ; if (zones[i].hi>hi) hi=zones[i].hi ; }
	if (lo<12) lo=12 ;
	if (hi>107) hi=107 ;
	if (hi<lo) hi=lo ;
	int o0=lo/12, o1=hi/12 ;
	while (o1-o0<2) { if (o0>1) o0-- ; else o1++ ; }
	int nWhite=(o1-o0+1)*7 ;
	float KW=float(W)/nWhite ;
	float base=o0*7 ;
	for (size_t i=0;i<zones.size();i++) {   // las zonas, encima de sus teclas
		const ZoneSource::Zone &z=zones[i] ;
		int zl=z.lo<o0*12?o0*12:z.lo, zh=z.hi>o1*12+11?o1*12+11:z.hi ;
		if (zh<zl) continue ;
		int x0=X+int((keyPos(zl)-base)*KW), x1=X+int((keyPos(zh)+((zh%12==4 || zh%12==11)?1.0f:0.5f)-base)*KW) ;
		int w=x1-x0-3 ;
		if (w<3) w=3 ;
		bool on=(int(i)==zoneSel_) ;
		FillRect(x0,BY,w,BH,on?fg:Mix(bg,fg,22),5) ;
		std::string nm=padNoteName(z.root>=0?z.root:z.lo) ;
		if (16*int(nm.size())+6<=w) DrawText(x0+(w-16*int(nm.size()))/2,BY+7,nm.c_str(),on?bg:fg,1) ;
	}
	int litNote=sel.root ;
	if (litNote<sel.lo || litNote>sel.hi) litNote=(sel.lo+sel.hi)/2 ;
	// el teclado, simple: una tira clara, las negras encima y una rayita en
	// cada do (sin contorno tecla por tecla)
	FillRect(X,KY,W,KH,bg,4) ;
	for (int k=0;k<nWhite;k++) {
		int m=k%7 ;
		if (m==2 || m==6) continue ;   // entre mi-fa y si-do no hay negra
		int x0=X+int((k+0.68f)*KW), w=int(KW*0.64f) ;
		FillRect(x0,KY,w<3?3:w,KH/2,fg,1) ;
	}
	for (int o=o0+1;o<=o1;o++) FillRect(X+int((o-o0)*7*KW)-1,KY,2,KH,Mix(bg,fg,35),0) ;
	if (litNote>=o0*12 && litNote<=o1*12+11) {   // la nota que suena al probar
		float p=keyPos(litNote)-base ;
		bool black=(litNote%12==1 || litNote%12==3 || litNote%12==6 || litNote%12==8 || litNote%12==10) ;
		int x0=X+int((black?p+0.18f:p)*KW)+2, w=int(KW*(black?0.64f:1.0f))-5 ;
		if (w<3) w=3 ;
		FillRect(x0,black?KY+KH/2-16:KY+KH-16,w,12,ColorOf(CD_PLAY),3) ;
	}
	for (int o=o0;o<=o1;o++) {   // las octavas, con letra de la normal (muchas: una sí y una no)
		if (o1-o0>3 && o%2!=0) continue ;
		char t[8] ;
		snprintf(t,sizeof(t),"C%d",o-2) ;   // 36 = C1, como en Live
		int x0=X+int((o-o0)*7*KW)+2 ;
		if (x0+36<=X+W) DrawText(x0+4,KY+KH-20,t,dim,1) ;
	}
}

// true si la tecla se usó aquí
bool InstrumentView::processEnvEdit(unsigned short mask,bool pressed) {
	bool ok=current_ && current_->GetType()==IT_SAMPLE && gridMode_ && !kitMode_ && !audioMode_ ;
	if (ok && !envFilter_ && !sfMode_ && ((SampleInstrument *)current_)->GetSimpler(SIP_S_MODE)==SM_ONESHOT) ok=false ;
	if (!ok) { envNoteOff() ; envEdit_=false ; filtEdit_=false ; return false ; }
	const unsigned short arrows=EPBM_UP|EPBM_DOWN|EPBM_LEFT|EPBM_RIGHT ;
	if ((mask&(EPBM_SELECT|EPBM_R)) && (mask&arrows) && !(mask&EPBM_B)) {   // cambiar de pantalla: sale
		envNoteOff() ;
		envEdit_=false ; filtEdit_=false ;
		return false ;
	}
	SampleInstrument *si=(SampleInstrument *)current_ ;
	if (pressed && (mask==EPBM_UP || mask==EPBM_DOWN)) {   // ↑ / ↓: el otro dibujo, sin salir
		hopDrawing(mask==EPBM_DOWN?1:-1) ;
		return true ;
	}
	if (!pressed) {
		// L o R solos (tocar y soltar): la parte anterior / la siguiente, y suena
		if (pageTap_ && mask==0) {
			envSel_+=pageTap_ ;
			if (envSel_<0) envSel_=0 ;
			int last=(!envFilter_ && isSynth() && !isAcidSynth())?4:3 ;   // (el sinte: después del release, COLOR; el acid: cuatro)
			if (envSel_>last) envSel_=last ;
			pageTap_=0 ;
			envAudition() ;
		}
		isDirty_=true ;
		return true ;
	}
	pageTap_=(mask==EPBM_L)?-1:(mask==EPBM_R)?1:0 ;
	isDirty_=true ;
	if (mask==EPBM_START) { envNoteOff() ; Player::GetInstance()->EditorStart(viewData_->songX_,viewData_->songY_+viewData_->songOffset_) ; isDirty_=true ; return true ; }   // play / stop, como en todas las pantallas
	// trk2als: el acid: L / R eligen (DECAY, ACENTO, SLIDE, ONDA) y las flechas
	// lo mueven (con A, fino); la ONDA cambia de sierra a cuadrada
	if (!envFilter_ && isAcidSynth()) {
		if (envSel_>3) envSel_=3 ;
		if (mask&(EPBM_LEFT|EPBM_RIGHT|EPBM_UP|EPBM_DOWN)) {
			FourCC id=envID(envSel_) ;
			Variable *v=si->FindVariable(id) ;
			int cur=v->GetInt() ;
			int dir=(mask&(EPBM_RIGHT|EPBM_UP))?1:-1 ;
			int nv ;
			if (id==SIP_S_AWAV) nv=dir>0?1:0 ;
			else {
				nv=cur+dir*((mask&EPBM_A)?1:(drawRep_<4?2:6)) ;
				if (nv<0) nv=0 ;
				if (nv>100) nv=100 ;
			}
			if (nv!=cur) {
				v->SetInt(nv) ;
				drawCapture(id,cur) ;
				char msg[32] ;
				if (id==SIP_S_AWAV) snprintf(msg,sizeof(msg),"onda %s",nv?"cuadrada":"sierra") ;
				else snprintf(msg,sizeof(msg),"%s %d",id==SIP_S_ADEC?"decay":id==SIP_S_AACC?"acento":"slide",nv) ;
				View::SetNotification(msg) ;
				envAudition() ;
			}
		}
		return true ;
	}
	// (aquí no hay B + L / B + R: L y R ya eligen la parte y A la mueve)
	// como en la onda y el filtro: las flechas mueven lo que se ve (el tiempo
	// de la parte elegida); A + arriba / abajo le da forma (el sustain)
	if (mask==EPBM_LEFT || mask==EPBM_RIGHT || ((mask&EPBM_A) && !(mask&EPBM_B))) {
		bool changed=false ;
		if ((mask&(EPBM_LEFT|EPBM_RIGHT)) && envSel_==4) {   // COLOR: cuánto cierra el brillo
			Variable *v=si->FindVariable(SIP_S_SCOLOR) ;
			int cur=v->GetInt() ;
			int nv=cur+((mask&EPBM_RIGHT)?1:-1)*((mask&EPBM_A)?1:(drawRep_<4?2:6)) ;
			if (nv<0) nv=0 ;
			if (nv>100) nv=100 ;
			v->SetInt(nv) ;
			drawCapture(SIP_S_SCOLOR,cur) ;
			char msg[32] ;
			snprintf(msg,sizeof(msg),"color %d%%",nv) ;
			View::SetNotification(msg) ;
			changed=true ;
		} else if ((mask&(EPBM_LEFT|EPBM_RIGHT)) && envSel_!=2) {   // el tiempo de esa parte
			Variable *v=si->FindVariable(envID(envSel_)) ;
			int cur=v->GetInt() ;
			// las flechas solas: rápido; con A: fino
			int step=(mask&EPBM_A)?((cur>=2000)?100:(cur>=500)?50:(cur>=100)?10:5)
			                      :((cur>=2000)?500:(cur>=500)?200:(cur>=100)?50:20) ;
			int nv=cur+((mask&EPBM_RIGHT)?step:-step) ;
			int max=(envSel_==0)?5000:10000 ;
			if (nv<0) nv=0 ;
			if (nv>max) nv=max ;
			v->SetInt(nv) ;
			drawCapture(envID(envSel_),cur) ;
			changed=true ;
		} else if ((mask&(EPBM_UP|EPBM_DOWN)) && (mask&EPBM_A)) {
			// el nivel: solo el sustain tiene altura
			int d=((mask&EPBM_UP)?1:-1)*(drawRep_<4?1:3) ;   // fino, y al mantener acelera
			if (envSel_==2) {
				Variable *v=si->FindVariable(envID(2)) ;
				int was=v->GetInt() ;
				int nv=was+d ;
				if (nv<-60) nv=-60 ;
				if (nv>0) nv=0 ;
				v->SetInt(nv) ;
				drawCapture(envID(2),was) ;
				changed=true ;
			}   // (ENV, cuánto mueve la envolvente al filtro, se queda en su caja)
		}
		if (changed) envAudition() ;
		return true ;
	}
	return true ;   // lo demás no hace nada hasta salir con Select
}

// true si la tecla se usó aquí
bool InstrumentView::processFadeEdit(unsigned short mask,bool pressed) {
	if (!current_ || current_->GetType()!=IT_SAMPLE || !gridMode_ ||
	    ((SampleInstrument *)current_)->GetSimpler(SIP_S_MODE)!=SM_ONESHOT) {
		fadeEdit_=false ;
		return false ;
	}
	const unsigned short arrows=EPBM_UP|EPBM_DOWN|EPBM_LEFT|EPBM_RIGHT ;
	if ((mask&(EPBM_SELECT|EPBM_R)) && (mask&arrows) && !(mask&EPBM_B)) {   // cambiar de pantalla: sale
		fadeEdit_=false ;
		return false ;
	}
	SampleInstrument *si=(SampleInstrument *)current_ ;
	if (!pressed) {
		// L o R solos (tocar y soltar): elegir el fade, y suena
		if (pageTap_ && mask==0) {
			fadeSel_=(pageTap_<0)?0:1 ;
			pageTap_=0 ;
			fadeAudition() ;
		}
		isDirty_=true ;
		return true ;
	}
	pageTap_=(mask==EPBM_L)?-1:(mask==EPBM_R)?1:0 ;
	isDirty_=true ;
	if (mask==EPBM_START) { fadeAudition() ; return true ; }
	// A + ← → mueve el fade elegido (L / R), y va sonando
	if ((mask&EPBM_A) && !(mask&EPBM_B)) {
		if (mask&(EPBM_LEFT|EPBM_RIGHT)) {
			Variable *v=si->FindVariable(fadeSel_?SIP_S_FOUT:SIP_S_FIN) ;
			int cur=v->GetInt() ;
			int step=(cur>=500)?50:(cur>=100)?10:5 ;   // más fino abajo
			// el fade out, al revés: ← lo alarga (su inicio se va a la izquierda,
			// como se ve en la curva) y → lo acorta
			bool more=fadeSel_?((mask&EPBM_LEFT)!=0):((mask&EPBM_RIGHT)!=0) ;
			int nv=cur+(more?step:-step) ;
			if (nv<0) nv=0 ;
			if (nv>2000) nv=2000 ;
			v->SetInt(nv) ;
			fadeAudition() ;
		}
		return true ;
	}
	return true ;   // lo demás no hace nada hasta salir con Select
}

void InstrumentView::OnFocus() {
	fadeEdit_=false ;
	padsShown_=false ;   // trk2als: al llegar, solo la onda (↑ en el dibujo: con los pads)
	if (fxMode_) { fxMode_=false ; page_[1]=fxInstrPage_ ; }   // (y en el instrumento, no en sus FX)
	InsertFx::Watch(-1) ;
	envNoteOff() ;
	envEdit_=false ; filtEdit_=false ; zoneEdit_=false ; synthEdit_=false ; outEdit_=false ; modEdit_=false ; palEdit_=false ;
	bool fromCurve=(viewData_->curveFocus_!=0) ;
	if (viewData_->curveFocus_) {   // vuelve de su curva: el foco en ese parámetro
		lastFocusID_=viewData_->curveFocus_ ;
		viewData_->curveFocus_=0 ;
	}
	onInstrumentChange();
	// trk2als: kit: vienes del clip: en el pad de la fila donde estabas
	if (kitMode_ && current_ && viewData_->kitPitch_>=0 && viewData_->kitPitchCh_==viewData_->songX_) {
		int sel=viewData_->kitPitch_-((SampleInstrument *)current_)->KitBase() ;
		if (sel>=0 && sel<16 && sel!=padSelVar_.GetInt()) { padSelVar_.SetInt(sel) ; kitSync() ; }
	}
	// ... y de vuelta: el clip se abre en la fila del pad que dejes aquí
	viewData_->kitPitch_=kitMode_?padNote():-1 ; viewData_->kitPitchCh_=viewData_->songX_ ;
	// trk2als: al Sampler se llega parado en su dibujo (la onda, o la
	// envolvente de la pestaña): lo fuerte se edita ahí; Select abre las cajas.
	// (De regreso de una curva se queda en la caja de ese parámetro)
	int back=fromCurve?curveFromDraw_:0 ;
	curveFromDraw_=0 ;
	boxMode_=fromCurve && !back ;   // (si se fue desde el dibujo, vuelve al dibujo)
	// un sinte recién creado (navegador: Sinte): de entrada su dibujo, en el motor
	bool welcome=freshSynth_ && isSynth() ;
	freshSynth_=false ;
	if (welcome) {
		if (page_[1]!=0) { page_[1]=0 ; lastFocusID_=0 ; onInstrumentChange() ; }
		boxMode_=false ;
	}
	autoDraw() ;
	if (welcome && synthEdit_) synthBox_=SIP_S_SENG ;
	if (back>=10 && filtEdit_) {   // era la envolvente del filtro
		filtEdit_=false ;
		envEdit_=true ; envFilter_=true ; envSel_=back-10 ;
	} else if (back>=10 && envEdit_) envSel_=back-10 ;
	else if (back==2 && filtEdit_ && (lastFocusID_==SIP_S_FQ || lastFocusID_==SIP_S_FTYPE)) filtBox_=lastFocusID_ ;
	// trk2als: desde la mixer (A en FX 1 / FX 2): directo a esa tarjeta
	if (viewData_->fxOpenSlot_<0) { viewData_->fxFromMixer_=false ; viewData_->fxChainOverride_=-1 ; if (g_fxNameChain>=SONG_CHANNEL_COUNT) g_fxNameChain=0 ; }   // (se llegó de otro lado)
	if (viewData_->fxOpenSlot_>=0) {
		int s=viewData_->fxOpenSlot_>1?1:viewData_->fxOpenSlot_ ;
		viewData_->fxOpenSlot_=-1 ;
		if (simplerView_ || audioMode_) {
			setFxMode(true) ;
			page_[1]=s ;
			lastFocusID_=FX_TYPE_ID(s) ;
			onInstrumentChange() ;
			isDirty_=true ;
			if (viewData_->fxChainOverride_>=0) View::SetNotification("FX del MASTER · R+< regresa") ;
		} else View::SetNotification("este instrumento no tiene FX") ;
	}
}

void InstrumentView::autoDraw() {
	if (boxMode_ || drawEditing() || !gridMode_ || kitMode_ || audioMode_) return ;
	toggleDraw() ;
}

// trk2als: el instrumento de .sf2 del sample actual pasa a zonas
void InstrumentView::convertSf2(bool refresh) {
	sf2Pending_=false ;
	if (!current_ || current_->GetType()!=IT_SAMPLE) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	int idx=si->GetSampleIndex() ;
	SoundSource *src=(idx>=0)?SamplePool::GetInstance()->GetSource(idx):0 ;
	if (!src || !src->IsMulti()) return ;
	SoundFontPreset *sp=(SoundFontPreset *)src ;
	std::string msg ;
	bool ok=SF2ImportRaw(sp->GetPath(),sp->GetPresetID(),si,msg) ;
	char buf[64] ;
	if (ok) snprintf(buf,sizeof(buf),"%s: %d zonas",msg.c_str(),si->ZoneCount()) ;
	else snprintf(buf,sizeof(buf),"%s",msg.c_str()) ;
	View::SetNotification(buf) ;
	lastSampleIdx_=si->GetSampleIndex() ;
	if (refresh) onInstrumentChange() ;
	isDirty_=true ;
}

void InstrumentView::Update(Observable &o,I_ObservableData *d) {
	if (padBusy_) return ;   // trk2als: el kit se está reescribiendo
	onInstrumentChange() ;
}

/************************************************************
 trk2als: presets del Sampler
 ************************************************************/

void InstrumentView::openPresetLoad() {
	PresetDialog *pd=new PresetDialog(*this) ;
	// trk2als: como en la cabecera de la pista: A lanza y entra en el 1
	SoundLauncher *l=SoundLauncher::Current() ;
	if (l && current_ && current_->GetType()==IT_SAMPLE) {
		l->Open(viewData_->currentInstrument_,this) ;
		pd->SetLauncher(l) ;
	}
	DoModal(pd,PresetLoadCallback) ;
}

void InstrumentView::OnBrowserClosed(bool kit) {
	lastFocusID_=kit?IV_PADSEL:IV_PRESET_LOAD ;
	padShown_=-1 ;
	onInstrumentChange() ;
	isDirty_=true ;
}

void InstrumentView::LaunchBefore(int,int track,bool) {
	padBusy_=true ;   // el kit se reescribe: los campos no se reconstruyen a medias
	if (track>=0) Player::GetInstance()->HoldTrack(track,true) ;
}

void InstrumentView::LaunchAfter(int instrument,int track,const std::string &name,bool ok) {
	if (track>=0) Player::GetInstance()->HoldTrack(track,false) ;
	padBusy_=false ;
	if (instrument==viewData_->currentInstrument_) {
		padShown_=-1 ;
		onInstrumentChange() ;
	}
	if (ok && !HasModal()) {
		if (!browseMsg_.empty() && name==browseName_) View::SetNotification(browseMsg_.c_str()) ;   // (Select + ↑ ↓: cuál es)
		else View::SetNotification((SoundLauncher::DisplayName(name)+" cargado").c_str()) ;
	}
	isDirty_=true ;
}

// trk2als: la primera pantalla del instrumento (SINTE / SAMPLER / ZONAS), en
// el dibujo o en sus cajas. Ahí Select + ↑ ↓ cambia de sonido
bool InstrumentView::firstScreen() {
	if (!tabsFijas() || HasModal() || fxMode_) return false ;
	int tp[10], tr[10] ;
	const char *tn[10] ;
	int n=fixedTabs(tp,tr,tn) ;
	return n>0 && fixedTabNow(tp,tr,n)==0 ;
}

// trk2als: los botones llegan con el candado del audio puesto (así venía de
// LGPT); leer la tarjeta con él puesto deja al audio sin turno (se cortaba).
// Esto lo suelta mientras dura y lo vuelve a poner al salir
struct SinCandado {
	int n ;
	SinCandado() { n=MixerService::GetInstance()->ReleaseAll() ; }
	~SinCandado() { MixerService::GetInstance()->Reacquire(n) ; }
} ;

void InstrumentView::browseSimilar(int dir) {
	SampleInstrument *si=(SampleInstrument *)current_ ;
	SoundLauncher *l=SoundLauncher::Current() ;
	if (!si || !l) return ;
	SinCandado libre ;   // (la lista se lee de la tarjeta: el audio sigue mientras)
	gesturePending_=false ;   // (el cambio entra después: no es un gesto de cajas)
	int kind=isSynth()?InstrumentPresets::PK_SYNTH:si->IsKit()?InstrumentPresets::PK_KIT:(si->IsZoned()?InstrumentPresets::PK_MULTI:InstrumentPresets::PK_SAMPLE) ;
	l->Open(viewData_->currentInstrument_,this) ;
	bool racha=(browseSeq_>=0 && browseSeq_==undoSeq_ && !soundUndo_.empty() && soundUndo_.back().instr==current_) ;
	std::string cur=racha?browseName_:l->LaunchCurrent() ;
	int tag=cur.empty()?-1:InstrumentPresets::TagOf(cur) ;
	if (tag<0) { Variable *tv=si->FindVariable(SIP_S_TAG) ; tag=tv?tv->GetInt():InstrumentPresets::TAG_OTHER ; }
	// solo los de su misma etiqueta. Se lee la tarjeta una sola vez por racha
	// (leerla en cada salto trababa el audio) y la lista no cambia mientras se busca
	if (!racha || browseList_.empty()) {
		if (kind==InstrumentPresets::PK_KIT) InstrumentPresets::ListKits(browseList_) ;   // (los kits: todos, sin etiqueta)
		else InstrumentPresets::ListByTag(tag,kind,browseList_) ;
		browseTagN_=(int)browseList_.size() ;
	}
	std::vector<std::string> &all=browseList_ ;
	int nTag=browseTagN_ ;
	if (all.empty()) { std::string m=kind==InstrumentPresets::PK_KIT?std::string("no hay kits"):std::string("no hay sonidos ")+InstrumentPresets::TagName(tag) ; View::SetNotification(m.c_str()) ; return ; }
	int n=(int)all.size(), pos=-1 ;
	for (int i=0;i<n;i++) if (all[i]==cur) { pos=i ; break ; }
	if (pos<0 && !cur.empty()) {
		// (un proyecto que se abrió: Chancho solo sabe el nombre de la pista,
		// a veces cortado; se busca el sonido que se llama así)
		std::string c=cur ;
		for (size_t q=0;q<c.size();q++) c[q]=tolower((unsigned char)c[q]) ;
		for (int i=0;i<n && pos<0;i++) {
			std::string d=SoundLauncher::DisplayName(all[i]) ;
			for (size_t q=0;q<d.size();q++) d[q]=tolower((unsigned char)d[q]) ;
			if (d==c || (c.size()>=4 && d.compare(0,c.size(),c)==0)) { pos=i ; cur=all[i] ; }
		}
	}
	int t=(pos<0)?(dir>0?0:n-1):((pos+dir)%n+n)%n ;
	bool same=(all[t]==cur) ;   // (el único de su etiqueta: se dice cuál es y ya)
	if (!racha && !same) {   // lo de antes de buscar: un paso de deshacer
		SoundSnap s ;
		s.instr=current_ ;
		InstrumentPresets::Capture(si,s.s,ownerTrack(viewData_)) ;   // (con los FX y envíos de la pista)
		s.name=l->LaunchCurrent() ;
		s.seq=++undoSeq_ ;
		soundUndo_.push_back(s) ;
		viewData_->UndoDid(ViewData::U_INSTR,s.seq,viewData_->currentInstrument_) ;   // trk2als: (el deshacer global)
		if (kitMode_) kitSkipNext_=true ;   // (el kit nuevo ya es este paso: los pads no cuentan otro)
		if (soundUndo_.size()>32) soundUndo_.erase(soundUndo_.begin()) ;
		soundRedo_.clear() ;
		browseSeq_=undoSeq_ ;
	}
	browseName_=all[t] ;
	int tg=InstrumentPresets::TagOf(all[t]) ;
	int k=(t<nTag)?t+1:0, of=(t<nTag)?nTag:0 ;
	char msg[96] ;
	if (kind==InstrumentPresets::PK_KIT) snprintf(msg,sizeof(msg),"kit · %s · %d de %d",SoundLauncher::DisplayName(all[t]).c_str(),t+1,n) ;
	else if (of) snprintf(msg,sizeof(msg),"%s · %s · %d de %d",InstrumentPresets::TagName(tg<0?InstrumentPresets::TAG_OTHER:tg),
	                 SoundLauncher::DisplayName(all[t]).c_str(),k,of) ;
	else snprintf(msg,sizeof(msg),"%s · %s",InstrumentPresets::TagName(tg<0?InstrumentPresets::TAG_OTHER:tg),
	              SoundLauncher::DisplayName(all[t]).c_str()) ;
	browseMsg_=msg ;
	// trk2als: no se carga en cada salto (se trababa el audio): se lanza cuando
	// se deja de buscar un momento; entra con el lanzador (en el 1 si suena)
	if (same) { View::SetNotification(msg) ; isDirty_=true ; return ; }
	std::string wait=std::string(msg)+" ..." ;
	View::SetNotification(wait.c_str()) ;
	browsePending_=all[t] ;
	browseAt_=System::GetInstance()->GetClock() ;
	browseFor_=viewData_->currentInstrument_ ;
	isDirty_=true ;
}

static std::string padAbbrev(const std::string &name) ;

// trk2als: los .wav de la Librería (se leen de la tarjeta una vez)
static void libWavsIn(const std::string &dir,std::vector<std::string> &out,int depth) {
	if (depth>6 || out.size()>20000) return ;
	I_Dir *d=FileSystem::GetInstance()->Open(dir.c_str()) ;
	if (!d) return ;
	d->GetContent((char *)"*") ;
	IteratorPtr<Path> it(d->GetIterator()) ;
	std::vector<std::string> sub ;
	for (it->Begin();!it->IsDone();it->Next()) {
		Path p=it->CurrentItem() ;
		std::string n=p.GetName() ;
		if (n.empty() || n[0]=='.') continue ;
		if (p.IsDirectory()) sub.push_back(p.GetPath()) ;
		else if (p.Matches("*.wav") || p.Matches("*.WAV")) out.push_back(p.GetPath()) ;
	}
	delete d ;
	std::sort(sub.begin(),sub.end()) ;
	for (size_t i=0;i<sub.size();i++) libWavsIn(sub[i],out,depth+1) ;
}

static std::string leafNoExt(const std::string &path) {
	size_t sl=path.rfind('/') ;
	std::string n=sl==std::string::npos?path:path.substr(sl+1) ;
	size_t dot=n.rfind('.') ;
	return dot==std::string::npos?n:n.substr(0,dot) ;
}

// Select + ↑ ↓ con la cruz en un pad: otro one shot del mismo tipo (KCK, SNA...)
// de la Librería; se oye al pasar y entra al pad cuando se deja de buscar
void InstrumentView::browsePadSimilar(int dir) {
	SampleInstrument *si=(SampleInstrument *)current_ ;
	if (!si) return ;
	int note=padNote() ;
	if (si->PadSample(note).empty()) { View::SetNotification("pad vacío") ; return ; }
	SinCandado libre ;   // (la Librería se lee de la tarjeta: el audio sigue mientras)
	gesturePending_=false ;
	unsigned long now=System::GetInstance()->GetClock() ;
	bool racha=(padBrowseNote_==note && padBrowseFor_==viewData_->currentInstrument_ && now-padBrowseAt_<8000 && !padBrowseList_.empty()) ;
	if (!racha) {
		static std::vector<std::string> lib ;
		static bool read=false ;
		if (!read) { read=true ; Path root(SamplePool::GetInstance()->GetSampleLib()) ; libWavsIn(root.GetPath(),lib,0) ; std::sort(lib.begin(),lib.end()) ; }
		padBrowseKind_=padAbbrev(si->PadName(note)) ;
		padBrowseList_.clear() ;
		for (size_t i=0;i<lib.size();i++) if (padAbbrev(leafNoExt(lib[i]))==padBrowseKind_) padBrowseList_.push_back(lib[i]) ;
		std::string cur=leafNoExt(si->PadSample(note)) ;
		padBrowsePos_=-1 ;
		for (size_t i=0;i<padBrowseList_.size();i++) if (leafNoExt(padBrowseList_[i])==cur) { padBrowsePos_=(int)i ; break ; }
		padBrowseNote_=note ;
		padBrowseFor_=viewData_->currentInstrument_ ;
	}
	padBrowseAt_=now ;
	int n=(int)padBrowseList_.size() ;
	if (n==0) { std::string m="no hay "+padBrowseKind_+" en la Librería" ; View::SetNotification(m.c_str()) ; return ; }
	padBrowsePos_=(padBrowsePos_<0)?(dir>0?0:n-1):((padBrowsePos_+dir)%n+n)%n ;
	const std::string &pick=padBrowseList_[padBrowsePos_] ;
	char msg[96] ;
	snprintf(msg,sizeof(msg),"%s · %s · %d de %d",padBrowseKind_.c_str(),leafNoExt(pick).c_str(),padBrowsePos_+1,n) ;
	View::SetNotification(msg) ;
	if (View::AuditionOn()) Player::GetInstance()->StartStreaming(Path(pick.c_str())) ;   // (se oye al pasar)
	padBrowsePending_=pick ;
	isDirty_=true ;
}

// deshacer / rehacer la racha de sonidos parecidos: el instrumento como estaba
bool InstrumentView::soundUndoStep(bool redo) {
	std::vector<SoundSnap> &from=redo?soundRedo_:soundUndo_ ;
	std::vector<SoundSnap> &to=redo?soundUndo_:soundRedo_ ;
	if (from.empty() || !current_ || current_->GetType()!=IT_SAMPLE) return false ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	SoundLauncher *l=SoundLauncher::Current() ;
	browsePending_.clear() ;   // deshacer cancela el que iba a entrar
	SoundSnap s=from.back() ;
	from.pop_back() ;
	SoundSnap now ;
	now.instr=current_ ;
	InstrumentPresets::Capture(si,now.s,ownerTrack(viewData_)) ;
	if (l) { l->Open(viewData_->currentInstrument_,this) ; now.name=l->LaunchCurrent() ; }
	now.seq=s.seq ;
	to.push_back(now) ;
	// (si su sample ya no está en el proyecto, se trae de su preset)
	if (!s.s.sample.empty() && SamplePool::GetInstance()->IndexOf(s.s.sample.c_str())<0 && !s.name.empty())
		InstrumentPresets::Prepare(s.name) ;
	int tr=ownerTrack(viewData_) ;
	if (tr>=0) Player::GetInstance()->HoldTrack(tr,true) ;
	MixerService::GetInstance()->Lock() ;
	InstrumentPresets::Restore(si,s.s) ;
	MixerService::GetInstance()->Unlock() ;
	if (tr>=0) Player::GetInstance()->HoldTrack(tr,false) ;
	si->StickSync() ;
	if (l && !s.name.empty()) l->SetPreset(viewData_->currentInstrument_,s.name) ;
	browseSeq_=-1 ;
	browseMsg_.clear() ;
	onInstrumentChange() ;
	std::string msg=std::string(redo?"rehecho: ":"deshecho: ")+(s.name.empty()?std::string("el sonido de antes"):SoundLauncher::DisplayName(s.name)) ;
	View::SetNotification(msg.c_str()) ;
	isDirty_=true ;
	return true ;
}

// se quitaron samples sin uso: lo que guardaba el deshacer del kit (con
// índices de samples) ya no sirve
void InstrumentView::LaunchPurged() {
	soundUndo_.clear() ;
	soundRedo_.clear() ;
	browseSeq_=-1 ;
	kitUndo_.clear() ;
	kitRedo_.clear() ;
	kitOwner_=0 ;
}

void InstrumentView::openPresetSave() {
	if (!current_ || current_->GetType()!=IT_SAMPLE) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	if (si->GetSampleIndex()<0 && !isSynth()) {   // (el sinte no lleva sample)
		View::SetNotification("Primero elige un sample") ;
		return ;
	}
	// primero la carpeta (categoría), luego el nombre (un kit, de entrada en Kits)
	// trk2als: la categoría la pone lo que se guarda: kit, multicapa o sample
	int kind=si->IsKit()?InstrumentPresets::PK_KIT:(si->IsZoned()?InstrumentPresets::PK_MULTI:
	         (isSynth()?InstrumentPresets::PK_SYNTH:InstrumentPresets::PK_SAMPLE)) ;
	// trk2als: la ventana nueva: etiqueta, carpeta, el nombre (nunca pisa) y
	// los FX y envíos de la pista
	PresetSaveState &st=saveSt_ ;
	st=PresetSaveState() ;
	st.kind=kind ;
	st.tagsOn=kind!=InstrumentPresets::PK_KIT ;
	st.tag=si->FindVariable(SIP_S_TAG)->GetInt() ;
	if (st.tag<0 || st.tag>=InstrumentPresets::TAG_COUNT) st.tag=InstrumentPresets::TAG_OTHER ;
	// las carpetas de su categoría (con sus subcarpetas; las de fábrica no)
	std::string root=InstrumentPresets::KindFolder(kind) ;
	std::string kindDir=root ;
	st.root=root ;
	st.folders.push_back(root) ;
	for (size_t i=0;i<st.folders.size() && st.folders.size()<80;i++) {
		std::vector<std::string> fo,pr ;
		InstrumentPresets::ListFolder(st.folders[i],fo,pr) ;
		for (size_t k=0;k<fo.size() && st.folders.size()<80;k++) {
			std::string p=st.folders[i]+"/"+fo[k] ;
			if (InstrumentPresets::CanEdit(p)) st.folders.push_back(p) ;
		}
	}
	if (std::find(st.folders.begin(),st.folders.end(),kindDir)==st.folders.end()) st.folders.push_back(kindDir) ;
	std::sort(st.folders.begin()+1,st.folders.end()) ;
	// de dónde sale el nombre: el preset que tiene (o su sample)
	SoundLauncher *l=SoundLauncher::Current() ;
	std::string cur=l?l->PresetOf(viewData_->currentInstrument_):std::string() ;
	std::string leaf=cur.substr(cur.rfind('/')==std::string::npos?0:cur.rfind('/')+1) ;
	if (leaf.size()>4 && (leaf.compare(leaf.size()-4,4,".wav")==0 || leaf.compare(leaf.size()-4,4,".WAV")==0))
		leaf=leaf.substr(0,leaf.size()-4) ;
	st.base=leaf.empty()?InstrumentPresets::SuggestedName(si):leaf ;
	// la carpeta: junto al que tiene (si es de User); si no, la última usada; si no, la de su tipo
	std::string want=cur.rfind('/')==std::string::npos?std::string():cur.substr(0,cur.rfind('/')) ;
	std::string last=InstrumentPresets::LastFolder() ;
	for (size_t i=0;i<st.folders.size();i++) if (st.folders[i]==kindDir) st.folder=(int)i ;
	for (size_t i=0;i<st.folders.size();i++) if (st.folders[i]==last) st.folder=(int)i ;
	for (size_t i=0;i<st.folders.size();i++) if (st.folders[i]==want) st.folder=(int)i ;
	st.Rename() ;
	// los FX y envíos de su pista
	int tr=ownerTrack(viewData_) ;
	if (tr>=0) {
		Mixer *mx=Mixer::GetInstance() ;
		for (int k=0;k<2;k++) {
			int t=mx->GetFxType(tr,k) ;
			if (!t) continue ;
			if (!st.fxText.empty()) st.fxText+="  " ;
			st.fxText+=InsertFx::TypeName(t) ;
		}
		st.fxAvail=!st.fxText.empty() ;
		char b[48] ;
		int e=mx->GetSend(0,tr),r=mx->GetSend(1,tr) ;
		snprintf(b,sizeof(b),"ECO %d  REV %d",e,r) ;
		st.sendText=b ;
		st.sendsAvail=true ;
		st.sends=e>0 || r>0 ;
	}
	st.row=st.tagsOn?2:1 ;   // (en el nombre)
	reopenSave() ;
}

void InstrumentView::reopenSave() {
	DoModal(new PresetSaveDialog(*this,&saveSt_),PresetSaveDlgCallback) ;
}

void InstrumentView::OnSaveDialog(int code) {
	if (!current_ || current_->GetType()!=IT_SAMPLE) return ;
	PresetSaveState &st=saveSt_ ;
	if (code==2) {   // escribir el nombre
		NewProjectDialog *nd=new NewProjectDialog(*this,"root:presets") ;
		nd->SetPrefix("") ;
		nd->SetTitle("Nombre del preset") ;
		nd->SetInitialName(st.name) ;
		nd->SetAllowExisting(true) ;   // (si ya existe, se guarda con -1, -2...)
		DoModal(nd,PresetSaveNameCallback) ;
		return ;
	}
	if (code==3) {   // nueva carpeta (dentro de la categoría)
		NewProjectDialog *nd=new NewProjectDialog(*this,("root:presets/"+std::string(InstrumentPresets::KindFolder(st.kind))).c_str()) ;
		nd->SetPrefix("") ;
		nd->SetTitle("Nueva carpeta") ;
		nd->SetInitialName("") ;
		DoModal(nd,PresetSaveFolderCallback) ;
		return ;
	}
	if (code!=1) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	std::string folder=st.Folder() ;
	std::string shortName=st.name ;
	if (InstrumentPresets::Exists(folder+"/"+shortName)) shortName=InstrumentPresets::CustomName(folder,shortName) ;   // (nunca pisa)
	std::string name=folder+"/"+shortName ;
	if (st.tagsOn) si->FindVariable(SIP_S_TAG)->SetInt(st.tag) ;
	int tr=ownerTrack(viewData_) ;
	if (InstrumentPresets::Save(si,name,tr,st.fxAvail && st.fx,st.sendsAvail && st.sends)) {
		InstrumentPresets::LastFolder()=folder ;
		SoundLauncher *l=SoundLauncher::Current() ;
		if (l) l->SetPreset(viewData_->currentInstrument_,name) ;
		View::SetNotification(("guardado: "+shortName).c_str()) ;
	} else View::SetNotification("No se pudo guardar el preset") ;
	isDirty_=true ;
}

void InstrumentView::OnSaveName(bool ok,const std::string &name) {
	if (ok && !name.empty()) { saveSt_.name=name ; saveSt_.nameEdited=true ; }
	reopenSave() ;
}

void InstrumentView::OnSaveNewFolder(bool ok,const std::string &name) {
	PresetSaveState &st=saveSt_ ;
	if (ok && !name.empty()) {
		std::string p=std::string(InstrumentPresets::KindFolder(st.kind))+"/"+name ;
		Path dir(("root:presets/"+p).c_str()) ;
		FileSystem *fs=FileSystem::GetInstance() ;
		Path root(("root:presets/"+std::string(InstrumentPresets::KindFolder(st.kind))).c_str()) ;
		if (!root.Exists()) fs->MakeDir(root.GetPath().c_str()) ;
		if (!dir.Exists()) fs->MakeDir(dir.GetPath().c_str()) ;
		int at=-1 ;
		for (size_t i=0;i<st.folders.size();i++) if (st.folders[i]==p) at=(int)i ;
		if (at<0) { st.folders.push_back(p) ; at=(int)st.folders.size()-1 ; }
		st.folder=at ;
		st.Rename() ;
	} else st.folder=0 ;
	reopenSave() ;
}

void InstrumentView::OnPresetFolder(const std::string &folder) {
	if (!current_ || current_->GetType()!=IT_SAMPLE) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	presetFolder_=folder ;
	std::string base="root:presets" ;
	if (!folder.empty()) base+="/"+folder ;
	NewProjectDialog *nd=new NewProjectDialog(*this,base.c_str()) ;
	nd->SetPrefix("") ;
	nd->SetTitle(folder.empty()?"Guardar preset":"Guardar en "+folder) ;
	nd->SetInitialName(InstrumentPresets::SuggestedName(si)) ;
	nd->SetAllowExisting(true) ;     // con el mismo nombre se actualiza
	DoModal(nd,PresetSaveCallback) ;
}

void InstrumentView::OnPresetLoad(const std::string &name) {
	if (name.empty() || !current_ || current_->GetType()!=IT_SAMPLE) return ;
	int tr=ownerTrack(viewData_) ;   // la pista se calla mientras se reescribe
	InstrumentPresets::Prepare(name) ;   // sus samples, antes (es lo lento)
	if (tr>=0) Player::GetInstance()->HoldTrack(tr,true) ;
	bool loaded=InstrumentPresets::Load((SampleInstrument *)current_,name) ;
	if (loaded) InstrumentPresets::ApplyTrack(name,tr) ;   // trk2als: sus FX y envíos (si los trae)
	if (tr>=0) Player::GetInstance()->HoldTrack(tr,false) ;
	if (loaded) {
		std::string msg="Preset "+name+" cargado" ;
		View::SetNotification(msg.c_str()) ;
	} else {
		View::SetNotification("No se pudo cargar el preset") ;
	}
	lastFocusID_=IV_PRESET_LOAD ;
	onInstrumentChange() ;
	isDirty_=true ;
}

void InstrumentView::OnPresetSave(const std::string &shortName) {
	if (shortName.empty() || !current_ || current_->GetType()!=IT_SAMPLE) return ;
	std::string name=presetFolder_.empty()?shortName:presetFolder_+"/"+shortName ;
	// trk2als: ya hay uno con ese nombre: que lo diga (reemplazar u otro nombre)
	if (InstrumentPresets::Exists(name)) {
		pendingSave_=shortName ;
		MessageBox *mb=new MessageBox(*this,"",MBBF_YES|MBBF_NO) ;
		std::string tt="Ya existe "+shortName+"\nen "+(presetFolder_.empty()?std::string("presets"):presetFolder_) ;
		mb->Title(tt.c_str()).Label(MBL_YES,"Reemplazar").Label(MBL_NO,"Otro nombre") ;
		DoModal(mb,PresetReplaceCallback) ;
		return ;
	}
	if (InstrumentPresets::Save((SampleInstrument *)current_,name)) {
		std::string msg="Preset "+name+" guardado" ;
		View::SetNotification(msg.c_str()) ;
	} else {
		View::SetNotification("No se pudo guardar el preset") ;
	}
	isDirty_=true ;
}

void InstrumentView::OnPresetReplace(bool yes) {
	if (pendingSave_.empty() || !current_ || current_->GetType()!=IT_SAMPLE) return ;
	std::string shortName=pendingSave_ ;
	pendingSave_.clear() ;
	if (!yes) {   // otro nombre: el siguiente libre, para editarlo
		std::string base="root:presets" ;
		if (!presetFolder_.empty()) base+="/"+presetFolder_ ;
		NewProjectDialog *nd=new NewProjectDialog(*this,base.c_str()) ;
		nd->SetPrefix("") ;
		nd->SetTitle(presetFolder_.empty()?"Guardar preset":"Guardar en "+presetFolder_) ;
		nd->SetInitialName(InstrumentPresets::FreeName(presetFolder_,shortName)) ;
		nd->SetAllowExisting(true) ;
		DoModal(nd,PresetSaveCallback) ;
		return ;
	}
	std::string name=presetFolder_.empty()?shortName:presetFolder_+"/"+shortName ;
	bool existed=true ;
	if (InstrumentPresets::Save((SampleInstrument *)current_,name)) {
		std::string msg="Preset "+name+(existed?" actualizado":" guardado") ;
		View::SetNotification(msg.c_str()) ;
	} else {
		View::SetNotification("No se pudo guardar el preset") ;
	}
	isDirty_=true ;
}

/************************************************************
 trk2als: slice manual, editar marcas sobre la onda

   (al entrar suena la región, y la canción si no estaba sonando)
   A              mientras suena: marca donde va sonando
   START          tocar / parar la región desde el cursor
   L + START      borrar las marcas y rebanar de nuevo desde el inicio
   ← →            mover el cursor (o la marca agarrada)
   A              escuchar del cursor a la siguiente marca
   A + ← →        moverse escuchando
   A, A           poner una marca en el cursor (doble toque)
   A + ↑ ↓        acercar / alejar
   B + ← →        saltar a la marca anterior / siguiente (queda agarrada)
   B + A          borrar la marca del cursor (o las seleccionadas)
   Select + B     seleccionar: una vez la marca del cursor, otra vez todas
   ↓              soltar la marca agarrada / terminar (queda en "slice by")
 ************************************************************/

void InstrumentView::enterWaveEdit(bool play) {
	if (!current_ || current_->GetType()!=IT_SAMPLE) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	int a,b ;
	if (!si->SimplerRegion(a,b)) return ;
	waveEdit_=true ;
	waveZoom_=1 ;
	waveSel_=0 ;
	waveAPut_=false ;
	lastAPress_=0 ;
	int c=markVar_.GetInt() ;
	if (c<a || c>b) markVar_.SetInt(a) ;
	waveStop_=0 ;
	if (!canMark()) markVar_.SetInt(si->RegionPoint(true)) ;   // sin cursor libre: en la bandera del inicio
	if (play) startTapPlay(a) ;
}

// trk2als: Select: cajas <-> dibujo. Por ahora el dibujo editable son las
// rebanadas a mano (página SONIDO, modo slice, slice by manual)
void InstrumentView::toggleDraw(bool porFila) {
	if (waveEdit_) { exitWaveEdit() ; return ; }
	if (fadeEdit_) { fadeEdit_=false ; return ; }
	if (envEdit_ || filtEdit_ || zoneEdit_ || synthEdit_ || outEdit_ || modEdit_ || palEdit_) { envNoteOff() ; envEdit_=false ; filtEdit_=false ; zoneEdit_=false ; synthEdit_=false ; outEdit_=false ; modEdit_=false ; palEdit_=false ; return ; }
	if (!current_ || current_->GetType()!=IT_SAMPLE) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	if (kitMode_ && gridMode_) {   // kit, pestaña PAD: las cajas del pad <-> los pads
		if (page_[1]>=2) return ;   // KIT: solo cajas
		padEdit_=!padEdit_ ;
		lastFocusID_=padEdit_?((page_[1]==0)?IV_PADTUNE:(FourCC)SIP_S_FTYPE):IV_PADSEL ;
		onInstrumentChange() ;
		return ;
	}
	if (kitMode_ || audioMode_ || !simplerView_ || !gridMode_) return ;
	// AMP en one-shot: los fades (un multicapa siempre lleva su envolvente)
	(void)si ;
	// FILTRO: su envolvente; AMP (classic / slice): la de volumen
	bool fpage=!strcmp(pageName_[page_[1]],"FILTRO"), apage=!strcmp(pageName_[page_[1]],"AMP") ;
	// trk2als: con Select, de las cajas al dibujo de SU fila (la envolvente si se
	// estaba en sus cajas), no siempre al primero de la página: cada pantalla se
	// edita de las dos formas sin saltar a otra
	FourCC fid=0 ;
	if (porFila && GetFocus() && !GetFocus()->IsStatic()) fid=((UIIntVarField *)GetFocus())->GetVariableID() ;
	if (fid && fpage) {
		static const FourCC flt[4]={SIP_S_FATK,SIP_S_FDEC,SIP_S_FSUS,SIP_S_FREL} ;
		for (int p=0;p<4;p++) if (fid==flt[p]) { envEdit_=true ; envFilter_=true ; envSel_=p ; return ; }
		if (fid==(FourCC)SIP_S_FTYPE || fid==(FourCC)SIP_S_FQ || fid==(FourCC)SIP_S_FHZ) { filtEdit_=true ; filtBox_=fid ; return ; }
	}
	if (fid && isSynth() && !strcmp(pageName_[page_[1]],"SAMPLER")) {
		envFilter_=false ;
		for (int p=0;p<5;p++)
			if (fid==envID(p)) { envEdit_=true ; envSel_=p ; return ; }
		if (fid==(FourCC)SIP_S_STIMB || fid==(FourCC)SIP_S_SMORPH || fid==(FourCC)SIP_S_SHARM ||
		    fid==(FourCC)SIP_S_SDET || fid==(FourCC)SIP_S_SENG) synthBox_=fid ;   // (y en el dibujo, esa caja)
	}
	if (fid && isSynth() && !strcmp(pageName_[page_[1]],"MÁS") &&
	    (fid==(FourCC)SIP_S_VOL || fid==(FourCC)SIP_S_PAN || fid==(FourCC)SIP_S_TRANSP || fid==(FourCC)SIP_S_POLY)) {
		outEdit_=true ; outBox_=fid ; return ;
	}
	if (fpage) {   // FILTRO: primero el filtro (su curva); abajo, su envolvente
		filtEdit_=true ;
		filtBox_=SIP_S_FHZ ;
		return ;
	}
	if (apage) {
		envEdit_=true ;
		envFilter_=false ;
		envSel_=0 ;
		return ;
	}
	if (!strcmp(pageName_[page_[1]],"MÁS") && isSynth()) {   // el sinte: cómo sale
		outEdit_=true ;
		return ;
	}
	if (!strcmp(pageName_[page_[1]],"PALANCAS") && palancasHere()) {   // el sinte: sus palancas
		palEdit_=true ;
		if (!palBox_) palBox_=PAL_HI ;
		return ;
	}
	if (!strcmp(pageName_[page_[1]],"MOD") && isSynth()) {   // el sinte: sus modulaciones
		modEdit_=true ;
		if (!modBox_) modBox_=SIP_M_DAMT(modSrc_,((SampleInstrument *)current_)->GetSimpler(SIP_M_DEST(modSrc_))) ;
		return ;
	}
	if (strcmp(pageName_[page_[1]],"SAMPLER")) return ;
	if (!sfMode_ && !isSynth()) {   // trk2als: el Sampler: el dibujo de la fila de la caja
		waveRow_=0 ;
		if (fid==(FourCC)SIP_S_FIN || fid==(FourCC)SIP_S_FOUT) {   // los fades (one-shot)
			fadeEdit_=true ; fadeSel_=(fid==(FourCC)SIP_S_FOUT)?1:0 ; return ;
		}
		static const FourCC amp[4]={SIP_S_ATK,SIP_S_DEC,SIP_S_SUS,SIP_S_REL} ;
		for (int p=0;p<4;p++) if (fid==amp[p]) { envEdit_=true ; envFilter_=false ; envSel_=p ; return ; }
		if (fid==(FourCC)SIP_S_START || fid==(FourCC)SIP_S_END || fid==(FourCC)SIP_S_DETUNE || fid==(FourCC)SIP_S_PAN) waveRow_=1 ;
	}
	if (sfMode_) {   // multicapa: el mapa de zonas
		if (si->IsZoned()) zoneEdit_=true ;
		return ;
	}
	if (isSynth()) {   // el sinte: su dibujo
		synthEdit_=true ;
		if (synthBox_!=(FourCC)SIP_S_SHARM && synthBox_!=(FourCC)SIP_S_SMORPH && synthBox_!=(FourCC)SIP_S_SENG &&
		    synthBox_!=(FourCC)SIP_S_SDET) synthBox_=SIP_S_STIMB ;
		if (si->GetSimpler(SIP_S_SENG)==16 && synthBox_==(FourCC)SIP_S_SENG) synthBox_=SIP_S_SHARM ;   // el dx no tiene MOTOR
		return ;
	}
	enterWaveEdit(false) ;
}

// trk2als: dentro de un dibujo, ↑ / ↓ pasan al dibujo de la otra pestaña sin
// salir de la edición (de la onda / la envolvente de volumen a la del filtro
// y de regreso): se termina una y se sigue con la otra
// la columna de dibujos (↑ ↓ pasa de uno a otro): la onda (SAMPLER), el
// volumen (AMP, multicapa), el filtro y la envolvente del filtro (los dos en
// FILTRO); en el sinte, su onda y su volumen. Devuelve cuántos hay y en cur
// cuál se está editando (-1: ninguno)
int InstrumentView::drawColumn(int *pg,int *kd,int &cur) {
	int n=0 ;
	cur=-1 ;   // kd: 0 onda / envolvente de la página, 1 la curva del filtro, 2 el sinte, 3 su volumen
	for (int i=0;i<pageCount_ && n<8;i++) {
		const char *pn=pageName_[i] ;
		bool here=(i==page_[1]) ;
		if (!strcmp(pn,"FILTRO")) {
			if (here && filtEdit_) cur=n ;
			pg[n]=i ; kd[n++]=1 ;
			if (here && envEdit_) cur=n ;
			pg[n]=i ; kd[n++]=0 ;
		} else if (!strcmp(pn,"MOD") && isSynth()) {   // el sinte: sus modulaciones
			if (here && modEdit_) cur=n ;
			pg[n]=i ; kd[n++]=5 ;
		} else if (!strcmp(pn,"PALANCAS") && palancasHere()) {   // el sinte: lo que mueven las palancas
			if (here && palEdit_) cur=n ;
			pg[n]=i ; kd[n++]=6 ;
		} else if (!strcmp(pn,"MÁS") && isSynth()) {   // el sinte: cómo sale (al final)
			if (here && outEdit_) cur=n ;
			pg[n]=i ; kd[n++]=4 ;
		} else if (!strcmp(pn,"SAMPLER") && isSynth()) {   // el sinte: su onda y su envolvente de volumen
			if (here && synthEdit_) cur=n ;
			pg[n]=i ; kd[n++]=2 ;
			if (here && envEdit_) cur=n ;
			pg[n]=i ; kd[n++]=3 ;
		} else if (!strcmp(pn,"SAMPLER") && !sfMode_ && current_ && current_->GetType()==IT_SAMPLE) {
			// trk2als: el Sampler: SAMPLER (la onda) · AMP (región o fades) · ENV (classic)
			if (here && waveEdit_ && waveRow_==0) cur=n ;
			pg[n]=i ; kd[n++]=7 ;
			if (here && ((waveEdit_ && waveRow_==1) || fadeEdit_)) cur=n ;
			pg[n]=i ; kd[n++]=8 ;
			if (((SampleInstrument *)current_)->GetSimpler(SIP_S_MODE)==SM_CLASSIC) {
				if (here && envEdit_ && !envFilter_) cur=n ;
				pg[n]=i ; kd[n++]=9 ;
			}
		} else if (!strcmp(pn,"AMP") || !strcmp(pn,"SAMPLER")) {   // (multicapa: SAMPLER son sus zonas)
			if (here) cur=n ;
			pg[n]=i ; kd[n++]=0 ;
		}
	}
	return n ;
}

// trk2als: dibujando, a la derecha del panel: un puntito por dibujo de la
// columna (el de ahora, lleno) y flechitas arriba / abajo si hay más: así se
// ve que ↑ ↓ lleva al siguiente
void InstrumentView::drawColumnHint(int X,int Y,int W,int H) {
	int pg[10], kd[10], cur ;
	int n=drawColumn(pg,kd,cur) ;
	if (n<2 || cur<0) return ;
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL) ;
	GUIColor dim=Mix(bg,fg,40) ;
	const int D=10, GAP=8 ;
	int colH=n*D+(n-1)*GAP ;
	int cx=X+W-D-2 ;                 // pegado al borde derecho del panel
	int y0=Y+(H-colH)/2 ;
	FillRect(cx-6,y0-24,D+12,colH+48,Mix(bg,fg,9),8) ;   // un fondito: legible sobre la curva
	for (int k=0;k<n;k++) {
		int y=y0+k*(D+GAP) ;
		if (k==cur) FillRect(cx,y,D,D,fg,5) ;
		else { FillRect(cx,y,D,D,dim,5) ; FillRect(cx+2,y+2,D-4,D-4,Mix(bg,fg,9),3) ; }
	}
	// ▲ si hay uno arriba, ▼ si hay uno abajo
	int ax=cx+D/2 ;
	if (cur>0) for (int r=0;r<6;r++) FillRect(ax-r,y0-16+r,2*r+1,1,fg) ;

	if (cur<n-1) for (int r=0;r<6;r++) FillRect(ax-r,y0+colH+15-r,2*r+1,1,fg) ;
}

bool InstrumentView::HostNudge(FourCC id,unsigned short mask,int times) {
	IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
	for (it->Begin();!it->IsDone();it->Next()) {
		UIField &f=it->CurrentItem() ;
		if (f.IsStatic() || ((UIIntVarField &)f).GetVariableID()!=id) continue ;
		for (int i=0;i<times;i++) f.ProcessArrow(mask) ;
		isDirty_=true ;
		return true ;
	}
	return false ;
}

bool InstrumentView::HostRange(FourCC id,int &min,int &max) {
	IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
	for (it->Begin();!it->IsDone();it->Next()) {
		UIField &f=it->CurrentItem() ;
		if (f.IsStatic() || ((UIIntVarField &)f).GetVariableID()!=id) continue ;
		min=((UIIntVarField &)f).Min() ; max=((UIIntVarField &)f).Max() ;
		return true ;
	}
	return false ;
}

int InstrumentView::HostKinds(int *kd) {
	int pg[10], cur ;
	return drawColumn(pg,kd,cur) ;
}

int InstrumentView::HostDrawings(int &cur) {
	int pg[10], kd[10] ;
	return drawColumn(pg,kd,cur) ;
}

void InstrumentView::HostPrepare(int k) {
	InstrumentBank *bank=viewData_->project_->GetInstrumentBank() ;
	if (current_!=bank->GetInstrument(viewData_->currentInstrument_)) onInstrumentChange() ;
	int cur ;
	int n=HostDrawings(cur) ;
	if (cur<0 && n>0 && current_ && current_->GetType()==IT_SAMPLE) {   // (aún no dibuja: al primero)
		toggleDraw() ;
		n=HostDrawings(cur) ;
	}
	if (cur>=0 && k>=0 && k<n && k!=cur) hopDrawing(k-cur) ;
	SetDirty(true) ;
}

// trk2als: en el primer dibujo (SINTE / SAMPLER), ↑ cambia entre la onda
// completa y la onda con los pads XY (las palancas funcionan igual sin
// verlos). Cada vez que se llega al instrumento: solo la onda
bool InstrumentView::showPads() {
	return padsShown_ ;
}

void InstrumentView::hopDrawing(int dir) {
	int pg[10], kd[10], cur ;
	int n=drawColumn(pg,kd,cur) ;
	if (dir<0 && cur==0 && palancasHere() && !strcmp(pageName_[pg[0]],"SAMPLER")) {   // ↑ en el primero: pads sí / no
		padsShown_=!padsShown_ ;
		isDirty_=true ;
		return ;
	}
	if (cur<0 || cur+dir<0 || cur+dir>=n) return ;
	int t=cur+dir ;
	int col=g_chanchoHost?-1:drawCol() ;   // (en la consola: la misma columna en el dibujo de al lado)
	if (waveEdit_) exitWaveEdit() ;
	envNoteOff() ;
	envEdit_=false ; filtEdit_=false ; zoneEdit_=false ; synthEdit_=false ; outEdit_=false ; modEdit_=false ; palEdit_=false ;
	fadeEdit_=false ;
	if (page_[1]!=pg[t]) {
		page_[1]=pg[t] ;
		lastFocusID_=0 ;
		onInstrumentChange() ;
	}
	if (kd[t]==3) { envEdit_=true ; envFilter_=false ; envSel_=0 ; }
	else if (kd[t]==4) outEdit_=true ;
	else if (kd[t]==6) { palEdit_=true ; if (!palBox_) palBox_=PAL_HI ; }
	else if (kd[t]==5) { modEdit_=true ; if (!modBox_) modBox_=SIP_M_DAMT(modSrc_,((SampleInstrument *)current_)->GetSimpler(SIP_M_DEST(modSrc_))) ; }
	else if (kd[t]==7) { waveRow_=0 ; enterWaveEdit(false) ; }
	else if (kd[t]==8) {   // AMP: en la columna de los fades (one-shot), los fades
		if (col>=2 && ((SampleInstrument *)current_)->GetSimpler(SIP_S_MODE)==SM_ONESHOT) { fadeEdit_=true ; fadeSel_=col-2 ; }
		else { waveRow_=1 ; enterWaveEdit(false) ; }
	}
	else if (kd[t]==9) { envEdit_=true ; envFilter_=false ; envSel_=0 ; }
	else if (!strcmp(pageName_[pg[t]],"FILTRO")) {
		if (kd[t]==1) { filtEdit_=true ; filtBox_=SIP_S_FHZ ; }
		else { envEdit_=true ; envFilter_=true ; envSel_=0 ; }
	} else toggleDraw() ;
	if (col>=0) setDrawCol(kd[t],col) ;
	isDirty_=true ;
}

// trk2als: la columna (0..3) de la caja que mueve el dibujo de ahora
int InstrumentView::drawCol() {
	if (envEdit_) return envSel_>3?0:envSel_ ;
	FourCC id=palEdit_?palBox_:modEdit_?modBox_:drawBoxID() ;
	if (!id) return -1 ;
	IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
	for (it->Begin();!it->IsDone();it->Next()) {
		UIField &f=it->CurrentItem() ;
		if (!f.IsStatic() && f.GetPosition()._y>=20 && ((UIIntVarField &)f).GetVariableID()==id) return gridSlot(f)%4 ;
	}
	return -1 ;
}

// y en el dibujo nuevo, la caja de esa columna (si ahí hay una que mueva)
void InstrumentView::setDrawCol(int kd,int col) {
	if (col<0) return ;
	if (col>3) col=3 ;
	if (envEdit_) { envSel_=col ; return ; }
	if (filtEdit_) {
		static const FourCC f[4]={SIP_S_FTYPE,SIP_S_FHZ,SIP_S_FQ,SIP_S_FQ} ;
		filtBox_=f[col] ;
		return ;
	}
	if (palEdit_) {
		static const FourCC p[4]={PAL_EJE,PAL_LO,PAL_HI,PAL_INV} ;
		palBox_=p[col] ;
		return ;
	}
	if (!synthEdit_ && !outEdit_ && !modEdit_) return ;
	// la caja de esa columna en la fila de arriba (o la más cercana que mueva)
	FourCC best=0 ;
	int bestD=99 ;
	IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
	for (it->Begin();!it->IsDone();it->Next()) {
		UIField &f=it->CurrentItem() ;
		if (f.IsStatic() || f.GetPosition()._y<20 || gridSlot(f)>3) continue ;
		FourCC id=((UIIntVarField &)f).GetVariableID() ;
		bool ok=false ;
		if (synthEdit_) ok=(id==(FourCC)SIP_S_SENG || id==(FourCC)SIP_S_SHARM || id==(FourCC)SIP_S_STIMB ||
		                    id==(FourCC)SIP_S_SMORPH || id==(FourCC)SIP_S_SDET) ;
		if (outEdit_) ok=(id==(FourCC)SIP_S_VOL || id==(FourCC)SIP_S_PAN || id==(FourCC)SIP_S_TRANSP || id==(FourCC)SIP_S_POLY) ;
		if (modEdit_) ok=modSrcOf(id)==modSrc_ ;
		if (!ok) continue ;
		int d=gridSlot(f)-col ;
		if (d<0) d=-d ;
		if (d<bestD) { bestD=d ; best=id ; }
	}
	if (!best) return ;
	if (synthEdit_) synthBox_=best ;
	if (outEdit_) outBox_=best ;
	if (modEdit_) modBox_=best ;
	(void)kd ;
}

// trk2als: el dibujo del filtro: su curva de respuesta. Izq / der cambia el
// corte; A + arriba / abajo la resonancia; L / R el tipo
bool InstrumentView::processFiltEdit(unsigned short mask,bool pressed) {
	bool ok=current_ && current_->GetType()==IT_SAMPLE && gridMode_ && !kitMode_ && !audioMode_ ;
	if (!ok) { envNoteOff() ; filtEdit_=false ; return false ; }
	const unsigned short arrows=EPBM_UP|EPBM_DOWN|EPBM_LEFT|EPBM_RIGHT ;
	if ((mask&(EPBM_SELECT|EPBM_R)) && (mask&arrows) && !(mask&EPBM_B)) {   // cambiar de pantalla: sale
		envNoteOff() ;
		filtEdit_=false ;
		return false ;
	}
	if (mask&EPBM_SELECT) return false ;   // Select solo (o deshacer): lo de siempre
	SampleInstrument *si=(SampleInstrument *)current_ ;
	char msg[48] ;
	if (!pressed) {
		// L o R solos (tocar y soltar): el tipo de filtro anterior / siguiente
		if (pageTap_ && mask==0) {
			Variable *v=si->FindVariable(SIP_S_FTYPE) ;
			int wasT=v->GetInt() ;
			int t=wasT+pageTap_ ;
			if (t<0) t=0 ;
			if (t>2) t=2 ;
			v->SetInt(t) ;
			drawCapture(SIP_S_FTYPE,wasT) ;
			if (capping_) capEnd() ;
			filtBox_=SIP_S_FTYPE ;
			View::SetNotification(v->GetString()) ;
			pageTap_=0 ;
			envAudition() ;
		}
		isDirty_=true ;
		return true ;
	}
	pageTap_=(mask==EPBM_L)?-1:(mask==EPBM_R)?1:0 ;
	isDirty_=true ;
	if (mask==EPBM_UP || mask==EPBM_DOWN) { hopDrawing(mask==EPBM_DOWN?1:-1) ; return true ; }
	if (mask==EPBM_START) { envNoteOff() ; Player::GetInstance()->EditorStart(viewData_->songX_,viewData_->songY_+viewData_->songOffset_) ; isDirty_=true ; return true ; }   // play / stop, como en todas las pantallas
	// como en la onda: las flechas mueven lo que se ve (el corte), A + flechas
	// le da forma (la resonancia) y L / R eligen cuál (el tipo)
	if (mask==EPBM_LEFT || mask==EPBM_RIGHT) {   // el corte, de a tercera mayor (lo fino, en su caja)
		Variable *v=si->FindVariable(SIP_S_FHZ) ;
		float hz=float(v->GetInt())*((mask==EPBM_RIGHT)?1.2599210f:1.0f/1.2599210f) ;
		int nv=int(hz+0.5f) ;
		if (nv==v->GetInt()) nv+=(mask==EPBM_RIGHT)?1:-1 ;
		if (nv<30) nv=30 ;
		if (nv>22000) nv=22000 ;
		int wasHz=v->GetInt() ;
		v->SetInt(nv) ;
		drawCapture(SIP_S_FHZ,wasHz) ;
		filtBox_=SIP_S_FHZ ;
		if (nv>=1000) snprintf(msg,sizeof(msg),"corte %d.%dkHz",nv/1000,(nv%1000)/100) ;
		else snprintf(msg,sizeof(msg),"corte %dHz",nv) ;
		View::SetNotification(msg) ;
		envAudition() ;
		return true ;
	}
	if ((mask&EPBM_A) && !(mask&EPBM_B) && (mask&(EPBM_LEFT|EPBM_RIGHT))) {   // el corte, fino (un semitono)
		Variable *v=si->FindVariable(SIP_S_FHZ) ;
		int wasHz=v->GetInt() ;
		float hz=float(wasHz)*((mask&EPBM_RIGHT)?1.0594631f:1.0f/1.0594631f) ;
		int nv=int(hz+0.5f) ;
		if (nv==wasHz) nv+=(mask&EPBM_RIGHT)?1:-1 ;
		if (nv<30) nv=30 ;
		if (nv>22000) nv=22000 ;
		v->SetInt(nv) ;
		drawCapture(SIP_S_FHZ,wasHz) ;
		filtBox_=SIP_S_FHZ ;
		if (nv>=1000) snprintf(msg,sizeof(msg),"corte %d.%dkHz",nv/1000,(nv%1000)/100) ;
		else snprintf(msg,sizeof(msg),"corte %dHz",nv) ;
		View::SetNotification(msg) ;
		envAudition() ;
		return true ;
	}
	if ((mask&EPBM_A) && !(mask&EPBM_B) && (mask&(EPBM_UP|EPBM_DOWN))) {   // la resonancia: fino, y al mantener acelera
		Variable *v=si->FindVariable(SIP_S_FQ) ;
		int wasQ=v->GetInt() ;
		int nv=wasQ+((mask&EPBM_UP)?1:-1)*(drawRep_<4?2:10) ;
		if (nv<0) nv=0 ;
		if (nv>100) nv=100 ;
		v->SetInt(nv) ;
		drawCapture(SIP_S_FQ,wasQ) ;
		filtBox_=SIP_S_FQ ;
		snprintf(msg,sizeof(msg),"resonancia %d%%",nv) ;
		View::SetNotification(msg) ;
		envAudition() ;
		return true ;
	}
	return true ;
}

// trk2als: ¿el instrumento es un sinte? (un Sampler en modo sinte)
bool InstrumentView::isSynth() {
	return current_ && current_->GetType()==IT_SAMPLE && !sfMode_ && !kitMode_ && !audioMode_ &&
	       ((SampleInstrument *)current_)->GetSimpler(SIP_S_MODE)==SM_SYNTH ;
}

// trk2als: MOD: el nombre de un destino (las macros, como se llaman en el motor)
std::string InstrumentView::modDestName(int dest) {
	static const char *fixedN[MD_COUNT]={"--","","","","afina","freq","reso","volumen","paneo"} ;   // (como se llaman sus cajas)
	if (dest<0 || dest>=MD_COUNT) return "--" ;
	if (dest>=MD_M1 && dest<=MD_M3 && current_) {
		int eng=current_->FindVariable(SIP_S_SENG)->GetInt() ;
		std::string n=PlaitsVoice::MacroName(eng,dest-MD_M1) ;
		for (size_t q=0;q<n.size();q++) if (n[q]>='A' && n[q]<='Z') n[q]=n[q]-'A'+'a' ;
		return n.empty()?std::string("macro"):n ;
	}
	return fixedN[dest] ;
}

// trk2als: ¿alguna fuente mueve este parámetro? (su nombre corto; la primera)
const char *InstrumentView::modTag(FourCC id,int &amt,int &src) {
	if (!isSynth()) return 0 ;
	static const char *tags[MOD_SOURCES]={"lfo1","lfo2","env2","vel"} ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	for (int k=0;k<MOD_SOURCES;k++) for (int d=1;d<MD_COUNT;d++) {
		int a=si->ModAmount(k,d) ;
		if (!a) continue ;
		FourCC t=0 ;
		switch (d) {
			case MD_M1: t=SIP_S_SHARM ; break ;
			case MD_M2: t=SIP_S_STIMB ; break ;
			case MD_M3: t=SIP_S_SMORPH ; break ;
			case MD_PITCH: t=SIP_S_TRANSP ; break ;
			case MD_CUT: t=SIP_S_FHZ ; break ;
			case MD_RES: t=SIP_S_FQ ; break ;
			case MD_VOL: t=SIP_S_VOL ; break ;
			case MD_PAN: t=SIP_S_PAN ; break ;
		}
		if (t && t==id) { amt=a ; src=k ; return tags[k] ; }
	}
	return 0 ;
}

// trk2als: MOD en su dibujo: L / R la fuente; ← → cuánto; A + ← → el ritmo
// (en el ENV 2, la caída); A + ↑ ↓ el destino; X + ← → la forma (el ataque)
bool InstrumentView::processModEdit(unsigned short mask,bool pressed) {
	if (!isSynth() || !gridMode_) { envNoteOff() ; modEdit_=false ; return false ; }
	const unsigned short arrows=EPBM_UP|EPBM_DOWN|EPBM_LEFT|EPBM_RIGHT ;
	if ((mask&(EPBM_SELECT|EPBM_R)) && (mask&arrows) && !(mask&EPBM_B)) {   // cambiar de pantalla: sale
		envNoteOff() ;
		modEdit_=false ;
		return false ;
	}
	if (mask&EPBM_SELECT) return false ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	static const char *srcN[MOD_SOURCES]={"lfo 1","lfo 2","env 2","velocity"} ;
	char msg[48] ;
	if (!pressed) {
		if (pageTap_ && mask==0) {   // L o R solos: la fuente anterior / siguiente
			int t=modSrc_+pageTap_ ;
			if (t<0) t=0 ;
			if (t>=MOD_SOURCES) t=MOD_SOURCES-1 ;
			if (t!=modSrc_) {
				// trk2als: de lado, en el mismo renglón: la fuente nueva se para
				// en el destino de la de antes (su DEST solo elige el renglón;
				// si trae un monto viejo ahí, se queda donde estaba)
				int row=si->GetSimpler(SIP_M_DEST(modSrc_)) ;
				if (row>=1 && row<MD_COUNT && si->GetSimpler(SIP_M_AMT(t))==0)
					si->FindVariable(SIP_M_DEST(t))->SetInt(row) ;
				modSrc_=t ;
				modBox_=SIP_M_DAMT(t,si->GetSimpler(SIP_M_DEST(t))) ;
				onInstrumentChange() ;   // sus cajas
				View::SetNotification(srcN[t]) ;
			}
			pageTap_=0 ;
		}
		isDirty_=true ;
		return true ;
	}
	pageTap_=(mask==EPBM_L)?-1:(mask==EPBM_R)?1:0 ;
	isDirty_=true ;
	if (mask==EPBM_UP || mask==EPBM_DOWN) { hopDrawing(mask==EPBM_DOWN?1:-1) ; return true ; }
	if (mask==EPBM_START) { envNoteOff() ; Player::GetInstance()->EditorStart(viewData_->songX_,viewData_->songY_+viewData_->songOffset_) ; isDirty_=true ; return true ; }
	int k=modSrc_ ;
	FourCC id=0 ; int d=0, lo=0, hi=0 ;
	int dk=si->GetSimpler(SIP_M_DEST(k)) ;
	if (dk<1) dk=1 ;
	if (mask==(EPBM_B|EPBM_A)) {   // B + A: este destino deja de modularse (los demás siguen)
		Variable *vc=si->FindVariable(SIP_M_DAMT(k,dk)) ;
		if (vc->GetInt()) {
			vc->SetInt(0) ;
			snprintf(msg,sizeof(msg),"%s: sin modulación",modDestName(dk).c_str()) ;
			View::SetNotification(msg) ;
		}
		modBox_=SIP_M_DAMT(k,dk) ;
		return true ;
	}
	if (mask==EPBM_LEFT || mask==EPBM_RIGHT) { id=SIP_M_DAMT(k,dk) ; d=((mask==EPBM_RIGHT)?1:-1)*(drawRep_<4?2:10) ; lo=-100 ; hi=100 ; }
	else if ((mask&EPBM_A) && !(mask&EPBM_B) && (mask&(EPBM_LEFT|EPBM_RIGHT)) && k<3) {
		if (drawRep_>0 && drawRep_%3) return true ;   // de uno en uno, al mantener con calma
		id=SIP_M_RATE(k) ; d=(mask&EPBM_RIGHT)?1:-1 ; hi=(k<2?SampleInstrument::ModRates():SampleInstrument::ModEnvSteps())-1 ;
	} else if ((mask&EPBM_A) && !(mask&EPBM_B) && (mask&(EPBM_UP|EPBM_DOWN))) {
		if (drawRep_>0 && drawRep_%3) return true ;
		id=SIP_M_DEST(k) ; d=(mask&EPBM_UP)?-1:1 ; lo=1 ; hi=MD_COUNT-1 ;   // (↑ sube en la lista)
	} else if ((mask&EPBM_X) && !(mask&EPBM_B) && (mask&(EPBM_LEFT|EPBM_RIGHT)) && k<3) {
		if (drawRep_>0 && drawRep_%3) return true ;
		id=SIP_M_SHAPE(k) ; d=(mask&EPBM_RIGHT)?1:-1 ; hi=(k<2?SampleInstrument::ModShapes():SampleInstrument::ModEnvSteps())-1 ;
	}
	if (!id) return true ;
	Variable *v=si->FindVariable(id) ;
	int nv=v->GetInt()+d ;
	if (nv<lo) nv=lo ;
	if (nv>hi) nv=hi ;
	v->SetInt(nv) ;
	modBox_=id ;
	if (id==(FourCC)SIP_M_DAMT(k,dk)) snprintf(msg,sizeof(msg),"%s %+d",modDestName(dk).c_str(),nv) ;
	else if (id==(FourCC)SIP_M_DEST(k)) snprintf(msg,sizeof(msg),"destino %s %+d",modDestName(nv).c_str(),si->ModAmount(k,nv)) ;
	else if (id==(FourCC)SIP_M_RATE(k)) {
		if (k<2) snprintf(msg,sizeof(msg),"ritmo %s",SampleInstrument::ModRateName(nv)) ;
		else snprintf(msg,sizeof(msg),"decay %d ms",SampleInstrument::ModEnvMs(nv)) ;
	} else {
		if (k<2) snprintf(msg,sizeof(msg),"forma %s",SampleInstrument::ModShapeName(nv)) ;
		else snprintf(msg,sizeof(msg),"attack %d ms",SampleInstrument::ModEnvMs(nv)) ;
	}
	View::SetNotification(msg) ;
	envAudition() ;
	return true ;
}

// trk2als: MOD: arriba las cuatro fuentes, una por renglón (su forma en
// chiquito, a dónde va, cuánto con su barrita desde el centro y su ritmo; la
// elegida encendida, las que están en 0 en gris); abajo la forma de la elegida
// (el LFO dos vueltas con los tiempos y el punto donde va; el ENV 2 su subida
// y su caída; la velocity de suave a fuerte), más alta entre más mueve
static float modShapeAt(SampleInstrument *si,int k,float t) {   // t 0..1 en el dibujito: -1..1
	if (k<2) {
		double ph=2.0*t ;
		return SampleInstrument::ModLfo(si->GetSimpler(SIP_M_SHAPE(k)),ph-floor(ph),long(floor(ph))+7,k) ;
	}
	if (k==2) {
		float a=float(SampleInstrument::ModEnvMs(si->GetSimpler(SIP_M_SHAPE(k)))) ;
		float d=float(SampleInstrument::ModEnvMs(si->GetSimpler(SIP_M_RATE(k)))) ;
		float tot=(a+d)*1.15f ;
		if (tot<50) tot=50 ;
		float tm=t*tot, e ;
		if (tm<a) e=tm/(a>0?a:1) ;
		else if (d<=0) e=0 ;
		else { float q=1.0f-(tm-a)/d ; e=q>0?q*q:0 ; }
		return e*2-1 ;
	}
	return t*2-1 ;
}

void InstrumentView::HostModSelect(int q,int d) {
	if (q<0 || q>=MOD_SOURCES) return ;
	modSrc_=q ;
	if (d>0 && d<MD_COUNT && current_) {
		Variable *v=((SampleInstrument *)current_)->FindVariable(SIP_M_DEST(q)) ;
		if (v) v->SetInt(d) ;
	}
	onInstrumentChange() ;   // (las cajas de abajo, de la fuente nueva)
	isDirty_=true ;
}

float InstrumentView::HostShape(SampleInstrument *si,int k,float t) { return modShapeAt(si,k,t) ; }

// ¿la fuente k mueve algo?
bool InstrumentView::modAny(SampleInstrument *si,int k) {
	for (int d=1;d<MD_COUNT;d++) if (si->ModAmount(k,d)) return true ;
	return false ;
}

void InstrumentView::drawSynthMod(SampleInstrument *si,int X,int Y,int W,int H) {
	// la matriz completa: arriba las cuatro fuentes (su color, su forma y su
	// ritmo, grandes), abajo los 8 destinos con el monto de cada una. La fuente que se
	// edita va rellena; el destino que se edita, resaltado
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL) ;
	GUIColor dim=Mix(bg,fg,45), faint=Mix(bg,fg,16), panel=Mix(bg,fg,9) ;
	static const char *srcN[MOD_SOURCES]={"LFO 1","LFO 2","ENV 2","VEL"} ;
	int k=modSrc_ ;
	int dk=si->GetSimpler(SIP_M_DEST(k)) ;
	const int NW=150, HH=74 ;
	int cw=(W-NW-8)/MOD_SOURCES ;
	// las fuentes: el nombre; la forma, grande; el ritmo (o los tiempos), grande
	for (int q=0;q<MOD_SOURCES;q++) {
		int x=X+NW+q*cw ;
		bool on=modAny(si,q) ;
		GUIColor mc=modInk(q,bg) ;
		GUIColor ink=on?mc:dim ;
		if (q==k) { FillRect(x+2,Y+4,cw-4,HH-2,on?mc:fg,8) ; ink=panel ; }
		DrawText(x+(cw-16*int(strlen(srcN[q])))/2,Y+7,srcN[q],ink,1) ;
		int px=x+8, pw=cw-16, py0=Y+27, ph=20, pyl=-1 ;
		for (int xx=0;xx<=pw;xx+=2) {
			int yy=py0+ph/2-int(modShapeAt(si,q,float(xx)/pw)*ph/2) ;
			int a0=pyl<0?yy:(yy<pyl?yy:pyl), a1=pyl<0?yy:(yy>pyl?yy:pyl) ;
			FillRect(px+xx,a0,2,a1-a0+2,ink) ;
			pyl=yy ;
		}
		char r[16]="" ;
		if (q<2) snprintf(r,sizeof(r),"%s",SampleInstrument::ModRateName(si->GetSimpler(SIP_M_RATE(q)))) ;
		else if (q==2) snprintf(r,sizeof(r),"%d+%d",SampleInstrument::ModEnvMs(si->GetSimpler(SIP_M_SHAPE(q))),SampleInstrument::ModEnvMs(si->GetSimpler(SIP_M_RATE(q)))) ;
		if (r[0]) {
			int big=(16*int(strlen(r))<=cw-8) ;
			int tw=(big?16:8)*int(strlen(r)) ;
			DrawText(x+(cw-tw)/2,Y+HH-(big?22:16),r,ink,big?1:0) ;
		}
	}
	// los destinos
	int y0=Y+HH+6, rh=(Y+H-4-y0)/(MD_COUNT-1) ;
	if (hostMods_) { HostMod hm ; hm.X=X ; hm.Y=Y ; hm.W=W ; hm.H=H ; hm.nw=NW ; hm.hh=HH ; hm.cw=cw ; hm.y0=y0 ; hm.rh=rh ; hostMods_->push_back(hm) ; }
	for (int d=1;d<MD_COUNT;d++) {
		int y=y0+(d-1)*rh ;
		if (d==dk) FillRect(X+2,y,W-4,rh-2,faint,5) ;
		std::string n=modDestName(d) ;
		for (size_t ci=0;ci<n.size();ci++) n[ci]=(char)toupper((unsigned char)n[ci]) ;
		if (TextLen(n)>9) n=n.substr(0,9) ;
		bool any=false ;
		for (int q=0;q<MOD_SOURCES;q++) if (si->ModAmount(q,d)) any=true ;
		DrawText(X+10,y+(rh-16)/2,n.c_str(),(d==dk||any)?fg:dim,1) ;
		for (int q=0;q<MOD_SOURCES;q++) {
			int x=X+NW+q*cw, a=si->ModAmount(q,d) ;
			GUIColor mc=modInk(q,bg) ;
			if (a) FillRect(x+6,y+2,cw-12,rh-6,Mix(bg,mc,30+(a<0?-a:a)*50/100),6) ;
			if (q==k && d==dk) { FillRect(x+4,y,cw-8,rh-2,fg,7) ; FillRect(x+7,y+3,cw-14,rh-8,a?Mix(bg,mc,30+(a<0?-a:a)*50/100):bg,5) ; }
			char t[8] ;
			snprintf(t,sizeof(t),a?"%+d":".",a) ;
			DrawText(x+(cw-16*int(strlen(t)))/2,y+(rh-16)/2,t,a?fg:dim,1) ;
		}
	}
}

// trk2als: el sinte, MÁS (cómo sale): las flechas el volumen, A + ← → el
// paneo, A + ↑ ↓ el transporte (de semitono en semitono) y L / R las voces
bool InstrumentView::processOutEdit(unsigned short mask,bool pressed) {
	if (!isSynth() || !gridMode_) { envNoteOff() ; outEdit_=false ; return false ; }
	const unsigned short arrows=EPBM_UP|EPBM_DOWN|EPBM_LEFT|EPBM_RIGHT ;
	if ((mask&(EPBM_SELECT|EPBM_R)) && (mask&arrows) && !(mask&EPBM_B)) {   // cambiar de pantalla: sale
		envNoteOff() ;
		outEdit_=false ;
		return false ;
	}
	if (mask&EPBM_SELECT) return false ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	char msg[48] ;
	if (!pressed) {
		if (pageTap_ && mask==0) {   // L o R solos: una voz menos / más
			Variable *v=si->FindVariable(SIP_S_POLY) ;
			int was=v->GetInt(), t=was+pageTap_ ;
			if (t<1) t=1 ;
			if (t>4) t=4 ;
			v->SetInt(t) ;
			outBox_=SIP_S_POLY ;
			snprintf(msg,sizeof(msg),t==1?"1 voz (mono)":"%d voces",t) ;
			View::SetNotification(msg) ;
			pageTap_=0 ;
			envAudition() ;
		}
		isDirty_=true ;
		return true ;
	}
	pageTap_=(mask==EPBM_L)?-1:(mask==EPBM_R)?1:0 ;
	isDirty_=true ;
	if (mask==EPBM_UP || mask==EPBM_DOWN) { hopDrawing(mask==EPBM_DOWN?1:-1) ; return true ; }
	if (mask==EPBM_START) { envNoteOff() ; Player::GetInstance()->EditorStart(viewData_->songX_,viewData_->songY_+viewData_->songOffset_) ; isDirty_=true ; return true ; }
	FourCC id=0 ; int d=0, lo=0, hi=0 ;
	if (mask==EPBM_LEFT || mask==EPBM_RIGHT) { id=SIP_S_VOL ; d=((mask==EPBM_RIGHT)?1:-1)*(drawRep_<4?1:2) ; lo=-36 ; hi=6 ; }
	else if ((mask&EPBM_A) && !(mask&EPBM_B) && (mask&(EPBM_LEFT|EPBM_RIGHT))) { id=SIP_S_PAN ; d=((mask&EPBM_RIGHT)?1:-1)*(drawRep_<4?2:5) ; lo=-50 ; hi=50 ; }
	else if ((mask&EPBM_A) && !(mask&EPBM_B) && (mask&(EPBM_UP|EPBM_DOWN))) {
		// el transporte de semitono en semitono (al mantener, con calma)
		if (drawRep_>0 && drawRep_%3) return true ;
		id=SIP_S_TRANSP ; d=(mask&EPBM_UP)?1:-1 ; lo=-48 ; hi=48 ;
	}
	if (id) {
		Variable *v=si->FindVariable(id) ;
		int was=v->GetInt() ;
		int nv=was+d ;
		if (nv<lo) nv=lo ;
		if (nv>hi) nv=hi ;
		v->SetInt(nv) ;
		drawCapture(id,was) ;
		outBox_=id ;
		if (id==SIP_S_VOL) snprintf(msg,sizeof(msg),"volumen %+d dB",nv) ;
		else if (id==SIP_S_PAN) snprintf(msg,sizeof(msg),nv==0?"paneo al centro":"paneo %+d",nv) ;
		else snprintf(msg,sizeof(msg),"transporte %+d st",nv) ;
		View::SetNotification(msg) ;
		envAudition() ;
	}
	return true ;
}

// el dibujo de MÁS: un punto en un plano, a los lados el paneo y hacia
// arriba el volumen (0 dB, la línea); abajo, en grande, el transporte y las voces
void InstrumentView::drawSynthOut(SampleInstrument *si,int X,int Y,int W,int H) {
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL) ;
	GUIColor cc=TrackColor(viewData_->songX_), dim=Mix(bg,fg,40), faint=Mix(bg,fg,20) ;
	int vol=si->GetSimpler(SIP_S_VOL), pan=si->GetSimpler(SIP_S_PAN) ;
	int tr=si->GetSimpler(SIP_S_TRANSP), poly=si->GetSimpler(SIP_S_POLY) ;
	int top=Y+12, bot=Y+H-60 ;               // el plano; abajo los números
	int left=X+24, right=X+W-24 ;
	int cx=(left+right)/2 ;
	FillRect(cx,top,1,bot-top,faint) ;                                // el centro
	int y0=bot-(0+36)*(bot-top)/42 ;                                   // 0 dB
	for (int x=left;x<right;x+=8) FillRect(x,y0,4,1,dim) ;
	DrawText(left-18,(top+bot)/2-8,"L",dim,1) ;
	DrawText(right+4,(top+bot)/2-8,"R",dim,1) ;
	DrawText(right-16*4,y0-20,"0 dB",dim,1) ;
	int px=left+(pan+50)*(right-left)/100 ;
	int py=bot-(vol+36)*(bot-top)/42 ;
	FillRect(px,py,1,bot-py,Mix(bg,cc,60)) ;                           // del piso al punto
	FillRect(px-12,py-12,24,24,cc,12) ;
	FillRect(px-5,py-5,10,10,bg,5) ;
	char t[24] ;
	snprintf(t,sizeof(t),"%+d st",tr) ;
	DrawText(X+8,Y+H-40,t,fg,2) ;   // (si sale un aviso abajo, el plano lo deja ver)
	if (poly<=1) {
		int g=si->GetSimpler(SIP_S_GLIDE) ;
		if (g>0) snprintf(t,sizeof(t),"mono, glide %d ms",g) ;
		else snprintf(t,sizeof(t),"mono") ;
	} else snprintf(t,sizeof(t),"%d voces",poly) ;
	DrawText(X+W-16-16*int(strlen(t)),Y+H-28,t,dim,1) ;
}

// trk2als: el dibujo del sinte. Como en los demás: las flechas mueven lo que
// se ve (el timbre), A + flechas le dan forma (morph a los lados, armonía
// arriba / abajo) y L / R eligen cuál (el motor)
bool InstrumentView::processSynthEdit(unsigned short mask,bool pressed) {
	if (!isSynth() || !gridMode_) { envNoteOff() ; synthEdit_=false ; return false ; }
	const unsigned short arrows=EPBM_UP|EPBM_DOWN|EPBM_LEFT|EPBM_RIGHT ;
	if ((mask&(EPBM_SELECT|EPBM_R)) && (mask&arrows) && !(mask&EPBM_B)) {   // cambiar de pantalla: sale
		envNoteOff() ;
		synthEdit_=false ;
		return false ;
	}
	if (mask&EPBM_SELECT) return false ;   // Select solo (o deshacer): lo de siempre
	SampleInstrument *si=(SampleInstrument *)current_ ;
	char msg[48] ;
	if (!pressed) {
		if (pageTap_ && mask==0 && si->GetSimpler(SIP_S_SENG)==16) {   // el dx no cambia de motor
			View::SetNotification("dx: sus sonidos, en el navegador") ;
			pageTap_=0 ;
		}
		if (pageTap_ && mask==0) {   // L o R solos (tocar y soltar): el motor anterior / siguiente
			Variable *v=si->FindVariable(SIP_S_SENG) ;
			int was=v->GetInt() ;
			int t=PlaitsVoice::NextEngine(was,pageTap_) ;   // (solo los que se ofrecen)
			v->SetInt(t) ;
			synthEngineChanged(si,was,t) ;
			drawCapture(SIP_S_SENG,was) ;
			if (capping_) capEnd() ;
			synthBox_=SIP_S_SENG ;
			View::SetNotification(PlaitsVoice::EngineName(t)) ;
			pageTap_=0 ;
			envAudition() ;
		}
		isDirty_=true ;
		return true ;
	}
	pageTap_=(mask==EPBM_L)?-1:(mask==EPBM_R)?1:0 ;
	isDirty_=true ;
	if (mask==EPBM_UP || mask==EPBM_DOWN) { hopDrawing(mask==EPBM_DOWN?1:-1) ; return true ; }
	if (mask==EPBM_START) { envNoteOff() ; Player::GetInstance()->EditorStart(viewData_->songX_,viewData_->songY_+viewData_->songOffset_) ; isDirty_=true ; return true ; }
	FourCC id=0 ; int dir=0 ; const char *name="" ;
	if (mask==EPBM_LEFT || mask==EPBM_RIGHT) { id=SIP_S_STIMB ; dir=(mask==EPBM_RIGHT)?1:-1 ; name="timbre" ; }
	else if ((mask&EPBM_A) && !(mask&EPBM_B) && (mask&(EPBM_LEFT|EPBM_RIGHT))) { id=SIP_S_SMORPH ; dir=(mask&EPBM_RIGHT)?1:-1 ; name="morph" ; }
	else if ((mask&EPBM_A) && !(mask&EPBM_B) && (mask&(EPBM_UP|EPBM_DOWN))) { id=SIP_S_SHARM ; dir=(mask&EPBM_UP)?1:-1 ; name="armonia" ; }
	else if ((mask&EPBM_X) && !(mask&EPBM_B) && (mask&(EPBM_LEFT|EPBM_RIGHT)) && si->GetSimpler(SIP_S_SENG)==16) {   // dx: DESAFINA
		id=SIP_S_SDET ; dir=(mask&EPBM_RIGHT)?1:-1 ; name="desafina" ;
	}
	if (id) {
		Variable *v=si->FindVariable(id) ;
		int was=v->GetInt() ;
		int nv=was+dir*(drawRep_<4?2:6) ;   // fino, y al mantener acelera
		if (nv<0) nv=0 ;
		if (nv>100) nv=100 ;
		v->SetInt(nv) ;
		drawCapture(id,was) ;
		synthBox_=id ;
		// el aviso con el nombre que la macro tiene en este motor
		int eng=si->GetSimpler(SIP_S_SENG) ;
		std::string nm=id==SIP_S_SDET?std::string("DESAFINA"):PlaitsVoice::MacroName(eng,id==SIP_S_SHARM?0:id==SIP_S_STIMB?1:2) ;
		for (size_t q=0;q<nm.size();q++) if (nm[q]>='A' && nm[q]<='Z') nm[q]=nm[q]-'A'+'a' ;
		if (nm.empty()) nm=name ;
		if ((id==SIP_S_SHARM && (eng==0 || eng==10 || eng==11)) || id==SIP_S_SDET) snprintf(msg,sizeof(msg),"%s %d ct",nm.c_str(),(nv+1)/2) ;
		else if (id==SIP_S_SMORPH && eng==11) snprintf(msg,sizeof(msg),"%s %s",nm.c_str(),PlaitsVoice::ChipShapeName(nv)) ;
		else snprintf(msg,sizeof(msg),"%s %d",nm.c_str(),nv) ;
		View::SetNotification(msg) ;
		envAudition() ;
	}
	return true ;
}

// la onda que sale del sinte con sus macros como están (un do grave, unos
// ciclos), y el nombre del motor en grande. Se vuelve a calcular solo al
// cambiar algo
// el valor de la caja (sin palancas ni automatización)
static int boxValue(SampleInstrument *si,FourCC id) {
	Variable *v=si->FindVariable(id) ;
	return v?v->GetInt():0 ;
}

void InstrumentView::drawSynth(SampleInstrument *si,int X,int Y,int W,int H,bool pads) {
	static PlaitsVoice *scope=0 ;
	static std::vector<short> buf ;
	static int key[5]={-1,-1,-1,-1,-1} ;
	const int N=1200, SKIP=1500 ;
	// (con lo que dicen las cajas, sin las palancas: si no, mientras se empuja
	// cambia en cada cuadro y la onda se volvía a calcular 25 veces por
	// segundo, un render entero del sinte que se comía al audio)
	int eng=boxValue(si,SIP_S_SENG), hr=boxValue(si,SIP_S_SHARM), tb=boxValue(si,SIP_S_STIMB), mo=boxValue(si,SIP_S_SMORPH) ;
	if (eng<0) eng=0 ;
	if (eng>=PlaitsVoice::ENGINES) eng=PlaitsVoice::ENGINES-1 ;
	int pa=boxValue(si,SIP_S_SPATCH) ;
	if (eng==PlaitsVoice::ACID) pa=1000+boxValue(si,SIP_S_ADEC)*2+boxValue(si,SIP_S_AWAV) ;   // (el acid: lo que cambia su onda)
	if (key[0]!=eng || key[1]!=hr || key[2]!=tb || key[3]!=mo || key[4]!=pa || buf.empty()) {
		if (key[0]!=eng || !scope) { delete scope ; scope=new PlaitsVoice() ; }   // motor nuevo: desde limpio
		key[0]=eng ; key[1]=hr ; key[2]=tb ; key[3]=mo ; key[4]=pa ;
		if (eng!=PlaitsVoice::ACID) scope->SetDxPatch(pa) ;
		buf.assign(SKIP+N,0) ;
		if (eng==PlaitsVoice::ACID) {   // trk2als: el acid: su propia 303
			AcidVoice av ;
			av.Set(hr/100.0f,tb/100.0f,mo/100.0f,si->GetSimpler(SIP_S_ADEC)/100.0f,0.5f,0.1f,si->GetSimpler(SIP_S_AWAV)) ;
			av.Trigger(36,false) ;
			av.Render(36.0f,&buf[0],SKIP+N,1) ;
		} else {
		scope->Trigger() ;
		scope->SetGate(true) ;   // (el dx: con la nota apretada)
		scope->Render(36.0f,eng,hr/100.0f,tb/100.0f,mo/100.0f,&buf[0],SKIP+N,1) ;
		}
	}
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL) ;
	const short *d=&buf[SKIP] ;
	int peak=1 ;
	for (int i=0;i<N;i++) { int a=d[i]<0?-d[i]:d[i] ; if (a>peak) peak=a ; }
	if (peak<600) peak=600 ;   // (un motor callado no se infla a ruido)
	int top=Y+8, hh=H-64 ;     // abajo queda sitio para el nombre
	int WX=X, WW=W ;           // (con las palancas: chiquita, arriba a la derecha)
	if (pads) { top=Y+4 ; hh=48 ; WX=X+W/2 ; WW=W/2-8 ; }
	int mid=top+hh/2 ;
	if (!pads) FillRect(X,mid,W,1,Mix(bg,fg,18)) ;
	int py=mid ;
	// (columnas de 3 px y lo plano en un solo rectángulo: menos figuras que
	// dibujar en cada repintada)
	int rx=-1, rw=0, ry=0, rh=0 ;
	for (int x=0;x<WW;x+=3) {
		int i0=x*N/WW, i1=(x+3)*N/WW ;
		int lo=32767, hi=-32768 ;
		for (int i=i0;i<i1 && i<N;i++) { if (d[i]<lo) lo=d[i] ; if (d[i]>hi) hi=d[i] ; }
		int y0=mid-hi*(hh/2-4)/peak, y1=mid-lo*(hh/2-4)/peak ;
		if (x>0) { if (py<y0) y0=py ; if (py>y1) y1=py ; }   // unida a la anterior: una línea, no puntos
		py=mid-d[(i1<N?i1:N)-1]*(hh/2-4)/peak ;
		int w=(x+3<=WW)?3:WW-x ;
		int ty=y0-1, th=(y1-y0)+(pads?2:3) ;
		if (rx>=0 && rx+rw==WX+x && ty==ry && th==rh) { rw+=w ; continue ; }
		if (rx>=0) FillRect(rx,ry,rw,rh,fg) ;
		rx=WX+x ; rw=w ; ry=ty ; rh=th ;
	}
	if (rx>=0) FillRect(rx,ry,rw,rh,fg) ;
	int ny=pads?Y+8:Y+H-40 ;   // el nombre: abajo, o arriba si están las palancas
	DrawText(X+8,ny,PlaitsVoice::EngineName(eng),fg,2) ;   // (sin número: con otras letras se encimaba)
	if (eng==16) {   // dx: el patch que tiene (se elige en el navegador)
		int nx=X+8+(int)strlen(PlaitsVoice::EngineName(eng))*32+16 ;
		if (pads) DrawText(X+8,ny+36,PlaitsVoice::DxPatchName(pa),Mix(bg,fg,65),1) ;
		else DrawText(nx,Y+H-28,PlaitsVoice::DxPatchName(pa),Mix(bg,fg,65),1) ;
	}
	DrawText(X+W-8-16*3,Y+H-28,"L R",Mix(bg,fg,g_chanchoHost?16:50),1) ;
	if (!pads) return ;
	drawPads(si,X,W,Y+84,160,eng==16?Y+64:Y+42) ;   // (el nombre de lado no tapa el del motor ni el patch del dx)
}

bool InstrumentView::palancasHere() {
	return current_ && current_->GetType()==IT_SAMPLE && !kitMode_ && !sfMode_ ;
}

// trk2als: los dos pads de las palancas (en SINTE y en SAMPLER)
void InstrumentView::drawPads(SampleInstrument *si,int X,int W,int PY,int S,int topLim) {
	// trk2als: las palancas: cada eje con lo que tiene mapeado (el primero; si
	// hay más, "+n"). El punto va dentro del recorrido de ese mapeo y se mueve
	// con lo que suena (en "regresan", con la palanca; en "se quedan", la caja)
	bool mine=(chanchoStickTarget==(void *)si) ;
	const SampleInstrument::StickMap *mp=0 ;
	int nm=mine?si->StickMaps(mp):0 ;
	int first[4]={-1,-1,-1,-1}, count[4]={0,0,0,0} ;
	for (int i=0;i<nm;i++) { int ax=mp[i].axis ; if (first[ax]<0) first[ax]=i ; count[ax]++ ; }
	std::string nmTxt[4], valTxt[4] ;
	float frac[4]={0.5f,0.5f,0.5f,0.5f} ;
	int track=autoChannel() ;   // (un loop de audio: su pista)
	for (int ax=0;ax<4;ax++) {
		if (first[ax]<0) { nmTxt[ax]="--" ; continue ; }
		const SampleInstrument::StickMap &m=mp[first[ax]] ;
		int v ;
		if (InsertFx::IsTrackParam(m.id)) {   // envíos y FX: de la pista
			if (!trackStickNow(si,track,m.id,v)) v=0 ;
		} else v=si->GetSimpler(m.id) ;   // (con lo que mueve la palanca)
		nmTxt[ax]=stickParamName(si,m.id) ;
		if (count[ax]>1) { char t[8] ; snprintf(t,sizeof(t)," +%d",count[ax]-1) ; nmTxt[ax]+=t ; }
		valTxt[ax]=stickParamValue(si,m.id,v) ;
		int rlo,rhi ;
		SampleInstrument::StickRange(m,stickBaseNow(si,m),rlo,rhi) ;
		float lo=float(rlo), hi=float(rhi), f ;
		if (SampleInstrument::StickIsLog(m.id) && lo>0 && hi>0 && v>0) f=logf(v/lo)/logf(hi/lo) ;
		else f=(hi!=lo)?(v-lo)/(hi-lo):0.5f ;
		if (m.inv) f=1.0f-f ;
		frac[ax]=f ;
	}
	float raw[4] ;
	for (int k=0;k<4;k++) raw[k]=mine?chanchoStick[k]:0.0f ;
	drawStickPad(X+W/4-S/2,PY,S,nmTxt[1].c_str(),valTxt[1].c_str(),frac[1],nmTxt[0].c_str(),valTxt[0].c_str(),frac[0],raw[0]!=0 || raw[1]!=0,topLim) ;
	drawStickPad(X+3*W/4-S/2,PY,S,nmTxt[3].c_str(),valTxt[3].c_str(),frac[3],nmTxt[2].c_str(),valTxt[2].c_str(),frac[2],raw[2]!=0 || raw[3]!=0,topLim) ;
}

// trk2als: el nombre corto de lo que mueve una palanca, y su valor
std::string InstrumentView::stickParamName(SampleInstrument *si,FourCC id) {
	std::string n=StickNameOf(si,id) ;
	if (!n.empty()) return n ;
	// lo demás: el nombre de su caja, si está en esta página
	IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
	for (it->Begin();!it->IsDone();it->Next()) {
		UIField &f=it->CurrentItem() ;
		if (f.IsStatic()) continue ;
		if (((UIIntVarField &)f).GetVariableID()!=id) continue ;
		char t[96] ;
		((UIIntVarField &)f).Text(t,sizeof(t)) ;
		char *c=strstr(t,": ") ;
		if (c) *c=0 ;
		return t ;
	}
	char t[5]={char(id&0xFF),char((id>>8)&0xFF),char((id>>16)&0xFF),char((id>>24)&0xFF),0} ;
	return t ;
}

std::string InstrumentView::StickNameOf(SampleInstrument *si,FourCC id) {
	{
		int fs,fp ;
		if (InsertFx::IsParamId(id,fs,fp)) {   // trk2als: una perilla de FX: su nombre (según su tipo)
			int t=Mixer::GetInstance()->GetFxType(g_fxNameChain,fs) ;
			if (t==InsertFx::NONE || fp>=InsertFx::ParamCount(t)) return fs?"FX2 vacío":"FX1 vacío" ;
			return InsertFx::ParamName(t,fp) ;
		}
	}
	int eng=si->GetSimpler(SIP_S_SENG) ;
	if (id==(FourCC)SIP_S_SHARM) return PlaitsVoice::MacroName(eng,0) ;
	if (id==(FourCC)SIP_S_STIMB) return PlaitsVoice::MacroName(eng,1) ;
	if (id==(FourCC)SIP_S_SMORPH) return PlaitsVoice::MacroName(eng,2) ;
	static const struct { FourCC id ; const char *n ; } names[]={
		{SIP_S_FHZ,"FREQ"},{SIP_S_FQ,"RESO"},{SIP_S_FST,"ENV"},{SIP_P_SEND0,"ENVIO 1"},{SIP_P_SEND1,"ENVIO 2"},
		{SIP_S_ATK,"ATTACK"},{SIP_S_DEC,"DECAY"},{SIP_S_SUS,"SUSTAIN"},{SIP_S_REL,"RELEASE"},
		{SIP_S_FATK,"F ATTACK"},{SIP_S_FDEC,"F DECAY"},{SIP_S_FSUS,"F SUSTAIN"},{SIP_S_FREL,"F RELEASE"},
		{SIP_S_SCOLOR,"COLOR"},{SIP_S_SDET,"DESAFINA"},{SIP_S_VOL,"VOLUMEN"},{SIP_S_PAN,"PAN"},
		{SIP_S_GLIDE,"GLIDE"},{SIP_S_TRANSP,"TRANSP"},
		{SIP_S_START,"INICIO"},{SIP_S_END,"FIN"},{SIP_S_DETUNE,"DETUNE"},   // trk2als: el Sampler
		{SIP_S_ADEC,"DECAY"},{SIP_S_AACC,"ACENTO"},{SIP_S_ASLD,"SLIDE"},{SIP_S_AWAV,"ONDA"}   // trk2als: el acid
	} ;
	for (size_t i=0;i<sizeof(names)/sizeof(names[0]);i++) if (names[i].id==id) return names[i].n ;
	return "" ;
}

std::string InstrumentView::stickParamValue(SampleInstrument *si,FourCC id,int v) {
	char b[24] ;
	{
		int fs,fp ;
		if (InsertFx::IsParamId(id,fs,fp)) {
			int t=Mixer::GetInstance()->GetFxType(fxChain(),fs) ;
			if (t==InsertFx::NONE) return "--" ;
			InsertFx::ParamText(t,fp,v,b,sizeof(b)) ;
			return b ;
		}
	}
	int eng=si->GetSimpler(SIP_S_SENG) ;
	if (id==(FourCC)SIP_S_FHZ) {
		if (v>=10000) snprintf(b,sizeof(b),"%dkHz",(v+500)/1000) ;
		else if (v>=1000) snprintf(b,sizeof(b),"%d.%dkHz",v/1000,(v%1000)/100) ;
		else snprintf(b,sizeof(b),"%dHz",v) ;
	} else if (id==(FourCC)SIP_S_SHARM && (eng==0 || eng==10 || eng==11)) snprintf(b,sizeof(b),"%dct",(v+1)/2) ;
	else if (id==(FourCC)SIP_S_SDET) snprintf(b,sizeof(b),"%dct",(v+1)/2) ;
	else if (id==(FourCC)SIP_S_AWAV) snprintf(b,sizeof(b),"%s",v?"cuadrada":"sierra") ;
	else if (id==(FourCC)SIP_S_SMORPH && eng==11) snprintf(b,sizeof(b),"%s",PlaitsVoice::ChipShapeName(v)) ;
	else if (id==(FourCC)SIP_P_SEND0 || id==(FourCC)SIP_P_SEND1 || id==(FourCC)SIP_S_FQ || id==(FourCC)SIP_S_SCOLOR) snprintf(b,sizeof(b),"%d%%",v) ;
	else if (id==(FourCC)SIP_S_ATK || id==(FourCC)SIP_S_DEC || id==(FourCC)SIP_S_REL || id==(FourCC)SIP_S_FATK ||
	         id==(FourCC)SIP_S_FDEC || id==(FourCC)SIP_S_FREL || id==(FourCC)SIP_S_GLIDE) snprintf(b,sizeof(b),"%dms",v) ;
	else if (id==(FourCC)SIP_S_SUS || id==(FourCC)SIP_S_FSUS || id==(FourCC)SIP_S_VOL) snprintf(b,sizeof(b),"%ddB",v) ;
	else if (id==(FourCC)SIP_S_START || id==(FourCC)SIP_S_END) snprintf(b,sizeof(b),"%d%%",v) ;
	else if (id==(FourCC)SIP_S_TRANSP) snprintf(b,sizeof(b),"%+dst",v) ;
	else if (id==(FourCC)SIP_S_DETUNE) snprintf(b,sizeof(b),"%+dct",v) ;
	else snprintf(b,sizeof(b),"%d",v) ;
	return b ;
}

// trk2als: el clic de una palanca en esta pantalla. Con los recuadros a la
// vista y la palanca empujada ("regresan"): fija lo que suena
// trk2als: B + A + clic de una palanca: fuera sus curvas (en este clip)
bool InstrumentView::StickDelete(int p) {
	if (!current_ || current_->GetType()!=IT_SAMPLE) return false ;
	if ((View::physMask_&(EPBM_B|EPBM_A))!=(EPBM_B|EPBM_A)) return false ;
	baStick_=true ;
	deleteStickLanes(p) ;
	return true ;
}

// trk2als: el clic de una palanca empujada ("regresan"), en cualquier
// pantalla: lo que suena se queda fijo en las cajas del instrumento que
// mueven las palancas (se deshace aquí, en el instrumento)
const char *InstrumentView::StickFixAny(int p,void *target,int track) {
	if (chanchoStickPaused) return 0 ;   // (un diálogo de mapeo abierto)
	SampleInstrument *si=(SampleInstrument *)target ;
	if (!si) return "esta pista no tiene instrumento" ;
	if (chanchoStickMode!=0) return "en 'se quedan' ya se queda ahí" ;
	if (chanchoStick[2*p]==0 && chanchoStick[2*p+1]==0) {
		return "empuja la palanca y presiona" ;
	}
	const SampleInstrument::StickMap *mp ;
	int n=si->StickMaps(mp) ;
	bool any=false ;
	for (int i=0;i<n;i++) if (mp[i].axis/2==p && chanchoStick[mp[i].axis]!=0) any=true ;
	if (!any) return p?"la palanca derecha no mueve nada aquí":"la palanca izquierda no mueve nada aquí" ;
	ParamSnap before=snapOf(si,track) ;   // (fijar se deshace)
	si->StickFix(p,track) ;
	pushParamSnap(before) ;
	isDirty_=true ;
	return p?"palanca derecha: fijada":"palanca izquierda: fijada" ;
}

// trk2als: Select + clic de una palanca: la caja donde estás, a la palanca
// que muevas (lo manda AppWindow)
void InstrumentView::StickClick(int p,int track) {
	(void)p ; (void)track ;
	if (!current_ || current_->GetType()!=IT_SAMPLE) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	if (mapState_) return ;
	// sin empujar: la caja donde estás (la iluminada: en el dibujo no es el
	// foco de siempre), a la palanca que muevas
	FourCC here=0 ;
	if (drawEditing()) {
		if (fadeEdit_) here=fadeSel_?SIP_S_FOUT:SIP_S_FIN ;
		else if (envEdit_) here=envID(envSel_) ;
		else if (filtEdit_) here=filtBox_ ;
		else if (synthEdit_) here=synthBox_ ;
		else if (outEdit_) here=outBox_ ;
		else if (modEdit_) here=modBox_ ;
	}
	UIField *f=0 ;
	if (here) {
		IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
		for (it->Begin();!it->IsDone();it->Next()) {
			UIField &g=it->CurrentItem() ;
			if (!g.IsStatic() && ((UIIntVarField &)g).GetVariableID()==here) { f=&g ; break ; }
		}
	}
	if (!f) f=GetFocus() ;
	if (!f || f->IsStatic()) return ;
	UIIntVarField &vf=(UIIntVarField &)*f ;
	FourCC id=vf.GetVariableID() ;
	if (modSrcOf(id)>=0) return ;   // (lo de MOD no: es otra fuente)
	// lo que no tiene un recorrido (cambia el sonido entero): no va a una palanca
	if (id==(FourCC)SIP_S_SENG || id==(FourCC)SIP_S_MODE || id==(FourCC)SIP_S_POLY) {
		View::SetNotification("ese no va a una palanca") ;
		return ;
	}
	if (!si->FindVariable(id) || vf.Min()>=vf.Max()) return ;
	mapId_=id ;
	mapName_=stickParamName(si,id) ;
	mapLo_=vf.Min() ; mapHi_=vf.Max() ;
	if (id==(FourCC)SIP_S_FHZ && mapLo_<30) mapLo_=30 ;
	mapAxis_=-1 ;
	mapState_=1 ;
	chanchoStickPaused=true ;
	DrawView() ;
}

// trk2als: deshacer los parámetros: la foto de todo el instrumento (y los
// envíos de su pista)
InstrumentView::ParamSnap InstrumentView::snapNow() {
	int track=-1 ;
	for (int k=0;k<SONG_CHANNEL_COUNT;k++)
		if (viewData_->project_->GetTrackInstrument(k)==viewData_->currentInstrument_) { track=k ; break ; }
	return snapOf(current_,track) ;
}

// la foto de un instrumento cualquiera (el que mueven las palancas puede no
// ser el que se ve) y los envíos de su pista
InstrumentView::ParamSnap InstrumentView::snapOf(I_Instrument *in,int track) {
	ParamSnap s ;
	s.instr=in ;
	s.track=-1 ;
	s.send[0]=s.send[1]=0 ;
	s.seq=0 ;
	if (!in) return s ;
	IteratorPtr<Variable> it(in->GetIterator()) ;
	for (it->Begin();!it->IsDone();it->Next()) {
		Variable &v=it->CurrentItem() ;
		if (v.GetID()==(FourCC)SIP_S_ETAB) { s.vals.push_back("") ; continue ; }   // (qué pestaña se ve: no es un cambio)
		const char *t=v.GetString() ;
		s.vals.push_back(t?t:"") ;
	}
	s.track=(track>=0 && track<SONG_CHANNEL_COUNT)?track:-1 ;
	if (s.track>=0) {
		s.send[0]=Mixer::GetInstance()->GetSend(0,s.track) ;
		s.send[1]=Mixer::GetInstance()->GetSend(1,s.track) ;
	}
	fxTake(s,fxMode_?fxChain():s.track) ;   // trk2als: los FX también se deshacen
	return s ;
}

void InstrumentView::fxTake(ParamSnap &s,int chain) {
	Mixer *mx=Mixer::GetInstance() ;
	s.fxc=(chain>=0 && chain<Mixer::FX_CHAINS)?chain:-1 ;
	for (int k=0;k<2;k++) {
		s.ft[k]=s.fxc>=0?(unsigned char)mx->GetFxType(s.fxc,k):0 ;
		s.fo[k]=s.fxc>=0?(mx->GetFxOff(s.fxc,k)?1:0):0 ;
		for (int j=0;j<6;j++) s.fp[k][j]=s.fxc>=0?(short)mx->GetFxPar(s.fxc,k,j):0 ;
	}
}

bool InstrumentView::sameSnap(const ParamSnap &a,const ParamSnap &b) {
	if (a.fxc!=b.fxc || memcmp(a.ft,b.ft,2) || memcmp(a.fo,b.fo,2) || memcmp(a.fp,b.fp,sizeof(a.fp))) return false ;
	return a.instr==b.instr && a.vals==b.vals && a.track==b.track && a.send[0]==b.send[0] && a.send[1]==b.send[1] ;
}

void InstrumentView::pushParamSnap(ParamSnap &s) {
	s.seq=++undoSeq_ ;
	paramUndo_.push_back(s) ;
	viewData_->UndoDid(ViewData::U_INSTR,s.seq,viewData_->currentInstrument_) ;   // trk2als: (el deshacer global)
	if (paramUndo_.size()>48) paramUndo_.erase(paramUndo_.begin()) ;
	paramRedo_.clear() ;
}

void InstrumentView::restoreSnap(const ParamSnap &s) {
	if (!current_ || s.instr!=current_) return ;
	MixerService::GetInstance()->Lock() ;   // (el audio los lee)
	size_t i=0 ;
	IteratorPtr<Variable> it(current_->GetIterator()) ;
	for (it->Begin();!it->IsDone() && i<s.vals.size();it->Next(),i++) {
		Variable &v=it->CurrentItem() ;
		if (v.GetID()==(FourCC)SIP_S_ETAB) continue ;
		const char *t=v.GetString() ;
		if (!t || s.vals[i]!=t) v.SetString(s.vals[i].c_str()) ;
	}
	if (s.track>=0) {
		Mixer::GetInstance()->SetSend(0,s.track,s.send[0]) ;
		Mixer::GetInstance()->SetSend(1,s.track,s.send[1]) ;
	}
	if (s.fxc>=0) {   // trk2als: los FX como estaban
		Mixer *mx=Mixer::GetInstance() ;
		bool typeCh=false ;
		for (int k=0;k<2;k++) {
			if (mx->GetFxType(s.fxc,k)!=s.ft[k]) { mx->SetFxType(s.fxc,k,s.ft[k]) ; typeCh=true ; }
			for (int j=0;j<6;j++) mx->SetFxPar(s.fxc,k,j,s.fp[k][j]) ;
			mx->SetFxOff(s.fxc,k,s.fo[k]!=0) ;
		}
		if (typeCh) InsertFx::Reset(s.fxc) ;
	}
	MixerService::GetInstance()->Unlock() ;
	if (current_->GetType()==IT_SAMPLE) ((SampleInstrument *)current_)->StickSync() ;
}

bool InstrumentView::paramUndoStep(bool redo) {
	std::vector<ParamSnap> &from=redo?paramRedo_:paramUndo_ ;
	std::vector<ParamSnap> &to=redo?paramUndo_:paramRedo_ ;
	if (from.empty()) return true ;
	ParamSnap s=from.back() ;
	from.pop_back() ;
	ParamSnap now=snapNow() ;
	fxTake(now,s.fxc) ;   // (los FX de la misma cadena que la foto)
	now.seq=s.seq ;
	to.push_back(now) ;
	restoreSnap(s) ;
	onInstrumentChange() ;   // (las cajas, con lo de antes)
	View::SetNotification(redo?"rehecho":"deshecho") ;
	isDirty_=true ;
	return true ;
}

// trk2als: dónde está la caja de un mapeo ahora (el centro de su órbita)
int InstrumentView::stickBaseNow(SampleInstrument *si,const SampleInstrument::StickMap &m) {
	if (InsertFx::IsTrackParam(m.id)) {   // envíos y FX: de la pista
		int v ;
		return trackBase(autoChannel(),m.id,v)?v:0 ;
	}
	Variable *v=si->FindVariable(m.id) ;
	return v?v->GetInt():0 ;
}

// trk2als: PALANCAS: el renglón elegido a sus cajas (false si no hay mapeos)
bool InstrumentView::palLoad(SampleInstrument *si) {
	si->StickSync() ;
	const SampleInstrument::StickMap *mp ;
	int n=si->StickMaps(mp) ;
	if (n<=0) { palRow_=-1 ; return false ; }
	if (palRow_<0) palRow_=0 ;
	if (palRow_>=n) palRow_=n-1 ;
	const SampleInstrument::StickMap &m=mp[palRow_] ;
	int lo,hi ;   // (se ven en valores reales: los extremos alrededor de la caja de ahora)
	SampleInstrument::StickRange(m,stickBaseNow(si,m),lo,hi) ;
	palVar_[0]->SetInt(m.axis,false) ;
	palVar_[1]->SetInt(lo,false) ;
	palVar_[2]->SetInt(hi,false) ;
	palVar_[3]->SetInt(m.inv?1:0,false) ;
	palShown_[0]=lo ; palShown_[1]=hi ;
	return true ;
}

// trk2als: el plugin: el mouse en los renglones de PALANCAS
int InstrumentView::HostPalBox(FourCC id) {
	return id==(FourCC)PAL_EJE?0:id==(FourCC)PAL_LO?1:id==(FourCC)PAL_HI?2:id==(FourCC)PAL_INV?3:-1 ;
}

void InstrumentView::HostPalSelect(int i) {
	if (!palancasHere()) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	si->StickSync() ;
	const SampleInstrument::StickMap *mp ;
	int n=si->StickMaps(mp) ;
	if (i<0 || i>=n) return ;
	palRow_=i ;
	onInstrumentChange() ;   // (las cajas: las del renglón)
	isDirty_=true ;
}

int InstrumentView::HostPalAxis(int i) {
	if (i<0) i=palRow_ ;   // (-1: el elegido)
	HostPalSelect(i) ;
	if (!palancasHere() || palRow_!=i) return -1 ;
	int was=palVar_[0]->GetInt()&3, want=(was+1)&3 ;
	palVar_[0]->SetInt(want,false) ;
	PalWrite() ;   // (si ya mueve 3, se queda en el suyo)
	onInstrumentChange() ;
	return (palVar_[0]->GetInt()&3)==want?want:-1 ;
}

void InstrumentView::HostPalEdge(bool hi) {
	if (!palancasHere() || palRow_<0) return ;
	int lo=0, mx=0 ;
	if (!HostRange(hi?(FourCC)PAL_HI:(FourCC)PAL_LO,lo,mx)) return ;
	palVar_[hi?2:1]->SetInt(hi?mx:lo,false) ;
	PalWrite() ;
	onInstrumentChange() ;
}

void InstrumentView::HostPalInvert() {
	if (!palancasHere() || palRow_<0) return ;
	palVar_[3]->SetInt(palVar_[3]->GetInt()?0:1,false) ;
	PalWrite() ;
	onInstrumentChange() ;
}

void InstrumentView::HostPalRemove(int i) {
	if (!palancasHere()) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	si->StickSync() ;
	const SampleInstrument::StickMap *mp ;
	int n=si->StickMaps(mp) ;
	if (i<0 || i>=n) return ;
	SampleInstrument::StickMap all[SampleInstrument::STICK_MAPS] ;
	int k=0 ;
	for (int j=0;j<n;j++) if (j!=i) all[k++]=mp[j] ;
	si->StickSetMaps(all,k) ;
	if (palRow_>=k) palRow_=k-1 ;
	onInstrumentChange() ;
	isDirty_=true ;
}

// las cajas del renglón, de vuelta al mapeo
void InstrumentView::PalWrite() {
	if (!current_ || current_->GetType()!=IT_SAMPLE) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	si->StickSync() ;
	const SampleInstrument::StickMap *mp ;
	int n=si->StickMaps(mp) ;
	if (palRow_<0 || palRow_>=n) return ;
	SampleInstrument::StickMap all[SampleInstrument::STICK_MAPS] ;
	for (int i=0;i<n;i++) all[i]=mp[i] ;
	SampleInstrument::StickMap m=all[palRow_] ;
	m.axis=palVar_[0]->GetInt()&3 ;
	// desde / hasta se editan en valores reales; se guardan como distancia a
	// la caja (solo el que se movió: el otro puede estar topado)
	int base=stickBaseNow(si,m) ;
	if (palVar_[1]->GetInt()!=palShown_[0]) { m.lo=SampleInstrument::StickOffset(m,base,palVar_[1]->GetInt()) ; palShown_[0]=palVar_[1]->GetInt() ; }
	if (palVar_[2]->GetInt()!=palShown_[1]) { m.hi=SampleInstrument::StickOffset(m,base,palVar_[2]->GetInt()) ; palShown_[1]=palVar_[2]->GetInt() ; }
	m.inv=palVar_[3]->GetInt()!=0 ;
	if (m.axis!=all[palRow_].axis) {   // otro eje: si ya mueve 3, se queda en el suyo
		int on=0 ;
		for (int i=0;i<n;i++) if (i!=palRow_ && all[i].axis==m.axis) on++ ;
		if (on>=SampleInstrument::STICK_PER_AXIS) {
			m.axis=all[palRow_].axis ;
			palVar_[0]->SetInt(m.axis,false) ;
			View::SetNotification("esa palanca ya mueve 3") ;
		}
	}
	// el último que se tocó, hasta arriba (a la mano)
	for (int i=palRow_;i>0;i--) all[i]=all[i-1] ;
	all[0]=m ;
	palRow_=0 ;
	si->StickSetMaps(all,n) ;
	isDirty_=true ;
}

// en su dibujo: L / R el renglón; ← → hasta; A + ← → desde; A + ↑ ↓ el eje;
// X + ← → invierte; B + A quita el mapeo
bool InstrumentView::processPalEdit(unsigned short mask,bool pressed) {
	if (!palancasHere() || !gridMode_) { palEdit_=false ; return false ; }
	const unsigned short arrows=EPBM_UP|EPBM_DOWN|EPBM_LEFT|EPBM_RIGHT ;
	if ((mask&(EPBM_SELECT|EPBM_R)) && (mask&arrows) && !(mask&EPBM_B)) { palEdit_=false ; return false ; }
	if (mask&EPBM_SELECT) return false ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	si->StickSync() ;
	const SampleInstrument::StickMap *mp ;
	int n=si->StickMaps(mp) ;
	char msg[64] ;
	if (!pressed) {
		if (pageTap_ && mask==0) {   // L o R solos: el renglón de arriba / abajo
			int t=palRow_+pageTap_ ;
			if (t>=n) t=n-1 ;
			if (t<0) t=0 ;
			if (n>0 && t!=palRow_) {
				palRow_=t ;
				onInstrumentChange() ;
				View::SetNotification(stickParamName(si,mp[t].id).c_str()) ;
			}
			pageTap_=0 ;
		}
		isDirty_=true ;
		return true ;
	}
	pageTap_=(mask==EPBM_L)?-1:(mask==EPBM_R)?1:0 ;
	isDirty_=true ;
	if (mask==EPBM_UP || mask==EPBM_DOWN) { hopDrawing(mask==EPBM_DOWN?1:-1) ; return true ; }
	if (mask==EPBM_START) { envNoteOff() ; Player::GetInstance()->EditorStart(viewData_->songX_,viewData_->songY_+viewData_->songOffset_) ; return true ; }
	if (n<=0 || palRow_<0 || palRow_>=n) return true ;
	if (mask==(EPBM_B|EPBM_A)) {   // B + A: quita este mapeo
		std::string nm=stickParamName(si,mp[palRow_].id) ;
		SampleInstrument::StickMap all[SampleInstrument::STICK_MAPS] ;
		int k=0 ;
		for (int i=0;i<n;i++) if (i!=palRow_) all[k++]=mp[i] ;
		si->StickSetMaps(all,k) ;
		if (palRow_>=k) palRow_=k-1 ;
		onInstrumentChange() ;
		snprintf(msg,sizeof(msg),"%s: sin palanca",nm.c_str()) ;
		View::SetNotification(msg) ;
		return true ;
	}
	FourCC id=0 ;
	unsigned short arrow=0 ;
	if (mask==EPBM_LEFT || mask==EPBM_RIGHT) { id=PAL_HI ; arrow=(drawRep_>=4)?((mask==EPBM_RIGHT)?EPBM_UP:EPBM_DOWN):mask ; }
	else if ((mask&EPBM_A) && !(mask&EPBM_B) && (mask&(EPBM_LEFT|EPBM_RIGHT))) {
		id=PAL_LO ;
		bool r=(mask&EPBM_RIGHT)!=0 ;
		arrow=(drawRep_>=4)?(r?EPBM_UP:EPBM_DOWN):(r?EPBM_RIGHT:EPBM_LEFT) ;
	} else if ((mask&EPBM_A) && !(mask&EPBM_B) && (mask&(EPBM_UP|EPBM_DOWN))) {
		if (drawRep_>0 && drawRep_%3) return true ;
		int a=(palVar_[0]->GetInt()+((mask&EPBM_UP)?3:1))&3 ;
		palVar_[0]->SetInt(a) ;
		PalWrite() ;
		palBox_=PAL_EJE ;
		static const char *an[4]={"izq X","izq Y","der X","der Y"} ;
		View::SetNotification(an[a]) ;
		return true ;
	} else if ((mask&EPBM_X) && !(mask&EPBM_B) && (mask&(EPBM_LEFT|EPBM_RIGHT))) {
		if (drawRep_>0) return true ;
		palVar_[3]->SetInt(palVar_[3]->GetInt()?0:1) ;
		PalWrite() ;
		palBox_=PAL_INV ;
		View::SetNotification(palVar_[3]->GetInt()?"invertida":"sin invertir") ;
		return true ;
	}
	if (!id) return true ;
	// por su caja: mismos pasos (y en octavas la frecuencia)
	IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
	for (it->Begin();!it->IsDone();it->Next()) {
		UIField &f=it->CurrentItem() ;
		if (!f.IsStatic() && ((UIIntVarField &)f).GetVariableID()==id) { ((UIIntVarField &)f).ProcessArrow(arrow) ; break ; }
	}
	palBox_=id ;
	n=si->StickMaps(mp) ;   // (ya movido: el editado va hasta arriba)
	if (palRow_<0 || palRow_>=n) return true ;
	snprintf(msg,sizeof(msg),"%s %s",id==(FourCC)PAL_HI?"hasta":"desde",
	         stickParamValue(si,mp[palRow_].id,palVar_[id==(FourCC)PAL_HI?2:1]->GetInt()).c_str()) ;
	View::SetNotification(msg) ;
	return true ;
}

// la lista: un renglón por mapeo; el último que se tocó (o se mapeó), hasta arriba
void InstrumentView::drawStickList(SampleInstrument *si,int X,int Y,int W,int H) {
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL) ;
	GUIColor dim=Mix(bg,fg,50) ;
	si->StickSync() ;
	const SampleInstrument::StickMap *mp ;
	int n=si->StickMaps(mp) ;
	DrawText(X+8,Y+6,"PALANCAS",dim,1) ;   // (el último que se tocó va hasta arriba)
	if (n>0) {   // de cuántos, y que L / R recorren la lista
		char t[24] ;
		int sel=(palRow_<0)?0:(palRow_>=n?n-1:palRow_) ;
		snprintf(t,sizeof(t),"%d/%d",sel+1,n) ;
		DrawText(X+8+16*9,Y+6,t,dim,1) ;
		DrawText(X+W-8-16*3,Y+6,"L R",g_chanchoHost?Mix(bg,fg,16):palEdit_?fg:dim,1) ;
	}
	if (n<=0) {
		DrawText(X+8,Y+60,"sin mapeos",fg,1) ;
		DrawText(X+8,Y+92,"SEL + clic de palanca en una caja",dim,1) ;
		return ;
	}
	int track=-1 ;
	for (int k=0;k<SONG_CHANNEL_COUNT;k++)
		if (viewData_->project_->GetTrackInstrument(k)==viewData_->currentInstrument_) { track=k ; break ; }
	(void)track ;
	const int RH=38, top=Y+38 ;
	int vis=(H-40)/RH ;
	int sel=(palRow_<0)?0:(palRow_>=n?n-1:palRow_) ;
	int first=sel-vis/2 ;
	if (first>n-vis) first=n-vis ;
	if (first<0) first=0 ;
	for (int i=first;i<n && i<first+vis;i++) {
		int y=top+(i-first)*RH ;
		bool on=(i==sel) && palEdit_ ;
		bool cur=(i==sel) ;
		GUIColor c=on?bg:fg, cd=on?Mix(fg,bg,55):dim ;
		if (on) FillRect(X,y-6,W,RH-4,fg,6) ;
		else if (cur) FrameRect(X,y-6,W,RH-4,fg,6,2) ;
		const SampleInstrument::StickMap &m=mp[i] ;
		// la palanquita con su eje
		int cx=X+22, cy=y+12 ;
		FrameRect(cx-12,cy-12,24,24,c,12,2) ;
		if (m.axis%2==0) FillRect(cx-7,cy-1,14,3,c) ;
		else FillRect(cx-1,cy-7,3,14,c) ;
		DrawText(X+42,y+2,m.axis<2?"izq":"der",c,1) ;
		DrawText(X+104,y+2,stickParamName(si,m.id).c_str(),c,1) ;
		int rlo,rhi ;
		SampleInstrument::StickRange(m,stickBaseNow(si,m),rlo,rhi) ;
		std::string a=stickParamValue(si,m.id,rlo), b=stickParamValue(si,m.id,rhi) ;
		DrawText(X+300,y+2,a.c_str(),cd,1) ;
		int ax=X+300+16*int(a.size())+10 ;
		FillRect(ax,y+11,14,2,cd) ;
		for (int r=0;r<4;r++) FillRect(ax+14+r,y+8+r,1,8-2*r,cd) ;
		DrawText(ax+28,y+2,b.c_str(),c,1) ;
		if (m.inv) DrawText(X+W-64,y+2,"inv",c,1) ;
		if (hostPalRows_) {   // (el plugin: el mouse en el renglón)
			HostPalRow r={X,y-6,W,RH-4,i,cx,X+300,16*int(a.size()),ax+28,16*int(b.size())} ;
			hostPalRows_->push_back(r) ;
		}
	}
}

void InstrumentView::drawStickMapDialog() {
	std::string line=mapName_ ;
	if (mapState_==2) {   // lo que ese eje ya mueve, y el nuevo
		SampleInstrument *si=(SampleInstrument *)current_ ;
		const SampleInstrument::StickMap *mp ;
		int n=si->StickMaps(mp) ;
		std::string have ;
		int cnt=0 ;
		for (int i=0;i<n;i++) if (mp[i].axis==mapAxis_ && mp[i].id!=mapId_) { if (cnt++) have+=" " ; have+=stickParamName(si,mp[i].id) ; }
		if (cnt>2) { char t[24] ; snprintf(t,sizeof(t),"%d mas",cnt) ; have=t ; }
		if (!have.empty()) line=have+" + "+mapName_ ;
	}
	std::string warn=(mapState_==2)?StickAlready((SampleInstrument *)current_,mapAxis_,mapId_):"" ;
	DrawStickDialog(*this,mapState_,mapAxis_,mapName_.c_str(),line.c_str(),warn.c_str()) ;
}

// la ventanita de mapear (también la usa la mixer, para los envíos)
void InstrumentView::DrawStickDialog(View &v,int state,int axis,const char *name,const char *line,const char *warn) {
	GUIColor bg=v.ColorOf(CD_BACKGROUND), fg=v.ColorOf(CD_NORMAL) ;
	GUIColor dim=Mix(bg,fg,50), faint=Mix(bg,fg,25) ;
	const int x0=110, y0=80, x1=530, y1=300 ;
	v.FillRect(x0+4,y0+4,x1-x0,y1-y0,Mix(bg,fg,40),10) ;
	v.FillRect(x0,y0,x1-x0,y1-y0,bg,10) ;
	v.FrameRect(x0,y0,x1-x0,y1-y0,fg,10,2) ;
	v.DrawText(x0+24,y0+18,"palanca para",dim,1) ;
	v.DrawText(x0+24+16*13,y0+14,name,fg,1) ;
	const int cy=y0+112 ;
	const int cx[2]={x0+130,x0+290} ;
	const char *side[2]={"izq","der"} ;
	for (int p=0;p<2;p++) {
		bool sel=(state==2 && axis/2==p) ;
		GUIColor c=sel?fg:(state==2?faint:dim) ;
		v.FrameRect(cx[p]-30,cy-30,60,60,c,30,sel?3:2) ;
		if (sel) {
			bool horiz=(axis%2==0) ;
			for (int i=0;i<9;i++) {   // ◀▶ o ▲▼
				if (horiz) { v.FillRect(cx[p]-14+i,cy-i,1,2*i+1,fg) ; v.FillRect(cx[p]+14-i,cy-i,1,2*i+1,fg) ; }
				else { v.FillRect(cx[p]-i,cy-14+i,2*i+1,1,fg) ; v.FillRect(cx[p]-i,cy+14-i,2*i+1,1,fg) ; }
			}
		} else v.FillRect(cx[p]-8,cy-8,16,16,c,8) ;
		v.DrawText(cx[p]-24,cy+38,side[p],c,1) ;
	}
	if (state==1) {
		v.DrawText(x0+24,y0+50,"mueve la palanca",fg,1) ;
		v.DrawText(x0+24,y0+186,"B cancela",dim,1) ;
	} else if (warn && *warn) {   // ya estaba en otra palanca: ¿se cambia?
		v.DrawText(x0+24,y0+50,warn,fg,1) ;
		v.DrawText(x0+24,y0+186,"A lo cambia   B lo deja",fg,1) ;
	} else {
		v.DrawText(x0+24,y0+50,line,fg,1) ;
		v.DrawText(x0+24,y0+186,"A listo   B deshace",fg,1) ;
	}
}

// si ese parámetro ya va en otra palanca (u otra dirección): "ya está en izq Y"
std::string InstrumentView::StickAlready(SampleInstrument *si,int axis,FourCC id) {
	static const char *an[4]={"izq X","izq Y","der X","der Y"} ;
	const SampleInstrument::StickMap *mp ;
	int n=si->StickMaps(mp) ;
	for (int i=0;i<n;i++)
		if (mp[i].id==id && mp[i].axis!=axis) return std::string("ya está en ")+an[mp[i].axis&3] ;
	return "" ;
}

// el eje que se movió (el que más, pasada la mitad de lo que da), o -1
int InstrumentView::StickPickAxis() {
	int best=-1 ; float bv=0.25f ;   // (ya con la curva de la sensibilidad: un empujón claro)
	for (int k=0;k<4;k++) { float a=chanchoStick[k]<0?-chanchoStick[k]:chanchoStick[k] ; if (a>bv) { bv=a ; best=k ; } }
	return best ;
}

// deja un mapeo nuevo hasta arriba (false si esa palanca ya mueve 3)
bool InstrumentView::StickAddMap(View &v,SampleInstrument *si,int axis,FourCC id,int lo,int hi) {
	si->StickSync() ;
	const SampleInstrument::StickMap *mp ;
	int n=si->StickMaps(mp) ;
	SampleInstrument::StickMap all[SampleInstrument::STICK_MAPS] ;
	int k=1, onAxis=0 ;   // (el nuevo, hasta arriba)
	const SampleInstrument::StickMap *was=0 ;
	for (int i=0;i<n;i++) {
		if (mp[i].id==id) { if (mp[i].axis!=axis && !was) was=&mp[i] ; continue ; }   // (ya estaba: se rehace / se cambia de palanca)
		if (k<SampleInstrument::STICK_MAPS) all[k++]=mp[i] ;
		if (mp[i].axis==axis) onAxis++ ;
	}
	if (onAxis>=SampleInstrument::STICK_PER_AXIS) {
		v.SetNotification("esa palanca ya mueve 3: quita uno en PALANCAS") ;
		return false ;
	}
	all[0].axis=axis ; all[0].id=id ; all[0].inv=false ;
	all[0].min=lo ; all[0].max=hi ;   // (lo / hi aquí: los topes del parámetro)
	if (SampleInstrument::StickIsLog(id)) { all[0].lo=-120 ; all[0].hi=120 ; }   // (diez octavas: los topes)
	else { all[0].lo=-(hi-lo) ; all[0].hi=hi-lo ; }   // de la caja a los topes, esté donde esté
	if (was) { all[0]=*was ; all[0].axis=axis ; }   // (cambia de palanca: con su rango y si iba invertido)
	si->StickSetMaps(all,k) ;
	return true ;
}

// trk2als: una palanca: un marco, una cruz que sigue al punto y el punto.
// Cada eje escrito en su eje: el X abajo, acostado; el Y a la izquierda, de
// lado (se lee de abajo hacia arriba), centrado en el pad
void InstrumentView::drawStickPad(int x,int y,int s,const char *yn,const char *yv,float yf,const char *xn,const char *xv,float xf,bool hot,int topLimit) {
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL) ;
	GUIColor dim=Mix(bg,fg,50) ;
	if (xf<0) xf=0 ;
	if (xf>1) xf=1 ;
	if (yf<0) yf=0 ;
	if (yf>1) yf=1 ;
	FrameRect(x,y,s,s,hot?fg:Mix(bg,fg,35),0,hot?2:1) ;
	int px=x+int(xf*(s-1)), py=y+s-1-int(yf*(s-1)) ;
	GUIColor ln=Mix(bg,fg,22) ;
	FillRect(px,y+2,1,s-4,ln) ;
	FillRect(x+2,py,s-4,1,ln) ;
	FillRect(px-6,py-6,13,13,fg) ;
	DrawText(x,y+s+8,xn,dim,1) ;
	DrawText(x+16*int(strlen(xn))+16,y+s+8,xv,fg,1) ;
	// el Y: nombre (abajo) y valor (arriba), de lado; si no cabe, el nombre se acorta
	std::string nm=yn, vl=yv ;
	int botLimit=y+s+24 ;
	int room=(botLimit-topLimit)/16 ;
	if ((int)(nm.size()+1+vl.size())>room) {
		int keep=room-1-(int)vl.size() ;
		if (keep<3) keep=3 ;
		if ((int)nm.size()>keep) nm=nm.substr(0,keep) ;
	}
	int len=(int)(nm.size()+1+vl.size()) ;
	int top=y+s/2-len*8 ;
	if (top+len*16>botLimit) top=botLimit-len*16 ;
	if (top<topLimit) top=topLimit ;
	int lx=x-24 ;
	DrawTextUp(lx,top+(len-(int)nm.size())*16,nm.c_str(),dim) ;
	DrawTextUp(lx,top,vl.c_str(),fg) ;
	if (hostPads_) { HostPad hp ; hp.x=x ; hp.y=y ; hp.s=s ; hp.yTop=top ; hp.yLen=len*16 ; hp.xLen=16*int(strlen(xn)+1+strlen(xv)) ; hostPads_->push_back(hp) ; }
}

// trk2als: la envolvente del sinte (volumen o la del corte) sin sample
// detrás. La escala de tiempo se elige de una lista fija (medio segundo,
// uno, dos...) para que no brinque con cada flechazo; la nota se suelta
// antes del final para que quepa el release
// trk2als: el sinte tiene el motor acid (la 303)
bool InstrumentView::isAcidSynth() {
	if (!isSynth() || !current_ || current_->GetType()!=IT_SAMPLE) return false ;
	return ((SampleInstrument *)current_)->GetSimpler(SIP_S_SENG)==PlaitsVoice::ACID ;
}

// trk2als: el acid, su segundo dibujo: cómo baja la envolvente del corte de
// una nota normal (DECAY) y, tenue, la de una nota acentuada (corta y más
// alta, según ACENTO); a la derecha, la ONDA. Lo elegido (L / R) se marca abajo
void InstrumentView::drawAcidEnv(SampleInstrument *si,int X,int Y,int W,int H) {
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL) ;
	GUIColor cc=TrackColor(viewData_->songX_), dim=Mix(bg,fg,35) ;
	float dec=200.0f*powf(10.0f,si->GetSimpler(SIP_S_ADEC)/100.0f) ;   // ms (como la 303)
	float acc=si->GetSimpler(SIP_S_AACC)/100.0f ;
	const float span=2400.0f ;   // ms a lo ancho
	int top=Y+14, hh=H-40 ;
	int WW=W*3/4 ;
	std::vector<int> ys, ya ;
	for (int x=0;x<WW;x++) {
		float t=span*x/WW ;
		float g=expf(-t/(dec*0.45f)) ;
		float ga=(1.0f+acc)*0.5f*expf(-t/90.0f) ;   // acentuada: 200 ms, más alta
		if (ga>1) ga=1 ;
		ys.push_back(top+int((1.0f-g)*hh)) ;
		ya.push_back(top+int((1.0f-ga)*hh)) ;
	}
	for (int x=1;x<WW;x++) {   // la acentuada, tenue
		int y0=ya[x-1], y1=ya[x] ;
		FillRect(X+x,y0<y1?y0:y1,2,(y0<y1?y1-y0:y0-y1)+2,dim) ;
	}
	drawCurveLine(ys,X,cc,-1,-1,X,X+WW) ;
	// la onda: un ciclo y medio de sierra o de cuadrada
	int wave=si->GetSimpler(SIP_S_AWAV) ;
	int ox=X+WW+16, ow=W-WW-32, oy=Y+H/2-30, oh=60 ;
	int py=-1 ;
	for (int x=0;x<ow;x++) {
		float ph=fmodf(1.5f*x/ow,1.0f) ;
		float v=wave?(ph<0.5f?1.0f:-1.0f):(1.0f-2.0f*ph) ;
		int y=oy+int((1.0f-v)*0.5f*oh) ;
		if (py>=0 && (y-py>4 || py-y>4)) FillRect(ox+x,y<py?y:py,3,(y<py?py-y:y-py)+3,fg) ;   // el brinco
		FillRect(ox+x,y,2,3,fg) ;
		py=y ;
	}
	DrawText(X+8,Y+H-24,"303",dim,1) ;
}

void InstrumentView::drawSynthEnv(SampleInstrument *si,int X,int Y,int W,int H,bool filt) {
	float atk=float(si->GetSimpler(filt?SIP_S_FATK:SIP_S_ATK)) ;
	float dec=float(si->GetSimpler(filt?SIP_S_FDEC:SIP_S_DEC)) ;
	float rel=float(si->GetSimpler(filt?SIP_S_FREL:SIP_S_REL)) ;
	int db=si->GetSimpler(filt?SIP_S_FSUS:SIP_S_SUS) ;
	float sus=(db<=-60)?0:powf(10.0f,db/20.0f) ;
	// cada parte en su propio tramo, siempre igual (sin zoom): el attack en
	// el primero, el decay en el segundo, el sustain plano, el release al final;
	// cada punto se mueve solo con lo suyo (de 0 a su máximo, en escala log)
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL) ;
	GUIColor cc=TrackColor(viewData_->songX_), dim=Mix(bg,fg,45) ;
	GUIColor nodeC=cc ;
	ThemeColor("ENVCOLOR",cc) ;     // trk2als: el tema puede pintar las envolventes (celeste, como Wavetable)
	if (!ThemeColor("NODECOLOR",nodeC)) nodeC=cc ;   // ...y sus nodos (amarillos)
	int top=Y+8, hh=H-18 ;
	int zw[3]={W*26/100,W*26/100,(W-16)-W*26/100*2-W*18/100} ;
	int zx[3]={0,zw[0],zw[0]+zw[1]+W*18/100} ;
	float zmax[3]={5000.0f,10000.0f,10000.0f} ;
	#define ENVPOS(v,z) int(zw[z]*logf(1.0f+(v)/5.0f)/logf(1.0f+zmax[z]/5.0f))
	int xa=ENVPOS(atk,0) ;
	int xd=zx[1]+ENVPOS(dec,1) ;
	if (xd<xa) xd=xa ;
	int xo=zx[2] ;                  // aquí se suelta la nota (siempre el mismo lugar)
	int xr=ENVPOS(rel,2) ;
	#undef ENVPOS
	float msPerPx=1.0f ;
	std::vector<int> ys ;
	for (int x=0;x<W;x++) {
		float g ;
		if (x<xa) g=float(x)/float(xa) ;
		else if (x<xd) g=1.0f-(1.0f-sus)*float(x-xa)/float(xd-xa) ;
		else if (x<xo) g=sus ;
		else g=(xr>0)?sus*(1.0f-float(x-xo)/float(xr)):0 ;
		if (g<0) g=0 ;
		if (g>1) g=1 ;
		ys.push_back(top+int((1.0f-g)*hh)) ;
	}
	// la suelta: una guía tenue
	for (int y=Y+4;y<Y+H-4;y+=6) FillRect(X+xo,y,1,3,Mix(bg,fg,30)) ;
	FourCC fid=envID(envSel_) ;
	int h0=-1, h1=-1 ;
	if (fid==SIP_S_ATK || fid==SIP_S_FATK) { h0=X ; h1=X+xa ; }
	else if (fid==SIP_S_DEC || fid==SIP_S_FDEC) { h0=X+xa ; h1=X+xd ; }
	else if (fid==SIP_S_SUS || fid==SIP_S_FSUS) { h0=X+xd ; h1=X+xo ; }
	else if (fid==SIP_S_REL || fid==SIP_S_FREL) { h0=X+xo ; h1=X+xo+xr ; }
	drawCurveLine(ys,X,cc,h0,h1,X,X+W) ;
	int nodes[3]={xa,xd,xo+xr} ;
	if (hostEnvs_) {
		HostEnv he ;
		he.X=X ; he.W=W ; he.top=top ; he.hh=hh ; he.msPerPx=msPerPx ; he.filt=filt ;
		for (int z=0;z<3;z++) { he.zx[z]=X+zx[z] ; he.zw[z]=zw[z] ; he.zmax[z]=int(zmax[z]) ; }
		for (int k=0;k<3;k++) { int nx=nodes[k]<0?0:nodes[k]>=W?W-1:nodes[k] ; he.nx[k]=X+nx ; he.ny[k]=ys[nx] ; }
		hostEnvs_->push_back(he) ;
	}
	for (int k=0;k<3;k++) {
		int nx=nodes[k] ;
		if (nx<0 || nx>=W) continue ;
		FillRect(X+nx-10,ys[nx]-10,20,20,nodeC,10) ;
		FillRect(X+nx-5,ys[nx]-5,10,10,bg,5) ;
	}
	if (!filt) {   // COLOR: abajo a la izquierda (encendido si es la parte elegida)
		char ct[24] ;
		snprintf(ct,sizeof(ct),"color %d%%",si->GetSimpler(SIP_S_SCOLOR)) ;
		bool sel=(fid==SIP_S_SCOLOR) ;
		if (sel) FillRect(X+4,Y+H-30,16*int(strlen(ct))+8,26,fg,8) ;
		DrawText(X+8,Y+H-26,ct,sel?ColorOf(CD_BACKGROUND):(si->GetSimpler(SIP_S_SCOLOR)?fg:dim),1) ;
	}
	// abajo, en la del filtro, de dónde a dónde se mueve el corte
	char t[48] ;
	if (filt) {
		int hz=si->GetSimpler(SIP_S_FHZ), amt=si->GetSimpler(SIP_S_FST) ;
		int to=int(hz*powf(2.0f,amt/12.0f)) ;
		if (to>20000) to=20000 ;
		if (to<20) to=20 ;
		char fa[12], fb[12] ;
		#define HZTXT(buf,v) { if ((v)>=1000) snprintf(buf,sizeof(buf),"%d.%dk",(v)/1000,((v)%1000)/100) ; else snprintf(buf,sizeof(buf),"%d",(v)) ; }
		HZTXT(fa,hz)
		HZTXT(fb,to)
		#undef HZTXT
		snprintf(t,sizeof(t),"%s > %sHz",fa,fb) ;
		DrawText(X+8,Y+H-24,t,amt?fg:dim,1) ;
	}
}

// la curva de respuesta del filtro sobre el panel: 30 Hz a la izquierda,
// 22 kHz a la derecha; 0 dB a un tercio de la altura
// la respuesta del filtro, columna por columna (x en octavas de 30 Hz a 22 kHz)
static void filterYs(int type,float fc,float q,int Y,int W,int H,std::vector<int> &ys) {
	ys.clear() ;
	if (fc<30) fc=30 ;
	if (fc>22000) fc=22000 ;
	int y0=Y+H/3, top=Y+8, bot=Y+H-8 ;
	float pxDb=(H*0.62f)/48.0f ;   // 48 dB hacia abajo caben en el panel
	for (int x=0;x<W;x++) {
		float f=30.0f*powf(22000.0f/30.0f,float(x)/float(W-1)) ;
		float r=f/fc ;
		float den=sqrtf((1-r*r)*(1-r*r)+(r/q)*(r/q)) ;
		if (den<1e-6f) den=1e-6f ;
		float mag=(type==0)?1.0f/den:(type==2)?(r*r)/den:(r/q)/den ;
		float db=20.0f*log10f(mag<1e-6f?1e-6f:mag) ;
		int y=y0-int(db*pxDb) ;
		if (y<top) y=top ;
		if (y>bot) y=bot ;
		ys.push_back(y) ;
	}
}

void InstrumentView::drawFilterCurve(SampleInstrument *si,int X,int Y,int W,int H,GUIColor c) {
	int type=si->GetSimpler(SIP_S_FTYPE) ;
	float fc=float(si->GetSimpler(SIP_S_FHZ)) ;
	if (fc<30) fc=30 ;
	float q=0.707f+si->GetSimpler(SIP_S_FQ)*0.11f ;
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL) ;
	// trk2als: MOD: si una fuente mueve el corte, el corte movido (en tenue
	// detrás) y abajo hasta dónde llega; el del LFO camina con él
	if (isSynth()) {
		for (int k=0;k<MOD_SOURCES;k++) {
			int a=si->ModAmount(k,MD_CUT) ;
			if (!a) continue ;
			float am=a/100.0f, lo, hi, now ;
			if (k<2) {
				float r=(am<0?-am:am)*4.0f ;
				lo=fc*powf(2.0f,-r) ; hi=fc*powf(2.0f,r) ;
				now=fc*powf(2.0f,si->ModNow(k)*am*4.0f) ;
			} else {
				float e=fc*powf(2.0f,am*4.0f) ;
				lo=e<fc?e:fc ; hi=e<fc?fc:e ; now=e ;
			}
			if (lo<30) lo=30 ;
			if (hi>22000) hi=22000 ;
			int xl=X+int(float(W-1)*logf(lo/30.0f)/logf(22000.0f/30.0f)) ;
			int xh=X+int(float(W-1)*logf(hi/30.0f)/logf(22000.0f/30.0f)) ;
			if (xh>xl) FillRect(xl,Y+H-14,xh-xl,4,Mix(bg,fg,35),2) ;
			std::vector<int> gy ;
			filterYs(type,now,q,Y,W,H,gy) ;
			drawCurveLine(gy,X,Mix(bg,fg,35),-1,-1,X,X+W) ;
			if (now>22000) now=22000 ;
			if (now<30) now=30 ;
			int xn=X+int(float(W-1)*logf(now/30.0f)/logf(22000.0f/30.0f)) ;
			FillRect(xn-1,Y+H-20,3,16,fg,1) ;
			break ;   // (una basta para verlo)
		}
	}
	std::vector<int> ys ;
	int y0=Y+H/3, top=Y+8, bot=Y+H-8 ;
	float pxDb=(H*0.62f)/48.0f ;   // 48 dB hacia abajo caben en el panel
	for (int x=0;x<W;x++) {
		float f=30.0f*powf(22000.0f/30.0f,float(x)/float(W-1)) ;
		float r=f/fc ;
		float den=sqrtf((1-r*r)*(1-r*r)+(r/q)*(r/q)) ;
		if (den<1e-6f) den=1e-6f ;
		float mag=(type==0)?1.0f/den:(type==2)?(r*r)/den:(r/q)/den ;
		float db=20.0f*log10f(mag<1e-6f?1e-6f:mag) ;
		int y=y0-int(db*pxDb) ;
		if (y<top) y=top ;
		if (y>bot) y=bot ;
		ys.push_back(y) ;
	}
	drawCurveLine(ys,X,c,-1,-1,X,X+W) ;
	// el corte: una guía
	int cx=X+int(float(W-1)*logf(fc/30.0f)/logf(22000.0f/30.0f)) ;
	FillRect(cx,Y+4,1,H-8,Mix(ColorOf(CD_BACKGROUND),ColorOf(CD_NORMAL),45)) ;
	if (hostFilts_) {   // (el plugin pone ahí un punto que se arrastra)
		HostFilt hf ;
		hf.X=X ; hf.Y=Y ; hf.W=W ; hf.H=H ; hf.cx=cx ;
		int i=cx-X ;
		hf.cy=(i>=0 && i<(int)ys.size())?ys[(size_t)i]:y0 ;
		hostFilts_->push_back(hf) ;
	}
}

bool InstrumentView::canMark() {
	SampleInstrument *si=(SampleInstrument *)current_ ;
	return si->GetSimpler(SIP_S_MODE)==SM_SLICE && si->GetSimpler(SIP_S_SLICEBY)==SSB_MANUAL ;
}

// trk2als: toda la región suena desde 'from' (y la canción, si no estaba
// sonando): con A se marca donde va sonando
void InstrumentView::startTapPlay(int from,bool countIn) {
	markVar_.SetInt(from) ;
	int ra,rb ;
	((SampleInstrument *)current_)->SimplerRegion(ra,rb) ;
	// rebanando: si no suena nada, una precuenta (como la captura) para
	// estar listo; la región empieza a sonar en el uno
	if (countIn && canMark() && !Player::GetInstance()->IsRunning()) {
		Player *player=Player::GetInstance() ;
		player->RequestCountIn(false) ;
		player->OnSongStartButton(0,7,false,false) ;
		songByTap_=true ;
		tapPending_=from ;
		return ;
	}
	startPreview(from,rb) ;
	slicePlay_=false ;
	tapPlay_=previewing_ ;
	Player *player=Player::GetInstance() ;
	if (tapPlay_ && !player->IsRunning()) {
		player->OnSongStartButton(0,7,false,false) ;
		songByTap_=true ;
	}
}

void InstrumentView::stopTapPlay() {
	tapPending_=-1 ;
	stopPreview() ;
	if (songByTap_) {
		Player *player=Player::GetInstance() ;
		if (player->IsRunning()) player->OnSongStartButton(0,7,false,false) ;
		songByTap_=false ;
	}
}

void InstrumentView::exitWaveEdit() {
	stopTapPlay() ;
	waveEdit_=false ;
	waveSel_=0 ;
	waveZoom_=1 ;
}

// suena desde 'from' (o el cursor) hasta 'end' (o el final del sample)
void InstrumentView::startPreview(int from,int end) {
	if (!current_ || current_->GetType()!=IT_SAMPLE) return ;
	if (clipSounding()) return ;   // con el clip sonando se oye el clip, no la prueba
	SampleInstrument *si=(SampleInstrument *)current_ ;
	int index=si->GetSampleIndex() ;
	SoundSource *src=si->currentSource() ;
	if (index<0 || !src || src->GetSize(-1)<=0) return ;
	if (from<0) from=markVar_.GetInt() ;
	std::string name=SamplePool::GetInstance()->GetNameList()[index] ;
	double frac=double(from)/src->GetSize(-1) ;
	Player *player=Player::GetInstance() ;
	player->StartStreaming(Path(SamplePool::GetInstance()->SourcePath(index)),1.0,0,frac,false) ;   // trk2als: también si es referencia
	player->SetStreamEnd(end) ;
	previewing_=true ;
	slicePlay_=(end>0) ;
}

// la rebanada donde está 'frame': de su marca a la siguiente
void InstrumentView::sliceAt(int frame,int &from,int &to) {
	SampleInstrument *si=(SampleInstrument *)current_ ;
	std::vector<int> bounds ;
	si->SliceBounds(bounds) ;
	from=frame ; to=-1 ;
	for (size_t k=0;k+1<bounds.size();k++) {
		if (frame>=bounds[k] && frame<bounds[k+1]) { from=bounds[k] ; to=bounds[k+1] ; return ; }
	}
	if (bounds.size()>=2 && frame>=bounds.back()) { from=bounds[bounds.size()-2] ; to=bounds.back() ; }
}

void InstrumentView::stopPreview() {
	if (previewing_) Player::GetInstance()->StopStreaming() ;
	previewing_=false ;
	tapPlay_=false ;
	slicePlay_=false ;
}

// la marca más cercana al cursor (dentro de 1% de la región), o -1
int InstrumentView::nearMark(const std::vector<int> &m) {
	SampleInstrument *si=(SampleInstrument *)current_ ;
	int a,b ;
	si->SimplerRegion(a,b) ;
	int tol=(b-a)/100 ;
	if (tol<1) tol=1 ;
	int c=markVar_.GetInt(), best=-1, dist=tol+1 ;
	for (size_t i=0;i<m.size();i++) {
		int d=m[i]-c ;
		if (d<0) d=-d ;
		if (d<dist) { dist=d ; best=int(i) ; }
	}
	return best ;
}

// true si la tecla se usó aquí
bool InstrumentView::processWaveEdit(unsigned short mask,bool pressed) {
	if (!current_ || current_->GetType()!=IT_SAMPLE || sfMode_ || kitMode_ || audioMode_) {
		exitWaveEdit() ;
		return false ;
	}
	if (!pressed) {
		if (!(mask&EPBM_A) && (waveAPut_ || waveSel_==1 || waveFlag_)) waveARelease() ;
		if (mask==0) waveGesture_=false ;   // el siguiente gesto, otra foto
		isDirty_=true ;   // soltó: la caja deja de verse en negativo
		if (previewing_ && !tapPlay_ && !slicePlay_ && !(mask&EPBM_A)) stopPreview() ;
		return true ;
	}
	// cambiar de pantalla (Select + flechas, o R + flechas) termina la edición.
	// Ojo: Shift en la Mac también manda R, así que R solo no cuenta
	const unsigned short arrows=EPBM_UP|EPBM_DOWN|EPBM_LEFT|EPBM_RIGHT ;
	if ((mask&EPBM_R) && (mask&arrows) && !(mask&EPBM_B)) {
		exitWaveEdit() ;
		return false ;
	}
	if (mask==EPBM_UP || mask==EPBM_DOWN) {   // ↑ / ↓: el otro dibujo, sin salir
		hopDrawing(mask==EPBM_DOWN?1:-1) ;
		return true ;
	}
	SampleInstrument *si=(SampleInstrument *)current_ ;
	int a,b ;
	si->SimplerRegion(a,b) ;
	int step=(wfTo_>wfFrom_)?(wfTo_-wfFrom_)/128:(b-a)/128 ;
	if (step<1) step=1 ;
	int c=markVar_.GetInt() ;
	SoundSource *wsrc=si->currentSource() ;
	int size=wsrc?wsrc->GetSize(-1):b ;
	if (c<0) c=0 ;
	if (c>size) c=size ;
	std::vector<int> m=si->GetMarks() ;
	isDirty_=true ;

	// L + Start (o ← + Start): rebanar de nuevo, sin marcas, desde el inicio
	if ((mask&EPBM_START) && (mask&EPBM_L)) {
		wavePush() ;
		stopTapPlay() ;
		m.clear() ;
		si->SetMarks(m) ;
		waveSel_=0 ;
		startTapPlay(a) ;
		return true ;
	}
	// Start: tocar / parar la región desde el cursor (y la canción)
	if (mask==EPBM_START && !canMark()) {   // play / stop (rebanando a mano, Start sigue tocando el sample)
		stopTapPlay() ;
		Player::GetInstance()->EditorStart(viewData_->songX_,viewData_->songY_+viewData_->songOffset_) ;
		isDirty_=true ;
		return true ;
	}
	if (mask==EPBM_START) {
		if (tapPlay_ || tapPending_>=0) { tapPending_=-1 ; stopTapPlay() ; }
		else startTapPlay((c<a || c>=b-step)?a:c) ;
		return true ;
	}
	// mientras suena la región: A marca donde va sonando (lo que se oye va
	// un poco atrás de lo que se lee: se compensa la latencia del audio)
	if (tapPlay_ && canMark()) {
		if (mask==EPBM_A) {
			int sp=Player::GetInstance()->GetStreamPosition() ;
			SoundSource *src=si->currentSource() ;
			if (sp>=0 && src) {
				waveGesture_=false ;   // cada marca al vuelo se deshace sola
				wavePush() ;
				// config.xml: <SLICETAPLATENCY value="40"/> en ms (si no, ~2 bloques de audio)
				static int latMs=-2 ;
				if (latMs==-2) {
					const char *v=Config::GetInstance()->GetValue("SLICETAPLATENCY") ;
					latMs=v?atoi(v):-1 ;
				}
				int lat=(latMs>=0)?int((long long)latMs*src->GetSampleRate(-1)/1000) :
				        int((long long)Audio::GetInstance()->GetAudioBufferSize()*2*
				            src->GetSampleRate(-1)/44100) ;
				int at=si->AddMark(sp-lat>a?sp-lat:a+1) ;
				if (at>=0) markVar_.SetInt(at) ;
				else View::SetNotification("muy cerca de otra marca") ;
			}
			return true ;
		}
		// cualquier otra cosa la detiene y sigue como siempre
		stopTapPlay() ;
	}

	// classic, one-shot y slice por región: no hay cursor libre. L / R eligen
	// la bandera (el cursor vive en ella); ← → dicen DÓNDE (la mueven, sonando;
	// B + ← → a saltos grandes) y, en one-shot, A + ← → dice CÓMO: el fade in
	// en el inicio, el fade out en el final. B + ↑ ↓ zoom; B + A: a su valor
	if (!canMark()) {
		int fs=si->RegionPoint(true), fe=si->RegionPoint(false) ;
		int smode=si->GetSimpler(SIP_S_MODE) ;
		bool oneShot=(smode==SM_ONESHOT), classic=(smode==SM_CLASSIC) ;
		if (!classic && waveStop_!=0 && waveStop_!=3) waveStop_=0 ;
		bool st=(waveStop_==0), en=(waveStop_==3) ;
		markVar_.SetInt(en?fe:fs) ;
		if ((mask&EPBM_B) && (mask&EPBM_A)) {
			if (st || en) {
				wavePush() ;
				si->SetRegionPoint(st,st?0:size) ;
				markVar_.SetInt(si->RegionPoint(st)) ;
			}
			return true ;
		}
		if ((mask&EPBM_B) && (mask&(EPBM_UP|EPBM_DOWN))) {
			if (mask&EPBM_UP) { if (waveZoom_<64) waveZoom_*=2 ; }
			else if (waveZoom_>1) waveZoom_/=2 ;
			waveNotice(0) ;
			return true ;
		}
		// A + flechas: CÓMO. One-shot: el fade de esa bandera. Classic: el
		// attack (inicio), el decay, el sustain (↑ ↓) y el release (final)
		if ((mask&EPBM_A) && (mask&(EPBM_LEFT|EPBM_RIGHT|EPBM_UP|EPBM_DOWN)) && !(mask&(EPBM_B|EPBM_SELECT|EPBM_L|EPBM_R))) {
			FourCC id=waveStopID() ;
			if (!id) return true ;
			Variable *v=si->FindVariable(id) ;
			int cur=v->GetInt(), nv=cur ;
			if (id==SIP_S_SUS) {
				if (!(mask&(EPBM_UP|EPBM_DOWN))) return true ;
				nv=cur+((mask&EPBM_UP)?1:-1)*(drawRep_<4?1:3) ;
				if (nv<-60) nv=-60 ;
				if (nv>0) nv=0 ;
			} else {
				if (!(mask&(EPBM_LEFT|EPBM_RIGHT))) return true ;
				// fino; al mantener, acelera (aquí las flechas solas son de la bandera)
				int fstep=(drawRep_<4)?((cur>=2000)?100:(cur>=500)?50:(cur>=100)?10:5)
				                      :((cur>=2000)?500:(cur>=500)?200:(cur>=100)?50:20) ;
				// el fade out crece hacia adentro del sample (con ←); lo demás, con →
				bool more=(id==SIP_S_FOUT)?((mask&EPBM_LEFT)!=0):((mask&EPBM_RIGHT)!=0) ;
				nv=cur+(more?fstep:-fstep) ;
				int max=oneShot?2000:(id==SIP_S_ATK?5000:10000) ;
				if (nv<0) nv=0 ;
				if (nv>max) nv=max ;
			}
			if (nv==cur) return true ;
			wavePush() ;
			v->SetInt(nv) ;
			drawCapture(id,cur) ;
			waveNotice(id) ;
			if (oneShot) { fadeSel_=en?1:0 ; fadeAudition() ; }
			else envAudition() ;
			return true ;
		}
		// ← → (B: a saltos): DÓNDE, solo en las banderas
		if ((mask&(EPBM_LEFT|EPBM_RIGHT)) && !(mask&(EPBM_A|EPBM_SELECT|EPBM_L|EPBM_R)) && (st || en)) {
			wavePush() ;
			int jump=step*((mask&EPBM_B)?16:1) ;
			int p=(st?fs:fe)+((mask&EPBM_RIGHT)?jump:-jump) ;
			if (p<0) p=0 ;
			if (p>size) p=size ;
			int wasPct=si->GetSimpler(st?SIP_S_START:SIP_S_END) ;
			si->SetRegionPoint(st,p) ;
			drawCapture(st?SIP_S_START:(FourCC)SIP_S_END,wasPct) ;
			markVar_.SetInt(si->RegionPoint(st)) ;
			if (oneShot) { fadeSel_=st?0:1 ; fadeAudition() ; }   // la nota, con sus fades
			else { waveFlag_=st?1:2 ; waveARelease() ; }           // el sample: desde el inicio, o el último segundo
			return true ;
		}
		return true ;
	}
	// (slice a mano) B + L / B + R: el inicio / el final donde está el cursor
	if ((mask&EPBM_B) && (mask&(EPBM_L|EPBM_R)) && !(mask&(EPBM_SELECT|EPBM_A)) && size>0) {
		// sostenidos, ← → lo van moviendo (y va sonando)
		wavePush() ;
		bool st=(mask&EPBM_L)!=0 ;
		if (mask&EPBM_RIGHT) c+=step ;
		else if (mask&EPBM_LEFT) c-=step ;
		if (c<0) c=0 ;
		if (c>size) c=size ;
		si->SetRegionPoint(st,c) ;
		c=si->RegionPoint(st) ;        // donde quedó (no se cruzan)
		markVar_.SetInt(c) ;
		waveFlag_=st?1:2 ;
		waveARelease() ;   // suena: desde el inicio, o el último segundo
		return true ;
	}
	// Select, B: marcar desde aquí (las flechas agrandan); otra vez: todas
	if ((mask&(EPBM_SELECT|EPBM_R)) && (mask&EPBM_B) && !(mask&EPBM_A)) {
		if (!canMark()) return true ;
		if (waveSel_==3) { waveSel_=2 ; View::SetNotification("marcadas todas") ; }
		else { waveSel_=3 ; waveAnchor_=c ; View::SetNotification("marcando: flechas para agrandar") ; }
		return true ;
	}
	if ((mask&EPBM_B) && (mask&EPBM_A) && waveSel_<2 && (c<=a+step || c>=b-step)) {
		// B + A sobre una bandera: el inicio a 0 y el final a 100
		wavePush() ;
		bool st=(c<=a+step) ;
		si->SetRegionPoint(st,st?0:size) ;
		si->SimplerRegion(a,b) ;
		markVar_.SetInt(st?a:b) ;
		waveFlag_=0 ;
		return true ;
	}
	if ((mask&EPBM_B) && (mask&EPBM_A)) {     // B + A: borrar (la del cursor o las marcadas)
		if (!canMark()) return true ;
		wavePush() ;
		if (waveSel_==2) m.clear() ;
		else if (waveSel_==3) {
			int lo=waveAnchor_<c?waveAnchor_:c, hi=waveAnchor_<c?c:waveAnchor_ ;
			std::vector<int> keep ;
			for (size_t i=0;i<m.size();i++) if (m[i]<lo || m[i]>hi) keep.push_back(m[i]) ;
			m=keep ;
		} else {
			int k=nearMark(m) ;
			if (k>=0) m.erase(m.begin()+k) ;
		}
		si->SetMarks(m) ;
		waveSel_=0 ;
		waveAPut_=false ;
		waveNotice(1) ;
		return true ;
	}
	if (mask&EPBM_B) {
		if (mask&(EPBM_LEFT|EPBM_RIGHT)) {     // B + ← →: de a saltos grandes
			c+=((mask&EPBM_RIGHT)?step:-step)*16 ;
			if (c<0) c=0 ;
			if (c>size) c=size ;
			markVar_.SetInt(c) ;
		} else if (mask&EPBM_UP) {             // B + ↑ / ↓: zoom
			if (waveZoom_<64) waveZoom_*=2 ;
			waveNotice(0) ;
		} else if (mask&EPBM_DOWN) {
			if (waveZoom_>1) waveZoom_/=2 ;
			waveNotice(0) ;
		}
		return true ;
	}
	if (mask&EPBM_Y) {                         // Y + ← →: de marca en marca
		std::vector<int> pts ;
		a=si->RegionPoint(true) ;      // las banderas, sin acomodar
		b=si->RegionPoint(false) ;
		pts.push_back(a) ;
		if (canMark()) for (size_t i=0;i<m.size();i++) if (m[i]>a && m[i]<b) pts.push_back(m[i]) ;
		pts.push_back(b) ;
		if (mask&EPBM_RIGHT) {
			int next=-1 ;
			for (size_t i=0;i<pts.size();i++) if (pts[i]>c && (next<0 || pts[i]<next)) next=pts[i] ;
			if (next>=0) markVar_.SetInt(next) ;
		} else if (mask&EPBM_LEFT) {
			int prev=-1 ;
			for (size_t i=0;i<pts.size();i++) if (pts[i]<c && pts[i]>prev) prev=pts[i] ;
			if (prev>=0) markVar_.SetInt(prev) ;
		}
		return true ;
	}
	if (mask&EPBM_A) {
		if (mask==EPBM_A) {                    // A sobre una marca: la agarra; en vacío: pone una al soltar
			wavePush() ;
			waveFlag_=0 ;
			int fa=si->RegionPoint(true), fb=si->RegionPoint(false) ;
			if (c>=fa-step && c<=fa+step) { waveFlag_=1 ; waveSel_=0 ; waveAPut_=false ; markVar_.SetInt(fa) ; return true ; }
			if (c>=fb-step && c<=fb+step) { waveFlag_=2 ; waveSel_=0 ; waveAPut_=false ; markVar_.SetInt(fb) ; return true ; }
			if (!canMark() || c<=a || c>=b) { waveSel_=0 ; waveAPut_=false ; return true ; }
			// A: suena al apretarla. Sobre una marca la agarra; en vacío pone
			// una ahí mismo y queda agarrada (A + ← → la mueve y la va sonando)
			int k=nearMark(m) ;
			waveAPut_=false ;
			if (k<0) {
				int at=si->AddMark(c) ;
				if (at<0) { waveSel_=0 ; View::SetNotification("muy cerca de otra marca") ; return true ; }
				markVar_.SetInt(at) ;
				m=si->GetMarks() ;
				k=nearMark(m) ;
				waveNotice(1) ;
			}
			if (k>=0) {
				waveSel_=1 ;
				markVar_.SetInt(m[k]) ;
				startPreview(m[k],(k+1<(int)m.size())?m[k+1]:b) ;
			}
			return true ;
		}
		if ((mask&(EPBM_LEFT|EPBM_RIGHT)) && waveFlag_) {   // A + ← → sobre una bandera: de 1 en 1 %
			bool st=(waveFlag_==1) ;   // de a un paso (más fino con zoom)
			int p=si->RegionPoint(st)+((mask&EPBM_RIGHT)?step:-step) ;
			if (p<0) p=0 ;
			if (p>size) p=size ;
			si->SetRegionPoint(st,p) ;
			markVar_.SetInt(si->RegionPoint(st)) ;
			return true ;
		}
		if (mask&(EPBM_LEFT|EPBM_RIGHT)) {     // A + ← →: moverla
			if (waveAPut_) {                     // en vacío y moviendo: se pone y se mueve
				waveAPut_=false ;
				int at=si->AddMark(c) ;
				if (at>=0) { markVar_.SetInt(at) ; m=si->GetMarks() ; waveSel_=1 ; }
				else View::SetNotification("muy cerca de otra marca") ;
			}
			if (waveSel_!=1) return true ;
			int k=nearMark(m) ;
			if (k<0) return true ;
			int gap=si->MinMarkGap() ;           // no se pega a sus vecinas
			int lo=((k>0)?m[k-1]:a)+gap ;
			int hi=((k+1<(int)m.size())?m[k+1]:b)-gap ;
			if (hi<lo) hi=lo ;
			int p=m[k]+((mask&EPBM_RIGHT)?step:-step) ;
			if (p<lo) p=lo ;
			if (p>hi) p=hi ;
			m[k]=p ;
			si->SetMarks(m) ;
			markVar_.SetInt(p) ;
			// se oye la rebanada desde donde quedó (hasta donde empieza la
			// siguiente); cada movimiento la vuelve a empezar
			startPreview(p,(k+1<(int)m.size())?m[k+1]:b) ;
		}
		return true ;
	}
	if (mask==EPBM_LEFT || mask==EPBM_RIGHT) {   // ← →: el cursor (por todo el sample)
		c+=(mask==EPBM_RIGHT)?step:-step ;
		if (c<0) c=0 ;
		if (c>size) c=size ;
		markVar_.SetInt(c) ;
		return true ;
	}
	return true ;
}

// trk2als: lo que antes se escribía dentro de la onda va al aviso de abajo,
// y solo cuando cambia: el zoom (id 0), el fade / la envolvente que se mueve,
// o cuántas rebanadas hay (id 1)
void InstrumentView::waveNotice(FourCC id) {
	if (!gridMode_ || !current_ || current_->GetType()!=IT_SAMPLE) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	char t[48] ;
	if (id==0) sprintf(t,"zoom x%d",waveZoom_) ;
	else if (id==1) sprintf(t,"%d rebanadas",int(si->GetMarks().size())+1) ;
	else {
		int sv=si->GetSimpler(id) ;
		const char *sn=(id==SIP_S_FIN)?"fade in":(id==SIP_S_FOUT)?"fade out":(id==SIP_S_ATK)?"attack":
		               (id==SIP_S_DEC)?"decay":(id==SIP_S_SUS)?"sustain":"release" ;
		if (id==SIP_S_SUS) sprintf(t,"%s %ddB",sn,sv) ;
		else if (sv>=1000) sprintf(t,"%s %d.%ds",sn,sv/1000,(sv%1000)/100) ;
		else sprintf(t,"%s %dms",sn,sv) ;
	}
	View::SetNotification(t) ;
}

// el parámetro de 'cómo' de la parada elegida en la onda
FourCC InstrumentView::waveStopID() {
	if (!current_ || current_->GetType()!=IT_SAMPLE) return 0 ;
	int smode=((SampleInstrument *)current_)->GetSimpler(SIP_S_MODE) ;
	if (smode==SM_ONESHOT) return (waveStop_==3)?SIP_S_FOUT:(waveStop_==0?SIP_S_FIN:0) ;
	if (smode==SM_CLASSIC) {
		static const FourCC ids[4]={SIP_S_ATK,SIP_S_DEC,SIP_S_SUS,SIP_S_REL} ;
		return ids[(waveStop_<0 || waveStop_>3)?0:waveStop_] ;
	}
	return 0 ;
}

// trk2als: al soltar A en el dibujo de las rebanadas: la marca nueva (A en
// vacío) o la agarrada se acomoda en el cruce por cero, y suena su rebanada
void InstrumentView::waveARelease() {
	SampleInstrument *si=(SampleInstrument *)current_ ;
	int c=markVar_.GetInt(), at=-1 ;
	if (waveFlag_) {   // soltó una bandera: suena desde el inicio, o el último segundo hasta el final
		int ra,rb ;
		si->SimplerRegion(ra,rb) ;
		SoundSource *src=si->currentSource() ;
		int sec=src?src->GetSampleRate(-1):44100 ;
		if (waveFlag_==1) startPreview(ra,rb) ;
		else startPreview((rb-sec>ra)?rb-sec:ra,rb) ;
		waveFlag_=0 ;
		isDirty_=true ;
		return ;
	}
	if (waveAPut_) {
		waveAPut_=false ;
		at=si->AddMark(c) ;
		if (at<0) View::SetNotification("muy cerca de otra marca") ;
		else waveNotice(1) ;
	} else if (waveSel_==1) {
		std::vector<int> m=si->GetMarks() ;
		int k=nearMark(m) ;
		if (k>=0) {
			int old=m[k] ;
			m.erase(m.begin()+k) ;
			si->SetMarks(m) ;
			at=si->AddMark(c) ;
			if (at<0) {                          // no cupo en el cruce: se queda donde estaba
				m.push_back(old) ;
				std::sort(m.begin(),m.end()) ;
				si->SetMarks(m) ;
				at=old ;
			}
		}
		waveSel_=0 ;
	}
	if (at>=0) markVar_.SetInt(at) ;   // (ya sonó al apretar A y al moverla: al soltar, nada)
	isDirty_=true ;
}


// trk2als: modo soundfont: el teclado (0..127) abajo y una franja por zona
// encima, con su raíz marcada; la zona de la última nota tocada resaltada
void InstrumentView::drawZoneMap(SampleInstrument *si,int X,int Y,int W,int H) {
	GUIColor bg=ColorOf(CD_BACKGROUND) ;
	GUIColor fg=ColorOf(CD_NORMAL) ;
	GUIColor hi=ColorOf(CD_HILITE1) ;
	GUIColor hi2=ColorOf(CD_HILITE2) ;
	GUIColor dim2=Mix(bg,fg,55) ;
	const std::vector<ZoneSource::Zone> &zones=si->Zones() ;
	const int keys=128 ;
	#define KX(k) (X+int((long long)(k)*W/keys))
	// teclado
	int ky=Y+H-18, kh=18 ;
	FillRect(X,ky,W,kh,Mix(bg,fg,80)) ;
	static const bool black[12]={false,true,false,true,false,false,true,false,true,false,true,false} ;
	for (int k=0;k<keys;k++) {
		if (black[k%12]) FillRect(KX(k),ky,KX(k+1)-KX(k),kh*6/10,Mix(bg,fg,15)) ;
		if (k%12==0) {   // las C con su octava (C3 = 60)
			FillRect(KX(k),ky,1,kh,Mix(bg,fg,40)) ;
		}
	}
	// zona de la última nota (o la del C3)
	int last=si->LastNote() ;
	if (last<0) last=60 ;
	int cur=-1, best=1000 ;
	for (size_t i=0;i<zones.size();i++) {
		int d=(last<zones[i].lo)?zones[i].lo-last:(last>zones[i].hi)?last-zones[i].hi:0 ;
		if (d<best) { best=d ; cur=int(i) ; }
	}
	// franjas
	int zy=Y+4, zh=ky-zy-6 ;
	for (size_t i=0;i<zones.size();i++) {
		const ZoneSource::Zone &z=zones[i] ;
		int x0=KX(z.lo), x1=KX(z.hi+1) ;
		bool on=(int(i)==cur) ;
		GUIColor c=on?Mix(bg,hi,70):Mix(bg,(i%2)?hi2:hi,30) ;
		FillRect(x0+1,zy,x1-x0-2>1?x1-x0-2:1,zh,c,4) ;
		// raíz
		if (z.root>=0 && z.root<keys) {
			int rx=KX(z.root)+(KX(z.root+1)-KX(z.root))/2 ;
			FillRect(rx,zy+zh-10,2,10,on?bg:fg) ;
			FillRect(rx,ky,2,kh,hi2) ;
		}
	}
	// nota tocada en el teclado
	FillRect(KX(last),ky+kh-5,KX(last+1)-KX(last)>2?KX(last+1)-KX(last):2,5,hi) ;
	// texto: zona actual
	if (cur>=0) {
		const ZoneSource::Zone &z=zones[cur] ;
		static const char *names[12]={"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"} ;
		char info[96] ;
		snprintf(info,sizeof(info),"%s%d-%s%d  raiz %s%d  %s",names[z.lo%12],z.lo/12-2,names[z.hi%12],z.hi/12-2,
		         names[z.root%12],z.root/12-2,z.name.c_str()) ;
		topInfo_=info ;
	}
	#undef KX
}

/************************************************************
 trk2als: editor de kits
 ************************************************************/

int InstrumentView::padNote() {
	if (!current_ || current_->GetType()!=IT_SAMPLE) return 36 ;
	return ((SampleInstrument *)current_)->KitBase()+padSelVar_.GetInt() ;
}

bool InstrumentView::isPadField(FourCC id) {
	return id==IV_PADSEL || id==IV_PADSMP || id==IV_PADGAIN || id==IV_PADTUNE ||
	       id==IV_PADPAN || id==IV_PADDEC || id==IV_PADCHK || id==IV_PADST || id==IV_PADDUCK ;
}

// los campos toman los valores del pad elegido
void InstrumentView::loadPadVars() {
	SampleInstrument *si=(SampleInstrument *)current_ ;
	int sel=padSelVar_.GetInt() ;
	if (sel<0 || sel>15) { sel=0 ; padSelVar_.SetInt(0) ; }
	int note=padNote() ;
	PadParams p=si->GetPad(note) ;
	padGainVar_.SetInt(p.gain) ;
	padTuneVar_.SetInt(p.tune) ;
	padPanVar_.SetInt(p.pan) ;
	padDecayVar_.SetInt(p.decay) ;
	padChokeVar_.SetInt(p.choke) ;
	padStartVar_.SetInt(p.start) ;
	padDuckVar_.SetInt(p.duck) ;
	std::string wav=si->PadSample(note) ;
	padSmpVar_.SetInt(wav.empty()?-1:SamplePool::GetInstance()->IndexOf(wav.c_str())) ;
	padShown_=sel ;
}

static std::string padAbbrev(const std::string &name) {
	std::string low ;
	for (size_t i=0;i<name.size();i++) low+=(char)tolower((unsigned char)name[i]) ;
	static const char *keys[][2]={
		{"kick","KCK"},{"bombo","KCK"},{"bd","KCK"},{"snare","SNA"},{"tarola","SNA"},{"caja","SNA"},
		{"clap","CLP"},{"rim","RIM"},{"openhat","OHH"},{"open","OHH"},{"ohh","OHH"},{"closed","CHH"},
		{"chh","CHH"},{"hihat","CHH"},{"hat","CHH"},{"hh","CHH"},{"tom","TOM"},{"crash","CRA"},
		{"ride","RID"},{"shaker","SHK"},{"cowbell","COW"},{"cencerro","COW"},{"conga","CNG"},
		{"bongo","BNG"},{"guira","GUI"},{"guiro","GUI"},{"clave","CLV"},{"tamb","TMB"},{"perc","PER"},
		{"cymbal","CYM"},{"fx","FX"},{0,0}} ;
	for (int k=0;keys[k][0];k++) if (low.find(keys[k][0])!=std::string::npos) return keys[k][1] ;
	std::string best, cur ;
	for (size_t i=0;i<=low.size();i++) {
		if (i<low.size() && isalpha((unsigned char)low[i])) cur+=low[i] ;
		else { if (cur.size()>best.size()) best=cur ; cur.clear() ; }
	}
	if (best.empty()) best=low ;
	best=best.substr(0,3) ;
	for (size_t i=0;i<best.size();i++) best[i]=(char)toupper((unsigned char)best[i]) ;
	return best ;
}

std::string InstrumentView::PadAbbrev(const std::string &name) { return padAbbrev(name) ; }

// trk2als: ese pad dispara el DUCK (o ya no); los demás pads de todos los
// kits del proyecto lo sueltan (solo uno, como el sidechain de Live)
void InstrumentView::setPadDuck(int note,bool on) {
	SampleInstrument *cur=(SampleInstrument *)current_ ;
	InstrumentBank *bank=viewData_->project_->GetInstrumentBank() ;
	if (on) {
		for (int i=0;i<MAX_SAMPLEINSTRUMENT_COUNT;i++) {
			I_Instrument *in=bank->GetInstrument(i) ;
			if (!in || in->GetType()!=IT_SAMPLE) continue ;
			SampleInstrument *si=(SampleInstrument *)in ;
			if (!si->IsKit()) continue ;
			int d ;
			while ((d=si->DuckPad())>=0) { PadParams q=si->GetPad(d) ; q.duck=0 ; si->SetPad(d,q) ; }
		}
	}
	PadParams p=cur->GetPad(note) ;
	p.duck=on?1:0 ;
	cur->SetPad(note,p) ;
	padDuckVar_.SetInt(on?1:0) ;
	char m[48] ;
	snprintf(m,sizeof(m),on?"DUCK: sí (%s agacha)":"DUCK: no",padAbbrev(cur->PadName(note)).c_str()) ;
	View::SetNotification(m) ;
}

// lo que cambió en los campos pasa al kit
void InstrumentView::kitSync() {
	if (!kitMode_ || !current_ || current_->GetType()!=IT_SAMPLE) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	if (padSelVar_.GetInt()!=padShown_) {   // otro pad: se oye, como en el Move
		viewData_->kitPitch_=padNote() ; viewData_->kitPitchCh_=viewData_->songX_ ;   // (el clip, en esa fila)
		loadPadVars() ;
		if (!gridMode_) previewPad() ;   // con cajas: suena con A, no al pasar
		isDirty_=true ;
		return ;
	}
	int note=padNote() ;
	PadParams p=si->GetPad(note) ;   // (lo que no se edita aquí, como el mute y el final, se queda)
	p.gain=padGainVar_.GetInt() ; p.tune=padTuneVar_.GetInt() ; p.pan=padPanVar_.GetInt() ;
	p.decay=padDecayVar_.GetInt() ; p.choke=padChokeVar_.GetInt() ; p.start=padStartVar_.GetInt() ;
	PadParams q=si->GetPad(note) ;
	if (p.start!=q.start) p.startSmp=0 ;   // (la caja de inicio manda otra vez)
	if ((padDuckVar_.GetInt()!=0)!=(q.duck!=0)) {   // trk2als: el DUCK: un solo pad en todo el proyecto
		setPadDuck(note,padDuckVar_.GetInt()!=0) ;
		isDirty_=true ;
		return ;
	}
	if (p.gain!=q.gain || p.tune!=q.tune || p.pan!=q.pan || p.decay!=q.decay ||
	    p.choke!=q.choke || p.start!=q.start) {
		si->SetPad(note,p) ;
		// en las cajas del pad también se oye lo que se mueve (con la regla
		// del kit: si el clip ya toca ese pad, se oye el clip)
		if (gridMode_) previewPad() ;
		isDirty_=true ;
	}
	int idx=padSmpVar_.GetInt() ;
	SamplePool *sp=SamplePool::GetInstance() ;
	std::string want=(idx>=0 && idx<sp->GetNameListSize())?sp->GetNameList()[idx]:"" ;
	if (want!=si->PadSample(note)) {
		padBusy_=true ;
		si->SetPadSample(note,want) ;
		padBusy_=false ;
		refreshKit() ;
		previewPad() ;
	}
}

// el kit cambió: otra vez los campos (el nombre y los pads) con el foco donde estaba
void InstrumentView::refreshKit() {
	UIField *f=GetFocus() ;
	if (f && !f->IsStatic()) lastFocusID_=((UIIntVarField *)f)->GetVariableID() ;
	onInstrumentChange() ;
	isDirty_=true ;
}

// el golpe del pad tal como queda: se toca el kit de verdad en el canal de
// su pista (con el volumen, la afinación, el paneo, el inicio y el decay)
void InstrumentView::previewPad() {
	if (!current_ || current_->GetType()!=IT_SAMPLE) return ;
	if (!View::AuditionOn()) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	int note=padNote() ;
	if (si->PadSample(note).empty()) return ;
	int ch=viewData_->songX_ ;
	if (ch<0 || ch>=SONG_CHANNEL_COUNT) ch=0 ;
	Player *player=Player::GetInstance() ;
	if (player->IsRunning()) {
		// trk2als: sonando: el pad se oye solo si el clip de la pista no lo
		// toca (si ya trae notas de ese pad, se oye el clip)
		int tr=viewData_->project_->GetTranspose() ;
		if (player->ClipTickPos(ch)>=0) {
			unsigned char c=viewData_->currentPlayChain_[ch] ;
			if (c<CLIP_COUNT) {
				Clip &clip=viewData_->song_->clips_->Get(c) ;
				for (size_t i=0;i<clip.notes.size();i++) if (clip.notes[i].pitch+tr==note) return ;
			}
		}
		MixerService::GetInstance()->Lock() ;
		player->LiveNoteOn(ch,si,note-tr,100) ;
		MixerService::GetInstance()->Unlock() ;
		return ;
	}
	if (previewing_) stopPreview() ;
	player->PreviewNote(ch,si,note) ;
}

// el kit entero (todas sus variables), para deshacer
void InstrumentView::kitTake(std::vector<std::string> &snap) {
	snap.clear() ;
	IteratorPtr<Variable> it(current_->GetIterator()) ;
	for (it->Begin();!it->IsDone();it->Next()) {
		Variable &v=it->CurrentItem() ;
		if (v.GetID()==SIP_SAMPLE) {
			char b[16] ; snprintf(b,sizeof(b),"%d",v.GetInt()) ; snap.push_back(b) ;
		} else snap.push_back(v.GetString()) ;
	}
	// trk2als: y el nombre de la pista (deshacer un cambio de kit lo regresa)
	int tr=ownerTrack(viewData_) ;
	if (tr>=0) snap.push_back(viewData_->project_->GetTrackName(tr)) ;
}

void InstrumentView::kitRestore(const std::vector<std::string> &snap) {
	SampleInstrument *si=(SampleInstrument *)current_ ;
	padBusy_=true ;
	IteratorPtr<Variable> it(current_->GetIterator()) ;
	size_t k=0 ;
	for (it->Begin();!it->IsDone() && k<snap.size();it->Next(),k++) {
		Variable &v=it->CurrentItem() ;
		if (v.GetID()==SIP_SAMPLE) v.SetInt(atoi(snap[k].c_str())) ;
		else if (strcmp(v.GetString(),snap[k].c_str())) v.SetString(snap[k].c_str()) ;
	}
	si->SetZones(si->FindVariable(SIP_S_ZONES)->GetString()) ;
	int tr=ownerTrack(viewData_) ;
	if (tr>=0 && k<snap.size()) viewData_->project_->SetTrackName(tr,snap[k].c_str()) ;
	padBusy_=false ;
	refreshKit() ;
	kitTake(kitState_) ;
}

// después de cada botón: si el kit cambió, lo de antes va a deshacer
void InstrumentView::kitTrack() {
	// trk2als: cada kit guarda su historia (el deshacer global puede volver a
	// un kit desde otra pantalla)
	if (kitOwner_ && (kitOwner_!=current_ || !kitMode_)) {
		KitHist &h=kitHist_[kitOwner_] ;
		h.u=kitUndo_ ; h.r=kitRedo_ ; h.state=kitState_ ;
		kitOwner_=0 ;
	}
	if (!kitMode_ || !current_) { kitUndo_.clear() ; kitRedo_.clear() ; return ; }
	std::vector<std::string> now ;
	kitTake(now) ;
	if (kitOwner_!=current_) {   // otro kit: su historia (o una nueva)
		kitOwner_=current_ ;
		std::map<I_Instrument *,KitHist>::iterator it=kitHist_.find(current_) ;
		if (it==kitHist_.end()) {
			kitUndo_.clear() ; kitRedo_.clear() ;
			kitState_=now ;
			return ;
		}
		kitUndo_=it->second.u ; kitRedo_=it->second.r ; kitState_=it->second.state ;
	}
	if (now!=kitState_ && kitSkipNext_) {   // (vino de Select + ↑ ↓: ya es un paso del sonido)
		kitSkipNext_=false ;
		kitState_=now ;
		return ;
	}
	if (now!=kitState_) {
		kitUndo_.push_back(kitState_) ;
		if (kitUndo_.size()>64) kitUndo_.erase(kitUndo_.begin()) ;
		kitRedo_.clear() ;
		kitState_=now ;
		viewData_->UndoDid(ViewData::U_KIT,0,viewData_->currentInstrument_) ;   // (el deshacer global)
	}
}

static const int decaySteps[]={0,10,20,30,40,50,75,100,150,200,250,300,400,500,750,1000,1500,2000,3000,5000} ;

// sobre un pad: X, Y y L con flechas cambian el pad sin bajar a los campos
bool InstrumentView::padShortcut(unsigned short mask) {
	const unsigned short arrows=EPBM_UP|EPBM_DOWN|EPBM_LEFT|EPBM_RIGHT ;
	unsigned short mod=mask&~arrows ;
	unsigned short dir=mask&arrows ;
	if (!dir || (mod!=EPBM_X && mod!=EPBM_Y && mod!=EPBM_L)) return false ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	int note=padNote() ;
	if (si->PadSample(note).empty()) { View::SetNotification("pad vacío") ; return true ; }
	PadParams p=si->GetPad(note) ;
	bool vert=(dir==EPBM_UP || dir==EPBM_DOWN) ;
	int d=(dir==EPBM_UP || dir==EPBM_RIGHT)?1:-1 ;
	char msg[48] ;
	if (mod==EPBM_X && vert) {
		p.gain=std::max(-36,std::min(12,p.gain+d)) ;
		snprintf(msg,sizeof(msg),"volumen %+ddB",p.gain) ;
	} else if (mod==EPBM_X) {
		int n=sizeof(decaySteps)/sizeof(int), k=0 ;
		while (k<n-1 && decaySteps[k]<p.decay) k++ ;
		if (decaySteps[k]!=p.decay && d<0) k-- ;
		k=std::max(0,std::min(n-1,k+(decaySteps[k]==p.decay?d:(d>0?1:0)))) ;
		p.decay=decaySteps[k] ;
		if (p.decay) snprintf(msg,sizeof(msg),"decay %dms",p.decay) ;
		else strcpy(msg,"decay: todo") ;
	} else if (mod==EPBM_Y && vert) {
		p.tune=std::max(-24,std::min(24,p.tune+d)) ;
		snprintf(msg,sizeof(msg),"afinación %+dst",p.tune) ;
	} else if (mod==EPBM_Y) {
		p.pan=std::max(-50,std::min(50,p.pan+d*5)) ;
		snprintf(msg,sizeof(msg),"paneo %+d",p.pan) ;
	} else if (vert) {
		p.choke=std::max(0,std::min(16,p.choke+d)) ;
		if (p.choke) snprintf(msg,sizeof(msg),"choke %d",p.choke) ;
		else strcpy(msg,"choke: no") ;
	} else if (isRecording(si->PadSample(note)) && padHits(note).size()>0) {
		// trk2als: una grabación: el inicio brinca de golpe en golpe
		const std::vector<int> &h=padHits(note) ;
		int cur=p.startSmp ;
		int k=0 ;   // el golpe donde está (o el más cercano antes)
		for (size_t i=0;i<h.size();i++) if (h[i]<=cur) k=(int)i ;
		k=std::max(0,std::min((int)h.size()-1,k+d)) ;
		p.startSmp=h[k] ;
		p.start=kitHitsSize_>0?int((long long)h[k]*100/kitHitsSize_):0 ;
		if (p.start>99) p.start=99 ;
		snprintf(msg,sizeof(msg),"golpe %d de %d",k+1,(int)h.size()) ;
	} else {
		p.start=std::max(0,std::min(99,p.start+d)) ;
		p.startSmp=0 ;
		snprintf(msg,sizeof(msg),"inicio %d%%",p.start) ;
	}
	si->SetPad(note,p) ;
	loadPadVars() ;
	View::SetNotification(msg) ;
	previewPad() ;
	isDirty_=true ;
	return true ;
}

void InstrumentView::openPadBrowser() {
	SampleInstrument *si=(SampleInstrument *)current_ ;
	viewMode_=VM_NORMAL ;
	Path sampleLib(SamplePool::GetInstance()->GetSampleLib()) ;
	if (FileSystem::GetInstance()->GetFileType(sampleLib.GetPath().c_str())!=FT_DIR) {
		DoModal(new MessageBox(*this,"Can't access the samplelib",MBBF_OK)) ;
		return ;
	}
	padImport_=true ;
	padImportPrev_=si->FindVariable(SIP_SAMPLE)->GetInt() ;
	padBusy_=true ;   // el navegador cambia 'sample' del instrumento
	// trk2als: el navegador nuevo; se abre donde está el sample del pad
	PresetDialog *pd=new PresetDialog(*this) ;
	std::string cur=si->PadSample(padNote()) ;
	pd->SetPick(PresetDialog::PICK_WAV,viewData_->currentInstrument_,
	            cur.empty()?-1:SamplePool::GetInstance()->IndexOf(cur.c_str())) ;
	DoModal(pd,PadImportCallback) ;
}

// A suena el pad (en uno vacío abre el navegador; A,A en el sample también);
// B+A corta el pad; Select+A pega el pad copiado (B lo copia).
// Select+L deshace y Select+R rehace (en cualquier campo del kit)
// otro kit en este instrumento (de los presets que son kits)
void InstrumentView::OnKitLoad(const std::string &name) {
	if (name.empty() || !current_ || current_->GetType()!=IT_SAMPLE) return ;
	padBusy_=true ;
	int tr=ownerTrack(viewData_) ;
	InstrumentPresets::Prepare(name) ;
	if (tr>=0) Player::GetInstance()->HoldTrack(tr,true) ;
	bool ok=InstrumentPresets::Load((SampleInstrument *)current_,name) ;
	if (tr>=0) Player::GetInstance()->HoldTrack(tr,false) ;
	padBusy_=false ;
	std::string shortName=name.substr(name.rfind('/')==std::string::npos?0:name.rfind('/')+1) ;
	if (ok && ownedByTrack()) viewData_->project_->SetTrackName(viewData_->songX_,shortName.c_str()) ;
	View::SetNotification(ok?(shortName+" cargado").c_str():"No se pudo cargar el kit") ;
	padShown_=-1 ;
	lastFocusID_=SIP_SAMPLE ;
	onInstrumentChange() ;
	isDirty_=true ;
}

// Select + L / R en un kit: los pads (lo llama Undo)
void InstrumentView::kitUndo(bool undo) {
	kitTrack() ;   // lo que haya cambiado sin botón (el navegador)
	std::vector<std::vector<std::string> > &from=undo?kitUndo_:kitRedo_ ;
	std::vector<std::vector<std::string> > &to=undo?kitRedo_:kitUndo_ ;
	if (from.empty()) { View::SetNotification(undo?"nada que deshacer":"nada que rehacer") ; return ; }
	to.push_back(kitState_) ;
	std::vector<std::string> snap=from.back() ;
	from.pop_back() ;
	kitRestore(snap) ;
	View::SetNotification(undo?"deshecho":"rehecho") ;
	isDirty_=true ;
}

bool InstrumentView::processKit(unsigned short mask) {
	UIField *f=GetFocus() ;
	if (!f || f->IsStatic()) return false ;
	FourCC id=((UIIntVarField *)f)->GetVariableID() ;
	if (id==SIP_SAMPLE) {   // el nombre del kit: A cambia de kit (solo kits)
		if (mask==EPBM_A) {
			PresetDialog *pd=new PresetDialog(*this,false,InstrumentPresets::PK_KIT) ;
			SoundLauncher *l=SoundLauncher::Current() ;   // trk2als: lanza y entra en el 1
			if (l) {
				l->Open(viewData_->currentInstrument_,this) ;
				pd->SetLauncher(l) ;
			}
			DoModal(pd,KitLoadCallback) ;
			return true ;
		}
		return (mask&EPBM_A)!=0 && !(mask&EPBM_B) ;   // A + flechas: nada (no es un sample)
	}
	if (gridMode_) {   // Y + flechas: otro pad, sin salir de la caja donde estás
		const unsigned short arr=EPBM_UP|EPBM_DOWN|EPBM_LEFT|EPBM_RIGHT ;
		unsigned short d=mask&arr ;
		if ((mask&~arr)==EPBM_Y && d && id!=IV_PADSEL) {   // (sobre un pad, Y + flechas es su atajo)
			int sel=padSelVar_.GetInt(), r=sel/4, c=sel%4 ;
			if (d==EPBM_LEFT && c>0) c-- ;
			else if (d==EPBM_RIGHT && c<3) c++ ;
			else if (d==EPBM_UP && r<3) r++ ;
			else if (d==EPBM_DOWN && r>0) r-- ;
			padSelVar_.SetInt(r*4+c) ;
			kitSync() ;
			isDirty_=true ;
			return true ;
		}
	}
	// editando las cajas del pad: de la fila de arriba no se sube a los pads
	if (gridMode_ && id!=IV_PADSEL && mask==EPBM_UP && f->GetPosition()._y<=20) return true ;
	if (!isPadField(id)) return false ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	int note=padNote() ;
	if (!gridMode_ && padShortcut(mask)) return true ;
	// trk2als: sobre los pads, L + izq/der mueve el inicio (en una grabación, de golpe en golpe)
	if (gridMode_ && id==IV_PADSEL && (mask==(EPBM_L|EPBM_LEFT) || mask==(EPBM_L|EPBM_RIGHT)))
		return padShortcut(mask) ;
	// trk2als: X sobre un pad: dispara el DUCK sí / no (un solo pad en el proyecto)
	if (id==IV_PADSEL && mask==EPBM_X) {
		if (si->PadSample(note).empty()) { View::SetNotification("pad vacío") ; return true ; }
		setPadDuck(note,!si->GetPad(note).duck) ;
		isDirty_=true ;
		return true ;
	}
	// con cajas: sobre un pad, A + flechas es "la clavija" (lo que más se le
	// mueve a un golpe): A + arriba/abajo el volumen, A + izq/der el largo
	if (gridMode_ && id==IV_PADSEL) {
		const unsigned short arr=EPBM_UP|EPBM_DOWN|EPBM_LEFT|EPBM_RIGHT ;
		unsigned short d=mask&arr ;
		if ((mask&~arr)==EPBM_A && d) {
			padHoldAt_=0 ; padPlus_=false ;
			if (si->PadSample(note).empty()) return true ;
			PadParams p=si->GetPad(note) ;
			char msg[48] ;
			if (d==EPBM_UP || d==EPBM_DOWN) {
				p.gain=std::max(-36,std::min(12,p.gain+((d==EPBM_UP)?1:-1))) ;
				snprintf(msg,sizeof(msg),"volumen %+ddB",p.gain) ;
			} else {
				// el largo del golpe: hacia la izquierda más corto (de todo a
				// 10 ms), hacia la derecha más largo
				p.decay=padLongStep(p.decay,(d==EPBM_LEFT)?1:-1) ;
				if (p.decay) snprintf(msg,sizeof(msg),"largo %dms",p.decay) ;
				else strcpy(msg,"largo: todo") ;
			}
			si->SetPad(note,p) ;
			loadPadVars() ;
			View::SetNotification(msg) ;
			previewPad() ;
			isDirty_=true ;
			return true ;
		}
	}
	if (id==IV_PADSEL) {   // en la rejilla: las flechas (con o sin A) van de pad en pad
		const unsigned short arrows=EPBM_UP|EPBM_DOWN|EPBM_LEFT|EPBM_RIGHT ;
		unsigned short dir=mask&arrows ;
		if (mask!=EPBM_A) viewMode_=VM_NORMAL ;
		if (dir && (mask&~(arrows|EPBM_A))==0) {
			int sel=padSelVar_.GetInt(), r=sel/4, c=sel%4 ;
			if (dir==EPBM_LEFT && c>0) c-- ;
			else if (dir==EPBM_RIGHT && c<3) c++ ;
			else if (dir==EPBM_UP && r<3) r++ ;        // el pad 1 está abajo
			else if (dir==EPBM_DOWN && r>0) r-- ;
			else if (gridMode_) return true ;   // con cajas: de los pads no se sale con las flechas (Select)
			else if (mask==EPBM_DOWN) return false ;   // la orilla de abajo: a los campos
			else if (mask==EPBM_UP && !ownedByTrack()) return false ;   // arriba, el kit (si se puede cambiar aquí)
			else return true ;
			padSelVar_.SetInt(r*4+c) ;
			kitSync() ;   // el pad nuevo suena
			isDirty_=true ;
			return true ;
		}
	}
	bool whole=(id==IV_PADSEL || id==IV_PADSMP) ;
	if (mask==EPBM_B && whole) {   // copiar
		padClipWav_=si->PadSample(note) ;
		padClipP_=si->GetPad(note) ;
		padClip_=!padClipWav_.empty() ;
		padClipCut_=false ;
		if (padClip_) View::SetNotification("pad copiado") ;
		return false ;
	}
	if (mask==(EPBM_B|EPBM_A) && whole) {   // cortar: el pad queda vacío
		padBusy_=true ;
		si->SetPadSample(note,"") ;
		si->SetPad(note,PadParams()) ;
		padBusy_=false ;
		padClipCut_=padClip_ ;
		refreshKit() ;
		View::SetNotification(padClip_?"pad cortado":"pad vacío") ;
		return true ;
	}
	if (mask==(EPBM_SELECT|EPBM_A) && whole) {   // pegar (encima de otro: lo reemplaza)
		if (!padClip_) { View::SetNotification("nada que pegar") ; return true ; }
		std::string oldWav=si->PadSample(note) ;
		PadParams oldP=si->GetPad(note) ;
		padBusy_=true ;
		si->SetPadSample(note,padClipWav_) ;
		si->SetPad(note,padClipP_) ;
		padBusy_=false ;
		refreshKit() ;
		previewPad() ;
		// lo cortado cae encima de otro pad: el de antes queda en la mano,
		// para ponerlo en el hueco (así se reacomodan los sonidos)
		if (padClipCut_ && !oldWav.empty() && oldWav!=padClipWav_) {
			padClipWav_=oldWav ;
			padClipP_=oldP ;
			View::SetNotification("pegado; el de antes quedó cortado") ;
		} else {
			padClipCut_=false ;
			View::SetNotification("pad pegado") ;
		}
		return true ;
	}
	if (mask==EPBM_A && gridMode_ && id==IV_PADSEL) {
		if (si->PadSample(note).empty()) { padAPending_=true ; return false ; }   // vacío: al soltar, el navegador
		padHoldAt_=System::GetInstance()->GetClock() ;   // sostenida: el +
		padPlus_=false ;
		previewPad() ;
		return true ;
	}
	if (mask==EPBM_A) {
		if ((id==IV_PADSMP || id==IV_PADSEL) && viewMode_==VM_NEW) {   // A,A: otro sample de la samplelib
			openPadBrowser() ;
			return true ;
		}
		if (id==IV_PADSEL && si->PadSample(note).empty()) {   // pad vacío: al soltar A, el navegador
			padAPending_=true ;
			return false ;
		}
		viewMode_=(id==IV_PADSMP || id==IV_PADSEL)?VM_NEW:VM_NORMAL ;
		previewPad() ;
		return true ;
	}
	return false ;
}

/************************************************************
 trk2als: grabar un one shot en un pad (la estrella en el kit)
 La toma sale de la entrada de audio (Proyecto > Audio), hasta 8 s (B la
 descarta). Al terminar, una pantalla para recortarla: L / R eligen la
 bandera del inicio o la del final, <> la mueven poco a poco, B + <> de golpe
 en golpe (y va sonando); START la oye, A la manda al pad (solo la región, a
 samples/grabNN.wav; se deshace como todo en el kit), B la descarta y la
 estrella graba otra vez.
 ************************************************************/

bool InstrumentView::isRecording(const std::string &wav) {
	return wav.compare(0,4,"grab")==0 ;
}

// los golpes: donde la energía sube de golpe (cuadros de 256 muestras)
void InstrumentView::findHits(const short *d,int size,int ch,std::vector<int> &out) {
	out.clear() ;
	const int F=256 ;
	int nf=size/F ;
	if (nf<1) return ;
	std::vector<int> e(nf) ;
	int gpk=0 ;
	for (int f=0;f<nf;f++) {
		int pk=0 ;
		for (int i=f*F;i<(f+1)*F;i++) { int v=d[i*ch] ; if (v<0) v=-v ; if (v>pk) pk=v ; }
		e[f]=pk ;
		if (pk>gpk) gpk=pk ;
	}
	int thr=std::max(1000,gpk*12/100) ;
	int last=-100000 ;
	for (int f=0;f<nf;f++) {
		int before=std::max(200,std::max(f>0?e[f-1]:0,f>1?e[f-2]:0)) ;
		if (e[f]<thr || e[f]<2*before) continue ;
		if ((f-last)*F<44100*7/100) continue ;   // (70 ms entre golpes)
		last=f ;
		// dónde empieza de verdad: la primera muestra fuerte, un poquito antes
		int from=std::max(0,(f-1)*F), want=std::max(thr/2,e[f]/4), at=f*F ;
		for (int i=from;i<(f+1)*F && i<size;i++) { int v=d[i*ch] ; if (v<0) v=-v ; if (v>=want) { at=i ; break ; } }
		at=std::max(0,at-64) ;
		out.push_back(at) ;
	}
}

const std::vector<int> &InstrumentView::padHits(int note) {
	SampleInstrument *si=(SampleInstrument *)current_ ;
	std::string wav=si->PadSample(note) ;
	SamplePool *sp=SamplePool::GetInstance() ;
	int index=wav.empty()?-1:sp->IndexOf(wav.c_str()) ;
	SoundSource *src=(index>=0)?sp->GetSource(index):0 ;
	int size=src?src->GetSize(-1):0 ;
	if (index!=kitHitsIndex_ || size!=kitHitsSize_) {
		kitHits_.clear() ;
		short *data=src?(short *)src->GetSampleBuffer(-1):0 ;
		int ch=src?src->GetChannelCount(-1):0 ;
		if (data && size>0 && ch>0) findHits(data,size,ch,kitHits_) ;
		kitHitsIndex_=index ; kitHitsSize_=size ;
	}
	return kitHits_ ;
}

// trk2als: en el Sampler (no sinte ni multicapa), en la pestaña SAMPLER (la
// onda), la estrella graba audio; en las otras sigue grabando movimiento
bool InstrumentView::samplerTakeHere() {
	if (kitMode_ || !simplerView_ || !gridMode_ || sfMode_ || !current_ || current_->GetType()!=IT_SAMPLE) return false ;
	if (isSynth() || pageCount_<=0 || page_[1]>=pageCount_ || strcmp(pageName_[page_[1]],"SAMPLER")) return false ;
	return Player::GetInstance()->AutoRecState()==0 ;   // (grabando movimiento: la estrella lo para)
}

bool InstrumentView::KitRecToggle() {
	if (!current_ || current_->GetType()!=IT_SAMPLE) return false ;
	if (!kitRec_ && !kitTrim_ && !kitMode_ && !samplerTakeHere()) return false ;
	if (kitRec_) { kitRecFinish() ; return true ; }
	if (kitTrim_) kitTrimDiscard(0) ;   // otra vez: lo recortado se olvida
	if (!AudioIO::InputOn()) {
		View::SetNotification("Sin entrada: elígela en Proyecto > Audio") ;
		return true ;
	}
	kitRec_=true ;
	takeSampler_=!kitMode_ ;
	kitRecNote_=kitMode_?padNote():-1 ;
	kitRecPos_=AudioIO::InputWritePos()-2205 ;   // (50 ms antes: que no se pierda el ataque)
	kitRecData_.clear() ;
	kitRecData_.reserve(8*44100) ;
	isDirty_=true ;
	return true ;
}

void InstrumentView::KitRecTick() {
	if (!kitRec_) return ;
	unsigned w=AudioIO::InputWritePos() ;
	if (w-kitRecPos_>(unsigned)AudioIO::RING) kitRecPos_=w-AudioIO::RING/2 ;   // (no debería: se quedó atrás)
	const size_t MAX=8*44100 ;
	while (kitRecPos_!=w && kitRecData_.size()<MAX) kitRecData_.push_back(AudioIO::InputAt(kitRecPos_++)) ;
	if (kitRecData_.size()>=MAX || !AudioIO::InputOn()) { kitRecFinish() ; return ; }
	isDirty_=true ;
}

void InstrumentView::kitRecFinish() {
	if (!kitRec_) return ;
	kitRec_=false ;
	KitRecTick() ;   // (lo último que llegó; kitRec_ ya es false: no se repite)
	unsigned w=AudioIO::InputWritePos() ;
	while (kitRecPos_!=w && kitRecData_.size()<(size_t)8*44100) kitRecData_.push_back(AudioIO::InputAt(kitRecPos_++)) ;
	isDirty_=true ;
	if (!current_ || current_->GetType()!=IT_SAMPLE || kitRecData_.size()<4410) {
		View::SetNotification("grabación muy corta") ;
		kitRecData_.clear() ;
		return ;
	}
	std::vector<int> hits ;
	findHits(&kitRecData_[0],(int)kitRecData_.size(),1,hits) ;
	if (hits.empty()) {
		View::SetNotification("no se oyó nada: revisa la entrada") ;
		kitRecData_.clear() ;
		return ;
	}
	kitTrimStart(hits) ;
}

void InstrumentView::kitRecCancel() {
	kitRec_=false ;
	kitRecData_.clear() ;
	std::vector<short>().swap(kitRecData_) ;
	View::SetNotification("grabación descartada") ;
	isDirty_=true ;
}

// la toma ya está: a recortarla. El inicio en el primer golpe; el final
// antes del golpe siguiente o, si hubo uno solo, donde se apaga
void InstrumentView::kitTrimStart(const std::vector<int> &hits) {
	kitTrimData_.swap(kitRecData_) ;
	std::vector<short>().swap(kitRecData_) ;
	kitTrimHits_=hits ;
	int len=(int)kitTrimData_.size() ;
	const short *d=&kitTrimData_[0] ;
	int s=hits[0], e=len ;
	if (hits.size()>1) e=hits[1] ;
	else {
		int pk=0 ;
		for (int i=0;i<len;i++) { int v=d[i]<0?-d[i]:d[i] ; if (v>pk) pk=v ; }
		int thr=std::max(300,pk/50), last=s ;
		for (int i=len-1;i>s;i--) { int v=d[i]<0?-d[i]:d[i] ; if (v>=thr) { last=i ; break ; } }
		e=std::min(len,last+4410) ;   // (y 100 ms de cola)
	}
	if (e-s<441) e=std::min(len,s+441) ;
	kitTrimS_=s ; kitTrimE_=e ; kitTrimSel_=0 ; kitTrimB_=false ;
	kitTrim_=true ;
	isDirty_=true ;
	Trace::Log("GRABAR","one shot: %.1f s, %d golpes",len/44100.0,(int)hits.size()) ;
	kitTrimPlay(kitTrimS_) ;
}

bool InstrumentView::KitTrimPlaying() {
	return kitTrim_ && AudioIO::PreviewPlaying() ;
}

// suena de 'from' hasta el final de la región
void InstrumentView::kitTrimPlay(int from) {
	if (!kitTrim_) return ;
	if (from<kitTrimS_) from=kitTrimS_ ;
	if (from>=kitTrimE_) return ;
	MixerService::GetInstance()->Lock() ;
	kitTrimFrom_=from ;
	AudioIO::PreviewPlay(&kitTrimData_[from],kitTrimE_-from) ;
	MixerService::GetInstance()->Unlock() ;
}

void InstrumentView::kitTrimDiscard(const char *msg) {
	MixerService::GetInstance()->Lock() ;
	AudioIO::PreviewStop() ;   // (que el audio ya no lea la toma)
	MixerService::GetInstance()->Unlock() ;
	kitTrim_=false ;
	kitTrimB_=false ;
	std::vector<short>().swap(kitTrimData_) ;
	kitTrimHits_.clear() ;
	if (msg) View::SetNotification(msg) ;
	isDirty_=true ;
}

// mueve la bandera elegida: poco a poco, o de golpe en golpe (y suena)
void InstrumentView::kitTrimMove(int dir,bool jump,int mult) {
	int len=(int)kitTrimData_.size() ;
	const int MIN=441 ;   // (10 ms de sonido, por lo menos)
	const std::vector<int> &h=kitTrimHits_ ;
	if (kitTrimSel_==0) {
		int s=kitTrimS_ ;
		if (jump) {
			int to=-1 ;
			if (dir>0) { for (size_t i=0;i<h.size();i++) if (h[i]>s) { to=h[i] ; break ; } }
			else { for (size_t i=h.size();i-->0;) if (h[i]<s) { to=h[i] ; break ; } if (to<0 && s>0) to=0 ; }
			if (to<0) return ;
			s=to ;
			if (s>kitTrimE_-MIN) {   // pasó al final: el final, al golpe que sigue
				int e=len ;
				for (size_t i=0;i<h.size();i++) if (h[i]>s+MIN) { e=h[i] ; break ; }
				if (e-s<MIN) return ;
				kitTrimE_=e ;
			}
		} else {
			int step=std::max(220,len/300)*mult ;
			s+=dir*step ;
			if (s<0) s=0 ;
			if (s>kitTrimE_-MIN) s=kitTrimE_-MIN ;
		}
		kitTrimS_=s ;
		kitTrimPlay(kitTrimS_) ;
	} else {
		int e=kitTrimE_ ;
		if (jump) {
			int to=-1 ;
			if (dir>0) {
				for (size_t i=0;i<h.size();i++) if (h[i]>e) { to=h[i] ; break ; }
				if (to<0 && e<len) to=len ;
			} else {
				if (e>=len && !h.empty() && h.back()<e) to=h.back() ;
				for (size_t i=h.size();to<0 && i-->0;) if (h[i]<e) to=h[i] ;
			}
			if (to<0 || to<kitTrimS_+MIN) return ;
			e=to ;
		} else {
			int step=std::max(220,len/300)*mult ;
			e+=dir*step ;
			if (e>len) e=len ;
			if (e<kitTrimS_+MIN) e=kitTrimS_+MIN ;
		}
		kitTrimE_=e ;
		kitTrimPlay(kitTrimE_-17640) ;   // (los últimos 0.4 s: dónde se corta)
	}
	isDirty_=true ;
}

// A: la región al pad (su propio archivo, con fades cortitos para que no truene)
bool InstrumentView::kitTrimCommit() {
	// (en el kit: un pad nuevo; en el Sampler: su sample)
	if (!kitTrim_ || !current_ || current_->GetType()!=IT_SAMPLE || kitMode_==takeSampler_) { kitTrimDiscard(0) ; return false ; }
	int n=kitTrimE_-kitTrimS_ ;
	std::vector<short> out(kitTrimData_.begin()+kitTrimS_,kitTrimData_.begin()+kitTrimE_) ;
	int fi=std::min(32,n/4), fo=std::min(220,n/4) ;
	for (int i=0;i<fi;i++) out[i]=short(out[i]*i/fi) ;
	for (int i=0;i<fo;i++) out[n-1-i]=short(out[n-1-i]*i/fo) ;
	kitTrimDiscard(0) ;
	// el archivo: samples/grabNN.wav (el primer nombre libre)
	std::string dir=Path("samples:").GetPath() ;
	while (!dir.empty() && dir[dir.size()-1]=='/') dir.erase(dir.size()-1) ;
	AudioIO::MakeDir(dir) ;
	SamplePool *sp=SamplePool::GetInstance() ;
	char name[32] ;
	std::string path ;
	for (int k=1;k<1000;k++) {
		snprintf(name,sizeof(name),"grab%02d.wav",k) ;
		path=dir+"/"+name ;
		if (sp->IndexOf(name)<0 && !AudioIO::FileExists(path)) break ;
	}
	if (!AudioIO::WriteWav(path,&out[0],n)) {
		View::SetNotification("no se pudo guardar la grabación") ;
		return false ;
	}
	int idx=sp->LoadProjectSample(name) ;
	if (idx<0) { View::SetNotification("no se pudo abrir la grabación") ; return false ; }
	SampleInstrument *si=(SampleInstrument *)current_ ;
	if (takeSampler_) {   // el Sampler: su sample es la grabación, entero (se deshace con SEL + L)
		ParamSnap before=snapNow() ;
		MixerService::GetInstance()->Lock() ;
		si->AssignSample(idx) ;
		si->FindVariable(SIP_S_START)->SetInt(0) ;
		si->FindVariable(SIP_S_END)->SetInt(100) ;
		MixerService::GetInstance()->Unlock() ;
		ParamSnap now=snapNow() ;
		if (!sameSnap(now,before)) pushParamSnap(before) ;
		char m[48] ;
		snprintf(m,sizeof(m),"al sampler: %.2f s",n/44100.0) ;
		View::SetNotification(m) ;
		Trace::Log("GRABAR","%s: %.2f s al sampler",name,n/44100.0) ;
		isDirty_=true ;
		return false ;
	}
	MixerService::GetInstance()->Lock() ;
	padBusy_=true ;
	si->SetPadSample(kitRecNote_,name) ;
	PadParams p ;   // un pad nuevo: todo en cero (el archivo ya es el recorte)
	si->SetPad(kitRecNote_,p) ;
	padBusy_=false ;
	MixerService::GetInstance()->Unlock() ;
	refreshKit() ;
	loadPadVars() ;
	char m[48] ;
	snprintf(m,sizeof(m),"al pad: %.2f s",n/44100.0) ;
	View::SetNotification(m) ;
	Trace::Log("GRABAR","%s: %.2f s al pad",name,n/44100.0) ;
	if (padNote()==kitRecNote_) previewPad() ;
	return true ;
}

// los botones mientras se graba o se recorta; true si el kit cambió
bool InstrumentView::processKitTake(unsigned short mask,bool pressed) {
	if (kitRec_) {   // grabando: B la descarta (la estrella la termina)
		if (pressed && mask==EPBM_B) kitRecCancel() ;
		return false ;
	}
	// la misma flecha sostenida se repite: empieza fino y acelera
	if (!pressed) { kitTrimRep_=0 ; kitTrimRepMask_=0 ; }
	else if (mask==kitTrimRepMask_) kitTrimRep_++ ;
	else { kitTrimRepMask_=mask ; kitTrimRep_=0 ; }
	int mult=(kitTrimRep_<4)?1:(kitTrimRep_<12)?4:12 ;
	if (!pressed) {   // soltaste B sin haberla usado con otra cosa: descartar
		if (kitTrimB_ && !(View::physMask_&EPBM_B)) { kitTrimB_=false ; kitTrimDiscard("grabación descartada") ; }
		return false ;
	}
	if (mask==EPBM_B) { kitTrimB_=true ; return false ; }
	kitTrimB_=false ;
	switch (mask) {
		case EPBM_L: kitTrimSel_=0 ; kitTrimPlay(kitTrimS_) ; break ;
		case EPBM_R: kitTrimSel_=1 ; kitTrimPlay(kitTrimE_-17640) ; break ;
		case EPBM_LEFT: kitTrimMove(-1,false,mult) ; break ;
		case EPBM_RIGHT: kitTrimMove(1,false,mult) ; break ;
		case EPBM_B|EPBM_LEFT: kitTrimMove(-1,true) ; break ;
		case EPBM_B|EPBM_RIGHT: kitTrimMove(1,true) ; break ;
		case EPBM_START:
			if (AudioIO::PreviewPlaying()) {
				MixerService::GetInstance()->Lock() ; AudioIO::PreviewStop() ; MixerService::GetInstance()->Unlock() ;
			} else kitTrimPlay(kitTrimS_) ;
			break ;
		case EPBM_A: return kitTrimCommit() ;
		default: break ;
	}
	return false ;
}

// la pantalla de la toma: grabando (8 s a lo ancho) o recortando (la toma a lo ancho)
// "TECLA lo que hace", y x queda para el siguiente
void InstrumentView::takeHint(int &x,int y,const char *key,const char *what) {
	DrawText(x,y,key,ColorOf(CD_HILITE1),1) ;
	x+=16*int(strlen(key))+8 ;
	DrawText(x,y,what,ColorOf(CD_NORMAL),1) ;
	x+=16*int(strlen(what))+20 ;
}

void InstrumentView::drawKitTake() {
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL), hi=ColorOf(CD_HILITE1) ;
	GUIColor red(255,90,90) ;
	FillRect(0,32,640,448,bg) ;
	char t[48] ;
	if (takeSampler_) snprintf(t,sizeof(t),"SAMPLER") ;
	else snprintf(t,sizeof(t),"PAD %d",kitRecNote_-((SampleInstrument *)current_)->KitBase()+1) ;
	drawTopBar(TAB_INST,t) ;
	const int X0=20, W=600, TOP=56, MID=196, HH=128 ;
	const short *d=kitRec_?(kitRecData_.empty()?0:&kitRecData_[0]):(kitTrimData_.empty()?0:&kitTrimData_[0]) ;
	int n=kitRec_?(int)kitRecData_.size():(int)kitTrimData_.size() ;
	int total=kitRec_?8*44100:std::max(1,n) ;
	const int NB=W/3 ;
	int sx=X0+int((long long)W*kitTrimS_/total), ex=X0+int((long long)W*kitTrimE_/total) ;
	if (kitTrim_) FillRect(sx,TOP,std::max(1,ex-sx),2*HH+8,Mix(bg,fg,10)) ;
	for (int b=0;b<NB && d;b++) {
		int from=int((long long)total*b/NB), to=int((long long)total*(b+1)/NB) ;
		if (from>=n) break ;
		if (to>n) to=n ;
		int peak=0 ;
		for (int i=from;i<to;i+=4) { int v=d[i]<0?-d[i]:d[i] ; if (v>peak) peak=v ; }
		int h=peak*HH/32768+1 ;
		int x=X0+b*3 ;
		GUIColor c=kitRec_?red:((from>=kitTrimS_ && from<kitTrimE_)?Mix(bg,fg,85):Mix(bg,fg,28)) ;
		FillRect(x,MID-h,2,2*h,c) ;
	}
	if (kitRec_) {
		int px=X0+int((long long)W*n/total) ;
		FillRect(px,TOP,2,2*HH+8,fg) ;
		char sec[16] ;
		snprintf(sec,sizeof(sec),"%.1f s",n/44100.0) ;
		DrawText(X0,352,sec,fg,2) ;
		int bx=X0+170, bw=W-170-48 ;
		FillRect(bx,364,bw,8,Mix(bg,fg,25)) ;
		FillRect(bx,364,int((long long)bw*n/total),8,red) ;
		DrawText(X0+W-40,360,"8 s",Mix(bg,fg,50),1) ;
		int x=X0 ;
		takeHint(x,412,"*","parar") ;
		takeHint(x,412,"B","descartar") ;
		return ;
	}
	// los golpes encontrados
	for (size_t i=0;i<kitTrimHits_.size();i++) {
		int hx=X0+int((long long)W*kitTrimHits_[i]/total) ;
		for (int q=0;q<7;q++) FillRect(hx-q,TOP+2*HH+22-q,2*q+1,1,Mix(bg,fg,55)) ;
	}
	// las banderas (la elegida, prendida)
	GUIColor cs=(kitTrimSel_==0)?hi:Mix(bg,fg,60), ce=(kitTrimSel_==1)?hi:Mix(bg,fg,60) ;
	int fy=TOP-6, fh=2*HH+14 ;
	FillRect(sx-1,fy,3,fh,cs) ;
	for (int q=0;q<18;q++) { int w=(q<9)?2*q+2:2*(18-q) ; FillRect(sx,fy+q,w,1,cs) ; }
	FillRect(ex-2,fy,3,fh,ce) ;
	for (int q=0;q<18;q++) { int w=(q<9)?2*q+2:2*(18-q) ; FillRect(ex-w,fy+q,w,1,ce) ; }
	// lo que va sonando
	if (AudioIO::PreviewPlaying()) {
		int p=kitTrimFrom_+AudioIO::PreviewPos() ;
		int px=X0+int((long long)W*p/total) ;
		FillRect(px,TOP,2,2*HH+8,fg) ;
	}
	char len[24] ;
	snprintf(len,sizeof(len),"%.2f s",(kitTrimE_-kitTrimS_)/44100.0) ;
	DrawText(X0,346,len,fg,1) ;
	int x=X0 ;
	takeHint(x,384,"L/R","bandera") ;
	takeHint(x,384,"<>","mover") ;
	takeHint(x,384,"B+<>","golpe") ;
	x=X0 ;
	takeHint(x,414,"A",takeSampler_?"al sampler":"al pad") ;
	takeHint(x,414,"B","descartar") ;
	takeHint(x,414,"START","oír") ;
	x=X0 ;
	takeHint(x,444,"*","grabar otra vez") ;
}

// regresó el navegador: lo importado va al pad
void InstrumentView::OnPadImport(bool ok) {
	padBusy_=false ;
	padImport_=false ;
	if (!current_ || current_->GetType()!=IT_SAMPLE) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	Variable *sv=si->FindVariable(SIP_SAMPLE) ;
	int idx=sv->GetInt() ;
	SamplePool *sp=SamplePool::GetInstance() ;
	padBusy_=true ;
	if (ok && idx>=0 && idx<sp->GetNameListSize() && idx!=padImportPrev_) {
		si->SetPadSample(padNote(),sp->GetNameList()[idx]) ;
	} else {
		sv->SetInt(padImportPrev_) ;
		si->SetZones(si->FindVariable(SIP_S_ZONES)->GetString()) ;
	}
	padBusy_=false ;
	lastFocusID_=IV_PADSEL ;
	onInstrumentChange() ;
	previewPad() ;
	isDirty_=true ;
}

// la rejilla: 4 filas de 4, el pad 1 abajo a la izquierda (como el Move);
// el elegido resaltado, los vacíos apagados
void InstrumentView::drawPadGrid(SampleInstrument *si,int X,int Y,int W,int H) {
	GUIColor bg=ColorOf(CD_BACKGROUND) ;
	GUIColor fg=ColorOf(CD_NORMAL) ;
	GUIColor hi=ColorOf(CD_HILITE1) ;
	GUIColor hi2=ColorOf(CD_HILITE2) ;
	int base=si->KitBase() ;
	int sel=padSelVar_.GetInt() ;
	bool onGrid=GetFocus() && !GetFocus()->IsStatic() &&
	            ((UIIntVarField *)GetFocus())->GetVariableID()==IV_PADSEL ;
	const int gap=4 ;
	int cw=(W-3*gap)/4, ch=(H-3*gap)/4 ;
	for (int r=0;r<4;r++) {
		for (int c=0;c<4;c++) {
			int idx=r*4+c ;
			int note=base+idx ;
			int x=X+c*(cw+gap), y=Y+(3-r)*(ch+gap) ;
			std::string name=si->PadName(note) ;
			bool on=(idx==sel) ;
			PadParams p=si->GetPad(note) ;
			GUIColor box=name.empty()?Mix(bg,fg,12):Mix(bg,hi,(p.choke?45:30)) ;
			if (on && onGrid) box=hi2 ;
			FillRect(x,y,cw,ch,box,4) ;
			if (on && !onGrid) FrameRect(x,y,cw,ch,hi2,4,2) ;   // elegido, pero el cursor está abajo
			GUIColor tc=(on && onGrid)?bg:(name.empty()?Mix(bg,fg,40):fg) ;
			std::string t=name.empty()?padNoteName(note):name ;
			if (t.size()>16) t=t.substr(0,16) ;
			DrawText(x+6,y+(ch-12)/2,t.c_str(),tc,0) ;
		}
	}
	// debajo de la rejilla: el pad elegido (su sample y sus ajustes)
	int note=base+sel ;
	std::string wav=si->PadSample(note) ;
	PadParams p=si->GetPad(note) ;
	char l1[96], l2[96], dec[16], chk[12] ;
	snprintf(l1,sizeof(l1),"pad %d  %s  %s",sel+1,padNoteName(note).c_str(),wav.empty()?"(vacío: A abre el navegador)":wav.c_str()) ;
	if (p.decay) snprintf(dec,sizeof(dec),"%dms",p.decay) ; else strcpy(dec,"todo") ;
	if (p.choke) snprintf(chk,sizeof(chk),"%d",p.choke) ; else strcpy(chk,"no") ;
	snprintf(l2,sizeof(l2),"vol %+ddB  tono %+d  pan %+d  decay %s  choke %s  inicio %d%%",
	         p.gain,p.tune,p.pan,dec,chk,p.start) ;
	int ty=Y+H+10 ;
	DrawText(X,ty,l1,fg,0) ;
	if (!wav.empty()) DrawText(X,ty+16,l2,Mix(bg,fg,70),0) ;
	char info[96] ;
	snprintf(info,sizeof(info),"pad %d %s",sel+1,padNoteName(note).c_str()) ;
	topInfo_=info ;
}

// las 3 letras de un pad: lo que es (KCK, SNA, CHH...) si el nombre lo dice;
// si no, las primeras 3 de su palabra más larga

// trk2als: el kit en la rejilla: a la izquierda los 16 pads (el 1 abajo,
// como en Live) con 3 letras; a la derecha la onda del pad elegido. Un pad
// que acaba de sonar (el clip, la consola o el controlador) se prende
void InstrumentView::drawKit(SampleInstrument *si) {
	GUIColor bg=ColorOf(CD_BACKGROUND), fg=ColorOf(CD_NORMAL), play=ColorOf(CD_PLAY) ;
	GUIColor panel=Mix(bg,fg,9) ;
	int base=si->KitBase() ;
	int sel=padSelVar_.GetInt() ;
	bool onGrid=GetFocus() && !GetFocus()->IsStatic() &&
	            ((UIIntVarField *)GetFocus())->GetVariableID()==IV_PADSEL ;
	unsigned long now=System::GetInstance()->GetClock() ;
	const int PW=70, PH=70, G=4, PX=8, PY=40 ;   // cuadrados
	for (int r=0;r<4;r++) for (int c=0;c<4;c++) {
		int idx=r*4+c, note=base+idx ;
		int x=PX+c*(PW+G), y=PY+(3-r)*(PH+G) ;
		std::string name=si->PadName(note) ;
		bool on=(idx==sel) ;
		unsigned long hit=si->PadHit(note) ;
		bool lit=hit && now>=hit && now-hit<160 ;
		// lleno = está sonando; marco = el elegido; doble marco = la cruz está aquí
		if (name.empty()) FrameRect(x,y,PW,PH,Mix(bg,fg,22),5,2) ;
		else {
			GUIColor selC(0,0,0) ;
			if (!ThemeColor("PADSEL",selC)) selC=Tint(panel,viewData_->songX_,3) ;
			FillRect(x,y,PW,PH,lit?LinkGreen():(on?selC:panel),5) ;   // (el que suena, en verde)   // (el elegido, del color de la pista si el tema tiñe)
			std::string ab=padAbbrev(name) ;
			bool pm=si->GetPad(base+idx).mute!=0, ps=si->kitSolo_==base+idx, off=si->KitPadMuted(base+idx) ;
			DrawText(x+(PW-16*int(ab.size()))/2+1,y+(PH-16)/2,ab.c_str(),lit?bg:(off?Mix(bg,fg,35):fg),1) ;
			if (pm || ps) {   // trk2als: la M y la S de la Session, en su esquina
				GUIColor mc=ps?ColorOf(CD_HILITE2):ColorOf(CD_MUTE) ;
				FillRect(x+4,y+4,18,18,mc,4) ;
				DrawText(x+5,y+5,ps?"S":"M",bg,1) ;
			}
		}
		if (!name.empty() && si->GetPad(note).duck) {   // trk2als: el pad que dispara el DUCK: triangulito amarillo
			GUIColor yel(0xFF,0xCC,0x00) ;
			for (int i=0;i<9;i++) FillRect(x+PW-26+i,y+5+i,18-2*i,1,yel) ;
		}
		if (kitRec_ && note==kitRecNote_) {   // trk2als: grabando en este pad
			FillRect(x,y,PW,PH,GUIColor(90,34,34),5) ;
			FillRect(x+PW/2-11,y+PH/2-11,22,22,GUIColor(255,90,90),11) ;
		}
		if (on) FrameRect(x,y,PW,PH,fg,5,3) ;
		if (on && onGrid) FrameRect(x-4,y-4,PW+8,PH+8,fg,8,2) ;
		if (on && AudioIO::InputOn()) {   // trk2als: el medidor de la entrada, en el pad elegido
			float lv=AudioIO::MeterLevel() ;
			int mw=PW-16, mx=x+8, my=y+PH-10 ;
			FillRect(mx,my,mw,4,Mix(bg,fg,22)) ;
			int w=int(mw*(lv>1?1:lv)), gw=std::min(w,mw*85/100) ;
			if (gw>0) FillRect(mx,my,gw,4,GUIColor(80,220,120)) ;
			if (w>gw) FillRect(mx+gw,my,w-gw,4,lv>0.98f?GUIColor(255,90,90):GUIColor(240,200,60)) ;
		}
		// el +: en un pad vacío con la cruz encima, o con A sostenida (cambiar el sonido)
		if (on && onGrid && (name.empty() || padPlus_)) {
			if (!name.empty()) FillRect(x+3,y+3,PW-6,PH-6,bg,3) ;
			FillRect(x+PW/2-10,y+PH/2-2,20,4,fg) ;
			FillRect(x+PW/2-2,y+PH/2-10,4,20,fg) ;
		}
	}
	// en el hueco de la primera caja de PAD: de qué pad son los valores
	// (su número y sus 3 letras)
	if (page_[1]==0 && shownRow()==0) {
		int cx,cy,cw,ch ;
		gridBox(0,cx,cy,cw,ch) ;
		(void)cw ; (void)ch ;
		std::string nm=si->PadName(base+sel) ;
		char num[8] ;
		snprintf(num,sizeof(num),"%d",sel+1) ;
		DrawText(cx+12,cy+10,"PAD",Mix(bg,fg,55),1) ;
		DrawText(cx+12,cy+32,num,fg,2) ;
		DrawText(cx+16+24*int(strlen(num)),cy+48,nm.empty()?"--":padAbbrev(nm).c_str(),fg,1) ;
	}
	// la onda del pad elegido
	const int WX=308, WY=40, WW=324, WH=294 ;
	// trk2als: el tema puede pedir la onda como en Live (fondo oscuro, onda amarilla)
	GUIColor wbg(0,0,0), wfg(0,0,0) ;
	bool liveWave=ThemeColor("WAVEBG",wbg) ;
	if (!ThemeColor("WAVEFG",wfg)) wfg=Mix(wbg,GUIColor(255,255,255),70) ;
	FillRect(WX,WY,WW,WH,liveWave?wbg:Tint(panel,viewData_->songX_),8) ;
	GUIColor flagC=liveWave?wfg:fg ;   // (las banderas, del color de la onda)
	int note=base+sel ;
	std::string wav=si->PadSample(note) ;
	char info[96] ;
	snprintf(info,sizeof(info),"%s",wav.empty()?padNoteName(note).c_str():si->PadName(note).c_str()) ;
	topInfo_=info ;
	if (kitRec_ && note==kitRecNote_) {   // trk2als: grabando: la toma va entrando (8 s a lo ancho)
		GUIColor red(255,90,90) ;
		int ix=WX+8, iw=WW-16, mid=WY+WH/2 ;
		int n=(int)kitRecData_.size(), total=8*44100 ;
		int nb=iw/4 ;
		for (int b=0;b<nb;b++) {
			int from=int((long long)total*b/nb), to=int((long long)total*(b+1)/nb) ;
			if (from>=n) break ;
			if (to>n) to=n ;
			int peak=0 ;
			for (int i=from;i<to;i+=8) { int v=kitRecData_[i] ; if (v<0) v=-v ; if (v>peak) peak=v ; }
			int h=peak*(WH-24)/2/32768+1 ;
			FillRect(ix+b*4,mid-h,2,2*h,red) ;
		}
		int px=ix+int((long long)iw*n/total) ;
		FillRect(px,WY+10,2,WH-20,fg) ;
		return ;
	}
	if (wav.empty()) {
		if (onGrid) DrawText(WX+16,WY+WH/2-8,"A: elegir sonido",Mix(bg,fg,50),1) ;
		return ;
	}
	SamplePool *sp=SamplePool::GetInstance() ;
	int index=sp->IndexOf(wav.c_str()) ;
	SoundSource *src=(index>=0)?sp->GetSource(index):0 ;
	if (!src) return ;
	int size=src->GetSize(-1) ;
	short *data=(short *)src->GetSampleBuffer(-1) ;
	int channels=src->GetChannelCount(-1) ;
	if (size<=0 || !data || channels<1) return ;
	const int NB=61 ;   // barras de 3 px cada 5
	if (kitWfIndex_!=index || kitWfSize_!=size) {
		for (int b=0;b<NB;b++) {
			int from=int((long long)size*b/NB), to=int((long long)size*(b+1)/NB) ;
			int step=(to-from)/200+1, peak=0 ;
			for (int i=from;i<to;i+=step) { int v=data[i*channels] ; if (v<0) v=-v ; if (v>peak) peak=v ; }
			kitWf_[b]=(unsigned char)(peak>>7) ;
		}
		kitWfIndex_=index ; kitWfSize_=size ;
	}
	PadParams p=si->GetPad(note) ;
	int ix=WX+8, iw=WW-16, mid=WY+WH/2 ;
	int ax=ix+iw*p.start/100 ;   // el inicio
	if (p.startSmp>0) ax=ix+int((long long)iw*p.startSmp/size) ;
	if (isRecording(wav)) {   // trk2als: los golpes que encontró (donde puede empezar)
		const std::vector<int> &h=padHits(note) ;
		for (size_t i=0;i<h.size();i++) {
			int hx=ix+int((long long)iw*h[i]/size) ;
			for (int q=0;q<7;q++) FillRect(hx-q,WY+WH-6-q,2*q+1,1,Mix(bg,fg,55)) ;
		}
	}
	for (int b=0;b<NB;b++) {
		int x=ix+b*5 ;
		int h=kitWf_[b]*(WH-24)/2/255+1 ;
		FillRect(x,mid-h,3,2*h,liveWave?((x>=ax)?wfg:Mix(wbg,wfg,30)):((x>=ax)?Mix(bg,fg,70):Mix(bg,fg,25))) ;
	}
	// la bandera del inicio y la del final
	FillRect(ax-1,WY+4,2,WH-8,flagC) ;
	for (int q=0;q<20;q++) { int w=(q<10)?2*q+3:2*(20-q)+1 ; FillRect(ax,WY+4+q,w,1,flagC) ; }
	int bx=ix+iw ;
	FillRect(bx-1,WY+4,2,WH-8,flagC) ;
	for (int q=0;q<20;q++) { int w=(q<10)?2*q+3:2*(20-q)+1 ; FillRect(bx-w,WY+4+q,w,1,flagC) ; }
	// el decay: la curva con la que se apaga el golpe
	if (p.decay>0) {
		float ms=size*1000.0f/src->GetSampleRate(-1) ;
		int dw=(ms>0)?int(iw*p.decay/ms):0 ;
		if (dw>bx-ax) dw=bx-ax ;
		std::vector<int> ys ;
		int top=WY+14, hh=WH-28 ;
		for (int x=0;x<dw;x++) { float t=float(x)/dw, g=(1-t)*(1-t) ; ys.push_back(top+int((1.0f-g)*hh)) ; }
		if (dw>2) drawCurveLine(ys,ax,TrackColor(viewData_->songX_),-1,-1,WX,WX+WW) ;
	}
}

/************************************************************
 trk2als: automatización desde la pantalla del instrumento
 ************************************************************/

// los parámetros del Sampler que suenan en vivo (los lee GetSimpler)
bool InstrumentView::automatable(FourCC id) {
	if (g_fxNameChain>=SONG_CHANNEL_COUNT) return false ;   // trk2als: los FX del master no llevan curvas (como en la Session de Live)
	switch (id) {
		case SIP_S_START: case SIP_S_END: case SIP_S_LLEN:
		case SIP_S_TRANSP: case SIP_S_DETUNE: case SIP_S_GLIDE:
		case SIP_S_FTYPE: case SIP_S_FHZ: case SIP_S_FQ: case SIP_S_FST:
		case SIP_S_FATK: case SIP_S_FDEC: case SIP_S_FSUS: case SIP_S_FREL: case SIP_S_FKEY:
		case SIP_S_FIN: case SIP_S_FOUT:
		case SIP_S_ATK: case SIP_S_DEC: case SIP_S_SUS: case SIP_S_REL:
		case SIP_S_VOL: case SIP_S_PAN:
		case SIP_S_SHARM: case SIP_S_STIMB: case SIP_S_SMORPH:   // trk2als: las macros del sinte
		case SIP_S_SDET:
		case SIP_S_SCOLOR:
		case SIP_P_SEND0: case SIP_P_SEND1:   // trk2als: los envíos de la pista
			return true ;
		default: {
			int fs, fp ;   // trk2als: las perillas de los efectos de la pista (no el TIPO)
			return InsertFx::IsParamId(id,fs,fp) ;
		}
	}
}

bool InstrumentView::autoGet(FourCC id,int &av) {
	int fs, fp ;
	if (InsertFx::IsParamId(id,fs,fp)) return InsertFx::GetAuto(fxChain(),fs,fp,av) ;
	if (id==(FourCC)SIP_P_SEND0 || id==(FourCC)SIP_P_SEND1) return InsertFx::GetSendAuto(fxChain(),id==(FourCC)SIP_P_SEND1?1:0,av) ;
	if (!current_ || current_->GetType()!=IT_SAMPLE) return false ;
	return ((SampleInstrument *)current_)->GetAutomated(id,av) ;
}

Variable *InstrumentView::autoVar(FourCC id) {
	int fs, fp ;
	if (InsertFx::IsParamId(id,fs,fp)) return fxParVar_[fs][fp] ;
	return current_ ? current_->FindVariable(id) : 0 ;
}

// (deshacer: una perilla de efecto va directo al Mixer, se vea o no su página)
void InstrumentView::autoSetVal(FourCC id,int v) {
	int fs, fp ;
	if (InsertFx::IsParamId(id,fs,fp)) {
		fxParVar_[fs][fp]->SetInt(v,false) ;
		Mixer::GetInstance()->SetFxPar(fxChain(),fs,fp,v) ;
		return ;
	}
	if (id==(FourCC)SIP_P_SEND0 || id==(FourCC)SIP_P_SEND1) { Mixer::GetInstance()->SetSend(id==(FourCC)SIP_P_SEND1?1:0,fxChain(),v) ; return ; }
	Variable *var=current_ ? current_->FindVariable(id) : 0 ;
	if (var) var->SetInt(v) ;
}

int InstrumentView::autoChannel() {
	Project *pr=viewData_->project_ ;
	if (audioMode_) {   // trk2als: un loop de audio: su pista (la del cursor, o donde suena)
		int x=viewData_->songX_ ;
		if (x>=0 && x<SONG_CHANNEL_COUNT && pr->IsAudioChannel(x)) return x ;
		for (int ch=0;ch<SONG_CHANNEL_COUNT;ch++)
			if (pr->IsAudioChannel(ch) && viewData_->currentPlayChain_[ch]==viewData_->currentInstrument_) return ch ;
		return -1 ;
	}
	for (int ch=0;ch<SONG_CHANNEL_COUNT;ch++)
		if (pr->GetTrackInstrument(ch)==viewData_->currentInstrument_) return ch ;
	return -1 ;
}

// trk2als: el id de las curvas de lo que suena en la pista (Song::LaneClip):
// en una pista de audio, el del loop
int InstrumentView::laneIdNow(int ch) {
	if (ch<0 || ch>=SONG_CHANNEL_COUNT) return -1 ;
	int c=viewData_->currentPlayChain_[ch] ;
	if (c==0xFF) return -1 ;
	return viewData_->project_->IsAudioChannel(ch) ? c+AUDIO_LANE_BASE : c ;
}

int InstrumentView::autoClip(int ch) {
	if (ch<0) return -1 ;
	Player *player=Player::GetInstance() ;
	bool audio=viewData_->project_->IsAudioChannel(ch) ;
	if (player->ClipTickPos(ch)>=0) {
		if (audio) viewData_->project_->AudioLaneClip(viewData_->currentPlayChain_[ch]) ;   // (su largo y su loop al día)
		return laneIdNow(ch) ;
	}
	// sin sonar: el de la celda de la Session donde está el cursor
	if (viewData_->songX_!=ch) return -1 ;
	unsigned char c=*viewData_->GetCurrentSongPointer() ;
	if (audio) {
		if (c>=MAX_SAMPLEINSTRUMENT_COUNT) return -1 ;
		viewData_->project_->AudioLaneClip(c) ;
		return c+AUDIO_LANE_BASE ;
	}
	if (c>=CLIP_COUNT || viewData_->song_->clips_->Get(c).IsEmpty()) return -1 ;
	return c ;
}

static FourCC focusID(FieldView &fv) {
	UIField *f=fv.GetFocus() ;
	if (!f || f->IsStatic()) return 0 ;
	return ((UIIntVarField *)f)->GetVariableID() ;
}

void InstrumentView::toggleAutoRec() {
	Player *player=Player::GetInstance() ;
	if (player->AutoRecState()!=0) {
		if (touching_) endTouch() ;
		player->SetAutoRec(false) ;
		View::SetNotification("automatización: grabación apagada") ;
		isDirty_=true ;
		return ;
	}
	int ch=autoChannel() ;
	if (ch<0 || autoClip(ch)<0) {
		View::SetNotification("no hay clip en la pista para grabar") ;
		return ;
	}
	if (!player->IsRunning()) {
		// nada suena: precuenta de 4 tiempos y arranca el clip de la celda ya
		// grabando (con la Session en vivo: se lanza como desde ahí)
		viewData_->songX_=ch ;
		player->RequestCountIn() ;
		player->LaunchClip(ch,viewData_->songY_+viewData_->songOffset_) ;
		View::SetNotification("precuenta: 4 tiempos y graba") ;
	} else {
		// ya hay algo sonando: empieza en el siguiente uno del compás (y si
		// este clip no sonaba, entra ahí mismo)
		if (player->ClipTickPos(ch)<0) player->LaunchClip(ch,viewData_->songY_+viewData_->songOffset_) ;
		player->ArmAutoRec() ;
		View::SetNotification("graba desde el siguiente compás") ;
	}
	isDirty_=true ;
}

// mover a mano un parámetro con automatización: arranca desde el valor que
// está sonando (sin saltos) y, si no se graba, manda la mano hasta que el clip
// vuelva a empezar; la lane no se toca
void InstrumentView::takeOver() {
	FourCC id=focusID(*this) ;
	if (!automatable(id) || !current_ || current_->GetType()!=IT_SAMPLE) return ;
	int av ;
	if (!autoGet(id,av)) return ;   // no está sonando automatizado
	Variable *v=autoVar(id) ;
	if (v) v->SetInt(av) ;
	Player *player=Player::GetInstance() ;
	if (!player->IsAutoRec()) player->OverrideAutomation(autoChannel(),id) ;
}

// el rango, el formato y el nombre de un parámetro, para dibujar su curva
void InstrumentView::curveMeta(UIIntVarField *fld,CurveMeta &m) {
	m.instr=viewData_->currentInstrument_ ;
	m.min=fld->GetMin() ;
	m.max=fld->GetMax() ;
	m.step=fld->GetStep()>0?fld->GetStep():1 ;
	m.big=fld->GetBigStep()>0?fld->GetBigStep():m.step*10 ;
	m.disp=fld->GetDisplayOffset() ;
	m.log=fld->IsLog() ;
	// "volume: %+ddB" -> nombre "volume", formato "%+ddB"
	const char *fmt=fld->GetFormat() ;
	const char *colon=fmt?strstr(fmt,": "):0 ;
	if (colon) {
		int n=int(colon-fmt) ;
		if (n>23) n=23 ;
		memcpy(m.name,fmt,n) ;
		m.name[n]=0 ;
		snprintf(m.fmt,sizeof(m.fmt),"%s",colon+2) ;
	} else {
		snprintf(m.name,sizeof(m.name),"%s",fmt?fmt:"") ;
		snprintf(m.fmt,sizeof(m.fmt),"%%d") ;
	}
	if (m.log) snprintf(m.fmt,sizeof(m.fmt),"%%dHz") ;
	// los tiempos (attack, decay, glide...): como en Live, los valores chicos
	// ocupan más altura (si no, 40 a 120 ms de 5000 ni se ven)
	m.time=!m.log && m.min>=0 && strstr(m.fmt,"ms")!=0 ;
	// un parámetro de lista (el tipo de filtro): el formato lleva %s y se
	// imprime con el nombre, nunca con el número
	Variable &var=fld->GetVariable() ;
	m.list=0 ;
	m.listN=0 ;
	if (var.GetType()==Variable::CHAR_LIST && var.GetListPointer()) {
		m.list=var.GetListPointer() ;
		m.listN=var.GetListSize() ;
	} else if (strstr(m.fmt,"%s")) {
		snprintf(m.fmt,sizeof(m.fmt),"%%d") ;
	}
}

void InstrumentView::applyCurveMeta(const CurveMeta &m) {
	ViewData *vd=viewData_ ;
	vd->curveInstr_=m.instr ;
	vd->curveMin_=m.min ;
	vd->curveMax_=m.max ;
	vd->curveStep_=m.step ;
	vd->curveBig_=m.big ;
	vd->curveDisp_=m.disp ;
	vd->curveLog_=m.log ;
	vd->curveTime_=m.time ;
	memcpy(vd->curveName_,m.name,sizeof(vd->curveName_)) ;
	memcpy(vd->curveFmt_,m.fmt,sizeof(vd->curveFmt_)) ;
	vd->curveList_=m.list ;
	vd->curveListN_=m.listN ;
}

// los datos de la curva de un parámetro: de su caja o, si en esta pestaña no
// la tiene (la envolvente de volumen y los fades, que viven en la onda), de fábrica
bool InstrumentView::metaFor(FourCC id,CurveMeta &m) {
	if (!current_) return false ;
	IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
	for (it->Begin();!it->IsDone();it->Next()) {
		UIField &f=it->CurrentItem() ;
		if (!f.IsStatic() && ((UIIntVarField &)f).GetVariableID()==id) { curveMeta((UIIntVarField *)&f,m) ; return true ; }
	}
	Variable *v=current_->FindVariable(id) ;
	if (!v) return false ;
	GUIPoint pt(0,0) ;
	const char *fmt=0 ; int mx=0, mn=0, st=5, bg=100 ;
	switch (id) {
		case SIP_S_ATK: fmt="ATTACK: %dms" ; mx=5000 ; break ;
		case SIP_S_DEC: fmt="DECAY: %dms" ; mx=10000 ; st=10 ; break ;
		case SIP_S_REL: fmt="RELEASE: %dms" ; mx=10000 ; st=10 ; break ;
		case SIP_S_SUS: fmt="SUSTAIN: %ddB" ; mn=-60 ; mx=0 ; st=1 ; bg=6 ; break ;
		case SIP_S_FIN: fmt="FADE IN: %dms" ; mx=2000 ; bg=50 ; break ;
		case SIP_S_FOUT: fmt="FADE OUT: %dms" ; mx=2000 ; bg=50 ; break ;
		default: return false ;
	}
	UIIntVarField tmp(pt,*v,fmt,mn,mx,st,bg) ;
	curveMeta(&tmp,m) ;
	return true ;
}

// A + L: al clip, a la curva del parámetro del foco
// el parámetro del dibujo donde se está (0: ninguno)
FourCC InstrumentView::drawParam() {
	if (!current_ || current_->GetType()!=IT_SAMPLE) return 0 ;
	if (envEdit_) return envID(envSel_) ;
	if (filtEdit_) return filtBox_ ;
	if (synthEdit_) return synthBox_ ;
	if (outEdit_) return outBox_ ;
	if (!waveEdit_) return 0 ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	int ra,rb ;
	if (!si->SimplerRegion(ra,rb)) return 0 ;
	int c=markVar_.GetInt() ;
	if (!canMark()) return (waveStop_==0)?SIP_S_START:(waveStop_==3)?(FourCC)SIP_S_END:waveStopID() ;   // (en medio: decay / sustain)
	if (waveFlag_==1 || c==si->RegionPoint(true)) return SIP_S_START ;
	if (waveFlag_==2 || c==si->RegionPoint(false)) return SIP_S_END ;
	return 0 ;
}

bool InstrumentView::openCurve() {
	if (!current_ || current_->GetType()!=IT_SAMPLE) return false ;
	int fromDraw=0 ;
	FourCC id=0 ;
	if (waveEdit_) {   // en la onda una bandera es dos cosas (INICIO y attack...): la curva, desde su caja
		View::SetNotification("su curva: desde las cajas (Select)") ;
		isDirty_=true ;
		return false ;
	}
	if (drawEditing()) {   // desde el dibujo del filtro o de la envolvente: lo que ahí se mueve
		id=drawParam() ;
		if (!id || !automatable(id)) { View::SetNotification("aquí no hay qué automatizar") ; isDirty_=true ; return false ; }
		fromDraw=envEdit_?(10+envSel_):filtEdit_?2:1 ;
	} else {
		UIField *f=GetFocus() ;
		if (!f || f->IsStatic()) return false ;
		id=((UIIntVarField *)f)->GetVariableID() ;
	}
	if (!automatable(id)) return false ;
	CurveMeta m ;
	if (!metaFor(id,m)) return false ;
	int ch=autoChannel() ;
	int clip=autoClip(ch) ;
	if (clip<0) { View::SetNotification("sin clip") ; isDirty_=true ; return false ; }   // no hay dónde dibujarla
	if (touching_) cancelTouch() ;   // la A del combo no graba nada
	ViewData *vd=viewData_ ;
	applyCurveMeta(m) ;
	vd->curveID_=id ;
	vd->curveLastID_=id ;
	if (clip<AUDIO_LANE_BASE) vd->currentChain_=clip ;   // (un loop de audio: su vista usa el instrumento)
	vd->songX_=ch ;
	lastFocusID_=id ;
	curveFromDraw_=fromDraw ;
	if (fromDraw) {   // sale del dibujo en limpio (al volver se entra otra vez)
		if (waveEdit_) exitWaveEdit() ;
		envNoteOff() ;
		envEdit_=false ; filtEdit_=false ;
	}
	if (kitMode_) { viewData_->kitPitch_=padNote() ; viewData_->kitPitchCh_=viewData_->songX_ ; }   // el clip, en la fila de este pad
	ViewType vt=VT_CLIP ;
	ViewEvent ve(VET_SWITCH_VIEW,&vt) ;
	SetChanged() ;
	NotifyObservers(&ve) ;
	return true ;
}

// el toque que empezó A (grabando) se deshace: como si no se hubiera tocado
void InstrumentView::cancelTouch() {
	if (!touching_) return ;
	touching_=false ;
	if (autoUndo_.empty()) return ;
	LaneSnap s=autoUndo_.back() ;
	autoUndo_.pop_back() ;
	MixerService::GetInstance()->Lock() ;
	viewData_->song_->LaneClip(s.clip).lanes=s.lanes ;
	MixerService::GetInstance()->Unlock() ;
	if (s.var && s.instr==current_) autoSetVal(s.var,s.value) ;
}

void InstrumentView::beginTouch() {
	FourCC id=focusID(*this) ;
	// grabando y esto no lleva curva (lo de cada pad, el modo...): que se sepa
	// que es así, no una falla
	if (id && !automatable(id) && id!=IV_PADSEL && (View::physMask_&(EPBM_LEFT|EPBM_RIGHT|EPBM_UP|EPBM_DOWN))) {
		View::SetNotification("nada que grabar: esto no lleva curva") ;
		isDirty_=true ;
	}
	beginTouchID(id) ;
}

void InstrumentView::beginTouchID(FourCC id) {
	if (!automatable(id) || !current_ || current_->GetType()!=IT_SAMPLE) return ;
	int ch=autoChannel() ;
	int clip=autoClip(ch) ;
	if (clip<0 || Player::GetInstance()->ClipTickPos(ch)<0) return ;
	touching_=true ;
	touchID_=id ;
	touchCh_=ch ;
	touchClip_=clip ;
	touchLast_=-1 ;
	Clip &c=viewData_->song_->LaneClip(clip) ;
	AutoLane *l=c.FindLane(id,-1) ;
	touchHadOld_=(l!=0) ;
	pushLaneSnap(clip) ;   // un toque grabado se deshace de una vez
	autoUndo_.back().var=id ;
	autoUndo_.back().value=preTouchVal_ ;
	if (l) touchOld_=*l ;
}

// escribe el valor del campo desde la última vez hasta donde va el clip: lo
// que había ahí se sobrescribe (y al dar la vuelta, desde el inicio del loop)
void InstrumentView::recordTouch() {
	if (!touching_) return ;
	Player *player=Player::GetInstance() ;
	int pos=player->ClipTickPos(touchCh_) ;
	if (pos<0 || laneIdNow(touchCh_)!=touchClip_ || !player->IsAutoRec()) {
		endTouch() ;
		return ;
	}
	Variable *tv=autoVar(touchID_) ;
	if (!tv) { endTouch() ; return ; }
	int value=tv->GetInt() ;
	MixerService::GetInstance()->Lock() ;   // el audio lee las lanes
	Clip &c=viewData_->song_->LaneClip(touchClip_) ;
	AutoLane &lane=c.GetLane(touchID_,-1) ;
	std::vector<AutoPoint> &p=lane.points ;
	int from=touchLast_<0?pos:touchLast_+1 ;
	int loopFrom=(c.loopStart>=0?c.loopStart:0)*CLIP_STEPS_PER_PAGE*CLIP_TICKS ;
	bool wrapped=(touchLast_>=0 && pos<touchLast_) ;
	for (size_t k=0;k<p.size();) {
		bool gone=wrapped ? (p[k].pos>=from || (p[k].pos>=loopFrom && p[k].pos<=pos))
		                  : (p[k].pos>=from && p[k].pos<=pos) ;
		if (gone) p.erase(p.begin()+k) ;
		else k++ ;
	}
	if (wrapped) p.push_back(AutoPoint(loopFrom,value,false)) ;
	p.push_back(AutoPoint(pos,value,false)) ;
	lane.Sort() ;
	MixerService::GetInstance()->Unlock() ;
	touchLast_=pos ;
}

// al soltar: lo de después vuelve a lo que había (como touch en Live) y la
// lane se limpia (puntos que repiten el valor no cambian nada)
void InstrumentView::endTouch() {
	if (!touching_) return ;
	touching_=false ;
	MixerService::GetInstance()->Lock() ;
	Clip &c=viewData_->song_->LaneClip(touchClip_) ;
	AutoLane *lane=c.FindLane(touchID_,-1) ;
	if (lane) {
		int v ;
		if (touchHadOld_ && touchLast_>=0 && touchOld_.ValueAt(touchLast_+1,v) &&
		    touchLast_+1<c.Steps()*CLIP_TICKS) {
			lane->points.push_back(AutoPoint(touchLast_+1,v,false)) ;
			lane->Sort() ;
		}
		std::vector<AutoPoint> out ;
		for (size_t k=0;k<lane->points.size();k++) {
			const AutoPoint &a=lane->points[k] ;
			if (!out.empty() && !out.back().ramp && !a.ramp && out.back().value==a.value) continue ;
			out.push_back(a) ;
		}
		lane->points=out ;
	}
	MixerService::GetInstance()->Unlock() ;
	isDirty_=true ;
}

/************************************************************
 trk2als: las palancas en la automatización. Con la grabación armada (Y +
 START), lo que mueve una palanca se escribe en la curva de cada parámetro
 que mueve, solo mientras se empuja (cada vuelta sobrescribe), y al soltar
 la curva regresa a lo que había (en "regresan": lo que suena al soltar).
 Sin grabar, se anota para capturar con la estrella, como lo de las cajas
 ************************************************************/

// la escala de un parámetro para su curva: la de su caja si está en la
// página; si no, la del rango de la palanca
bool InstrumentView::stickMetaFor(SampleInstrument *si,const SampleInstrument::StickMap &m,CurveMeta &cm) {
	if (metaFor(m.id,cm)) return true ;
	GUIPoint pt(0,0) ;
	{
		int fs,fp ;
		if (InsertFx::IsParamId(m.id,fs,fp)) {   // trk2als: una perilla de FX (su rango, según el tipo)
			int t=Mixer::GetInstance()->GetFxType(fxChain(),fs) ;
			if (t==InsertFx::NONE || fp>=InsertFx::ParamCount(t)) return false ;
			std::string f=std::string(InsertFx::ParamName(t,fp))+": %d" ;
			UIIntVarField tmp(pt,*fxParVar_[fs][fp],f.c_str(),InsertFx::ParamMin(t,fp),InsertFx::ParamMax(t,fp),InsertFx::ParamStep(t,fp),InsertFx::ParamBigStep(t,fp)) ;
			curveMeta(&tmp,cm) ;
			return true ;
		}
		if (m.id==(FourCC)SIP_P_SEND0 || m.id==(FourCC)SIP_P_SEND1) {
			Variable tv(m.id==(FourCC)SIP_P_SEND1?"envio 2":"envio 1",m.id,0) ;
			UIIntVarField tmp(pt,tv,m.id==(FourCC)SIP_P_SEND1?"ENVIO 2: %d":"ENVIO 1: %d",0,100,1,10) ;
			curveMeta(&tmp,cm) ;
			return true ;
		}
	}
	Variable *v=si->FindVariable(m.id) ;
	if (!v) return false ;
	if (m.id==(FourCC)SIP_S_FHZ) {
		UIFreqVarField tmp(pt,*v) ;
		curveMeta(&tmp,cm) ;
		return true ;
	}
	std::string fmt=StickNameOf(si,m.id) ;
	if (fmt.empty()) fmt="valor" ;
	fmt+=": %d" ;
	UIIntVarField tmp(pt,*v,fmt.c_str(),m.min,m.max,1,10) ;
	curveMeta(&tmp,cm) ;
	return true ;
}

// grabando: termina el tramo de ese parámetro (en "regresan", la curva baja
// a lo que suena al soltar: lo que había en la curva o la caja)
void InstrumentView::stickRecEnd(size_t i,int pos) {
	StickTake &t=stickRec_[i] ;
	MixerService::GetInstance()->Lock() ;
	Clip &c=viewData_->song_->LaneClip(t.clip) ;
	AutoLane *lane=c.FindLane(t.id,-1) ;
	if (lane && t.last>=0) {
		int at=t.last+1 ;
		int v=0 ;
		bool put=false ;
		if (t.hadOld && t.old.ValueAt(at,v)) put=true ;
		else if (chanchoStickMode!=1 && trackBase(t.ch,t.id,v)) put=true ;   // (de la pista: lo del Mixer)
		else if (chanchoStickMode!=1 && trackInstr(t.ch)) {   // sin curva de antes: la caja (del instrumento de esa pista)
			Variable *var=trackInstr(t.ch)->FindVariable(t.id) ;
			if (var) { v=var->GetInt() ; put=true ; }
		}
		if (put && at<c.Steps()*CLIP_TICKS) {
			for (size_t k=0;k<lane->points.size();)
				if (lane->points[k].pos==at) lane->points.erase(lane->points.begin()+k) ;
				else k++ ;
			lane->points.push_back(AutoPoint(at,v,false)) ;
			lane->Sort() ;
		}
		std::vector<AutoPoint> out ;   // (puntos que repiten el valor no cambian nada)
		for (size_t k=0;k<lane->points.size();k++) {
			const AutoPoint &a=lane->points[k] ;
			if (!out.empty() && !out.back().ramp && !a.ramp && out.back().value==a.value) continue ;
			out.push_back(a) ;
		}
		lane->points=out ;
		if (getenv("TRK_LOADLOG")) {
			fprintf(stderr,"[PALANCA] grabada %c%c%c%c:",char(t.id&0xFF),char((t.id>>8)&0xFF),char((t.id>>16)&0xFF),char((t.id>>24)&0xFF)) ;
			for (size_t k=0;k<lane->points.size() && k<24;k++) fprintf(stderr," %d=%d",lane->points[k].pos,lane->points[k].value) ;
			fprintf(stderr,"\n") ;
		}
	}
	MixerService::GetInstance()->Unlock() ;
	(void)pos ;
	stickRec_.erase(stickRec_.begin()+i) ;
	isDirty_=true ;
}

// sin grabar: el tramo anotado va a la lista de la captura
void InstrumentView::stickCapEnd(size_t i) {
	CapSeg &s=stickCap_[i] ;
	int last=stickCapLast_[i] ;
	if (!s.pts.empty()) {
		if (last>s.pts.back().pos) s.pts.push_back(AutoPoint(last,s.pts.back().value,false)) ;
		s.tEnd=System::GetInstance()->GetClock() ;
		capSegs_.push_back(s) ;
		if (capSegs_.size()>64) capSegs_.erase(capSegs_.begin()) ;
		if (getenv("TRK_LOADLOG")) fprintf(stderr,"[PALANCA] anotado para capturar: %d puntos (%d a %d)\n",int(s.pts.size()),s.pts.front().pos,s.pts.back().pos) ;
	}
	stickCap_.erase(stickCap_.begin()+i) ;
	stickCapLast_.erase(stickCapLast_.begin()+i) ;
}

void InstrumentView::stickTick() {
	bool mine=current_ && current_->GetType()==IT_SAMPLE && chanchoStickTarget==(void *)(SampleInstrument *)current_ ;
	int ch=autoChannel() ;
	stickTickFor(mine?(SampleInstrument *)current_:0,ch,stickRecOn(ch)) ;
}

// trk2als: se graba lo que mueven las palancas con la grabación de
// automatización armada (Y + Start en el instrumento) o mientras se graba en
// vivo un clip de esa pista (Y + Start en la Session)
bool InstrumentView::stickRecOn(int ch) {
	if (Player::GetInstance()->IsAutoRec()) return true ;
	int rch=-1 ;
	return ch>=0 && MidiCapture::RecState(&rch)==2 && rch==ch ;
}

// trk2als: en las demás pantallas (lo llama AppWindow): las palancas se
// graban o se anotan para capturar igual, en la pista de ese instrumento
void InstrumentView::StickTickBackground(void *target,int track) {
	if (track<0 || track>=SONG_CHANNEL_COUNT) target=0 ;
	stickTickFor((SampleInstrument *)target,track,stickRecOn(track)) ;
}

// el instrumento de una pista (o 0)
I_Instrument *InstrumentView::trackInstr(int ch) {
	if (ch<0 || ch>=SONG_CHANNEL_COUNT) return 0 ;
	int id=viewData_->project_->GetTrackInstrument(ch) ;
	return id>=0?viewData_->project_->GetInstrumentBank()->GetInstrument(id):0 ;
}

void InstrumentView::stickTickFor(SampleInstrument *si,int ch,bool rec) {
	Player *player=Player::GetInstance() ;
	// los parámetros que alguna palanca está moviendo ahora (y con qué valor)
	std::vector<FourCC> ids ;
	std::vector<int> vals ;
	std::vector<const SampleInstrument::StickMap *> maps ;
	if (si) {
		const SampleInstrument::StickMap *mp=0 ;
		int n=si->StickMaps(mp) ;
		for (int i=0;i<n;i++) {
			if (!automatable(mp[i].id) || chanchoStick[mp[i].axis]==0) continue ;
			bool dup=false ;
			for (size_t k=0;k<ids.size();k++) if (ids[k]==mp[i].id) dup=true ;
			if (dup) continue ;
			int v ;
			if (InsertFx::IsTrackParam(mp[i].id)) {   // envíos y FX: de la pista
				if (!trackStickNow(si,ch,mp[i].id,v)) continue ;
			} else if (!si->StickMoving(mp[i].id,v)) {
				Variable *var=si->FindVariable(mp[i].id) ;
				if (!var) continue ;
				v=var->GetInt() ;
			}
			ids.push_back(mp[i].id) ;
			vals.push_back(v) ;
			maps.push_back(&mp[i]) ;
		}
	}
	int clip=(ch>=0)?autoClip(ch):-1 ;
	int pos=(clip>=0)?player->ClipTickPos(ch):-1 ;
	// --- grabando
	for (size_t i=stickRec_.size();i-->0;) {
		const StickTake &t=stickRec_[i] ;
		bool still=false ;
		for (size_t k=0;k<ids.size();k++) if (ids[k]==t.id) still=true ;
		bool alive=rec && t.ch==ch && t.clip==clip && pos>=0 && laneIdNow(t.ch)==t.clip ;
		if (!still || !alive) stickRecEnd(i,pos) ;
	}
	if (rec) while (!stickCap_.empty()) stickCapEnd(stickCap_.size()-1) ;   // (grabando, no se anota aparte)
	if (rec && pos>=0) {
		for (size_t k=0;k<ids.size();k++) {
			int at=-1 ;
			for (size_t i=0;i<stickRec_.size();i++) if (stickRec_[i].id==ids[k]) at=int(i) ;
			if (at<0) {
				Clip &c=viewData_->song_->LaneClip(clip) ;
				if (stickRec_.empty()) pushLaneSnap(clip) ;   // un empujón grabado se deshace de una vez
				StickTake t ;
				t.id=ids[k] ; t.ch=ch ; t.clip=clip ; t.last=-1 ;
				AutoLane *l=c.FindLane(ids[k],-1) ;
				t.hadOld=(l!=0 && !l->points.empty()) ;
				if (l) t.old=*l ;
				stickRec_.push_back(t) ;
				at=int(stickRec_.size())-1 ;
			}
			StickTake &t=stickRec_[at] ;
			// lo de recordTouch: desde la última vez hasta donde va el clip se
			// sobrescribe (y al dar la vuelta, desde el inicio del loop)
			MixerService::GetInstance()->Lock() ;
			Clip &c=viewData_->song_->LaneClip(t.clip) ;
			AutoLane &lane=c.GetLane(t.id,-1) ;
			std::vector<AutoPoint> &p=lane.points ;
			int from=t.last<0?pos:t.last+1 ;
			int loopFrom=(c.loopStart>=0?c.loopStart:0)*CLIP_STEPS_PER_PAGE*CLIP_TICKS ;
			bool wrapped=(t.last>=0 && pos<t.last) ;
			for (size_t q=0;q<p.size();) {
				bool gone=wrapped ? (p[q].pos>=from || (p[q].pos>=loopFrom && p[q].pos<=pos))
				                  : (p[q].pos>=from && p[q].pos<=pos) ;
				if (gone) p.erase(p.begin()+q) ;
				else q++ ;
			}
			if (wrapped) p.push_back(AutoPoint(loopFrom,vals[k],false)) ;
			p.push_back(AutoPoint(pos,vals[k],false)) ;
			lane.Sort() ;
			MixerService::GetInstance()->Unlock() ;
			t.last=pos ;
		}
		return ;
	}
	// --- sin grabar: anotar para la captura
	for (size_t i=stickCap_.size();i-->0;) {
		bool still=false ;
		for (size_t k=0;k<ids.size();k++) if (ids[k]==stickCap_[i].id) still=true ;
		bool alive=!rec && stickCap_[i].ch==ch && stickCap_[i].clip==clip && pos>=0 && laneIdNow(ch)==clip ;
		if (!still || !alive) stickCapEnd(i) ;
	}
	if (rec || pos<0) return ;
	for (size_t k=0;k<ids.size();k++) {
		int at=-1 ;
		for (size_t i=0;i<stickCap_.size();i++) if (stickCap_[i].id==ids[k]) at=int(i) ;
		if (at<0) {
			CapSeg s ;
			if (!stickMetaFor(si,*maps[k],s.meta)) continue ;
			s.id=ids[k] ; s.ch=ch ; s.clip=clip ;
			Variable *var=si->FindVariable(ids[k]) ;
			s.base=var?var->GetInt():vals[k] ;   // (sin curva: después de soltar, la caja)
			trackBase(ch,ids[k],s.base) ;        // (de la pista: lo del Mixer)
			s.tEnd=0 ;
			stickCap_.push_back(s) ;
			stickCapLast_.push_back(-1) ;
			at=int(stickCap_.size())-1 ;
		}
		int &last=stickCapLast_[at] ;
		if (last>=0 && pos<last) {   // el clip dio la vuelta: este tramo cierra al final del loop y otro empieza
			Clip &c=viewData_->song_->LaneClip(clip) ;
			int loopFrom=(c.loopStart>=0?c.loopStart:0)*CLIP_STEPS_PER_PAGE*CLIP_TICKS ;
			int loopTo=((c.loopStart>=0 && c.loopEnd>=c.loopStart)?(c.loopEnd+1)*CLIP_STEPS_PER_PAGE:c.Steps())*CLIP_TICKS-1 ;
			if (loopTo>last) last=loopTo ;
			CapSeg keep=stickCap_[at] ;
			int lastV=keep.pts.empty()?vals[k]:keep.pts.back().value ;
			stickCapEnd(at) ;
			keep.pts.clear() ;
			if (pos>loopFrom) keep.pts.push_back(AutoPoint(loopFrom,lastV,false)) ;
			stickCap_.push_back(keep) ;
			stickCapLast_.push_back(loopFrom) ;
			at=int(stickCap_.size())-1 ;
		}
		std::vector<AutoPoint> &p=stickCap_[at].pts ;
		if (!p.empty() && p.back().pos==pos) p.back().value=vals[k] ;
		else if (p.empty() || p.back().value!=vals[k]) p.push_back(AutoPoint(pos,vals[k],false)) ;
		stickCapLast_[at]=pos ;
	}
}

/************************************************************
 trk2als: captura de automatización (R2)
 ************************************************************/

// trk2als: lo que se mueve desde un dibujo (la bandera, el corte, la
// resonancia, la envolvente) también se anota para la captura, igual que lo
// que se mueve en su caja. Hace falta que su caja esté en la página (de ahí
// sale su escala)
void InstrumentView::drawCapture(FourCC id,int before) {
	if (kitMode_ || !current_ || current_->GetType()!=IT_SAMPLE || !automatable(id)) return ;
	Player *player=Player::GetInstance() ;
	if (player->IsAutoRec()) {
		// grabando: se escribe en la curva, como A sostenida en su caja (hasta
		// soltar todo)
		if (touching_ && touchID_!=id) endTouch() ;
		if (!touching_) { preTouchVal_=before ; beginTouchID(id) ; }
		if (touching_) recordTouch() ;
		return ;
	}
	// si el parámetro ya traía curva sonando: lo último que se mueve se lo queda
	{
		int av ;
		if (autoGet(id,av)) player->OverrideAutomation(autoChannel(),id) ;
	}
	if (capping_ && capCur_.id!=id) capEnd() ;
	if (!capping_) {
		int ch=autoChannel() ;
		int clip=autoClip(ch) ;
		if (clip<0 || Player::GetInstance()->ClipTickPos(ch)<0) return ;
		CurveMeta cm ;
		if (!metaFor(id,cm)) return ;
		capCur_.id=id ;
		capCur_.ch=ch ;
		capCur_.clip=clip ;
		capCur_.base=before ;
		capCur_.meta=cm ;
		capCur_.pts.clear() ;
		capLast_=-1 ;
		capping_=true ;
	}
	capTick() ;
}

void InstrumentView::capBegin() {
	// (también en el kit: su filtro, volumen, afinación y pan; lo de cada pad no se automatiza)
	if (!current_ || current_->GetType()!=IT_SAMPLE) return ;
	FourCC id=focusID(*this) ;
	if (!automatable(id)) return ;
	int ch=autoChannel() ;
	int clip=autoClip(ch) ;
	if (clip<0 || Player::GetInstance()->ClipTickPos(ch)<0) return ;
	capCur_.id=id ;
	capCur_.ch=ch ;
	capCur_.clip=clip ;
	capCur_.base=preTouchVal_ ;   // lo de antes de tocar (si no había curva)
	curveMeta((UIIntVarField *)GetFocus(),capCur_.meta) ;   // focusID ya dijo que es un campo
	capCur_.pts.clear() ;
	capLast_=-1 ;
	capping_=true ;
}

void InstrumentView::capTick() {
	if (!capping_) return ;
	Player *player=Player::GetInstance() ;
	int pos=player->ClipTickPos(capCur_.ch) ;
	if (pos<0 || laneIdNow(capCur_.ch)!=capCur_.clip || player->IsAutoRec() ||
	    !current_ || current_->GetType()!=IT_SAMPLE) {
		capEnd() ;
		return ;
	}
	Variable *v=autoVar(capCur_.id) ;
	if (!v) { capEnd() ; return ; }
	if (capLast_>=0 && pos<capLast_) {   // el clip dio la vuelta: otro tramo
		// el de antes cubre hasta el final del loop y el nuevo empieza en su
		// inicio (sin huecos que vuelvan a lo de antes)
		Clip &c=viewData_->song_->LaneClip(capCur_.clip) ;
		int loopFrom=(c.loopStart>=0?c.loopStart:0)*CLIP_STEPS_PER_PAGE*CLIP_TICKS ;
		int loopTo=((c.loopStart>=0 && c.loopEnd>=c.loopStart)?(c.loopEnd+1)*CLIP_STEPS_PER_PAGE:c.Steps())*CLIP_TICKS-1 ;
		if (loopTo>capLast_) capLast_=loopTo ;
		CapSeg keep=capCur_ ;
		int lastV=capCur_.pts.empty()?v->GetInt():capCur_.pts.back().value ;
		capEnd() ;
		capCur_=keep ;
		capCur_.pts.clear() ;
		if (pos>loopFrom) capCur_.pts.push_back(AutoPoint(loopFrom,lastV,false)) ;
		capLast_=loopFrom ;
		capping_=true ;
	}
	int value=v->GetInt() ;
	std::vector<AutoPoint> &p=capCur_.pts ;
	if (!p.empty() && p.back().pos==pos) p.back().value=value ;
	else if (p.empty() || p.back().value!=value) p.push_back(AutoPoint(pos,value,false)) ;
	capLast_=pos ;
}

void InstrumentView::capEnd() {
	if (!capping_) return ;
	capping_=false ;
	if (capCur_.pts.empty()) return ;
	// el tramo llega hasta donde se soltó (aunque el valor no cambiara)
	if (capLast_>capCur_.pts.back().pos)
		capCur_.pts.push_back(AutoPoint(capLast_,capCur_.pts.back().value,false)) ;
	capCur_.tEnd=System::GetInstance()->GetClock() ;
	capSegs_.push_back(capCur_) ;
	if (capSegs_.size()>64) capSegs_.erase(capSegs_.begin()) ;
}

// un tramo en su lugar: antes y después la curva sigue como estaba (o, si no
// había, con el valor de antes de tocar)
void InstrumentView::capWrite(const CapSeg &s) {
	Clip &c=viewData_->song_->LaneClip(s.clip) ;
	if (c.IsEmpty() || s.pts.empty()) return ;
	int total=c.Steps()*CLIP_TICKS ;
	int from=s.pts.front().pos, to=s.pts.back().pos ;
	if (from>=total) return ;
	if (to>=total) to=total-1 ;
	AutoLane *ol=c.FindLane(s.id,-1) ;
	bool had=ol && !ol->points.empty() ;
	AutoLane old ;
	if (had) old=*ol ;
	AutoLane &lane=c.GetLane(s.id,-1) ;
	std::vector<AutoPoint> &p=lane.points ;
	for (size_t k=0;k<p.size();) {
		if (p[k].pos>=from && p[k].pos<=to) p.erase(p.begin()+k) ;
		else k++ ;
	}
	bool atBefore=false, atAfter=false ;
	for (size_t k=0;k<p.size();k++) {
		if (p[k].pos==from-1) atBefore=true ;
		if (p[k].pos==to+1) atAfter=true ;
	}
	if (from>0 && !atBefore) {
		int v=s.base ;
		if (had) old.ValueAt(from-1,v) ;
		p.push_back(AutoPoint(from-1,v,false)) ;
	}
	for (size_t k=0;k<s.pts.size() && s.pts[k].pos<=to;k++) p.push_back(s.pts[k]) ;
	if (to+1<total && !atAfter) {
		int v=s.base ;
		bool ramp=false ;
		if (had) {
			old.ValueAt(to+1,v) ;
			// si ahí iba en rampa, sigue en rampa hacia el siguiente nodo
			for (size_t k=0;k<old.points.size() && old.points[k].pos<=to+1;k++)
				ramp=old.points[k].ramp && old.points[k].pos<to+1 ;
		}
		p.push_back(AutoPoint(to+1,v,ramp)) ;
	}
	lane.Sort() ;
	std::vector<AutoPoint> out ;
	for (size_t k=0;k<p.size();k++) {
		const AutoPoint &a=p[k] ;
		if (!out.empty() && !out.back().ramp && !out.back().inv && !a.ramp && !a.inv && out.back().value==a.value) continue ;
		out.push_back(a) ;
	}
	p=out ;
}

unsigned long InstrumentView::LastCaptureMove() {
	unsigned long newest=(capping_ || !stickCap_.empty())?System::GetInstance()->GetClock():0 ;
	for (size_t i=0;i<capSegs_.size();i++) if (capSegs_[i].tEnd>newest) newest=capSegs_[i].tEnd ;
	return newest ;
}

const char *InstrumentView::CaptureAutomation(int track) {
	if (capping_) capEnd() ;
	while (!stickCap_.empty()) stickCapEnd(stickCap_.size()-1) ;   // (lo de las palancas, también)
	// la pista donde moviste algo por última vez (no importa dónde estés
	// ahora); solo esa. Sin nada anotado, R2 no hace nada (ni avisa)
	// (... salvo que la pista no tenga clip: ahí no hay dónde capturar)
	if (capSegs_.empty()) return (autoClip(track>=0?track:viewData_->songX_)<0)?"sin clip":"nada que capturar" ;
	track=capSegs_[0].ch ;
	unsigned long newest=capSegs_[0].tEnd ;
	for (size_t i=1;i<capSegs_.size();i++)
		if (capSegs_[i].tEnd>=newest) { newest=capSegs_[i].tEnd ; track=capSegs_[i].ch ; }
	// solo la última vuelta de cada parámetro en cada clip (como Live): lo
	// que se movió antes de eso se olvida
	int tempo=viewData_->project_->GetTempo() ;
	if (tempo<20) tempo=120 ;
	std::vector<bool> keep(capSegs_.size(),true) ;
	for (size_t i=0;i<capSegs_.size();i++) {
		const CapSeg &s=capSegs_[i] ;
		Clip &c=viewData_->song_->LaneClip(s.clip) ;
		int steps=(c.loopStart>=0 && c.loopEnd>=c.loopStart) ? (c.loopEnd-c.loopStart+1)*CLIP_STEPS_PER_PAGE : c.Steps() ;
		unsigned long loopMs=(unsigned long)(steps*15000L/tempo) ;
		unsigned long last=s.tEnd ;
		for (size_t j=i+1;j<capSegs_.size();j++)
			if (capSegs_[j].id==s.id && capSegs_[j].clip==s.clip && capSegs_[j].tEnd>last) last=capSegs_[j].tEnd ;
		if (last-s.tEnd>loopMs || s.ch!=track) keep[i]=false ;
	}
	std::vector<int> snapped ;
	for (size_t i=0;i<capSegs_.size();i++) {
		if (!keep[i]) continue ;
		int clip=capSegs_[i].clip ;
		bool done=false ;
		for (size_t k=0;k<snapped.size();k++) if (snapped[k]==clip) done=true ;
		if (!done) { pushLaneSnap(clip) ; snapped.push_back(clip) ; }   // Select + L lo quita
	}
	MixerService::GetInstance()->Lock() ;
	for (size_t i=0;i<capSegs_.size();i++) {
		if (!keep[i]) continue ;
		capWrite(capSegs_[i]) ;
		Player::GetInstance()->ReleaseOverride(capSegs_[i].ch,capSegs_[i].id) ;
	}
	MixerService::GetInstance()->Unlock() ;
	// lo último capturado es la curva que muestra Select en el clip
	{
		int last=-1 ;
		for (size_t i=0;i<capSegs_.size();i++)
			if (keep[i] && (last<0 || capSegs_[i].tEnd>=capSegs_[last].tEnd)) last=int(i) ;
		if (last>=0) {   // gana siempre lo último que se movió
			applyCurveMeta(capSegs_[last].meta) ;
			viewData_->curveLastID_=capSegs_[last].id ;
			if (viewData_->curveID_) viewData_->curveID_=capSegs_[last].id ;   // si el clip ya muestra una curva, pasa a esta
		}
	}
	for (size_t i=0;i<capSegs_.size();)   // lo de esta pista ya se usó (o era viejo)
		if (capSegs_[i].ch==track) capSegs_.erase(capSegs_.begin()+i) ;
		else i++ ;
	isDirty_=true ;
	return "automatización capturada" ;
}

// B + A + clic de una palanca: las curvas de todo lo que mueve esa palanca
// (sus dos ejes), en el clip donde estás; se deshace de una vez
void InstrumentView::deleteStickLanes(int p) {
	if (!current_ || current_->GetType()!=IT_SAMPLE) return ;
	SampleInstrument *si=(SampleInstrument *)current_ ;
	int clip=autoClip(autoChannel()) ;
	if (clip<0) { View::SetNotification("no hay clip") ; isDirty_=true ; return ; }
	Clip &c=viewData_->song_->LaneClip(clip) ;
	const SampleInstrument::StickMap *mp=0 ;
	int n=si->StickMaps(mp) ;
	std::vector<FourCC> ids ;
	for (int i=0;i<n;i++) {
		if (mp[i].axis/2!=p || !c.FindLane(mp[i].id,-1)) continue ;
		bool dup=false ;
		for (size_t k=0;k<ids.size();k++) if (ids[k]==mp[i].id) dup=true ;
		if (!dup) ids.push_back(mp[i].id) ;
	}
	if (ids.empty()) {
		View::SetNotification(p?"palanca derecha: no hay curvas que borrar":"palanca izquierda: no hay curvas que borrar") ;
		isDirty_=true ;
		return ;
	}
	if (touching_) endTouch() ;
	for (size_t i=stickRec_.size();i-->0;)   // (lo que se estuviera grabando de esos)
		for (size_t k=0;k<ids.size();k++) if (stickRec_[i].id==ids[k]) { stickRec_.erase(stickRec_.begin()+i) ; break ; }
	pushLaneSnap(clip) ;   // Select + L las regresa
	MixerService::GetInstance()->Lock() ;
	for (size_t k=0;k<ids.size();k++) c.RemoveLane(ids[k],-1) ;
	MixerService::GetInstance()->Unlock() ;
	char m[64] ;
	snprintf(m,sizeof(m),"palanca %s: %d curva%s borrada%s",p?"derecha":"izquierda",int(ids.size()),ids.size()==1?"":"s",ids.size()==1?"":"s") ;
	View::SetNotification(m) ;
	isDirty_=true ;
}

bool InstrumentView::deleteLane() { return deleteLaneID(focusID(*this)) ; }

// en un dibujo: la caja iluminada (no es el foco de siempre)
FourCC InstrumentView::drawBoxID() {
	if (!drawEditing()) return 0 ;
	if (fadeEdit_) return fadeSel_?SIP_S_FOUT:SIP_S_FIN ;
	if (envEdit_) return envID(envSel_) ;
	if (filtEdit_) return filtBox_ ;
	if (synthEdit_) return synthBox_ ;
	if (outEdit_) return outBox_ ;
	return 0 ;
}

bool InstrumentView::deleteLaneID(FourCC id) {
	if (!automatable(id)) return false ;
	int clip=autoClip(autoChannel()) ;
	if (clip<0) return false ;
	Clip &c=viewData_->song_->LaneClip(clip) ;
	AutoLane *l=c.FindLane(id,-1) ;
	if (!l) return false ;
	if (touching_) endTouch() ;
	pushLaneSnap(clip) ;
	laneUndoLane_=*l ;
	laneUndoClip_=clip ;
	laneUndo_=true ;
	laneUndoTime_=System::GetInstance()->GetClock() ;
	MixerService::GetInstance()->Lock() ;
	c.RemoveLane(id,-1) ;
	MixerService::GetInstance()->Unlock() ;
	View::SetNotification("automatización borrada") ;   // Select + L la regresa, como todo
	isDirty_=true ;
	return true ;
}

void InstrumentView::pushLaneSnap(int clip) {
	if (clip<0) return ;
	LaneSnap s ;
	s.clip=clip ;
	s.lanes=viewData_->song_->LaneClip(clip).lanes ;
	s.var=0 ;
	s.value=0 ;
	s.instr=current_ ;
	s.seq=++undoSeq_ ;
	s.fxSlot=-1 ;
	autoUndo_.push_back(s) ;
	// (el deshacer global; si este paso se junta con otro, su número cambia y el
	// global lo salta: ver HasUndoSeq)
	viewData_->UndoDid(ViewData::U_INSTR,s.seq,viewData_->currentInstrument_) ;
	if (autoUndo_.size()>48) autoUndo_.erase(autoUndo_.begin()) ;
	autoRedo_.clear() ;
}

InstrumentView::WaveSnap InstrumentView::waveNow() {
	SampleInstrument *si=(SampleInstrument *)current_ ;
	WaveSnap w ;
	w.s=si->GetSimpler(SIP_S_START) ; w.sf=si->GetSimpler(SIP_S_STARTF) ;
	w.e=si->GetSimpler(SIP_S_END) ; w.ef=si->GetSimpler(SIP_S_ENDF) ;
	w.fi=si->GetSimpler(SIP_S_FIN) ; w.fo=si->GetSimpler(SIP_S_FOUT) ;
	w.ak=si->GetSimpler(SIP_S_ATK) ; w.dc=si->GetSimpler(SIP_S_DEC) ;
	w.su=si->GetSimpler(SIP_S_SUS) ; w.rl=si->GetSimpler(SIP_S_REL) ;
	w.marks=si->GetMarks() ;
	return w ;
}

// la foto de antes de un gesto en la onda (una por gesto)
void InstrumentView::wavePush() {
	if (waveGesture_ || !current_ || current_->GetType()!=IT_SAMPLE) return ;
	waveGesture_=true ;
	WaveSnap w=waveNow() ;
	if (!waveUndo_.empty() && waveUndo_.back()==w) return ;
	waveUndo_.push_back(w) ;
	viewData_->UndoDid(ViewData::U_WAVE,0,viewData_->currentInstrument_) ;   // trk2als: (el deshacer global)
	if (waveUndo_.size()>48) waveUndo_.erase(waveUndo_.begin()) ;
	waveRedo_.clear() ;
}

bool InstrumentView::Undo(bool redo) {
	return undoLocal(0,redo) ;
}

// trk2als: ¿algún paso del instrumento (parámetro, curva o sonido) tiene ese número?
bool InstrumentView::HasUndoSeq(int seq,bool redo) {
	std::vector<ParamSnap> &pf=redo?paramRedo_:paramUndo_ ;
	std::vector<LaneSnap> &lf=redo?autoRedo_:autoUndo_ ;
	std::vector<SoundSnap> &sf=redo?soundRedo_:soundUndo_ ;
	for (size_t i=0;i<pf.size();i++) if (pf[i].seq==seq) return true ;
	for (size_t i=0;i<lf.size();i++) if (lf[i].seq==seq) return true ;
	for (size_t i=0;i<sf.size();i++) if (sf[i].seq==seq) return true ;
	return false ;
}

// trk2als: el deshacer global llega aquí desde cualquier pantalla: con el
// instrumento de ese paso puesto un momento (y luego el que estaba)
bool InstrumentView::UndoGlobal(int owner,int instr,int seq,bool redo) {
	if (owner==ViewData::U_INSTR && !HasUndoSeq(seq,redo)) return false ;   // (se juntó con otro paso)
	int prev=viewData_->currentInstrument_ ;
	bool sw=instr>=0 && instr!=prev ;
	if (sw) { viewData_->currentInstrument_=instr ; onInstrumentChange() ; }
	undoLocal(owner==ViewData::U_KIT?1:owner==ViewData::U_WAVE?2:3,redo) ;
	if (sw) { viewData_->currentInstrument_=prev ; onInstrumentChange() ; }
	return true ;
}

// which: 0 según dónde se está (kit, onda o lo demás); 1 el kit; 2 la onda; 3 lo demás
bool InstrumentView::undoLocal(int which,bool redo) {
	selTap_=false ;   // Select + L / R no es un toque de Select: no cambia cajas <-> dibujo
	if (which==1 || (which==0 && kitMode_)) { kitUndo(!redo) ; return true ; }   // en un kit: los pads
	if ((which==2 || (which==0 && waveEdit_)) && current_ && current_->GetType()==IT_SAMPLE) {   // en la onda: inicio, fin y marcas
		std::vector<WaveSnap> &from=redo?waveRedo_:waveUndo_ ;
		std::vector<WaveSnap> &to=redo?waveUndo_:waveRedo_ ;
		WaveSnap now=waveNow() ;
		while (!from.empty() && from.back()==now) from.pop_back() ;   // fotos sin cambio
		if (from.empty()) {
			View::SetNotification(redo?"nada que rehacer":"nada que deshacer") ;
			return true ;
		}
		WaveSnap w=from.back() ;
		from.pop_back() ;
		to.push_back(now) ;
		SampleInstrument *si=(SampleInstrument *)current_ ;
		si->FindVariable(SIP_S_START)->SetInt(w.s) ; si->FindVariable(SIP_S_STARTF)->SetInt(w.sf) ;
		si->FindVariable(SIP_S_END)->SetInt(w.e) ; si->FindVariable(SIP_S_ENDF)->SetInt(w.ef) ;
		si->FindVariable(SIP_S_FIN)->SetInt(w.fi) ; si->FindVariable(SIP_S_FOUT)->SetInt(w.fo) ;
		si->FindVariable(SIP_S_ATK)->SetInt(w.ak) ; si->FindVariable(SIP_S_DEC)->SetInt(w.dc) ;
		si->FindVariable(SIP_S_SUS)->SetInt(w.su) ; si->FindVariable(SIP_S_REL)->SetInt(w.rl) ;
		si->SetMarks(w.marks) ;
		waveSel_=0 ; waveFlag_=0 ; waveAPut_=false ;
		if (!canMark()) markVar_.SetInt(si->RegionPoint(waveStop_!=3)) ;   // sin cursor libre: en su parada
		View::SetNotification(redo?"rehecho":"deshecho") ;
		isDirty_=true ;
		return true ;
	}
	// trk2als: ¿lo último fue un parámetro o una automatización?
	{
		gesturePending_=false ;   // (deshacer no es un gesto que se deshaga)
		std::vector<ParamSnap> &pf=redo?paramRedo_:paramUndo_ ;
		while (!pf.empty() && pf.back().instr!=current_) pf.pop_back() ;   // (de otro instrumento: ya no)
		std::vector<LaneSnap> &lf=redo?autoRedo_:autoUndo_ ;
		int ps=pf.empty()?-1:pf.back().seq, ls=lf.empty()?-1:lf.back().seq ;
		// (la racha de sonidos parecidos también es un paso)
		std::vector<SoundSnap> &sf=redo?soundRedo_:soundUndo_ ;
		while (!sf.empty() && sf.back().instr!=current_) sf.pop_back() ;
		int ss=sf.empty()?-1:sf.back().seq ;
		if (ss>=0 && (ps<0 || (redo?ss<ps:ss>ps)) && (ls<0 || (redo?ss<ls:ss>ls))) return soundUndoStep(redo) ;
		bool param=ps>=0 && (ls<0 || (redo?ps<ls:ps>ls)) ;
		if (param) return paramUndoStep(redo) ;
	}
	std::vector<LaneSnap> &from=redo?autoRedo_:autoUndo_ ;
	std::vector<LaneSnap> &to=redo?autoUndo_:autoRedo_ ;
	if (touching_) endTouch() ;
	if (from.empty()) {
		View::SetNotification(redo?"nada que rehacer":"nada que deshacer") ;
		return true ;
	}
	bool fxBack=false ;
	std::vector<LaneSnap> group ;   // (los de un mismo paso: cambiar el TIPO borra en varios clips)
	do {
	LaneSnap s=from.back() ;
	from.pop_back() ;
	Clip &c=viewData_->song_->LaneClip(s.clip) ;
	LaneSnap now ;
	now.clip=s.clip ;
	now.lanes=c.lanes ;
	now.var=s.var ;
	now.value=0 ;
	now.instr=s.instr ;
	now.seq=s.seq ;
	now.fxSlot=s.fxSlot ;
	Variable *v=(s.var && s.instr && s.instr==current_) ? autoVar(s.var) : 0 ;
	if (v) now.value=v->GetInt() ;
	Mixer *mx=Mixer::GetInstance() ;
	int fc=fxChain() ;
	if (s.fxSlot>=0) {   // el TIPO del efecto y sus perillas, como estaban
		now.value=mx->GetFxType(fc,s.fxSlot) ;
		for (int k=0;k<6;k++) now.fxPar[k]=(short)mx->GetFxPar(fc,s.fxSlot,k) ;
	}
	group.push_back(now) ;
	MixerService::GetInstance()->Lock() ;   // el audio lee las lanes
	c.lanes=s.lanes ;
	if (s.fxSlot>=0) {
		mx->SetFxType(fc,s.fxSlot,s.value) ;
		for (int k=0;k<6;k++) mx->SetFxPar(fc,s.fxSlot,k,s.fxPar[k]) ;
		fxBack=true ;
	} else if (v) autoSetVal(s.var,s.value) ;
	MixerService::GetInstance()->Unlock() ;
	if (!s.seq || from.empty() || from.back().seq!=s.seq) break ;
	} while (true) ;
	for (size_t k=group.size();k>0;k--) to.push_back(group[k-1]) ;
	if (fxBack && fxMode_) onInstrumentChange() ;   // las cajas del tipo que volvió
	laneUndo_=false ;
	View::SetNotification(redo?"automatización: rehecho":"automatización: deshecho") ;
	isDirty_=true ;
	return true ;
}

bool InstrumentView::undoLane() {
	if (!laneUndo_) return false ;
	laneUndo_=false ;
	if (System::GetInstance()->GetClock()-laneUndoTime_>5000) return false ;
	Clip &c=viewData_->song_->LaneClip(laneUndoClip_) ;
	if (c.IsEmpty()) return false ;
	MixerService::GetInstance()->Lock() ;
	c.RemoveLane(laneUndoLane_.target,laneUndoLane_.pad) ;
	c.lanes.push_back(laneUndoLane_) ;
	MixerService::GetInstance()->Unlock() ;
	View::SetNotification("automatización recuperada") ;
	isDirty_=true ;
	return true ;
}

// un puntito arriba, a la derecha del valor de cada parámetro automatizado
// en el clip; y "REC" mientras se graba
void InstrumentView::drawAutoMarks() {
	if (!SupportsShapes()) return ;
	GUIColor hi=ColorOf(CD_HILITE2) ;
	int rs=Player::GetInstance()->AutoRecState() ;
	if (tapPending_>=0) rs=0 ;   // precuenta para rebanar: no graba
	if (rs==2 || (rs==1 && recShown_==1)) {   // esperando: parpadea
		FillRect(640-64,2,58,16,GUIColor(0xD0,0x30,0x30),6) ;
		DrawText(640-56,4,"REC",GUIColor(0xFF,0xFF,0xFF),0) ;
	} else if (rs==1) {
		FrameRect(640-64,2,58,16,GUIColor(0xD0,0x30,0x30),6,2) ;
		DrawText(640-56,4,"REC",GUIColor(0xD0,0x30,0x30),0) ;
	}
	if (gridMode_ && current_ && current_->GetType()==IT_SAMPLE && chanchoStickTarget==(void *)(SampleInstrument *)current_) {
		// trk2als: lo que mueve una palanca: un cuadrito donde va el punto de la automatización
		SampleInstrument *si=(SampleInstrument *)current_ ;
		IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
		for (it->Begin();!it->IsDone();it->Next()) {
			UIField &f=it->CurrentItem() ;
			if (f.IsStatic()) continue ;
			int sv ;
			if (!si->StickMoving(((UIIntVarField &)f).GetVariableID(),sv)) continue ;
			if (shownRow()>=0 && gridSlot(f)/4!=shownRow()) continue ;
			int bx,by,bw,bh ;
			gridBox(gridSlot(f),bx,by,bw,bh) ;
			FillRect(bx+bw-19,by+9,10,10,hi) ;   // (el cuadrito: el mismo que en los recuadros de las palancas)
		}
	}
	int clip=autoClip(autoChannel()) ;
	if (clip<0) return ;
	Clip &c=viewData_->song_->LaneClip(clip) ;
	if (c.lanes.empty()) return ;
	IteratorPtr<UIField> it(T_SimpleList<UIField>::GetIterator()) ;
	for (it->Begin();!it->IsDone();it->Next()) {
		UIField &f=it->CurrentItem() ;
		if (f.IsStatic()) continue ;
		UIIntVarField &vf=(UIIntVarField &)f ;
		if (!c.FindLane(vf.GetVariableID(),-1)) continue ;
		if (gridMode_) {
			int bx,by,bw,bh ;
			if (shownRow()>=0 && gridSlot(f)/4!=shownRow()) continue ;
			gridBox(gridSlot(f),bx,by,bw,bh) ;
			FillRect(bx+bw-18,by+10,8,8,hi,4) ;
			continue ;
		}
		// a la derecha del valor, arriba (como superíndice)
		GUIPoint p=f.GetPosition() ;
		FillRect((p._x+vf.GetDrawnLength())*16+3,p._y*16-1,6,6,hi,3) ;
	}
}

void InstrumentView::LaunchNotify(const char *msg) { View::SetNotification(msg) ; isDirty_=true ; }
