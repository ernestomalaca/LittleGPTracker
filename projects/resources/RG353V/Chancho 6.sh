#!/bin/bash
# Chancho 6 (tracker) para la Anbernic RG353V. Va en la carpeta de Ports
# junto a la carpeta chancho6/. Los proyectos (lgpt_*) y la samplelib viven
# dentro de chancho6/.
DIR="$(cd "$(dirname "$0")" && pwd)/chancho6"
cd "$DIR" || exit 1
export HOME="$DIR"
chmod +x ./chancho6-rg353v.elf 2>/dev/null
# los registros de las 3 veces anteriores se guardan (log-1 es la anterior):
# si algo truena y se vuelve a abrir, lo de esa vez no se pierde
for f in log; do
  [ -f "$f.txt" ] || continue
  mv -f "$f-2.txt" "$f-3.txt" 2>/dev/null
  mv -f "$f-1.txt" "$f-2.txt" 2>/dev/null
  mv -f "$f.txt" "$f-1.txt"
done
echo "=== $(date) ===" > log.txt
# diagnóstico: con un archivo diag.txt en la carpeta, el registro trae más detalle
# (carga de audio, warp, temperatura). Borrarlo para apagarlo
[ -f diag.txt ] && export TRK_LOADLOG=1 && echo "temperatura: $(cat /sys/class/thermal/thermal_zone0/temp 2>/dev/null)" >> log.txt
# notas.txt: cada nota que arranca el sinte/sampler queda en el registro
[ -f notas.txt ] && export DBGTAIL=1
# tiempo real para el audio: sin este permiso Linux se lo niega a Chancho
# ("sin tiempo real (error 1)" en el registro) y pueden colarse microcortes.
# Si no se puede (sin sudo o sin prlimit), todo sigue como antes
if sudo -n prlimit --pid $$ --rtprio=95:95 2>/dev/null; then
  echo "tiempo real: permitido" >> log.txt
else
  echo "tiempo real: no se pudo dar el permiso" >> log.txt
fi
# memoria fija para el audio (que no espere a la tarjeta SD): sin límite
if sudo -n prlimit --pid $$ --memlock=unlimited:unlimited 2>/dev/null; then
  echo "memoria fija: permitida" >> log.txt
else
  echo "memoria fija: no se pudo dar el permiso" >> log.txt
fi
# trk2als: cómo está el volumen del sistema (para revisar si sale todo)
{ date; amixer -c 0 scontents; } > volumen.txt 2>&1
# trk2als: ¿algo más del sistema mueve el volumen con los botones? (ogage en dArkOS)
{ echo "--- quién escucha los botones:"; ps -eo pid,comm,args 2>/dev/null | grep -i -E "ogage|hotkey|volume|oga_events|amixer" | grep -v grep; } >> volumen.txt 2>&1
# Samba (la carpeta compartida con la compu) se pausa mientras Chancho corre:
# copiar archivos grandes por WiFi traba el audio. El WiFi sigue prendido para
# Link. Al salir (aunque truene) Samba se vuelve a prender
SAMBA=""
for s in smbd nmbd; do
  systemctl is-active --quiet "$s" 2>/dev/null && sudo -n systemctl stop "$s" 2>/dev/null && SAMBA="$SAMBA $s"
done
[ -n "$SAMBA" ] && echo "samba en pausa:$SAMBA" >> log.txt
# trk2als: ogage (los botones de volumen de dArkOS) también movía el volumen,
# de golpe, encima de Chancho: tronaba. Mientras Chancho corre, se apaga
OGAGE=""
if pgrep -x ogage >/dev/null 2>&1; then
  if systemctl cat ogage >/dev/null 2>&1; then
    sudo -n systemctl stop ogage 2>/dev/null && OGAGE=servicio
  else
    sudo -n pkill -x ogage 2>/dev/null && OGAGE=programa
  fi
fi
echo "ogage: ${OGAGE:-no se apagó}" >> log.txt
volver_samba() {
  for s in $SAMBA; do sudo -n systemctl start "$s" 2>/dev/null; done; SAMBA=""
  case "$OGAGE" in
    servicio) sudo -n systemctl start ogage 2>/dev/null ;;
    programa) sudo -n setsid /usr/local/bin/ogage >/dev/null 2>&1 < /dev/null & ;;
  esac
  OGAGE=""
}
trap volver_samba EXIT
# trk2als: controladores MIDI por Bluetooth (el Akai LPD8 Wireless...): los que
# ya quedaron "de confianza" (con Probar Bluetooth) se conectan solos al abrir
# Chancho, por detrás, sin detener el arranque. Tienen que estar prendidos
if command -v bluetoothctl >/dev/null 2>&1; then
  SUDO=""
  sudo -n true 2>/dev/null && SUDO="sudo -n"
  # (con tope de tiempo: si el servicio de Bluetooth está apagado,
  # bluetoothctl se queda esperando para siempre)
  BT="timeout 15 $SUDO bluetoothctl"
  (
    if command -v systemctl >/dev/null 2>&1 && [ "$(systemctl is-active bluetooth 2>/dev/null)" != "active" ]; then
      $SUDO systemctl start bluetooth >/dev/null 2>&1
      sleep 3
      echo "bluetooth: el servicio estaba apagado; ahora $(systemctl is-active bluetooth 2>&1)" >> log.txt
    fi
    $BT power on >/dev/null 2>&1
    for m in $($BT devices Trusted 2>/dev/null | awk '{print $2}'); do
      $BT info "$m" 2>/dev/null | grep -q "Connected: yes" || {
        for i in 1 2 3; do
          timeout 12 $BT connect "$m" >/dev/null 2>&1 && break
          sleep 4
        done
      }
      echo "bluetooth $m: $($BT info "$m" 2>/dev/null | grep -o 'Connected: [a-z]*')" >> log.txt
    done
  ) &
fi
# trk2als: un FluidSynth del sistema (no es de Chancho) puede quedarse con
# la tarjeta de sonido: Chancho abría entonces la otra salida y no sonaba
# nada. Se cierra antes de abrir Chancho
if pgrep -x fluidsynth >/dev/null 2>&1; then
  pkill -x fluidsynth 2>/dev/null || sudo -n pkill -x fluidsynth 2>/dev/null
  sleep 1
  echo "fluidsynth: estaba ocupando el audio; se cerró ($(pgrep -x fluidsynth >/dev/null 2>&1 && echo 'sigue ahí' || echo 'listo'))" >> log.txt
fi
./chancho6-rg353v.elf >> log.txt 2>&1
CODE=$?
echo "=== $(date +%T) salió con código $CODE (134 abort, 139 crash de memoria, 137 forzado)" >> log.txt
# si no salió bien (truene, se trabó y lo cerraron, etc.), el registro de esa
# vez se guarda aparte: los log-1..3 se van pisando al abrir y cerrar
[ "$CODE" != "0" ] && cp -f log.txt "crash-$(date +%m%d-%H%M).txt"
sync
volver_samba
