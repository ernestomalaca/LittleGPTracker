#!/bin/bash
# Prueba si la consola puede usar un controlador MIDI por Bluetooth (no abre
# Chancho 6). Pon el ROLI (o el controlador) en modo Bluetooth ANTES de abrir
# esto desde Ports (sirve para el Akai LPD8 Wireless, el keytar Yamaha SHS-300, el ROLI...). La pantalla queda negra ~45 s: busca aparatos, y si
# encuentra un Lightpad / BLOCK / ROLI intenta emparejarlo. Vuelve solo al
# menú. El reporte queda en chancho6/bluetooth.txt
DIR="$(cd "$(dirname "$0")" && pwd)/chancho6"
cd "$DIR" || exit 1
OUT="$DIR/bluetooth.txt"
SUDO=""
sudo -n true 2>/dev/null && SUDO="sudo -n"
# trk2als: si el servicio de Bluetooth está apagado, bluetoothctl se queda
# esperándolo para siempre (la pantalla negra no salía nunca). Se prende
# primero, y toda llamada lleva un tope de tiempo
BTSTART=""
if command -v systemctl >/dev/null 2>&1 && [ "$(systemctl is-active bluetooth 2>/dev/null)" != "active" ]; then
  BTSTART="$($SUDO systemctl start bluetooth 2>&1; sleep 3; echo "servicio después de prenderlo: $(systemctl is-active bluetooth 2>&1)")"
fi
command -v hciconfig >/dev/null 2>&1 && $SUDO hciconfig hci0 up >/dev/null 2>&1
BTRAW="$SUDO bluetoothctl"
BT="timeout 25 $SUDO bluetoothctl"
{
  echo "=== $(date) ==="
  uname -a
  echo "--- el radio (¿hay Bluetooth y está prendido?)"
  command -v rfkill >/dev/null && rfkill list
  command -v systemctl >/dev/null && echo "servicio bluetooth: $(systemctl is-active bluetooth 2>&1)"
  [ -n "$BTSTART" ] && echo "estaba apagado; se prendió: $BTSTART"
  command -v hciconfig >/dev/null && hciconfig -a
  command -v bluetoothctl >/dev/null || echo "no hay bluetoothctl"
  $BT show 2>&1
  echo "--- BlueZ y su soporte de MIDI"
  for b in /usr/libexec/bluetooth/bluetoothd /usr/lib/bluetooth/bluetoothd /usr/sbin/bluetoothd; do
    [ -x "$b" ] || continue
    echo "$b versión $($b -v 2>&1)"
    echo "menciones de midi en el programa: $(grep -a -c -i 'midi' "$b")"
  done
  ls /usr/lib/bluetooth/plugins /usr/lib/*/bluetooth/plugins 2>/dev/null
  echo "--- el secuenciador de ALSA (por donde llegaría el MIDI de Bluetooth)"
  ls -l /dev/snd/seq 2>&1
  command -v aconnect >/dev/null && aconnect -l
  lsmod 2>/dev/null | grep -i -E "seq|virmidi|bluetooth|btusb|hci"
  modinfo snd-virmidi 2>&1 | head -3
  [ -f /proc/config.gz ] && zcat /proc/config.gz | grep -E "CONFIG_BT=|CONFIG_BT_LE|CONFIG_SND_SEQUENCER=|CONFIG_SND_VIRMIDI|CONFIG_UHID"
  echo "--- buscando aparatos (20 s)"
  $BT power on 2>&1
  timeout 22 $BTRAW --timeout 20 scan on 2>&1 | tail -30
  echo "--- lo que vio"
  $BT devices 2>&1
  # trk2als: todos los que parezcan controlador MIDI (por nombre, o porque
  # anuncian el servicio MIDI 03b80e5a...), no solo el primero: con el Akai
  # ya guardado, el primero era siempre el Akai y un aparato nuevo (el
  # keytar Yamaha SHS-300) nunca se probaba
  N=0
  for MAC in $($BT devices 2>/dev/null | awk '{print $2}'); do
    INFO="$($BT info "$MAC" 2>&1)"
    echo "$INFO" | grep -q -i -E "Name: .*(akai|lpd8|lightpad|block|roli|widi|shs|yamaha|sonogenic|midi)|03b80e5a" || continue
    N=$((N+1))
    echo "=============== $MAC: $(echo "$INFO" | grep -m1 'Name:')"
    if echo "$INFO" | grep -q "Connected: yes" && echo "$INFO" | grep -q "Trusted: yes"; then
      echo "ya estaba de confianza y conectado: no se toca"
      continue
    fi
    echo "--- lo que anuncia (antes de emparejar)"
    echo "$INFO"
    echo "--- emparejar"
    timeout 20 $BT pair "$MAC" 2>&1
    $BT trust "$MAC" 2>&1
    echo "--- conectar"
    timeout 20 $BT connect "$MAC" 2>&1
    sleep 4
    echo "--- cómo quedó (¿Connected? ¿servicio MIDI 03b80e5a...?)"
    $BT info "$MAC" 2>&1
  done
  if [ "$N" -gt 0 ]; then
    echo "--- lo que dijo el servicio de Bluetooth"
    command -v journalctl >/dev/null && (sudo -n journalctl -u bluetooth -n 60 --no-pager 2>&1 || journalctl -u bluetooth -n 60 --no-pager 2>&1)
    echo "--- ¿aparecieron como puerto MIDI?"
    command -v aconnect >/dev/null && aconnect -l
    ls /dev/snd/ 2>&1
  else
    echo "no vi ningún Akai / LPD8 / ROLI / Yamaha / aparato MIDI"
  fi
  echo "--- lo último del sistema (bluetooth)"
  dmesg 2>/dev/null | grep -i -E "bluetooth|hci|btrtl|rtl8821" | tail -25
  echo "=== fin ==="
} > "$OUT" 2>&1
sync
