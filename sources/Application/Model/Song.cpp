#include "Song.h"
#include "System/System/System.h"
#include "Application/Utils/HexBuffers.h"
#include <string.h>

Song::Song():Persistent("SONG") {
	data_=(unsigned char *)SYS_MALLOC(SONG_CHANNEL_COUNT*SONG_ROW_COUNT) ;
	memset(data_,0xFF,SONG_CHANNEL_COUNT*SONG_ROW_COUNT) ;
	clips_=new ClipBank() ;
	audioClips_=new ClipBank("AUDIOLANES",AUDIO_CLIP_MAX_PAGES) ;
	memset(sceneRep_,0,sizeof(sceneRep_)) ;
	memset(noStop_,0,sizeof(noStop_)) ;
	followOff_=false ;
} ;

Song::~Song() {
	if (data_!=NULL) SYS_FREE (data_) ;
	delete clips_ ;
	delete audioClips_ ;
} ;

void Song::SaveContent(TiXmlNode *node) {
	saveHexBuffer(node,"SONG",data_,SONG_ROW_COUNT*SONG_CHANNEL_COUNT) ;
	clips_->Save(node) ;
	audioClips_->Save(node) ;
	bool any=false ;
	for (int i=0;i<SONG_ROW_COUNT;i++) any|=sceneRep_[i]!=0 ;
	if (any) saveHexBuffer(node,"SCENEREP",sceneRep_,SONG_ROW_COUNT) ;
	any=false ;
	for (int i=0;i<SONG_ROW_COUNT*SONG_CHANNEL_COUNT;i++) any|=noStop_[i]!=0 ;
	if (any) saveHexBuffer(node,"NOSTOP",noStop_,SONG_ROW_COUNT*SONG_CHANNEL_COUNT) ;
	if (followOff_) { unsigned char off=1 ; saveHexBuffer(node,"SCENEOFF",&off,1) ; }
} ;

void Song::RestoreContent(TiXmlElement *element) {
	TiXmlElement *current=element->FirstChildElement() ;
	while(current) {
		const char *value=current->Value() ;
		if (!strcmp("SONG",value)) restoreHexBuffer(current,data_) ;
		if (!strcmp("CLIPS",value)) clips_->Restore(current) ;
		if (!strcmp("AUDIOLANES",value)) audioClips_->Restore(current) ;
		if (!strcmp("SCENEREP",value)) restoreHexBuffer(current,sceneRep_) ;
		if (!strcmp("NOSTOP",value)) restoreHexBuffer(current,noStop_) ;
		if (!strcmp("SCENEOFF",value)) { unsigned char off[64]={0} ; restoreHexBuffer(current,off) ; followOff_=off[0]!=0 ; }
		current=current->NextSiblingElement() ;
	}
} ;
