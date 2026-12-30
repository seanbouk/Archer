"""Data for the boot test disc (saturn/boot): a small tunnel's baked bounce links, the arrow's direct
light at 64 places along it, the answer lighting.c should give, and one texture with its 4 palette copies.

    python tools/boot/make_data.py private/sim/textures.json saturn/boot/gen

The tunnel is straight and round, so nothing hides anything and the links are plain arithmetic.
The expected answer comes from a numpy copy of the fixed-point sums, not from lighting.c itself.
"""
import base64, json, os, sys
import numpy as np

NU, NV = 32, 8            # patches along the tunnel, and around it
LENGTH, RADIUS = 16.0, 1.2
STEPS = 64                # places the arrow can be
ALBEDO = 0.5
INTENSITY = 0.9           # light on a wall facing the arrow 1 m away
MAX_LINKS = 32
TEST_STEP, TEST_SWEEPS = 20, 8
# keep (of 32) in each of the VDP2's 8 colour calculation ratio registers: 7 even steps down one
# halving, then near black (docs/design.md section 1)
KEEP = [min(31, round(32 * 2 ** (-k / 8))) for k in range(7)] + [2]


def tunnel():
    x = (np.arange(NU) + 0.5) * LENGTH / NU
    a = (np.arange(NV) + 0.5) * 2 * np.pi / NV
    X, A = np.meshgrid(x, a)                          # rows go around, columns along
    n = np.stack([0 * A, -np.cos(A), -np.sin(A)], -1).reshape(-1, 3)
    p = np.stack([X, RADIUS * np.cos(A), RADIUS * np.sin(A)], -1).reshape(-1, 3)
    return p, n, (LENGTH / NU) * (2 * np.pi * RADIUS / NV)


def lit(p, n, q):
    d = q - p
    r2 = (d * d).sum(-1)
    return np.clip((d * n).sum(-1), 0, None) / np.sqrt(r2) / r2


def bake(p, n, area):
    N = len(p)
    d = p[None] - p[:, None]
    r2 = (d * d).sum(-1) + np.eye(N)
    F = np.clip((d * n[:, None]).sum(-1), 0, None) * np.clip(-(d * n[None]).sum(-1), 0, None) / r2 ** 2 * area / np.pi
    np.fill_diagonal(F, 0)
    row, col = np.divmod(np.arange(N), NU)
    cl = (row // 2) * (NU // 2) + col // 2
    C = np.zeros((N, cl.max() + 1))
    np.add.at(C.T, cl, F.T)
    start, links, weights = [0], [], []
    for w in C:
        keep = np.sort(np.argsort(-w)[:MAX_LINKS])
        keep = keep[w[keep] > 0]
        v = w[keep] * w.sum() / w[keep].sum()
        v *= min(1, 0.98 / v.sum())
        links += list(keep)
        weights += list(np.round(v * 32768).astype(int))
        start.append(len(links))
    return cl, np.array(start), np.array(links), np.array(weights)


def expected(direct, cl, start, links, weights, share, alb):
    """lighting.c's lt_sweep, one channel, integers only"""
    ind = np.zeros(len(direct), np.int64)
    for _ in range(TEST_SWEEPS):
        out = (np.clip(direct + ind, 0, 32767) * alb) >> 15
        acc = np.zeros(cl.max() + 1, np.int64)
        np.add.at(acc, cl, out * share)
        c = np.clip(acc >> 15, 0, 32767)
        ind = np.array([np.clip((weights[s:e] * c[links[s:e]]).sum() >> 15, 0, 32767)
                        for s, e in zip(start[:-1], start[1:])])
    h = 2166136261
    for v in np.repeat(ind, 3):                       # r, g and b, FNV-1a over 16-bit values
        h = ((h ^ int(v)) * 16777619) & 0xFFFFFFFF
    return h


def levels():
    """light (Q12 >> 5, up to 1.0) -> the nearest of the 32 levels by ratio; 255 = don't draw"""
    v = np.array([0.5 ** (i // 7) * KEEP[i % 7] / 32 for i in range(28)] + [0.5 ** c * KEEP[7] / 32 for c in range(4)])
    assert (np.diff(v) < 0).all()
    t = np.maximum((np.arange(129)) / 128, 1e-4)
    best = np.abs(np.log(t)[:, None] - np.log(v)[None]).argmin(1)
    return np.where(t < v[-1] * 0.72, 255, best)


def main():
    src, out = sys.argv[1], sys.argv[2]
    mat = json.load(open(src))["materials"][0]
    tex = np.frombuffer(base64.b64decode(mat["idx"]), np.uint8)[:4096].reshape(64, 64)   # the head-on one
    pal = np.array(mat["pal"]).reshape(-1, 3)
    copies = np.concatenate([np.round(pal * 0.5 ** c / 255 * 31).astype(int) for c in range(4)])
    cram = 0x8000 | copies[:, 2] << 10 | copies[:, 1] << 5 | copies[:, 0]
    # 16 tiles of 16 x 16, for the small quads
    tiles = tex.reshape(4, 16, 4, 16).swapaxes(1, 2).reshape(-1)

    p, n, area = tunnel()
    cl, start, links, weights = bake(p, n, area)
    share = np.round(32768 / np.bincount(cl)[cl]).astype(int)
    alb = round(ALBEDO * 32768)
    direct = np.array([np.clip(np.round(4096 * INTENSITY * lit(p, n, np.array([(s + 0.5) * LENGTH / STEPS, 0.0, 0.3]))), 0, 32767)
                       for s in range(STEPS)]).astype(int)
    want = expected(direct[TEST_STEP], cl, start, links, weights, share, alb)

    os.makedirs(out, exist_ok=True)
    arrays = [("uint32_t", "boot_link_start", start), ("uint16_t", "boot_link_cluster", links),
              ("int16_t", "boot_link_weight", weights), ("uint16_t", "boot_patch_cluster", cl),
              ("int16_t", "boot_patch_share", share), ("int16_t", "boot_patch_albedo", np.full(len(p) * 3, alb)),
              ("int16_t", "boot_direct", direct.reshape(-1)), ("uint8_t", "boot_level", levels()),
              ("uint8_t", "boot_keep", np.array(KEEP)), ("uint8_t", "boot_tex", tex.reshape(-1)),
              ("uint8_t", "boot_tiles", tiles), ("uint16_t", "boot_cram", cram)]
    defs = dict(BOOT_NU=NU, BOOT_NV=NV, BOOT_PATCHES=len(p), BOOT_CLUSTERS=cl.max() + 1, BOOT_LINKS=len(links),
                BOOT_STEPS=STEPS, BOOT_TEST_STEP=TEST_STEP, BOOT_TEST_SWEEPS=TEST_SWEEPS, BOOT_TEST_HASH=f"0x{want:08X}u")
    with open(os.path.join(out, "boot_data.h"), "w", newline="\n") as f:
        f.write("/* made by tools/boot/make_data.py */\n#ifndef BOOT_DATA_H\n#define BOOT_DATA_H\n#include <stdint.h>\n")
        f.writelines(f"#define {k} {v}\n" for k, v in defs.items())
        f.writelines(f"extern const {t} {k}[{len(v)}];\n" for t, k, v in arrays)
        f.write("#endif\n")
    with open(os.path.join(out, "boot_data.c"), "w", newline="\n") as f:
        f.write('#include "boot_data.h"\n')
        for t, k, v in arrays:
            f.write(f"const {t} {k}[{len(v)}] __attribute__((aligned(4))) = {{{','.join(map(str, v))}}};\n")
    print(f"{len(p)} patches, {cl.max() + 1} clusters, {len(links)} links, expect 0x{want:08X}, keep {KEEP}")


if __name__ == "__main__":
    main()
