"""Spike 5's flooded room for the Saturn (saturn/water): a cave with a dry ledge, a pillar and a rock
standing in still water at y = 0. Nothing is modelled below the water, so the reflection is the same
room with y negated.

    python tools/water/make_data.py private/sim/textures.json saturn/water/gen

Two sets of palettes and textures, one for each way of darkening a quad (docs/design.md, sections 1 and 6):
  A  64 colours, 4 halving palette copies x 8 colour-calculation ratios (spike 4's)
  B  16 colours, 31 palette copies and no colour calculation, which leaves that free for the water
  C  the same with 55, as many as two materials leave room for
  G  31 and black, laid out so a pixel's low 5 bits are the brightness: VDP1 gouraud, which adds to those bits,
     then slides between the palettes. Its steps close up towards black
"""
import json, os, sys
import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tunnel"))
from make_data import FLAME, INTENSITY, KEEP, MAX_LINKS, RHO, falloff, level_words, norm, textures

SEG = 36
RINGS = [(0, 1.0), (1.0, 1.03), (2.0, 1.0), (3.0, 0.88), (3.8, 0.62), (4.3, 0.3)]      # height, share of the radius
PILLAR, STUMP = (1.2, 0.9), (-2.5, 1.6)
LEDGE = 0.3
PPM = 32                    # water texels a metre
B_LEVELS, C_LEVELS = 31, 55
DIMMEST = 30 / 7            # stops below full, for A to C
G_FLOOR = 0.022             # gouraud's dimmest: only the brightest few of a rock's 16 colours still show, so it dissolves


def wall_r(a): return 6.1 + 0.6 * np.sin(2 * a + 1) + 0.35 * np.sin(5 * a) + 0.2 * np.sin(9 * a + 2)
def shore(x): return -2.2 + 0.3 * np.sin(1.7 * x)


def geometry():
    V, quads = [], []

    def vert(x, y, z): V.append((x, y, z)); return len(V) - 1

    def quad(c, toward, mat, solid):
        """toward: a point on the side the quad faces. solid: something lit can be seen behind it"""
        p = np.array([V[i] for i in c], float)
        cen = p.mean(0)
        n = norm(np.cross(p[2] - p[0], p[1] - p[3]))
        if n @ (np.asarray(toward) - cen) < 0: n = -n
        area = 0.5 * (np.linalg.norm(np.cross(p[2] - p[0], p[1] - p[0])) + np.linalg.norm(np.cross(p[3] - p[0], p[2] - p[0])))
        quads.append((c, cen, n, max(area, 0.05), mat, solid))

    ang = np.arange(SEG) * 2 * np.pi / SEG
    rng = np.random.default_rng(5)
    rings = []
    for y, k in RINGS:
        bump = rng.uniform(-0.18, 0.18, SEG) * (y > 0)
        lift = rng.uniform(-0.12, 0.12, SEG) * (y > 0)
        r = wall_r(ang) * k + bump
        rings.append([vert(r[i] * np.cos(ang[i]), y + lift[i], r[i] * np.sin(ang[i])) for i in range(SEG)])
    for lo, hi in zip(rings, rings[1:]):
        for i in range(SEG):
            j = (i + 1) % SEG
            quad([hi[i], hi[j], lo[j], lo[i]], (0, 1.5, 0), 0, 0)
    top = vert(0, 4.5, 0)
    for i in range(0, SEG, 2):
        r = rings[-1]
        quad([r[i], r[i + 1], r[(i + 2) % SEG], top], (0, 1.5, 0), 0, 0)

    def column(at, prof, sides, cap):
        ringv = []
        for y, r in prof:
            w = r * (1 + rng.uniform(-0.12, 0.12, sides))
            a = np.arange(sides) * 2 * np.pi / sides
            ringv.append([vert(at[0] + w[i] * np.cos(a[i]), y, at[1] + w[i] * np.sin(a[i])) for i in range(sides)])
        for lo, hi in zip(ringv, ringv[1:]):
            for i in range(sides):
                j = (i + 1) % sides
                m = (np.array(V[lo[i]]) + V[lo[j]]) / 2
                out = np.array([m[0] - at[0], 0, m[2] - at[1]]) * 20 + m
                quad([hi[i], hi[j], lo[j], lo[i]], out, 0, 1)
        if cap:
            r = ringv[-1]
            t = vert(at[0], prof[-1][0] + 0.12, at[1])
            for i in range(0, sides, 2):
                quad([r[i], r[i + 1], r[(i + 2) % sides], t], (at[0], 9, at[1]), 0, 1)

    column(PILLAR, [(0, 0.8), (1, 0.6), (2, 0.55), (3, 0.8), (4.1, 1.35)], 10, False)
    column(STUMP, [(0, 0.85), (0.65, 0.5)], 8, True)

    # the ledge: rows across the room from wall to wall, and its lip
    def width(z):
        x = np.linspace(-8, 8, 1601)
        ok = np.hypot(x, z) < wall_r(np.arctan2(z, x)) * 1.02
        return x[ok][0], x[ok][-1]
    rows = []
    for f in (0, 0.25, 0.5, 0.75, 1.0):
        row = []
        for i in range(11):
            zz = -2.2 - f * 3.4
            a, b = width(zz)
            x = a + (b - a) * i / 10
            row.append(vert(x, LEDGE + rng.uniform(-0.05, 0.05), zz + (shore(x) + 2.2) * (1 - f)))
        rows.append(row)
    foot = [vert(V[i][0], 0, V[i][2] + 0.12) for i in rows[0]]
    for r0, r1 in zip(rows, rows[1:]):
        for i in range(10): quad([r1[i], r1[i + 1], r0[i + 1], r0[i]], (0, 50, -4), 1, 1)
    for i in range(10): quad([rows[0][i], rows[0][i + 1], foot[i + 1], foot[i]], (V[foot[i]][0], 0.5, 40), 1, 1)
    return np.array(V, float), quads


def links(quads):
    cen = np.array([q[1] for q in quads]); n = np.array([q[2] for q in quads]); area = np.array([q[3] for q in quads])
    r = cen[None] - cen[:, None]
    d2 = (r * r).sum(-1); d = np.sqrt(d2) + 1e-9
    ci = (r * n[:, None]).sum(-1) / d
    cj = -(r * n[None]).sum(-1) / d
    ok = (ci > 0) & (cj > 0)
    np.fill_diagonal(ok, False)
    for s in np.linspace(0.08, 0.92, 15):               # the pillar is in the way
        p = cen[:, None] + r * s
        ok &= np.hypot(p[..., 0] - PILLAR[0], p[..., 2] - PILLAR[1]) > 0.42
    F = np.where(ok, ci * cj / (np.pi * (d2 + 0.5)) * area[None], 0)
    F *= np.minimum(1, 0.95 / np.maximum(F.sum(1), 1e-9))[:, None]
    start, lp, lw = [0], [], []
    for w in F:
        k = np.sort(np.argsort(-w)[:MAX_LINKS]); k = k[w[k] > 0]
        v = w[k] * w.sum() / w[k].sum() * RHO if len(k) else w[k]
        lp += list(k); lw += list(np.round(v * 32768).astype(int)); start.append(len(lp))
    return start, lp, lw


def rgb15(c):
    q = np.clip(np.round(np.asarray(c, float) / 255 * 31), 0, 31).astype(int)
    return 0x8000 | q[..., 2] << 10 | q[..., 1] << 5 | q[..., 0]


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


def level_words_b(n):
    v = 2 ** (-np.arange(n) * DIMMEST / (n - 1))
    t = np.maximum(np.arange(1025) / 1024, 1e-5)
    best = np.abs(np.log(t)[:, None] - np.log(v)[None]).argmin(1)
    return v, np.where(t < v[-1] * 0.72, 0xFFFF, best << 4)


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
    for q, (c, _c, n, _a, mat, solid) in enumerate(quads):
        for i in c:
            grp = [k for k in at[i] if quads[k][4] == mat and quads[k][5] == solid and quads[k][2] @ n > 0.64]
            m = norm(sum(quads[k][2] * quads[k][3] for k in grp))
            key = (i, *np.round(m * 50).astype(int))
            if key not in seen:
                seen[key] = len(pos)
                pos.append(V[i]); nrm.append(m)
                near += (grp * 4)[:4] if len(grp) < 3 else (grp + grp[:1])[:4]
            corner.append(seen[key])
    return np.array(pos), np.array(nrm), near, corner


def level_words_copies():
    """scheme A under water: the palette copies only, as the water's ratio replaces the quad's"""
    v = 0.5 ** np.arange(4)
    t = np.maximum(np.arange(1025) / 1024, 1e-5)
    best = np.abs(np.log(t)[:, None] - np.log(v)[None]).argmin(1)
    return np.where(t < v[-1] * 0.72, 0xFFFF, best << 6)


def water():
    # ripples: the phase of a few waves of one length, so turning the palette moves every crest
    T = 128
    y, x = np.mgrid[0:T, 0:T] * 2 * np.pi / T
    z = sum(a * np.exp(1j * (kx * x + ky * y + p)) for kx, ky, a, p in
            [(14, 2, 1, 0), (12, 7, .8, 1), (12, -8, .8, 2.2), (6, 13, .7, 4), (8, -12, .5, 5), (-4, 14, .4, 3)])
    ph = (np.floor((np.angle(z) / (2 * np.pi) % 1) * 15).astype(int) % 15) + 1
    cells = ph.reshape(16, 8, 16, 8).swapaxes(1, 2).reshape(256, 64)
    chars = np.concatenate([np.zeros((1, 64), int), cells]).reshape(-1)
    chars = chars[0::2] << 4 | chars[1::2]
    # cells holding water: inside the walls (which hide the ragged edge) and not under the ledge
    c = (np.arange(64) + 0.5) * 8 / PPM - 8
    X, Z = np.meshgrid(c, c)
    wet = (np.hypot(X, Z) < wall_r(np.arctan2(Z, X)) + 0.3) & (Z > shore(X) - 0.1)
    wet &= np.hypot(X - PILLAR[0], Z - PILLAR[1]) > 0.45
    spans = []
    for row in wet:
        k = np.nonzero(row)[0]
        spans += [k[0], k[-1] + 1] if len(k) else [0, 0]
    mask = np.packbits(wet.reshape(-1))
    # 16 brightnesses, half a stop apart; light on the water is I h / d^3 (log2, Q4), by d^2 in cells
    d2 = (np.arange(1024) * 4 + 2) / 16
    logd = np.round(16 * (np.log2(INTENSITY) - 1.5 * np.log2(np.maximum(d2, 0.35)))).astype(int)
    logh = np.round(16 * np.log2(np.maximum(np.arange(256) + 0.5, 1) / 32)).astype(int)         # height (or flame), 32 = 1
    tint = np.array([120, 112, 84.0])                       # silty green under an orange flame
    bright = 2 ** ((np.arange(16) - 15) / 2.0)
    bright[0] = 0
    ripple = (np.arange(16) / 15)
    ramp = rgb15(np.minimum(255, tint[None, None] * bright[:, None, None] * (0.12 + 1.0 * ripple[None, :, None] ** 2)))
    crest = np.round(15 * (0.5 + 0.5 * np.cos(np.arange(60) * 2 * np.pi / 60)) ** 1.6).astype(int)
    return chars, wet, spans, logd, logh, ramp.reshape(-1), crest


def main():
    src, out = sys.argv[1], sys.argv[2]
    V, quads = geometry()
    start, lp, lw = links(quads)
    mats = json.load(open(src))["materials"][:2]
    texa, base, crama = textures(mats)
    half = len(texa) // 2
    texb, cramb, cramc, cramg = b"", [], [], []
    (vb, words_b), (vc, words_c) = level_words_b(B_LEVELS), level_words_b(C_LEVELS)
    vg, words_g = level_words_g()
    for i, m in enumerate(mats):
        pal = np.array(m["pal"], float).reshape(-1, 3)
        c, t, err = sixteen(pal, texa[i * half:(i + 1) * half])
        print(f"{m['name']}: 16 colours, off by {err:.1f} of 255 from the 64")
        texb += t.tobytes()
        shade = lambda k: list(rgb15_hue(np.minimum(255, c * FLAME * k)))
        for k in vb: cramb += shade(k)
        for k in vc: cramc += shade(k)
        g = np.array([shade(k) for k in vg])
        cramg += list(g.T.reshape(-1))                                      # colour, then brightness
        use = np.bincount(np.stack([t >> 4, t & 15]).reshape(-1), minlength=16) / (2 * t.size)
        print("  lit texels, gouraud levels 0-9: " + " ".join(f"{use[r != 0x8000].sum():.0%}" for r in g[:10]))
    spos, snrm, snear, corner = shade_points(V, quads)
    chars, wet, spans, logd, logh, ramp, crest = water()
    q10 = lambda p: np.round(np.asarray(p) * 1024).astype(int).reshape(-1)
    a = np.arange(64) * 2 * np.pi / 64
    # how much of the reflection you see: height over distance, sixteenths (straight down is weakest)
    sl = (np.arange(64) + 0.5) / 16
    fres = np.round(256 * (0.45 + 0.55 * (1 - sl / np.sqrt(1 + sl * sl)) ** 2.5)).astype(int)
    arrays = [("int16_t", "wt_vert", q10(V)), ("uint16_t", "wt_quad", np.array([q[0] for q in quads]).reshape(-1)),
              ("int16_t", "wt_cen", q10([q[1] for q in quads])),
              ("int16_t", "wt_normal", np.round(np.array([q[2] for q in quads]) * 16384).astype(int).reshape(-1)),
              ("uint8_t", "wt_mat", [q[4] for q in quads]), ("uint8_t", "wt_solid", [q[5] for q in quads]),
              ("uint16_t", "wt_link_start", start), ("uint16_t", "wt_link_patch", lp), ("int16_t", "wt_link_weight", lw),
              ("uint8_t", "wt_tex_a", texa), ("uint8_t", "wt_tex_b", np.frombuffer(texb, np.uint8)), ("uint16_t", "wt_tex_base", base),
              ("uint16_t", "wt_cram_a", crama), ("uint16_t", "wt_cram_b", cramb), ("uint16_t", "wt_cram_c", cramc), ("uint16_t", "wt_cram_g", cramg), ("uint8_t", "wt_keep", KEEP),
              ("uint16_t", "wt_level_a", level_words()), ("uint16_t", "wt_level_copies", level_words_copies()), ("uint16_t", "wt_level_b", words_b), ("uint16_t", "wt_level_c", words_c), ("uint8_t", "wt_level_g", words_g),
              ("int16_t", "wt_spos", q10(spos)), ("int16_t", "wt_snrm", np.round(snrm * 16384).astype(int).reshape(-1)), ("uint16_t", "wt_snear", snear), ("uint16_t", "wt_corner", corner),
              ("uint32_t", "wt_falloff", falloff()), ("uint16_t", "wt_fresnel", fres),
              ("int16_t", "wt_wall_r", np.round(wall_r(a) * 1024).astype(int)),
              ("int16_t", "wt_sin", np.round(np.sin(np.arange(5120) * 2 * np.pi / 4096) * 16384).astype(int)),
              ("uint8_t", "wt_chars", chars), ("uint8_t", "wt_wet", wet.reshape(-1).astype(int)), ("uint8_t", "wt_span", spans),
              ("int16_t", "wt_logd", logd), ("int16_t", "wt_logh", logh), ("uint16_t", "wt_ramp", ramp), ("uint8_t", "wt_crest", crest)]
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, "water_data.h"), "w", newline="\n") as f:
        f.write("/* made by tools/water/make_data.py */\n#ifndef WATER_DATA_H\n#define WATER_DATA_H\n#include <stdint.h>\n")
        for k, v in dict(WT_VERTS=len(V), WT_QUADS=len(quads), WT_LINKS=len(lp), WT_TEX_A=len(texa), WT_TEX_B=len(texb),
                         WT_CHARS=len(chars), WT_CRAM_B=len(cramb), WT_CRAM_C=len(cramc), WT_CRAM_G=len(cramg), WT_SHADES=len(spos),
                         WT_PILLAR_X=int(PILLAR[0] * 1024), WT_PILLAR_Z=int(PILLAR[1] * 1024),
                         WT_STUMP_X=int(STUMP[0] * 1024), WT_STUMP_Z=int(STUMP[1] * 1024)).items():
            f.write(f"#define {k} {v}\n")
        f.writelines(f"extern const {t} {k}[{len(v)}];\n" for t, k, v in arrays)
        f.write("#endif\n")
    with open(os.path.join(out, "water_data.c"), "w", newline="\n") as f:
        f.write('#include "water_data.h"\n')
        for t, k, v in arrays:
            f.write(f"const {t} {k}[{len(v)}] __attribute__((aligned(4))) = {{{','.join(str(int(x)) for x in v)}}};\n")
    size = {"int16_t": 2, "uint16_t": 2, "uint8_t": 1, "uint32_t": 4}
    print(f"{len(V)} vertices, {len(quads)} quads, {len(lp)} links; {int(wet.sum())} water cells; "
          f"{sum(len(v) * size[t] for t, k, v in arrays)} bytes in all")


if __name__ == "__main__":
    main()
