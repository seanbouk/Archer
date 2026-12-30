"""Step 3: perspective-transform each rendered view back to a square texture. Nothing is evened out or boosted.
Usage: python square.py <plane_dir>     writes img/<tilt>_<dir>_<light>_{render,clay,rock,level}.png and views.json
  level = rock with only the flat wall's own dimming divided out: what gets stored if the Saturn darkens the quad itself"""
import glob, json, os, sys
from concurrent.futures import ProcessPoolExecutor
import numpy as np
from PIL import Image, ImageDraw
d = sys.argv[1] if len(sys.argv) > 1 else "."
S, SS = 128, 4
enc = lambda x: np.where(x <= .0031308, x * 12.92, 1.055 * np.clip(x, 1e-9, None) ** (1 / 2.4) - .055)     # light -> screen value
img = lambda x: Image.fromarray((np.clip(enc(x), 0, 1) * 255 + .5).astype(np.uint8))
def homography(dst):                               # unit square (x right, y down) -> picture
    A, b = [], []
    for (x, y), (u, v) in zip(((0, 0), (1, 0), (1, 1), (0, 1)), dst):
        A += [[x, y, 1, 0, 0, 0, -u * x, -u * y], [0, 0, 0, x, y, 1, -v * x, -v * y]]; b += [u, v]
    return np.append(np.linalg.solve(np.array(A, float), np.array(b, float)), 1).reshape(3, 3)
def square(a, M):
    g = (np.arange(S * SS) + .5) / (S * SS); X, Y = np.meshgrid(g, g); w = M[2, 0] * X + M[2, 1] * Y + 1
    u = (M[0, 0] * X + M[0, 1] * Y + M[0, 2]) / w - .5; v = (M[1, 0] * X + M[1, 1] * Y + M[1, 2]) / w - .5
    x, y = np.floor(u).astype(int), np.floor(v).astype(int); fx, fy = (u - x)[..., None], (v - y)[..., None]; n = a.shape[0] - 1
    p = lambda i, j: a[np.clip(y + j, 0, n), np.clip(x + i, 0, n)]
    r = (p(0, 0) * (1 - fx) + p(1, 0) * fx) * (1 - fy) + (p(0, 1) * (1 - fx) + p(1, 1) * fx) * fy
    return r.reshape(S, SS, S, SS, 3).mean((1, 3))
con = lambda x: (lambda l: float(l.std() / l.mean()))(np.clip(enc(x), 0, 1).reshape(S // 2, 2, S // 2, 2, 3).mean((1, 3)) @ [.299, .587, .114])
def view(f):
    out, keep = [], {}
    v = json.load(open(f)); b = f[:-9]; M = homography(v["corners"]); alb = square(np.load(b + "colour.npy").astype(np.float32), M)
    src = np.asarray(Image.open(os.path.join(d, "albedo.png")).convert("L").resize((S, S), Image.BOX), float)
    fit = float(np.corrcoef(src.ravel(), (enc(alb) @ [.299, .587, .114]).ravel())[0, 1])      # does it line up with the texture we started from?
    for light in ("eye", "held"):
        a = np.load(b + light + ".npy").astype(np.float32); c = square(a, M); flat = max(v["flat"][light], .02); n = os.path.join(d, "img", f"{v['tilt']}_{v['dir']}_{light}_")
        keep[f"{v['tilt']}_{v['dir']}_{light}"] = (c * alb).astype(np.float32)
        r = img(a); ImageDraw.Draw(r).polygon([tuple(p) for p in v["corners"]], outline=(255, 150, 60), width=2); r.save(n + "render.png")
        img(c).save(n + "clay.png"); img(c * alb).save(n + "rock.png"); img(c * alb / flat).save(n + "level.png")
        out.append(dict(tilt=v["tilt"], dir=v["dir"], light=light, flat=round(flat, 3), fit=round(fit, 3), clay=round(con(c / flat * .4), 3), mean=round(float(enc(c * alb).mean()), 3), rock=round(con(c * alb), 3), level=round(con(c * alb / flat), 3)))
    return out, keep
if __name__ == "__main__":
    os.makedirs(os.path.join(d, "img"), exist_ok=True)
    files = sorted(glob.glob(os.path.join(d, "views", "*_view.json")))
    with ProcessPoolExecutor(4) as ex: done = list(ex.map(view, files))
    out = [o for r in done for o in r[0]]
    np.savez_compressed(os.path.join(d, "square.npz"), **{k: x for r in done for k, x in r[1].items()})   # linear light, for pack.py
    json.dump(out, open(os.path.join(d, "views.json"), "w"))
    name = os.path.basename(os.path.dirname(os.path.abspath(d)))
    for t in sorted({o["tilt"] for o in out}):
        m = lambda l, k: np.mean([o[k] for o in out if o["tilt"] == t and o["light"] == l])
        print(f"{name:12} tilt {t:2}: contrast eye {m('eye', 'level'):.2f} held {m('held', 'level'):.2f}   brightness eye {m('eye', 'mean'):.2f} held {m('held', 'mean'):.2f}   clay alone eye {m('eye', 'clay'):.2f} held {m('held', 'clay'):.2f}   lines up {m('eye', 'fit'):.2f}")
