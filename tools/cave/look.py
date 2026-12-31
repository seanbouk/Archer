"""Draw a cave mesh on the PC two ways: with a depth buffer (right), and as the VDP1 does (far to near, no depth
buffer), to see and count what goes wrong with the draw order."""
import numpy as np
from numba import njit, prange

W, H, FX, FY, NEAR = 320, 224, 228.0, 244.3, 0.12


@njit(cache=True)
def _tri(a, b, c, idb, zb, q, depth):
    ar = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
    if abs(ar) < 1e-9: return
    x0, x1 = max(0, int(np.ceil(min(a[0], b[0], c[0]) - 0.5))), min(W - 1, int(np.floor(max(a[0], b[0], c[0]) - 0.5)))
    y0, y1 = max(0, int(np.ceil(min(a[1], b[1], c[1]) - 0.5))), min(H - 1, int(np.floor(max(a[1], b[1], c[1]) - 0.5)))
    for y in range(y0, y1 + 1):
        for x in range(x0, x1 + 1):
            px, py = x + 0.5, y + 0.5
            u = ((b[0] - px) * (c[1] - py) - (b[1] - py) * (c[0] - px)) / ar
            v = ((c[0] - px) * (a[1] - py) - (c[1] - py) * (a[0] - px)) / ar
            w = 1 - u - v
            if u < 0 or v < 0 or w < 0: continue
            iz = u * a[2] + v * b[2] + w * c[2]
            if not depth: idb[y, x] = q
            elif iz > zb[y, x]: zb[y, x] = iz; idb[y, x] = q


@njit(cache=True)
def _draw(C, Q, order, depth):
    """C: camera-space corners"""
    idb, zb = np.full((H, W), -1), np.zeros((H, W))
    poly, out, s = np.empty((8, 3)), np.empty((8, 3)), np.empty((8, 3))
    for q in order:
        n = 0
        for i in range(4):                              # clip at the near plane
            a, b = C[Q[q, i]], C[Q[q, (i + 1) % 4]]
            if a[2] >= NEAR: poly[n] = a; n += 1
            if (a[2] >= NEAR) != (b[2] >= NEAR):
                t = (NEAR - a[2]) / (b[2] - a[2]); poly[n] = a + (b - a) * t; n += 1
        for i in range(n):
            z = poly[i, 2]
            s[i, 0], s[i, 1], s[i, 2] = W / 2 + FX * poly[i, 0] / z, H / 2 - FY * poly[i, 1] / z, 1 / z
        for i in range(1, n - 1): _tri(s[0], s[i], s[i + 1], idb, zb, q, depth)
    return idb


def camera(V, eye, yaw, pitch=0):
    d = V - eye
    c, s = np.cos(yaw), np.sin(yaw)
    x, z = d[:, 0] * c - d[:, 2] * s, d[:, 0] * s + d[:, 2] * c
    c, s = np.cos(pitch), np.sin(pitch)
    return np.stack([x, d[:, 1] * c - z * s, z * c + d[:, 1] * s], 1)


def views(V, Q, cen, nrm, eye, yaw, key=None):
    """-> the right picture, and the painted one, as quad numbers. key(corner depths, centres) -> bigger is drawn first"""
    C = camera(V, eye, yaw)
    face = np.flatnonzero(((eye - cen) * nrm).sum(1) > 0)
    face = face[C[Q[face], 2].max(1) > NEAR]
    good = _draw(C, Q, face, True)
    if key is None: return good
    return good, _draw(C, Q, face[np.argsort(-key(C[Q[face]], face), kind="stable")], False)


def shade(ids, cen, nrm, fl, eye):
    d = eye - cen; r = np.linalg.norm(d, axis=1) + 0.1
    l = np.clip((nrm * d).sum(1) / r, 0, 1) * np.clip(1.5 - r / 25, 0.2, 1)
    col = np.where(fl[:, None], [200, 170, 120], [150, 150, 190]) * l[:, None]
    col = np.vstack([col * (0.85 + 0.15 * (np.arange(len(cen)) % 2))[:, None], [[255, 0, 255]]])
    return np.clip(col, 0, 255).astype(np.uint8)[ids]
