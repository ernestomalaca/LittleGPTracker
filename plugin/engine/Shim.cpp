// trk2als: lo poco de la consola que el sinte toca y aquí no existe: el
// Player (dónde va la canción) y el candado del mezclador

#include "Application/Player/Player.h"
#include "Application/Mixer/MixerService.h"

__thread const double *g_hostSongBeats = 0 ;   // (en Chancho entero vive en Player.cpp)

static char fakePlayer[8] ;
Player *Player::GetInstance() { return (Player *)fakePlayer ; }   // (solo para SongBeats y Phys: no tocan nada)
double Player::SongBeats() { return g_hostSongBeats ? *g_hostSongBeats : 0 ; }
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
