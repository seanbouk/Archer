"""The arms, bow and arrow for the Saturn, out of art/arms.blend: writes saturn/cave/gen/arms_data.c and .h.

    blender -b art/arms.blend -P tools/arms/export_arms.py

They're only ever seen from his eyes, so nearly everything can be worked out here, for some 90 poses:
- where each corner lands on the screen, with anything behind the eye cut off at the near plane
- how bright it is by the flame on the arrow (shadows and all, as a square root so brightnesses multiply on the console),
  and by a flame somewhere ahead, for when it's been shot
- which quads can be seen, in the order to draw them: found by drawing them, as sorting by depth isn't always right
The Saturn slides from one pose to the next.
"""
import math, os, random
import bpy
import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree

HERE = os.path.dirname(os.path.abspath(__file__)); GEN = os.path.join(HERE, "..", "..", "saturn", "cave", "gen")
W, H, FX, FY, CX, CY, NEAR = 320, 224, 228.0, 228.0 * 287609000 / 2 ** 28, 160, 112, 0.10
s = bpy.context.scene; mark = {m.name: m.frame for m in s.timeline_markers}
names = ["arm.R", "arm.L", "bow", "arrow"]
obs = [bpy.data.objects[n] for n in names]
eye, flame = bpy.data.objects["eye"], bpy.data.objects["flame light"]
MAT = ["skin", "sleeve", "leather", "wood", "string", "iron", "rag", "feather"]
rnd = random.Random(4)
JIT = [Vector([rnd.gauss(0, .015) for _ in range(3)]) for _ in range(12)]

# the clips: frames of the film to keep
D, L, S, R = mark["draw"], mark["loose"], mark["strike"], mark["roll"]
# after a shot: the kick, then the reach for a new arrow, which is mostly out of sight, so quicker than the film. Frame: 60ths of a second
A = mark["new arrow"]
LOOSE = {L + x: x * 2 for x in (1, 2, 3, 4, 5, 6, 8, 10)} | {L + 14: 24, L + 18: 28, L + 22: 32, L + 27: 38, A + 12: 44} | {A + 12 + 2 * i: 44 + 3 * i for i in range(1, 7)} | {S: 65}
draw = sorted({round(D + 70 * (i / 24) ** 1.6, 1) for i in range(25)})
CLIPS = dict(draw=draw, loose=list(LOOSE), strike=[S + x for x in (0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 15, 18)], roll=[R + i for i in range(34)] + [R + 35, R + 38, R + 42])

quads, mats, first, nv = [], [], [], 0
for o in obs:
    first.append((nv, len(quads))); me = o.data
    for p in me.polygons: quads.append([nv + v for v in p.vertices]); mats.append(MAT.index(me.materials[p.material_index].name))
    nv += len(me.vertices)
Q = np.array([q if len(q) == 4 else q + q[-1:] for q in quads])
# each corner's neighbours, for cutting at the near plane
near_to = [set() for _ in range(nv)]
for q in quads:
    for a, b in zip(q, q[1:] + q[:1]): near_to[a].add(b); near_to[b].add(a)
ARROW_V, ARROW_Q = first[3]


def lit(p, n, at, watts, tree, soft=1.0):
    """light from a lamp at `at` on a corner (Blender's units), with shadows"""
    got = 0
    for j in (JIT if tree else JIT[:1]):
        d = at + j * soft - p; r = d.length; d = d / r
        c = max(0.0, n.dot(d))
        if c and tree and tree.ray_cast(p + n * .004, d, max(0, r - .03))[0] is not None: c = 0
        got += c / max(r * r, .02)
    return got / (len(JIT) if tree else 1) * watts / (4 * math.pi ** 2)


def pose(f):
    s.frame_set(int(f), subframe=f - int(f)); dg = bpy.context.evaluated_depsgraph_get()
    inv = eye.matrix_world.inverted(); r3 = inv.to_3x3()
    P, N, tv, tq = [], [], [], []
    for k, o in enumerate(obs):
        e = o.evaluated_get(dg); me = e.to_mesh(); m = inv @ e.matrix_world; m3 = m.to_3x3()
        base = len(P)
        P += [m @ v.co for v in me.vertices]; N += [(m3 @ v.normal).normalized() for v in me.vertices]
        if k < 3: tq += [[base + v for v in p.vertices] for p in me.polygons]
        e.to_mesh_clear()
    tree = BVHTree.FromPolygons(P, tq)
    fl = inv @ flame.matrix_world.translation
    bounce = Vector((.25, -.25, .55))
    a, b = [], []
    for p, n in zip(P, N):
        fill = lit(p, n, bounce, 3.5, None)
        a.append(lit(p, n, fl, 30, tree) + fill)
        b.append(lit(p, n, Vector((0, 6, .3)), 30, tree) * 36 * .5 + fill)
    P = np.array([(p.x, p.z, p.y) for p in P])                  # right, up, forward
    raw = P[:, 2].copy()
    for i in np.flatnonzero(raw < NEAR):
        ok = [j for j in near_to[i] if raw[j] >= NEAR]
        if ok:
            j = max(ok, key=lambda j: raw[j]); t = (NEAR - raw[i]) / (raw[j] - raw[i]); P[i] += (P[j] - P[i]) * t
    z = np.maximum(P[:, 2], NEAR)
    xy = np.stack([CX + FX * P[:, 0] / z, CY - FY * P[:, 1] / z], 1).clip(-900, 1100)
    # draw them all, to see what shows and what's over what
    zs, boxes = {}, {}
    for qi, q in enumerate(Q):
        if (raw[q] < NEAR).all(): continue
        p = xy[q]; area = sum(p[i][0] * p[(i + 1) % 4][1] - p[(i + 1) % 4][0] * p[i][1] for i in range(4))
        x0, y0 = np.floor(p.min(0)).astype(int); x1, y1 = np.ceil(p.max(0)).astype(int) + 1
        x0, y0, x1, y1 = max(x0, 0), max(y0, 0), min(x1, W), min(y1, H)
        if x0 >= x1 or y0 >= y1: continue
        gx, gy = np.meshgrid(np.arange(x0, x1), np.arange(y0, y1)); d = np.full(gx.shape, np.inf)
        for t in ((0, 1, 2), (0, 2, 3)):
            (ax, ay), (bx, by), (cx, cy) = p[list(t)]; den = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
            if abs(den) < 1e-6: continue
            u = ((by - cy) * (gx - cx) + (cx - bx) * (gy - cy)) / den; v = ((cy - ay) * (gx - cx) + (ax - cx) * (gy - cy)) / den; w = 1 - u - v
            e = 1.0 / max(1.0, math.sqrt(abs(den)))             # thin things still cover something
            inside = (u >= -e) & (v >= -e) & (w >= -e); iz = u / z[q[t[0]]] + v / z[q[t[1]]] + w / z[q[t[2]]]
            with np.errstate(divide="ignore"): d = np.where(inside & (iz > 0), np.minimum(d, 1 / np.maximum(iz, 1e-6)), d)
        # facing: by the mesh's own normals
        n = np.cross(P[q[2]] - P[q[0]], P[q[3]] - P[q[1]]); mid = P[q].mean(0); nn = np.mean([(N[i].x, N[i].z, N[i].y) for i in q], 0)
        if n.dot(nn) < 0: n = -n
        if n.dot(mid) >= 0 and MAT[mats[qi]] != "feather": continue
        if np.isfinite(d).any(): zs[qi] = d; boxes[qi] = (x0, y0, x1, y1)
    front = np.full((H, W), np.inf); who = np.full((H, W), -1)
    armless = np.full((H, W), np.inf); who2 = np.full((H, W), -1)
    for qi, d in zs.items():
        x0, y0, x1, y1 = boxes[qi]
        for zb, wb in ((front, who), (armless, who2)) if qi < ARROW_Q else ((front, who),):
            c = d < zb[y0:y1, x0:x1]; zb[y0:y1, x0:x1][c] = d[c]; wb[y0:y1, x0:x1][c] = qi
    show = [qi for qi in zs if (who == qi).any() or (who2 == qi).any()]
    after = {q: set() for q in show}                            # after[q]: what has to be drawn before q
    for i, qa in enumerate(show):
        A = boxes[qa]
        for qb in show[i + 1:]:
            B = boxes[qb]; x0, y0, x1, y1 = max(A[0], B[0]), max(A[1], B[1]), min(A[2], B[2]), min(A[3], B[3])
            if x0 >= x1 or y0 >= y1: continue
            da = zs[qa][y0 - A[1]:y1 - A[1], x0 - A[0]:x1 - A[0]]; db = zs[qb][y0 - B[1]:y1 - B[1], x0 - B[0]:x1 - B[0]]
            both = np.isfinite(da) & np.isfinite(db)
            k = int((da < db - .0005)[both].sum()) - int((db < da - .0005)[both].sum())
            if k > 0: after[qa].add(qb)
            elif k < 0: after[qb].add(qa)
    far = {q: z[Q[q]].mean() for q in show}; order = []; left = set(show)
    while left:
        ready = [q for q in left if not (after[q] & left)] or [max(left, key=lambda q: (-len(after[q] & left), far[q]))]
        q = max(ready, key=lambda q: far[q]); order.append(q); left.remove(q)
    enc = lambda v: np.clip(np.round(255 / 1.10 * np.array(v) ** (1 / 2.2)), 0, 255).astype(int)      # 232 is as bright as the paint, and a bit is left over for the strike
    return np.round(xy).astype(int), enc(a), enc(b), order, [round(x * 1024) for x in (fl.x, fl.z, fl.y)]


out, times, clips = [], [], []
for name, fr in CLIPS.items():
    clips.append((name, len(out), len(fr)))
    for f in fr: out.append(pose(f)); times.append(LOOSE[f] if name == "loose" else round((f - fr[0]) * 2))
most = max(len(o[3]) for o in out)
srgb = lambda v: 12.92 * v if v <= .0031308 else 1.055 * v ** (1 / 2.4) - .055
light = [srgb(c) for c in (1.0, .61, .30)]
paint = []
for m in MAT:
    col = [srgb(c) for c in bpy.data.materials[m].node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value[:3]]
    row = []
    for i in range(64):                                         # always redder than green than blue: rounding alone turns dim skin olive and purple
        r, g, b = (31 * c * l * (i / 63) * 1.25 for c, l in zip(col, light))
        r = min(31, round(r)); g = min(round(g), max(0, r - 1) if r < 31 else 31); b = min(round(b), max(0, g - 1) if g < 31 else 31)
        row.append(0x8000 | b << 10 | g << 5 | r)
    paint.append(row)
fall = [round(255 * (1 / (1 + (i / 4 / 2) ** 2)) ** (1 / 2.2)) for i in range(97)]
hd = f"""/* Made by tools/arms/export_arms.py from art/arms.blend: don't edit. */
#ifndef ARMS_DATA_H
#define ARMS_DATA_H
#include <stdint.h>
#define AR_VERTS {nv}
#define AR_QUADS {len(quads)}
#define AR_ARROW_Q {ARROW_Q}            /* quads from here on are the arrow */
#define AR_MOST {most}               /* the most drawn in any pose */
typedef struct {{ int16_t x, y; uint8_t held, ahead; }} ar_vert_t;     /* on the screen; lit by the flame on the arrow, or by one ahead */
typedef struct {{ int16_t t; int16_t flame[3]; uint16_t first, n; }} ar_pose_t;     /* 60ths of a second into its clip; the flame as seen (Q10); its quads in ar_order */
""" + "".join(f"#define AR_{n.upper()} {a}\n#define AR_{n.upper()}_N {c}\n" for n, a, c in clips) + f"""#define AR_NEW {LOOSE[A + 12]}                 /* into AR_LOOSE: when there's a new arrow in his hand */
#define AR_READY {LOOSE[S]}               /* and when it's at the flint */
""" + """extern const ar_vert_t ar_vert[][AR_VERTS];
extern const ar_pose_t ar_pose[];
extern const uint8_t ar_order[];
extern const uint16_t ar_quad[AR_QUADS][4];
extern const uint8_t ar_mat[AR_QUADS];
extern const uint16_t ar_paint[8][64];
extern const uint8_t ar_far[97];        /* how much of the light's left with the flame this many quarter metres off */
#endif
"""
open(os.path.join(GEN, "arms_data.h"), "w", newline="\n").write(hd)
with open(os.path.join(GEN, "arms_data.c"), "w", newline="\n") as f:
    f.write('#include "arms_data.h"\nconst ar_vert_t ar_vert[][AR_VERTS] = {\n')
    for xy, a, b, *_ in out: f.write("{" + ",".join(f"{{{x},{y},{i},{j}}}" for (x, y), i, j in zip(xy, a, b)) + "},\n")
    f.write("};\nconst ar_pose_t ar_pose[] = {\n"); at = 0
    for t, (_, _, _, o, fl) in zip(times, out): f.write(f"{{{t},{{{fl[0]},{fl[1]},{fl[2]}}},{at},{len(o)}}},\n"); at += len(o)
    f.write("};\nconst uint8_t ar_order[] = {" + ",".join(str(q) for o in out for q in o[3]) + "};\n")
    f.write("const uint16_t ar_quad[AR_QUADS][4] = {" + ",".join("{%d,%d,%d,%d}" % tuple(q) for q in Q) + "};\n")
    f.write("const uint8_t ar_mat[AR_QUADS] = {" + ",".join(map(str, mats)) + "};\n")
    f.write("const uint16_t ar_paint[8][64] = {" + ",".join("{" + ",".join(map(str, p)) + "}" for p in paint) + "};\n")
    f.write("const uint8_t ar_far[97] = {" + ",".join(map(str, fall)) + "};\n")
print("arms:", nv, "corners", len(quads), "quads;", len(out), "poses;", clips, "most drawn", most, "mean", round(at / len(out)), "KB", (len(out) * nv * 6 + at) // 1024)
os.makedirs(os.path.join(HERE, "..", "..", "build", "arms"), exist_ok=True)
np.savez(os.path.join(HERE, "..", "..", "build", "arms", "poses.npz"), xy=np.array([o[0] for o in out]), a=np.array([o[1] for o in out]), b=np.array([o[2] for o in out]), order=np.array([o[3] + [-1] * (most - len(o[3])) for o in out]), Q=Q, mats=np.array(mats), paint=np.array(paint), frames=np.array([f for c in CLIPS.values() for f in c]))
