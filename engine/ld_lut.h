/*
 * ld_lut.h - 3D LUT (.cube) and film grain for lutdev.
 *
 * Integer-only per pixel: the camera's ARM946E-S has no FPU and no divide
 * instruction. Floats appear only while a .cube is parsed and the grain is
 * built, once per LUT / once per start-up.
 *
 * GPL v2.
 */
#ifndef LD_LUT_H
#define LD_LUT_H

#include <stdint.h>
#include <stddef.h>

#define LD_LUT_MAXN    33                    /* 33x33x33 and smaller   */
#define LD_LUT_NODES   (LD_LUT_MAXN * LD_LUT_MAXN * LD_LUT_MAXN)
/* node storage the caller provides: 2 x uint32 per node, see ld_lut */
#define LD_LUT_BYTES   ((size_t)LD_LUT_NODES * 2 * sizeof(uint32_t))

#define LD_TITLE       48

typedef struct {
    int       n;                 /* nodes per axis, 2..LD_LUT_MAXN            */
    /*
     * n^3 nodes, red fastest, two words each: R | B << 16, then G. Values
     * are 8-bit, so a node times a weight (the four weights sum to 256)
     * stays inside its 16-bit lane, and red and blue are interpolated by
     * the same multiplies: 8 loads and 8 multiplies a pixel, not 12 and 12.
     */
    uint32_t *node;
    /* 1: nodes hold the output already as JPEG's Y, Cb, Cr (Y | Cr << 16,
     * then Cb; chroma + 128), so ld_apply hands the encoder Y/Cb/Cr and
     * no colour conversion is done per pixel. Interpolation is linear, so
     * this is the same result as converting each interpolated pixel.
     * 0: R | B << 16, then G (the screen preview). */
    int       ycc;
    char      title[LD_TITLE];   /* TITLE "..." from the file, or ""          */
    /* per input level: (offset into node[], in words) << 9 | fraction
     * 0..256, one load per channel */
    uint32_t  ix[3][256];
} ld_lut;

/* Reads up to n bytes into dst. Returns bytes read, 0 at end, < 0 error. */
typedef int (*ld_read_fn)(void *ctx, uint8_t *dst, int n);

/*
 * Parse a .cube file streamed through `rd`. `node` must hold LD_LUT_BYTES.
 * `buf` is a read buffer of `bufsz` bytes. On failure returns < 0 and puts
 * a short reason in `err`.
 */
int ld_cube_parse(ld_lut *L, uint32_t *node, ld_read_fn rd, void *ctx,
                  uint8_t *buf, int bufsz, char *err, int errn);

/*
 * A second LUT applied after the first, folded into its nodes as they are
 * read (Fade: Pixelmator Pro's Fade, exported as a .cube). Any size that
 * fits memory; 16 bits a channel, RGB.
 */
typedef struct {
    int       n;
    uint16_t *rgb;                       /* n^3 x 3, red fastest            */
    float     dmin[3], span[3];
} ld_post;
size_t ld_post_bytes(int n);
int  ld_post_parse(ld_post *P, uint16_t *mem, int maxn, ld_read_fn rd, void *ctx,
                   uint8_t *buf, int bufsz, char *err, int errn);
void ld_post_apply(const ld_post *P, float *v);
/* as ld_cube_parse, each output put through `post` first (0: none) */
int ld_cube_parse_post(ld_lut *L, uint32_t *node, const ld_post *post, ld_read_fn rd, void *ctx,
                       uint8_t *buf, int bufsz, char *err, int errn);
/* 1: a black-and-white LUT (every output grey, chroma within tol levels) */
int ld_lut_is_mono(const ld_lut *L, int tol);
/* LUT_3D_SIZE from the start of a .cube (first `n` bytes), or 0 */
int ld_cube_size(const char *text, int n);

/* Only the TITLE line from the start of a .cube (first `n` bytes). */
int ld_cube_title(const char *text, int n, char *title, int titlen);

/* An identity LUT of size n (for tests). */
void ld_lut_identity(ld_lut *L, uint32_t *node, int n);

/* ---------------------------------------------------------------- grain */

#define LD_GA 251                     /* two tiles of prime size: their sum */
#define LD_GB 199                     /* repeats every 49949 px             */
/* each tile row has 16 extra values (a copy of its first 16) */
#define LD_GRAIN_BYTES ((size_t)(LD_GA * (LD_GA + 16) + LD_GB * (LD_GB + 16)))
#define LD_GRAIN_TMP   ((size_t)LD_GA * LD_GA * 2 * 2)   /* scratch for init */

typedef struct {
    int8_t  *a, *b;                   /* rows of LD_GA + 16 / LD_GB + 16   */
    int32_t  amp[256];                /* by luma: grain = (a+b)*amp >> 8   */
} ld_grain;

/*
 * Build the grain. `mem` holds LD_GRAIN_BYTES, `tmp` LD_GRAIN_TMP (free it
 * afterwards). `amount` is the grain's standard deviation at mid-grey in
 * tenths of an 8-bit level (40 = 4.0 levels). `size` 0 = finest, 1 = small
 * (default), 2 = medium. Monochrome grain, strongest in the mid-tones.
 */
void ld_grain_init(ld_grain *G, int8_t *mem, int16_t *tmp, int amount, int size,
                   uint32_t seed);

/* ---------------------------------------------------------------- apply */

/*
 * Run `nrows` rows of 8-bit RGB (in place) through the LUT. Out come
 * Y, Cb, Cr (chroma + 128) for a ycc LUT -- what se_jpeg_set_ycc_input
 * expects -- or R, G, B. Grain is not added here: the JPEG encoder adds it
 * to luma (se_jpeg_set_grain).
 */
void ld_apply(const ld_lut *L, uint8_t *rgb, int nrows, int width);

/* The JPEG decoder's colour conversion (4:2:2 or 4:2:0 rows) and ld_apply
 * in one pass, the same result: see jpeg_dec.h, se_jpeg_dec_set_conv. */
void ld_apply_ycc(const ld_lut *L, const uint8_t *y, const uint8_t *cb, const uint8_t *cr,
                  uint8_t *out, int n, const uint8_t *cl);

/* ------------------------------------------------------------ preview */

/* nodes along the screen's Y and along each of U, V */
#ifndef LD_PV_NY
#define LD_PV_NY 25
#endif
#ifndef LD_PV_NC
#define LD_PV_NC 25
#endif
#define LD_PREVIEW_BYTES ((size_t)LD_PV_NY * LD_PV_NC * LD_PV_NC * 2 * sizeof(uint32_t))

/*
 * A small (LD_PV_NY x LD_PV_NC^2) copy of `src` for the screen preview, built for the screen's
 * own colours: indexed by its Y, U, V and holding the Y, U, V to show, so
 * no colour conversion is done per pixel. ycc = 2 marks it. `node` holds
 * LD_PREVIEW_BYTES.
 */
void ld_lut_preview(const ld_lut *src, ld_lut *dst, uint32_t *node);

/*
 * Run a row of the camera's display image through a preview LUT, in place:
 * `words` 32-bit UYVY words (U, Y0, V, Y1; two pixels each), full-range
 * Rec.709 with signed chroma, as DIGIC 4 shows photos in playback.
 */
void ld_apply_uyvy(const ld_lut *L, uint32_t *buf, int words);

#endif
