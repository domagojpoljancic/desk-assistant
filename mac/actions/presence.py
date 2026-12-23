"""Tells the screen that the Mac is in use, so it can go dark 10 minutes after
the Mac's display turns off (asleep, lid closed, shut down or not at home).

Only counts while the display is on: a sleeping MacBook briefly runs programs in
the background, and that shouldn't light the screen.
"""
import ctypes
import time

INTERVAL_S = 10


def run(board, log):
    cg = ctypes.CDLL("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics")
    cg.CGMainDisplayID.restype = ctypes.c_uint32
    cg.CGDisplayIsAsleep.argtypes = [ctypes.c_uint32]
    cg.CGDisplayIsAsleep.restype = ctypes.c_int
    was = None
    while True:
        awake = not cg.CGDisplayIsAsleep(cg.CGMainDisplayID())
        if awake != was:
            log("Mac display is " + ("on" if awake else "off"))
            was = awake
        if awake:
            board.post("/mac")
        time.sleep(INTERVAL_S)
