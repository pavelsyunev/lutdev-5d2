/* ld_tetra.h - one pixel through a LUT (shared by ld_lut.c and ld_yuv.c). GPL v2. */
#ifndef LD_TETRA_H
#define LD_TETRA_H
#include "ld_lut.h"

/*
 * Tetrahedral interpolation of one pixel. The cube's cell is split into six
 * tetrahedra by the order of the three fractions: four corners, four
 * weights summing to 256. Returns R | B << 16 and G, each lane Q8
 * (value * 256, at most 65280).
 */
static inline __attribute__((always_inline))
void ld_tetra3(const uint32_t *node, const ld_lut *L, int sg, int sb,
               unsigned r, unsigned gg, unsigned b, uint32_t *rb, uint32_t *g)
{
    const uint32_t *ix = &L->ix[0][0];          /* one base, three offsets */
    uint32_t xr = ix[r], xg = ix[256 + gg], xb = ix[512 + b];
    uint32_t fr = xr & 511, fg = xg & 511, fb = xb & 511;
    const uint32_t *c0 = node + (xr >> 9) + (xg >> 9) + (xb >> 9);
    const uint32_t *c7 = c0 + 2 + sg + sb;
    const uint32_t *cA, *cB;
    uint32_t w0, w1, w2, w3;

    if (fr >= fg) {
        if (fg >= fb)      { cA = c0 + 2;  cB = c0 + 2 + sg;  w0 = 256 - fr; w1 = fr - fg; w2 = fg - fb; w3 = fb; }
        else if (fr >= fb) { cA = c0 + 2;  cB = c0 + 2 + sb;  w0 = 256 - fr; w1 = fr - fb; w2 = fb - fg; w3 = fg; }
        else               { cA = c0 + sb; cB = c0 + 2 + sb;  w0 = 256 - fb; w1 = fb - fr; w2 = fr - fg; w3 = fg; }
    } else {
        if (fb >= fg)      { cA = c0 + sb; cB = c0 + sg + sb; w0 = 256 - fb; w1 = fb - fg; w2 = fg - fr; w3 = fr; }
        else if (fb >= fr) { cA = c0 + sg; cB = c0 + sg + sb; w0 = 256 - fg; w1 = fg - fb; w2 = fb - fr; w3 = fr; }
        else               { cA = c0 + sg; cB = c0 + 2 + sg;  w0 = 256 - fg; w1 = fg - fr; w2 = fr - fb; w3 = fb; }
    }
    *rb = c0[0] * w0 + cA[0] * w1 + cB[0] * w2 + c7[0] * w3;
    *g  = c0[1] * w0 + cA[1] * w1 + cB[1] * w2 + c7[1] * w3;
}


#endif
