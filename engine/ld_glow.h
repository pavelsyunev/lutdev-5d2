/*
 * ld_glow.h - halation (a film's glow round bright highlights) and a lab
 * scanner's exposure, over the camera's own YUV 4:2:2 picture (beta 27).
 *
 * One measuring pass reads every 8th pixel of every 8th row before the
 * LUT goes in: the frame's log-average light (its "key", as a scanner
 * meters a negative) and, on a grid of 32 x 32-pixel cells, how far the
 * light rises above a threshold. The grid is spread by two passes of
 * [1 2 1] each way (about 64 px at full size). Then, row by row, each
 * pixel takes the glow of the cells about it, less its own share, so a
 * highlight does not light itself and the glow falls on what lies beside
 * it, tinted red-orange (red 1, green 0.28, blue 0.06) and added to the
 * light before the LUT. The scanner's exposure is not done per pixel: it
 * is a table on the LUT's input levels (ld_glow_exposure), put into a
 * copy of the LUT's index tables once a photo (ld_glow_expose_lut).
 *
 * The idea and its numbers are M-Film's darkroom (github.com/HNGSeries/
 * mfilm-canon-film-simulation, ml-dev/DEVELOPING.md, steps 5 and 7),
 * redone for a JPEG's light.
 * GPL v2.
 */
#ifndef LD_GLOW_H
#define LD_GLOW_H
#include <stdint.h>
#include <stddef.h>
#include "ld_lut.h"

#define LD_GLOW_SH    5                 /* cells of 32 x 32 pixels      */
#define LD_GLOW_STEP  8                 /* measured: every 8th pixel, row */
#define LD_GLOW_EVMAX 15                /* the scan exposure: tenths of a stop at most */

typedef struct {
    int w, h, gw, gh;
    int thr;                            /* threshold, linear Q12        */
    uint32_t *acc;                      /* excess sums, then the spread grid (Q12) */
    int32_t lsum;                       /* sum of log2(light) Q8: at most 3402 x 330000 samples, fits */
    uint32_t nsum, nhot;                /* samples, samples above thr   */
    int any;                            /* any glow at all              */
    int key_lg;                         /* log2 of the log-average light, Q8 */
    int key_q12;                        /* the log-average light, Q12   */
} ld_glow;

/* memory ld_glow_begin needs for a picture w x h */
size_t ld_glow_bytes(int w, int h);

/* thr: linear light the glow starts above, in hundredths (75 = 0.75) */
void ld_glow_begin(ld_glow *G, void *mem, int w, int h, int thr);

/* one measured row (y a multiple of LD_GLOW_STEP): its words U Y0 V Y1 */
void ld_glow_row(ld_glow *G, const uint32_t *words, int y);

/* after the last row: spread the grid, work out the key */
void ld_glow_end(ld_glow *G);

/*
 * The glow into `pairs` words of row y from column x0 (even), in place,
 * before the LUT: amount in hundredths (35 = 0.35). Does nothing where no
 * cell about the row glows.
 */
void ld_glow_span(const ld_glow *G, uint32_t *words, int x0, int pairs, int y, int amount);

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
