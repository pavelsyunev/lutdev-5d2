#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ld_lut.h"
#include "ld_frame.h"
#include "ld_yuv.h"
static int rd(void *c, uint8_t *d, int n) { return (int)fread(d, 1, (size_t)n, (FILE *)c); }
int main(int argc, char **argv)
{
    ld_lut L; static uint32_t node[LD_LUT_NODES * 2]; static uint8_t buf[65536]; char err[64];
    int w = 512, h = 256, mode = atoi(argv[3]), fg = atoi(argv[4]);
    FILE *f = fopen(argv[1], "rb");
    size_t sz = (size_t)w * h * 2; uint8_t *img = malloc(sz), *scr = malloc(ld_yuv_scratch_bytes(w));
    ld_frame F; int16_t *fm = malloc(ld_frame_bytes(w, h)); ld_grain G; int8_t *gm = malloc(LD_GRAIN_BYTES); int16_t *t = malloc(LD_GRAIN_TMP);
    ld_frame_cfg c = { 30, 1, 1, 4321, 300, 12, 6 };
    ld_cube_parse(&L, node, rd, f, buf, sizeof buf, err, sizeof err); fclose(f);
    f = fopen(argv[2], "rb"); if (fread(img, 1, sz, f) != sz) return 1; fclose(f);
    if (fg) { ld_frame_init(&F, fm, w, h, &c); ld_grain_init(&G, gm, t, 40, 1, 0x4C555444u); }
    for (int y = 0; y < h; y += 16) {
        if (mode == 0) ld_yuv_rows_ref(&L, (fg & 1) ? &F : 0, (fg & 2) ? &G : 0, img + (size_t)y * w * 2, w * 2, y, 16, w, scr);
        if (mode == 1) ld_yuv_rows(&L, (fg & 1) ? &F : 0, (fg & 2) ? &G : 0, img + (size_t)y * w * 2, w * 2, y, 16, w, scr);
        if (mode == 2 || mode >= 30) { static uint32_t *c2; int b = mode >= 30 ? mode - 20 : 0; if (b && !c2) { c2 = malloc(ld_yuv_cache_bytes(b)); ld_yuv_cache_clear(c2, b); }
            ld_yuv_prepare(scr);
            for (int r = 0; r < 16; r++) ld_yuv_span2(&L, (fg & 1) ? &F : 0, (fg & 2) ? &G : 0, (uint32_t *)(img + (size_t)(y + r) * w * 2), 0, w / 2, y + r, scr, c2, b); }
        if (mode >= 10 && mode < 30) { static uint32_t *cache; if (!cache) { cache = malloc(ld_yuv_cache_bytes(mode)); ld_yuv_cache_clear(cache, mode); }
            ld_yuv_prepare(scr);
            for (int r = 0; r < 16; r++) ld_yuv_span_c(&L, (fg & 1) ? &F : 0, (fg & 2) ? &G : 0, (uint32_t *)(img + (size_t)(y + r) * w * 2), 0, w / 2, y + r, scr, cache, mode); }
    }
    printf("%d\n", img[1000]);
    return 0;
}
