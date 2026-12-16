/*
 * ld_glow.h - halation (a film's glow where strong light meets dark) and a
 * lab scanner's exposure, over the camera's own YUV 4:2:2 picture.
 *
 * 1.0.1: halation from near-clipped light only, as on film, where the
 * light that passes the emulsion comes back off the base: a dense warm
 * line right along the edge where a bright window, the sky or a lamp
 * meets something dark, a faint tail beyond, and nothing on the light
 * itself or on what is already bright. Daylight frames without clipped
 * light are left as they are; night lamps and backlit edges glow.
 *
 * One measuring pass before the LUT reads every pixel of every second row:
 * each 4 x 4-pixel cell gets its source, (light above the threshold)^2,
 * 0..255. Three spreads are made of it: one [1 2 1] pass on the 4 px grid
 * (about 3 px), two on an 8 px grid (about 8 px) and seven on a 16 px
 * grid (about 30 px), mixed 0.6 / 0.32 / 0.08. Only the 16 px grid is
 * kept whole (82 KB); the 4 px and 8 px ones roll down the picture with
 * the colouring, 16 rows each, measured again from the rows just ahead
 * (still as shot) where the 16 px grid saw light: about 170 KB in all
 * for 5616 x 3744, where the first 1.0.1 build took 2 MB.
 *
 * 1.0.2, the same bytes, less work: each grid is blended down to the row
 * once (the live 16 px columns only), so a pair only blends across, its
 * place in each grid stepping by a constant; an 8 px stretch whose most
 * possible glow rounds to 0 is skipped; the colour step works the pair's
 * chroma once and clamps by a table. ARM946 instructions on three photos
 * of the card: 16, 15 and 31 % fewer (the night one most).
 *
 * Each pixel takes the mix at its
 * place less its own source, times how dark it is (none from 0.8 of
 * white up), times the amount, tinted warm (red 1, green 0.42, blue 0.15)
 * and added to the light. Every 8th pixel of every 8th row also gives the
 * frame's log-average light (its "key", as a scanner meters a negative)
 * for the scan exposure, which is a table on the LUT's input levels
 * (ld_glow_exposure), put into a copy of the LUT's index tables once a
 * photo (ld_glow_expose_lut).
 *
 * Beta 27 had a 32 px grid of the light above 0.75 of white: too wide and
 * too weak to see. The scan exposure follows M-Film's darkroom
 * (github.com/HNGSeries/mfilm-canon-film-simulation).
 * GPL v2.
 */
#ifndef LD_GLOW_H
#define LD_GLOW_H
#include <stdint.h>
#include <stddef.h>
#include "ld_lut.h"

#define LD_GLOW_STEP  2                 /* measured: every 2nd row (all its pixels) */
#define LD_GLOW_KEY   8                 /* the key: every 8th pixel of every 8th row */
#define LD_GLOW_EVMAX 15                /* the scan exposure: tenths of a stop at most */

/* a measured row's words, y from 0 down (the picture as shot, below the coloured rows) */
typedef const uint32_t *(*ld_glow_rowfn)(void *ctx, int y);

typedef struct {
    int w, h;
    int fw, fh, cw, ch, ww, wh;         /* the 4 px, 8 px and 16 px grids */
    int thr;                            /* threshold, linear Q12        */
    ld_glow_rowfn rowfn;                /* the picture's rows, for the rolling grids */
    void *ctx;
    uint8_t *c2;                        /* 16 px, whole: spread ~30 px  */
    uint8_t *band;                      /* 16 px rows with any light    */
    uint16_t *row;                      /* sums of the 4 px cell row being measured */
    uint32_t *wsum;                     /* sums of the 16 px cell row being measured */
    int wrows;
    uint8_t *raw, *rawprev, *rawm, *base;   /* one row each              */
    uint8_t *fH, *fS;                   /* 4 px rolling: across, done (~3 px) */
    uint8_t *bH, *pH, *p2;              /* 8 px rolling: 2 passes (~8 px) */
    int raw_next, f_done, c_done, cur_y;
    const uint8_t *fr0, *fr1, *cr0, *cr1;   /* the rows about cur_y     */
    int ffy, cfy;
    uint16_t *vf, *vc, *vw;             /* the three grids blended down to cur_y, one past the end */
    uint8_t *live;                      /* 16 px columns of this band with anything about them */
    int live_jc, line_any;              /* the band live[] is for; anything on this row */
    uint8_t src[256];                   /* source of a Y' level, 0..255 */
    int32_t lsum;                       /* sum of log2(light) Q8: at most 3402 x 330000 samples, fits */
    uint32_t nsum, nhot;                /* samples, 4 px cells with light */
    int any;                            /* any glow at all              */
    int key_lg;                         /* log2 of the log-average light, Q8 */
    int key_q12;                        /* the log-average light, Q12   */
} ld_glow;

/* memory ld_glow_begin needs for a picture w x h */
size_t ld_glow_bytes(int w, int h);

/*
 * thr: linear light the glow comes from, in hundredths (80 = 0.8).
 * rowfn(ctx, y): row y of the picture, read again while it is coloured,
 * a few rows ahead of the one being coloured.
 */
void ld_glow_begin(ld_glow *G, void *mem, int w, int h, int thr, ld_glow_rowfn rowfn, void *ctx);

/* one measured row (y even, every one in order): its words U Y0 V Y1 */
void ld_glow_row(ld_glow *G, const uint32_t *words, int y);

/* after the last row: the spreads, the key */
void ld_glow_end(ld_glow *G);

/*
 * The glow into `pairs` words of row y from column x0 (even), in place,
 * before the LUT: amount 0..100 (50 medium, 100 strong). Does nothing
 * where no cell about the place glows. Rows top down, each row before
 * the picture's rows below it are changed.
 */
void ld_glow_span(ld_glow *G, uint32_t *words, int x0, int pairs, int y, int amount);

/*
 * The scanner's exposure for this frame, in tenths of a stop: brings the
 * key to `target` (hundredths of linear light, 12 = 0.12), never darker,
 * at most `max_tenths` brighter; under a twentieth of a stop is 0.
 */
int ld_glow_scan_ev(const ld_glow *G, int target, int max_tenths);

/*
 * The exposure as a table on the LUT's input levels: out[v] for v 0..255,
 * the level whose light is v's times 2^(ev/10), its highlights rolled off
 * softly into white (from 0.7 of white) rather than cut. ev 0..15.
 */
const uint8_t *ld_glow_exposure(int ev_tenths);

/*
 * dst: src with the exposure on its input, for one photo. Only the LUT's
 * index tables change (3 KB), not its nodes: no cost a pixel, and the
 * same as exposing every pixel before the LUT, to the level.
 */
void ld_glow_expose_lut(ld_lut *dst, const ld_lut *src, int ev_tenths);

#endif
