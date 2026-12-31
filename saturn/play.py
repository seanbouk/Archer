"""Plays a Saturn build in headless Mednafen: presses the pad's buttons, takes pictures. In WSL:

    python3 saturn/play.py build/saturn/cave.cue build/bench/play 16 "Z:1.5 shot R+:0.8 shot R-:0.1 shot L:0.1 wait:1 shot"

16 is the seconds to boot. A step is BUTTON:seconds (held that long), BUTTON+ or BUTTON- (down, up), wait:seconds, or shot.
"""
import ctypes, os, re, shutil, subprocess, sys, tempfile, time

KEYS = dict(UP="w", DOWN="s", LEFT="a", RIGHT="d", A="KP_1", B="KP_2", C="KP_3", X="KP_4", Y="KP_5", Z="KP_6", L="KP_7", R="KP_9", START="Return")     # Mednafen's own

if "INSIDE" not in os.environ:
    n = os.getpid() % 500 + 100
    env = {k: v for k, v in os.environ.items() if k != "WAYLAND_DISPLAY"} | dict(INSIDE="1", SDL_AUDIODRIVER="dummy")
    sys.exit(subprocess.run(["xvfb-run", "-a", "-n", str(n), "-s", "-screen 0 320x224x24", sys.executable, *sys.argv], env=env).returncode)

cue, out, boot, steps = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), float(sys.argv[3]), sys.argv[4].split()
os.makedirs(out, exist_ok=True)
X, T = ctypes.CDLL("libX11.so.6"), ctypes.CDLL("libXtst.so.6")
X.XOpenDisplay.restype = ctypes.c_void_p; X.XStringToKeysym.restype = ctypes.c_ulong
d = ctypes.c_void_p(X.XOpenDisplay(None))
def key(b, down):
    # keypad keys have two meanings; the scancode is what matters
    k = X.XKeysymToKeycode(d, ctypes.c_ulong(X.XStringToKeysym(KEYS[b].encode())))
    assert k, b
    T.XTestFakeKeyEvent(d, k, down, 0); X.XFlush(d)

with tempfile.TemporaryDirectory() as t:
    os.makedirs(t + "/home"); os.symlink(os.path.expanduser("~/.mednafen/firmware"), t + "/home/firmware")
    shutil.copy(cue, t); shutil.copy(os.path.join(os.path.dirname(cue), re.search(r'FILE "(.*?)"', open(cue).read())[1]), t)
    p = subprocess.Popen(["/usr/games/mednafen", "-sound", "0", "-video.fs", "0", "-ss.xscale", "1", "-ss.yscale", "1", "-ss.stretch", "0", "-ss.correct_aspect", "0",
                          "-ss.h_overscan", "0", "-ss.slstart", "8", "-ss.slend", "231", "-ss.videoip", "0", "-ss.special", "none", "-ss.shader", "none",
                          os.path.join(t, os.path.basename(cue))], env=os.environ | dict(MEDNAFEN_HOME=t + "/home"), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        time.sleep(boot)
        n = 0
        for s in steps:
            if p.poll() is not None: sys.exit("the emulator has exited")
            b, _, secs = s.partition(":")
            if b == "shot": n += 1; subprocess.run(["import", "-window", "root", f"{out}/{n:02d}.png"], check=True); continue
            if b == "wait": time.sleep(float(secs)); continue
            if b[-1] in "+-": key(b[:-1], b[-1] == "+"); time.sleep(float(secs or 0)); continue
            key(b, 1); time.sleep(float(secs)); key(b, 0); time.sleep(.05)
    finally:
        p.terminate(); p.wait()
