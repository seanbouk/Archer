"""Step 1 of the geometry route: normal map -> height, by integrating its slopes (nothing invented, no scale to pick).
Usage: python relief.py <raw_dir> <name> <out_dir>     writes height.npy (in texture widths) and albedo.png"""
import os, sys
import numpy as np
from PIL import Image
N = 512
raw, name, out = sys.argv[1:4]; os.makedirs(out, exist_ok=True)
def load(k, mode="RGB"):
    im = Image.open(os.path.join(raw, name, f"{name}_{k}_1k.png"))
    a = np.asarray(im if im.mode.startswith("I") else im.convert(mode), dtype=np.float64)
    a = a / (65535 if a.max() > 255 else 255); k = a.shape[0] // N
    return a.reshape(N, k, N, k, -1).mean((1, 3)).squeeze()
n = load("nor_gl") * 2 - 1
z = np.clip(n[..., 2], 0.15, None)
p, q = -n[..., 0] / z, n[..., 1] / z          # height change per unit to the right, and per unit DOWN the image
p -= p.mean(); q -= q.mean()
f = np.fft.fftfreq(N) * 2 * np.pi; fx, fy = f[None, :], f[:, None]
sx, sy = 1j * np.sin(fx), 1j * np.sin(fy)      # central differences, so the mesh's slopes match the map's
d = np.abs(sx) ** 2 + np.abs(sy) ** 2; bad = d < 1e-9; d[bad] = 1
H = (np.conj(sx) * np.fft.fft2(p) + np.conj(sy) * np.fft.fft2(q)) / d; H[bad] = 0
h = np.real(np.fft.ifft2(H)) / N
np.save(os.path.join(out, "height.npy"), h.astype(np.float32))
Image.fromarray((load("diff") * 255 + .5).astype(np.uint8)).save(os.path.join(out, "albedo.png"))
gx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) * N / 2; gy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) * N / 2
disp = load("disp", "L")
print(f"{name}: relief {np.ptp(h) * 100:.1f}% of the texture width; slopes kept {1 - ((gx - p) ** 2 + (gy - q) ** 2).sum() / (p ** 2 + q ** 2).sum():.0%}; "
      f"correlation with the supplied height map {np.corrcoef(h.ravel(), disp.ravel())[0, 1]:.2f}; mean slope {np.degrees(np.arctan(np.hypot(gx, gy))).mean():.0f} deg")
