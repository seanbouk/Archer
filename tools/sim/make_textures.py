"""Build the darkening simulator's textures from PBR sets.

For each material, pre-light the texture from 17 directions in its own frame
(head-on, then 8 directions at 35 deg and 8 at 65 deg off the normal), straight
from the PBR maps. Normalise each version to the same mean brightness (the
radiance sets the level; versions only move light around inside the texture).
All versions share one 64-colour palette, as they would in CRAM.

Usage: python tools/sim/make_textures.py <raw_dir> <out_json>
  raw_dir holds <name>/<name>_diff_1k.png and <name>_nor_gl_1k.png (Poly Haven, CC0).
"""
import base64, json, math, os, sys
import numpy as np
from PIL import Image

SIZE = 64          # texture size on the Saturn
WORK = 256         # light at this size, then box down to SIZE
COLOURS = 64
MATERIALS = [("cliff_side", 0.50, 0.45), ("rock_ground", 0.50, 0.6), ("dark_rock", 0.55, 0.8)]  # name, mean luminance, saturation (the flame tints them warm)


def light_dirs():
    out = [(0.0, 0.0, 1.0)]
    for tilt in (35, 65):
        t = math.radians(tilt)
        for k in range(8):
            a = k * math.pi / 4
            out.append((math.sin(t) * math.cos(a), math.sin(t) * math.sin(a), math.cos(t)))
    return out


def load(path, mode):
    return np.asarray(Image.open(path).convert(mode).resize((WORK, WORK), Image.LANCZOS), dtype=np.float32) / 255.0


def build(raw, name, target, sat):
    alb = load(os.path.join(raw, name, f"{name}_diff_1k.png"), "RGB")
    nor = load(os.path.join(raw, name, f"{name}_nor_gl_1k.png"), "RGB") * 2.0 - 1.0
    nor /= np.linalg.norm(nor, axis=2, keepdims=True) + 1e-6
    # OpenGL normal maps: +y is up in the image. Image rows run downwards, which the sim matches.
    lum = alb @ np.array([0.299, 0.587, 0.114], np.float32)
    alb = lum[..., None] + (alb - lum[..., None]) * sat
    alb = alb * (target / lum.mean())
    versions = []
    for L in light_dirs():
        s = np.clip(nor @ np.array(L, np.float32), 0.0, None)
        s /= s.mean() + 1e-6
        img = np.clip(alb * s[..., None], 0.0, 1.0)
        img = img.reshape(SIZE, WORK // SIZE, SIZE, WORK // SIZE, 3).mean(axis=(1, 3))
        versions.append(img)
    strip = Image.fromarray((np.concatenate(versions, axis=0) * 255 + 0.5).astype(np.uint8))
    q = strip.quantize(colors=COLOURS, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.FLOYDSTEINBERG)
    pal = q.getpalette()[: COLOURS * 3]
    idx = np.asarray(q, dtype=np.uint8).tobytes()
    return {"name": name, "pal": pal, "idx": base64.b64encode(idx).decode()}


def main():
    raw, out = sys.argv[1], sys.argv[2]
    data = {"size": SIZE, "versions": 17, "dirs": light_dirs(),
            "materials": [build(raw, *m) for m in MATERIALS]}
    with open(out, "w") as f:
        json.dump(data, f)
    print(out, os.path.getsize(out), "bytes")


if __name__ == "__main__":
    main()
