"""Test LUTs for lutdev's simulator and engine tests (.cube).

    python3 make_test_data.py <outdir>
"""
import sys, os, numpy as np

out = sys.argv[1]
os.makedirs(out, exist_ok=True)
rng = np.random.default_rng(7)

def film(rgb):
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    s = lambda t, k: 0.5 + (t - 0.5) * k / (1 + abs(k - 1) * np.abs(t - 0.5) * 2)
    lum = 0.3 * r + 0.59 * g + 0.11 * b
    out = np.stack([s(r, 1.25) + 0.04 * (1 - lum), s(g, 1.15), s(b, 1.1) + 0.06 * (1 - lum) - 0.05 * lum], -1)
    l2 = (0.3 * out[..., 0] + 0.59 * out[..., 1] + 0.11 * out[..., 2])[..., None]
    out = l2 + (out - l2) * 0.8 + np.array([0.03, 0.01, -0.03]) * l2   # mute, warm the highs
    return np.clip(out, 0, 1)

def write_cube(path, n, fn, title, sci=False, domain=True):
    i = np.linspace(0, 1, n)
    b, g, r = np.meshgrid(i, i, i, indexing="ij")
    vals = fn(np.stack([r, g, b], -1)).reshape(-1, 3)
    with open(path, "w", newline="\n") as f:
        f.write("# lutdev test LUT\n")
        if title: f.write('TITLE "%s"\n' % title)
        f.write("LUT_3D_SIZE %d\n" % n)
        if domain: f.write("DOMAIN_MIN 0.0 0.0 0.0\nDOMAIN_MAX 1.0 1.0 1.0\n")
        for v in vals:
            f.write(("%e %e %e\n" if sci else "%.6f %.6f %.6f\n") % tuple(v))
    return vals

write_cube(os.path.join(out, "WARMTEST.CUB"), 33, film, "Warm Test")
write_cube(os.path.join(out, "SMALL17.CUB"), 17, film, None, sci=True, domain=False)
write_cube(os.path.join(out, "IDENT33.CUB"), 33, lambda x: x, "Identity")
print("LUTs written")
