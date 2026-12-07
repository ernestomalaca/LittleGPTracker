#include "MidiCapture.h"
#include "ViewData.h"
#include "Application/Model/Project.h"
#include "Application/Model/Song.h"
#include "Application/Model/Clip.h"
#include "Application/Player/Player.h"
#include "Application/Mixer/MixerService.h"
#include "Application/Model/Config.h"
#include "System/System/System.h"
#include <vector>
#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

struct Ev {
	unsigned long ms ;
	int ch, pitch, vel ;   // vel 0 = se soltó
	bool running ;
	double song ;          // paso de la canción (si sonaba)
	int clip ;             // el clip MIDI que tocaba la pista (o -1)
	double clipStep ;      // en qué paso de ese clip
	unsigned long seq ;    // el número de la nota (para grabar: cuáles ya se vieron)
} ;

std::vector<Ev> evs ;
unsigned long evSeq=0 ;
unsigned long capturedUpTo=0 ;   // lo anterior ya se capturó
char msg[96] ;

// una nota ya armada (con su largo)
struct Hit {
	unsigned long ms, offMs ;
	int pitch, vel ;
	bool running ;
	double song, offSong ;
	int clip ;
	double clipStep ;
} ;

bool byMs(const Hit &a,const Hit &b) { return a.ms<b.ms ; }

void hitsOf(int ch,std::vector<Hit> &out) {
	out.clear() ;
	unsigned long now=System::GetInstance()->GetClock() ;
	for (size_t i=0;i<evs.size();i++) {
		const Ev &e=evs[i] ;
		if (e.ch!=ch || e.vel==0 || e.ms<=capturedUpTo) continue ;
		Hit h ;
		h.ms=e.ms ; h.pitch=e.pitch ; h.vel=e.vel ; h.running=e.running ;
		h.song=e.song ; h.clip=e.clip ; h.clipStep=e.clipStep ;
		h.offMs=now ; h.offSong=-1 ;
		for (size_t j=i+1;j<evs.size();j++) {   // cuándo se soltó
			const Ev &o=evs[j] ;
			if (o.ch!=ch || o.pitch!=e.pitch) continue ;
			h.offMs=o.ms ;
			h.offSong=o.song ;
			break ;
		}
		out.push_back(h) ;
	}
	std::stable_sort(out.begin(),out.end(),byMs) ;
}

// el tempo de lo que tocaste sin nada sonando: el que pone más golpes en la
// rejilla de corcheas y deja la frase de 1, 2, 4, 8 o 16 compases justos
// (cerca del tempo del proyecto si dudas). 0 = no se pudo
double guessTempo(const std::vector<double> &t,double lastEnd,int projTempo,double &quality) {
	quality=1 ;
	if (t.size()<4) return 0 ;
	double bestT=0, best=1e9 ;
	for (double T=75.0;T<=165.0;T+=0.25) {
		double eighth=30.0/T, bar=240.0/T ;
		double err=0 ;
		for (size_t i=1;i<t.size();i++) {
			double x=t[i]/eighth, d=x-floor(x+0.5) ;
			err+=d*d ;
		}
		err/=double(t.size()-1) ;   // 0 (todo en la rejilla) .. 0.083 (al azar)
		double bars=(lastEnd+eighth*0.5)/bar ;
		double p=1 ;
		while (p<bars-0.02 && p<16) p*=2 ;
		double fill=bars/p ;   // la frase llena sus compases
		if (fill>1) fill=1 ;
		double score=err+0.03*(1-fill)+0.01*fabs(log(T/projTempo)/log(2.0)) ;
		if (score<best) { best=score ; bestT=T ; quality=err ; }
	}
	return bestT ;
}

void addNote(Clip &c,int step,int tick,int len,int pitch,int vel,int cut=0) {
	int total=c.Steps() ;
	if (step<0 || step>=total) return ;
	if (len<1) len=1 ;
	if (step+len>total) { len=total-step ; cut=0 ; }
	for (size_t k=0;k<c.notes.size();k++)   // la misma (paso y altura): gana la nueva
		if (c.notes[k].start==step && c.notes[k].pitch==pitch) { c.notes.erase(c.notes.begin()+k) ; break ; }
	ClipNote n ;
	n.start=step ; n.tick=tick ; n.len=len ; n.pitch=pitch ; n.vel=vel<1?1:(vel>127?127:vel) ;
	n.cut=cut<0?0:(cut>23?23:cut) ;
	size_t at=0 ;
	while (at<c.notes.size() && c.notes[at].start<=step) at++ ;
	c.notes.insert(c.notes.begin()+at,n) ;
}

// paso + nudge (1/24) de una posición con fracción
void splitPos(double pos,int &step,int &tick) {
	if (pos<0) pos=0 ;
	step=int(floor(pos)) ;
	tick=int(floor((pos-step)*CLIP_TICKS+0.5)) ;
	if (tick>=CLIP_TICKS) { step++ ; tick=0 ; }
}

// lo que caería encima del clip 'id' (sonando): la última vuelta de su loop,
// contada desde el último golpe en ese clip
void overdubNotes(Clip &c,const std::vector<Hit> &hits,int id,int tempo,std::vector<ClipNote> &out) {
	out.clear() ;
	if (c.IsEmpty()) return ;
	int lastI=-1 ;
	for (size_t i=0;i<hits.size();i++) if (hits[i].running && hits[i].clip==id) lastI=int(i) ;
	if (lastI<0) return ;
	double lastSong=hits[lastI].song ;
	int ls=0, le=c.pages-1 ;
	if (c.loopStart>=0 && c.loopEnd>=c.loopStart && c.loopEnd<c.pages) { ls=c.loopStart ; le=c.loopEnd ; }
	int L=(le-ls+1)*CLIP_STEPS_PER_PAGE, L0=ls*CLIP_STEPS_PER_PAGE ;
	for (size_t i=0;i<hits.size();i++) {
		const Hit &h=hits[i] ;
		if (!h.running || h.clip!=id || h.song<lastSong-L+0.001) continue ;
		int step, tick ;
		splitPos(h.clipStep,step,tick) ;
		if (step>=L0+L) step=L0+(step-L0)%L ;
		double offSong=h.offSong>=0?h.offSong:h.song+(h.offMs-h.ms)*tempo/15000.0 ;
		int len, cut ;
		SplitLen(offSong-h.song,len,cut) ;
		if (len>L) { len=L ; cut=0 ; }
		ClipNote n ;
		n.start=step ; n.tick=tick ; n.len=len ; n.pitch=h.pitch ; n.vel=h.vel ; n.cut=cut ;
		out.push_back(n) ;
	}
}

}


void MidiCapture::Held(int ch,std::vector<int> &pitches) {
	pitches.clear() ;
	bool down[128] ;
	memset(down,0,sizeof(down)) ;
	for (size_t i=0;i<evs.size();i++)
		if (evs[i].ch==ch && evs[i].pitch>=0 && evs[i].pitch<128) down[evs[i].pitch]=evs[i].vel>0 ;
	for (int p=0;p<128;p++) if (down[p]) pitches.push_back(p) ;
}

void MidiCapture::HeldClasses(int out[12]) {
	int down[128] ;
	for (int p=0;p<128;p++) down[p]=-1 ;
	for (size_t i=0;i<evs.size();i++) {
		int p=evs[i].pitch ;
		if (p<0 || p>127) continue ;
		if (evs[i].vel>0) down[p]=evs[i].ch ;
		else if (down[p]==evs[i].ch) down[p]=-1 ;
	}
	for (int k=0;k<12;k++) out[k]=-1 ;
	for (int p=0;p<128;p++) if (down[p]>=0) out[p%12]=down[p] ;
}

bool MidiCapture::Forget(int ch) {
	bool any=false ;
	for (size_t i=0;i<evs.size();i++) if (evs[i].ch==ch && evs[i].vel>0 && evs[i].ms>capturedUpTo) any=true ;
	if (!evs.empty()) capturedUpTo=evs.back().ms ;
	return any ;
}

void MidiCapture::Note(int ch,int pitch,int vel,unsigned long ms) {
	Ev e ;
	e.ms=ms?ms:System::GetInstance()->GetClock() ;
	e.ch=ch ; e.pitch=pitch ; e.vel=vel ;
	e.clip=-1 ; e.song=-1 ; e.clipStep=0 ;
	e.running=Player::GetInstance()->CapturePos(ch,e.song,e.clip,e.clipStep) ;
	e.seq=++evSeq ;
	evs.push_back(e) ;
	// lo de hace más de un minuto (o demasiado) se olvida
	size_t drop=0 ;
	while (drop<evs.size() && (e.ms-evs[drop].ms>60000 || evs.size()-drop>2000)) drop++ ;
	if (drop) evs.erase(evs.begin(),evs.begin()+drop) ;
}

unsigned long MidiCapture::LastNoteMs() {
	for (size_t i=evs.size();i>0;i--)
		if (evs[i-1].vel>0) return evs[i-1].ms>capturedUpTo?evs[i-1].ms:0 ;
	return 0 ;
}

// un clip nuevo con la última frase (sin pausas de más de 3 s): sin nada
// sonando, el primer golpe en el 1.1.1 y el tempo adivinado ('tempo' entra con
// el del proyecto y sale con el que quedó; 'guessed' = lo adivinó); sonando,
// en la rejilla de la canción. Solo la última idea: la última vuelta si se
// repite, o los últimos 8 compases
static bool buildNew(const std::vector<Hit> &hits,int &tempo,bool &guessed,Clip &c,int &loopBars,bool *closed=0) {
	guessed=false ;
	if (closed) *closed=false ;
	if (hits.empty()) return false ;
	const Hit &last=hits.back() ;
	size_t first=hits.size()-1 ;
	while (first>0 && hits[first].ms-hits[first-1].ms<=3000) first-- ;
	bool running=last.running && hits[first].running ;
	std::vector<double> pos, len ;
	if (running) {
		double origin=floor((hits[first].song+1.0)/CLIP_STEPS_PER_PAGE)*CLIP_STEPS_PER_PAGE ;
		for (size_t i=first;i<hits.size();i++) {
			const Hit &h=hits[i] ;
			pos.push_back(h.song-origin) ;
			double off=h.offSong>=0?h.offSong:h.song+(h.offMs-h.ms)*tempo/15000.0 ;
			len.push_back(off-h.song) ;
		}
	} else {
		std::vector<double> t ;
		double lastEnd=0 ;
		for (size_t i=first;i<hits.size();i++) {
			double s=(hits[i].ms-hits[first].ms)/1000.0 ;
			t.push_back(s) ;
			if (s>lastEnd) lastEnd=s ;
		}
		double q ;
		double T=guessTempo(t,lastEnd,tempo,q) ;
		if (T>0 && q<0.03) {   // seguro: ese es el tempo
			int ti=int(floor(T+0.5)) ;
			guessed=ti!=tempo ;
			tempo=ti ;
		}
		double stepMs=15000.0/tempo ;
		for (size_t i=first;i<hits.size();i++) {
			pos.push_back((hits[i].ms-hits[first].ms)/stepMs) ;   // el primer golpe, en el 1.1.1
			len.push_back((hits[i].offMs-hits[i].ms)/stepMs) ;
		}
	}
	// trk2als: solo la última idea; lo de antes se olvida:
	//  - si la frase se repite (cada 2, 4 u 8 compases): la última vuelta entera
	//  - si no: los últimos compases, 8 como mucho
	// (una nota larga al final no pide otro compás; se recorta)
	const int P=CLIP_STEPS_PER_PAGE ;
	double lastOn=0 ;
	for (size_t i=0;i<pos.size();i++) {
		if (pos[i]<0) pos[i]=0 ;
		if (pos[i]>lastOn) lastOn=pos[i] ;
	}
	std::vector<int> st(pos.size()), tk(pos.size()) ;
	for (size_t i=0;i<pos.size();i++) splitPos(pos[i],st[i],tk[i]) ;
	int bars=1 ;
	for (size_t i=0;i<st.size();i++) if (st[i]/P+1>bars) bars=st[i]/P+1 ;
	int from=0, pages=1, B=0 ;
	for (int b=2;b<=8 && !B;b*=2) {   // ¿se repite? las dos últimas vueltas, contadas desde el 1
		int L=b*P ;
		int k=(bars*P-1)/L ;   // la vuelta del último golpe
		if (k<1) break ;
		int na=0, nb=0, both=0 ;
		for (size_t i=0;i<st.size();i++) {
			if (st[i]>=k*L) {
				na++ ;
				for (size_t j=0;j<st.size();j++)
					if (st[j]>=(k-1)*L && st[j]<k*L && hits[first+j].pitch==hits[first+i].pitch && abs(st[j]+L-st[i])<=1) { both++ ; break ; }
			} else if (st[i]>=(k-1)*L) nb++ ;
		}
		if (na>=2 && nb>=2 && both*10>=na*6) {
			B=b ;
			// la última vuelta, si quedó entera; si la dejaste a medias, la anterior
			from=(na*4>=nb*3)?k*L:(k-1)*L ;
			pages=b ;
		}
	}
	if (!B) {
		int keep=bars>8?8:bars ;
		from=(bars-keep)*P ;
		while (pages<keep) pages*=2 ;
	}
	c.Clear() ;
	c.pages=pages ;
	for (size_t i=0;i<pos.size();i++) {
		int step=st[i]-from ;
		if (step<0 || step>=pages*P) continue ;
		const Hit &h=hits[first+i] ;
		int ln, cut ;
		SplitLen(len[i],ln,cut) ;
		addNote(c,step,tk[i],ln,h.pitch,h.vel,cut) ;
	}
	loopBars=pages ;
	// trk2als: ¿cerró? (sin nada sonando: capturaste justo al terminar la
	// vuelta, a un tiempo de distancia): entonces sigue en loop en seguida
	if (closed && !running) {
		double el=(System::GetInstance()->GetClock()-hits[first].ms)/(15000.0/tempo) ;
		double L=loopBars*CLIP_STEPS_PER_PAGE ;
		double r=fmod(el,L) ;
		*closed=el>=L*0.75 && (r<=4.0 || r>=L-4.0) ;
	}
	return true ;
}

void MidiCapture::Preview(ViewData *d,int clip,std::vector<ClipNote> &out,int *pages) {
	out.clear() ;
	std::vector<Hit> hits ;
	hitsOf(d->songX_,hits) ;
	if (hits.empty() || clip<0) return ;
	int tempo=d->project_->GetTempo() ;
	if (tempo<20) tempo=120 ;
	if (d->virtualCell_>=0 && clip==d->currentChain_) {   // el clip vacío: lo que se crearía
		Clip c ;
		bool g ;
		int lb ;
		if (buildNew(hits,tempo,g,c,lb)) {
			out=c.notes ;
			if (pages) *pages=c.pages ;
		}
		return ;
	}
	overdubNotes(d->song_->clips_->Get(clip),hits,clip,tempo,out) ;
}

const char *MidiCapture::Capture(ViewData *d,int &beforeClip,Clip &before,int &playRow,bool &closed) {
	beforeClip=-1 ;
	playRow=-1 ;
	closed=false ;
	Project *project=d->project_ ;
	Song *song=d->song_ ;
	int ch=d->songX_ ;
	std::vector<Hit> hits ;
	hitsOf(ch,hits) ;
	if (hits.empty()) return 0 ;
	if (project->GetTrackInstrument(ch)<0) return 0 ;   // pista de audio
	const Hit &last=hits.back() ;
	int tempo=project->GetTempo() ;
	if (tempo<20) tempo=120 ;
	bool virt=d->virtualCell_>=0 && d->virtualCell_%SONG_CHANNEL_COUNT==ch ;

	// --- sonando, con un clip MIDI en la pista: encima, la última vuelta ---
	if (!virt && last.running && last.clip>=0) {
		int id=last.clip ;
		Clip &c=song->clips_->Get(id) ;
		if (c.IsEmpty()) return 0 ;
		capturedUpTo=last.ms ;
		beforeClip=id ;
		before=c ;
		std::vector<ClipNote> add ;
		overdubNotes(c,hits,id,tempo,add) ;   // (lo mismo que se ve de silueta)
		int n=int(add.size()) ;
		for (size_t i=0;i<add.size();i++) addNote(c,add[i].start,add[i].tick,add[i].len,add[i].pitch,add[i].vel,add[i].cut) ;
		if (!n) { beforeClip=-1 ; return 0 ; }
		snprintf(msg,sizeof(msg),n==1?"Capturada 1 nota en el clip":"Capturadas %d notas en el clip",n) ;
		return msg ;
	}

	// --- un clip nuevo ---
	// la celda: la del clip vacío que estás viendo, o la del cursor en esa
	// pista (o la siguiente vacía hacia abajo)
	int row ;
	unsigned short id ;
	if (virt) {
		row=d->virtualCell_/SONG_CHANNEL_COUNT ;
		id=(unsigned short)d->currentChain_ ;
	} else {
		row=d->songOffset_+d->songY_ ;
		while (row<SONG_ROW_COUNT && song->data_[ch+SONG_CHANNEL_COUNT*row]!=0xFF) row++ ;
		if (row>=SONG_ROW_COUNT) { snprintf(msg,sizeof(msg),"No hay celda libre en la pista") ; return msg ; }
		id=song->clips_->GetNext(song->data_,SONG_CHANNEL_COUNT*SONG_ROW_COUNT) ;
		if (id==NO_MORE_CLIP) { snprintf(msg,sizeof(msg),"No quedan clips libres") ; return msg ; }
	}
	Clip c ;
	bool guessed ;
	int loopBars ;
	if (!buildNew(hits,tempo,guessed,c,loopBars,&closed)) return 0 ;
	capturedUpTo=last.ms ;
	if (guessed) project->FindVariable(VAR_TEMPO)->SetInt(tempo) ;
	if (getenv("TRK_LOADLOG")) fprintf(stderr,"[CAPTURA] %d notas, tempo %d, %d compases\n",int(c.notes.size()),tempo,c.pages) ;
	song->clips_->Get(id)=c ;
	song->data_[ch+SONG_CHANNEL_COUNT*row]=(unsigned char)id ;
	if (virt) d->virtualCell_=-1 ;   // ya es un clip de verdad
	playRow=row ;   // (sin nada sonando arranca ya; sonando, entra en el siguiente compás)
	if (guessed)
		snprintf(msg,sizeof(msg),"Capturado: %d compas%s a %d bpm",loopBars,loopBars==1?"":"es",tempo) ;
	else
		snprintf(msg,sizeof(msg),"Capturado: %d compas%s",loopBars,loopBars==1?"":"es") ;
	return msg ;
}

// ---------------------------------------------------------------------------
// trk2als: grabar en vivo (Y + Start en la Session)
// ---------------------------------------------------------------------------

namespace {

struct RecOpen { int pitch, step ; double on ; } ;   // una tecla que sigue apretada

struct Rec {
	int state ;              // 0 nada, 1 esperando, 2 grabando
	int ch, row, id ;
	bool isNew ;             // el clip lo puso la grabación (si se cancela, se quita)
	bool libre ;             // sin largo fijo: hasta que lo cierres (el clip queda de lo grabado)
	bool startedTransport ;  // arrancó la canción (con precuenta)
	bool startKnown ;        // ya se sabe en qué paso de la canción empieza
	double startSong ;       // el paso de la canción donde empieza la vuelta
	unsigned long startMs ;
	double posAtStart ;      // en qué paso del clip va al empezar
	int L, L0 ;              // largo de la vuelta y dónde empieza su loop (pasos)
	unsigned long procSeq ;  // las notas hasta aquí ya se vieron
	std::vector<RecOpen> open ;
	int notes ;
	double nowRel ;          // cuánto va (pasos desde el inicio)
	Clip before ;
	Rec():state(0),ch(-1),row(-1),id(-1),isNew(false),libre(false),startedTransport(false),startKnown(false),
	      startSong(0),startMs(0),posAtStart(0),L(16),L0(0),procSeq(0),notes(0),nowRel(0) {}
} rec ;

char recMsg[96] ;

double stepMsNow(ViewData *d) {
	int t=d->project_->GetTempo() ;
	if (t<20) t=120 ;
	return 15000.0/t ;
}

double wrapPos(double x) {
	double r=fmod(x-rec.L0,(double)rec.L) ;
	if (r<0) r+=rec.L ;
	return rec.L0+r ;
}

void loopOf(const Clip &c,int &L0,int &L) {
	int ls=0, le=c.pages-1 ;
	if (c.loopStart>=0 && c.loopEnd>=c.loopStart && c.loopEnd<c.pages) { ls=c.loopStart ; le=c.loopEnd ; }
	L0=ls*CLIP_STEPS_PER_PAGE ;
	L=(le-ls+1)*CLIP_STEPS_PER_PAGE ;
}

// el largo de la nota que empieza en 'step' (con su altura)
void setLen(Clip &c,int step,int pitch,double steps) {
	int len, cut ;
	SplitLen(steps,len,cut) ;   // (lo que se tocó, no redondeado a pasos)
	if (step+len>c.Steps()) { len=c.Steps()-step ; cut=0 ; }
	if (len<1) { len=1 ; cut=0 ; }
	for (size_t k=0;k<c.notes.size();k++)
		if (c.notes[k].start==step && c.notes[k].pitch==pitch) { c.notes[k].len=len ; c.notes[k].cut=cut ; return ; }
}

// las notas que llegaron (de la pista que graba) van al clip
void recProcess(ViewData *d) {
	Clip &c=d->song_->clips_->Get(rec.id) ;
	double sm=stepMsNow(d) ;
	MixerService *ms=MixerService::GetInstance() ;
	for (size_t i=0;i<evs.size();i++) {
		const Ev &e=evs[i] ;
		if (e.seq<=rec.procSeq) continue ;
		rec.procSeq=e.seq ;
		if (e.ch!=rec.ch) continue ;
		double rel=(e.running && e.song>=0 && e.ms>=rec.startMs) ? e.song-rec.startSong
		                                                          : (double(e.ms)-double(rec.startMs))/sm ;
		if (e.vel>0) {
			if (rel<-0.5 || rel>=rec.L) continue ;   // (un poquito antes del 1: va en el 1)
			double pos=rel<0 ? rec.posAtStart : wrapPos(rec.posAtStart+rel) ;
			int step, tick ;
			splitPos(pos,step,tick) ;
			if (step>=rec.L0+rec.L) { step=rec.L0 ; tick=0 ; }
			ms->Lock() ;
			addNote(c,step,tick,1,e.pitch,e.vel) ;
			ms->Unlock() ;
			RecOpen o ;
			o.pitch=e.pitch ; o.step=step ; o.on=rel<0?0:rel ;
			rec.open.push_back(o) ;
			rec.notes++ ;
		} else {
			for (size_t k=rec.open.size();k>0;k--) {
				RecOpen &o=rec.open[k-1] ;
				if (o.pitch!=e.pitch) continue ;
				double len=rel-o.on ;
				if (len>rec.L) len=rec.L ;
				ms->Lock() ;
				setLen(c,o.step,o.pitch,len) ;
				ms->Unlock() ;
				rec.open.erase(rec.open.begin()+(k-1)) ;
				break ;
			}
		}
	}
}

// termina: las teclas que siguen apretadas llegan hasta aquí
void recClose(ViewData *d,double endRel) {
	Clip &c=d->song_->clips_->Get(rec.id) ;
	MixerService *ms=MixerService::GetInstance() ;
	ms->Lock() ;
	for (size_t k=0;k<rec.open.size();k++) {
		double len=endRel-rec.open[k].on ;
		if (len>rec.L) len=rec.L ;
		setLen(c,rec.open[k].step,rec.open[k].pitch,len) ;
	}
	ms->Unlock() ;
	rec.open.clear() ;
	rec.state=0 ;
}

// esperando, se canceló (o se paró la canción): el clip nuevo vacío se quita
void recCancel(ViewData *d,bool stopTransport) {
	Player *pl=Player::GetInstance() ;
	if (stopTransport && rec.startedTransport && pl->IsRunning()) pl->Transport() ;
	if (rec.isNew) {
		Song *song=d->song_ ;
		unsigned char &cell=song->data_[rec.ch+SONG_CHANNEL_COUNT*rec.row] ;
		if (cell==rec.id) {
			if (pl->IsRunning()) pl->StopTrack(rec.ch) ;
			MixerService::GetInstance()->Lock() ;
			cell=0xFF ;
			song->clips_->Get(rec.id).Clear() ;
			MixerService::GetInstance()->Unlock() ;
		}
	}
	rec.open.clear() ;
	rec.state=0 ;
}

}

int MidiCapture::RecBars() {
	const char *v=Config::GetInstance()->GetValue("GRABAR") ;
	int n=v?atoi(v):4 ;
	if (n!=0 && n!=1 && n!=2 && n!=8 && n!=16) n=4 ;   // (0 = libre)
	return n ;
}

int MidiCapture::RecState(int *ch,int *row,int *frac) {
	if (ch) *ch=rec.ch ;
	if (row) *row=rec.row ;
	if (frac) {
		int f=rec.state==2 && rec.L>0 ? int(rec.nowRel*1000.0/rec.L) : 0 ;
		*frac=f<0?0:(f>1000?1000:f) ;
	}
	return rec.state ;
}

const char *MidiCapture::RecStart(ViewData *d,int ch,int row,bool &made) {
	made=false ;
	Project *project=d->project_ ;
	Song *song=d->song_ ;
	Player *pl=Player::GetInstance() ;
	if (rec.state) return 0 ;
	if (ch<0 || ch>=SONG_CHANNEL_COUNT || row<0 || row>=SONG_ROW_COUNT || !project->TrackExists(ch)) return 0 ;
	if (project->GetTrackInstrument(ch)<0) {
		snprintf(recMsg,sizeof(recMsg),"Se graba en una pista MIDI") ;
		return recMsg ;
	}
	unsigned char &cell=song->data_[ch+SONG_CHANNEL_COUNT*row] ;
	int bars=RecBars() ;
	bool libre=bars==0 ;   // hasta que lo cierres (Y + Start), 16 compases como mucho
	if (libre) bars=CLIP_MAX_PAGES ;
	rec=Rec() ;
	rec.ch=ch ; rec.row=row ;
	if (cell==0xFF) {
		unsigned short id=song->clips_->GetNext(song->data_,SONG_CHANNEL_COUNT*SONG_ROW_COUNT) ;
		if (id==NO_MORE_CLIP) { snprintf(recMsg,sizeof(recMsg),"No quedan clips libres") ; return recMsg ; }
		MixerService::GetInstance()->Lock() ;
		Clip &c=song->clips_->Get(id) ;
		c.Clear() ;
		c.pages=bars ;
		cell=(unsigned char)id ;
		MixerService::GetInstance()->Unlock() ;
		rec.id=id ;
		rec.isNew=made=true ;
		rec.libre=libre ;
	} else {
		rec.id=cell ;
		Clip &c=song->clips_->Get(rec.id) ;
		if (c.IsEmpty()) { MixerService::GetInstance()->Lock() ; c.pages=bars ; MixerService::GetInstance()->Unlock() ; rec.libre=libre ; }
	}
	Clip &c=song->clips_->Get(rec.id) ;
	rec.before=c ;
	loopOf(c,rec.L0,rec.L) ;
	// las notas de hace un momento (si lo apretaste justo pasado el 1) también cuentan
	unsigned long now=System::GetInstance()->GetClock() ;
	rec.procSeq=0 ;
	for (size_t i=0;i<evs.size();i++) if (evs[i].ms+1000<now) rec.procSeq=evs[i].seq ;
	int lb=rec.L/CLIP_STEPS_PER_PAGE ;
	double songNow, cs ;
	int playing ;
	if (pl->CapturePos(ch,songNow,playing,cs) && playing==rec.id) {
		// ya suena: encima, desde el siguiente compás (o este, si apenas pasó el 1)
		double bar=floor(songNow/CLIP_STEPS_PER_PAGE)*CLIP_STEPS_PER_PAGE ;
		rec.startSong=(songNow-bar<0.5) ? bar : bar+CLIP_STEPS_PER_PAGE ;
		rec.startKnown=true ;
		snprintf(recMsg,sizeof(recMsg),"Graba encima: %d compas%s",lb,lb==1?"":"es") ;
	} else if (pl->IsRunning()) {
		pl->LaunchClip(ch,row) ;   // entra en el siguiente compás y ahí empieza
		if (rec.libre) snprintf(recMsg,sizeof(recMsg),"Graba libre desde el siguiente compás") ;
		else snprintf(recMsg,sizeof(recMsg),"Graba %d compas%s en el siguiente compás",lb,lb==1?"":"es") ;
	} else {
		pl->RequestCountIn(false) ;   // 4 tiempos de metrónomo y graba desde el 1
		pl->LaunchClip(ch,row) ;
		rec.startedTransport=true ;
		if (rec.libre) snprintf(recMsg,sizeof(recMsg),"Precuenta: graba libre") ;
		else snprintf(recMsg,sizeof(recMsg),"Precuenta: graba %d compas%s",lb,lb==1?"":"es") ;
	}
	rec.state=1 ;
	if (getenv("TRK_LOADLOG")) fprintf(stderr,"[GRABAR] armado: pista %d fila %d clip %02X, %d pasos desde %d%s\n",ch,row,rec.id,rec.L,rec.L0,rec.isNew?" (nuevo)":"") ;
	return recMsg ;
}

const char *MidiCapture::RecPress(ViewData *d) {
	if (rec.state==1) {
		recCancel(d,true) ;
		snprintf(recMsg,sizeof(recMsg),"Grabación cancelada") ;
		return recMsg ;
	}
	if (rec.state!=2) return 0 ;
	// grabando: termina al terminar este compás (un clip nuevo queda de ese largo)
	int endRel=(int(floor(rec.nowRel/CLIP_STEPS_PER_PAGE))+1)*CLIP_STEPS_PER_PAGE ;
	if (endRel>=rec.L) {
		snprintf(recMsg,sizeof(recMsg),"Termina al final de la vuelta") ;
		return recMsg ;
	}
	rec.L=endRel ;
	Clip &c=d->song_->clips_->Get(rec.id) ;
	if ((rec.isNew || rec.libre) && c.loopStart<0) {
		MixerService::GetInstance()->Lock() ;
		c.pages=endRel/CLIP_STEPS_PER_PAGE ;
		MixerService::GetInstance()->Unlock() ;
	}
	int b=endRel/CLIP_STEPS_PER_PAGE ;
	if (rec.isNew || rec.libre) snprintf(recMsg,sizeof(recMsg),"Termina en este compás: %d compas%s",b,b==1?"":"es") ;
	else snprintf(recMsg,sizeof(recMsg),"Termina en este compás") ;
	return recMsg ;
}

bool MidiCapture::RecTick(ViewData *d,const char *&msg,int &beforeClip,Clip &before) {
	msg=0 ;
	beforeClip=-1 ;
	if (!rec.state) return false ;
	Player *pl=Player::GetInstance() ;
	Song *song=d->song_ ;
	// se borró la celda (o la pista) mientras tanto: ya no hay dónde grabar
	if (song->data_[rec.ch+SONG_CHANNEL_COUNT*rec.row]!=rec.id) {
		bool was=rec.state==2 ;
		rec.open.clear() ;
		rec.state=0 ;
		if (!was) return false ;
		snprintf(recMsg,sizeof(recMsg),"Grabación detenida") ;
		msg=recMsg ;
		return true ;
	}
	if (rec.state==1 && pl->InCountIn()) return false ;   // (en la precuenta, la posición es la de antes)
	double songNow, cs ;
	int clip ;
	bool run=pl->CapturePos(rec.ch,songNow,clip,cs) ;
	unsigned long now=System::GetInstance()->GetClock() ;
	double sm=stepMsNow(d) ;
	if (!run) {   // se paró la canción
		if (rec.state==1) { recCancel(d,false) ; return false ; }
		recProcess(d) ;
		recClose(d,rec.nowRel) ;
		// un clip nuevo (o libre) queda de los compases que alcanzó a grabar
		Clip &c=d->song_->clips_->Get(rec.id) ;
		if ((rec.isNew || rec.libre) && c.loopStart<0) {
			int b=int(ceil(rec.nowRel/CLIP_STEPS_PER_PAGE-0.01)) ;
			if (b<1) b=1 ;
			if (b<c.pages) {
				MixerService::GetInstance()->Lock() ;
				c.pages=b ;
				for (size_t k=c.notes.size();k>0;k--) if (c.notes[k-1].start>=c.Steps()) c.notes.erase(c.notes.begin()+(k-1)) ;
				MixerService::GetInstance()->Unlock() ;
			}
		}
		if ((rec.isNew || rec.libre) && c.loopStart<0)
			snprintf(recMsg,sizeof(recMsg),"Se paró: %d compas%s, %d nota%s",c.pages,c.pages==1?"":"es",rec.notes,rec.notes==1?"":"s") ;
		else snprintf(recMsg,sizeof(recMsg),rec.notes==1?"Grabada 1 nota (se paró)":"Grabadas %d notas (se paró)",rec.notes) ;
		msg=recMsg ;
		if (!rec.isNew) { beforeClip=rec.id ; before=rec.before ; }
		return true ;
	}
	if (rec.state==1) {
		if (!rec.startKnown) {   // esperando a que el clip entre (precuenta o el compás)
			if (clip!=rec.id) return false ;
			if (rec.startedTransport && songNow>=CLIP_STEPS_PER_PAGE) return false ;   // (lo de antes de arrancar)
			rec.startSong=floor((songNow+0.01)/CLIP_STEPS_PER_PAGE)*CLIP_STEPS_PER_PAGE ;
			rec.startKnown=true ;
		}
		if (songNow<rec.startSong) return false ;
		rec.state=2 ;
		rec.startMs=now-(unsigned long)((songNow-rec.startSong)*sm) ;
		rec.posAtStart=(clip==rec.id) ? wrapPos(cs-(songNow-rec.startSong)) : rec.L0 ;
		// (en la rejilla: un clip que entró en el compás está en su paso 0)
		double r=floor(rec.posAtStart+0.5) ;
		if (fabs(rec.posAtStart-r)<0.35) rec.posAtStart=wrapPos(r) ;
		if (getenv("TRK_LOADLOG")) fprintf(stderr,"[GRABAR] empieza: canción %.2f, clip en %.2f\n",rec.startSong,rec.posAtStart) ;
	}
	rec.nowRel=songNow-rec.startSong ;
	recProcess(d) ;
	if (rec.nowRel<rec.L) return false ;
	recClose(d,rec.L) ;
	if (rec.isNew || rec.libre) snprintf(recMsg,sizeof(recMsg),"Grabado: %d compas%s, %d nota%s",rec.L/CLIP_STEPS_PER_PAGE,rec.L==CLIP_STEPS_PER_PAGE?"":"es",rec.notes,rec.notes==1?"":"s") ;
	else snprintf(recMsg,sizeof(recMsg),rec.notes==1?"Grabada 1 nota encima":"Grabadas %d notas encima",rec.notes) ;
	if (getenv("TRK_LOADLOG")) {
		fprintf(stderr,"[GRABAR] %s (clip de %d compases)\n",recMsg,song->clips_->Get(rec.id).pages) ;
		const Clip &c=song->clips_->Get(rec.id) ;
		for (size_t k=0;k<c.notes.size();k++) fprintf(stderr,"[GRABAR]   paso %d+%d/24 largo %d-%d/24 nota %d vel %d\n",c.notes[k].start,c.notes[k].tick,c.notes[k].len,c.notes[k].cut,c.notes[k].pitch,c.notes[k].vel) ;
	}
	msg=recMsg ;
	if (!rec.isNew) { beforeClip=rec.id ; before=rec.before ; }
	return true ;
}
