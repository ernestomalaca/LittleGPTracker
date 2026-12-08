// trk2als: lo poquito de SDL que usa el motor del sinte (candados y el
// reloj), para el plugin: así no hay que meter SDL entero en Live
#ifndef _CHANCHO_SDL_COMPAT_H_
#define _CHANCHO_SDL_COMPAT_H_

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>   // (SDL.h los trae: el código de Chancho cuenta con ellos)

typedef uint8_t Uint8 ;
typedef int8_t Sint8 ;
typedef uint16_t Uint16 ;
typedef int16_t Sint16 ;
typedef uint32_t Uint32 ;
typedef int32_t Sint32 ;
typedef uint64_t Uint64 ;
typedef int64_t Sint64 ;

typedef struct SDL_mutex SDL_mutex ;
typedef unsigned long SDL_threadID ;

#define SDL_MUTEX_TIMEDOUT 1

SDL_mutex *SDL_CreateMutex(void) ;
void SDL_DestroyMutex(SDL_mutex *m) ;
int SDL_LockMutex(SDL_mutex *m) ;
int SDL_TryLockMutex(SDL_mutex *m) ;
int SDL_UnlockMutex(SDL_mutex *m) ;
SDL_threadID SDL_ThreadID(void) ;
Uint32 SDL_GetTicks(void) ;
void SDL_Delay(Uint32 ms) ;

#endif
