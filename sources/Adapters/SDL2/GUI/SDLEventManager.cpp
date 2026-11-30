
#include "SDLEventManager.h"
#include "Application/Application.h"
#include "Application/Model/Config.h"
#include "System/Console/Trace.h"
#include "UIFramework/BasicDatas/GUIEvent.h"
#include "SDLGUIWindowImp.h"
#include "Application/Instruments/Sticks.h"
#include "Application/Player/SysVolume.h"
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
bool SDLEventManager::finished_=false ;
bool SDLEventManager::dumpEvent_=false ;

SDLEventManager::SDLEventManager() 
{
}

SDLEventManager::~SDLEventManager() 
{
}

bool SDLEventManager::Init() 
{
	EventManager::Init() ;
	
	// trk2als: para probar sin consola, TRK_STICK="x,y,x,y" deja las palancas ahí
	if (getenv("TRK_STICK")) {
		float a[4]={0,0,0,0} ;
		sscanf(getenv("TRK_STICK"),"%f,%f,%f,%f",&a[0],&a[1],&a[2],&a[3]) ;
		for (int k=0;k<4;k++) chanchoStick[k]=a[k] ;
	}
	if ( SDL_Init(SDL_INIT_VIDEO|SDL_INIT_JOYSTICK|SDL_INIT_TIMER) < 0 )
  {
		return false;
	}
  
	SDL_ShowCursor(SDL_DISABLE);
	
	atexit(SDL_Quit) ;
	
  SDL_InitSubSystem(SDL_INIT_JOYSTICK);

	// macOS: los controles (p. ej. 8BitDo por Bluetooth) aparecen hasta que SDL
	// procesa eventos; esperamos hasta ~500 ms para no perderlos al arrancar
	for (int t = 0; t < 50 && SDL_NumJoysticks() == 0; t++) {
		SDL_PumpEvents();
		SDL_Delay(10);
	}

	int joyCount=SDL_NumJoysticks() ;
	joyCount=(joyCount>MAX_JOY_COUNT)?MAX_JOY_COUNT:joyCount ;

	keyboardCS_=new KeyboardControllerSource("keyboard") ;
	const char *dumpIt=Config::GetInstance()->GetValue("DUMPEVENT") ;
	if ((dumpIt)&&(!strcmp(dumpIt,"YES")))
  {
		dumpEvent_=true ;
	}

	for (int i=0;i<MAX_JOY_COUNT;i++) 
  {
		joystick_[i]=0 ;
		buttonCS_[i]=0 ;
		joystickCS_[i]=0 ;
	}
    
	for (int i=0;i<joyCount;i++) 
  {
		char sourceName[128] ;
		joystick_[i]=SDL_JoystickOpen(i) ;
    Trace::Log("EVENT","joystick[%d]=%x",i,joystick_[i]) ;
		Trace::Log("EVENT","Number of axis:%d",SDL_JoystickNumAxes(joystick_[i])) ;
		Trace::Log("EVENT","Number of buttons:%d",SDL_JoystickNumButtons(joystick_[i])) ;
		Trace::Log("EVENT","Number of hats:%d",SDL_JoystickNumHats(joystick_[i])) ;
		sprintf(sourceName,"buttonJoy%d",i) ;
		buttonCS_[i]=new ButtonControllerSource(sourceName) ;
		sprintf(sourceName,"axisJoy%d",i) ;
		joystickCS_[i]=new JoystickControllerSource(sourceName) ;
		sprintf(sourceName,"hatJoy%d",i) ;
		hatCS_[i]=new HatControllerSource(sourceName) ;
	}
  
	return true ;
} 

int SDLEventManager::MainLoop() 
{
	GUIWindow *appWindow=Application::GetInstance()->GetWindow() ;
	SDLGUIWindowImp *sdlWindow=(SDLGUIWindowImp *)appWindow->GetImpWindow() ;
	while (!finished_)
	{
		SDL_Event event;
		AppBusy(false) ;
		if (SDL_WaitEvent(&event)) 
    {
			AppBusy(true) ;
			switch (event.type) {
				case SDL_KEYDOWN:
					if (dumpEvent_) 
          {
                        Trace::Log("EVENT","key(%s:%d):%d",SDL_GetScancodeName(event.key.keysym.scancode),event.key.keysym.scancode,1) ;
					}
                    keyboardCS_->SetKey((int)event.key.keysym.scancode,true) ;
					// trk2als: teclas de volumen (si el hilo no tiene los botones él mismo)
					if ((event.key.keysym.scancode==SDL_SCANCODE_VOLUMEUP || event.key.keysym.scancode==SDL_SCANCODE_VOLUMEDOWN) && !SysVolume::HasKeys())
						SysVolume::Step(event.key.keysym.scancode==SDL_SCANCODE_VOLUMEUP ? 1 : -1) ;
					// trk2als: para probar sin consola (con TRK_STICK): j y k son el clic de las palancas
					if (getenv("TRK_STICK") && (event.key.keysym.scancode==SDL_SCANCODE_J || event.key.keysym.scancode==SDL_SCANCODE_K))
						chanchoStickClick[event.key.keysym.scancode==SDL_SCANCODE_J?0:1]++ ;
					break ;

				case SDL_KEYUP:
					if (dumpEvent_) 
          {
                        Trace::Log("EVENT","key(%s:%d):%d",SDL_GetScancodeName(event.key.keysym.scancode),event.key.keysym.scancode,0) ;
					}
                    keyboardCS_->SetKey((int)event.key.keysym.scancode,false) ;
					break ;


				case SDL_JOYBUTTONDOWN:
					if (dumpEvent_) {
						Trace::Log("EVENT","but(%d):%d down",event.jbutton.which,event.jbutton.button) ;
					}
					buttonCS_[event.jbutton.which]->SetButton(event.jbutton.button,true) ;
					// trk2als: el clic de las palancas (11 izquierda, 12 derecha)
					if (event.jbutton.which==0 && (event.jbutton.button==11 || event.jbutton.button==12))
						chanchoStickClick[event.jbutton.button-11]++ ;
					break ;
				case SDL_JOYBUTTONUP:
					if (dumpEvent_) {
						Trace::Log("EVENT","but(%d):%d",event.button.which,event.jbutton.button) ;
					}
					buttonCS_[event.jbutton.which]->SetButton(event.jbutton.button,false) ;
					break ;
				case SDL_JOYAXISMOTION:
					if (dumpEvent_) {
						Trace::Log("EVENT","joy(%d)::%d=%d",event.jaxis.which,event.jaxis.axis,event.jaxis.value) ;
					}
					joystickCS_[event.jaxis.which]->SetAxis(event.jaxis.axis,float(event.jaxis.value)/32767.0f) ;
					// trk2als: las palancas de la consola (0,1 izquierda; 2,3
					// derecha), con un margen al centro porque no regresan exacto
					if (event.jaxis.which==0 && event.jaxis.axis<4) {
						float f=float(event.jaxis.value)/32767.0f ;
						const float dz=0.15f ;
						if (f>dz) f=(f-dz)/(1.0f-dz) ;
						else if (f<-dz) f=(f+dz)/(1.0f-dz) ;
						else f=0 ;
						if (f>1) f=1 ;
						if (f<-1) f=-1 ;
						if (event.jaxis.axis&1) f=-f ;   // (arriba es positivo)
						// la sensibilidad es una curva: a fondo siempre se llega al
						// extremo del mapeo; con menos, el centro responde más fino
						{
							float e=1.0f+(1.0f-chanchoStickSens)*2.0f ;   // (100 %: directa; 50 %: al cuadrado)
							f=(f<0)?-powf(-f,e):powf(f,e) ;
						}
						// fijada: no cuenta hasta que regrese al centro
						if (chanchoStickHold[event.jaxis.axis]) {
							if (f>-0.02f && f<0.02f) chanchoStickHold[event.jaxis.axis]=false ;
							f=0 ;
						}
						chanchoStick[event.jaxis.axis]=f ;
					}
					break ;
				case SDL_JOYHATMOTION:
					if (dumpEvent_)
          {
						for (int i=0;i<4;i++)
            {
							int mask = 1<<i ;
							if (event.jhat.value&mask)
              {
								Trace::Log("EVENT","hat(%d)::%d::%d",event.jhat.which,event.jhat.hat,i) ;
							}
						}
					}
					hatCS_[event.jhat.which]->SetHat(event.jhat.hat,event.jhat.value) ;
					break ;
				case SDL_JOYBALLMOTION:
					if (dumpEvent_)
          {
						Trace::Log("EVENT","ball(%d)::%d=(%d,%d)",event.jball.which,event.jball.ball,event.jball.xrel,event.jball.yrel) ;
					}
					break ;
		}

			switch (event.type) 
			{

				case SDL_QUIT:
					sdlWindow->ProcessQuit() ;
					break ;
                case SDL_WINDOWEVENT:
                    switch (event.window.event)
                    {
                        case SDL_WINDOWEVENT_EXPOSED:
                        case SDL_WINDOWEVENT_RESIZED:
                        case SDL_WINDOWEVENT_SIZE_CHANGED:
                            sdlWindow->ProcessExpose() ;
                            break;
                    }
					break ;
				case SDL_USEREVENT:
					sdlWindow->ProcessUserEvent(event) ;
					break ;
			}
		}
	}
	return 0 ;
} ;



void SDLEventManager::PostQuitMessage()
{
  Trace::Log("EVENT","SDEM:PostQuitMessage()") ;
	finished_=true  ;
} ; 


int SDLEventManager::GetKeyCode(const char *key)
{
    return SDL_GetScancodeFromName(key);
}
