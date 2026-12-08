#ifndef _AUDIO_IO_H_
#define _AUDIO_IO_H_

// trk2als: la entrada y la salida de audio (Proyecto > Audio). Una sola de
// cada una para todos los proyectos (config.xml: AUDIOIN, AUDIOOUT), por el
// nombre de la tarjeta de ALSA ("SINCO"), porque su número cambia al
// reconectarla. Todo a 44100 Hz y 16 bits (si el aparato no puede, ALSA
// convierte por debajo).
//
// - Salida: si se desconecta la elegida, suena por la de la consola (con
//   aviso) y regresa sola cuando vuelve. "desactivado": no suena ni avanza nada.
// - Entrada: si se desconecta, queda sin entrada (no se cambia sola a otra).

#include <string>
#include <vector>

namespace AudioIO {

struct Dev {
	int card ;            // número de ALSA (cambia al reconectar)
	std::string id ;      // el nombre que se guarda ("SINCO", "rockchiprk817co")
	std::string name ;    // el que se ve ("consola", "SINCO")
	bool in, out ;        // puede grabar / sonar
	bool console ;        // la de la consola (no USB)
} ;

void List(std::vector<Dev> &out) ;   // lo que hay ahora (sin HDMI)

// --- entrada
void Start() ;                       // al arrancar (abre la guardada si está)
std::string InputId() ;              // "" = desactivado
std::string InputName() ;            // para mostrar ("desactivado", "micro consola", "SINCO")
void SetInput(const std::string &id) ; // "" desactiva; se guarda
bool InputOn() ;                     // abierta y leyendo
float InputLevel() ;                 // el pico desde la última vez (0..1)
// el medidor que se dibuja (Proyecto, Session, kit): Meter() cada 50 ms
// (lo lee y lo suaviza), MeterLevel() lo que hay que pintar (0..1)
float Meter() ;
float MeterLevel() ;
// la ganancia de la entrada (dB, -24..+24, config AUDIOINGAIN): con el micro
// de la consola mueve el chip (ADC PGA); con lo demás, digital
int InputGain() ;
void SetInputGain(int db) ;
// el limitador suave de la entrada (config LIMITER): con ganancia digital, lo
// que rebasa el umbral (-2.5 dB) se redondea en vez de recortarse
bool Limiter() ;
void SetLimiter(bool on) ;
// lo grabado, para quien lo quiera (mono, 44100): la posición de escritura
// avanza sin parar; lo de atrás se puede leer hasta RING muestras
enum { RING = 1 << 18 } ;            // ~6 s
unsigned InputWritePos() ;
short InputAt(unsigned pos) ;

// --- monitoreo: la entrada se oye por la salida (la pista de audio armada)
// config MONITOR: "NO" = nunca (p. ej. la interfaz ya se escucha sola)
// config MONITOR: NO = nunca, YES = la pista de audio armada (y la que graba),
// ALWAYS = siempre (aunque cambies de pista)
enum { MON_NO = 0, MON_ARMED = 1, MON_ALWAYS = 2 } ;
int MonitorMode() ;
void SetMonitorMode(int m) ;
bool MonitorAllowed() ;               // (no está en "no")
// el micro de la consola por la bocina se acopla: sin audífonos no se oye
bool InputIsConsoleMic() ;
bool Headphones() ;                   // (de 'Playback Path' del chip; si no se sabe, true)
void SetMonitor(bool on) ;
void SetMonitorGain(float g) ;         // (la pantalla) lo mismo que le pasará a lo grabado al sonar            // (la pantalla, cada vuelta)
// (el audio, cada bloque) suma la entrada a la salida: n cuadros estéreo
void MonitorMix(short *out, int n, int stride, bool split) ;

// --- la escucha de un recorte (el one shot recién grabado): suena una vez
// por la salida, mono. 'data' tiene que seguir vivo hasta PreviewStop (con
// el candado del mezclador, para soltarlo sin que el audio lo esté leyendo)
void PreviewPlay(const short *data, int n) ;
void PreviewStop() ;
bool PreviewPlaying() ;
int PreviewPos() ;

// --- salida
std::string OutputId() ;             // "" = la de la consola; "NO" = desactivado
std::string OutputName() ;
void SetOutput(const std::string &id) ;
bool OutputOff() ;                   // desactivada (nada suena ni avanza)
// para el driver al abrir: "plughw:N,0" de la elegida, "" = la de la consola
std::string OutputAlsa() ;

// --- archivos (con open/write: fopen en este código es el de LGPT)
bool WriteWav(const std::string &path, const short *data, int frames) ;   // mono, 44100, 16 bits
bool FileExists(const std::string &path) ;
void MakeDir(const std::string &path) ;
void RemoveFile(const std::string &path) ;

// --- cada vuelta del ciclo principal (pantalla): se desconectó o volvió algo
void Tick() ;
bool TakeNotice(std::string &text) ;

}

// lo pone el driver de SDL: cambia de salida en vivo ("" = la de la consola,
// 0 = cerrarla). false si no se pudo
extern bool (*AudioOutSwitch)(const char *alsaDev) ;

#endif
