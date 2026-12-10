/*
 * ld_frame.c - a thin black film-scan border for lutdev. See ld_frame.h.
 *
 * Each side's edge is a profile: its distance in from that side of the
 * picture, one value per column (top, bottom) or row (left, right), in
 * 1/16 px. It is value noise in four octaves (long waves down to fine
 * teeth) plus a few dents and burrs, then lifted so that it never comes
 * closer to the side than `minw`: a smooth maximum, so the thinnest places
 * stay rounded, never cut flat. Corners are rounded like a film gate's.
 *
 * Per pixel: the distance in from the edge (the nearest side, or the
 * corner's arc), and a table by that distance giving how much of the
 * picture is kept: none (black), a soft ramp over a few pixels, then a
 * slight darkening just inside the edge, as on a scan. Grain is added
 * later by the encoder, over the border too.
 *
 * GPL v2.
 */
#include "ld_frame.h"
#include <string.h>

/* ---------------------------------------------------------- random ---- */

static uint32_t fr_rng(uint32_t *s)
{
    uint32_t t = (*s += 0x6D2B79F5u);
    t = (t ^ (t >> 15)) * (t | 1u);
    t ^= t + (t ^ (t >> 7)) * (t | 61u);
    return t ^ (t >> 14);
}

/* -1..1 in Q12 */
static int fr_rnd(uint32_t *s) { return (int)(fr_rng(s) >> 19) - 4096; }

static uint32_t fr_mix(uint32_t x)
{
    x ^= x >> 16; x *= 0x7FEB352Du;
    x ^= x >> 15; x *= 0x846CA68Bu;
    return x ^ (x >> 16);
}

static int fr_isqrt(uint32_t v)
{
    uint32_t r = 0, b = 1u << 30;
    while (b > v) b >>= 2;
    while (b) {
        if (v >= r + b) { v -= r + b; r = (r >> 1) + b; }
        else r >>= 1;
        b >>= 2;
    }
    return (int)r;
}

/* hundredths of a pixel at the reference width -> Q4 pixels at this size */
static int fr_q4(int px100, int sc) { return px100 * sc / 1600; }

/* pixels at the reference width -> pixels here, at least `lo` */
static int fr_px(int px, int sc, int lo) { int v = (px * sc + 128) >> 8; return v < lo ? lo : v; }

/* ---------------------------------------------------------- shapes ---- */

/* one octave of value noise, smoothstep between random values `sp` apart */
static void fr_noise(int16_t *o, int n, int sp, int amp, uint32_t *s)
{
    int i, pos = 0, v0 = fr_rnd(s), v1 = fr_rnd(s), inv;
    if (sp < 2) sp = 2;
    inv = (1 << 20) / sp;
    for (i = 0; i < n; i++) {
        int f = (pos * inv) >> 8;                          /* Q12 */
        int e = (((f * f) >> 12) * (3 * 4096 - 2 * f)) >> 12;
        int v = v0 + (((v1 - v0) * e) >> 12);
        o[i] = (int16_t)(o[i] + ((v * amp) >> 12));
        if (++pos == sp) { pos = 0; v0 = v1; v1 = fr_rnd(s); }
    }
}

/* a few dents in the gate (the edge comes in) and burrs (it goes out) */
static void fr_bumps(int16_t *o, int n, int sc, int rough, uint32_t *s)
{
    int k, nb = 2 + (int)(fr_rng(s) & 3);
    for (k = 0; k < nb; k++) {
        int c = (int)(fr_rng(s) % (uint32_t)n);
        int w = fr_px(16 + (int)(fr_rng(s) % 40u), sc, 2);
        int h = fr_q4((620 + (int)(fr_rng(s) % 1955u)) * rough / 10, sc);
        int i, inv = 4096 * 256 / (2 * w);
        if (fr_rng(s) % 10u >= 7) h = -h;
        for (i = c - 2 * w + 1; i < c + 2 * w; i++) {
            int u, b;
            if (i < 0 || i >= n) continue;
            u = ((i - c) * inv) >> 8;                      /* Q12, -1..1 */
            b = 4096 - ((u * u) >> 12);
            b = (b * b) >> 12;
            o[i] = (int16_t)(o[i] + ((h * b) >> 12));
        }
    }
}

/* the gate: four octaves and the bumps, same for every photo of a "camera" */
static void fr_gate(int16_t *o, int n, int sc, int rough, uint32_t *s)
{
    static const int sp[4] = { 1092, 273, 62, 20 };       /* px            */
    static const int am[4] = { 1248, 702, 390, 234 };     /* px/100 at 1.0 */
    int k;
    for (k = 0; k < 4; k++)
        fr_noise(o, n, fr_px(sp[k], sc, 2), fr_q4(am[k] * rough / 10, sc), s);
    fr_bumps(o, n, sc, rough, s);
}

static int fr_smax(int v, int m, int k)
{
    int d = v - m;
    return (v + m + fr_isqrt((uint32_t)(d * d + k * k)) + 1) >> 1;
}

static int fr_smooth(int u)                                /* Q12 -> Q12 */
{
    if (u <= 0) return 0;
    if (u >= 4096) return 4096;
    return (((u * u) >> 12) * (3 * 4096 - 2 * u)) >> 12;
}

/* -m..m, more often far from 0 than near it (the film rarely sits just right) */
static int fr_shift(uint32_t *s, int m)
{
    int u = (int)(fr_rng(s) >> 20), neg = (int)(fr_rng(s) & 1);   /* u: 0..4095 */
    int a = 4096 - (((4096 - u) * (4096 - u)) >> 12);             /* Q12 */
    a = (a * m) >> 12;
    return neg ? -a : a;
}

/* rows or columns from a side the border may touch, its edge `m` (Q4) deep */
static int fr_band(int m, int dark)
{
    int v = m + dark;
    return v <= 0 ? 0 : v / 16 + 2;
}

size_t ld_frame_bytes(int w, int h)
{
    return (size_t)(2 * w + 2 * h) * sizeof(int16_t);
}

void ld_frame_init(ld_frame *F, int16_t *mem, int w, int h, const ld_frame_cfg *c)
{
    int big = w > h ? w : h;
    int sc = (big * 256 + LD_FR_REFW / 2) / LD_FR_REFW;
    int rough = c->rough < 0 ? 0 : c->rough > 30 ? 30 : c->rough;
    int minw = c->minw < 1 ? 1 : c->minw > 200 ? 200 : c->minw;
    int base, lift, kk, sx, sy, tilt, i, k, dark, mt, mb, ml, mr, lo = 1 << 30, shift, shx, shy, thin;
    uint32_t gs = fr_mix(c->gate ^ 0x47415445u), ss = fr_mix(c->shot ^ 0x53484F54u);
    int16_t *side[4];
    int len[4];

    if (sc < 16) sc = 16;
    memset(F, 0, sizeof *F);
    memset(mem, 0, ld_frame_bytes(w, h));
    F->w = w; F->h = h;
    F->t = mem; F->b = mem + w; F->l = mem + 2 * w; F->r = mem + 2 * w + h;
    side[0] = F->t; side[1] = F->b; side[2] = F->l; side[3] = F->r;
    len[0] = len[1] = w; len[2] = len[3] = h;

    /* the gate */
    for (k = 0; k < 4; k++) fr_gate(side[k], len[k], sc, rough, &gs);

    /* this photo: the finest detail, where the film sat, a slight tilt */
    for (k = 0; k < 4; k++) fr_noise(side[k], len[k], fr_px(47, sc, 2), fr_q4(156 * rough / 10, sc), &ss);
    sx = (fr_rnd(&ss) * fr_q4(200, sc)) >> 12;             /* +-2 px        */
    sy = (fr_rnd(&ss) * fr_q4(200, sc)) >> 12;
    tilt = (fr_rnd(&ss) * 26) >> 12;                       /* +-0.0004 rad, Q16 */
    for (i = 0; i < w; i++) {
        int a = (tilt * (i - w / 2)) >> 12;                /* Q4            */
        F->t[i] = (int16_t)(F->t[i] + sy + a);
        F->b[i] = (int16_t)(F->b[i] - sy - a);
    }
    for (i = 0; i < h; i++) {
        int a = (tilt * (i - h / 2)) >> 12;
        F->l[i] = (int16_t)(F->l[i] + sx - a);
        F->r[i] = (int16_t)(F->r[i] - sx + a);
    }

    /* never thinner than minw */
    base = (minw * 16 * sc) >> 8;
    if (base < 8) base = 8;
    lift = fr_q4(1248 * rough / 10, sc) / 2;
    kk = fr_q4(300, sc);
    if (kk < 16) kk = 16;
    /* then where the film sat in the scanner: the whole gate shifted, so one
       side is wider, the other thinner or gone (beta 21) */
    /* soft: the whole ramp from black to picture, px (beta 21: 5 fixed) */
    i = c->soft <= 0 ? 5 : c->soft > 50 ? 50 : c->soft;
    F->soft = fr_q4(i * 50, sc);                              /* half of it, Q4 */
    if (F->soft < 8) F->soft = 8;
    /* beta 24: however far it shifts, solid black stays at least `thin` px
       (0: may vanish), the ramp beyond it */
    i = c->thin < 0 ? 0 : c->thin > 200 ? 200 : c->thin;
    thin = i ? ((i * 16 * sc) >> 8) + F->soft : -30000;
    shift = c->shift < 0 ? 0 : c->shift > 300 ? 300 : c->shift;
    shx = fr_shift(&ss, (shift * 16 * sc) >> 8);          /* Q4, +-shift px */
    shy = fr_shift(&ss, (shift * 16 * sc) >> 8);
    mt = mb = ml = mr = -30000;
    for (k = 0; k < 4; k++) {
        int16_t *o = side[k];
        int *mx = k == 0 ? &mt : k == 1 ? &mb : k == 2 ? &ml : &mr;
        int sh = k == 0 ? shy : k == 1 ? -shy : k == 2 ? shx : -shx;
        for (i = 0; i < len[k]; i++) {
            int v = fr_smax(base + lift + o[i], base, kk) + sh;
            if (thin > -30000) v = fr_smax(v, thin, kk);
            if (v > 30000) v = 30000;
            if (v < -30000) v = -30000;
            o[i] = (int16_t)v;
            if (v > *mx) *mx = v;
            if (v < lo) lo = v;
        }
    }

    /* the soft edge and the slight darkening just inside it */
    dark = fr_q4(1200, sc);
    if (dark < 16) dark = 16;
    F->rq = fr_q4(1200, sc);
    if (F->rq < 16) F->rq = 16;
    F->nd = (F->soft + dark) / 4 + 1;
    if (F->nd > LD_FR_TAB) F->nd = LD_FR_TAB;
    for (k = 0; k < F->nd; k++) {
        int d = -F->soft + 4 * k;
        int a = fr_smooth((d + F->soft) * 4096 / (2 * F->soft));      /* Q12 */
        int dk = d <= 0 ? 225 * 16 : 225 * 16 + (fr_smooth(d * 4096 / dark) * 31 >> 8); /* Q12 */
        int g = (a * dk) >> 16;                                        /* Q8  */
        F->g[k] = (uint16_t)(g > 256 ? 256 : g);
    }
    F->black = 8;
    F->lo = lo;
    F->hi = mt > mb ? mt : mb;
    if (ml > F->hi) F->hi = ml;
    if (mr > F->hi) F->hi = mr;

    F->bt = fr_band(mt, dark); if (F->bt > h / 2) F->bt = h / 2;
    F->bb = fr_band(mb, dark); if (F->bb > h - F->bt) F->bb = h - F->bt;
    F->bl = fr_band(ml, dark); if (F->bl > w / 2) F->bl = w / 2;
    F->br = fr_band(mr, dark); if (F->br > w - F->bl) F->br = w - F->bl;
}

/* ------------------------------------------------------------ draw ---- */

static void fr_span(const ld_frame *F, uint8_t *row, int x0, int x1, int yc,
                    int ly, int ry, int ycc)
{
    const int w16 = F->w * 16, h16 = F->h * 16, rq = F->rq, soft = F->soft, nd = F->nd;
    const int blk = F->black, cn = ycc ? 128 : blk;
    int x;
    for (x = x0; x < x1; x++) {
        int xc = x * 16 + 8, dl = xc - ly, dr = w16 - xc - ry;
        int dt = yc - F->t[x], db = h16 - yc - F->b[x];
        int ax = dl < dr ? dl : dr, ay = dt < db ? dt : db, dist, k, g;
        uint8_t *p;
        if (ax >= 0 && ay >= 0 && ax < rq && ay < rq) {
            int ex = rq - ax, ey = rq - ay;
            dist = rq - fr_isqrt((uint32_t)(ex * ex + ey * ey));
        } else {
            dist = ax < ay ? ax : ay;
        }
        k = (dist + soft) >> 2;
        if (k >= nd) continue;
        g = k < 0 ? 0 : F->g[k];
        p = row + x * 3;
        p[0] = (uint8_t)(blk + (((p[0] - blk) * g) >> 8));
        p[1] = (uint8_t)(cn + (((p[1] - cn) * g) >> 8));
        p[2] = (uint8_t)(cn + (((p[2] - cn) * g) >> 8));
    }
}

int ld_frame_weight(const ld_frame *F, int x, int y)
{
    const int w16 = F->w * 16, h16 = F->h * 16, rq = F->rq;
    int xc = x * 16 + 8, yc = y * 16 + 8;
    int dl = xc - F->l[y], dr = w16 - xc - F->r[y];
    int dt = yc - F->t[x], db = h16 - yc - F->b[x];
    int ax = dl < dr ? dl : dr, ay = dt < db ? dt : db, dist, k;
    if (!ld_frame_near(F, x, y)) return 256;
    if (ax >= 0 && ay >= 0 && ax < rq && ay < rq) {
        int ex = rq - ax, ey = rq - ay;
        dist = rq - fr_isqrt((uint32_t)(ex * ex + ey * ey));
    } else {
        dist = ax < ay ? ax : ay;
    }
    k = (dist + F->soft) >> 2;
    if (k >= F->nd) return 256;
    return k < 0 ? 0 : F->g[k];
}

void ld_frame_rows(const ld_frame *F, uint8_t *px, int y0, int n, int width, int ycc)
{
    int y;
    if (!F || width != F->w) return;
    for (y = y0; y < y0 + n && y < F->h; y++) {
        uint8_t *row = px + (size_t)(y - y0) * (size_t)width * 3;
        int yc = y * 16 + 8, ly = F->l[y], ry = F->r[y];
        if (y < F->bt || y >= F->h - F->bb) {
            fr_span(F, row, 0, F->w, yc, ly, ry, ycc);
        } else {
            fr_span(F, row, 0, F->bl, yc, ly, ry, ycc);
            fr_span(F, row, F->w - F->br, F->w, yc, ly, ry, ycc);
        }
    }
}
