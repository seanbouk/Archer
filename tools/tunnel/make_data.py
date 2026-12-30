"""The darkening simulator's tunnel (tools/sim/sim.html) for the Saturn (saturn/tunnel): the same shape,
the same light and the same materials, in fixed point.

    python tools/tunnel/make_data.py private/sim/textures.json saturn/tunnel/gen

Positions are Q10 metres with z measured from the middle of the tunnel (so 44 m fits 16 bits).
"""
import base64, json, os, sys
import numpy as np

LEN, SIDES, RHO, INTENSITY = 44, 12, 0.45, 6.0
MAX_LINKS = 32
FLAME = np.array([1.0, 0.80, 0.56])
KEEP = [min(31, round(32 * 2 ** (-k / 8))) for k in range(7)] + [2]     # of 32, per ratio register
G_FLOOR = 0.022             # gouraud's dimmest: only the brightest few of a rock's 16 colours still show, so it dissolves
Z0 = LEN / 2


def cx(z): return 1.8 * np.sin(z * 0.11)
def cy(z): return 0.4 * np.sin(z * 0.07 + 1)
def radius(z, a):
    return 2.1 + 0.35 * np.sin(1.7 * a + 0.5 * z) + 0.25 * np.sin(3 * a - 0.9 * z + 1.3) + 0.15 * np.sin(5 * a + 1.7 * z) + 0.4 * np.sin(0.35 * z)
def floor_y(z): return cy(z) - 1.25 - 0.1 * np.sin(0.7 * z)


def norm(v): return v / (np.linalg.norm(v) or 1)


def geometry():
    V = []
    for z in range(LEN + 1):
        for i in range(SIDES):
            a = 2 * np.pi * i / SIDES
            r = radius(z, a)
            V.append((cx(z) + r * np.cos(a), max(cy(z) + r * np.sin(a), floor_y(z)), z))
    quads = []

    def quad(c, inward):
        p = np.array([V[i] for i in c], float)
        cen = p.mean(0)
        t = norm(p[1] - p[0])
        n = norm(np.cross(p[2] - p[0], p[1] - p[3]))
        if n @ np.cross(t, p[0] - p[3]) < 0: n = -n
        if n @ (inward(cen) - cen) < 0:
            c, n = [c[1], c[0], c[3], c[2]], -n
        area = 0.5 * (np.linalg.norm(np.cross(p[2] - p[0], p[1] - p[0])) + np.linalg.norm(np.cross(p[3] - p[0], p[2] - p[0])))
        quads.append((c, cen, n, max(area, 0.05), int(n[1] > 0.7)))

    for k in range(LEN):
        for i in range(SIDES):
            j = (i + 1) % SIDES
            a, b = k * SIDES, (k + 1) * SIDES
            quad([a + i, b + i, b + j, a + j], lambda p: np.array([cx(p[2]), cy(p[2]), p[2]]))
    for k, zin in ((0, 1), (LEN, LEN - 1)):
        V.append((cx(k), cy(k) - 0.2, k))
        for i in range(SIDES):
            quad([k * SIDES + i, k * SIDES + (i + 1) % SIDES, len(V) - 1, len(V) - 1], lambda p: np.array([cx(zin), cy(zin), zin]))
    return np.array(V, float), quads


def inside(V, P):
    """which points are inside the drawn tunnel, at least 5 cm from its walls"""
    x, y, z = P.T
    k = np.clip(np.floor(z).astype(int), 0, LEN - 1)
    f = (z - k)[:, None]
    rings = V[:(LEN + 1) * SIDES].reshape(LEN + 1, SIDES, 3)[:, :, :2]
    A = rings[k] * (1 - f[..., None]) + rings[k + 1] * f[..., None]
    B = np.roll(A, 1, axis=1)
    X, Y = x[:, None], y[:, None]
    with np.errstate(divide="ignore", invalid="ignore"):
        cross = ((A[..., 1] > Y) != (B[..., 1] > Y)) & (X < (B[..., 0] - A[..., 0]) * (Y - A[..., 1]) / (B[..., 1] - A[..., 1]) + A[..., 0])
    e = B - A
    t = np.clip(((X - A[..., 0]) * e[..., 0] + (Y - A[..., 1]) * e[..., 1]) / np.maximum((e ** 2).sum(-1), 1e-9), 0, 1)
    d = np.hypot(X - A[..., 0] - e[..., 0] * t, Y - A[..., 1] - e[..., 1] * t).min(1)
    return (cross.sum(1) % 2 == 1) & (d > 0.05) & (z > 0.05) & (z < LEN - 0.05)


def links(V, quads):
    cen = np.array([q[1] for q in quads]); n = np.array([q[2] for q in quads]); area = np.array([q[3] for q in quads])
    N = len(quads)
    r = cen[None] - cen[:, None]
    d2 = (r * r).sum(-1); d = np.sqrt(d2) + 1e-9
    ci = (r * n[:, None]).sum(-1) / d
    cj = -(r * n[None]).sum(-1) / d
    ok = (d2 <= 144) & (ci > 0) & (cj > 0)
    np.fill_diagonal(ok, False)
    I, J = np.nonzero(np.triu(ok) & (d > 2.5))
    a, b = cen[I] + n[I] * 0.1, cen[J] + n[J] * 0.1
    see = np.ones(len(I), bool)
    for s in range(1, 6): see &= inside(V, a + (b - a) * s / 6)
    ok[I[~see], J[~see]] = ok[J[~see], I[~see]] = False
    F = np.where(ok, ci * cj / (np.pi * (d2 + 0.5)) * area[None], 0)
    F *= np.minimum(1, 0.95 / np.maximum(F.sum(1), 1e-9))[:, None]
    start, lp, lw = [0], [], []
    for w in F:
        k = np.sort(np.argsort(-w)[:MAX_LINKS]); k = k[w[k] > 0]
        v = w[k] * w.sum() / w[k].sum() * RHO if len(k) else w[k]
        lp += list(k); lw += list(np.round(v * 32768).astype(int)); start.append(len(lp))
    return F, start, lp, lw


def textures(mats):
    """per material: the texture cut for whole, 2 x 2 and 4 x 4 split quads, each at every size down to 8"""
    data, base, cram = b"", [], []
    for m in mats:
        pal = np.array(m["pal"], float).reshape(-1, 3)
        idx = np.frombuffer(base64.b64decode(m["idx"]), np.uint8)[:4096].reshape(64, 64)     # head-on version
        for split in (1, 2, 4):
            for size in (64, 32, 16, 8):
                if split * size > 64:
                    base.append(0); continue
                S = split * size
                img = pal[idx].reshape(S, 64 // S, S, 64 // S, 3).mean((1, 3))
                near = ((img[:, :, None] - pal[None, None]) ** 2).sum(-1).argmin(-1) if S < 64 else idx
                base.append(len(data))
                data += near.astype(np.uint8).reshape(split, size, split, size).swapaxes(1, 2).tobytes()
        for c in range(4):
            q = np.round(np.minimum(255, pal * FLAME * 0.5 ** c) / 255 * 31).astype(int)
            cram += list(0x8000 | q[:, 2] << 10 | q[:, 1] << 5 | q[:, 0])
    return np.frombuffer(data, np.uint8), base, cram


def level_words():
    """light (Q12 >> 2) -> ratio register and palette copy, ready for the colour word; 0xFFFF = don't draw"""
    steps = [(0.5 ** c * KEEP[r] / 32, r << 11 | c << 6) for c in range(4) for r in range(8)]
    v = np.array([s[0] for s in steps]); w = np.array([s[1] for s in steps])
    t = np.maximum(np.arange(1025) / 1024, 1e-5)
    best = np.abs(np.log(t)[:, None] - np.log(v)[None]).argmin(1)
    return np.where(t < v.min() * 0.72, 0xFFFF, w[best])


def rgb15_hue(c):
    """rgb15 for dark colours: of the 8 ways to round, the one that keeps both brightness and hue. Rounding
    each channel alone turns dim brown rock green or red."""
    t = np.clip(np.asarray(c, float) / 255 * 31, 0, 31)
    lo = np.floor(t)
    opts = np.stack([np.minimum(31, lo + [i & 1, i >> 1 & 1, i >> 2]) for i in range(8)])
    e = opts - t[None]
    y = e @ [0.35, 0.5, 0.15]
    q = np.take_along_axis(opts, (4 * y ** 2 + (e[..., 0] - e[..., 1]) ** 2 + 0.6 * (e[..., 1] - e[..., 2]) ** 2).argmin(0)[None, ..., None], 0)[0].astype(int)
    return 0x8000 | q[..., 2] << 10 | q[..., 1] << 5 | q[..., 0]


def sixteen(pal, tex):
    """64 colours down to 16 (k-means, weighted by use), and the same textures packed 2 texels a byte"""
    n = np.bincount(tex, minlength=64) + 1e-3
    c = pal[np.argsort(pal.sum(1))[np.linspace(1, 62, 16).astype(int)]].copy()
    for _ in range(40):
        near = ((pal[:, None] - c[None]) ** 2).sum(-1).argmin(1)
        for k in range(16):
            if (near == k).any(): c[k] = np.average(pal[near == k], axis=0, weights=n[near == k])
    near = ((pal[:, None] - c[None]) ** 2).sum(-1).argmin(1)
    err = np.sqrt((n[:, None] * (pal - c[near]) ** 2).sum() / n.sum() / 3)
    t = near[tex]
    return c, (t[0::2] << 4 | t[1::2]).astype(np.uint8), err


def level_words_g():
    """Brightness of levels 0 (black) to 31 (full), and the level for each light. Even steps of the fourth root:
    equal ratios (A to C) leave a cliff at the dark end, where most of a texture would go black at once."""
    lo = G_FLOOR ** 0.25
    v = np.concatenate([[0], (lo + (1 - lo) * np.arange(31) / 30) ** 4])
    x = 1 + 30 * ((np.arange(1025) / 1024) ** 0.25 - lo) / (1 - lo)
    return v, np.clip(np.round(x), 0, 31).astype(int)


def shade_points(V, quads):
    """Where gouraud needs light: each corner of each quad, sharing where the rock is smooth. A corner's normal
    averages the quads round it that turn less than 50 degrees from its own; its bounce is theirs too."""
    at = {}
    for q, (c, *_r) in enumerate(quads):
        for i in set(c): at.setdefault(i, []).append(q)
    pos, nrm, near, corner, seen = [], [], [], [], {}
    for q, (c, _c, n, _a, *kind) in enumerate(quads):
        for i in c:
            grp = [k for k in at[i] if quads[k][4:] == tuple(kind) and quads[k][2] @ n > 0.64]
            m = norm(sum(quads[k][2] * quads[k][3] for k in grp))
            key = (i, *np.round(m * 50).astype(int))
            if key not in seen:
                seen[key] = len(pos)
                pos.append(V[i]); nrm.append(m)
                near += (grp * 4)[:4] if len(grp) < 3 else (grp + grp[:1])[:4]
            corner.append(seen[key])
    return np.array(pos), np.array(nrm), near, corner


def falloff():
    """light x 1/distance for (n . d): I / (max(d2, 0.35) d), in three tables by distance squared (Q8)"""
    out = []
    for shift in (2, 6, 10):
        d2 = (np.arange(256) + 0.5) * 2 ** shift / 256
        out += list(np.round(INTENSITY * 4096 / 256 * 65536 / (np.maximum(d2, 0.35) * np.sqrt(np.maximum(d2, 0.01)))).astype(int))
    return out


def main():
    src, out = sys.argv[1], sys.argv[2]
    V, quads = geometry()
    F, start, lp, lw = links(V, quads)
    q10 = lambda p: np.round((np.asarray(p) - [0, 0, Z0]) * 1024).astype(int).reshape(-1)
    mats = json.load(open(src))["materials"][:2]
    tex64, base, _ = textures(mats)
    half = len(tex64) // 2
    levels, words = level_words_g()
    tex, cram = b"", []
    for i, m in enumerate(mats):
        c, t, _ = sixteen(np.array(m["pal"], float).reshape(-1, 3), tex64[i * half:(i + 1) * half])
        tex += t.tobytes()
        cram += list(np.array([rgb15_hue(np.minimum(255, c * FLAME * k)) for k in levels]).T.reshape(-1))    # colour, then brightness
    tex = np.frombuffer(tex, np.uint8)
    spos, snrm, snear, corner = shade_points(V, quads)
    zs = np.arange(LEN * 8 + 1) / 8
    path = np.stack([cx(zs) * 1024, cy(zs) * 1024, np.arctan(1.8 * 0.11 * np.cos(zs * 0.11)) * 4096 / (2 * np.pi)], -1)
    arrays = [("int16_t", "tn_vert", q10(V)), ("uint16_t", "tn_quad", np.array([q[0] for q in quads]).reshape(-1)),
              ("int16_t", "tn_cen", q10([q[1] for q in quads])),
              ("int16_t", "tn_normal", np.round(np.array([q[2] for q in quads]) * 16384).astype(int).reshape(-1)),
              ("uint8_t", "tn_mat", [q[4] for q in quads]),
              ("uint16_t", "tn_link_start", start), ("uint16_t", "tn_link_patch", lp), ("int16_t", "tn_link_weight", lw),
              ("uint8_t", "tn_tex", tex), ("uint16_t", "tn_tex_base", base), ("uint16_t", "tn_cram", cram),
              ("uint8_t", "tn_level", words),
              ("int16_t", "tn_spos", q10(spos)), ("int16_t", "tn_snrm", np.round(snrm * 16384).astype(int).reshape(-1)),
              ("uint16_t", "tn_snear", snear), ("uint16_t", "tn_corner", corner), ("uint32_t", "tn_falloff", falloff()),
              ("int16_t", "tn_path", np.round(path).astype(int).reshape(-1)),
              ("int16_t", "tn_sin", np.round(np.sin(np.arange(5120) * 2 * np.pi / 4096) * 16384).astype(int))]
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, "tunnel_data.h"), "w", newline="\n") as f:
        f.write("/* made by tools/tunnel/make_data.py */\n#ifndef TUNNEL_DATA_H\n#define TUNNEL_DATA_H\n#include <stdint.h>\n")
        for k, v in dict(TN_VERTS=len(V), TN_QUADS=len(quads), TN_LINKS=len(lp), TN_TEX_BYTES=len(tex), TN_CRAM=len(cram), TN_SHADES=len(spos), TN_SIDES=SIDES, TN_LEN=LEN).items():
            f.write(f"#define {k} {v}\n")
        f.writelines(f"extern const {t} {k}[{len(v)}];\n" for t, k, v in arrays)
        f.write("#endif\n")
    with open(os.path.join(out, "tunnel_data.c"), "w", newline="\n") as f:
        f.write('#include "tunnel_data.h"\n')
        for t, k, v in arrays:
            f.write(f"const {t} {k}[{len(v)}] __attribute__((aligned(4))) = {{{','.join(str(int(x)) for x in v)}}};\n")
    size = {"int16_t": 2, "uint16_t": 2, "uint8_t": 1, "uint32_t": 4}
    print(f"{len(V)} vertices, {len(quads)} quads, {len(lp)} links; textures {len(tex)} bytes of VDP1 memory; "
          f"{sum(len(v) * size[t] for t, k, v in arrays)} bytes in all")


if __name__ == "__main__":
    main()
