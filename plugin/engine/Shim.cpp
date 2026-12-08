// trk2als: lo poco de la consola que el sinte toca y aquí no existe: el
// Player (dónde va la canción) y el candado del mezclador

#include "Application/Player/Player.h"
#include "Application/Mixer/MixerService.h"

extern thread_local double g_chanchoSongBeats ;

static char fakePlayer[8] ;
Player *Player::GetInstance() { return (Player *)fakePlayer ; }   // (solo para SongBeats y Phys: no tocan nada)
double Player::SongBeats() { return g_chanchoSongBeats ; }
int Player::Phys(int track) { return track ; }

MixerService::MixerService() {}
MixerService::~MixerService() {}
void MixerService::Lock() {}
void MixerService::Unlock() {}
int MixerService::ReleaseAll() { return 0 ; }
void MixerService::Reacquire(int) {}
void MixerService::Update(Observable &, I_ObservableData *) {}
void MixerService::Execute(FourCC, float) {}
MixBus *MixerService::GetMixBus(int) { return 0 ; }
