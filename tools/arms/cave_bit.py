"""The stretch of cave the arms are animated in, from the last cave made: build/arms-cave.json. The eye is at the middle, looking along y."""
import json, os, sys
import numpy as np
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
sys.path.insert(0, os.path.join(ROOT, "tools", "cave"))
import shape
lv = shape.Level(os.path.join(ROOT, "levels", "first.txt"))
m = np.load(os.path.join(ROOT, "saturn", "cave", "gen", "mesh.npz"))
eye = lv.nodes["start"]["p"] + [0, 1.5, 0]
best = (99, 0, 0)
for a in np.linspace(0, 2 * np.pi, 360):            # looking where an arrow goes about 18 m
    d = np.array([np.sin(a), 0, np.cos(a)]); t = np.arange(.5, 40, .1)
    out = np.flatnonzero(lv.air(eye + d * t[:, None]) < .1); far = t[out[0]] if len(out) else 40
    best = min(best, (abs(far - 18), far, a))
_, far, a = best
p = m["V"] - eye; s, c = np.sin(a), np.cos(a)
V = np.stack([p[:, 0] * c - p[:, 2] * s, p[:, 0] * s + p[:, 2] * c, p[:, 1]], 1)
Q = m["Q"]; Q = Q[np.linalg.norm(m["cen"] - eye, axis=1) < 30]
u, i = np.unique(Q, return_inverse=True); i = i.reshape(-1, 4)
json.dump(dict(v=V[u].round(4).tolist(), q=[list(dict.fromkeys(q.tolist())) for q in i], hit=float(far)), open(os.path.join(ROOT, "build", "arms-cave.json"), "w"))
print("arrow flies", round(float(far), 1), "m;", len(Q), "quads")
