# Chancho 6 — ruta de versiones

Fijada el 14 de diciembre de 2026.

**La regla:** primero todo robusto en la consola; después lo que siga.
Como en Live: cada versión con un tema, y la siguiente llega pronto.
Meter todo de una es un despropósito.

Una idea nueva se anota al final y espera su versión. Solo entra a la
versión en curso si arregla algo de su lista.

> **Congelado del 19 al 31 dic 2026.** Sin cambios nuevos: solo probar fuerte
> la versión actual (DUCK con señal real del bombo, kit, mixer). Al volver:
> lo que salga de las pruebas, el navegador con tags (mockup listo, faltan
> sus 3 respuestas) y el punto 4.

## 1.0 · Robusto

Chancho sólido en la consola (RG353V): tocar con la cruceta y ABXY,
grabar con la interfaz, conectar un teclado MIDI. Meta: mediados de enero
de 2027.

1. **Audio sin cuetazos.** Latencia siempre en BAJA; no se arregla
   añadiendo latencia. Confirmar en la consola que ya no llegan bloques
   tarde al arrancar varios loops en complex.
   Medido en la consola (14 dic, Tierra128, 107 s de complex en vivo):
   0 vacíos, 2 bloques tarde (antes 8 por minuto), los dos al arrancar 4
   voces juntas. Pico típico 31 %, temperatura 57-75 °C. Mejoró; falta
   que el arranque de varias voces no se pase.
   Pantalla de carga (14 dic): al abrir un proyecto muestra nombre, barra
   y el audio que carga. Ahí se dejan listos los motores y búferes del
   complex, que antes se pedían en el hilo del audio la primera vez que
   sonaba cada loop.
   Medido en la consola (15 dic, Tierra128): la carga tarda 0.9 s (32
   audios y 35 loops en complex). Los bloques tarde que quedaban (3 en
   87 s) cayeron todos al lanzar una escena cuyos loops no habían sonado:
   la reserva tenía 18 motores y hacían falta 2 por loop. Ahora se hacen
   2 por loop, del tipo de su audio. Falta medirlo otra vez.
   Segunda medición (15 dic, 84 s de complex, varias escenas): 0 bloques
   tarde, la reserva nunca se acabó (45 MB), carga 0.55 s, pico máximo
   88 %. Quedan cuetazos reales: 2 silencios de 150 ms. Cada uno empieza
   con un vacío pequeño (la tarjeta se queda sin audio aunque Chancho no
   iba tarde según sus medidas) y la tarjeta tarda 150 ms en volver. Sin
   causa todavía; el detective ahora anota cada vacío.
   Tercera medición (15 dic, 69 s, todas las pistas de audio y cambios de
   tempo exagerados a propósito): 0 bloques tarde, 0 vacíos, y Ernesto no
   oyó nada. Los silencios de 150 ms no salieron; siguen sin causa y sin
   arreglo, se vigilan tocando normal.
   Guardar con música sonando daba un sobresalto (15 dic): el proyecto se
   escribía a la tarjeta con el audio trabado. Ahora el candado se suelta
   mientras se escribe, y el registro anota cuánto tarda cada parte.
   Probado en el simulador; falta en la consola.
2. **Pulir la mixer.** Ver ahí los efectos de cada pista, efectos del
   master, abrir y editar la curva de un envío. Los envíos se quedan como
   están.
   Diseño aprobado (16 dic, mockup-mixer-3): arriba FX 1 y FX 2 como los
   lugares de Live (cuadrito amarillo prendido, oscuro apagado), luego ECO
   y REV, cuatro renglones iguales; faders más bajitos. A abre las
   tarjetas de FX de esa pista (R + ← regresa a la mixer); B + Select
   apaga / prende; B + A borra (con sus curvas); Select + L / R deshace y
   rehace (efectos, envíos y volúmenes). ★ graba y Select + ★ captura lo
   que se mueve en la mixer en el clip que suena. El master con sus dos FX.
   Parte 1 hecha (16 dic, probada en el simulador): renglones, apagar,
   borrar, abrir y deshacer. B + A en ECO / REV con curva sonando borra
   la curva del clip. R lleva el cursor al master y L regresa a la pista
   donde estabas; A abre los FX del master (sin curvas por ahora).
   Parte 2 hecha (16 dic, probada en el simulador): ★ graba lo que se
   mueve con A en ECO, REV y volumen en el clip que suena; Select + ★
   captura lo último que se movió; A + L (o Select + A) abre la curva de
   ese renglón en el clip (en un FX, la de su primera perilla) y A + L
   regresa a la mixer. El volumen de la pista ya es una curva (PVOL).
   Probada por Ernesto en la consola (17 dic): «al millón». También
   las curvas se ven y se borran con la música detenida (borrar deja el
   envío en nada).
   Decidido (17 dic): los FX del master NO llevan curvas, como en la
   Session de Live (el master no tiene clips). Descartado (17 dic):
   prender / apagar FX como curva; cada efecto tiene su punto neutro
   (FILTRO corte 0, EQ en 0 dB, SATURA mezcla 0 y techo 0 dB, DUCK techo
   0 dB, CRUSH y CHORUS mezcla 0) y se automatiza esa perilla.
3. **Cerrar efectos.** Envíos por pad del kit (R + flechas) y DUCK
   disparado por los golpes del kit.
4. **Afinar la grabación de audio.** Grabar con la interfaz es parte de
   la meta del 1.0. Lo que pidió Ernesto (15 dic):
   - Que los efectos de la pista se oigan en la entrada mientras tocas.
     Hoy no: el monitoreo entra al final de la mezcla, seco (se mezcla
     en AudioOutDriver, después del master). Lo grabado sí pasa por los
     efectos al sonar. Medir cuánta latencia agrega pasarlo por la pista
     antes de decidir.
   - Probar que sirve para live looping en vivo, quizá con el pedal MIDI.
   - Para revisar (15 dic): con una canción sonando, grabó frases con el
     micrófono interno, cerró la grabación para que entrara el loop y
     enseguida le bajó la transposición (voz rebajada). Ahí algo empezó
     a sonar raro. No sintió el procesador cargado. Antes solo había
     grabado sin canción. Experimentos por hacer: grabar, cerrar y
     transponer de inmediato; ver qué modo de warp toma el clip recién
     grabado y qué pasa al transponerlo mientras suena.
     Idea de Ernesto para el arreglo: que el cambio de tono no entre al
     instante sino cuando el sistema lo tenga listo (por ejemplo al
     empezar la siguiente vuelta del loop). El tono no afecta a Link ni
     al compás, así que esperar no desacomoda nada.
   - Navegador (23 dic, mockup-navegador-embudo aprobado): sin la columna
     de categorías fija. Select sostenido = embudo: arriba solo lo que acepta
     la pista (MIDI: Kits · Multicapa · Sintes · Samples · ★; audio: Loops ·
     Grabados · ★); ◀ ▶ elige, ▼ entra, ▲ regresa; el camino queda visible
     (Sintes › bass); sin criterio no se muestra nada; en cuanto hay uno,
     salen los resultados (con cuántos). Al final ▼ ▲ recorren y se oyen.
     Al soltar Select: sobre un sonido lo carga (se deshace); sobre una
     categoría te deja en esa ruta. X = ★ en todo (samples también),
     Y sale a donde estabas, L2 pre-escucha. Fuera "X oye" y "Y cierra".
     Después (parte 2): tags propios en carpetas y sonidos, con la lista de
     los ya creados como al guardar un preset.
   - Deshacer global (23 dic): Select + L / R deshace lo último que se
     hizo en cualquier pantalla (Session, clip, instrumento, kit, onda,
     FX, mixer), como en Live; te quedas donde estás y el aviso dice
     dónde ("deshecho: mixer"). Cada pantalla guarda sus fotos; ViewData
     guarda el orden. Los FX ya se deshacen (antes cambiar el TIPO no se
     guardaba). El historial del clip ya no se borra al cambiar de clip;
     cada kit guarda su historia. Select + ▲ ▼ en FX intercambia FX 1 y
     FX 2 con sus curvas. Volumen master y de la consola sin clicks.
     Probado en el simulador.
   - Presets unificados (23 dic): guardar = Select + A en cualquier pantalla
     del instrumento (kits incluidos), con una ventana al estilo del embudo
     (etiqueta, carpeta o nueva, nombre); fuera las cajas "cargar / guardar
     preset" de MÁS. Los presets llevan sus FX (los dos lugares) y la
     sugerencia de envíos (ECO / REV). Guardar nunca pisa el original: sale
     "El espanto-1", "-2"... marcado como custom (los de fábrica del Chancho
     core no se tocan). Pensado para el Chancho core (sonidos hechos desde
     cero, con FX y envíos). Mockup antes de programar.
     HECHO (23 dic, probado en el simulador): la ventana nueva (A guarda,
     X escribe el nombre, "+ Nueva carpeta"); en el kit, sobre un pad,
     Select + A sigue siendo pegar el pad. Un preset con FX los pone en la
     pista al cargarlo (los de antes no tocan los FX) y Select + L lo
     deshace todo. En el embudo, la ficha "custom" junta los tuyos; en las
     listas llevan la marca CUSTOM. Los guardados antes de esto no la traen.
   - User (24 dic): se probó una carpeta User para todo lo del usuario y SE
     CANCELÓ (ya no se veía todo junto). Al arrancar, lo que se movió ahí
     regresa a su lugar (presets/.rutas.txt sigue guiando a canciones y
     favoritos). Se queda: gestionar con B + X (renombrar, mover a... dentro
     de su categoría, etiqueta, marcar varios, borrar / borrar carpeta) en
     todo menos lo de fábrica (DX; lo que guardaste dentro de DX sí). La
     ficha "custom" del embudo regresa. Al guardar no se pueden elegir las
     carpetas de fábrica.
   - Chancho core: se hará en otra SD vacía; la de Ernesto se queda con
     todos sus archivos.
   - Presets de FX (23 dic, después, con el Chancho core): cada efecto con
     los suyos (de fábrica los hace Ernesto; custom sin pisar); Select + ▲ ▼
     en FX los recorre (por eso el intercambio pasó a B + ◀ ▶). Falta
     decidir dónde viven en el navegador.
5. **Mejoras chicas.** Link y MIDI de teclado (notas, conectar y
   desconectar sin sustos).
   MIDI por Bluetooth (14 dic): la consola sí lo acepta (BlueZ 5.82 con
   MIDI); Chancho ya lee esos aparatos (llegan por el secuenciador de
   ALSA) y el lanzador conecta solos los de confianza. Se dan de alta con
   "Probar Bluetooth" (el menú de dArkOS no sirve: intenta emparejar y el
   Akai LPD8 Wireless no lo acepta). Probado por Ernesto en la consola
   con el Akai LPD8 Wireless (14 dic): funciona y no nota latencia.
   Recibir MIDI de (14 dic): Select + A en la cabecera de la pista tiene
   dos renglones, enviar MIDI y recibir MIDI de. Una pista con un
   controlador fijado lo recibe siempre, y ese controlador deja de seguir
   al cursor (tampoco se va a la pista que graba). Se guarda con el
   proyecto. Probado por Ernesto en la consola con el Akai (14 dic).
   Keytar Yamaha SHS-300 por Bluetooth (15 dic): se da de alta con
   "Probar Bluetooth" (como el Akai: emparejar falla, conectar sí) y
   suena en Chancho. Lo que manda, visto en el registro: notas en el
   canal 1 con velocidad; una señal de vida cada 200 ms; la rueda es
   pitch bend (-8192 a 8191, regresa sola a 0); el botón de vibrato es
   el control 1 (modulación), 127 al prender y 0 al soltar.
   Rueda y vibrato (15 dic): la rueda sube y baja dos semitonos lo que
   suena en la pista que recibe ese teclado; el control 1 le mete vibrato
   (5.5 por segundo, hasta medio semitono). En el sinte va en la nota; en
   el Sampler y los kits, en la velocidad; los loops que siguen el tempo
   no se tocan. Probado por Ernesto en la consola con el keytar (16 dic):
   «funciona brutal».
   Ojo (15 dic): un FluidSynth del sistema, que no es de Chancho, ocupó
   la tarjeta de sonido y Chancho abrió la otra salida (sin sonido). Se
   arregló reiniciando. Sin saber qué lo arrancó. Ahora el lanzador lo
   cierra antes de abrir Chancho y lo anota en el registro.
   Puertos MIDI, como en Live (16 dic). Parte 1 hecha: Proyecto > Tempo
   y MIDI > Puertos MIDI. Cada aparato que se conecta queda dado de alta
   (config.xml, MIDIPUERTOS), con sus entradas y salidas: PISTA (toca
   notas / manda lo de las pistas), SYNC (sale el reloj) y MAPEO (sus
   controles aprenden acciones). Se quitan "MIDI in" y "Sync out": todas
   las entradas con PISTA tocan, y "Recibir MIDI de" lista solo esas.
   Probado por Ernesto en la consola (16 dic) con el keytar, el Akai y el
   MiniLab por USB a la vez.
   Parte 2 hecha (16 dic): "+ Buscar por Bluetooth" al final de esa
   página; da de alta sin salir de Chancho. Probada por Ernesto en la
   consola: funciona.
   Controlador (16 dic), como Ableton Note: 8 botones (Start, Stop,
   Record, Captura, Limpiar captura, Quantize, Undo, Redo) y 8 perillas
   (Pad 1 X/Y, Pad 2 X/Y, y de la pista del cursor: Volumen, Envío 1,
   Envío 2, FX 1). Se quitan pistas, escenas, lanzar y metrónomo. El mapeo
   de antes pasa solo a lo que sigue existiendo. Probado por Ernesto en
   la consola con el MiniLab (16 dic): «todo perfecto».
   Parte 3: arriba, las superficies de control (Mikro, Captain).
   Dos controladores a la vez: probado (16 dic, keytar y Akai).
   Reconexión (14 dic): al apagar y prender el Akai a veces volvía con el
   mismo puerto antes de que Chancho notara la caída, y se quedaba sin
   recibir. Ahora la suscripción se vuelve a pedir cada segundo. Visto en
   el registro de la consola: se recuperó sola 2 veces en una sesión.
6. **Limpieza.** Fuera las opciones de depuración del menú (latencia y
   demás) y el código que ya no se usa (pre-render del complex viejo).
7. **Chancho core: lo que trae de fábrica.** Una base de samples y
   presets, 100 % cumbiera, hecha por Ernesto: los golpes con la
   DrumBrute Impact, los presets con el MiniLab y Chancho Sinte, los
   samples del Sampler con el MiniFreak, y voces propias diciendo cosas
   cumbieras. Y de 1 a 5 rolas de muestra, cada una con kits distintos. Aquí se ordenan, se
   etiquetan y se empacan. Todo lo que se reparta es propio: los loops de
   librerías compradas no pueden ir en un release.
   Al terminar las pruebas se quitan de la consola los sonidos de la
   librería personal y se arma todo de cero. Sin sf2 de fábrica:
   Chancho los sabe leer y el manual explica dónde ponerlos, pero cada
   quien consigue los suyos (como los emuladores, que no reparten roms).
8. **Dos semanas de puro probar.** Solo fallas, nada nuevo. Con un manual
   básico. Incluye la prueba de tocar en vivo: 5 pistas de audio por
   escenas, la guitarra directa por la interfaz (monitoreo en Entrada) y
   un teclado MIDI en la sexta pista, todo a la vez.

## 1.1 · Ida y vuelta con Live
- (23 dic) Presets con FX y envíos: en el export, un Rack; o Chancho Sinte
  con los efectos a bordo. Plugins de reverb y delay de Chancho para el
  export (después).

Que una rola hecha en Chancho suene igual en Live.

- **Export a Ableton al día.** Ya existe; falta que entienda lo nuevo:
  audio grabado, efectos por pista, Sampler, curvas.
- **Chancho Sinte** (el plugin, ya existe) recompilado con el código del
  1.0.
- **Los efectos de Chancho como plugin** (EQ, filtro, DUCK, satura...):
  mismo código que la consola. El export los usa.

## 1.2 · El aparato

- **Imagen propia: prende y es Chancho.** Sin EmulationStation: un Linux
  pelón con SSH, MIDI y audio (ALSA), y Chancho al arrancar. Se arma en
  una tarjeta aparte partiendo de dArkOS (que ya trae los controladores
  de la consola), quitándole todo lo demás.
  No es un "Chancho OS": el sistema sigue siendo dArkOS, con todos los
  créditos a su autor (christianhaitian) en la página y el manual. Solo
  se cambia la pantalla de arranque para que no salga su logo en grande
  al prender. Antes de repartir la imagen, avisarle al autor.
  (Si los cuetazos del 1.0 se resisten, esto se adelanta: un sistema sin
  nada más corriendo puede ayudar.)
  (24 dic) Al lanzar, valorar en serio un Chancho OS propio: dArkOS es una
  distro (Ubuntu con su kernel para la RK3566) y su configuración se puede
  replicar. Se reusa lo abierto (kernel, device tree, u-boot, firmware de
  WiFi/BT) sobre un Debian/Ubuntu mínimo; lo que pesa es mantenerlo
  (actualizaciones, batería y energía, compartir las fuentes por la GPL).
- **Página del producto y manual completo.** Qué es, cómo se instala y
  cómo se usa, pantalla por pantalla.

## Después

- Una sola superficie de control que ande igual en Chancho y en Live
  (Mikro, MIDI Captain, controlador genérico).
- El plugin con las pantallas de la consola (hoy tiene las suyas).
- Chancho como app para Mac (primero) y PC (cuando haya quien lo pruebe).
- Pulir tonos, pensado para el Sampler.
- Hardware propio, vista de arreglo, el primo de Nanoloop.
- Recibir reloj MIDI (16 dic): una entrada con SYNC prendido manda el
  tempo, play y stop (para seguir algo por cable sin Link, como la
  DrumBrute). Hoy Chancho lo ignora; para sincronizar basta Link.

## Congelado (sigue como está, sin trabajo ni pruebas)

- Superficies: Maschine Mikro MK3, MIDI Captain, Launchpad MK2.
- Modo tonos del warp (se queda en la casilla, sin pulir).

## Herramientas de casa (no van en ninguna versión)

- **als2chancho para playback.** Pasar las rolas propias (bounce de las
  pistas, por secciones) a proyectos de Chancho para tocarlas en la
  calle: audios en las pistas 1 a 5, guitarra por la interfaz, teclado
  MIDI en la sexta. Es solo para nosotros.

## Ideas en espera

- **Tempo gradual (15 dic).** Que un cambio grande de tempo no entre de
  golpe: que suba o baje en rampa (por ejemplo, en medio segundo), para
  que el complex nunca se quede sin margen. Entra al 1.0 solo si en las
  pruebas vuelve a callarse un loop al mover el tempo; hoy solo pasó con
  cambios exagerados.

- Puertos MIDI parte 2: renglón "+ Buscar por Bluetooth" al final de Puertos MIDI; busca ~20 s, enseña solo aparatos MIDI (ya está / nuevo), A da de alta (emparejar, confianza, conectar). Probado en la consola: funciona.
- Menú Tempo y MIDI: "Controlador" ahora se llama "MIDI Map", con Puertos MIDI arriba. "LP + pantalla" salió del menú; regresa dentro de Puertos MIDI con las superficies de control (después de la 1.0).
- Vista de loop: LARGO ahora es el largo del loop (HASTA - DESDE + 1). Mover LARGO corre HASTA (y DESDE hacia atrás si no cabe); mover DESDE/HASTA cambia LARGO. La celda dura lo que el loop (ya no se repite adentro). Pedido al hacer canción (16 dic). Falta probar en la consola.
- Session: A mantenida medio segundo sobre un clip MIDI = "clip clonado": la celda queda con una copia nueva e independiente (variación); A rápida sigue lanzando. Probado en simulador (16 dic); falta en la consola.
- Loops de batería nuevos entran en re-pitch (antes beats; beats dio pops/clicks con un loop de la librería, 16 dic). Revisar los clicks de beats después.
- Link desfasado (16 dic): la fila de audio que mide Link salía en millones (el driver SDL tapa bufferPos_/bufferSize_ de AudioDriver y QueuedFrames leía las de AudioDriver, nunca llenadas): Link calculaba con ~2.5 horas de latencia. Por eso el -80 ms casi cuadraba y al cambiar el tempo se iba horrible. Arreglado (QueuedFrames propio del driver SDL; valores absurdos no entran). Desfase de vuelta a 0. Probado por Ernesto en la consola con Live (16 dic): «en 0 la latencia no se percibe». Registro: latencia 11.6 ms, error medio 0.002 tiempos (máx. 0.006, unos 4 ms), 5 tempos de 80 a 100 sin un solo brinco.
- Kit y DUCK (17 dic, aprobado con mockups mockup-kit-4 / mockup-duck-final):
  pestañas del kit PAD · KIT (sin FILTRO: el kit ya no filtra; el color va
  en sus FX); las cajas dicen su atajo en la rejilla (A+^v volumen, A+<>
  largo, L+<> inicio, X DUCK); caja DUCK en el segundo renglón del pad; X
  sobre un pad = DUCK sí / no, un solo pad en todo el proyecto, con
  triangulito amarillo; el kit ya tenía FX 1 / FX 2 (Select + ->). El DUCK:
  con pad marcado se agacha con sus golpes ("< KCK (pista)" en la tarjeta,
  "<KCK" en la mixer); sin pad, es compresor de su propia pista (TECHO =
  umbral, 4:1, ATAQUE, REGRESO). Descartados: envíos por pad (no se
  traducen limpio a Live) y pads XY en el kit. Probado en la consola
  (17 dic: "funciona").
- DUCK con RATIO, MAKEUP y CLIPPER (18 dic, mockup-duck-ratio): arriba
  TECHO · RATIO (2:1 · 4:1 · 10:1) · MAKEUP (0..+12 dB); abajo (▼, como el
  segundo renglón del pad) ATAQUE · REGRESO · CLIPPER (sí / no, de fábrica
  no; suave desde -6 dB hasta 0 dB). En sidechain el RATIO también manda:
  cada golpe es una señal tan fuerte como su velocidad (127 = 0 dB) y lo
  que pasa del TECHO, el RATIO lo quita (TECHO -12, 4:1: agacha 9 dB).
  Los proyectos de antes quedan en 4:1, sin makeup ni clipper. Probado en
  el simulador (las cajas); falta oírlo en la consola.
- Kit, Select + ↑ ↓ (18 dic): con la cruz en un pad, otro one shot del
  mismo tipo (KCK, SNA... por el nombre) de la Librería: se oye al pasar y
  entra al pad al dejar de buscar; en las cajas, todo el kit. Los dos se
  deshacen con Select + L. Probado en el simulador.
- DUCK con señal de verdad (18 dic): con un pad marcado, el DUCK es el mismo
  compresor pero escucha el audio de ese pad (lo que suena de él, después
  de su volumen), no el golpe. Sin latencia: en cada bloque la pista de ese
  kit se calcula primero (el master la pone al frente; sumar no depende del
  orden). Gasto: un abs por muestra del pad. Probado en el simulador (un
  kick a -13 dB con TECHO -24 agacha 2-4 dB); falta oírlo en la consola.
  Los proyectos con DUCK van a sonar distinto: el TECHO se compara con el
  nivel real del bombo.
