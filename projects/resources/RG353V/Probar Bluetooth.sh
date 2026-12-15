#!/bin/bash
# Prueba si la consola puede usar un controlador MIDI por Bluetooth (no abre
# Chancho 6). Pon el ROLI (o el controlador) en modo Bluetooth ANTES de abrir
# esto desde Ports (sirve para el Akai LPD8 Wireless, el ROLI...). La pantalla queda negra ~45 s: busca aparatos, y si
# encuentra un Lightpad / BLOCK / ROLI intenta emparejarlo. Vuelve solo al
# menú. El reporte queda en chancho6/bluetooth.txt
DIR="$(cd "$(dirname "$0")" && pwd)/chancho6"
cd "$DIR" || exit 1
OUT="$DIR/bluetooth.txt"
BT="bluetoothctl"
sudo -n true 2>/dev/null && BT="sudo -n bluetoothctl"
{
  echo "=== $(date) ==="
  uname -a
  echo "--- el radio (¿hay Bluetooth y está prendido?)"
  command -v rfkill >/dev/null && rfkill list
  command -v systemctl >/dev/null && echo "servicio bluetooth: $(systemctl is-active bluetooth 2>&1)"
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
  timeout 22 $BT --timeout 20 scan on 2>&1 | tail -30
  echo "--- lo que vio"
  $BT devices 2>&1
  MAC=$($BT devices 2>/dev/null | grep -i -E "akai|lpd8|lightpad|block|roli|widi|shs|midi" | head -1 | awk '{print $2}')
  if [ -n "$MAC" ]; then
    echo "--- intentando emparejar $MAC"
    echo "--- lo que anuncia (antes de emparejar)"
    $BT info "$MAC" 2>&1
    echo "--- emparejar"
    timeout 20 $BT pair "$MAC" 2>&1
    $BT trust "$MAC" 2>&1
    echo "--- conectar"
    timeout 20 $BT connect "$MAC" 2>&1
    sleep 4
    echo "--- cómo quedó (¿Connected? ¿servicio MIDI 03b80e5a...?)"
    $BT info "$MAC" 2>&1
    echo "--- lo que dijo el servicio de Bluetooth"
    command -v journalctl >/dev/null && (sudo -n journalctl -u bluetooth -n 40 --no-pager 2>&1 || journalctl -u bluetooth -n 40 --no-pager 2>&1)
    echo "--- ¿apareció como puerto MIDI?"
    command -v aconnect >/dev/null && aconnect -l
    ls /dev/snd/ 2>&1
  else
    echo "no vi ningún Akai / LPD8 / ROLI / aparato MIDI"
  fi
  echo "--- lo último del sistema (bluetooth)"
  dmesg 2>/dev/null | grep -i -E "bluetooth|hci|btrtl|rtl8821" | tail -25
  echo "=== fin ==="
} > "$OUT" 2>&1
sync
