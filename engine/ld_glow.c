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
         + 2 * ((size_t)fw + cw + ww + 3) + (size_t)ww   /* a row of each grid blended, the live map */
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
    G->p2 = m;                      m += (size_t)RING * G->cw;
    m = (uint8_t *)(((uintptr_t)m + 1) & ~(uintptr_t)1);
    G->vf = (uint16_t *)m;          m += 2 * ((size_t)G->fw + 1);
    G->vc = (uint16_t *)m;          m += 2 * ((size_t)G->cw + 1);
    G->vw = (uint16_t *)m;          m += 2 * ((size_t)G->ww + 1);
    G->live = m;
    G->live_jc = -1;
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
    G->raw_next = 0; G->f_done = 0; G->c_done = 0; G->cur_y = -1; G->live_jc = -1;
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
    {
        /* the 16 px columns with anything about them (their 3 x 3 cells), once a band */
        int jc = y / WC, i, any = 0;
        if (jc != G->live_jc) {
            int b0 = jc > 0 ? jc - 1 : jc, b1 = jc + 1 < G->wh ? jc + 1 : jc;
            const uint8_t *q0 = G->c2 + (size_t)b0 * G->ww, *q1 = G->c2 + (size_t)jc * G->ww, *q2 = G->c2 + (size_t)b1 * G->ww;
            for (i = 0; i < G->ww; i++) {
                int a0 = i > 0 ? i - 1 : i, a1 = i + 1 < G->ww ? i + 1 : i;
                G->live[i] = (uint8_t)((q0[a0] | q0[i] | q0[a1] | q1[a0] | q1[i] | q1[a1] | q2[a0] | q2[i] | q2[a1]) != 0);
            }
            G->live_jc = jc;
        }
        for (i = 0; i < G->ww; i++) any |= G->live[i];
        G->line_any = any;
        /*
         * Each grid blended down to this row, once: a pair then only blends
         * across, and the sum is the same as the bilinear one (down then
         * across, the same products). One more value past the end, as the
         * last: the clamped edge needs no test.
         */
        if (any) {
            /*
             * Only about the live columns: the pairs of column ic read cells
             * 4ic-1 .. 4ic+4 (4 px), 2ic-1 .. 2ic+2 (8 px), ic-1 .. ic+1 (16 px).
             */
            int w0, w1, wfy, ffy = G->ffy, cfy = G->cfy;
            const uint8_t *g0, *g1, *f0 = G->fr0, *f1 = G->fr1, *c0 = G->cr0, *c1 = G->cr1;
            rows_at(y, WC, G->wh, &w0, &w1, &wfy);
            g0 = G->c2 + (size_t)w0 * G->ww; g1 = G->c2 + (size_t)w1 * G->ww;
            for (i = 0; i < G->ww; i++) {
                int a, b, k;
                if (!G->live[i]) continue;
                a = i - 1 < 0 ? 0 : i - 1; b = i + 1 < G->ww ? i + 1 : G->ww - 1;
                for (k = a; k <= b; k++) G->vw[k] = (uint16_t)(g0[k] * (256 - wfy) + g1[k] * wfy);
                a = 4 * i - 1 < 0 ? 0 : 4 * i - 1; b = 4 * i + 4 < G->fw ? 4 * i + 4 : G->fw - 1;
                for (k = a; k <= b; k++) G->vf[k] = (uint16_t)(f0[k] * (256 - ffy) + f1[k] * ffy);
                a = 2 * i - 1 < 0 ? 0 : 2 * i - 1; b = 2 * i + 2 < G->cw ? 2 * i + 2 : G->cw - 1;
                for (k = a; k <= b; k++) G->vc[k] = (uint16_t)(c0[k] * (256 - cfy) + c1[k] * cfy);
            }
            G->vf[G->fw] = G->vf[G->fw - 1];   /* the last cell's neighbour: itself */
            G->vc[G->cw] = G->vc[G->cw - 1];
            G->vw[G->ww] = G->vw[G->ww - 1];
        }
    }
}

/* v clamped to 0..255 for v in -256..511: clamp_t[v + 256] */
static uint8_t clamp_t[768];
static int clamp_ok;
static void clamp_init(void)
{
    int i;
    for (i = 0; i < 768; i++) clamp_t[i] = (uint8_t)(i < 256 ? 0 : i > 511 ? 255 : i - 256);
    clamp_ok = 1;
}

/* across one blended row: v at gx (cell index x 256), the value x 256 */
static inline int across(const uint16_t *v, int gx)
{
    int i = gx >> 8, f = gx & 255;
    return (v[i] * (256 - f) + v[i + 1] * f) >> 8;
}

/* one pixel of a pair with glow `mix` (0..65280) added in linear light: its R, G, B */
#define GLOW_PX(Yk, mixk, R, Gc, B) do {                                        \
        R = cl[(Yk) + dr]; Gc = cl[(Yk) - dg]; B = cl[(Yk) + db];               \
        if (mixk) {                                                             \
            uint32_t mx = (uint32_t)(mixk);                                     \
            int lr = lin8[R] + (int)((mx * (uint32_t)kr) >> 16);                \
            int lg = lin8[Gc] + (int)((mx * (uint32_t)kg) >> 16);               \
            int lb = lin8[B] + (int)((mx * (uint32_t)kb) >> 16);                \
            R = enc[lr > 4096 ? 4096 : lr];                                     \
            Gc = enc[lg > 4096 ? 4096 : lg];                                    \
            B = enc[lb > 4096 ? 4096 : lb];                                     \
        }                                                                       \
    } while (0)

void ld_glow_span(ld_glow *G, uint32_t *words, int x0, int pairs, int y, int amount)
{
    int p, kr, kg, kb, P0;
    const uint8_t *S, *live, *cl;
    const uint16_t *vf, *vc, *vw;
    if (!G->any || amount <= 0) return;
    if (amount > 100) amount = 100;
    if (!clamp_ok) clamp_init();
    if (y != G->cur_y) glow_line(G, y);         /* every row, before it is coloured */
    if (!G->line_any) return;
    /* added light, Q12 = g (0..255) x dark (0..256) x amount/25 x tint; kr in 1/65536 */
    kr = amount * 16448 / 100;                  /* 4096 x 65536 / (255 x 256 x 25) = 164.48 */
    kg = kr * 42 / 100;
    kb = kr * 15 / 100;
    /* all in locals: the stores into words[] need not make the compiler read G again */
    S = G->src; live = G->live; vf = G->vf; vc = G->vc; vw = G->vw; cl = clamp_t + 256;
    P0 = x0 / 2;                                /* the row's pair index of p = 0 */
    for (p = 0; p < pairs; p++) {
        int P = P0 + p, Y0, Y1, m, m0, m1;
        uint32_t wv;
        if (!(p & 3)) {                         /* each 8 px stretch: */
            int a, b, k, mf = 0, mc = 0, mw = 0;
            if (!live[P >> 3]) { p += 3; continue; }        /* nothing about it (16 px = 8 pairs) */
            /* the most any of its 4 pairs can get: each blend across is at most its larger end */
            a = 32 * P - 112; a = a > 0 ? a >> 8 : 0; b = ((32 * (P + 3) - 112) >> 8) + 1;
            for (k = a; k <= b; k++) if (vw[k] > mw) mw = vw[k];
            a = 128 * P - 64; a = a > 0 ? a >> 8 : 0; b = ((128 * (P + 3) - 64) >> 8) + 1;
            for (k = a; k <= b; k++) if (vf[k] > mf) mf = vf[k];
            a = 64 * P - 96; a = a > 0 ? a >> 8 : 0; b = ((64 * (P + 3) - 96) >> 8) + 1;
            for (k = a; k <= b; k++) if (vc[k] > mc) mc = vc[k];
            if ((154 * mf + 82 * mc + 20 * mw) >> 16 == 0) { p += 3; continue; }   /* rounds to nothing */
        }
        wv = words[p];
        Y0 = (wv >> 8) & 0xFF; Y1 = wv >> 24;
        if (glow_dark[Y0] == 0 && glow_dark[Y1] == 0) continue;   /* bright: nothing shows */
        {
            /* the pair's centre in each grid, cell x 256: (2x + 1 - cell + 1) x 128 / cell */
            int gf = 128 * P - 64, gc = 64 * P - 96, gw = 32 * P - 112;
            m = 154 * across(vf, gf > 0 ? gf : 0)
              + 82 * across(vc, gc > 0 ? gc : 0)
              + 20 * across(vw, gw > 0 ? gw : 0);
            m >>= 16;                               /* 0..255 */
        }
        m0 = m - S[Y0]; m0 = m0 > 0 ? m0 * glow_dark[Y0] : 0;   /* nothing on the light itself; 0..65280 */
        m1 = m - S[Y1]; m1 = m1 > 0 ? m1 * glow_dark[Y1] : 0;
        if (!(m0 | m1)) continue;
        {
            int U = (int8_t)(wv & 0xFF), V = (int8_t)((wv >> 16) & 0xFF);
            /* the pair's chroma, once: Y + these stay in -179..433 */
            int dr = (1436 * V + 512) >> 10, dg = (352 * U + 731 * V + 512) >> 10, db = (1815 * U + 512) >> 10;
            int r0, g0, b0, r1, g1, b1, y0, y1, cb, cr;
            GLOW_PX(Y0, m0, r0, g0, b0);
            GLOW_PX(Y1, m1, r1, g1, b1);
            /* weights summing to 1024 over 0..255: 0..255, nothing to clamp */
            y0 = (306 * r0 + 601 * g0 + 117 * b0 + 512) >> 10;
            y1 = (306 * r1 + 601 * g1 + 117 * b1 + 512) >> 10;
            cb = (-173 * (r0 + r1) - 339 * (g0 + g1) + 512 * (b0 + b1) + 1024) >> 11;
            cr = (512 * (r0 + r1) - 429 * (g0 + g1) - 83 * (b0 + b1) + 1024) >> 11;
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
