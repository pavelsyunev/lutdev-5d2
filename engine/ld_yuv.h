/*
 * ld_yuv.h - the LUT, the film frame and the grain over the camera's own
 * picture, in place, before Canon's hardware encoder compresses it.
 *
 * The 5D Mark II hands its JPEG encoder 8-bit 4:2:2 rows: bytes U, Y0, V,
 * Y1 for each pixel pair, U and V signed (0 = grey), `pitch` bytes apart.
 * These are JPEG's own Y, Cb, Cr (chroma - 128), so this does to them
 * exactly what the background develop does to a decoded JPEG: the same
 * colour conversion and LUT (ld_apply_ycc), the same frame (ld_frame_rows)
 * and the same grain and chroma pairing as the encoder (jpeg_enc.c).
 *
 * GPL v2.
 */
#ifndef LD_YUV_H
#define LD_YUV_H
#include <stdint.h>
#include <stddef.h>
#include "ld_lut.h"
#include "ld_frame.h"

/* scratch ld_yuv_rows needs for rows `w` pixels wide */
size_t ld_yuv_scratch_bytes(int w);

/* fill `scratch` (ld_yuv_scratch_bytes) for ld_yuv_span */
void ld_yuv_prepare(uint8_t *scratch);

/*
 * `pairs` 32-bit words (U Y0 V Y1) of image row `y`, starting at column
 * `x0` (even), in place: so a row can be done in pieces copied to fast
 * memory. `scratch` filled by ld_yuv_prepare.
 */
void ld_yuv_span(const ld_lut *L, const ld_frame *F, const ld_grain *G,
                 uint32_t *words, int x0, int pairs, int y, const uint8_t *scratch);

/*
 * The same with a colour cache: the LUT results of recent colours, 2^bits
 * sets of two (bits 10..16), kept in `cache` (ld_yuv_cache_bytes, 16 bytes
 * a set; cleared by ld_yuv_cache_clear, again whenever the LUT changes).
 * Same output.
 */
#define LD_YUV_CC_FAST 13   /* the cache size the grain loop is built for (others work, slower) */
size_t ld_yuv_cache_bytes(int bits);
void ld_yuv_cache_clear(uint32_t *cache, int bits);
/* lookups through a colour cache and its hits, added up by every span */
extern uint32_t ld_yuv_stat[2];
/* LUT results worked out by ld_yuv_span2 (colour cache misses), added up */
extern uint32_t ld_yuv_lutn;
void ld_yuv_span_c(const ld_lut *L, const ld_frame *F, const ld_grain *G,
                   uint32_t *words, int x0, int pairs, int y, const uint8_t *scratch,
                   uint32_t *cache, int bits);

/* the same as ld_yuv_span_c, faster (keys in Y/Cb/Cr, runs); a colour
 * cache filled by one of them must not be used by the other */
void ld_yuv_span2(const ld_lut *L, const ld_frame *F, const ld_grain *G,
                  uint32_t *words, int x0, int pairs, int y, const uint8_t *scratch,
                  uint32_t *cache, int bits);


/*
 * `n` rows starting at image row `y0`, at `rows` (row y0), `pitch` bytes
 * apart, `w` pixels wide (even). `L` a Y/Cb/Cr LUT (ycc = 1); `F` and `G`
 * may be NULL.
 */
void ld_yuv_rows(const ld_lut *L, const ld_frame *F, const ld_grain *G,
                 uint8_t *rows, int pitch, int y0, int n, int w, uint8_t *scratch);

#ifdef LD_YUV_REF
void ld_yuv_rows_ref(const ld_lut *L, const ld_frame *F, const ld_grain *G,
                     uint8_t *rows, int pitch, int y0, int n, int w, uint8_t *scratch);
#endif

#endif
