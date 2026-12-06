#ifndef _CHANCHO_STICKS_H_
#define _CHANCHO_STICKS_H_

// trk2als: las dos palancas de la consola, como un Kaoss Pad: mientras se
// empujan mueven el sinte que se ve en la pantalla de instrumento, y al
// soltarlas (regresan solas al centro) el sonido vuelve a como estaba.
// 0 = izquierda X, 1 = izquierda Y, 2 = derecha X, 3 = derecha Y; de -1 a 1,
// con arriba y derecha positivos
extern volatile float chanchoStick[4] ;
extern void * volatile chanchoStickTarget ;   // el instrumento que mueven (SampleInstrument *, o nadie)
extern void * volatile chanchoStickLast ;     // trk2als: el del bloque anterior
// cómo se comportan (menú, PALANCAS en config.xml): 0 = regresan (al soltar,
// el sonido vuelve al preset); 1 = se quedan (empujar va moviendo el valor de
// la caja y se queda donde se suelta)
extern volatile int chanchoStickMode ;
// sensibilidad (menú, PALSENS en config.xml, 10 a 100 %): una curva. A fondo
// siempre se llega al extremo del mapeo; con menos sensibilidad, el centro
// responde más fino (100 %: directa)
extern volatile float chanchoStickSens ;
int chanchoStickSensPct() ;   // lee PALSENS (50 % si no hay nada)
// el clic de cada palanca (0 izquierda, 1 derecha): cuenta los clics
extern volatile int chanchoStickClick[2] ;
// un eje fijado se ignora hasta que la palanca vuelva al centro
extern volatile bool chanchoStickHold[4] ;
// cambia al fijar: el audio deja de suavizar y salta al valor nuevo
extern volatile int chanchoStickEpoch ;
// suavizadas, una vez por bloque (las lee el audio: envíos y parámetros)
extern volatile float chanchoStickSm[4] ;
void chanchoStickAudioTick() ;   // (el mezclador, una vez por bloque)
// mientras se elige a qué palanca va un parámetro, no mueven nada
extern volatile bool chanchoStickPaused ;

#endif
