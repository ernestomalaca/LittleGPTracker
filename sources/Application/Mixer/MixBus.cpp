
#include "MixBus.h"

#include "InsertFx.h"
int MasterBus::FirstModule(int samplecount) {
	return InsertFx::KeyBegin(samplecount) ;
}

void MasterBus::PreVolume(fixed *buffer,int samplecount) {
	InsertFx::Process(InsertFx::MASTER,buffer,samplecount) ;
}
