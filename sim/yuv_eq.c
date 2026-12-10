/* fused ld_yuv_rows == ld_yuv_rows_ref, byte for byte */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ld_lut.h"
#include "ld_frame.h"
#include "ld_yuv.h"
#ifndef PIECE
#define PIECE 300
#endif
static int rd(void *c, uint8_t *d, int n) { return (int)fread(d, 1, (size_t)n, (FILE *)c); }
int main(int argc, char **argv)
{
    ld_lut L; uint32_t *node = malloc(LD_LUT_BYTES); uint8_t buf[65536]; char err[64];
    int w = atoi(argv[2]), h = atoi(argv[3]), fails = 0, fr, gr;
    FILE *f = fopen(argv[1], "rb");
    size_t sz = (size_t)w * h * 2; uint8_t *src = malloc(sz), *a = malloc(sz), *b = malloc(sz), *scr = malloc(ld_yuv_scratch_bytes(w));
    ld_frame F; int16_t *fm = malloc(ld_frame_bytes(w, h)); ld_grain G; int8_t *gm = malloc(LD_GRAIN_BYTES); int16_t *t = malloc(LD_GRAIN_TMP);
    ld_frame_cfg c = { 30, 1, 1, 4321, 300, 12, 6 };   /* beta 22: wider, off centre, soft */
    unsigned s = 12345;
    if (ld_cube_parse(&L, node, rd, f, buf, sizeof buf, err, sizeof err)) { printf("cube: %s\n", err); return 1; }
    fclose(f);
    for (size_t i = 0; i < sz; i++) { s = s * 1103515245u + 12345u; src[i] = (uint8_t)((i % 4 == 1 || i % 4 == 3) ? ((i / (w * 2)) * 255 / h + (s >> 28)) : (s >> 24) % 90 - 45); }
    if (argc > 4) { FILE *g = fopen(argv[4], "rb"); if (g) { size_t k = fread(src, 1, sz, g); fclose(g); (void)k; } }
    ld_frame_init(&F, fm, w, h, &c);
    ld_grain_init(&G, gm, t, 40, 1, 0x4C555444u);
    uint32_t *cache = malloc(ld_yuv_cache_bytes(12)), *cache2 = malloc(ld_yuv_cache_bytes(9)), *cache3 = malloc(ld_yuv_cache_bytes(12));
    ld_yuv_cache_clear(cache, 12); ld_yuv_cache_clear(cache2, 9); ld_yuv_cache_clear(cache3, 12);

    for (fr = 0; fr < 2; fr++) for (gr = 0; gr < 2; gr++) {
        memcpy(a, src, sz); memcpy(b, src, sz);
        for (int y = 0; y < h; y += 16) {
            int n = h - y < 16 ? h - y : 16;
            ld_yuv_rows_ref(&L, fr ? &F : 0, gr ? &G : 0, a + (size_t)y * w * 2, w * 2, y, n, w, scr);
            ld_yuv_prepare(scr);
            for (int r = 0; r < n; r++)
                for (int x = 0; x < w; x += 2 * PIECE) {
                    int pr = (w - x) / 2 < PIECE ? (w - x) / 2 : PIECE;
                    uint32_t tmp[PIECE];
                    memcpy(tmp, b + (size_t)(y + r) * w * 2 + (size_t)x * 2, (size_t)pr * 4);
                    switch ((y + r) % 6) {
                    case 0: ld_yuv_span_c(&L, fr ? &F : 0, gr ? &G : 0, tmp, x, pr, y + r, scr, 0, 0); break;
                    case 1: ld_yuv_span_c(&L, fr ? &F : 0, gr ? &G : 0, tmp, x, pr, y + r, scr, cache, 12); break;
                    case 2: ld_yuv_span2(&L, fr ? &F : 0, gr ? &G : 0, tmp, x, pr, y + r, scr, cache2, 9); break;
                    case 3: ld_yuv_span2(&L, fr ? &F : 0, gr ? &G : 0, tmp, x, pr, y + r, scr, cache2, 9); break;
                    case 4: ld_yuv_span2(&L, fr ? &F : 0, gr ? &G : 0, tmp, x, pr, y + r, scr, 0, 0); break;
                    default: ld_yuv_span2(&L, fr ? &F : 0, gr ? &G : 0, tmp, x, pr, y + r, scr, cache3, 12); break;
                    }
                    memcpy(b + (size_t)(y + r) * w * 2 + (size_t)x * 2, tmp, (size_t)pr * 4);
                }
        }
        size_t diff = 0; for (size_t i = 0; i < sz; i++) diff += a[i] != b[i];
        printf("frame %d grain %d: %zu bytes differ\n", fr, gr, diff); fails += diff != 0;
    }
    printf("%s\n", fails ? "FAIL" : "identical");
    return fails;
}
