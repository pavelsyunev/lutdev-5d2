/*
 * ld_frame.h - a thin black film-scan border for lutdev.
 *
 * When film is scanned a little wider than the frame, a black border shows
 * around the picture. Its inner edge is the camera's film gate: never
 * straight, rounded in the corners, slightly soft. This draws such an edge
 * inside the picture (the file keeps its size): black all the way round,
 * never thinner than `minw`, wandering inwards by `rough`. With `shift` the
 * film sits off centre in the scanner, by up to that many pixels each way:
 * one side wider, the opposite one thinner or not there at all.
 *
 * The gate's shape comes from one seed (the same for every photo, as with
 * one real camera, or a new one per photo); where the film sat in the gate
 * (a shift, a tilt of a fraction of a degree, the finest detail) comes from
 * another, per photo. Same photo, same border, every time it is developed.
 *
 * Integer-only per pixel; only the rows and columns near the edges are
 * touched. GPL v2.
 */
#ifndef LD_FRAME_H
#define LD_FRAME_H

#include <stdint.h>
#include <stddef.h>

#define LD_FR_REFW 5616              /* sizes below are pixels at this width */
#define LD_FR_TAB  160

typedef struct {
    int      minw;                   /* thinnest black, px (at 5616 wide)    */
    int      rough;                  /* how far the edge wanders, tenths     */
    uint32_t gate;                   /* seed of the gate's shape             */
    uint32_t shot;                   /* seed of this photo's placement       */
    int      shift;                  /* how far the film may sit off centre, */
                                     /* px: one side wider, the other thinner */
                                     /* or gone (0 = centred)                 */
    int      soft;                   /* black to picture over this many px    */
                                     /* (a scan's slightly blurred edge);     */
                                     /* 0 = 5, 1..50                          */
    int      thin;                   /* solid black never thinner than this,  */
                                     /* px, however far it shifts (0: a side  */
                                     /* may vanish, as in betas 21-23)        */
} ld_frame_cfg;

typedef struct {
    int      w, h;
    int16_t *t, *b, *l, *r;          /* edge's distance from each side, Q4 px */
    int      bt, bb, bl, br;         /* rows / columns from each side to do  */
    int      rq;                     /* corner radius, Q4 px                 */
    int      soft;                   /* half width of the soft edge, Q4 px   */
    int      nd;                     /* entries in g                          */
    int      black;                  /* level of the border                   */
    int      lo, hi;                 /* thinnest and widest edge, Q4 px       */
    uint16_t g[LD_FR_TAB];           /* picture's weight (Q8) by distance in  */
                                     /* from -soft, steps of 1/4 px           */
} ld_frame;

/* memory ld_frame_init needs for a w x h picture */
size_t ld_frame_bytes(int w, int h);

/* Shape the border for a w x h picture. `mem` holds ld_frame_bytes(w, h). */
void ld_frame_init(ld_frame *F, int16_t *mem, int w, int h, const ld_frame_cfg *c);

/*
 * Draw it on `n` rows starting at row `y0`, in place: 3 bytes a pixel,
 * R, G, B or (ycc = 1) Y, Cb, Cr with chroma + 128.
 */
void ld_frame_rows(const ld_frame *F, uint8_t *px, int y0, int n, int width, int ycc);

/*
 * How much of the picture the border keeps at pixel (x, y): 0 (black) to
 * 256 (untouched), the weight ld_frame_rows uses. Pixels outside the bands
 * ld_frame_rows touches are always 256.
 */
int ld_frame_weight(const ld_frame *F, int x, int y);

/* does row y / column x lie in a band the border may touch */
static inline int ld_frame_near(const ld_frame *F, int x, int y)
{
    return y < F->bt || y >= F->h - F->bb || x < F->bl || x >= F->w - F->br;
}

#endif
