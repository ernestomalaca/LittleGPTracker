# Chancho 6 — ruta al 1.0

Fijada el 14 de diciembre de 2026.

**La idea del 1.0:** Chancho robusto en la consola (RG353V). Tocar con la
cruceta y ABXY, grabar con la interfaz, conectar un teclado MIDI, hacer
rolas y llevarlas a Live. Nada nuevo fuera de esta lista hasta que salga.

Meta: finales de enero / principios de febrero de 2027.

## Dentro del 1.0 (en este orden)

1. **Audio sin cuetazos.** Latencia siempre en BAJA; no se arregla
   añadiendo latencia. Confirmar en la consola que ya no llegan bloques
   tarde al arrancar varios loops en complex.
2. **Pulir la mixer.** Ver ahí los efectos de cada pista, efectos del
   master, abrir y editar la curva de un envío. Los envíos se quedan como
   están.
3. **Cerrar efectos.** Envíos por pad del kit (R + flechas) y DUCK
   disparado por los golpes del kit.
4. **Mejoras chicas.** Link y MIDI de teclado (notas, conectar y
   desconectar sin sustos).
5. **Export a Ableton al día (experimental).** Ya existe; falta que
   entienda lo nuevo: audio grabado, efectos por pista, Sampler, curvas.
   Sale con etiqueta de experimental: pasa la rola completa, sin prometer
   todavía que suene idéntica.
6. **als2chancho para playback.** Un set de Live en vista de sesión, con
   las pistas en audio (bounce), pasa a un proyecto de Chancho: 5 pistas
   de audio por escenas + 1 pista con Chancho Sinte para tocar con un
   controlador MIDI. Los instrumentos de Live no se traducen.
7. **Limpieza.** Fuera las opciones de depuración del menú (latencia y
   demás) y el código que ya no se usa (pre-render del complex viejo).
8. **Dos semanas de puro probar.** Solo fallas, nada nuevo. Incluye
   probar interfaz de audio + teclado MIDI a la vez por un hub, y la
   entrada en monitoreo (guitarra con pedalera).

9. **Imagen propia: prende y es Chancho.** Sin EmulationStation: un
   Linux pelón con SSH, MIDI y audio (ALSA), y Chancho al arrancar. Se
   arma en una tarjeta aparte partiendo del sistema que ya trae los
   controladores de la consola (dArkOS), quitándole todo lo demás. Al
   final, la imagen para que cualquiera con la misma consola la grabe.
   No es un "Chancho OS": el sistema sigue siendo dArkOS, con todos los
   créditos a su autor (christianhaitian) en la página y el manual. Solo
   se cambia la pantalla de arranque para que no salga su logo en grande
   al prender. Antes de repartir la imagen, avisarle al autor.
10. **Página del producto y manual.** Qué es Chancho, cómo se instala y
    cómo se usa, pantalla por pantalla. Se escribe durante las dos semanas
    de pruebas, cuando las pantallas ya no cambian (antes sería escribirlo
    dos veces).

## Congelado (sigue como está, sin trabajo ni pruebas)

- Superficies: Maschine Mikro MK3, MIDI Captain, Launchpad MK2.
- Modo tonos del warp (se queda en la casilla, sin pulir).

## Pegado al 1.0 (lo primero al salir, o antes si da tiempo)

Para que una rola hecha en Chancho suene igual en Live:

- **Chancho Sinte** (el plugin, ya existe) recompilado con el código del
  1.0.
- **Los efectos de Chancho como plugin** (EQ, filtro, DUCK, satura...):
  mismo código que la consola.
- El export los usa: cada pista llega a Live con su sinte y sus efectos.

## Para el 1.1 o después

- Una sola superficie de control que ande igual en Chancho y en Live
  (Mikro, MIDI Captain, controlador genérico).
- El plugin con las pantallas de la consola (hoy tiene las suyas).
- Pulir tonos, pensado para el Sampler.
- Chancho como app para Mac (primero) y PC (cuando haya quien lo pruebe).
- Hardware propio, vista de arreglo, el primo de Nanoloop.

## Regla

Primero todo robusto en la consola; después lo que siga. Una idea nueva se anota aquí abajo y espera al 1.1. Solo entra al 1.0
si arregla algo de la lista.

### Ideas en espera

(vacío)
