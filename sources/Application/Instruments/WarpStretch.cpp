#include "WarpStretch.h"
#include "System/System/System.h"
#include <stddef.h>

#if __cplusplus >= 201103L
#include "WarpEngines.h"
// trk2als (13 dic): el motor del complex ya no es Signalsmith (había que
// estirar cada loop por adelantado: medio segundo, un compás de espera y la
// consola a 80 °C): es SoundTouch, que estira en vivo. Y "tonos", hecho en
// casa. Ver WarpEngines.h
typedef WarpEngine Stretch ;
#define IMPL ((Stretch *)impl_)

WarpStretch::WarpStretch():impl_(new Stretch()),channels_(0) {}
WarpStretch::~WarpStretch() { delete IMPL ; }
void WarpStretch::SetComplex(bool) {}
bool WarpStretch::Available() { return true ; }
void WarpStretch::SetEngine(int engine) { if (IMPL->engine()!=engine) { IMPL->setEngine(engine) ; channels_=0 ; } }
void WarpStretch::SetSpeed(double speed) { IMPL->setSpeed(speed) ; }

static int quality_=1 ;
static bool split_=true ;
void WarpStretch::SetQuality(int quality,bool split) { quality_=quality ; split_=split ; }

// la reserva: dos filas (mono, estéreo). El audio toma sin esperar: si la
// interfaz la está llenando justo entonces, no toma (crea uno como antes)
#include <atomic>
#include <vector>
static std::atomic_flag poolBusy_=ATOMIC_FLAG_INIT ;
static std::vector<WarpStretch *> pool_[2] ;
void WarpStretch::Prepare(int mono,int stereo) {
	for (int k=0;k<2;k++) {
		int perKind=k?stereo:mono ;
		for (;;) {
			while (poolBusy_.test_and_set()) {}
			bool full=(int)pool_[k].size()>=perKind ;
			poolBusy_.clear() ;
			if (full) break ;
			WarpStretch *ws=new WarpStretch() ;
			ws->SetEngine(0) ;
			ws->Configure(k+1,44100) ;
			ws->SetTranspose(1.0f) ;
			ws->SetSpeed(1.0) ;
			// una pasada de silencio: el motor pide ahora toda su memoria
			std::vector<float> zi(8192,0.0f), zo(512,0.0f) ;
			float *in[2]={&zi[0],&zi[0]}, *out[2]={&zo[0],&zo[0]} ;
			int pre=ws->InputLatency() ;
			if (pre>8192) pre=8192 ;
			ws->Seek(in,pre,1.0) ;
			for (int b=0;b<64;b++) ws->Process(in,512,out,512) ;
			ws->Reset() ;
			while (poolBusy_.test_and_set()) {}
			pool_[k].reserve(perKind+8) ;
			pool_[k].push_back(ws) ;
			poolBusy_.clear() ;
		}
	}
}
WarpStretch *WarpStretch::Take(int channels) {
	int k=channels>1?1:0 ;
	if (poolBusy_.test_and_set()) return 0 ;
	WarpStretch *ws=0 ;
	if (!pool_[k].empty()) { ws=pool_[k].back() ; pool_[k].pop_back() ; }
	int left=(int)pool_[k].size() ;
	poolBusy_.clear() ;
	if (getenv("TRK_LOADLOG")) fprintf(stderr,"[WARP] motor de la reserva: %s (quedan %d)\n",ws?"si":"no habia",left) ;
	return ws ;
}


void WarpStretch::Configure(int channels,int sampleRate) {
	if (quality_==1) IMPL->presetCheaper(channels,(float)sampleRate,split_) ;
	else IMPL->presetDefault(channels,(float)sampleRate,split_) ;
	channels_=channels ;
}
void WarpStretch::Reset() { IMPL->reset() ; }
void WarpStretch::SetTranspose(float factor) { IMPL->setTransposeFactor(factor) ; }
int WarpStretch::InputLatency() { return IMPL->inputLatency() ; }
int WarpStretch::OutputLatency() { return IMPL->outputLatency() ; }
void WarpStretch::Seek(float **in,int inSamples,double rate) { IMPL->seek(in,inSamples,rate) ; }
void WarpStretch::Process(float **in,int inSamples,float **out,int outSamples) {
	IMPL->process(in,inSamples,out,outSamples) ;
}

/************************************************************
 trk2als: pre-render del warp complex (ver WarpStretch.h)
 ************************************************************/
#include <mutex>
#include <condition_variable>
#include <thread>
#include <atomic>
#include <vector>
#include <deque>
#include <cmath>
#include <cstring>
#include <cstdio>
#ifdef __linux__
#include <sys/resource.h>
#include <sched.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif
#include <cstdlib>
#include <chrono>
#include <functional>
#include <set>
#include <map>
#include <string>
#include <algorithm>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <utime.h>

namespace {

// ms desde que arrancó (para empatar el log con lo que se oye)
long warpMs() { return (long)System::GetInstance()->GetClock() ; }

// trk2als: el calor. La consola frena el procesador a 85 °C; antes de eso,
// Chancho se modera solo: desde 'warm' deja lo especulativo (preparar loops
// en el navegador), desde 'hot' estira con un solo hilo. Lo que suena nunca
std::atomic<int> heatWarm(75), heatHot(80) ;

int readTempC() {
	const char *path=getenv("TRK_THERMAL") ;
	FILE *f=fopen(path?path:"/sys/class/thermal/thermal_zone0/temp","r") ;
	if (!f) return 0 ;
	long v=0 ;
	if (fscanf(f,"%ld",&v)!=1) v=0 ;
	fclose(f) ;
	return int(v>1000?v/1000:v) ;
}

// 0 = normal, 1 = tibio, 2 = caliente (2 °C de margen para bajar de nivel)
int heatLevel() {
	static std::atomic<long> last(-100000) ;
	static std::atomic<int> lvl(0) ;
	long now=warpMs() ;
	if (now-last.load()<1000) return lvl.load() ;
	last=now ;
	int t=readTempC(), cur=lvl.load(), n=cur ;
	if (t>=heatHot.load()) n=2 ;
	else if (t>=heatWarm.load()) n=(cur==2 && t>heatHot.load()-2)?2:1 ;
	else n=(cur>0 && t>heatWarm.load()-2)?(cur==2?1:cur):0 ;
	if (n!=cur) {
		lvl=n ;
		if (getenv("TRK_LOADLOG")) fprintf(stderr,"[WARP] %ld calor %d C: %s\n",now,t,
		        n==2?"un solo hilo y nada especulativo":n==1?"nada especulativo":"normal") ;
	}
	return n ;
}

struct Entry {
	WarpCacheKey key ;
	unsigned fingerprint ;
	std::vector<short> src ;    // copia del pedazo del sample, mientras se estira
	int srcLo ;                 // cuadro del sample donde empieza 'src'
	std::vector<short> frames ;
	int length ;
	int loopStart ;
	std::atomic<int> refs ;
	unsigned long lastUse ;
	bool ready ;
	bool failed ;               // no cabe o no aplica: no volver a intentarlo
	bool diskTried ;            // ya se buscó en la tarjeta
	std::string diskMine ;      // apartado en la tarjeta para guardarlo al terminar
	unsigned long long content ;   // hash del pedazo de sample (para la tarjeta)
	Entry():content(0),srcLo(0),length(0),loopStart(-1),refs(0),lastUse(0),ready(false),failed(false),diskTried(false) {}
} ;

std::mutex mtx ;
std::condition_variable cv ;
std::vector<Entry *> entries ;
std::deque<Entry *> pending ;
// trk2als: pedidos nuevos cuyo pedazo de sample falta copiar. Se copia en el
// hilo de la pantalla (WarpCache::Service): copiar varios MB desde el hilo del
// audio hacía que ese bloque llegara tarde (el MAX al darle play)
std::deque<Entry *> copyQueue ;
size_t bytes=0 ;
size_t budget=size_t(256)*1024*1024 ;
unsigned long useClock=0 ;
bool enabled=false ;   // trk2als: sin pre-render: los motores de ahora estiran en vivo
bool workerStarted=false ;
int busyWorkers=0 ;      // (con mtx) cuántos están estirando algo que alguien espera

// unas pocas muestras repartidas: distingue un sample de otro que quedó en
// la misma dirección de memoria
unsigned fingerprintOf(const WarpCacheKey &k) {
	unsigned h=2166136261u ;
	int len=k.loopEnd-k.loopStart ;
	for (int i=0;i<16;i++) {
		int f=k.loopStart+int((long long)len*i/16) ;
		for (int c=0;c<k.channels;c++) {
			h^=(unsigned short)k.data[f*k.channels+c] ;
			h*=16777619u ;
		}
	}
	return h ;
}

bool sameKey(const Entry *e,const WarpCacheKey &k,unsigned fp) {
	const WarpCacheKey &a=e->key ;
	return a.data==k.data && a.channels==k.channels && a.start==k.start &&
	       a.loopStart==k.loopStart && a.loopEnd==k.loopEnd && a.simpler==k.simpler &&
	       a.loop==k.loop && a.speed==k.speed && a.transpose==k.transpose &&
	       e->fingerprint==fp ;
}

// suelta lo menos usado (que ninguna voz esté leyendo) hasta caber
void evictLocked(Entry *keep) {
	while (bytes>budget) {
		Entry *victim=0 ;
		size_t vi=0 ;
		for (size_t i=0;i<entries.size();i++) {
			Entry *e=entries[i] ;
			if (e==keep || !e->ready || e->refs.load()>0) continue ;
			if (!victim || e->lastUse<victim->lastUse) { victim=e ; vi=i ; }
		}
		if (!victim) return ;
		bytes-=victim->frames.size()*sizeof(short) ;
		entries.erase(entries.begin()+vi) ;
		delete victim ;
	}
}

// lo mismo que hace la voz en tiempo real (SampleInstrument::renderComplex),
// pero de una vez y fuera del hilo de audio. 'src' es el pedazo del sample
// que empieza en el cuadro 'srcLo'. progress(hecho) se llama en cada bloque;
// si devuelve false, se deja
bool stretchCore(const WarpCacheKey &k,const short *src,int srcLo,std::vector<short> &out,
                 long long &total,long long &loopAt,const std::function<bool(long long)> &progress) {
	const int ch=k.channels ;
	Stretch st ;
	if (quality_==1) st.presetCheaper(ch,44100.0f,split_) ;
	else st.presetDefault(ch,44100.0f,split_) ;
	st.setTransposeFactor(k.transpose) ;
	st.setSpeed(k.speed) ;

	double first=(k.loopEnd-k.start)/k.speed ;      // cuadros de salida hasta el fin del loop
	loopAt=-1 ;
	if (k.loop) {
		loopAt=llround(first) ;
		total=loopAt+llround((k.loopEnd-k.loopStart)/k.speed) ;
	} else {
		total=llround(first) ;
	}
	if (total<=0 || loopAt==total || (unsigned long long)total*ch*sizeof(short)>budget/2) return false ;

	std::vector<float> in0,in1,out0(512),out1(512) ;
	int pos=k.start ;
	bool once=k.simpler && !k.loop ;
	// como SampleInstrument::readLoop, pero sobre la copia
	auto readLoop=[&](int n) {
		if ((int)in0.size()<n) { in0.resize(n) ; in1.resize(n) ; }
		for (int i=0;i<n;i++) {
			if (k.simpler) {
				if (pos>=k.loopEnd) {
					if (once) { in0[i]=in1[i]=0 ; pos++ ; continue ; }
					pos=k.loopStart ;
				}
			} else if (pos>=k.loopEnd || pos<k.loopStart) pos=k.loopStart ;
			const short *f=&src[(pos-srcLo)*ch] ;
			in0[i]=f[0]/32768.0f ;
			if (ch>1) in1[i]=f[1]/32768.0f ;
			pos++ ;
		}
	} ;
	float *ins[2], *outs[2]={&out0[0],&out1[0]} ;
	double acc=0 ;
	st.reset() ;
	int pre=st.inputLatency() ;
	readLoop(pre) ;
	ins[0]=in0.empty()?0:&in0[0] ; ins[1]=in1.empty()?0:&in1[0] ;
	st.seek(ins,pre,k.speed) ;
	int skip=st.outputLatency() ;
	while (skip>0) {
		int n=skip<512?skip:512 ;
		acc+=n*k.speed ;
		int nin=int(acc) ;
		acc-=nin ;
		readLoop(nin) ;
		ins[0]=in0.empty()?0:&in0[0] ; ins[1]=in1.empty()?0:&in1[0] ;
		st.process(ins,nin,outs,n) ;
		skip-=n ;
	}
	out.assign(size_t(total)*ch,0) ;
	for (long long done=0;done<total;) {
		if (progress && !progress(done)) return false ;
		int n=int(total-done<512?total-done:512) ;
		acc+=n*k.speed ;
		int nin=int(acc) ;
		acc-=nin ;
		readLoop(nin) ;
		ins[0]=in0.empty()?0:&in0[0] ; ins[1]=in1.empty()?0:&in1[0] ;
		st.process(ins,nin,outs,n) ;
		for (int i=0;i<n;i++) {
			for (int c=0;c<ch;c++) {
				float v=outs[c][i]*32768.0f ;
				if (v>32767.0f) v=32767.0f ;
				if (v<-32768.0f) v=-32768.0f ;
				out[(done+i)*ch+c]=short(v) ;
			}
		}
		done+=n ;
	}
	if (progress) progress(total) ;
	return true ;
}

/************************************************************
 trk2als: el pre-render en la tarjeta
 ************************************************************/

std::string diskDir ;
size_t diskMax=0 ;
std::atomic<int> diskGen(0) ;
std::mutex diskMtx ;                     // archivos a medio hacer + el índice
std::condition_variable diskCv ;
std::set<std::string> inflight ;         // nombres que alguien está estirando
std::map<std::string,std::string> indexMap ;   // "tempo|tamaño|ruta" -> nombre
std::map<std::string,int> pathCount ;          // "tamaño|ruta" -> a cuántos tempos
bool indexLoaded=false ;

unsigned long long fnv64(const void *p,size_t n,unsigned long long h=1469598103934665603ULL) {
	const unsigned char *b=(const unsigned char *)p ;
	for (size_t i=0;i<n;i++) { h^=b[i] ; h*=1099511628211ULL ; }
	return h ;
}

// el contenido del pedazo de sample (rápido: palabras de 64 bits)
unsigned long long contentHash(const short *p,size_t shorts) {
	unsigned long long h=1469598103934665603ULL ;
	size_t words=shorts/4 ;
	const unsigned char *b=(const unsigned char *)p ;
	for (size_t i=0;i<words;i++) {
		unsigned long long w ;
		memcpy(&w,b+i*8,8) ;
		h^=w ; h*=1099511628211ULL ; h^=h>>29 ;
	}
	return fnv64(p+words*4,(shorts-words*4)*sizeof(short),h) ;
}

// el nombre del archivo: el contenido, la región y cómo se estira
std::string diskName(const WarpCacheKey &k,unsigned long long content,int srcLo,long long speedQ) {
	long long f[10]={(long long)content,k.channels,k.start-srcLo,k.loopStart-srcLo,k.loopEnd-srcLo,
	                 k.simpler,k.loop,speedQ,llround(k.transpose*10000.0),quality_} ;
	char b[40] ;
	snprintf(b,sizeof(b),"%016llx.cw",fnv64(f,sizeof(f))) ;
	return b ;
}

// la velocidad en escalones de 0.05% (el reproductor redondea el compás a
// ticks enteros: la misma velocidad sale distinta por ~0.1%)
long long speedQ(double speed) { return llround(log(speed)/log(1.0005)) ; }

// el mismo loop y región a cualquier velocidad y transposición (para sonar
// con la de otro tempo o tono mientras se estira la buena: la voz lo corrige)
std::string regionKey(const WarpCacheKey &k,unsigned long long content,int srcLo) {
	long long f[9]={(long long)content,k.channels,k.start-srcLo,k.loopStart-srcLo,k.loopEnd-srcLo,
	                k.simpler,k.loop,2,quality_} ;   // (2: ya sin la transposición)
	char b[24] ;
	snprintf(b,sizeof(b),"%016llx",fnv64(f,sizeof(f))) ;
	return b ;
}

struct DiskAlt { double speed ; float transpose ; std::string name ; } ;
std::map<std::string,std::vector<DiskAlt> > speedsMap ;   // región -> versiones en la tarjeta
bool speedsLoaded=false ;

void speedsLoadLocked() {
	if (speedsLoaded || diskDir.empty()) return ;
	speedsLoaded=true ;
	FILE *f=fopen((diskDir+"/speeds.txt").c_str(),"r") ;
	if (!f) return ;
	char line[160], r[40], n[40] ;
	double sp ;
	float tr ;
	while (fgets(line,sizeof(line),f)) {
		if (sscanf(line,"%39s %lf %39s %f",r,&sp,n,&tr)!=4) continue ;
		DiskAlt a ; a.speed=sp ; a.transpose=tr ; a.name=n ;
		speedsMap[r].push_back(a) ;
	}
	fclose(f) ;
}

void speedsPut(const std::string &region,double speed,float transpose,const std::string &name) {
	if (diskDir.empty() || region.empty()) return ;
	std::lock_guard<std::mutex> lk(diskMtx) ;
	speedsLoadLocked() ;
	std::vector<DiskAlt> &v=speedsMap[region] ;
	for (size_t i=0;i<v.size();i++) if (v[i].name==name) return ;
	DiskAlt a ; a.speed=speed ; a.transpose=transpose ; a.name=name ;
	v.push_back(a) ;
	FILE *f=fopen((diskDir+"/speeds.txt").c_str(),"a") ;
	if (f) { fprintf(f,"%s %.9g %s %.6g\n",region.c_str(),speed,name.c_str(),transpose) ; fclose(f) ; }
}

// la versión más cercana (velocidad y tono) que sigue en la tarjeta
bool speedsNearest(const std::string &region,double speed,float transpose,double &found,float &foundTr,std::string &name) {
	std::lock_guard<std::mutex> lk(diskMtx) ;
	speedsLoadLocked() ;
	std::map<std::string,std::vector<DiskAlt> >::iterator it=speedsMap.find(region) ;
	if (it==speedsMap.end()) return false ;
	double best=1e9 ;
	for (size_t i=0;i<it->second.size();i++) {
		const DiskAlt &a=it->second[i] ;
		struct stat st ;
		if (stat((diskDir+"/"+a.name).c_str(),&st)) continue ;   // ya se borró
		double d=fabs(log(a.speed/speed))+fabs(log(a.transpose/transpose)) ;
		if (d<best) { best=d ; found=a.speed ; foundTr=a.transpose ; name=a.name ; }
	}
	return best<1e9 ;
}

struct DiskHdr { char magic[4] ; int ch ; long long length ; long long loopAt ; } ;

bool diskLoad(const std::string &name,int ch,std::vector<short> &frames,long long &length,long long &loopAt) {
	if (diskDir.empty()) return false ;
	std::string path=diskDir+"/"+name ;
	FILE *f=fopen(path.c_str(),"rb") ;
	if (!f) return false ;
	DiskHdr h ;
	bool ok=fread(&h,sizeof(h),1,f)==1 && !memcmp(h.magic,"CW01",4) && h.ch==ch && h.length>0 &&
	        (unsigned long long)h.length*ch*sizeof(short)<=budget/2 ;
	if (ok) {
		frames.resize(size_t(h.length)*ch) ;
		ok=fread(&frames[0],sizeof(short)*ch,size_t(h.length),f)==size_t(h.length) ;
	}
	fclose(f) ;
	if (!ok) { remove(path.c_str()) ; return false ; }
	length=h.length ;
	loopAt=h.loopAt ;
	utime(path.c_str(),0) ;   // lo usado al último es lo que se queda
	return true ;
}

// suelta lo menos usado hasta caber
void diskTrim() {
	DIR *d=opendir(diskDir.c_str()) ;
	if (!d) return ;
	std::vector<std::pair<time_t,std::string> > files ;
	unsigned long long total=0 ;
	while (struct dirent *de=readdir(d)) {
		std::string n=de->d_name ;
		if (n.size()<4 || n.compare(n.size()-3,3,".cw")) continue ;
		struct stat st ;
		std::string p=diskDir+"/"+n ;
		if (stat(p.c_str(),&st)) continue ;
		total+=st.st_size ;
		files.push_back(std::make_pair(st.st_mtime,p)) ;
	}
	closedir(d) ;
	if (total<=diskMax) return ;
	std::sort(files.begin(),files.end()) ;
	for (size_t i=0;i<files.size() && total>diskMax;i++) {
		struct stat st ;
		if (!stat(files[i].second.c_str(),&st)) total-=st.st_size ;
		remove(files[i].second.c_str()) ;
	}
}

void diskSave(const std::string &name,int ch,const std::vector<short> &frames,long long length,long long loopAt) {
	if (diskDir.empty()) return ;
	std::string path=diskDir+"/"+name, tmp=path+".tmp" ;
	FILE *f=fopen(tmp.c_str(),"wb") ;
	if (!f) return ;
	DiskHdr h ;
	memcpy(h.magic,"CW01",4) ;
	h.ch=ch ; h.length=length ; h.loopAt=loopAt ;
	bool ok=fwrite(&h,sizeof(h),1,f)==1 &&
	        fwrite(&frames[0],sizeof(short)*ch,size_t(length),f)==size_t(length) ;
	ok=(fclose(f)==0) && ok ;
	if (!ok || rename(tmp.c_str(),path.c_str())) { remove(tmp.c_str()) ; return ; }
	diskTrim() ;
	diskGen++ ;
}

// lo busca en la tarjeta (también hasta 0.15% de velocidad de distancia: no
// se oye, y es lo que ya acepta WarpCache::Matches). Si alguien lo está estirando, espera a que termine. Si no está,
// queda apartado a nombre de quien llama (soltarlo con diskDone)
// 1 = estaba; 0 = no (y queda apartado); -1 = otro lo está estirando y no
// se quiso esperar (no queda nada apartado)
int diskFind(const WarpCacheKey &k,unsigned long long content,int srcLo,std::vector<short> &frames,
              long long &length,long long &loopAt,std::string &mine,std::string *hit=0,bool wait=true) {
	mine.clear() ;
	if (diskDir.empty()) return 0 ;
	long long q=speedQ(k.speed) ;
	std::string own=diskName(k,content,srcLo,q) ;
	{
		std::unique_lock<std::mutex> lk(diskMtx) ;
		if (!wait && inflight.count(own)) return -1 ;
		diskCv.wait(lk,[&]{ return !inflight.count(own) ; }) ;
		inflight.insert(own) ;
	}
	for (int d=0;d<7;d++) {
		long long qq=q+((d+1)/2)*(d%2?-1:1) ;
		std::string nm=d?diskName(k,content,srcLo,qq):own ;
		if (diskLoad(nm,k.channels,frames,length,loopAt)) {
			if (hit) *hit=nm ;
			std::lock_guard<std::mutex> lk(diskMtx) ;
			inflight.erase(own) ;
			diskCv.notify_all() ;
			return 1 ;
		}
	}
	mine=own ;
	return 0 ;
}

std::atomic<bool> diskWake(false) ;
std::condition_variable diskQCv ;

void diskDone(const std::string &mine) {
	if (mine.empty()) return ;
	{
		std::lock_guard<std::mutex> lk(diskMtx) ;
		inflight.erase(mine) ;
		diskCv.notify_all() ;
	}
	diskWake=true ;          // lo que esperaba a este, a buscarlo otra vez
	diskQCv.notify_all() ;
}

std::deque<Entry *> diskQueue ;    // por buscar en la tarjeta (antes de estirar)
std::vector<Entry *> diskWaiting ; // otro lo está estirando: a esperar que acabe

void finish(Entry *e,std::vector<short> &frames,long long total,long long loopAt,bool fromDisk,
            std::chrono::steady_clock::time_point t0) {
	const WarpCacheKey &k=e->key ;
	std::lock_guard<std::mutex> lk(mtx) ;
	e->frames.swap(frames) ;
	e->length=int(total) ;
	e->loopStart=int(loopAt) ;
	bytes+=e->frames.size()*sizeof(short) ;
	e->ready=true ;
	evictLocked(e) ;
	if (getenv("TRK_LOADLOG")) fprintf(stderr,"[WARP] %ld listo %p sp %.5f en %ld ms (%lld cuadros)%s\n",warpMs(),(void*)k.data,k.speed,
	                 (long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-t0).count(),total,
	                 fromDisk?" del disco":"") ;
}

void build(Entry *e) {
	const WarpCacheKey &k=e->key ;
	bool dbg=getenv("TRK_LOADLOG")!=0 ;
	auto t0=std::chrono::steady_clock::now() ;
	std::vector<short> frames ;
	long long total=0, loopAt=-1 ;
	std::string mine=e->diskMine ;
	bool fromDisk=false ;
	if (!e->diskTried) {
		unsigned long long content=contentHash(&e->src[0],e->src.size()) ;
		e->content=content ;
		fromDisk=diskFind(k,content,e->srcLo,frames,total,loopAt,mine)==1 ;
	}
	if (!fromDisk) {
		if (dbg) fprintf(stderr,"[WARP] %ld estirando %p st %d loop %d-%d sp %.5f tr %.4f loop %d\n",warpMs(),(void*)k.data,k.start,k.loopStart,k.loopEnd,k.speed,k.transpose,k.loop) ;
		if (!stretchCore(k,&e->src[0],e->srcLo,frames,total,loopAt,std::function<bool(long long)>())) {
			diskDone(mine) ;
			e->failed=true ;
			return ;
		}
		diskSave(mine,k.channels,frames,total,loopAt) ;
		if (!mine.empty()) speedsPut(regionKey(k,e->content,e->srcLo),k.speed,k.transpose,mine) ;
		diskDone(mine) ;
	}
	finish(e,frames,total,loopAt,fromDisk,t0) ;
}

// trk2als: los hilos de estirado corren solo con lo que sobra del procesador
// (SCHED_IDLE): nunca le quitan el turno al audio ni a la interfaz
void idleThread() {
#ifdef __linux__
	struct sched_param sp ;
	sp.sched_priority=0 ;
	if (sched_setscheduler(0,SCHED_IDLE,&sp)!=0)
		setpriority(PRIO_PROCESS,(id_t)syscall(SYS_gettid),19) ;
#endif
}

void worker(int idx) {
	idleThread() ;
	for (;;) {
		Entry *e ;
		for (;;) {
			int heat=idx>0?heatLevel():0 ;   // (fuera del candado: lee un archivo)
			std::unique_lock<std::mutex> lk(mtx) ;
			cv.wait_for(lk,std::chrono::milliseconds(500),[]{ return !pending.empty() ; }) ;
			if (pending.empty()) continue ;
			if (heat>=2) { lk.unlock() ; std::this_thread::sleep_for(std::chrono::milliseconds(300)) ; continue ; }
			e=pending.front() ;
			pending.pop_front() ;
			busyWorkers++ ;
			break ;
		}
		build(e) ;
		std::lock_guard<std::mutex> lk(mtx) ;
		std::vector<short>().swap(e->src) ;
		busyWorkers-- ;
	}
}

// trk2als: un clip espera algo que se está preparando para la tarjeta (lo
// apartó la prueba del navegador): eso ya no es especulativo
bool clipWaitsOnDisk() {
	std::lock_guard<std::mutex> lk(mtx) ;
	return !diskWaiting.empty() ;
}

// hay algo que la música está esperando (un clip por entrar, un tempo nuevo)
bool urgentWork() {
	std::lock_guard<std::mutex> lk(mtx) ;
	return !pending.empty() || busyWorkers>0 || !diskQueue.empty() || !copyQueue.empty() ;
}

// trk2als: primero la tarjeta, en su propio hilo: lo que ya estaba preparado
// no espera detrás de lo que se está estirando
void diskLoader() {
	for (;;) {
		Entry *e ;
		{
			std::unique_lock<std::mutex> lk(mtx) ;
			diskQCv.wait(lk,[]{ return !diskQueue.empty() || (diskWake.load() && !diskWaiting.empty()) ; }) ;
			if (diskWake.exchange(false)) {
				for (size_t i=0;i<diskWaiting.size();i++) diskQueue.push_back(diskWaiting[i]) ;
				diskWaiting.clear() ;
			}
			if (diskQueue.empty()) continue ;
			e=diskQueue.front() ;
			diskQueue.pop_front() ;
		}
		auto t0=std::chrono::steady_clock::now() ;
		std::vector<short> frames ;
		long long total=0, loopAt=-1 ;
		std::string mine ;
		if (!e->content) e->content=contentHash(&e->src[0],e->src.size()) ;
		std::string hit ;
		int r=diskFind(e->key,e->content,e->srcLo,frames,total,loopAt,mine,&hit,false) ;
		if (r==1) {
			speedsPut(regionKey(e->key,e->content,e->srcLo),e->key.speed,e->key.transpose,hit) ;   // (los de antes no estaban anotados)
			finish(e,frames,total,loopAt,true,t0) ;
			std::lock_guard<std::mutex> lk(mtx) ;
			std::vector<short>().swap(e->src) ;
			continue ;
		}
		if (r<0) {   // otro lo estira: cuando acabe, se busca otra vez (sin trabar a los demás)
			std::lock_guard<std::mutex> lk(mtx) ;
			diskWaiting.push_back(e) ;
			continue ;
		}
		WarpCacheKey k=e->key ;
		unsigned fp=e->fingerprint ;
		{
			std::lock_guard<std::mutex> lk(mtx) ;
			e->diskMine=mine ;
			e->diskTried=true ;
			pending.push_back(e) ;
			cv.notify_all() ;
		}
		// trk2als: mientras se estira, la versión de otro tempo que ya está en
		// la tarjeta: la voz suena con ella a la nueva velocidad (como al
		// mover el tempo) y se pasa a la buena cuando esté
		double altSpeed=0 ;
		float altTr=1.0f ;
		std::string alt ;
		if (k.simpler || !speedsNearest(regionKey(k,e->content,e->srcLo),k.speed,k.transpose,altSpeed,altTr,alt)) continue ;
		std::vector<short> af ;
		long long alen=0, aloop=-1 ;
		if (!diskLoad(alt,k.channels,af,alen,aloop)) continue ;
		Entry *a=new Entry() ;
		a->key=k ;
		a->key.speed=altSpeed ;
		a->key.transpose=altTr ;
		a->fingerprint=fp ;
		a->content=e->content ;
		a->diskTried=true ;
		bool dup=false ;
		std::lock_guard<std::mutex> lk(mtx) ;
		for (size_t i=0;i<entries.size();i++) if (sameKey(entries[i],a->key,fp)) dup=true ;
		if (dup) { delete a ; continue ; }
		a->frames.swap(af) ;
		a->length=int(alen) ;
		a->loopStart=int(aloop) ;
		a->ready=true ;
		a->lastUse=++useClock ;
		entries.push_back(a) ;
		bytes+=a->frames.size()*sizeof(short) ;
		evictLocked(a) ;
		if (getenv("TRK_LOADLOG")) fprintf(stderr,"[WARP] %ld otra versión del disco %p sp %.5f tr %.4f (pidió %.5f tr %.4f): suena con esa mientras\n",
		                                   warpMs(),(void*)k.data,altSpeed,altTr,k.speed,k.transpose) ;
	}
}

} // namespace

void *WarpCache::AcquireAny(const WarpCacheKey &k) {
	if (!enabled || !k.data) return 0 ;
	unsigned fp=fingerprintOf(k) ;
	std::lock_guard<std::mutex> lk(mtx) ;
	Entry *best=0 ;
	double bd=0 ;
	for (size_t i=0;i<entries.size();i++) {
		Entry *e=entries[i] ;
		const WarpCacheKey &a=e->key ;
		if (!e->ready || a.data!=k.data || a.channels!=k.channels || a.start!=k.start ||
		    a.loopStart!=k.loopStart || a.loopEnd!=k.loopEnd || a.loop!=k.loop || e->fingerprint!=fp) continue ;
		double d=a.speed-k.speed ;
		if (d<0) d=-d ;
		if (!best || d<bd) { best=e ; bd=d ; }
	}
	if (best) { best->refs++ ; best->lastUse=++useClock ; }
	return best ;
}

bool WarpCache::Building(const WarpCacheKey &k) {
	if (!enabled || !k.data) return false ;
	unsigned fp=fingerprintOf(k) ;
	std::lock_guard<std::mutex> lk(mtx) ;
	for (size_t i=0;i<entries.size();i++) {
		Entry *e=entries[i] ;
		if (sameKey(e,k,fp)) return !e->ready && !e->failed ;
	}
	return false ;
}

void *WarpCache::Acquire(const WarpCacheKey &k) {
	if (!enabled || !k.data || k.channels<1 || k.channels>2) return 0 ;
	if (k.loopEnd<=k.loopStart || k.speed<=0 || k.start<0 || k.start>=k.loopEnd) return 0 ;
	unsigned fp=fingerprintOf(k) ;
	std::unique_lock<std::mutex> lk(mtx) ;
	for (size_t i=0;i<entries.size();i++) {
		Entry *e=entries[i] ;
		if (!sameKey(e,k,fp)) continue ;
		if (!e->ready) return 0 ;    // estirándose, o no se pudo
		e->refs++ ;
		e->lastUse=++useClock ;
		return e ;
	}
	// nuevo: copiar el pedazo del sample (el original puede cambiar mientras se estira)
	int lo=k.simpler?(k.start<k.loopStart?k.start:k.loopStart):k.loopStart ;
	if (lo<0) lo=0 ;
	size_t n=size_t(k.loopEnd-lo)*k.channels ;
	Entry *e=new Entry() ;
	e->key=k ;
	e->fingerprint=fp ;
	e->lastUse=++useClock ;
	entries.push_back(e) ;
	if (n*sizeof(short)>budget/4) {
		e->failed=true ;    // demasiado largo para estirarlo de antemano
		return 0 ;
	}
	e->srcLo=lo ;
	// trk2als: lo del mismo loop a otra velocidad que todavía no empieza ya
	// no sirve (al mover el tempo de 1 en 1 se formaban todos los de en medio)
	for (size_t i=0;i<pending.size();) {
		Entry *o=pending[i] ;
		const WarpCacheKey &a=o->key ;
		if (o!=e && a.data==k.data && a.channels==k.channels && a.start==k.start &&
		    a.loopStart==k.loopStart && a.loopEnd==k.loopEnd && a.loop==k.loop &&
		    o->fingerprint==fp && o->refs.load()==0) {
			pending.erase(pending.begin()+i) ;
			for (size_t j=0;j<entries.size();j++) if (entries[j]==o) { entries.erase(entries.begin()+j) ; break ; }
			diskDone(o->diskMine) ;   // lo apartado en la tarjeta, libre
			delete o ;
			continue ;
		}
		i++ ;
	}
	// (lo mismo con lo que todavía ni se copia)
	for (size_t i=0;i<copyQueue.size();) {
		Entry *o=copyQueue[i] ;
		const WarpCacheKey &a=o->key ;
		if (a.data==k.data && a.channels==k.channels && a.start==k.start &&
		    a.loopStart==k.loopStart && a.loopEnd==k.loopEnd && a.loop==k.loop &&
		    o->fingerprint==fp && o->refs.load()==0) {
			copyQueue.erase(copyQueue.begin()+i) ;
			for (size_t j=0;j<entries.size();j++) if (entries[j]==o) { entries.erase(entries.begin()+j) ; break ; }
			delete o ;
			continue ;
		}
		i++ ;
	}
	copyQueue.push_back(e) ;   // la copia la hace la pantalla (Service)
	return 0 ;
}

// trk2als: desde el hilo de la pantalla (cada vuelta del ciclo principal):
// copia el pedazo de sample de los pedidos nuevos y los manda a buscar en la
// tarjeta o a estirar. La pantalla es la que suelta los samples, así que aquí
// no pueden desaparecer a media copia (ver DataGone)
void WarpCache::Service() {
	for (;;) {
		Entry *e ;
		WarpCacheKey k ;
		int lo ;
		{
			std::lock_guard<std::mutex> lk(mtx) ;
			if (copyQueue.empty()) return ;
			e=copyQueue.front() ;
			copyQueue.pop_front() ;
			k=e->key ;
			lo=e->srcLo ;
		}
		// (fuera del candado: el audio no espera a la copia)
		size_t n=size_t(k.loopEnd-lo)*k.channels ;
		std::vector<short> src(k.data+size_t(lo)*k.channels,k.data+size_t(lo)*k.channels+n) ;
		{
			std::lock_guard<std::mutex> lk(mtx) ;
			e->src.swap(src) ;
			diskQueue.push_back(e) ;
			if (!workerStarted) {
				std::thread(diskLoader).detach() ;
				workerStarted=true ;
				// la RG353V tiene 4 núcleos: uno para el audio, otro para la interfaz
				unsigned nw=std::thread::hardware_concurrency() ;
				nw=(nw>2)?nw-2:1 ;
				if (nw>2) nw=2 ;
				if (getenv("TRK_WORKERS")) nw=atoi(getenv("TRK_WORKERS")) ;   // (pruebas)
				if (nw<1) nw=1 ;
				for (unsigned i=0;i<nw;i++) std::thread(worker,int(i)).detach() ;
			}
		}
		diskQCv.notify_one() ;
	}
}

// trk2als: un sample se suelta (o se cambia su memoria): lo que esperaba
// copiarse de ahí ya no se pide
void WarpCache::DataGone(const void *data) {
	if (!data) return ;
	std::lock_guard<std::mutex> lk(mtx) ;
	for (size_t i=0;i<copyQueue.size();) {
		Entry *o=copyQueue[i] ;
		if ((const void *)o->key.data!=data || o->refs.load()>0) { i++ ; continue ; }
		copyQueue.erase(copyQueue.begin()+i) ;
		for (size_t j=0;j<entries.size();j++) if (entries[j]==o) { entries.erase(entries.begin()+j) ; break ; }
		delete o ;
	}
}

void WarpCache::AddRef(void *h) { if (h) ((Entry *)h)->refs++ ; }
void WarpCache::Release(void *h) { if (h) ((Entry *)h)->refs-- ; }
const short *WarpCache::Frames(void *h) { return &((Entry *)h)->frames[0] ; }
int WarpCache::Length(void *h) { return ((Entry *)h)->length ; }
int WarpCache::LoopStart(void *h) { return ((Entry *)h)->loopStart ; }
int WarpCache::Start(void *h) { return ((Entry *)h)->key.start ; }
double WarpCache::Speed(void *h) { return ((Entry *)h)->key.speed ; }
float WarpCache::Transpose(void *h) { return ((Entry *)h)->key.transpose ; }
bool WarpCache::Matches(void *h,double speed,float transpose) {
	Entry *e=(Entry *)h ;
	// trk2als: una diferencia de menos de 0.15% no se oye: el mismo
	double d=e->key.speed-speed ;
	if (d<0) d=-d ;
	return d<=speed*0.0015 && e->key.transpose==transpose ;
}
void WarpCache::SetBudget(int mb) {
	std::lock_guard<std::mutex> lk(mtx) ;
	budget=size_t(mb>0?mb:1)*1024*1024 ;
}
void WarpCache::SetEnabled(bool) {}
bool WarpCache::Enabled() { return enabled ; }


/************************************************************
 trk2als: pre-escucha de un loop en complex
 ************************************************************/
#include "Application/Instruments/WavFile.h"
#include <fstream>

namespace {
std::atomic<int> pvGen(0), pvDone(0), pvFail(0) ;

void pvPut16(std::ofstream &f,int v) { f.put(char(v&255)) ; f.put(char((v>>8)&255)) ; }
void pvPut32(std::ofstream &f,long v) { pvPut16(f,int(v&0xFFFF)) ; pvPut16(f,int((v>>16)&0xFFFF)) ; }

bool pvWrite(const std::string &out,const short *frames,int ch,long total) {
	std::ofstream f(out.c_str(),std::ios::binary) ;
	if (!f) return false ;
	long bytes=long(total*ch*2) ;
	f.write("RIFF",4) ; pvPut32(f,36+bytes) ; f.write("WAVEfmt ",8) ;
	pvPut32(f,16) ; pvPut16(f,1) ; pvPut16(f,ch) ; pvPut32(f,44100) ;
	pvPut32(f,44100L*ch*2) ; pvPut16(f,ch*2) ; pvPut16(f,16) ;
	f.write("data",4) ; pvPut32(f,bytes) ;
	f.write((const char *)frames,bytes) ;
	f.close() ;
	return true ;
}

std::mutex pvFinish ;   // lo que se termina de preparar, de uno en uno

void indexPut(const std::string &file,int tempo,const std::string &name) ;

// la prueba: una vuelta a tempo (lo mismo que la primera vuelta del
// pre-render de un clip que empieza en el 0). Cuando ya sonó, sigue con la
// segunda vuelta y lo guarda en la tarjeta: el loop queda preparado
void pvJob(int gen,std::string in,std::string out,double ratio,float transpose,int tempo) {
	idleThread() ;
	WavFile *w=WavFile::Open(in.c_str()) ;
	long n=w?w->GetSize(-1):0 ;
	int ch=w?w->GetChannelCount(-1):0 ;
	if (!w || n<=0 || ch<1 || ch>2 || ratio<=0 || !w->GetBuffer(0,n)) {
		delete w ;
		if (pvGen.load()==gen) pvFail.store(gen) ;
		return ;
	}
	std::vector<short> src((short *)w->GetSampleBuffer(-1),(short *)w->GetSampleBuffer(-1)+n*ch) ;
	delete w ;
	if (pvGen.load()!=gen) return ;   // ya pidieron otro
	WarpCacheKey k ;
	k.data=&src[0] ; k.channels=ch ; k.start=0 ; k.loopStart=0 ; k.loopEnd=int(n) ;
	k.simpler=false ; k.loop=true ; k.speed=ratio ; k.transpose=transpose ;
	std::vector<short> frames ;
	long long total=0, loopAt=-1 ;
	unsigned long long content=contentHash(&src[0],src.size()) ;
	std::string mine, hit ;
	if (diskFind(k,content,0,frames,total,loopAt,mine,&hit)==1) {
		if (pvGen.load()!=gen) return ;
		if (loopAt>0 && pvWrite(out,&frames[0],ch,long(loopAt))) {
			indexPut(in,tempo,hit) ;
			if (pvGen.load()==gen) pvDone.store(gen) ;
		} else if (pvGen.load()==gen) pvFail.store(gen) ;
		return ;
	}
	bool sounded=false, finishing=false ;
	std::unique_lock<std::mutex> fin(pvFinish,std::defer_lock) ;
	bool dbg=getenv("TRK_LOADLOG")!=0, paused=false ;
	auto progress=[&](long long done)->bool {
		// trk2als: la música primero: la prueba espera mientras un clip espera
		// lo suyo, y lo de dejarlo preparado, también si la consola está tibia
		for (;;) {
			// (con calor, la segunda vuelta espera... salvo que un clip la esté
			// esperando: antes se quedaban los dos esperando mientras la
			// consola siguiera tibia, y el clip no sonaba)
			bool wait=urgentWork() || (sounded && heatLevel()>=1 && !clipWaitsOnDisk()) ;
			if (!wait) break ;
			if (!sounded && pvGen.load()!=gen) return false ;
			if (!paused && dbg) fprintf(stderr,"[WARP] %ld preparar en el navegador: en pausa\n",warpMs()) ;
			paused=true ;
			std::this_thread::sleep_for(std::chrono::milliseconds(50)) ;
		}
		if (paused && dbg) fprintf(stderr,"[WARP] %ld preparar en el navegador: sigue\n",warpMs()) ;
		paused=false ;
		if (!sounded) {
			if (pvGen.load()!=gen) return false ;
			if (loopAt>0 && done>=loopAt) {   // la primera vuelta: a sonar
				sounded=true ;
				if (pvWrite(out,&frames[0],ch,long(loopAt))) { if (pvGen.load()==gen) pvDone.store(gen) ; }
				else if (pvGen.load()==gen) pvFail.store(gen) ;
			}
			return true ;
		}
		if (!finishing) { finishing=true ; fin.lock() ; }   // la segunda, sin prisa
		return true ;
	} ;
	bool ok=stretchCore(k,&src[0],0,frames,total,loopAt,progress) ;
	if (ok && !sounded) {   // (sin segunda vuelta: no pasa con loop)
		if (pvGen.load()==gen) pvFail.store(gen) ;
		ok=false ;
	}
	if (ok && !mine.empty()) {
		diskSave(mine,ch,frames,total,loopAt) ;
		speedsPut(regionKey(k,content,0),ratio,transpose,mine) ;
		indexPut(in,tempo,mine) ;
	} else if (!ok && !sounded && pvGen.load()==gen) pvFail.store(gen) ;
	diskDone(mine) ;
}

// --- el índice del navegador: qué archivo quedó preparado a qué tempo ------

std::string indexKey(const std::string &file,int tempo) {
	struct stat st ;
	long long size=stat(file.c_str(),&st)?-1:(long long)st.st_size ;
	char b[48] ;
	snprintf(b,sizeof(b),"%d|%lld|",tempo,size) ;
	return b+file ;
}

void indexLoadLocked() {
	if (indexLoaded || diskDir.empty()) return ;
	indexLoaded=true ;
	std::ifstream f((diskDir+"/index.txt").c_str()) ;
	std::string line ;
	while (std::getline(f,line)) {
		size_t t=line.rfind('\t') ;
		if (t==std::string::npos) continue ;
		std::string key=line.substr(0,t) ;
		if (!indexMap.count(key)) pathCount[key.substr(key.find('|')+1)]++ ;
		indexMap[key]=line.substr(t+1) ;
	}
}

void indexPut(const std::string &file,int tempo,const std::string &name) {
	if (diskDir.empty() || tempo<=0 || name.empty()) return ;
	std::string key=indexKey(file,tempo) ;
	{
		std::lock_guard<std::mutex> lk(diskMtx) ;
		indexLoadLocked() ;
		if (indexMap.count(key) && indexMap[key]==name) return ;
		if (!indexMap.count(key)) pathCount[key.substr(key.find('|')+1)]++ ;
		indexMap[key]=name ;
		if (indexMap.size()>4000) {   // muy grande: se reescribe sin lo que ya no está
			std::ofstream f((diskDir+"/index.txt").c_str(),std::ios::trunc) ;
			for (std::map<std::string,std::string>::iterator it=indexMap.begin();it!=indexMap.end();) {
				struct stat st ;
				if (stat((diskDir+"/"+it->second).c_str(),&st)) { indexMap.erase(it++) ; continue ; }
				f<<it->first<<'\t'<<it->second<<'\n' ;
				++it ;
			}
		} else {
			std::ofstream f((diskDir+"/index.txt").c_str(),std::ios::app) ;
			f<<key<<'\t'<<name<<'\n' ;
		}
	}
	diskGen++ ;
}
}

int WarpPreview::Request(const char *in,const char *out,double ratio,float transpose,int tempo) {
	int gen=++pvGen ;
	std::thread(pvJob,gen,std::string(in),std::string(out),ratio,transpose,tempo).detach() ;
	return gen ;
}
bool WarpPreview::Ready(int job) { return job>0 && pvDone.load()==job && pvGen.load()==job ; }
bool WarpPreview::Failed(int job) { return job>0 && pvFail.load()==job ; }

int WarpCache::HeatLevel() { return heatLevel() ; }

void WarpCache::SetHeat(int warm,int hot) {
	if (warm>0) heatWarm=warm ;
	if (hot>0) heatHot=hot ;
}

void WarpDisk::SetDir(const char *dir,int mb) {
	std::lock_guard<std::mutex> lk(diskMtx) ;
	if (!dir || mb<=0) { diskDir.clear() ; return ; }
	mkdir(dir,0755) ;
	struct stat st ;
	if (stat(dir,&st) || !S_ISDIR(st.st_mode)) { diskDir.clear() ; return ; }
	diskDir=dir ;
	diskMax=size_t(mb)*1024*1024 ;
	indexLoaded=false ;
	indexMap.clear() ;
	pathCount.clear() ;
	speedsLoaded=false ;
	speedsMap.clear() ;
}

int WarpDisk::Prepared(const char *file,int tempo) {
	if (!file) return 0 ;
	std::string name ;
	bool other=false ;
	{
		std::lock_guard<std::mutex> lk(diskMtx) ;
		if (diskDir.empty()) return 0 ;
		indexLoadLocked() ;
		std::string key=indexKey(file,tempo) ;
		std::map<std::string,std::string>::iterator it=indexMap.find(key) ;
		if (it!=indexMap.end()) name=it->second ;
		other=pathCount[key.substr(key.find('|')+1)]>0 ;
	}
	struct stat st ;
	if (!name.empty() && !stat((diskDir+"/"+name).c_str(),&st)) return 2 ;
	return other?1:0 ;
}

int WarpDisk::Generation() { return diskGen.load() ; }

// SoundTouch, aquí mismo (al final: sus macros no tocan lo de arriba)
#include "../../Externals/soundtouch/AAFilter.cpp"
#include "../../Externals/soundtouch/FIFOSampleBuffer.cpp"
#include "../../Externals/soundtouch/FIRFilter.cpp"
#include "../../Externals/soundtouch/InterpolateCubic.cpp"
#include "../../Externals/soundtouch/InterpolateLinear.cpp"
#undef PI
#include "../../Externals/soundtouch/InterpolateShannon.cpp"
#include "../../Externals/soundtouch/RateTransposer.cpp"
#include "../../Externals/soundtouch/SoundTouch.cpp"
#include "../../Externals/soundtouch/cpu_detect_x86.cpp"
#include "../../Externals/soundtouch/TDStretch.cpp"

#else   // compilador viejo: sin complex (se toca como re-pitch)

WarpStretch::WarpStretch():impl_(NULL),channels_(0) {}
WarpStretch::~WarpStretch() {}
bool WarpStretch::Available() { return false ; }
void WarpStretch::SetComplex(bool) {}
void WarpStretch::SetQuality(int,bool) {}
void *WarpCache::Acquire(const WarpCacheKey &) { return 0 ; }
bool WarpCache::Building(const WarpCacheKey &) { return false ; }
void *WarpCache::AcquireAny(const WarpCacheKey &) { return 0 ; }
void WarpCache::Service() {}
void WarpCache::DataGone(const void *) {}
int WarpPreview::Request(const char *,const char *,double,float,int) { return 0 ; }
void WarpDisk::SetDir(const char *,int) {}
int WarpDisk::Prepared(const char *,int) { return 0 ; }
int WarpDisk::Generation() { return 0 ; }
bool WarpPreview::Ready(int) { return false ; }
bool WarpPreview::Failed(int) { return true ; }
void WarpCache::AddRef(void *) {}
void WarpCache::Release(void *) {}
const short *WarpCache::Frames(void *) { return 0 ; }
int WarpCache::Length(void *) { return 0 ; }
int WarpCache::LoopStart(void *) { return -1 ; }
int WarpCache::Start(void *) { return 0 ; }
bool WarpCache::Matches(void *,double,float) { return false ; }
double WarpCache::Speed(void *) { return 1.0 ; }
float WarpCache::Transpose(void *) { return 1.0f ; }
void WarpCache::SetBudget(int) {}
void WarpCache::SetEnabled(bool) {}
void WarpCache::SetHeat(int,int) {}
int WarpCache::HeatLevel() { return 0 ; }
bool WarpCache::Enabled() { return false ; }
void WarpStretch::Configure(int channels,int) { channels_=channels ; }
void WarpStretch::Reset() {}
void WarpStretch::SetTranspose(float) {}
int WarpStretch::InputLatency() { return 0 ; }
int WarpStretch::OutputLatency() { return 0 ; }
void WarpStretch::Seek(float **,int,double) {}
void WarpStretch::Process(float **,int,float **,int) {}
void WarpStretch::SetEngine(int) {}
void WarpStretch::Prepare(int,int) {}
WarpStretch *WarpStretch::Take(int) { return 0 ; }
void WarpStretch::SetSpeed(double) {}

#endif
