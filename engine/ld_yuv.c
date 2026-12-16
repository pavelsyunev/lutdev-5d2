/*
 * ld_yuv.c - the LUT, frame and grain over the camera's 4:2:2 picture, in
 * place. See ld_yuv.h. GPL v2.
 */
#include "ld_yuv.h"
#include "ld_tetra.h"

size_t ld_yuv_scratch_bytes(int w)
{
    return 1024 + (size_t)w * 2 + (size_t)w * 3 + 16;
}

/* v1 (spy 4-7), kept for the tests: -DLD_YUV_V1 */
#if defined(LD_YUV_REF) || defined(LD_YUV_V1)
/* the encoder's grain on luma (jpeg_enc.c, grain_y), y is Y - 128 */
static inline int yuv_grain(int y, int g, const int32_t *amp)
{
    y += (g * amp[y + 128] + 128) >> 8;
    if ((unsigned)(y + 128) > 255u) y = y < -128 ? -128 : 127;
    return y;
}

#endif

#ifdef LD_YUV_REF
/* the first version, kept for the test: planes, ld_apply_ycc, ld_frame_rows */
void ld_yuv_rows_ref(const ld_lut *L, const ld_frame *F, const ld_grain *G,
                     uint8_t *rows, int pitch, int y0, int n, int w, uint8_t *scratch)
{
    uint8_t *clb = scratch, *cl = scratch + 384;
    uint8_t *yb = scratch + 1024, *cb = yb + w, *cr = cb + w / 2, *out = yb + w * 2;
    int v, r, i, half = w / 2;

    /* the decoder's clamp table: cl[v] for v -384..639 */
    for (v = 0; v < 1024; v++) clb[v] = (uint8_t)(v < 384 ? 0 : v > 384 + 255 ? 255 : v - 384);

    for (r = 0; r < n; r++) {
        uint8_t *p = rows + (size_t)r * (size_t)pitch;
        int y = y0 + r;

        /* U Y0 V Y1, chroma signed -> planes, chroma + 128 */
        for (i = 0; i < half; i++) {
            const uint8_t *q = p + 4 * i;
            cb[i] = (uint8_t)(q[0] ^ 0x80);
            yb[2 * i] = q[1];
            cr[i] = (uint8_t)(q[2] ^ 0x80);
            yb[2 * i + 1] = q[3];
        }

        /* Y Cb Cr -> RGB -> LUT -> Y Cb Cr, as the background develop */
        ld_apply_ycc(L, yb, cb, cr, out, w, cl);
        if (F) ld_frame_rows(F, out, y, 1, w, 1);

        /* back: the encoder's grain on Y, chroma the rounded mean of the pair */
        if (G) {
            const int8_t *ga = G->a + (y % LD_GA) * (LD_GA + 16);
            const int8_t *gb = G->b + (y % LD_GB) * (LD_GB + 16);
            int xa = 0, xb = 0;
            for (i = 0; i < half; i++) {
                const uint8_t *o = out + 6 * i;
                uint8_t *q = p + 4 * i;
                int Y0 = yuv_grain((int)o[0] - 128, ga[xa] + gb[xb], G->amp);
                int Y1;
                if (++xa == LD_GA) xa = 0;
                if (++xb == LD_GB) xb = 0;
                Y1 = yuv_grain((int)o[3] - 128, ga[xa] + gb[xb], G->amp);
                if (++xa == LD_GA) xa = 0;
                if (++xb == LD_GB) xb = 0;
                q[0] = (uint8_t)((((int)o[1] + o[4] + 1) >> 1) ^ 0x80);
                q[1] = (uint8_t)(Y0 + 128);
                q[2] = (uint8_t)((((int)o[2] + o[5] + 1) >> 1) ^ 0x80);
                q[3] = (uint8_t)(Y1 + 128);
            }
        } else {
            for (i = 0; i < half; i++) {
                const uint8_t *o = out + 6 * i;
                uint8_t *q = p + 4 * i;
                q[0] = (uint8_t)((((int)o[1] + o[4] + 1) >> 1) ^ 0x80);
                q[1] = o[0];
                q[2] = (uint8_t)((((int)o[2] + o[5] + 1) >> 1) ^ 0x80);
                q[3] = o[3];
            }
        }
    }
}
#endif

#if defined(LD_YUV_REF) || defined(LD_YUV_V1)
/* the frame on one output pixel o (Y | Cb << 8 | Cr << 16), as fr_span */
static inline uint32_t yuv_frame(const ld_frame *F, uint32_t o, int x, int y)
{
    int g = ld_frame_weight(F, x, y), blk = F->black;
    int Y = (int)(o & 0xff), Cb = (int)((o >> 8) & 0xff), Cr = (int)(o >> 16);
    if (g >= 256) return o;
    Y = blk + (((Y - blk) * g) >> 8);
    Cb = 128 + (((Cb - 128) * g) >> 8);
    Cr = 128 + (((Cr - 128) * g) >> 8);
    return (uint32_t)Y | ((uint32_t)Cb << 8) | ((uint32_t)Cr << 16);
}

#endif

void ld_yuv_prepare(uint8_t *scratch)
{
    int v;
    for (v = 0; v < 1024; v++) scratch[v] = (uint8_t)(v < 384 ? 0 : v > 384 + 255 ? 255 : v - 384);
}

/*
 * One pass over `pairs` 4:2:2 words of image row `y`, from column `x0`
 * (even): per pixel pair one 32-bit load, the decoder's colour conversion
 * (one chroma for the pair), the LUT (a pixel like the one before it
 * reuses its result), the frame near the edges, the grain, the pair's
 * chroma averaged, one 32-bit store. The same integers as ld_yuv_rows_ref.
 */
/* the colour cache: `bits` 10..16, keys hashed into a direct-mapped table */
#define LD_CC_HASH(k, bits) (((k) * 0x9E3779B1u) >> (32 - (bits)))

/* 1.0.3: 2^bits sets of two entries (key, result), the newest first */
size_t ld_yuv_cache_bytes(int bits)
{
    return ((size_t)1 << bits) * 4 * sizeof(uint32_t);
}

void ld_yuv_cache_clear(uint32_t *cache, int bits)
{
    size_t i, n = (size_t)2 << bits;
    for (i = 0; i < n; i++) { cache[2 * i] = 0xffffffffu; cache[2 * i + 1] = 0; }
}

uint32_t ld_yuv_stat[2];                 /* colour cache: lookups, hits (ld_yuv_span_c) */
uint32_t ld_yuv_lutn;                    /* LUT results worked out (ld_yuv_span2) */

#if defined(LD_YUV_REF) || defined(LD_YUV_V1)
/* one pixel's LUT result: the colour cache first, the LUT on a miss */

static inline __attribute__((always_inline))
uint32_t yuv_lut(const ld_lut *L, const uint32_t *node, int sg, int sb,
                 uint32_t *cache, int bits, uint32_t k, uint32_t *nl, uint32_t *nh)
{
    uint32_t lrb, lg, o, *e = 0;
    if (cache) {
        e = cache + 2 * LD_CC_HASH(k, bits);
        ++*nl;
        if (e[0] == k) { ++*nh; return e[1]; }
    }
    ld_tetra3(node, L, sg, sb, k & 0xff, (k >> 8) & 0xff, k >> 16, &lrb, &lg);
    lrb += 0x00800080u;
    o = ((lrb >> 8) & 0xff) | (((lg + 128) >> 8) << 8) | ((lrb >> 24) << 16);
    if (e) { e[0] = k; e[1] = o; }
    return o;
}

void ld_yuv_span(const ld_lut *L, const ld_frame *F, const ld_grain *G,
                 uint32_t *p, int x0, int pairs, int y, const uint8_t *scratch)
{
    ld_yuv_span_c(L, F, G, p, x0, pairs, y, scratch, 0, 0);
}

static __attribute__((noinline))
void yuv_span(const ld_lut *L, const ld_frame *F, const ld_grain *G,
              uint32_t *p, int x0, int pairs, int y, const uint8_t *scratch,
              uint32_t *cache, int bits)
{
    const uint32_t *node = L->node;
    const int sg = 2 * L->n, sb = 2 * L->n * L->n;
    const uint8_t *cl = scratch + 384;
    uint32_t last0 = 0xffffffffu, last1 = 0xffffffffu, o0 = 0, o1 = 0;
    const int8_t *ga = 0, *gb = 0;
    int band = F && (y < F->bt || y >= F->h - F->bb);
    int xl = F ? F->bl : 0, xr = F ? F->w - F->br : 0x7fffffff;
    int xa = 0, xb = 0, i, x = x0;
    if (G) {
        ga = G->a + (y % LD_GA) * (LD_GA + 16);
        gb = G->b + (y % LD_GB) * (LD_GB + 16);
        xa = x0 % LD_GA; xb = x0 % LD_GB;
    }
    uint32_t nl = 0, nh = 0;
    for (i = 0; i < pairs; i++, x += 2) {
        uint32_t word = p[i], k0, k1, q0, q1;
        int Cbv = (int8_t)(word & 0xff), Crv = (int8_t)((word >> 16) & 0xff);
        int Y0 = (int)((word >> 8) & 0xff), Y1 = (int)(word >> 24), Yo0, Yo1;
        const uint8_t *cr_ = cl + ((91881 * Crv) >> 16);
        const uint8_t *cg_ = cl + (-(22554 * Cbv + 46802 * Crv) >> 16);
        const uint8_t *cb_ = cl + ((116130 * Cbv) >> 16);
        k0 = cr_[Y0] | ((uint32_t)cg_[Y0] << 8) | ((uint32_t)cb_[Y0] << 16);
        k1 = cr_[Y1] | ((uint32_t)cg_[Y1] << 8) | ((uint32_t)cb_[Y1] << 16);
        if (k0 != last0) {
            o0 = k0 == last1 ? o1 : yuv_lut(L, node, sg, sb, cache, bits, k0, &nl, &nh);
            last0 = k0;
        }
        if (k1 != last1) {
            o1 = k1 == last0 ? o0 : yuv_lut(L, node, sg, sb, cache, bits, k1, &nl, &nh);
            last1 = k1;
        }
        q0 = o0; q1 = o1;
        if (F && (band || x < xl || x + 1 >= xr)) {
            q0 = yuv_frame(F, q0, x, y);
            q1 = yuv_frame(F, q1, x + 1, y);
        }
        Yo0 = (int)(q0 & 0xff); Yo1 = (int)(q1 & 0xff);
        if (G) {
            Yo0 = yuv_grain(Yo0 - 128, ga[xa] + gb[xb], G->amp) + 128;
            if (++xa == LD_GA) xa = 0;
            if (++xb == LD_GB) xb = 0;
            Yo1 = yuv_grain(Yo1 - 128, ga[xa] + gb[xb], G->amp) + 128;
            if (++xa == LD_GA) xa = 0;
            if (++xb == LD_GB) xb = 0;
        }
        p[i] = ((uint32_t)(((((q0 >> 8) & 0xff) + ((q1 >> 8) & 0xff) + 1) >> 1) ^ 0x80))
             | ((uint32_t)Yo0 << 8)
             | ((uint32_t)(((((q0 >> 16) & 0xff) + ((q1 >> 16) & 0xff) + 1) >> 1) ^ 0x80) << 16)
             | ((uint32_t)Yo1 << 24);
    }
    ld_yuv_stat[0] += nl; ld_yuv_stat[1] += nh;
}

void ld_yuv_span_c(const ld_lut *L, const ld_frame *F, const ld_grain *G,
                   uint32_t *p, int x0, int pairs, int y, const uint8_t *scratch,
                   uint32_t *cache, int bits)
{
    yuv_span(L, F, G, p, x0, pairs, y, scratch, cache, bits);
}


void ld_yuv_rows(const ld_lut *L, const ld_frame *F, const ld_grain *G,
                 uint8_t *rows, int pitch, int y0, int n, int w, uint8_t *scratch)
{
    int r;
    ld_yuv_prepare(scratch);
    for (r = 0; r < n; r++)
        ld_yuv_span(L, F, G, (uint32_t *)(rows + (size_t)r * (size_t)pitch), 0, w / 2, y0 + r, scratch);
}

#endif

/* ------------------------------------------------------------------ v2 --
 * The same result, faster (spy 8):
 *  - the colour key is the pixel's own Y/Cb/Cr (U | Y << 8 | V << 16, as
 *    it lies in the word), so a pixel like the one before it, or found in
 *    the colour cache, skips the colour conversion too;
 *  - a LUT result is kept as Cb | Y << 8 | Cr << 16 (the word's own
 *    layout): the pair's chroma is averaged in one go, both lanes at once;
 *  - the row goes in runs: inside a run no frame test and no grain wrap
 *    test a pixel (the grain rows carry 16 spare values for that).
 */
static __attribute__((noinline, used))
uint32_t yuv_lut2(const ld_lut *L, const uint8_t *cl, uint32_t k)
{
    uint32_t lrb, lg;
    int Cbv = (int8_t)(k & 0xff), Crv = (int8_t)(k >> 16), Y = (int)((k >> 8) & 0xff);
    unsigned r = cl[((91881 * Crv) >> 16) + Y];
    unsigned g = cl[(-(22554 * Cbv + 46802 * Crv) >> 16) + Y];
    unsigned b = cl[((116130 * Cbv) >> 16) + Y];
    ld_tetra3(L->node, L, 2 * L->n, 2 * L->n * L->n, r, g, b, &lrb, &lg);
    lrb += 0x00800080u;
    return ((lg + 128) >> 8) | (lrb & 0xff00u) | ((lrb >> 8) & 0x00ff0000u);
}

/* the frame on one result (Cb | Y << 8 | Cr << 16), as yuv_frame */
static __attribute__((noinline))
uint32_t yuv_frame2(const ld_frame *F, uint32_t o, int x, int y)
{
    int g = ld_frame_weight(F, x, y), blk = F->black;
    int Cb = (int)(o & 0xff), Y = (int)((o >> 8) & 0xff), Cr = (int)((o >> 16) & 0xff);
    if (g >= 256) return o;
    Y = blk + (((Y - blk) * g) >> 8);
    Cb = 128 + (((Cb - 128) * g) >> 8);
    Cr = 128 + (((Cr - 128) * g) >> 8);
    return (uint32_t)Cb | ((uint32_t)Y << 8) | ((uint32_t)Cr << 16);
}

typedef struct {
    const ld_lut *L;
    const uint8_t *cl;
    uint32_t *cache;
    int bits;
    uint32_t last0, last1, o0, o1, nc;
} yuv_st;

/*
 * The colour cache, two ways a set (1.0.3): the newer entry first. A hit in
 * the second moves it to the front; a miss pushes the first back and takes
 * its place, so the older of the two goes. Daylight frames with fine
 * detail found the LUT result already worked out 2-3 times as often as
 * with one way of 4096 (IMG_0015: 8.3 M LUT lookups a photo -> 3.2 M).
 * (yuv_run, YUV_GET)
 */
static inline __attribute__((always_inline))
int yuv_grain2(int Y, int g, const int32_t *amp)
{
    Y += (g * amp[Y] + 128) >> 8;
    if ((unsigned)Y > 255u) Y = Y < 0 ? 0 : 255;
    return Y;
}

/* `n` pairs at p; FR: the frame on every pixel; GR: grain from pa / pb.
 * 1.0.3: everything the loop needs in locals, the state and the counts
 * written back once at the end. With the counts and the cache in the
 * struct, gcc read and wrote them around every lookup (the ARM946 has 13
 * free registers), several loads and stores a pair. */
static inline __attribute__((always_inline))
void yuv_run(yuv_st *s, uint32_t *p, int n, const ld_frame *F, int x, int y,
             const int8_t *pa, const int8_t *pb, const int32_t *amp, const int FR, const int GR, const int SH)
{
    const uint32_t M = 0x00ff00ffu;
    uint32_t last0 = s->last0, last1 = s->last1, o0 = s->o0, o1 = s->o1, nc = 0;
    uint32_t *const cache = s->cache;
    const int sh = SH ? SH : 32 - s->bits;   /* SH: the cache's size known here, one register less */
    const ld_lut *const L = s->L;
    const uint8_t *const cl = s->cl;
    uint32_t *const end = p + n;
    for (; p < end; p++) {
        uint32_t w = *p, k0 = w & 0x00ffffffu, k1 = (w & M) | ((w >> 16) & 0xff00u), q0, q1;
        int Y0, Y1;
#define YUV_GET(k, out) do {                                                    \
            uint32_t *e_ = cache + 4 * (((k) * 0x9E3779B1u) >> sh);            \
            if (__builtin_expect(e_[0] == (k), 1)) { out = e_[1]; break; }      \
            if (e_[2] == (k)) {                                                 \
                out = e_[3];                                                    \
                e_[2] = e_[0]; e_[3] = e_[1]; e_[0] = (k); e_[1] = out;         \
                break;                                                          \
            }                                                                   \
            out = yuv_lut2(L, cl, k); nc++;                                     \
            e_[2] = e_[0]; e_[3] = e_[1]; e_[0] = (k); e_[1] = out;             \
        } while (0)
        if (k0 != last0) { if (k0 == last1) o0 = o1; else YUV_GET(k0, o0); last0 = k0; }
        if (k1 != last1) { if (k1 == last0) o1 = o0; else YUV_GET(k1, o1); last1 = k1; }
#undef YUV_GET
        q0 = o0; q1 = o1;
        if (FR) { q0 = yuv_frame2(F, q0, x, y); q1 = yuv_frame2(F, q1, x + 1, y); x += 2; }
        Y0 = (int)((q0 >> 8) & 0xff); Y1 = (int)((q1 >> 8) & 0xff);
        if (GR) {
            Y0 = yuv_grain2(Y0, pa[0] + pb[0], amp);
            Y1 = yuv_grain2(Y1, pa[1] + pb[1], amp);
            pa += 2; pb += 2;
        }
        *p = (((((q0 & M) + (q1 & M) + 0x00010001u) >> 1) & M) ^ 0x00800080u)
           | ((uint32_t)Y0 << 8) | ((uint32_t)Y1 << 24);
    }
    s->last0 = last0; s->last1 = last1; s->o0 = o0; s->o1 = o1;
    s->nc += nc;
}

static __attribute__((noinline)) void yuv_run_g(yuv_st *s, uint32_t *p, int n, const int8_t *pa, const int8_t *pb, const int32_t *amp)
{ yuv_run(s, p, n, 0, 0, 0, pa, pb, amp, 0, 1, 0); }
/* the module's cache: 2^13 sets (LD_YUV_CC_FAST); on ARM yuv_run_g13_asm */
#if !(defined(__arm__) && !defined(LD_YUV_NO_ASM))
static __attribute__((noinline)) void yuv_run_g13(yuv_st *s, uint32_t *p, int n, const int8_t *pa, const int8_t *pb, const int32_t *amp)
{ yuv_run(s, p, n, 0, 0, 0, pa, pb, amp, 0, 1, 32 - LD_YUV_CC_FAST); }
#endif

#if defined(__arm__) && !defined(LD_YUV_NO_ASM)
/*
 * 1.0.3: yuv_run_g13 by hand for the ARM946E-S (the module's grain loop:
 * grain, no frame, 2^13 sets). The same steps as yuv_run, the same bytes
 * out (checked against the C loop on photos under qemu-arm); gcc kept
 * half its state on the stack. In registers for the whole run:
 *   r4 p, r5 end, r6 pa, r7 pb, r8 amp, r9 cache, r10 last0, r11 last1,
 *   lr o0, ip o1; r0-r3 scratch. On the stack: s at [sp], the count of
 *   LUT results worked out at [sp, #4]. A colour-cache miss saves the
 *   scratch it needs and calls yuv_lut2 (C) as the C loop does.
 * yuv_run_g13_asm(yuv_st *s, uint32_t *p, int n, const int8_t *pa,
 *                 const int8_t *pb, const int32_t *amp)
 */
_Static_assert(__builtin_offsetof(yuv_st, L) == 0 && __builtin_offsetof(yuv_st, cl) == 4 && __builtin_offsetof(yuv_st, cache) == 8 &&
               __builtin_offsetof(yuv_st, last0) == 16 && __builtin_offsetof(yuv_st, last1) == 20 &&
               __builtin_offsetof(yuv_st, o0) == 24 && __builtin_offsetof(yuv_st, o1) == 28 && __builtin_offsetof(yuv_st, nc) == 32,
               "yuv_st layout as yuv_run_g13_asm reads it");
_Static_assert(LD_YUV_CC_FAST == 13, "yuv_run_g13_asm hashes into 2^13 sets");
void yuv_run_g13_asm(yuv_st *s, uint32_t *p, int n, const int8_t *pa, const int8_t *pb, const int32_t *amp);
__asm__(
"   .text\n"
"   .arm\n"
"   .align 2\n"
"   .type yuv_run_g13_asm, %function\n"
"yuv_run_g13_asm:\n"
"   push {r4-r11, lr}\n"
"   sub sp, sp, #12\n"                 /* 36 + 12: 8-byte aligned for the call */
"   ldr r7, [sp, #48]\n"               /* pb */
"   ldr r8, [sp, #52]\n"               /* amp */
"   str r0, [sp]\n"                    /* s */
"   mov r4, r1\n"                      /* p */
"   add r5, r1, r2, lsl #2\n"          /* end */
"   mov r6, r3\n"                      /* pa */
"   mov r3, #0\n"
"   str r3, [sp, #4]\n"                /* LUT results worked out */
"   ldr r9, [r0, #8]\n"                /* cache */
"   ldr r10, [r0, #16]\n"              /* last0 */
"   ldr r11, [r0, #20]\n"              /* last1 */
"   ldr lr, [r0, #24]\n"               /* o0 */
"   ldr ip, [r0, #28]\n"               /* o1 */
"   b .Lg13_start\n"
/* the common way runs straight down: both keys new, each found first in
 * its set; anything else branches off and comes back */
".Lg13_loop:\n"
"   ldr r0, [r4]\n"                    /* w */
"   ldr r3, .Lg13_gold\n"
"   bic r1, r0, #0xff000000\n"         /* k0 = Cb | Y0 << 8 | Cr << 16 */
"   mov r2, r0, lsr #16\n"
"   and r2, r2, #0xff00\n"             /* Y1 << 8 */
"   bic r0, r0, #0xff000000\n"
"   bic r0, r0, #0xff00\n"             /* Cb | Cr << 16 */
"   orr r2, r2, r0\n"                  /* k1 */
"   cmp r1, r10\n"
"   beq .Lg13_k0done\n"                /* the same colour as the last pixel 0 */
"   cmp r1, r11\n"
"   beq .Lg13_k0eq1\n"
"   mul r0, r1, r3\n"
"   mov r0, r0, lsr #19\n"
"   add r0, r9, r0, lsl #4\n"          /* its set */
"   ldr r3, [r0]\n"
"   cmp r3, r1\n"
"   bne .Lg13_k0way1\n"
"   ldr lr, [r0, #4]\n"
".Lg13_k0set:\n"
"   mov r10, r1\n"
".Lg13_k0done:\n"
"   cmp r2, r11\n"
"   beq .Lg13_k1done\n"
"   cmp r2, r10\n"
"   beq .Lg13_k1eq0\n"
"   ldr r3, .Lg13_gold\n"
"   mul r0, r2, r3\n"
"   mov r0, r0, lsr #19\n"
"   add r0, r9, r0, lsl #4\n"
"   ldr r3, [r0]\n"
"   cmp r3, r2\n"
"   bne .Lg13_k1way1\n"
"   ldr ip, [r0, #4]\n"
".Lg13_k1set:\n"
"   mov r11, r2\n"
".Lg13_k1done:\n"
/* grain on Y0: Y0 += ((pa[0] + pb[0]) * amp[Y0] + 128) >> 8, clamped */
"   ldrsb r0, [r6], #1\n"
"   ldrsb r1, [r7], #1\n"
"   mov r2, lr, lsr #8\n"
"   and r2, r2, #255\n"
"   ldr r3, [r8, r2, lsl #2]\n"
"   add r0, r0, r1\n"
"   mul r1, r3, r0\n"
"   ldrsb r0, [r6], #1\n"              /* pa[1] while the multiply finishes */
"   add r1, r1, #128\n"
"   add r2, r2, r1, asr #8\n"
"   cmp r2, #255\n"
"   bhi .Lg13_c0\n"
".Lg13_c0done:\n"
/* grain on Y1 */
"   ldrsb r1, [r7], #1\n"
"   mov r3, ip, lsr #8\n"
"   and r3, r3, #255\n"
"   add r0, r0, r1\n"
"   ldr r1, [r8, r3, lsl #2]\n"
"   mul r1, r0, r1\n"
"   bic r0, lr, #0xff00\n"             /* o0 & M (its top byte is 0) */
"   add r1, r1, #128\n"
"   add r3, r3, r1, asr #8\n"
"   cmp r3, #255\n"
"   bhi .Lg13_c1\n"
".Lg13_c1done:\n"
/* (((o0 & M) + (o1 & M) + 0x00010001) >> 1) & M ^ 0x00800080 | Y0 << 8 | Y1 << 24 */
"   bic r1, ip, #0xff00\n"
"   add r0, r0, r1\n"
"   add r0, r0, #0x10000\n"
"   add r0, r0, #1\n"
"   mov r0, r0, lsr #1\n"
"   bic r0, r0, #0xff00\n"
"   eor r0, r0, #0x80\n"
"   eor r0, r0, #0x800000\n"
"   orr r0, r0, r2, lsl #8\n"
"   orr r0, r0, r3, lsl #24\n"
"   str r0, [r4], #4\n"
".Lg13_start:\n"
"   cmp r4, r5\n"
"   blo .Lg13_loop\n"
/* done: the state back into s, the count added */
"   ldr r0, [sp]\n"
"   str r10, [r0, #16]\n"
"   str r11, [r0, #20]\n"
"   str lr, [r0, #24]\n"
"   str ip, [r0, #28]\n"
"   ldr r1, [r0, #32]\n"
"   ldr r2, [sp, #4]\n"
"   add r1, r1, r2\n"
"   str r1, [r0, #32]\n"
"   add sp, sp, #12\n"
"   pop {r4-r11, pc}\n"
/* clamps: Y < 0 -> 0, Y > 255 -> 255 */
".Lg13_c0:\n"
"   cmp r2, #0\n"
"   movlt r2, #0\n"
"   movgt r2, #255\n"
"   b .Lg13_c0done\n"
".Lg13_c1:\n"
"   cmp r3, #0\n"
"   movlt r3, #0\n"
"   movgt r3, #255\n"
"   b .Lg13_c1done\n"
/* k0: the colour pixel 1 had */
".Lg13_k0eq1:\n"
"   mov lr, ip\n"
"   b .Lg13_k0set\n"
/* k0: not first in its set (r0): the second, or the LUT */
".Lg13_k0way1:\n"
"   ldr r3, [r0, #8]\n"
"   cmp r3, r1\n"
"   bne .Lg13_k0miss\n"
"   ldr lr, [r0, #12]\n"               /* the second way: to the front */
"   ldr r3, [r0]\n"
"   str r3, [r0, #8]\n"
"   ldr r3, [r0, #4]\n"
"   str r3, [r0, #12]\n"
"   str r1, [r0]\n"
"   str lr, [r0, #4]\n"
"   b .Lg13_k0set\n"
".Lg13_k0miss:\n"
"   push {r0, r1, r2, ip}\n"
"   ldr r3, [sp, #16]\n"               /* s */
"   mov r2, r1\n"
"   ldr r1, [r3, #4]\n"                /* cl */
"   ldr r0, [r3]\n"                    /* L */
"   bl yuv_lut2\n"
"   mov lr, r0\n"
"   pop {r0, r1, r2, ip}\n"
"   ldr r3, [sp, #4]\n"
"   add r3, r3, #1\n"
"   str r3, [sp, #4]\n"
"   ldr r3, [r0]\n"                    /* the first way to the second, the new one first */
"   str r3, [r0, #8]\n"
"   ldr r3, [r0, #4]\n"
"   str r3, [r0, #12]\n"
"   str r1, [r0]\n"
"   str lr, [r0, #4]\n"
"   b .Lg13_k0set\n"
/* k1: the colour pixel 0 has now */
".Lg13_k1eq0:\n"
"   mov ip, lr\n"
"   b .Lg13_k1set\n"
".Lg13_k1way1:\n"
"   ldr r3, [r0, #8]\n"
"   cmp r3, r2\n"
"   bne .Lg13_k1miss\n"
"   ldr ip, [r0, #12]\n"
"   ldr r3, [r0]\n"
"   str r3, [r0, #8]\n"
"   ldr r3, [r0, #4]\n"
"   str r3, [r0, #12]\n"
"   str r2, [r0]\n"
"   str ip, [r0, #4]\n"
"   b .Lg13_k1set\n"
".Lg13_k1miss:\n"
"   push {r0, r1, r2, lr}\n"
"   ldr r3, [sp, #16]\n"
"   ldr r1, [r3, #4]\n"
"   ldr r0, [r3]\n"
"   bl yuv_lut2\n"
"   mov ip, r0\n"
"   pop {r0, r1, r2, lr}\n"
"   ldr r3, [sp, #4]\n"
"   add r3, r3, #1\n"
"   str r3, [sp, #4]\n"
"   ldr r3, [r0]\n"
"   str r3, [r0, #8]\n"
"   ldr r3, [r0, #4]\n"
"   str r3, [r0, #12]\n"
"   str r2, [r0]\n"
"   str ip, [r0, #4]\n"
"   b .Lg13_k1set\n"
".Lg13_gold:\n"
"   .word 0x9E3779B1\n"
"   .size yuv_run_g13_asm, .-yuv_run_g13_asm\n"
);
#endif

static __attribute__((noinline)) void yuv_run_n(yuv_st *s, uint32_t *p, int n)
{ yuv_run(s, p, n, 0, 0, 0, 0, 0, 0, 0, 0, 0); }
static __attribute__((noinline)) void yuv_run_fg(yuv_st *s, uint32_t *p, int n, const ld_frame *F, int x, int y,
                                                 const int8_t *pa, const int8_t *pb, const int32_t *amp)
{ yuv_run(s, p, n, F, x, y, pa, pb, amp, 1, 1, 0); }
static __attribute__((noinline)) void yuv_run_f(yuv_st *s, uint32_t *p, int n, const ld_frame *F, int x, int y)
{ yuv_run(s, p, n, F, x, y, 0, 0, 0, 1, 0, 0); }

void ld_yuv_span2(const ld_lut *L, const ld_frame *F, const ld_grain *G,
                  uint32_t *p, int x0, int pairs, int y, const uint8_t *scratch,
                  uint32_t *cache, int bits)
{
    yuv_st s;
    const int8_t *ga = 0, *gb = 0, *pa = 0, *pb = 0;
    int band = F && (y < F->bt || y >= F->h - F->bb);
    int xl = F ? F->bl : 0, xr = F ? F->w - F->br : 0;
    int i = 0;
    uint32_t tiny[8];                    /* no cache given: two sets of two here */
    if (!cache) { cache = tiny; bits = 1; ld_yuv_cache_clear(tiny, 1); }
    s.L = L; s.cl = scratch + 384; s.cache = cache; s.bits = bits;
    s.last0 = s.last1 = 0xffffffffu; s.o0 = s.o1 = 0; s.nc = 0;
    if (G) {
        ga = G->a + (y % LD_GA) * (LD_GA + 16);
        gb = G->b + (y % LD_GB) * (LD_GB + 16);
        pa = ga + x0 % LD_GA; pb = gb + x0 % LD_GB;
    }
    while (i < pairs) {
        int n = pairs - i, x = x0 + 2 * i, fr = 0;
        if (F) {
            if (band) fr = 1;
            else if (x < xl) { int m = (xl - x + 1) / 2; fr = 1; if (m < n) n = m; }
            else if (x + 1 >= xr) fr = 1;
            else { int m = (xr - x) / 2; if (m < n) n = m; }     /* pairs with x + 1 < xr */
        }
        if (G) {
            int ma = (int)(ga + LD_GA + 16 - pa) / 2, mb = (int)(gb + LD_GB + 16 - pb) / 2;
            if (ma < n) n = ma;
            if (mb < n) n = mb;
            if (fr) yuv_run_fg(&s, p + i, n, F, x, y, pa, pb, G->amp);
#if defined(__arm__) && !defined(LD_YUV_NO_ASM)
            else if (bits == LD_YUV_CC_FAST) yuv_run_g13_asm(&s, p + i, n, pa, pb, G->amp);
#else
            else if (bits == LD_YUV_CC_FAST) yuv_run_g13(&s, p + i, n, pa, pb, G->amp);
#endif
            else    yuv_run_g(&s, p + i, n, pa, pb, G->amp);
            pa += 2 * n; pb += 2 * n;
            while (pa >= ga + LD_GA) pa -= LD_GA;
            while (pb >= gb + LD_GB) pb -= LD_GB;
        } else if (fr) yuv_run_f(&s, p + i, n, F, x, y);
        else           yuv_run_n(&s, p + i, n);
        i += n;
    }
    ld_yuv_lutn += s.nc;
}
