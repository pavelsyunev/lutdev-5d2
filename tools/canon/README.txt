How luts/PORTRA4S.CUB (Portra 400 S) was made. Research scripts: paths are the ones used here (/tmp/...).

1. dec.py      decode RAW+JPEG L pairs (IMG_9939-9944, 5D2, Standard, LUT off) with rawpy to linear sRGB
2. pair.py     align each pair, keep 8x8 blocks that are flat and unclipped
3. fit.py, fit2.py   fit JPEG -> scene light: a shared 1D curve (41 knots) and a 3x3 matrix,
               per-photo exposure/WB gains; result canon_inv.npy (Canon white = 3.14 stops over grey)
4. bake_spk.py spektrafilm: Kodak Portra 400 + Portra Endura, sRGB in/out, 33^3, s3.14.toml
5. compose.py  LUT(jpeg) = spektra(encode(Canon^-1(jpeg)))  ("Portra 400 S2")
6. blend.py    move toward the input in Oklab: lightness 0.5, colour 0.7 -> Portra 400 S
