"""A level file to everything the Saturn needs: CAVE.DAT (one block a chunk, streamed off the disc) and
cave_data.c/.h (the index, textures and tables, held in memory).

    python tools/cave/make_cave.py levels/first.txt private/sim/textures.json saturn/cave

A chunk is a node, or a length of tunnel. Each holds its own mesh, bounce links, collision field and a list of what
can be seen from inside it. Every chunk is given a slot in the light arrays that nothing loaded with it shares, so
links between chunks are plain numbers, right the moment the block is in memory.
Also draws the map: build/cave-map.png.
"""
import json, os, sys, time
import numpy as np
from numba import njit, prange
from scipy.spatial import cKDTree

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "tunnel")]
import make_map, shape
from make_data import RHO, FLAME, falloff, level_words_g, rgb15_hue, sixteen, textures, norm

SLOT = 384                      # patches in a slot: the most quads a chunk may have
MAX_SHADES = 640                # and corners to light
MAX_LINKS, REACH = 24, 12.0
CELL = 40                       # quads in a cell: what's culled together
SPOT = 10                       # quads of floor in a spot: each has its own list of what can be seen from it
GRID = 0.5                      # the collision field's spacing
SECTOR = 2048
BLOCK = 80 * 1024               # memory for one chunk
BLOCKS = 14                     # 12 fit in low work RAM; the rest go in high


@njit(cache=True)
def _at(A, lo, x, y, z):
    x, y, z = (x - lo[0]) / GRID, (y - lo[1]) / GRID, (z - lo[2]) / GRID
    i, j, k = int(np.floor(x)), int(np.floor(y)), int(np.floor(z))
    if i < 0 or j < 0 or k < 0 or i >= A.shape[0] - 1 or j >= A.shape[1] - 1 or k >= A.shape[2] - 1: return -1.0
    x -= i; y -= j; z -= k
    a = A[i, j, k] * (1 - z) + A[i, j, k + 1] * z; b = A[i, j + 1, k] * (1 - z) + A[i, j + 1, k + 1] * z
    c = A[i + 1, j, k] * (1 - z) + A[i + 1, j, k + 1] * z; d = A[i + 1, j + 1, k] * (1 - z) + A[i + 1, j + 1, k + 1] * z
    return (a * (1 - y) + b * y) * (1 - x) + (c * (1 - y) + d * y) * x


@njit(parallel=True, cache=True)
def sees(A, lo, a, b):
    """is the line from each a to each b clear?"""
    out = np.zeros(len(a), np.bool_)
    for i in prange(len(a)):
        dx, dy, dz = b[i, 0] - a[i, 0], b[i, 1] - a[i, 1], b[i, 2] - a[i, 2]
        L = np.sqrt(dx * dx + dy * dy + dz * dz) + 1e-9
        t, ok = 0.05, True
        while t < L - 0.05:
            d = _at(A, lo, a[i, 0] + dx * t / L, a[i, 1] + dy * t / L, a[i, 2] + dz * t / L)
            if d < -0.06: ok = False; break
            t += max(0.12, d * 0.8)
        out[i] = ok
    return out


def split(idx, cen, most):
    """halve a set of quads across its longest side until each part is small enough"""
    if len(idx) <= most: return [idx]
    k = np.ptp(cen[idx], axis=0).argmax()
    o = idx[np.argsort(cen[idx, k], kind="stable")]
    return split(o[:len(o) // 2], cen, most) + split(o[len(o) // 2:], cen, most)


def chunks(lv, V, Q, cen):
    """-> a name and the quads of each chunk"""
    air = np.stack([np.where(((cen > lv.box(p)[0] - 3) & (cen < lv.box(p)[1] + 3)).all(1), lv.part_air(p, cen)[0], -99) for p in lv.parts])
    own = air.argmax(0)
    # a scrap too small for a block of its own joins the neighbour it shares most corners with
    at = {}
    for q, c in enumerate(Q):
        for i in set(c): at.setdefault(i, []).append(q)
    for p in np.argsort(np.bincount(own, minlength=len(lv.parts))):
        me = np.flatnonzero(own == p)
        if len(me) == 0 or len(me) >= 60: continue
        near = [own[k] for q in me for i in Q[q] for k in at[i] if own[k] != p]
        own[me] = np.bincount(near).argmax()
    out = []
    for p in range(len(lv.parts)):
        for k, idx in enumerate(split(np.flatnonzero(own == p), cen, SLOT - 8)):
            if len(idx): out.append((lv.parts[p]["name"] + ("" if k == 0 else "abcdefgh"[k]), idx))
    return out


def links(A, lo, cen, nrm, area):
    N = len(cen)
    pairs = cKDTree(cen).query_pairs(REACH, output_type="ndarray")
    I, J = pairs.T
    r = cen[J] - cen[I]
    d2 = (r * r).sum(1); d = np.sqrt(d2) + 1e-9
    ci, cj = (r * nrm[I]).sum(1) / d, -(r * nrm[J]).sum(1) / d
    m = (ci > 0) & (cj > 0)
    I, J, d2, d, ci, cj = (x[m] for x in (I, J, d2, d, ci, cj))
    m = sees(A, lo, cen[I] + nrm[I] * 0.15, cen[J] + nrm[J] * 0.15) | (d < 1.5)
    I, J, d2, ci, cj = (x[m] for x in (I, J, d2, ci, cj))
    k = ci * cj / (np.pi * (d2 + 0.5))
    to, fr, w = np.concatenate([I, J]), np.concatenate([J, I]), np.concatenate([k * area[J], k * area[I]])
    o = np.lexsort((-w, to)); to, fr, w = to[o], fr[o], w[o]
    s = np.searchsorted(to, np.arange(N + 1))
    lp, lw = [], []
    for q in range(N):
        a, b = s[q], s[q + 1]
        x = w[a:b]
        total = min(x.sum(), 0.95)
        x, y = x[:MAX_LINKS], fr[a:b][:MAX_LINKS]
        g = np.round(x / max(x.sum(), 1e-9) * total * RHO * 32768).astype(int)
        lp.append(y[g > 0]); lw.append(g[g > 0])
    return lp, lw


def corners(V, Q, fl, cen, nrm, area):
    """Light is worked out at corners, shared where the rock is smooth: see shade_points in tools/tunnel/make_data.py"""
    at = {}
    for q, c in enumerate(Q):
        for i in set(c): at.setdefault(i, []).append(q)
    out = []
    for q, c in enumerate(Q):
        row = []
        for i in c:
            grp = [k for k in at[i] if fl[k] == fl[q] and nrm[k] @ nrm[q] > 0.64]
            m = norm(sum(nrm[k] * area[k] for k in grp))
            near = tuple((grp * 4)[:4] if len(grp) < 3 else (grp + grp[:1])[:4])
            row.append((int(i), *np.round(m * 50).astype(int), m, near))
        out.append(row)
    return out


def main():
    src, texsrc, out = sys.argv[1:4]
    t0 = time.time()
    say = lambda *a: print(f"[{time.time() - t0:5.1f}s]", *a, flush=True)
    lv = shape.Level(src)
    for w in lv.check(): say("warning:", w)
    V, Q, fl, _ = shape.mesh(lv)
    Q, fl = shape.flatten(V, Q, fl)
    cen, nrm, area = shape.frame(V, Q)
    say(f"{len(V)} vertices, {len(Q)} quads ({fl.sum()} of floor)")

    # the whole field, at the spacing the Saturn uses
    lo = np.floor(V.min(0) - 2); n = np.ceil((V.max(0) + 2 - lo) / GRID).astype(int) + 1
    G = np.stack(np.meshgrid(*[lo[k] + np.arange(n[k]) * GRID for k in range(3)], indexing="ij"), -1).reshape(-1, 3)
    A = np.clip(lv.air(G), -4, 3.96).reshape(n)
    A8 = np.clip(np.round(A * 32), -128, 127).astype(np.int8)

    ch = chunks(lv, V, Q, cen)
    # order the quads by chunk and cell
    cells = [split(idx, cen, CELL) for _, idx in ch]
    order = np.concatenate([np.concatenate(c) for c in cells])
    Q, fl, cen, nrm, area = Q[order], fl[order], cen[order], nrm[order], area[order]
    nq = np.array([len(idx) for _, idx in ch]); first = np.concatenate([[0], np.cumsum(nq)])
    owner = np.repeat(np.arange(len(ch)), nq); local = np.arange(len(Q)) - first[owner]
    ends = [np.concatenate([[0], np.cumsum([len(x) for x in c])]) for c in cells]
    lp, lw = links(A, lo, cen, nrm, area)
    shades = corners(V, Q, fl, cen, nrm, area)
    say(f"{len(ch)} chunks, {sum(len(x) for x in lp)} links")

    # what can be seen from inside each chunk: eyes over all its floor, to every quad facing them
    cell_of = np.concatenate([np.repeat(np.arange(len(c)), [len(x) for x in c]) for c in cells])
    vis, touch = [], [set() for _ in ch]
    at = {}
    for q, c in enumerate(Q):
        for i in set(c): at.setdefault(i, set()).add(owner[q])
    for s in at.values():
        for a in s: touch[a] |= s - {a}
    tree = cKDTree(cen)
    spots, spot_vis = [], []                            # the floor quads of each spot; the cells seen from it
    T3 = np.concatenate([cen, (cen + V[Q[:, 0]]) / 2, (cen + V[Q[:, 2]]) / 2]) + np.tile(nrm, (3, 1)) * 0.12
    whose = np.tile(np.arange(len(Q)), 3)
    for c in range(len(ch)):
        spots.append(split(np.flatnonzero((owner == c) & fl), cen, SPOT)); spot_vis.append([])
        for f in spots[c]:
            # all over the spot and a step beyond it, at eye height
            eyes = np.concatenate([cen[f] + d for d in ([0, 1.5, 0], [0.7, 1.5, 0.2], [-0.7, 1.5, -0.2], [0.2, 1.4, -0.7], [-0.2, 1.6, 0.7])])
            eyes = eyes[lv.air(eyes) > 0.15]
            seen = {(c, 0)}
            if len(eyes):
                E, T = np.meshgrid(np.arange(len(eyes)), np.arange(len(T3)), indexing="ij"); E, T = E.ravel(), T.ravel()
                d = eyes[E] - T3[T]
                m = ((d * nrm[whose[T]]).sum(1) > 0) & ((d ** 2).sum(1) < 45 ** 2)
                E, T = E[m], T[m]
                T = np.unique(whose[T[sees(A, lo, eyes[E], T3[T])]])
                seen |= {(owner[t], cell_of[t]) for t in T}
            spot_vis[c].append(seen)
        vis.append(sorted(set().union(*spot_vis[c])))
    size = lambda v: sum(len(cells[a][b]) for a, b in v)
    allspots = [v for c in spot_vis for v in c]
    say("quads seen from a chunk: mean %d, most %d; from a spot: mean %d, most %d" % (*(f([size(v) for v in vis]) for f in (np.mean, max)), *(f([size(v) for v in allspots]) for f in (np.mean, max))))
    # what to have loaded in each: itself, what it touches, what it sees; then what its neighbours need, while there's room
    mid = np.array([cen[first[c]:first[c + 1]].mean(0) for c in range(len(ch))])
    load = []
    for c in range(len(ch)):
        near = lambda s: sorted(s, key=lambda x: np.linalg.norm(mid[x] - mid[c]))
        L = [c] + near(touch[c])
        if len(L) > BLOCKS: raise SystemExit(f"{ch[c][0]} touches {len(L) - 1} chunks; there's room for {BLOCKS}")
        count = {}
        for a, b in vis[c]: count[a] = count.get(a, 0) + len(cells[a][b])
        L += sorted(count.keys() - set(L), key=lambda x: -count[x])
        lost = L[BLOCKS:]
        if lost: say(f"no room to show, from {ch[c][0]}: " + ", ".join(f"{ch[x][0]} ({np.linalg.norm(mid[x] - mid[c]):.0f} m)" for x in lost))
        vis[c] = [v for v in vis[c] if v[0] not in lost]
        for more in ({a for t in touch[c] for a in touch[t]}, {a for t in touch[c] for a, _ in vis[t]}): L += near(more - set(L))
        load.append(L[:BLOCKS])
    # slots: nothing that's in memory together, or linked to it, may share one
    target = [set(owner[np.concatenate(lp[first[c]:first[c + 1]])]) | {c} for c in range(len(ch))]
    clash = [set() for _ in ch]
    for L in load:
        s = set(L) | set().union(*(target[c] for c in L))
        for a in s: clash[a] |= s - {a}
    slot = np.full(len(ch), -1)
    for c in sorted(range(len(ch)), key=lambda c: -len(clash[c])):
        slot[c] = min(set(range(len(ch))) - {slot[x] for x in clash[c]})
    patch = slot[owner] * SLOT + local
    say(f"{slot.max() + 1} light slots; chunks loaded at once: up to {max(map(len, load))}")

    # the blocks
    q10 = lambda p: np.round(np.asarray(p) * 1024).astype(int)
    dat, idx = bytearray(), []
    names = ["cell", "face", "vert", "cen", "nrm", "corner", "spos", "snrm", "snear", "lstart", "lpatch", "lweight", "vis", "grid", "own", "spot"]
    worst = 0
    for c, (name, _) in enumerate(ch):
        a, b = first[c], first[c + 1]
        g0 = np.floor((V[Q[a:b]].reshape(-1, 3).min(0) - 0.8)).astype(int)
        g1 = np.ceil((V[Q[a:b]].reshape(-1, 3).max(0) + 0.8)).astype(int)
        org = (g0 + g1) // 2
        rel = lambda p: q10(np.asarray(p) - org)
        cel, vert, quad = [], [], []
        for k in range(len(cells[c])):
            qa, qb = a + ends[c][k], a + ends[c][k + 1]
            u, inv = np.unique(Q[qa:qb], return_inverse=True)
            if len(u) > 255: raise SystemExit("a cell with too many corners")
            p = V[u]; m = (p.min(0) + p.max(0)) / 2; r = np.linalg.norm(p - m, axis=1).max()
            cel.append([*rel(m), int(np.ceil(r * 1024)), sum(map(len, vert)), len(u), ends[c][k], qb - qa])
            vert.append(rel(p)); quad.append(inv.reshape(-1, 4))
        seen, spos, snrm, snear, corner = {}, [], [], [], []
        for q in range(a, b):
            for i, k1, k2, k3, m, near in shades[q]:
                key = (i, k1, k2, k3)
                if key not in seen:
                    seen[key] = len(spos); spos.append(rel(V[i])); snrm.append(np.round(m * 16384)); snear.append(patch[list(near)])
                corner.append(seen[key])
        if len(spos) > MAX_SHADES: raise SystemExit(f"{name}: {len(spos)} corners to light")
        gi = np.round((g0 - lo) / GRID).astype(int); gn = ((g1 - g0) / GRID).astype(int) + 1
        grid = np.full(gn, -128, np.int8)
        s0, s1 = np.maximum(gi, 0), np.minimum(gi + gn, A8.shape)
        grid[tuple(slice(x, y) for x, y in zip(s0 - gi, s1 - gi))] = A8[tuple(slice(x, y) for x, y in zip(s0, s1))]
        on = (g1 - g0)                                  # whose metre cube is it? (the chunk of the nearest rock)
        C = np.stack(np.meshgrid(*[g0[k] + np.arange(on[k]) + 0.5 for k in range(3)], indexing="ij"), -1).reshape(-1, 3)
        # its spot, or 255 if it isn't this chunk's at all
        own = np.where(owner[tree.query(C)[1]] == c, 0, 255)
        ftree = cKDTree(np.concatenate([cen[f] for f in spots[c]]))
        fs = np.repeat(np.arange(len(spots[c])), [len(f) for f in spots[c]])
        own = np.where(own == 0, fs[ftree.query(C - [0, 0.7, 0])[1]], 255).astype(np.uint8)
        lists = [sorted(((x, y) for x, y in v if x in load[c]), key=lambda t: np.linalg.norm(mid[t[0]] - mid[c])) for v in spot_vis[c]]
        spot = np.concatenate([[0], np.cumsum([len(v) for v in lists])]).astype(">u2")
        L = [x for q in range(a, b) for x in patch[lp[q]]]; W = [x for q in range(a, b) for x in lw[q]]
        # all it takes to tell which way a quad faces, in one cache line: the normal, its plane, its corners
        face = np.zeros(b - a, np.dtype([("n", ">i2", 3), ("mat", ">u2"), ("d", ">i4"), ("quad", "u1", 4)]))
        face["n"] = np.round(nrm[a:b] * 16384); face["mat"] = fl[a:b]; face["quad"] = np.concatenate(quad)
        face["d"] = np.round((np.round(nrm[a:b] * 16384) * rel(cen[a:b])).sum(1) / 4)
        part = dict(cell=np.array(cel, ">i2"), vert=np.concatenate(vert).astype(">i2"), cen=rel(cen[a:b]).astype(">i2"),
                    nrm=np.round(nrm[a:b] * 16384).astype(">i2"), corner=np.array(corner, ">u2"), spos=np.array(spos, ">i2"),
                    snrm=np.array(snrm).astype(">i2"), snear=np.array(snear, ">u2"), lstart=np.concatenate([[0], np.cumsum([len(x) for x in lp[a:b]])]).astype(">u2"),
                    lpatch=np.array(L, ">u2"), lweight=np.array(W, ">i2"), vis=np.array([x << 5 | y for v in lists for x, y in v], ">u2"), grid=grid, own=own, spot=spot, face=np.frombuffer(face.tobytes(), np.uint8))
        head = (4 * (len(names) + 1) + 15) & ~15
        body, offs = bytearray(), []
        for k in names:
            offs.append(head + len(body)); body += part[k].tobytes(); body += bytes(-len(body) % 16)
        blob = np.array([0x43415645, *offs], ">u4").tobytes().ljust(head, b"\0") + body
        worst = max(worst, len(blob))
        if len(blob) > BLOCK: raise SystemExit(f"{name}: {len(blob)} bytes, over a block")
        if "-v" in sys.argv: print(f"  {name:18s} {b - a} quads {len(blob) // 1024} KB (links {len(L) * 4 // 1024}, field {grid.size // 1024}), sees {sum(len(cells[x][y]) for x, y in vis[c])} quads")
        idx.append(dict(name=name, sector=len(dat) // SECTOR, bytes=len(blob), slot=slot[c], org=org, g0=g0 - org, gn=gn, on=on, grid=offs[names.index('grid')], own=offs[names.index('own')],
                        cells=len(cel), quads=b - a, verts=sum(map(len, vert)), shades=len(spos), vis=len(spots[c]), load=load[c]))
        dat += blob + bytes(-len(blob) % SECTOR)
    os.makedirs(os.path.join(out, "gen"), exist_ok=True); os.makedirs(os.path.join(out, "cd"), exist_ok=True)
    open(os.path.join(out, "cd", "CAVE.DAT"), "wb").write(dat)
    say(f"CAVE.DAT {len(dat) // 1024} KB; a chunk is {np.mean([i['bytes'] for i in idx]) / 1024:.0f} KB, at most {worst / 1024:.0f}")

    # textures and tables, as the tunnel's
    mats = json.load(open(texsrc))["materials"][:2]
    tex64, base, _ = textures(mats)
    half = len(tex64) // 2
    levels, words = level_words_g()
    tex, cram = b"", []
    for i, m in enumerate(mats):
        c, t, _ = sixteen(np.array(m["pal"], float).reshape(-1, 3), tex64[i * half:(i + 1) * half])
        tex += t.tobytes()
        cram += list(np.array([rgb15_hue(np.minimum(255, c * FLAME * k)) for k in levels]).T.reshape(-1))
    start = list(lv.nodes.values())[0]["p"]
    look = lv.tunnels[0]["path"][8] - start
    # a walk round everything, a stop every 3 m, for the survey and the walking test
    tour, seen, now = [], set(), list(lv.nodes)[0]
    while True:
        ways = [(k, t) for k, t in enumerate(lv.tunnels) if k not in seen and now in ((t["a"],) if t["drop"] else (t["a"], t["b"]))]
        if not ways: break
        k, t = sorted(ways, key=lambda w: w[1]["drop"])[0]
        seen.add(k); path = t["path"][3::6]
        tour += list(path if t["a"] == now else path[::-1]); now = t["b"] if t["a"] == now else t["a"]
    for k, t in enumerate(lv.tunnels):
        if k not in seen: tour += list(t["path"][3::6])
    # for shadows: from above, how far the nearest wall is at the most open height (32nds of a metre), half a metre apart
    plan = A8.max(1).T
    arrays = [("int32_t", "cv_tour", q10(np.array(tour)).reshape(-1)), ("uint8_t", "cv_tour_chunk", owner[tree.query(np.array(tour) + [0, 0.7, 0])[1]]), ("uint8_t", "cv_tex", np.frombuffer(tex, np.uint8)), ("uint16_t", "cv_tex_base", base), ("uint16_t", "cv_cram", cram), ("uint8_t", "cv_level", words),
              ("uint32_t", "cv_falloff", falloff()), ("int8_t", "cv_plan", plan.reshape(-1)), ("int16_t", "cv_sin", np.round(np.sin(np.arange(5120) * 2 * np.pi / 4096) * 16384).astype(int))]
    with open(os.path.join(out, "gen", "cave_data.h"), "w", newline="\n") as f:
        f.write("/* made by tools/cave/make_cave.py */\n#ifndef CAVE_DATA_H\n#define CAVE_DATA_H\n#include \"cave.h\"\n")
        for k, v in dict(CV_CHUNKS=len(ch), CV_SLOTS=slot.max() + 1, CV_SLOT=SLOT, CV_SHADES=MAX_SHADES, CV_BLOCK=BLOCK, CV_BLOCKS=BLOCKS, CV_MAX_CELLS=max(len(v) for v in allspots), CV_TEX_BYTES=len(tex),
                         CV_CRAM=len(cram), CV_PLAN_W=plan.shape[1], CV_PLAN_H=plan.shape[0], CV_PLAN_X=q10(lo[0]), CV_PLAN_Z=q10(lo[2]), CV_TOUR=len(tour), CV_DAT_BYTES=len(dat), CV_START_X=q10(start[0]), CV_START_Y=q10(start[1] + 0.2), CV_START_Z=q10(start[2]),
                         CV_START_YAW=int(np.arctan2(look[0], look[2]) * 2048 / np.pi)).items(): f.write(f"#define {k} {v}\n")
        f.writelines(f"extern const {t} {k}[{len(v)}];\n" for t, k, v in arrays)
        f.write("extern const cv_index cv_chunk[CV_CHUNKS];\n#endif\n")
    with open(os.path.join(out, "gen", "cave_data.c"), "w", newline="\n") as f:
        f.write('#include "cave_data.h"\n')
        for t, k, v in arrays: f.write(f"const {t} {k}[{len(v)}] __attribute__((aligned(4))) = {{{','.join(str(int(x)) for x in v)}}};\n")
        f.write("const cv_index cv_chunk[CV_CHUNKS] = {\n")
        v3 = lambda v: "{" + ",".join(str(int(x)) for x in v) + "}"
        for i in idx:
            f.write(f"  {{ \"{i['name'][:15]}\", {i['sector']}, {i['bytes']}, {v3(i['org'] * 1024)}, {v3(i['g0'] * 1024)}, {v3(i['gn'])}, {v3(i['on'])}, {i['grid']}, {i['own']}, "
                    f"{i['slot']}, {i['cells']}, {i['quads']}, {i['verts']}, {i['shades']}, {i['vis']}, {len(i['load'])}, {v3(i['load'])} }},\n")
        f.write("};\n")
    draw_map(lv, ch, cen, fl, owner, first, os.path.join(HERE, "..", "..", "build", "cave-map.png"))
    json.dump(dict(nodes={k: [float(x) for x in n["p"]] for k, n in lv.nodes.items()}), open(os.path.join(out, "gen", "nodes.json"), "w"))
    np.savez(os.path.join(out, "gen", "mesh.npz"), V=V, Q=Q, fl=fl, cen=cen, nrm=nrm, owner=owner)
    make_map.make(V, Q, fl, out)
    with open(os.path.join(out, "gen", "nodes.txt"), "w", newline="\n") as f:
        for k, n in lv.nodes.items(): f.write(f"{k} {q10(n['p'][0])} {q10(n['p'][1])} {q10(n['p'][2])}\n")
    say("done")


def draw_map(lv, ch, cen, fl, owner, first, path):
    from PIL import Image, ImageDraw
    k = 11
    lo, hi = cen.min(0) - 2, cen.max(0) + 2
    W, H = int((hi[0] - lo[0]) * k), int((hi[2] - lo[2]) * k)
    im = Image.new("RGB", (W, H), (18, 18, 22)); d = ImageDraw.Draw(im)
    xy = lambda p: ((p[0] - lo[0]) * k, H - (p[2] - lo[2]) * k)
    ymin, ymax = cen[fl][:, 1].min(), cen[fl][:, 1].max()
    for q in np.flatnonzero(fl)[np.argsort(cen[fl][:, 1])]:
        x, y = xy(cen[q]); t = (cen[q, 1] - ymin) / (ymax - ymin + 1e-9)
        hue = np.array([[230, 150, 90], [120, 170, 210], [170, 200, 120], [200, 140, 190], [210, 200, 110]])[owner[q] % 5]
        d.ellipse([x - 7, y - 7, x + 7, y + 7], fill=tuple((hue * (0.45 + 0.55 * t)).astype(int)))
    for x, z, r, n in lv.pillars:
        a, b = xy([x, 0, z]); d.ellipse([a - r * k, b - r * k, a + r * k, b + r * k], fill=(18, 18, 22))
    for n in lv.nodes.values():
        x, y = xy(n["p"]); d.text((x - 14, y - 6), f"{n['name']} {n['p'][1]:g}m", fill=(255, 255, 255))
    os.makedirs(os.path.dirname(path), exist_ok=True); im.save(path)


if __name__ == "__main__":
    main()
