#ifndef _CHANCHO_STICKS_H_
#define _CHANCHO_STICKS_H_

// trk2als: las dos palancas de la consola, como un Kaoss Pad: mientras se
// empujan mueven el sinte que se ve en la pantalla de instrumento, y al
// soltarlas (regresan solas al centro) el sonido vuelve a como estaba.
// 0 = izquierda X, 1 = izquierda Y, 2 = derecha X, 3 = derecha Y; de -1 a 1,
// con arriba y derecha positivos
extern volatile float chanchoStick[4] ;
extern void * volatile chanchoStickTarget ;   // el instrumento que mueven (o nadie)
// cómo se comportan (menú, PALANCAS en config.xml): 0 = regresan (al soltar,
// el sonido vuelve al preset); 1 = se quedan (empujar va moviendo el valor de
// la caja y se queda donde se suelta)
extern volatile int chanchoStickMode ;
// sensibilidad (menú, PALSENS en config.xml, 10 a 100 %): cuánto cuenta lo
// que se empuja; a 100 % la palanca a fondo llega al tope
extern volatile float chanchoStickSens ;
int chanchoStickSensPct() ;   // lee PALSENS (50 % si no hay nada)

#endif
