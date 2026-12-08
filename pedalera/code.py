# Chancho 6: prender con el pedal 2 pisado -> el programa original
import board
import digitalio
import time

_p = digitalio.DigitalInOut(board.GP25)
_p.direction = digitalio.Direction.INPUT
_p.pull = digitalio.Pull.UP
time.sleep(0.05)
_original = not _p.value
_p.deinit()

if _original:
    import midicaptain10s
else:
    import chancho
