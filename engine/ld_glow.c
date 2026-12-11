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
#define WC 16                                   /* wide cells: 16 x 16 px  */
#define WIDE_PASSES 7                           /* [1 2 1] passes on 16 px: sigma ~1.9 cells, ~30 px */
#define RING 16                                 /* rows kept of each rolling grid */

static void grids(int w, int h, int *fw, int *fh, int *cw, int *ch, int *ww, int *wh)
{
    *fw = (w + FC - 1) / FC; *fh = (h + FC - 1) / FC;
    *cw = (*fw + 1) / 2;     *ch = (*fh + 1) / 2;
    *ww = (*fw + 3) / 4;     *wh = (*fh + 3) / 4;
}

size_t ld_glow_bytes(int w, int h)
{
    int fw, fh, cw, ch, ww, wh;
    grids(w, h, &fw, &fh, &cw, &ch, &ww, &wh);
    return 2 * (size_t)fw + 4 * (size_t)ww                 /* row sums, wide sums */
         + (size_t)ww * wh + (size_t)wh                    /* the wide grid, its bands */
         + 3 * (size_t)fw + (size_t)cw                     /* raw rows, a coarse row */
         + 2 * (size_t)RING * fw + 3 * (size_t)RING * cw   /* the rolling grids */
         + 64;
}

void ld_glow_begin(ld_glow *G, void *mem, int w, int h, int thr, ld_glow_rowfn rowfn, void *ctx)
{
    uint8_t *m = (uint8_t *)mem;
    int v;
    memset(G, 0, sizeof *G);
    G->w = w; G->h = h;
    G->rowfn = rowfn; G->ctx = ctx;
    grids(w, h, &G->fw, &G->fh, &G->cw, &G->ch, &G->ww, &G->wh);
    G->thr = thr < 1 ? 41 : thr > 99 ? 4055 : thr * 4096 / 100;
    m = (uint8_t *)(((uintptr_t)m + 3) & ~(uintptr_t)3);
    G->wsum = (uint32_t *)m;        m += 4 * (size_t)G->ww;
    G->row = (uint16_t *)m;         m += 2 * (size_t)G->fw;
    G->c2 = m;                      m += (size_t)G->ww * G->wh;
    G->band = m;                    m += G->wh;
    G->raw = m;                     m += G->fw;
    G->rawprev = m;                 m += G->fw;
    G->rawm = m;                    m += G->fw;
    G->base = m;                    m += G->cw;
    G->fH = m;                      m += (size_t)RING * G->fw;
    G->fS = m;                      m += (size_t)RING * G->fw;
    G->bH = m;                      m += (size_t)RING * G->cw;
    G->pH = m;                      m += (size_t)RING * G->cw;
    G->p2 = m;
    memset(G->row, 0, (size_t)G->fw * sizeof(uint16_t));
    memset(G->wsum, 0, (size_t)G->ww * sizeof(uint32_t));
    memset(G->band, 0, G->wh);
    for (v = 0; v < 256; v++) {                 /* ((light - thr) / (1 - thr))^2, 0..255 */
        int e = (int)lin8[v] - G->thr;
        int t = e > 0 ? e * 255 / (4096 - G->thr) : 0;
        if (t > 255) t = 255;
        G->src[v] = (uint8_t)((t * t + 127) / 255);
    }
    G->cur_y = -1;
}

/* the source of one measured row added into the 4 px cell sums */
static void add_row(const uint8_t *S, uint16_t *r, const uint32_t *words, int pairs)
{
    int p;
    for (p = 0; p < pairs; p++) {
        uint32_t wv = words[p];
        int s = S[(wv >> 8) & 0xFF] + S[wv >> 24];
        if (s) r[p >> 1] += (uint16_t)s;        /* 2 pairs = 4 px a cell */
    }
}

/* the sums of a 4 px cell row (8 samples a cell) into its values; 1 if any */
static int cell_row(uint16_t *r, uint8_t *out, int fw)
{
    int j, any = 0;
    for (j = 0; j < fw; j++) {
        int v = (r[j] + 4) >> 3;
        out[j] = (uint8_t)(v > 255 ? 255 : v);
        any |= v;
    }
    memset(r, 0, (size_t)fw * sizeof(uint16_t));
    return any != 0;
}

void ld_glow_row(ld_glow *G, const uint32_t *words, int y)
{
    int p, pairs = G->w / 2, j;
    if (!(y % LD_GLOW_KEY)) {                   /* the key, as in beta 27 */
        int32_t ls = 0;
        uint32_t n = 0;
        for (p = 0; p < pairs; p += LD_GLOW_KEY / 2) { ls += lg8[(words[p] >> 8) & 0xFF]; n++; }
        G->lsum += ls; G->nsum += n;
    }
    add_row(G->src, G->row, words, pairs);
    if ((y % FC) == FC - 2 || y + 2 >= G->h) {  /* last measured row of this cell row */
        int fj = y / FC, b = fj / 4, last = fj == G->fh - 1;
        uint8_t *fr = G->rawm;
        if (cell_row(G->row, fr, G->fw)) G->band[b] = 1;
        for (j = 0; j < G->fw; j++) {           /* the 16 px grid: 4 x 4 fine cells */
            G->wsum[j >> 2] += fr[j];
            if (fr[j]) G->nhot++;
        }
        G->wrows++;
        if ((fj & 3) == 3 || last) {            /* any light in a wide cell keeps it above 0 */
            uint8_t *wr = G->c2 + (size_t)b * G->ww;
            for (j = 0; j < G->ww; j++) {
                int n = (j * 4 + 4 <= G->fw ? 4 : G->fw - j * 4) * G->wrows;
                int v = (int)((G->wsum[j] + (uint32_t)n - 1) / (uint32_t)n);
                wr[j] = (uint8_t)(v > 255 ? 255 : v);
            }
            memset(G->wsum, 0, (size_t)G->ww * sizeof(uint32_t));
            G->wrows = 0;
        }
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

/* [1 2 1] / 4 down a column of three rows, as spread8 does */
static void vrow(uint8_t *out, const uint8_t *up, const uint8_t *mid, const uint8_t *dn, int n)
{
    int i;
    for (i = 0; i < n; i++) out[i] = (uint8_t)((up[i] + 2 * mid[i] + dn[i] + 2) >> 2);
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

static void rolling_reset(ld_glow *G)
{
    G->raw_next = 0; G->f_done = 0; G->c_done = 0; G->cur_y = -1;
}

void ld_glow_end(ld_glow *G)
{
    G->any = G->nhot > 0;
    if (G->any) spread_grid(G->c2, G->ww, G->wh, WIDE_PASSES);   /* ~30 px */
    G->key_lg = G->nsum ? G->lsum / (int32_t)G->nsum : -13 * 256;
    G->key_q12 = exp2_q12(G->key_lg);
    rolling_reset(G);
}

/*
 * The 4 px and 8 px grids are not kept whole: the picture is coloured top
 * down, and the rows below the one being coloured are still as shot, so
 * their few rows ahead are measured again as needed and spread on the go,
 * to the same values the whole grids had. Bands without light are not read.
 */
#define FROW(r) (G->fH + (size_t)(((r) < 0 ? 0 : (r)) % RING) * G->fw)
#define BROW(r) (G->bH + (size_t)(((r) < 0 ? 0 : (r)) % RING) * G->cw)
#define PROW(r) (G->pH + (size_t)(((r) < 0 ? 0 : (r)) % RING) * G->cw)

static void raw_row(ld_glow *G, int j, uint8_t *out)
{
    int y;
    if (!G->band[j / 4]) { memset(out, 0, G->fw); return; }
    for (y = j * FC; y < j * FC + FC && y < G->h; y += LD_GLOW_STEP)
        add_row(G->src, G->row, G->rowfn(G->ctx, y), G->w / 2);
    cell_row(G->row, out, G->fw);
}

static void push_p1(ld_glow *G, int m)          /* pass 1 row m is ready, spread across */
{
    spread8(PROW(m), G->cw, 1);
    if (m >= 1) {
        vrow(G->p2 + (size_t)((m - 1) % RING) * G->cw, PROW(m - 2), PROW(m - 1), PROW(m), G->cw);
        G->c_done = m;
    }
    if (m == G->ch - 1) {
        vrow(G->p2 + (size_t)(m % RING) * G->cw, PROW(m - 1), PROW(m), PROW(m), G->cw);
        G->c_done = G->ch;
    }
}

static void push_base(ld_glow *G, int k)        /* coarse source row k into the 2-pass spread */
{
    memcpy(BROW(k), G->base, G->cw);
    spread8(BROW(k), G->cw, 1);
    if (k >= 1) {
        vrow(PROW(k - 1), BROW(k - 2), BROW(k - 1), BROW(k), G->cw);
        push_p1(G, k - 1);
    }
    if (k == G->ch - 1) {
        vrow(PROW(k), BROW(k - 1), BROW(k), BROW(k), G->cw);
        push_p1(G, k);
    }
}

static void push_raw(ld_glow *G)
{
    int j = G->raw_next++, i, last = j == G->fh - 1;
    uint8_t *raw = G->raw;
    raw_row(G, j, raw);
    memcpy(FROW(j), raw, G->fw);                /* 4 px: one pass, ~3 px */
    spread8(FROW(j), G->fw, 1);
    if (j >= 1) {
        vrow(G->fS + (size_t)((j - 1) % RING) * G->fw, FROW(j - 2), FROW(j - 1), FROW(j), G->fw);
        G->f_done = j;
    }
    if (last) {
        vrow(G->fS + (size_t)(j % RING) * G->fw, FROW(j - 1), FROW(j), FROW(j), G->fw);
        G->f_done = G->fh;
    }
    if ((j & 1) || last) {                      /* 8 px: the mean of 2 x 2 fine cells */
        const uint8_t *a = (j & 1) ? G->rawprev : raw, *b = raw;
        for (i = 0; i < G->cw; i++) {
            int i2 = 2 * i + 1 < G->fw ? 2 * i + 1 : 2 * i;
            G->base[i] = (uint8_t)((a[2 * i] + a[i2] + b[2 * i] + b[i2] + 2) >> 2);
        }
        push_base(G, j / 2);
    } else memcpy(G->rawprev, raw, G->fw);
}

/* the grid rows and the weight between them at y (as grid_at's rows) */
static void rows_at(int y, int cell, int gh, int *j0, int *j1, int *fy)
{
    int gy = (2 * y - cell + 1) * 128 / cell;
    if (gy < 0) gy = 0;
    *j0 = gy >> 8; *fy = gy & 255;
    if (*j0 >= gh - 1) { *j0 = gh - 1; *fy = 0; }
    *j1 = *j0 + 1 < gh ? *j0 + 1 : *j0;
}

static void glow_line(ld_glow *G, int y)
{
    int j0, j1, k0, k1;
    if (y < G->cur_y) rolling_reset(G);         /* not expected: rows come top down */
    rows_at(y, FC, G->fh, &j0, &j1, &G->ffy);
    rows_at(y, CC, G->ch, &k0, &k1, &G->cfy);
    while ((G->f_done <= j1 || G->c_done <= k1) && G->raw_next < G->fh) push_raw(G);
    G->fr0 = G->fS + (size_t)(j0 % RING) * G->fw; G->fr1 = G->fS + (size_t)(j1 % RING) * G->fw;
    G->cr0 = G->p2 + (size_t)(k0 % RING) * G->cw; G->cr1 = G->p2 + (size_t)(k1 % RING) * G->cw;
    G->cur_y = y;
}

static inline int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

/* bilinear between two grid rows, cells `cell` px wide, at x: the value x 256 */
static inline int rows_mix(const uint8_t *r0, const uint8_t *r1, int gw, int cell, int x2, int fy)
{
    int gx = (x2 - cell + 1) * 128 / cell, i0, i1, fx;
    if (gx < 0) gx = 0;
    i0 = gx >> 8; fx = gx & 255;
    if (i0 >= gw - 1) { i0 = gw - 1; fx = 0; }
    i1 = i0 + 1 < gw ? i0 + 1 : i0;
    return ((r0[i0] * (256 - fx) + r0[i1] * fx) * (256 - fy) + (r1[i0] * (256 - fx) + r1[i1] * fx) * fy) >> 8;
}

/* bilinear on a whole grid of cells `cell` px wide, at (x, y): the value x 256 */
static inline int grid_at(const uint8_t *g, int gw, int gh, int cell, int x2, int y2)
{
    int j0, j1, fy;
    rows_at(y2 / 2, cell, gh, &j0, &j1, &fy);
    return rows_mix(g + (size_t)j0 * gw, g + (size_t)j1 * gw, gw, cell, x2, fy);
}

void ld_glow_span(ld_glow *G, uint32_t *words, int x0, int pairs, int y, int amount)
{
    int p, kr, kg, kb, jc, wide;
    const uint8_t *S = G->src;
    if (!G->any || amount <= 0) return;
    if (amount > 100) amount = 100;
    if (y != G->cur_y) glow_line(G, y);         /* every row, before it is coloured */
    /* added light, Q12 = g (0..255) x dark (0..256) x amount/25 x tint; kr in 1/65536 */
    kr = amount * 16448 / 100;                  /* 4096 x 65536 / (255 x 256 x 25) = 164.48 */
    kg = kr * 42 / 100;
    kb = kr * 15 / 100;
    jc = y / WC;
    for (p = 0; p < pairs; p++) {
        int x = x0 + 2 * p, k, mix[2], any = 0;
        uint32_t wv;
        int U, V, Yv[2], r[2], g[2], bb[2];
        if (!(p & 3)) {                         /* each 8 px stretch: anything about it? */
            int ic = x / WC, a0 = ic > 0 ? ic - 1 : ic, a1 = ic + 1 < G->ww ? ic + 1 : ic;
            int b0 = jc > 0 ? jc - 1 : jc, b1 = jc + 1 < G->wh ? jc + 1 : jc;
            const uint8_t *q0 = G->c2 + (size_t)b0 * G->ww, *q1 = G->c2 + (size_t)jc * G->ww, *q2 = G->c2 + (size_t)b1 * G->ww;
            wide = q0[a0] | q0[ic] | q0[a1] | q1[a0] | q1[ic] | q1[a1] | q2[a0] | q2[ic] | q2[a1];
            if (!wide) { p += 3; continue; }
        }
        wv = words[p];
        Yv[0] = (wv >> 8) & 0xFF; Yv[1] = wv >> 24;
        if (glow_dark[Yv[0]] == 0 && glow_dark[Yv[1]] == 0) continue;   /* bright: nothing shows */
        {
            int x2 = 2 * x + 1;                     /* the pair's centre, doubled */
            int m = 154 * rows_mix(G->fr0, G->fr1, G->fw, FC, x2, G->ffy)
                  + 82 * rows_mix(G->cr0, G->cr1, G->cw, CC, x2, G->cfy)
                  + 20 * grid_at(G->c2, G->ww, G->wh, WC, x2, 2 * y);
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
