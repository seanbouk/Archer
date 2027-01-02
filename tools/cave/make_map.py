"""The player's map: the outline of the floor, seen from above, in pieces that are drawn once they've been lit.

    python tools/cave/make_map.py saturn/cave        after make_cave.py (which runs it), from gen/mesh.npz

Writes gen/map_data.c/.h, and a picture: build/cave-lines.png. Refuses a cave that crosses over itself: the map is flat.
"""
import os, sys
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
LONGEST, BEND = 3.0, 0.3        # metres: a piece's length, and how far it may stray from the real edge


def simplify(P):
    if len(P) < 3: return P
    a, b = P[0], P[-1]; d = b[[0, 2]] - a[[0, 2]]; L = np.hypot(*d)
    r = P[:, [0, 2]] - a[[0, 2]]
    off = np.abs(r[:, 0] * d[1] - r[:, 1] * d[0]) / L if L > 1e-6 else np.hypot(*r.T)
    k = off.argmax()
    return P[[0, -1]] if off[k] < BEND else np.vstack([simplify(P[:k + 1])[:-1], simplify(P[k:])])


def over_itself(V, Q, fl):
    """places where there's floor above floor, with at least 1.5 m between"""
    at = {}
    for q in Q[fl]:
        P = V[list(q)]
        for u in (.2, .5, .8):
            for v in (.2, .5, .8):
                x, y, z = (P[0] * (1 - u) + P[1] * u) * (1 - v) + (P[3] * (1 - u) + P[2] * u) * v
                at.setdefault((int(np.floor(x * 2)), int(np.floor(z * 2))), []).append(y)
    return [(k[0] / 2, k[1] / 2) for k, y in at.items() if max(y) - min(y) > 1.5]


def make(V, Q, fl, out):
    bad = over_itself(V, Q, fl)
    if bad: raise SystemExit(f"the cave crosses over itself near x {bad[0][0]:g}, z {bad[0][1]:g} ({len(bad)} places): the map is flat, so move a tunnel")
    use = {}
    for k, q in enumerate(Q):
        for a, b in zip(q, np.roll(q, -1)):
            if a != b: use.setdefault((min(a, b), max(a, b)), []).append(k)
    edges = {}
    for e, ks in use.items():
        f = [k for k in ks if fl[k]]
        if len(f) != 1: continue
        y = V[list(e), 1].mean()
        edges[e] = (f[0], any(V[Q[k], 1].mean() < y - .1 for k in ks if not fl[k]))       # its floor; is it a drop?
    near = {}
    for e in edges:
        for i in e: near.setdefault(i, []).append(e)
    left, lines = set(edges), []
    while left:
        ends = [i for i in near if len([e for e in near[i] if e in left]) == 1]
        now = ends[0] if ends else next(iter(left))[0]
        run, drop = [now], None
        while True:
            nxt = [e for e in near[now] if e in left and (drop is None or edges[e][1] == drop)]
            if not nxt: break
            e = nxt[0]; left.remove(e); drop = edges[e][1]; now = e[0] if e[1] == now else e[1]; run.append(now)
        if len(run) > 1: lines.append((V[run], drop))
    F = (V[Q[fl]]).mean(1); segs = []
    for P, drop in lines:
        if np.linalg.norm(np.diff(P, axis=0), axis=1).sum() < 1.5: continue
        h = len(P) // 2
        P = np.vstack([simplify(P[:h + 1])[:-1], simplify(P[h:])]) if np.allclose(P[0], P[-1]) else simplify(P)
        for a, b in zip(P, P[1:]):
            n = max(1, int(np.ceil(np.hypot(*(b - a)[[0, 2]]) / LONGEST)))
            for i in range(n):
                p, q = a + (b - a) * i / n, a + (b - a) * (i + 1) / n
                m = (p + q) / 2; c = F[np.argsort(((F - m) ** 2).sum(1))[:3]].mean(0)   # where to look for light: off the edge, over the floor
                m = m + (c - m) * min(1, .6 / max(.01, np.linalg.norm(c - m))) + [0, .8, 0]
                segs.append((p, q, m, drop))
    with open(os.path.join(out, "gen", "map_data.h"), "w", newline="\n") as f:
        f.write(f"""/* made by tools/cave/make_map.py */
#ifndef MAP_DATA_H
#define MAP_DATA_H
#include <stdint.h>
#define MAP_LINES {len(segs)}
typedef struct {{ int16_t x0, z0, x1, z1, x, y, z, drop; }} map_line_t;     /* 64ths of a metre: the ends, and where light has to reach; a ledge? */
extern const map_line_t map_line[MAP_LINES];
#endif
""")
    with open(os.path.join(out, "gen", "map_data.c"), "w", newline="\n") as f:
        f.write('#include "map_data.h"\nconst map_line_t map_line[MAP_LINES] = {\n')
        for p, q, m, drop in segs: f.write("{" + ",".join(str(int(round(v * 64))) for v in (p[0], p[2], q[0], q[2], *m)) + f",{int(drop)}}},\n")
        f.write("};\n")
    from PIL import Image, ImageDraw
    lo, hi = V.min(0) - 2, V.max(0) + 2; k = 9
    im = Image.new("RGB", (int((hi[0] - lo[0]) * k), int((hi[2] - lo[2]) * k))); d = ImageDraw.Draw(im)
    xy = lambda p: ((p[0] - lo[0]) * k, im.height - (p[2] - lo[2]) * k)
    for p, q, m, drop in segs: d.line([xy(p), xy(q)], fill=(90, 150, 255) if drop else (255, 170, 80), width=2); x, y = xy(m); d.point((x, y), fill=(0, 255, 0))
    im.save(os.path.join(HERE, "..", "..", "build", "cave-lines.png"))
    print("map:", len(segs), "lines,", sum(s[3] for s in segs), "of them ledges")


if __name__ == "__main__":
    z = np.load(os.path.join(sys.argv[1], "gen", "mesh.npz")); make(z["V"], z["Q"], z["fl"], sys.argv[1])
