#include "PersistencyService.h"
#include "Application/Mixer/MixerService.h"
#include "System/System/System.h"
#include "System/Console/Trace.h"
#include "Persistent.h"
#include "Externals/Compression/lz.h"
#include "System/Console/Trace.h"
#include "Foundation/Types/Types.h"
#include "Application/Instruments/SamplePool.h"

PersistencyService::PersistencyService():Service(MAKE_FOURCC('S','V','P','S')) {
} ;

void PersistencyService::Save(const char *name) {

    Path filename(name);
	unsigned long t0=System::GetInstance()->GetClock() ;

    TiXmlDocument doc(filename.GetPath());
    TiXmlElement first("LITTLEGPTRACKER") ;
	TiXmlNode *node=doc.InsertEndChild(first) ;

	// Loop on all registered service
	// accumulating XML flow
	
	IteratorPtr<SubService> it(GetIterator()) ;
	for (it->Begin();!it->IsDone();it->Next()) {
		Persistent *currentItem=(Persistent *)&it->CurrentItem() ;
		currentItem->Save(node) ;
	} ;

	// trk2als: cada botón llega con el mezclador trabado. Armar el documento
	// es rápido y lee el proyecto (con el candado puesto); escribirlo a la
	// tarjeta tarda, y si se hace trabado el audio se queda sin turno: al
	// guardar con música sonando daba un sobresalto. El candado se suelta
	// mientras se escribe
	unsigned long t1=System::GetInstance()->GetClock() ;
	MixerService *ms=MixerService::GetInstance() ;
	int held=ms?ms->ReleaseAll():0 ;
	doc.SaveFile() ;
	SamplePool::GetInstance()->SaveRefs() ;   // trk2als: los samples por referencia
	if (ms) ms->Reacquire(held) ;
	unsigned long t2=System::GetInstance()->GetClock() ;
	Trace::Log("GUARDAR","armar %lu ms (con el audio trabado), escribir %lu ms (suelto)",t1-t0,t2-t1) ;
};

bool PersistencyService::Load() {

	Path filename("project:lgptsav.dat") ;
	PersistencyDocument doc( filename.GetPath() );

	// Try opening the file
	
	FileSystem *fs=FileSystem::GetInstance() ;
	I_File *file=fs->Open(filename.GetPath().c_str(),"r") ;
	if (!file) return false ;
	
	// get file size and read all buffer
	
	file->Seek(0,SEEK_END) ;
	int length=file->Tell() ;

	// trk2als: un byte extra en cero; TinyXML lee hasta encontrarlo
	unsigned char *compBuffer=(unsigned char *)SYS_MALLOC(length+1) ;

  file->Seek(0,SEEK_SET) ;
	file->Read(compBuffer,1,length) ;
	compBuffer[length]=0 ;
	file->Close();
	delete file ;
	
	if (!doc.Parse((char *)compBuffer)) {
        
		// Get uncompressed buffer size from first byte
		
		int offset=sizeof(int) ;
		int fullLength ;
		memcpy(&fullLength,compBuffer,offset) ;
		
		// Allocate a buffer to decompress data
		
		unsigned char *xmlSource=(unsigned char *)SYS_MALLOC(fullLength) ;
		if (!xmlSource) {
			Trace::Error("could not allocate space for %d bytes") ;
			return false ;
		}

    LZ_Uncompress(compBuffer+offset,xmlSource,length-offset);

		// Initialize XML document on decompressed buffer
		doc.Parse((char *)xmlSource) ;

		SYS_FREE(xmlSource) ;

		
	} ; 
	SYS_FREE(compBuffer) ;

	TiXmlNode* node = 0;
	node = doc.FirstChild( "LITTLEGPTRACKER" );
	if (!node) {
		Trace::Error("could not find master node") ;
		return false ;
	};

	TiXmlElement* element =node->ToElement();
	node = element->FirstChildElement() ;
	if (node) {
		element = node->ToElement();
		while (element) {
			IteratorPtr<SubService> it(GetIterator()) ;
			for (it->Begin();!it->IsDone();it->Next()) {
				Persistent *currentItem=(Persistent *)&it->CurrentItem() ;
				if (currentItem->Restore(element)) {
					break ;
				} ;
			}
			element = element->NextSiblingElement();
		} ;
	}
	return true ;
} ;
