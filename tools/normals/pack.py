"""Step 4: squared-up views -> Saturn textures, for the spinning demo.
Usage: python pack.py <out_dir>     reads <rock>/plane/square.npz, writes <rock>/saturn/views_*.bin, 10_*.png and views.js"""
import glob, json, math, os, shutil, sys
import numpy as np
from PIL import Image, ImageDraw
from pipeline import LUMA, b64, contrast, gap, pal555, quantise, sheet
from square import enc
CAP = 0.35            # never boost a view by more than 1/CAP; darker than that stays dark in the texture itself
MEAN = 0.42           # each rock gets ONE exposure, so that it's this bright square on; the same gain for all its views
SETS = {"41 views, 64 colours": ((15, 30, 45, 60, 75), 64), "41 views, 16 colours": ((15, 30, 45, 60, 75), 16),
        "25 views, 16 colours": ((30, 55, 75), 16), "17 views, 16 colours": ((40, 70), 16)}
RING = {0: (255, 255, 255), 15: (90, 170, 255), 30: (80, 230, 120), 45: (255, 230, 60), 60: (255, 140, 40), 75: (255, 60, 60)}
def mark(tex, t, k):
    """The real texture, greyed, stamped with the view it was made from: O = square on, one chevron per 15 degrees of tilt,
    pointing to where the camera stood."""
    q = 4; m = Image.new("L", (64 * q, 64 * q)); d = ImageDraw.Draw(m)
    if t == 0: d.ellipse([18 * q, 18 * q, 46 * q, 46 * q], outline=255, width=6 * q)
    else:
        a = math.radians(k); fx, fy = math.cos(a), -math.sin(a); n = round(t / 15); at = lambda f, s: ((32 + fx * f - fy * s) * q, (32 + fy * f + fx * s) * q)
        for i in range(n):
            f = (i - (n - 1) / 2) * 10; d.line([at(f - 5, -12), at(f + 5, 0), at(f - 5, 12)], fill=255, width=4 * q, joint="curve")
    w = np.asarray(m.resize((64, 64), Image.BOX), float)[..., None] / 255
    return (tex @ LUMA)[..., None] * .6 * (1 - w) + np.array(RING[t]) / 255 * w

def fixed(images):    # a set palette, so no mark can lose its colour: blank, 57 greys, the 6 mark colours
    pal = np.concatenate([np.zeros((1, 3)), np.repeat(np.linspace(0, .7, 57)[:, None], 3, 1), np.array(list(RING.values())) / 255])
    x = np.concatenate(images).reshape(-1, 3); return (((x[:, None] - pal[None, 1:]) ** 2).sum(-1).argmin(1) + 1).reshape(-1, 64), pal

def main():
    out = sys.argv[1]; result = {}
    for f in sorted(glob.glob(os.path.join(out, "*", "plane", "square.npz"))):
        d = os.path.dirname(os.path.dirname(f)); name = os.path.basename(d); sq = np.load(f)
        flat = {(v["tilt"], v["dir"], v["light"]): v["flat"] for v in json.load(open(os.path.join(d, "plane", "views.json")))}
        have = sorted({t for t, _, _ in flat}); lo, hi = 0.0, 100.0; head = sq["0_0_held"]
        for _ in range(40):
            g = (lo + hi) / 2
            if (np.clip(enc(head * g), 0, 1) @ LUMA).mean() < MEAN: lo = g
            else: hi = g
        r = dict(sets={}, ram=[], steps=[])
        for s, (tilts, colours) in SETS.items():
            tilts = [min(have, key=lambda h: (abs(h - t), -h)) for t in tilts]; keys = [(0, 0)] + [(t, k * 45) for t in tilts for k in range(8)]
            dirs = [[math.sin(math.radians(t)) * math.cos(math.radians(k)), math.sin(math.radians(t)) * math.sin(math.radians(k)), math.cos(math.radians(t))] for t, k in keys]
            lights = {}
            for light in ("held", "eye"):
                tex = [np.clip(enc(sq[f"{t}_{k}_{light}"].reshape(64, 2, 64, 2, 3).mean((1, 3)) * g / max(flat[t, k, light], CAP)), 0, 1) for t, k in keys]
                idx, pal = quantise(tex, colours); lights[light] = dict(idx=b64(idx.astype(np.uint8)), pal=(pal * 255).round().astype(int).ravel().tolist())
                fn = os.path.join(d, "saturn", f"views_{len(keys)}_{colours}_{light}")
                open(fn + ".tex.bin", "wb").write((idx if colours > 16 else idx[:, 0::2] << 4 | idx[:, 1::2]).astype(np.uint8).tobytes()); open(fn + ".pal.bin", "wb").write(pal555(pal))
                if light == "held":
                    di, dp = fixed([mark(x, t, k) for x, (t, k) in zip(tex, keys)]); debug = dict(idx=b64(di.astype(np.uint8)), pal=(dp * 255).round().astype(int).ravel().tolist())
                    ims = pal[idx].reshape(-1, 64, 64, 3); png = f"10_views_{len(keys)}_{colours}.png"
                    sheet(os.path.join(d, png), gap([(f"{t}/{k}  c {contrast(i):.2f}", i) for (t, k), i in zip(keys, ims)], 8), 8, 128)
                    c = [contrast(i) for i in ims]; print(f"{name:12} {s:22} {os.path.getsize(fn + '.tex.bin') / 1024:5.0f} KB  contrast {min(c):.2f} to {max(c):.2f}")
                    r["steps"].append(dict(file=f"{name}/{png}", title=f"Squared-up views as stored: {s}", note=f"One exposure for the whole rock (x{g:.1f}); boost capped at x{1 / CAP:.1f}. Labels: tilt / where you stand (0 = to the right, 90 = above). Arrow held to the right."))
            r["sets"][s] = dict(kind="views", dirs=dirs, size=64, colours=colours, cap=CAP, lights=lights, debug=debug)
            r["ram"].append(dict(set=s, vram=os.path.getsize(fn + ".tex.bin"), cram=os.path.getsize(fn + ".pal.bin") // 2, err=None))
        result[name] = r
    open(os.path.join(out, "views.js"), "w").write("const VIEWS=" + json.dumps(result) + ";")
    shutil.copy(os.path.join(os.path.dirname(os.path.abspath(__file__)), "demo.html"), os.path.join(out, "index.html"))
if __name__ == "__main__": main()
