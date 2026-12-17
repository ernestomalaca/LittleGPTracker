#include "MidiMap.h"
#include "Application/Model/Config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

struct Entry {
	int type ;   // 0 nada, 1 CC, 2 nota
	int ch, num ;
	int mode ;   // perillas: 0 absoluta, 1 relativa (64 +/-), 2 relativa (1 / 127)
	int last ;   // el último valor (botones: para disparar solo al apretar; perilla absoluta: el anterior)
} ;

Entry map_[MidiMap::COUNT] ;
int learning_=-1 ;
bool loaded_=false ;

void save() {
	std::string s ;
	char b[32] ;
	for (int a=0;a<MidiMap::COUNT;a++) {
		snprintf(b,sizeof(b),"%d,%d,%d,%d;",map_[a].type,map_[a].ch,map_[a].num,map_[a].mode) ;
		s+=b ;
	}
	Config::GetInstance()->SetPersistent("MIDIMAP",s.c_str()) ;
}

}

void MidiMap::Load() {
	loaded_=true ;
	for (int a=0;a<COUNT;a++) { map_[a].type=0 ; map_[a].ch=map_[a].num=map_[a].mode=0 ; map_[a].last=-1 ; }
	const char *v=Config::GetInstance()->GetValue("MIDIMAP") ;
	if (!v) return ;
	// trk2als: el de antes (12 acciones) se pasa a las nuevas: grabar, detener,
	// tocar, capturar y los 4 pads; lo demás (pistas, escenas, lanzar,
	// metrónomo) ya no existe
	int entries=0 ;
	for (const char *c=v;*c;c++) if (*c==';') entries++ ;
	static const int from12[12]={REC,STOP,START,CAPTURE,-1,-1,-1,PAD0,PAD1,PAD2,PAD3,-1} ;
	bool old=entries==12 ;
	const char *p=v ;
	for (int i=0;i<(old?12:COUNT) && *p;i++) {
		int a=old?from12[i]:i ;
		int t,c,n,m ;
		if (a>=0 && sscanf(p,"%d,%d,%d,%d",&t,&c,&n,&m)==4 && t>=0 && t<=2) {
			map_[a].type=t ; map_[a].ch=c&15 ; map_[a].num=n&127 ; map_[a].mode=m ;
		}
		const char *q=strchr(p,';') ;
		if (!q) break ;
		p=q+1 ;
	}
	if (old) save() ;
}

int MidiMap::Order(int row) { return (row>=0 && row<COUNT) ? row : 0 ; }
int MidiMap::RowOf(int action) { return (action>=0 && action<COUNT) ? action : 0 ; }

const char *MidiMap::Name(int a) {
	static const char *n[COUNT]={"Start","Stop","Record","Captura","Limpiar cap.","Quantize","Undo","Redo",
	                             "Pad 1 X","Pad 1 Y","Pad 2 X","Pad 2 Y","Volumen","Envío 1","Envío 2","FX 1"} ;
	return (a>=0 && a<COUNT) ? n[a] : "" ;
}

std::string MidiMap::Describe(int a) {
	if (!loaded_) Load() ;
	if (a<0 || a>=COUNT || !map_[a].type) return "" ;
	char b[24] ;
	if (map_[a].type==1) snprintf(b,sizeof(b),"CC %d",map_[a].num) ;
	else snprintf(b,sizeof(b),"nota %d",map_[a].num) ;
	return b ;
}

int MidiMap::Count() {
	if (!loaded_) Load() ;
	int n=0 ;
	for (int a=0;a<COUNT;a++) if (map_[a].type) n++ ;
	return n ;
}

void MidiMap::Clear(int a) {
	if (!loaded_) Load() ;
	if (a<0 || a>=COUNT) return ;
	map_[a].type=0 ;
	save() ;
}

void MidiMap::Learn(int a) { learning_=(a>=0 && a<COUNT) ? a : -1 ; }
int MidiMap::Learning() { return learning_ ; }

int MidiMap::Handle(unsigned char status,unsigned char d1,unsigned char d2,int &action,int &value) {
	if (!loaded_) Load() ;
	unsigned char hi=status&0xF0 ;
	int ch=status&0x0F ;
	int type=hi==0xB0 ? 1 : ((hi==0x90 || hi==0x80) ? 2 : 0) ;
	if (!type) return 0 ;
	bool on=hi==0x90 && d2>0 ;
	if (learning_>=0) {
		if (type==2 && !on) return 0 ;   // (soltar una tecla no enseña nada)
		int a=learning_ ;
		learning_=-1 ;
		for (int k=0;k<COUNT;k++)   // un control, una acción
			if (map_[k].type==type && map_[k].ch==ch && map_[k].num==d1) map_[k].type=0 ;
		map_[a].type=type ; map_[a].ch=ch ; map_[a].num=d1 ;
		map_[a].mode=0 ;
		if (type==1 && IsKnob(a)) {   // ¿cómo manda la perilla? (por el primer valor)
			if (d2>=56 && d2<=72) map_[a].mode=1 ;
			else if (d2<=8 || d2>=120) map_[a].mode=2 ;
		}
		map_[a].last=type==1 ? d2 : -1 ;
		save() ;
		action=a ;
		return 3 ;
	}
	for (int a=0;a<COUNT;a++) {
		Entry &e=map_[a] ;
		if (e.type!=type || e.ch!=ch || e.num!=d1) continue ;
		action=a ;
		if (IsFader(a)) {
			if (type==2) return 1 ;
			value=d2 ;
			return 2 ;
		}
		if (IsKnob(a) && type==1) {
			int d=0 ;
			if (e.mode==1) d=d2>64 ? 1 : (d2<64 ? -1 : 0) ;
			else if (e.mode==2) d=(d2>0 && d2<64) ? 1 : (d2>=64 ? -1 : 0) ;
			else { if (e.last>=0) d=d2>e.last ? 1 : (d2<e.last ? -1 : 0) ; e.last=d2 ; }
			if (!d) return 1 ;
			value=d ;
			return 2 ;
		}
		// un botón: al apretar (nota con velocity, o CC que sube de 0)
		if (type==2) { if (!on) return 1 ; value=1 ; return 2 ; }
		int was=e.last ;
		e.last=d2 ;
		if (d2>0 && (was<=0 || d2==was)) { value=1 ; return 2 ; }   // (y los que solo mandan 127)
		return 1 ;
	}
	return 0 ;
}
