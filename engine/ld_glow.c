/*
 * ld_glow.c - halation and a scanner's exposure for lutdev (beta 27).
 * See ld_glow.h. Integers only: the tables are made by
 * tools/gen_glow_tab.py, so the camera needs no float maths.
 * GPL v2.
 */
#include <string.h>
#include "ld_glow.h"
#include "ld_glow_tab.h"

#define CELL      (1 << LD_GLOW_SH)
#define HALF      (CELL / 2)

size_t ld_glow_bytes(int w, int h)
{
    int gw = (w + CELL - 1) >> LD_GLOW_SH, gh = (h + CELL - 1) >> LD_GLOW_SH;
    return ((size_t)gw * gh + 4) * sizeof(uint32_t);
}

void ld_glow_begin(ld_glow *G, void *mem, int w, int h, int thr)
{
    memset(G, 0, sizeof *G);
    G->w = w; G->h = h;
    G->gw = (w + CELL - 1) >> LD_GLOW_SH;
    G->gh = (h + CELL - 1) >> LD_GLOW_SH;
    G->thr = thr < 1 ? 41 : thr > 99 ? 4055 : thr * 4096 / 100;
    G->acc = (uint32_t *)mem;
    memset(G->acc, 0, (size_t)G->gw * G->gh * sizeof(uint32_t));
}

void ld_glow_row(ld_glow *G, const uint32_t *words, int y)
{
    uint32_t *cells = G->acc + (size_t)(y >> LD_GLOW_SH) * G->gw;
    int x, thr = G->thr;
    int32_t ls = 0;
    uint32_t hot = 0, n = 0;
    for (x = 0; x < G->w; x += LD_GLOW_STEP) {
        int yv = (words[x >> 1] >> 8) & 0xFF;          /* Y0 of the pair */
        int l = lin8[yv];
        ls += lg8[yv];
        if (l > thr) { cells[x >> LD_GLOW_SH] += (uint32_t)(l - thr); hot++; }
        n++;
    }
    G->lsum += ls; G->nsum += n; G->nhot += hot;
}

/* [1 2 1] / 4 along n values `stride` apart, edges held */
static void spread(uint32_t *v, int n, int stride)
{
    uint32_t prev = v[0], cur;
    int i;
    for (i = 0; i < n; i++) {
        uint32_t next = v[(i + 1 < n ? i + 1 : i) * stride];
        cur = v[i * stride];
        v[i * stride] = (prev + 2 * cur + next + 2) >> 2;
        prev = cur;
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
    int i, j, k, per = (CELL / LD_GLOW_STEP) * (CELL / LD_GLOW_STEP);
    uint32_t top = 0, n = (uint32_t)G->gw * G->gh;
    for (i = 0; i < (int)n; i++) G->acc[i] /= (uint32_t)per;
    for (k = 0; k < 2; k++) {
        for (j = 0; j < G->gh; j++) spread(G->acc + (size_t)j * G->gw, G->gw, 1);
        for (i = 0; i < G->gw; i++) spread(G->acc + i, G->gh, G->gw);
    }
    for (i = 0; i < (int)n; i++) {
        if (G->acc[i] < 8) G->acc[i] = 0;              /* under 0.002 of white: not worth the pixels' time */
        if (G->acc[i] > top) top = G->acc[i];
    }
    G->any = top > 4;                                  /* about 0.001 of white */
    G->key_lg = G->nsum ? G->lsum / (int32_t)G->nsum : -13 * 256;
    G->key_q12 = exp2_q12(G->key_lg);
}

/* the spread grid at grid row i, column j, edges held */
static inline int cellv(const ld_glow *G, int i, int j)
{
    if (i < 0) i = 0;
    if (i >= G->gh) i = G->gh - 1;
    if (j < 0) j = 0;
    if (j >= G->gw) j = G->gw - 1;
    return (int)G->acc[(size_t)i * G->gw + j];
}

static inline int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

void ld_glow_span(const ld_glow *G, uint32_t *words, int x0, int pairs, int y, int amount)
{
    int i0, fy, p, seg = -99, a = 0, b = 0, thr = G->thr;
    int kr, kg, kb;                                    /* amount x tint, Q10 */
    if (!G->any || amount <= 0) return;
    i0 = (y - HALF) >> LD_GLOW_SH;                     /* the grid rows about y */
    fy = (y - HALF - (i0 << LD_GLOW_SH)) * (256 / CELL);
    kr = amount * 1024 / 100;
    kg = amount * 287 / 100;                           /* 0.28 */
    kb = amount * 61 / 100;                            /* 0.06 */
    for (p = 0; p < pairs; p++) {
        int x = x0 + 2 * p, s = (x - HALF) >> LD_GLOW_SH, gl[2], k, any = 0;
        uint32_t wv;
        int U, V, Yv[2], r[2], g[2], bb[2];
        if (s != seg) {                                /* a new stretch between cell centres */
            seg = s;
            a = (cellv(G, i0, s) * (256 - fy) + cellv(G, i0 + 1, s) * fy) >> 8;
            b = (cellv(G, i0, s + 1) * (256 - fy) + cellv(G, i0 + 1, s + 1) * fy) >> 8;
        }
        if (!a && !b) {                                /* nothing here: on to the next stretch */
            int next = ((s + 1) << LD_GLOW_SH) + HALF; /* first x of the next stretch */
            int skip = (next - x) / 2 - 1;
            if (skip > 0) p += skip;
            continue;
        }
        wv = words[p];
        U = (int8_t)(wv & 0xFF); V = (int8_t)((wv >> 16) & 0xFF);
        Yv[0] = (wv >> 8) & 0xFF; Yv[1] = wv >> 24;
        for (k = 0; k < 2; k++) {
            int t = (x + k - HALF) - (s << LD_GLOW_SH);    /* 0..32 within the stretch */
            int glow = a + (((b - a) * t) >> LD_GLOW_SH);
            int own = (int)lin8[Yv[k]] - thr;
            if (own > 0) glow -= own;                  /* a highlight does not light itself */
            gl[k] = glow > 0 ? glow : 0;
            any |= gl[k];
        }
        if (!any) continue;
        for (k = 0; k < 2; k++) {
            int R = clamp8(Yv[k] + ((1436 * V + 512) >> 10));
            int Gc = clamp8(Yv[k] - ((352 * U + 731 * V + 512) >> 10));
            int B = clamp8(Yv[k] + ((1815 * U + 512) >> 10));
            if (gl[k]) {
                int lr = lin8[R] + ((gl[k] * kr) >> 10);
                int lgc = lin8[Gc] + ((gl[k] * kg) >> 10);
                int lb = lin8[B] + ((gl[k] * kb) >> 10);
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
