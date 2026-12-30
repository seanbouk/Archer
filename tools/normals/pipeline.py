"""Faux normal maps (docs/design.md section 2): PBR set -> Saturn textures, with a picture of every step.

Usage: python tools/normals/pipeline.py <raw_dir> <out_dir>
  raw_dir  <name>/<name>_{diff,nor_gl,disp,rough}_1k.png (Poly Haven, CC0)
  out_dir  gets, per material, 01_..09_ step pictures and saturn/*.bin (the bytes the console would load),
           plus ram.md, data.js and index.html (the spinning demo; just open it).

The two methods it builds:
  versions  the texture lit from N directions, one stored texture each, all sharing one palette
  palette   one texture whose texels say which way they face; the CPU re-lights its palette instead
"""
import base64, json, math, os, shutil, sys
from concurrent.futures import ProcessPoolExecutor
import numpy as np
from PIL import Image, ImageDraw

WORK = 256                       # everything is lit at this size, then boxed down
LUMA = np.array([0.299, 0.587, 0.114])

# ---- the knobs ----
RECIPE = dict(
    mean=0.42,                   # mean brightness of every finished version (room above it for highlights)
    albedo_contrast=0.45,        # how much of the photo's own light and dark to keep (1 = all)
    big=1.0, mid=0.6, fine=0.12, # how much of each size of bump to keep (lumps, stones, cracks)
    relief=1.0,                  # overall bump height; slopes are scaled to a mean tilt of `tilt` degrees x this
    tilt=17.0,
    ambient=0.30,                # light that reaches everywhere (x AO), so shadows aren't pure black
    shadows=True,
)
MATERIALS = {                    # per-material changes to the recipe; sat tames colour, the flame tints it later
    "cliff_side": dict(sat=0.45),
    "rock_ground": dict(sat=0.6),
    "dark_rock": dict(sat=0.8),
}
# stored-version sets to compare: tilts off the normal, directions around, texture size, colours
SETS = {
    "first try": dict(old=True, tilts=(35, 65), around=8, size=64, colours=64),
    "17 versions": dict(tilts=(45, 72), around=8, size=64, colours=64),
    "33 versions": dict(tilts=(45, 72), around=16, size=64, colours=64),
    "17 versions, 16 colours": dict(tilts=(45, 72), around=8, size=64, colours=16),
    "25 versions, 16 colours": dict(tilts=(38, 58, 76), around=8, size=64, colours=16),
    "17 versions, 32x32": dict(tilts=(45, 72), around=8, size=32, colours=64),
}
NORMALS, SHADES = 16, 4          # palette method: 16 x 4 = 64 colours


# ---- helpers ----
def load(path, mode):
    im = Image.open(path)
    if im.mode.startswith("I"):  # 16-bit greyscale
        a = np.asarray(im, dtype=np.float64)
        a = a / (65535.0 if a.max() > 255 else 255.0)
    else:
        a = np.asarray(im.convert(mode), dtype=np.float64) / 255.0
    k = a.shape[0] // WORK
    a = a[: WORK * k, : WORK * k]
    return a.reshape(WORK, k, WORK, k, -1).mean(axis=(1, 3)).squeeze()

def blur(a, sigma):              # wraps round, so the texture still tiles
    f = np.fft.fftfreq(WORK)
    g = np.exp(-2 * (np.pi * sigma) ** 2 * (f[:, None] ** 2 + f[None, :] ** 2))
    return np.real(np.fft.ifft2(np.fft.fft2(a) * g))

def box(a, size):
    k = WORK // size
    return a.reshape(size, k, size, k, -1).mean(axis=(1, 3)).squeeze()

def unit(v):
    return v / (np.linalg.norm(v, axis=-1, keepdims=True) + 1e-9)

def shift(a, dx, dy):            # sample a at (x + dx, y + dy), bilinear, wrapping
    x0, y0 = math.floor(dx), math.floor(dy); fx, fy = dx - x0, dy - y0
    r = lambda i, j: np.roll(a, (-(y0 + j), -(x0 + i)), axis=(0, 1))
    return (r(0, 0) * (1 - fx) + r(1, 0) * fx) * (1 - fy) + (r(0, 1) * (1 - fx) + r(1, 1) * fx) * fy

def dirs(tilts, around):         # x = right in the texture, y = up in the texture, z = out of it
    out = [(0.0, 0.0, 1.0)]
    for t in tilts:
        for k in range(around):
            a = 2 * math.pi * k / around
            out.append((math.sin(math.radians(t)) * math.cos(a), math.sin(math.radians(t)) * math.sin(a), math.cos(math.radians(t))))
    return np.array(out)

def rgb8(a):
    a = np.asarray(a, dtype=np.float64)
    if a.ndim == 2: a = np.repeat(a[..., None], 3, axis=2)
    return Image.fromarray((np.clip(a, 0, 1) * 255 + 0.5).astype(np.uint8))

def sheet(path, tiles, cols=4, px=256):
    """tiles: (label, float array). A labelled contact sheet; small textures are blown up with hard pixels."""
    rows = (len(tiles) + cols - 1) // cols
    im = Image.new("RGB", (cols * (px + 8) + 8, rows * (px + 24) + 8), (24, 22, 20)); d = ImageDraw.Draw(im)
    for i, (label, a) in enumerate(tiles):
        if a is None: continue       # a gap, to line rows up
        x, y = 8 + i % cols * (px + 8), 8 + i // cols * (px + 24)
        im.paste(rgb8(a).resize((px, px), Image.NEAREST), (x, y)); d.text((x + 2, y + px + 2), label, fill=(230, 220, 205))
    im.save(path)

def gap(tiles, cols):            # head-on gets a row to itself
    return tiles[:1] + [("", None)] * (cols - 1) + tiles[1:]

def stretch(a):
    lo, hi = np.percentile(a, [1, 99]); return np.clip((a - lo) / (hi - lo + 1e-9), 0, 1)

def contrast(a):
    l = a @ LUMA if a.ndim == 3 else a
    return l.std() / l.mean()

def pal555(p):                   # float RGB -> Saturn 15-bit, big-endian
    q = np.clip(np.round(p * 31), 0, 31).astype(np.uint16)
    return (0x8000 | q[:, 2] << 10 | q[:, 1] << 5 | q[:, 0]).astype(">u2").tobytes()

def quantise(images, colours):   # one palette for all versions; no dithering
    strip = rgb8(np.concatenate(images, axis=0))
    q = strip.quantize(colors=colours - 1, method=Image.Quantize.MEDIANCUT, kmeans=4, dither=Image.Dither.NONE)
    p = np.array(q.getpalette()[: (colours - 1) * 3], dtype=np.float64)
    p = np.concatenate([p, np.zeros((colours - 1) * 3 - len(p))]).reshape(-1, 3) / 255
    # texel 0 is transparent on the VDP1, so colours start at 1
    return np.asarray(q, dtype=np.uint8) + 1, np.concatenate([np.zeros((1, 3)), p])

def b64(a): return base64.b64encode(np.ascontiguousarray(a).tobytes()).decode()


# ---- the steps ----
def cast_shadow(h, L):
    """1 = lit, 0 = shadowed: walk from every texel towards the light over the height field (in texels)."""
    side = math.hypot(L[0], L[1])
    if side < 1e-3: return np.ones_like(h)
    ux, uy, rise = L[0] / side, -L[1] / side, L[2] / side     # image rows run down
    over = np.zeros_like(h); reach = (h.max() - h.min()) / max(rise, 1e-3); s = 1.0
    while s < min(reach, WORK / 2):
        over = np.maximum(over, (shift(h, ux * s, uy * s) - h - rise * s) / (0.6 + 0.08 * s))   # softer further off
        s *= 1.12
        s = max(s, 1.0)
    return 1 - np.clip(over, 0, 1)

def ambient_occlusion(h):
    open_ = np.zeros_like(h)
    for k in range(12):
        a = 2 * math.pi * k / 12; hor = np.zeros_like(h)
        for s in (1.5, 3, 5, 8, 13, 21, 34):
            hor = np.maximum(hor, (shift(h, math.cos(a) * s, math.sin(a) * s) - h) / s)
        open_ += 1 - hor / np.sqrt(1 + hor * hor)
    return open_ / 12

def finish(img, mean):
    """Same mean for every version, and a soft shoulder instead of clipped highlights."""
    for _ in range(4):
        img = img * (mean / (img @ LUMA).mean())
        l = (img @ LUMA)[..., None]
        k = np.where(l > 0.6, (0.6 + 0.4 * np.tanh((l - 0.6) / 0.4)) / np.maximum(l, 1e-6), 1.0)
        img = img * k
    return np.clip(img, 0, 1)

def build(raw, out, name):
    r = {**RECIPE, **MATERIALS[name]}
    d = os.path.join(out, name); os.makedirs(os.path.join(d, "saturn"), exist_ok=True)
    src = lambda k, m: load(os.path.join(raw, name, f"{name}_{k}_1k.png"), m)
    steps, notes = [], {}
    def step(file, title, note, tiles, cols=4, px=256):
        sheet(os.path.join(d, file), tiles, cols, px); steps.append(dict(file=f"{name}/{file}", title=title, note=note))

    # 1 source
    diff, nor, disp, rough = src("diff", "RGB"), src("nor_gl", "RGB"), src("disp", "L"), src("rough", "L")
    step("01_source.png", "1. Source PBR maps", "As downloaded, shrunk to 256×256. The normal map is only here for comparison: the relief is rebuilt from the height.",
         [("colour", diff), ("normal", nor), (f"height (range {disp.min():.2f}-{disp.max():.2f}, stretched)", stretch(disp)), ("roughness (unused so far)", rough)])

    # 2 colour with its own light and shade taken out
    l = diff @ LUMA
    even = diff / (blur(l, 24)[..., None] / l.mean())
    l2 = even @ LUMA
    flat = np.clip(l2.mean() + (l2 - l2.mean()) * r["albedo_contrast"], 0.02, None)
    alb = (even / l2[..., None]); alb = (1 + (alb - 1) * r["sat"]) * flat[..., None]
    alb *= r["mean"] / (alb @ LUMA).mean()
    step("02_colour.png", "2. Flattened colour", f"Slow light/dark drift removed, contrast cut to {r['albedo_contrast']:.0%}, so the photo's own shading doesn't fight ours.",
         [(f"before (contrast {contrast(diff):.2f})", diff), (f"after (contrast {contrast(alb):.2f})", alb)])

    # 3 bumps by size, re-weighted
    h = disp - disp.mean()
    b1, b2, b3 = blur(h, 1.5), blur(h, 5), blur(h, 40)
    fine, mid, big = h - b1, b1 - b2, b2 - b3
    # even out how steep each band is before weighting, so the weights mean the same for every material
    slope = lambda a: np.sqrt(np.mean((np.roll(a, -1, 1) - a) ** 2 + (np.roll(a, -1, 0) - a) ** 2)) + 1e-9
    H = r["big"] * big / slope(big) + r["mid"] * mid / slope(mid) + r["fine"] * fine / slope(fine)
    def normals(a):
        gx = (np.roll(a, -1, 1) - np.roll(a, 1, 1)) / 2; gy = (np.roll(a, -1, 0) - np.roll(a, 1, 0)) / 2
        return unit(np.stack([-gx, gy, np.ones_like(a)], axis=-1))
    tilt_of = lambda n: np.degrees(np.arccos(np.clip(n[..., 2], -1, 1))).mean()
    lo, hi = 0.0, 50.0           # scale the height until the mean slope is what the recipe asks for
    for _ in range(40):
        k = (lo + hi) / 2
        if tilt_of(normals(H * k)) < r["tilt"] * r["relief"]: lo = k
        else: hi = k
    H = H * k; N = normals(H)
    step("03_relief.png", "3. Relief, by size of bump", "The height map split into three sizes and put back together with more lumps and fewer cracks.",
         [(f"lumps x{r['big']}", stretch(big)), (f"stones x{r['mid']}", stretch(mid)), (f"cracks x{r['fine']}", stretch(fine)), ("combined height", stretch(H))])

    # 4 normals and AO
    ao = ambient_occlusion(H); ao /= ao.mean()
    src_n = unit(nor * 2 - 1)
    step("04_normals_ao.png", "4. New normals and AO", "Made from the combined height, so the bumps, the shadows and the AO all agree.",
         [(f"source normals (mean tilt {tilt_of(src_n):.0f} deg)", nor), (f"new normals (mean tilt {tilt_of(N):.0f} deg)", N / 2 + 0.5), ("ambient occlusion", stretch(ao))])

    # 5-6 light it
    def shade(L, parts=False):
        s = np.clip(N @ np.array(L), 0, None); sh = cast_shadow(H, L) if r["shadows"] else 1.0
        lit = s * sh / (s.mean() + 1e-6) * (1 - r["ambient"]) + r["ambient"] * ao
        return (s, sh, lit) if parts else lit
    relight = lambda L: finish(alb * shade(L)[..., None], r["mean"])
    def first_try(L):            # the simulator's original recipe, for comparison
        a = l[..., None] + (diff - l[..., None]) * r["sat"]; a = a * (r["mean"] / l.mean())
        s = np.clip(src_n @ np.array(L), 0, None); return np.clip(a * (s / s.mean())[..., None], 0, 1)
    ex = dirs((45, 72), 8); tiles = []
    for i, lab in ((0, "head-on"), (3, "45 deg, from upper left"), (9, "72 deg, from the right"), (11, "72 deg, from above")):
        s, sh, lit = shade(ex[i], True); tiles += [(f"{lab}: slope only", s / max(s.max(), 1e-6)), ("cast shadows", np.ones((WORK, WORK)) * sh), ("light = slope x shadow + ambient", lit / 2.2), ("on the colour", relight(ex[i]))]
    step("05_lighting.png", "5. Lighting it", "Four sample directions, from slope to finished picture. Every version is brought to the same mean brightness.", tiles)

    # 6-7 versions, shrunk and quantised
    data = dict(name=name, sets={}, steps=steps); ram = []
    rng = np.random.default_rng(1); a = rng.uniform(0, 2 * np.pi, 24); t = np.radians(rng.uniform(0, 80, 24))
    probe = np.stack([np.sin(t) * np.cos(a), np.sin(t) * np.sin(a), np.cos(t)], axis=1)
    truth = {n: [box(relight(L), n) for L in probe] for n in (64, 32)}
    base = box(alb, 64) @ LUMA
    def error(pick, size):       # what's left unexplained of the light/dark pattern, over random light directions
        e = v = 0.0
        for i, L in enumerate(probe):
            want = truth[64][i] @ LUMA; got = pick(L)
            if size != 64: got = got.repeat(64 // size, 0).repeat(64 // size, 1)
            e += ((got @ LUMA - want) ** 2).mean(); v += ((want - base) ** 2).mean()
        return math.sqrt(e / v)
    slug = lambda s: s.replace(",", "").replace(" ", "_")
    for sname, c in SETS.items():
        D = dirs(c["tilts"], c["around"]); f = first_try if c.get("old") else relight
        full = [box(f(L), c["size"]) for L in D]
        idx, pal = quantise(full, c["colours"]); imgs = pal[idx].reshape(len(D), c["size"], c["size"], 3)
        tex = idx if c["colours"] > 16 else (idx[:, 0::2] << 4 | idx[:, 1::2])
        fn = os.path.join(d, "saturn", slug(sname))
        open(fn + ".tex.bin", "wb").write(tex.astype(np.uint8).tobytes()); open(fn + ".pal.bin", "wb").write(pal555(pal))
        labels = ["head-on"] + [f"{t}/{360 * k // c['around']}" for t in c["tilts"] for k in range(c["around"])]
        step(f"0{6 if c.get('old') else 7}_{slug(sname)}.png", ("6. " if c.get("old") else "7. ") + f"Stored versions: {sname}",
             ("The recipe that looked bad in the simulator. " if c.get("old") else "") + f"Final {c['size']}×{c['size']} textures sharing {c['colours']} colours. Labels: degrees off head-on / direction (0 = lit from the right, 90 = from above); c = contrast.",
             gap([(f"{lab}  c {contrast(im):.2f}", im) for lab, im in zip(labels, imgs)], c["around"]), cols=c["around"], px=128)
        shade_part = lambda L: imgs[int(np.argmax(D @ L))]
        data["sets"][sname] = dict(kind="versions", dirs=D.round(5).tolist(), size=c["size"], colours=c["colours"], idx=b64(idx.astype(np.uint8)), pal=(pal * 255).round().astype(int).ravel().tolist())
        ram.append(dict(set=sname, vram=os.path.getsize(fn + ".tex.bin"), cram=os.path.getsize(fn + ".pal.bin") // 2, err=None if c.get("old") else error(shade_part, c["size"])))

    # 8 palette normal map: which way each texel faces x how bright it is
    n64 = box(N, 64); n64u = unit(n64).reshape(-1, 3); c64 = box(alb * ao[..., None], 64).reshape(-1, 3); l64 = c64 @ LUMA
    cen = n64u[[int(np.argmax(n64u[:, 2]))]]
    for _ in range(NORMALS - 1):
        cen = np.concatenate([cen, n64u[[int(np.argmin((n64u @ cen.T).max(axis=1)))]]])
    for _ in range(30):
        g = np.argmax(n64u @ cen.T, axis=1)
        cen = np.array([unit(n64u[g == i].sum(axis=0)) if (g == i).any() else cen[i] for i in range(NORMALS)])
    g = np.argmax(n64u @ cen.T, axis=1)
    cuts = np.quantile(l64, np.arange(1, SHADES) / SHADES); sh = np.digitize(l64, cuts)
    cols = np.array([c64[sh == i].mean(axis=0) for i in range(SHADES)])
    # texel value 0 is transparent: give up the rarest colour and use 1..63
    val = g * SHADES + sh; count = np.bincount(val, minlength=64); rare = int(np.argmin(count)); r_g, r_s = divmod(rare, SHADES)
    if count[rare]:
        val[val == rare] = r_g * SHADES + (r_s + 1 if r_s + 1 < SHADES else r_s - 1)
    val = np.where(val == 0, rare, val) if rare else val      # colour 0's texels move into the freed slot
    ent_n = np.repeat(np.arange(NORMALS), SHADES); ent_s = np.tile(np.arange(SHADES), NORMALS)
    if rare: ent_n[rare], ent_s[rare] = 0, 0
    count = np.bincount(val, minlength=64); assert count[0] == 0
    def palette(L):
        s = np.clip(cen[ent_n] @ np.array(L), 0, None); s = s / ((s * count).sum() / count.sum() + 1e-6)
        p = cols[ent_s] * (s * (1 - r["ambient"]) + r["ambient"])[:, None]
        for _ in range(2):
            p = p * (r["mean"] / ((p @ LUMA * count).sum() / count.sum())); p = np.minimum(p, 1)
        return p
    fn = os.path.join(d, "saturn", "palette_method")
    open(fn + ".tex.bin", "wb").write(val.astype(np.uint8).tobytes())
    tab = np.round(cen * 32767).astype(">i2").tobytes() + pal555(cols) + bytes(np.stack([ent_n, ent_s], 1).astype(np.uint8)) + count.astype(">u2").tobytes()
    open(fn + ".table.bin", "wb").write(tab)
    hue = cen[g].reshape(64, 64, 3) / 2 + 0.5
    step("08_palette_method.png", "8. Palette normal map: the one texture", f"Each texel is one of {NORMALS} facings and {SHADES} shades. This is the only texture stored.",
         [("normals at 64x64", n64 / 2 + 0.5), (f"snapped to {NORMALS} facings", hue), (f"{SHADES} shades of colour", cols[sh].reshape(64, 64, 3)), ("texel values (as grey)", val.reshape(64, 64) / 63)])
    P = dirs((45, 72), 8)
    step("09_palette_lit.png", "9. Palette normal map: lit by changing the palette", "The same texture with 17 different palettes, at the same directions as step 7. No cast shadows, only AO.",
         gap([(f"direction {i}  c {contrast(palette(L)[val].reshape(64, 64, 3)):.2f}", palette(L)[val].reshape(64, 64, 3)) for i, L in enumerate(P)], 8), cols=8, px=128)
    data["sets"]["palette"] = dict(kind="palette", size=64, colours=64, idx=b64(val.astype(np.uint8)), normals=cen.round(5).tolist(), cols=cols.round(5).tolist(), entN=ent_n.tolist(), entS=ent_s.tolist(), count=count.tolist())
    ram.append(dict(set="palette", vram=4096, cram=64, wram=len(tab), err=error(lambda L: palette(L)[val].reshape(64, 64, 3), 64)))
    # the target: exact normal and colour per texel, lit live in the page (AO but no cast shadows)
    data["sets"]["per-pixel"] = dict(kind="pixel", size=64, colours=0, nrm=b64(np.clip(np.round(n64u * 127), -127, 127).astype(np.int8)), alb=b64(np.clip(c64 * 255, 0, 255).round().astype(np.uint8)))
    data["mean"], data["ambient"], data["ram"] = r["mean"], r["ambient"], ram
    return data


def main():
    raw, out = sys.argv[1], sys.argv[2]; os.makedirs(out, exist_ok=True)
    with ProcessPoolExecutor(min(len(MATERIALS), 4)) as ex:   # one process per rock
        mats = list(ex.map(build, [raw] * len(MATERIALS), [out] * len(MATERIALS), MATERIALS))
    with open(os.path.join(out, "data.js"), "w") as f: f.write("const DATA = " + json.dumps(mats) + ";\n")
    shutil.copy(os.path.join(os.path.dirname(os.path.abspath(__file__)), "demo.html"), os.path.join(out, "index.html"))
    n = len(mats); lines = ["| Method | VDP1 VRAM per material | CRAM colours per material | Error against exact relighting |", "|---|---|---|---|"]
    for i, r in enumerate(mats[0]["ram"]):
        e = [m["ram"][i]["err"] for m in mats]
        cram = f"{r['cram']} per light direction in use" if r["set"] == "palette" else str(r["cram"])
        lines.append(f"| {r['set']} | {r['vram'] / 1024:.1f} KB | {cram} | {'-' if e[0] is None else ' / '.join(f'{x:.0%}' for x in e)} |")
    text = f"Sizes are the files in */saturn/. Errors are per material: {', '.join(m['name'] for m in mats)}.\n\n" + "\n".join(lines) + "\n"
    open(os.path.join(out, "ram.md"), "w", encoding="utf-8").write(text); print(text)

if __name__ == "__main__":
    main()
