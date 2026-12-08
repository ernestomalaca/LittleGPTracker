# Chancho 6 - MIDI Captain STD como compañía (CircuitPython 7.3.1)
#
# Cada pedal sale como una nota en el canal 16 (0..9; nota apagada al
# soltar). Chancho manda por SysEx (F0 7D 43 36 ... F7) lo que se ve:
#   "1|proyecto|bpm|escena|pista|celda|rec|pista rec|frac|pulso|corre"
#
#   1  ESC arriba   2  PISTA <   3  PISTA >   4  DESHACER   UP    ESCENA
#   A  ESC abajo    B  LANZAR    C  GRABAR    D  BORRAR     DOWN  PLAY
#
# El pedal de expresión 1 sale como CC 1 (canal 16): el envío 1 de la pista.
# Se calibra solo: hay que llevarlo de punta a punta una vez.
#
# Para volver al programa original: prender con el pedal 2 pisado.

import time
import board
import digitalio
import analogio
import displayio
import terminalio
import busio
import usb_midi
import neopixel
from adafruit_display_text import label
from adafruit_display_shapes.rect import Rect
from adafruit_display_shapes.circle import Circle
import adafruit_st7789

CH = 15   # canal 16
PINS = (board.GP1, board.GP25, board.GP24, board.GP23, board.GP20,
        board.GP9, board.GP10, board.GP11, board.GP18, board.GP19)
# los 3 LEDs de cada pedal (en el orden de PINS)
PIX = ((0, 1, 2), (3, 4, 5), (6, 7, 8), (9, 10, 11), (12, 13, 14),
       (15, 16, 17), (18, 19, 20), (21, 22, 23), (24, 25, 26), (27, 28, 29))
K_LAUNCH, K_REC, K_DEL, K_PLAY = 6, 7, 8, 9
DEBOUNCE = 0.015

# --- colores ---
WHITE = 0xFFFFFF
GRAY = 0x707070
DIM = 0x3A3A3A
YELLOW = 0xFFD21E
GREEN = 0x3CDC5A
RED = 0xFF3C3C
ORANGE = 0xFFA028
BLACK = 0x000000

# --- pantalla ---
displayio.release_displays()
try:   # (GP8: la luz de la pantalla, según el programa original)
    import pwmio
    _luz = pwmio.PWMOut(board.GP8, frequency=500, duty_cycle=65535)
except Exception:
    _luz = None
spi = busio.SPI(board.GP14, MOSI=board.GP15)
while not spi.try_lock():
    pass
spi.configure(baudrate=24000000)
spi.unlock()
bus = displayio.FourWire(spi, command=board.GP12, chip_select=board.GP13, reset=None)
display = adafruit_st7789.ST7789(bus, width=240, height=240, rowstart=80, rotation=180)

F = terminalio.FONT   # 6 x 12 por letra (x escala)


def lab(x, y, s, color, text=""):
    l = label.Label(F, text=text, color=color, scale=s)
    l.x = x
    l.y = y
    return l


root = displayio.Group()
root.append(Rect(0, 0, 240, 240, fill=BLACK))
L_PROJ = lab(6, 12, 2, GRAY)
L_BPM = lab(190, 12, 2, GRAY)
L_PREV = lab(16, 62, 3, GRAY)
BOX = Rect(4, 86, 68, 44, outline=WHITE, stroke=3)
L_CUR = lab(16, 108, 3, WHITE)
L_NEXT = lab(16, 156, 3, GRAY)
L_TRK = lab(84, 60, 3, YELLOW)
L_ARM = lab(84, 92, 2, YELLOW, "armada")
L_ST = lab(84, 128, 3, GREEN)
BAR = [Rect(84 + i * 38, 150, 32, 10, fill=DIM) for i in range(4)]
DOTS = [Circle(66 + i * 36, 212, 8, fill=DIM) for i in range(4)]
for o in (L_PROJ, L_BPM, L_PREV, BOX, L_CUR, L_NEXT, L_TRK, L_ARM, L_ST):
    root.append(o)
for o in BAR + DOTS:
    root.append(o)
display.show(root)


def settext(l, t, color=None):
    if l.text != t:
        l.text = t
    if color is not None and l.color != color:
        l.color = color


def hidebar(hide):
    for r in BAR:
        r.hidden = hide


# --- LEDs ---
px = neopixel.NeoPixel(board.GP7, 30, brightness=0.3, auto_write=False)


def led(k, c):
    for i in PIX[k]:
        px[i] = c


# --- pedales ---
sw = []
for p in PINS:
    d = digitalio.DigitalInOut(p)
    d.direction = digitalio.Direction.INPUT
    d.pull = digitalio.Pull.UP
    sw.append(d)
down = [False] * 10    # el estado firme
cand = [False] * 10    # lo que se está leyendo
since = [0.0] * 10

# --- pedal de expresión 1 ---
try:
    exp = analogio.AnalogIn(board.GP27)
except Exception:
    exp = None
exp_lo = exp_hi = None   # lo menos y lo más que se ha leído
exp_f = None             # la lectura suavizada
exp_sent = -1
EXP_RANGO = 12000        # (hasta que se mueva al menos esto, no manda nada)


def read_exp():
    global exp_lo, exp_hi, exp_f, exp_sent
    if exp is None:
        return
    r = exp.value
    exp_f = r if exp_f is None else exp_f + (r - exp_f) * 0.3
    if exp_lo is None:
        exp_lo = exp_hi = exp_f
    exp_lo = min(exp_lo, exp_f)
    exp_hi = max(exp_hi, exp_f)
    span = exp_hi - exp_lo
    if span < EXP_RANGO:
        return
    v = int((exp_f - exp_lo) * 127 / span + 0.5)
    v = 0 if v < 0 else 127 if v > 127 else v
    # (de 2 en 2, salvo en las puntas: sin temblor)
    if v != exp_sent and (abs(v - exp_sent) >= 2 or v in (0, 127)):
        exp_sent = v
        mout.write(bytes((0xB0 | CH, 1, v)))


mout = usb_midi.ports[1]
min_ = usb_midi.ports[0]

# --- lo que manda Chancho ---
st = None          # la lista de campos
st_at = -100.0     # cuándo llegó
buf = bytearray()


def parse(b):
    global st, st_at
    try:
        t = bytes(b).decode()
    except Exception:
        return
    f = t.split("|")
    if len(f) >= 11 and f[0] == "1":
        st = f
        st_at = time.monotonic()


def read_midi():
    global buf
    data = min_.read(64)
    if not data:
        return
    for c in data:
        if c == 0xF0:
            buf = bytearray(b"\xF0")
        elif c == 0xF7:
            if len(buf) > 4 and buf[1] == 0x7D and buf[2] == 0x43 and buf[3] == 0x36:
                parse(buf[4:])
            buf = bytearray()
        elif buf and c < 0x80:
            if len(buf) < 300:
                buf.append(c)
        elif c >= 0x80 and c < 0xF8:
            buf = bytearray()   # otro mensaje: lo que venía ya no era SysEx


def to_int(s, d=0):
    try:
        return int(s)
    except Exception:
        return d


def draw(now):
    blink = int(now * 4) % 2 == 0
    if st is None or now - st_at > 5:
        settext(L_PROJ, "CHANCHO")
        settext(L_BPM, "")
        settext(L_PREV, "")
        settext(L_CUR, "--")
        settext(L_NEXT, "")
        settext(L_TRK, "esperando", GRAY)
        L_TRK.scale = 2
        L_ARM.hidden = True
        settext(L_ST, "conecta" if blink else "", GRAY)
        hidebar(True)
        for d in DOTS:
            d.fill = DIM
        for k in range(10):
            led(k, WHITE if down[k] else BLACK)
        px.show()
        return
    proj, bpm, row, trk = st[1], st[2], to_int(st[3]), st[4]
    cell, rec, rtrk = to_int(st[5]), to_int(st[6]), st[7]
    frac, beat, run = to_int(st[8]), to_int(st[9]), to_int(st[10])
    settext(L_PROJ, proj.upper()[:12])
    settext(L_BPM, bpm)
    L_BPM.x = 234 - len(bpm) * 12
    settext(L_PREV, "%02X" % (row - 1) if row > 0 else "")
    settext(L_CUR, "%02X" % row)
    settext(L_NEXT, "%02X" % (row + 1) if row < 255 else "")
    name = trk.upper() if trk else "-"
    sc = 3 if len(name) <= 8 else 2
    if L_TRK.scale != sc:
        L_TRK.scale = sc
    settext(L_TRK, name, YELLOW)
    L_ARM.hidden = not trk
    if rec == 2:
        settext(L_ST, "GRABA", RED)
        hidebar(False)
        n = (frac * 4 + 5) // 10   # frac: 0..10
        for i in range(4):
            BAR[i].fill = RED if i < n else DIM
    elif rec == 1:
        settext(L_ST, "ESPERA" if blink else "", RED)
        hidebar(True)
    else:
        hidebar(True)
        if cell == 2:
            settext(L_ST, "> suena", GREEN)
        elif cell == 3:
            settext(L_ST, "entra" if blink else "", GREEN)
        elif cell == 1:
            settext(L_ST, "clip", WHITE)
        else:
            settext(L_ST, "vacia", GRAY)
    for i in range(4):
        c = ORANGE if run and i == beat else DIM
        if DOTS[i].fill != c:
            DOTS[i].fill = c
    # LEDs
    for k in range(10):
        led(k, BLACK)
    if cell == 2:
        led(K_LAUNCH, GREEN)
    elif cell == 3:
        led(K_LAUNCH, GREEN if blink else BLACK)
    elif cell == 1:
        led(K_LAUNCH, 0x0C3810)
    if rec == 2:
        led(K_REC, RED)
    elif rec == 1:
        led(K_REC, RED if blink else BLACK)
    elif trk:
        led(K_REC, 0x400808)
    if run:
        led(K_PLAY, GREEN)
    for k in range(10):
        if down[k]:
            led(k, WHITE)
    px.show()


last_draw = 0.0
while True:
    now = time.monotonic()
    for k in range(10):
        v = not sw[k].value   # (pisado: a tierra)
        if v != cand[k]:
            cand[k] = v
            since[k] = now
        elif v != down[k] and now - since[k] >= DEBOUNCE:
            down[k] = v
            if v:
                mout.write(bytes((0x90 | CH, k, 100)))
            else:
                mout.write(bytes((0x80 | CH, k, 0)))
            last_draw = 0
    read_midi()
    read_exp()
    if now - last_draw >= 0.05:
        last_draw = now
        draw(now)
