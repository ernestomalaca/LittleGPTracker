
#include "MixBus.h"

#include "InsertFx.h"
void MasterBus::PreVolume(fixed *buffer,int samplecount) {
	InsertFx::Process(InsertFx::MASTER,buffer,samplecount) ;
}
