/*
 * ld_glow.c - halation and a scanner's exposure for lutdev (1.0.1).
 * See ld_glow.h. Integers only: the tables are made by
 * tools/gen_glow_tab.py, so the camera needs no float maths.
 * GPL v2.
 */
#include <string.h>
#include "ld_glow.h"
#include "ld_glow_tab.h"

#define FC 4                                    /* fine cells: 4 x 4 px    */
#define CC 8                                    /* coarse cells: 8 x 8 px  */
#define WIDE_PASSES 28                          /* [1 2 1] passes: sigma ~3.7 cells, ~30 px */

static void grids(int w, int h, int *fw, int *fh, int *cw, int *ch)
{
    *fw = (w + FC - 1) / FC; *fh = (h + FC - 1) / FC;
    *cw = (w + CC - 1) / CC; *ch = (h + CC - 1) / CC;
}

size_t ld_glow_bytes(int w, int h)
{
    int fw, fh, cw, ch;
    grids(w, h, &fw, &fh, &cw, &ch);
    return (size_t)fw * fh + 2 * (size_t)cw * ch + (size_t)fw * sizeof(uint16_t) + 64;
}

void ld_glow_begin(ld_glow *G, void *mem, int w, int h, int thr)
{
    uint8_t *m = (uint8_t *)mem;
    int v;
    memset(G, 0, sizeof *G);
    G->w = w; G->h = h;
    grids(w, h, &G->fw, &G->fh, &G->cw, &G->ch);
    G->thr = thr < 1 ? 41 : thr > 99 ? 4055 : thr * 4096 / 100;
    G->row = (uint16_t *)(((uintptr_t)m + 3) & ~(uintptr_t)3);
    G->f = (uint8_t *)(G->row + G->fw);
    G->c1 = G->f + (size_t)G->fw * G->fh;
    G->c2 = G->c1 + (size_t)G->cw * G->ch;
    memset(G->row, 0, (size_t)G->fw * sizeof(uint16_t));
    for (v = 0; v < 256; v++) {                 /* ((light - thr) / (1 - thr))^2, 0..255 */
        int e = (int)lin8[v] - G->thr;
        int t = e > 0 ? e * 255 / (4096 - G->thr) : 0;
        if (t > 255) t = 255;
        G->src[v] = (uint8_t)((t * t + 127) / 255);
    }
}

void ld_glow_row(ld_glow *G, const uint32_t *words, int y)
{
    const uint8_t *S = G->src;
    uint16_t *r = G->row;
    int p, pairs = G->w / 2, j;
    if (!(y % LD_GLOW_KEY)) {                   /* the key, as in beta 27 */
        int32_t ls = 0;
        uint32_t n = 0;
        for (p = 0; p < pairs; p += LD_GLOW_KEY / 2) { ls += lg8[(words[p] >> 8) & 0xFF]; n++; }
        G->lsum += ls; G->nsum += n;
    }
    for (p = 0; p < pairs; p++) {               /* the source, cell by cell */
        uint32_t wv = words[p];
        int s = S[(wv >> 8) & 0xFF] + S[wv >> 24];
        if (s) r[p >> 1] += (uint16_t)s;        /* 2 pairs = 4 px a cell */
    }
    if ((y % FC) == FC - 2 || y + 2 >= G->h) {  /* last measured row of this cell row: 8 samples */
        uint8_t *fr = G->f + (size_t)(y / FC) * G->fw;
        for (j = 0; j < G->fw; j++) {
            int v = (r[j] + 4) >> 3;
            fr[j] = (uint8_t)(v > 255 ? 255 : v);
            if (v) G->nhot++;
        }
        memset(r, 0, (size_t)G->fw * sizeof(uint16_t));
    }
}

/* [1 2 1] / 4 along n bytes `stride` apart, edges held */
static void spread8(uint8_t *v, int n, int stride)
{
    int prev = v[0], cur, i;
    for (i = 0; i < n; i++) {
        int next = v[(i + 1 < n ? i + 1 : i) * stride];
        cur = v[i * stride];
        v[i * stride] = (uint8_t)((prev + 2 * cur + next + 2) >> 2);
        prev = cur;
    }
}

static void spread_grid(uint8_t *g, int gw, int gh, int passes)
{
    int k, i, j;
    for (k = 0; k < passes; k++) {
        for (j = 0; j < gh; j++) spread8(g + (size_t)j * gw, gw, 1);
        for (i = 0; i < gw; i++) spread8(g + i, gh, gw);
    }
}

/* 2^(q / 256) in Q12, q a log2 in Q8 */
static int exp2_q12(int32_t q)
{
    int32_t i = q >> 8;                                /* floor, also below 0 */
    uint32_t m = exp2q[q & 255];                       /* 2^frac, Q16 */
    int sh = i - 4;                                    /* Q16 * 2^i -> Q12 */
    if (sh >= 0) return sh > 14 ? 0x7fffffff : (int)(m << sh);
    return -sh > 31 ? 0 : (int)(m >> -sh);
}

void ld_glow_end(ld_glow *G)
{
    int i, j;
    G->any = G->nhot > 0;
    if (G->any) {
        for (j = 0; j < G->ch; j++)             /* the 8 px grid: the mean of 2 x 2 fine cells */
            for (i = 0; i < G->cw; i++) {
                int i2 = 2 * i + 1 < G->fw ? 2 * i + 1 : 2 * i, j2 = 2 * j + 1 < G->fh ? 2 * j + 1 : 2 * j;
                const uint8_t *a = G->f + (size_t)(2 * j) * G->fw, *b = G->f + (size_t)j2 * G->fw;
                G->c1[(size_t)j * G->cw + i] = (uint8_t)((a[2 * i] + a[i2] + b[2 * i] + b[i2] + 2) >> 2);
            }
        memcpy(G->c2, G->c1, (size_t)G->cw * G->ch);
        spread_grid(G->f, G->fw, G->fh, 1);     /* ~3 px  */
        spread_grid(G->c1, G->cw, G->ch, 2);    /* ~8 px  */
        spread_grid(G->c2, G->cw, G->ch, WIDE_PASSES);   /* ~30 px */
    }
    G->key_lg = G->nsum ? G->lsum / (int32_t)G->nsum : -13 * 256;
    G->key_q12 = exp2_q12(G->key_lg);
}

static inline int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

/* bilinear on a grid of cells `cell` px wide, at (x, y): the value x 256 */
static inline int grid_at(const uint8_t *g, int gw, int gh, int cell, int x2, int y2)
{
    /* x2, y2: twice the pixel position, so pair centres are exact */
    int gx = (x2 - cell + 1) * 128 / cell, gy = (y2 - cell + 1) * 128 / cell;   /* in 1/256 cells, from cell centres */
    int i0, j0, fx, fy, i1, j1;
    const uint8_t *r0, *r1;
    if (gx < 0) gx = 0;
    if (gy < 0) gy = 0;
    i0 = gx >> 8; j0 = gy >> 8; fx = gx & 255; fy = gy & 255;
    if (i0 >= gw - 1) { i0 = gw - 1; fx = 0; }
    if (j0 >= gh - 1) { j0 = gh - 1; fy = 0; }
    i1 = i0 + 1 < gw ? i0 + 1 : i0; j1 = j0 + 1 < gh ? j0 + 1 : j0;
    r0 = g + (size_t)j0 * gw; r1 = g + (size_t)j1 * gw;
    return ((r0[i0] * (256 - fx) + r0[i1] * fx) * (256 - fy) + (r1[i0] * (256 - fx) + r1[i1] * fx) * fy) >> 8;
}

void ld_glow_span(const ld_glow *G, uint32_t *words, int x0, int pairs, int y, int amount)
{
    int p, kr, kg, kb, jc, wide;
    const uint8_t *S = G->src;
    if (!G->any || amount <= 0) return;
    if (amount > 100) amount = 100;
    /* added light, Q12 = g (0..255) x dark (0..256) x amount/25 x tint; kr in 1/65536 */
    kr = amount * 16448 / 100;                  /* 4096 x 65536 / (255 x 256 x 25) = 164.48 */
    kg = kr * 42 / 100;
    kb = kr * 15 / 100;
    jc = y / CC;
    for (p = 0; p < pairs; p++) {
        int x = x0 + 2 * p, k, mix[2], any = 0;
        uint32_t wv;
        int U, V, Yv[2], r[2], g[2], bb[2];
        if (!(p & 3)) {                         /* each 8 px stretch: anything about it? */
            int ic = x / CC, a0 = ic > 0 ? ic - 1 : ic, a1 = ic + 1 < G->cw ? ic + 1 : ic;
            int b0 = jc > 0 ? jc - 1 : jc, b1 = jc + 1 < G->ch ? jc + 1 : jc;
            const uint8_t *q0 = G->c2 + (size_t)b0 * G->cw, *q1 = G->c2 + (size_t)jc * G->cw, *q2 = G->c2 + (size_t)b1 * G->cw;
            wide = q0[a0] | q0[ic] | q0[a1] | q1[a0] | q1[ic] | q1[a1] | q2[a0] | q2[ic] | q2[a1];
            if (!wide) { p += 3; continue; }
        }
        wv = words[p];
        Yv[0] = (wv >> 8) & 0xFF; Yv[1] = wv >> 24;
        if (glow_dark[Yv[0]] == 0 && glow_dark[Yv[1]] == 0) continue;   /* bright: nothing shows */
        {
            int x2 = 2 * x + 1, y2 = 2 * y;         /* the pair's centre, doubled */
            int m = 154 * grid_at(G->f, G->fw, G->fh, FC, x2, y2)
                  + 82 * grid_at(G->c1, G->cw, G->ch, CC, x2, y2)
                  + 20 * grid_at(G->c2, G->cw, G->ch, CC, x2, y2);
            m >>= 16;                               /* 0..255 */
            for (k = 0; k < 2; k++) {
                int gv = m - S[Yv[k]];              /* nothing on the light itself */
                mix[k] = gv > 0 ? gv * glow_dark[Yv[k]] : 0;    /* 0..65280 */
                any |= mix[k];
            }
        }
        if (!any) continue;
        U = (int8_t)(wv & 0xFF); V = (int8_t)((wv >> 16) & 0xFF);
        for (k = 0; k < 2; k++) {
            int R = clamp8(Yv[k] + ((1436 * V + 512) >> 10));
            int Gc = clamp8(Yv[k] - ((352 * U + 731 * V + 512) >> 10));
            int B = clamp8(Yv[k] + ((1815 * U + 512) >> 10));
            if (mix[k]) {
                int lr = lin8[R] + (int)(((uint32_t)mix[k] * (uint32_t)kr) >> 16);
                int lgc = lin8[Gc] + (int)(((uint32_t)mix[k] * (uint32_t)kg) >> 16);
                int lb = lin8[B] + (int)(((uint32_t)mix[k] * (uint32_t)kb) >> 16);
                R = enc[lr > 4096 ? 4096 : lr];
                Gc = enc[lgc > 4096 ? 4096 : lgc];
                B = enc[lb > 4096 ? 4096 : lb];
            }
            r[k] = R; g[k] = Gc; bb[k] = B;
        }
        {
            int y0 = clamp8((306 * r[0] + 601 * g[0] + 117 * bb[0] + 512) >> 10);
            int y1 = clamp8((306 * r[1] + 601 * g[1] + 117 * bb[1] + 512) >> 10);
            int cb = (-173 * (r[0] + r[1]) - 339 * (g[0] + g[1]) + 512 * (bb[0] + bb[1]) + 1024) >> 11;
            int cr = (512 * (r[0] + r[1]) - 429 * (g[0] + g[1]) - 83 * (bb[0] + bb[1]) + 1024) >> 11;
            cb = cb < -128 ? -128 : cb > 127 ? 127 : cb;
            cr = cr < -128 ? -128 : cr > 127 ? 127 : cr;
            words[p] = (uint32_t)(uint8_t)cb | (uint32_t)y0 << 8 | (uint32_t)(uint8_t)cr << 16 | (uint32_t)y1 << 24;
        }
    }
}

/* log2 of a positive Q12 value, Q8 */
static int log2_q12(uint32_t v)
{
    int e = 0;
    if (!v) return -13 * 256;
    while (v >= 8192) { v >>= 1; e++; }
    while (v < 4096) { v <<= 1; e--; }
    return e * 256 + log2m[(v - 4096) >> 4];
}

int ld_glow_scan_ev(const ld_glow *G, int target, int max_tenths)
{
    int d, t;
    if (target <= 0 || !G->nsum) return 0;
    d = log2_q12((uint32_t)target * 4096u / 100u) - G->key_lg;   /* stops, Q8 */
    t = (d * 10 + 128) >> 8;                           /* tenths, rounded */
    if (max_tenths > LD_GLOW_EVMAX) max_tenths = LD_GLOW_EVMAX;
    if (t < 1) return 0;                               /* a twentieth of a stop or less: leave it */
    return t > max_tenths ? max_tenths : t;
}

const uint8_t *ld_glow_exposure(int ev_tenths)
{
    if (ev_tenths < 0) ev_tenths = 0;
    if (ev_tenths > LD_GLOW_EVMAX) ev_tenths = LD_GLOW_EVMAX;
    return expo + 256 * ev_tenths;
}

void ld_glow_expose_lut(ld_lut *dst, const ld_lut *src, int ev_tenths)
{
    const uint8_t *E = ld_glow_exposure(ev_tenths);
    int c, v;
    if (dst != src) *dst = *src;
    for (c = 0; c < 3; c++)
        for (v = 0; v < 256; v++) dst->ix[c][v] = src->ix[c][E[v]];
}
