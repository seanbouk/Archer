"""A cave's shape from a level file (levels/*.txt): nodes joined by tunnels, as a field that's positive in air, and
the quads round it.

The rock is a smooth union of round shapes, roughened. The floor is a second surface through them, and the mesh has
corners exactly where the two meet (dual contouring), so floor and wall share an edge and every quad is one or the
other. Quads come out about a metre across, whatever joins what.
"""
import numpy as np
from numba import njit, prange

AXIS, FLOOR_AT = 1.25, 0.35             # a tunnel's middle above its floor; how gently two floors blend
SMOOTH = 0.9


def smax(a, b, k):
    h = np.clip(0.5 + 0.5 * (a - b) / k, 0, 1)
    return b + (a - b) * h + k * h * (1 - h)


@njit(parallel=True, cache=True)
def _near_path(P, c):
    """distance to a path, and the path's height at the nearest point"""
    d, h = np.empty(len(P)), np.empty(len(P))
    for i in prange(len(P)):
        best, hy = 1e18, 0.0
        for k in range(len(c) - 1):
            ex, ey, ez = c[k + 1, 0] - c[k, 0], c[k + 1, 1] - c[k, 1], c[k + 1, 2] - c[k, 2]
            x, y, z = P[i, 0] - c[k, 0], P[i, 1] - c[k, 1], P[i, 2] - c[k, 2]
            t = min(1.0, max(0.0, (x * ex + y * ey + z * ez) / (ex * ex + ey * ey + ez * ez)))
            q = (x - t * ex) ** 2 + (y - t * ey) ** 2 + (z - t * ez) ** 2
            if q < best: best, hy = q, c[k, 1] + t * ey
        d[i], h[i] = np.sqrt(best), hy
    return d, h


class Level:
    def __init__(self, path):
        self.nodes, self.tunnels, self.seed = {}, [], 1
        for line in open(path, encoding="utf8"):
            w = line.split("#")[0].split()
            if not w: continue
            opt = dict(x.split("=") for x in w if "=" in x)
            arg = [x for x in w[1:] if "=" not in x]
            if w[0] == "seed": self.seed = int(arg[0])
            elif w[0] == "node":
                self.nodes[arg[0]] = dict(name=arg[0], p=np.array([float(v) for v in arg[1:4]]), r=float(opt.get("r", 3)),
                                          h=float(opt.get("h", 4)), pillars=int(opt.get("pillars", 0)))
            elif w[0] in ("tunnel", "drop"):
                self.tunnels.append(dict(a=arg[0], b=arg[1], r=float(opt.get("r", 2.1)), wiggle=float(opt.get("wiggle", 1)), drop=w[0] == "drop",
                                         via=[np.array([float(v) for v in x.split(",")]) for x in opt.get("via", "").split(";") if x]))
            else: raise SystemExit(f"{path}: what's a '{w[0]}'?")
        rng = np.random.default_rng(self.seed)
        self.parts = []                 # what the chunks are made from: each node, and each length of tunnel
        for n in self.nodes.values(): self.parts.append(dict(kind="node", name=n["name"], node=n))
        for t in self.tunnels: self._tunnel(t, rng)
        self.pillars = []
        for n in self.nodes.values():
            for i in range(n["pillars"]):
                a = 2 * np.pi * (i + rng.uniform(-0.2, 0.2)) / n["pillars"] + 0.5
                d = n["r"] * (0.58 if n["pillars"] > 1 else 0.15) * rng.uniform(0.85, 1.15)
                self.pillars.append((n["p"][0] + d * np.cos(a), n["p"][2] + d * np.sin(a), rng.uniform(1.0, 1.35), n))
        self.phase = rng.uniform(0, 6.28, (4, 6))

    def _tunnel(self, t, rng):
        a, b = self.nodes[t["a"]], self.nodes[t["b"]]
        pts = np.array([a["p"], *t["via"], b["p"]])
        # a smooth curve through the points, a sample every half metre
        P = np.vstack([2 * pts[0] - pts[1], pts, 2 * pts[-1] - pts[-2]])
        out = []
        for i in range(1, len(P) - 2):
            u = np.linspace(0, 1, 200, endpoint=False)[:, None]
            p0, p1, p2, p3 = P[i - 1:i + 3]
            out.append(0.5 * (2 * p1 + (p2 - p0) * u + (2 * p0 - 5 * p1 + 4 * p2 - p3) * u ** 2 + (3 * p1 - p0 - 3 * p2 + p3) * u ** 3))
        c = np.vstack([*out, pts[-1:]])
        def resample(c):
            s = np.concatenate([[0], np.cumsum(np.hypot(*np.diff(c[:, [0, 2]], axis=0).T))])
            n = max(4, int(round(s[-1] / 0.5)))
            x = np.linspace(0, s[-1], n + 1)
            return np.stack([np.interp(x, s, c[:, k]) for k in range(3)], 1), x
        c, s = resample(c)
        L = s[-1]
        side = np.gradient(c[:, [0, 2]], axis=0); side /= np.linalg.norm(side, axis=1)[:, None]
        w = np.sin(np.pi * s / L) * (np.sin(2 * np.pi * s / rng.uniform(13, 18) + rng.uniform(0, 6.28)) * t["wiggle"])
        c[:, 0] += -side[:, 1] * w; c[:, 2] += side[:, 0] * w
        c, s = resample(c); L = s[-1]
        # level inside both nodes, and an even slope between them
        s0, s1 = a["r"], L - b["r"]
        if t["drop"]:                   # comes in through the wall high up, and stops there
            c = c[s <= s1 + 0.8]; s = s[s <= s1 + 0.8]
            y1 = a["p"][1] - 0.4 * (len(s) > 0)
        else: y1 = b["p"][1]
        f = np.clip((s - s0) / (s1 - s0), 0, 1)
        c[:, 1] = a["p"][1] + (y1 - a["p"][1]) * f * f * (3 - 2 * f)
        t["path"] = c; t["slope"] = abs(np.gradient(c[:, 1], s)).max()
        t["mid"] = [max(0, np.searchsorted(s, s0) - 1), min(len(s), np.searchsorted(s, s1) + 1)]
        n = max(1, int(round((s1 - s0) / 11)))
        cut = np.round(np.linspace(0, len(c) - 1, n + 1)).astype(int)
        for i in range(n):
            self.parts.append(dict(kind="tunnel", name=f"{t['a']}-{t['b']}.{i + 1}", t=t, path=c[max(0, cut[i] - 1):cut[i + 1] + 1]))

    def part_air(self, part, P):
        """how far inside a part (roughly; negative outside), and its floor there"""
        if part["kind"] == "node":
            n = part["node"]
            R = np.array([n["r"], n["h"] * 0.7, n["r"]])
            q = P - n["p"] - [0, n["h"] * 0.3, 0]
            k0 = np.linalg.norm(q / R, axis=-1); k1 = np.linalg.norm(q / R ** 2, axis=-1)
            return -np.where(k1 > 1e-6, k0 * (k0 - 1) / np.maximum(k1, 1e-6), -R.min()), np.full(len(P), n["p"][1])
        best, fl = _near_path(P, part["path"] + [0, AXIS, 0])
        fl -= AXIS
        return part["t"]["r"] - best, fl

    def rough(self, P):
        p = self.phase
        x, y, z = P.T
        return (0.22 * np.sin(1.1 * x + 0.7 * np.sin(0.9 * z + p[0, 0]) + p[0, 1]) * np.sin(1.3 * y + p[0, 2]) + 0.2 * np.sin(1.0 * z + 0.8 * np.sin(0.8 * y + p[1, 0]) + p[1, 1])
                + 0.14 * np.sin(2.1 * x + 1.3 * y + p[2, 0]) * np.sin(1.9 * z - 1.1 * y + p[2, 1]) + 0.25 * np.sin(0.37 * x + 0.31 * z + p[3, 0]))

    def fields(self, P):
        """(wall, floor): each positive on the air's side. Air is where both are."""
        P = np.asarray(P, float).reshape(-1, 3)
        air, fsum, wsum = np.full(len(P), -1e3), np.zeros(len(P)), np.zeros(len(P))
        for part in self.parts:
            lo, hi = self.box(part)
            m = ((P > lo - 4) & (P < hi + 4)).all(1)
            if not m.any(): continue
            a, f = self.part_air(part, P[m])
            air[m] = smax(air[m], a, SMOOTH) if part["kind"] == "node" else np.where(air[m] > -900, smax(air[m], a, SMOOTH), a)
            w = np.exp(np.clip(a, -12, 12) / FLOOR_AT)
            fsum[m] += w * f; wsum[m] += w
        rough = self.rough(P)
        air = air + rough
        for x, z, r, n in self.pillars:
            lo = n["p"][1]
            t = np.clip((P[:, 1] - lo) / n["h"], 0, 1)
            rr = r * (1 + 0.5 * (2 * t - 1) ** 4)
            d = np.hypot(P[:, 0] - x, P[:, 2] - z) - rr + 0.5 * rough
            near = (P[:, 1] > lo - 2) & (P[:, 1] < lo + n["h"] + 2)
            air = np.where(near, -smax(-air, -d, 0.5), air)
        wall = np.maximum(air, -4)
        fl = fsum / np.maximum(wsum, 1e-300) + 0.09 * np.sin(1.1 * P[:, 0] + 1.7) * np.sin(0.9 * P[:, 2]) + 0.05 * np.sin(2.3 * P[:, 2] + P[:, 0])
        return wall, np.where(wsum > 1e-30, P[:, 1] - fl, -4)

    def air(self, P):
        w, f = self.fields(P)
        return np.minimum(w, f)

    def box(self, part):
        if part["kind"] == "node":
            n = part["node"]
            return n["p"] - [n["r"], n["h"] * 0.4, n["r"]], n["p"] + [n["r"], n["h"], n["r"]]
        r = part["t"]["r"]
        return part["path"].min(0) - [r, r - AXIS, r], part["path"].max(0) + [r, r + AXIS, r]

    def check(self):
        """what the author should know before the slow part"""
        out = []
        for t in self.tunnels:
            if t["slope"] > 0.7: out.append(f"{t['a']}-{t['b']} is steep: {t['slope']:.2f}")
        shares = lambda a, b: a["kind"] != b["kind"] and (a if a["kind"] == "node" else b)["name"] in ((b if a["kind"] == "node" else a)["t"]["a"], (b if a["kind"] == "node" else a)["t"]["b"])
        for i, a in enumerate(self.parts):
            for b in self.parts[:i]:
                if shares(a, b) or (a["kind"] == b["kind"] == "tunnel" and {a["t"]["a"], a["t"]["b"]} & {b["t"]["a"], b["t"]["b"]}): continue
                pa = a["path"] if a["kind"] == "tunnel" else a["node"]["p"][None]
                d = self.part_air(b, pa + [0, AXIS, 0])[0].max() + (a["t"]["r"] if a["kind"] == "tunnel" else a["node"]["r"])
                if d > -1: out.append(f"{a['name']} and {b['name']} come within {max(0, -d):.1f} m of each other")
        return out


def grad(f, P, h=0.02):
    g = np.stack([f(P + np.eye(3)[k] * h) - f(P - np.eye(3)[k] * h) for k in range(3)], 1)
    return g / (2 * h)


def mesh(lv, relax=40):
    """-> vertices, quads (vertex numbers, wound so the normal faces the air), is-floor"""
    boxes = [lv.box(p) for p in lv.parts]
    # half a metre off in y, so floors at whole heights don't lie along the grid
    lo = np.floor(np.min([b[0] for b in boxes], 0) - 2) - [0, 0.5, 0]; hi = np.ceil(np.max([b[1] for b in boxes], 0) + 2)
    n = (hi - lo).astype(int) + 1
    ax = [lo[k] + np.arange(n[k]) for k in range(3)]
    G = np.stack(np.meshgrid(*ax, indexing="ij"), -1)
    A = lv.air(G.reshape(-1, 3)).reshape(n)
    S = A > 0
    cells, corners = {}, []             # cell -> vertex
    faces = []
    for k in range(3):
        a = S.take(range(n[k] - 1), k); b = S.take(range(1, n[k]), k)
        I = np.argwhere(a != b)
        e = np.eye(3, dtype=int)[k]
        p0, p1 = (lo + I).astype(float), (lo + I + e).astype(float)
        inside = a[tuple(I.T)]
        for _ in range(14):
            m = (p0 + p1) / 2
            s = (lv.air(m) > 0) == inside
            p0 = np.where(s[:, None], m, p0); p1 = np.where(s[:, None], p1, m)
        m = (p0 + p1) / 2
        w, f = lv.fields(m)
        u, v = np.eye(3, dtype=int)[(k + 1) % 3], np.eye(3, dtype=int)[(k + 2) % 3]
        for i in range(len(I)):
            ring = [tuple(I[i] - u - v), tuple(I[i] - v), tuple(I[i]), tuple(I[i] - u)]
            if inside[i]: ring = ring[::-1]             # so the normal points back into the air
            faces.append((ring, f[i] < w[i], m[i]))
    acc = []
    Q, fl = [], []
    for ring, isf, m in faces:
        q = []
        for c in ring:
            if c not in cells: cells[c] = len(acc); acc.append([[], []])
            acc[cells[c]][int(isf)].append(m); q.append(cells[c])
        Q.append(q); fl.append(isf)
    Q, fl = np.array(Q), np.array(fl)
    V = np.array([np.mean(a[0] + a[1], 0) for a in acc])
    crease = np.array([bool(a[0]) and bool(a[1]) for a in acc]); onfloor = np.array([bool(a[1]) for a in acc])
    # even the quads out: each corner towards its neighbours' middle, then back on to its surface (or both)
    E = np.vstack([Q[:, [i, (i + 1) % 4]] for i in range(4)]); E = np.unique(np.sort(E, 1), axis=0)
    ce = crease[E].all(1)
    both = np.zeros(len(V), int); np.add.at(both, E[ce].ravel(), 1)
    use = np.where(crease[E[:, 0]] == crease[E[:, 1]], True, False)
    wallf, floorf = (lambda P: lv.fields(P)[0]), (lambda P: lv.fields(P)[1])
    for it in range(relax + 1):
        if it:
            s, c = np.zeros_like(V), np.zeros(len(V))
            for a, b in ((0, 1), (1, 0)):
                ok = ~crease[E[:, a]] | (crease[E[:, b]])
                np.add.at(s, E[ok, a], V[E[ok, b]]); np.add.at(c, E[ok, a], 1)
            go = (c > 0) & ~(crease & (both != 2))
            V[go] += 0.5 * (s[go] / c[go, None] - V[go])
        for _ in range(3 if it else 8):
            w, f = lv.fields(V)
            m = ~onfloor | crease
            g = grad(wallf, V[m]); V[m] -= np.clip(w[m] / np.maximum((g ** 2).sum(1), 0.2), -0.4, 0.4)[:, None] * g
            g = grad(floorf, V[onfloor]); f = floorf(V[onfloor])
            V[onfloor] -= np.clip(f / np.maximum((g ** 2).sum(1), 0.2), -0.4, 0.4)[:, None] * g
    return V, Q, fl, crease


def flatten(V, Q, fl):
    """Badly bent quads become two triangles (a repeated corner), or they'd be culled when half of one still shows.
    Then wind every quad to start at its top left as you face it, so textures keep the same way up."""
    un = lambda v: v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-9)
    tri = lambda q: np.cross(V[q[1]] - V[q[0]], V[q[2]] - V[q[0]])
    out, f2 = [], []
    for q, f in zip(Q, fl):
        P = V[q]
        n = un(np.cross(P[2] - P[0], P[3] - P[1]))
        t = un(np.stack([np.cross(P[i] - P[i - 1], P[(i + 1) % 4] - P[i]) for i in range(4)]))
        if (t @ n).min() > 0.94:
            u = V[q] @ ([0, 1, 0] if not f else [0, 0, 1])
            k = max(range(4), key=lambda i: u[i] + u[(i + 1) % 4])      # the top edge
            out.append([q[(k + i) % 4] for i in range(4)]); f2.append(f)
            continue
        ways = [([q[0], q[1], q[2]], [q[0], q[2], q[3]]), ([q[1], q[2], q[3]], [q[1], q[3], q[0]])]
        best = max(ways, key=lambda w: un(tri(w[0])) @ un(tri(w[1])))
        for w in best:
            if np.linalg.norm(tri(w)) > 0.02: out.append([w[0], w[1], w[2], w[2]]); f2.append(f)
    return np.array(out), np.array(f2)


def frame(V, Q):
    """centre, normal and area, triangles included"""
    P = V[Q]
    n = np.cross(P[:, 2] - P[:, 0], P[:, 3] - P[:, 1])
    area = np.linalg.norm(n, axis=1) / 2
    three = Q[:, 2] == Q[:, 3]
    return np.where(three[:, None], P[:, :3].mean(1), P.mean(1)), n / np.maximum(2 * area, 1e-9)[:, None], area
