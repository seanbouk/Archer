"""Sets up a plugged-in Xbox controller for Mednafen's Saturn, beside the keyboard. Close Mednafen first (it writes its settings as it closes).

    python tools/xbox_pad.py [mednafen.cfg]

The face buttons are where they are on the Saturn's own diamond: Y = Z, A = B, X = Y, B = C (forward, back, left, right).
"""
import re, shutil, sys
ID = "0x000000000000000001010000f3ff0000"         # what Mednafen calls any XInput pad (its stdout.txt)
BIT = dict(up=0, down=1, left=2, right=3, menu=4, view=5, l3=6, r3=7, lb=8, rb=9, a=12, b=13, x=14, y=15)
MAP = dict(up=["up"], down=["down"], left=["left"], right=["right"],
           z=["y"], b=["a"], y=["x"], c=["b"],    # Saturn button = Xbox buttons
           a=["menu"], x=["view"], start=["l3", "r3"], ls=["lb", "abs_4+"], rs=["rb", "abs_5+"])
KEY = dict(a=89, b=90, c=91, down=22, left=4, ls=95, right=7, rs=97, start=40, up=26, x=92, y=93, z=94)
p = sys.argv[1] if len(sys.argv) > 1 else r"C:\Users\Sean\tools\mednafen\mednafen.cfg"
s = open(p, encoding="utf8", newline="").read()
for k, xs in MAP.items():
    v = " || ".join([f"keyboard 0x0 {KEY[k]}"] + [f"joystick {ID} " + (x if x.startswith("abs") else f"button_{BIT[x]}") for x in xs])
    s, n = re.subn(rf"(?m)^(ss\.input\.port1\.gamepad\.{k}) [^\r\n]*", lambda m: f"{m[1]} {v}", s)
    assert n == 1, k
shutil.copy(p, p + ".before-xbox")
open(p, "w", encoding="utf8", newline="").write(s)
print("done:", p)
