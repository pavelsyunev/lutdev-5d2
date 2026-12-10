/*
 * ld_lut.c - 3D LUT (.cube) and film grain for lutdev. GPL v2.
 *
 * The per-pixel path (ld_apply) is integer only, with no divides: the
 * camera's ARM946E-S has neither an FPU nor a divide instruction. Floats are
 * used only while a file is parsed and the grain is built.
 */
#include "ld_lut.h"
#include "ld_tetra.h"
#include "se_libc.h"

void ld_post_apply(const ld_post *P, float *v);

/* ------------------------------------------------------------ helpers */

static int ld_isspace(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

static int ld_kw(const char *s, const char *kw)
{
    int i;
    for (i = 0; kw[i]; i++) if (s[i] != kw[i]) return 0;
    return s[i] == 0 || ld_isspace((unsigned char)s[i]);
}

static void ld_copy(char *dst, int n, const char *src, int len)
{
    int i;
    if (n <= 0) return;
    for (i = 0; i < len && i < n - 1 && src[i]; i++) dst[i] = src[i];
    dst[i] = 0;
}

static const float ld_pow10[] = {
    1e-12f, 1e-11f, 1e-10f, 1e-9f, 1e-8f, 1e-7f, 1e-6f, 1e-5f, 1e-4f,
    1e-3f, 1e-2f, 1e-1f, 1.0f, 1e1f, 1e2f, 1e3f, 1e4f
};

/* One decimal number ("0.25", "-1e-05", "1"). Returns chars used, 0 if none. */
static int ld_number(const char *s, float *out)
{
    const char *p = s;
    uint32_t mant = 0;
    int neg = 0, digits = 0, exp10 = 0, any = 0;
    if (*p == '+' || *p == '-') { neg = *p == '-'; p++; }
    while (*p >= '0' && *p <= '9') {
        if (digits < 9) { mant = mant * 10 + (uint32_t)(*p - '0'); if (mant) digits++; }
        else exp10++;
        p++; any = 1;
    }
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') {
            if (digits < 9) { mant = mant * 10 + (uint32_t)(*p - '0'); exp10--; if (mant) digits++; }
            p++; any = 1;
        }
    }
    if (!any) return 0;
    if (*p == 'e' || *p == 'E') {
        const char *q = p + 1;
        int eneg = 0, e = 0, ed = 0;
        if (*q == '+' || *q == '-') { eneg = *q == '-'; q++; }
        while (*q >= '0' && *q <= '9') { if (e < 100) e = e * 10 + (*q - '0'); q++; ed = 1; }
        if (ed) { exp10 += eneg ? -e : e; p = q; }
    }
    {
        float v = (float)mant;
        while (exp10 < -12) { v *= 1e-12f; exp10 += 12; }
        while (exp10 > 4)   { v *= 1e4f;   exp10 -= 4; }
        v *= ld_pow10[exp10 + 12];
        *out = neg ? -v : v;
    }
    return (int)(p - s);
}

static uint16_t ld_q16(float v)
{
    if (!(v > 0.0f)) return 0;             /* also catches NaN */
    if (v >= 1.0f) return 65535;
    return (uint16_t)(v * 65535.0f + 0.5f);
}

/* ------------------------------------------------------------- tables */

static void ld_tables(ld_lut *L, const float *dmin, const float *dmax)
{
    int c, v, n = L->n;
    int stride[3];
    stride[0] = 1; stride[1] = n; stride[2] = n * n;
    for (c = 0; c < 3; c++) {
        float span = dmax[c] - dmin[c];
        if (!(span > 1e-6f)) span = 1.0f;
        for (v = 0; v < 256; v++) {
            float t = ((float)v / 255.0f - dmin[c]) / span;
            int P, i, f;
            if (t < 0.0f) t = 0.0f;
            if (t > 1.0f) t = 1.0f;
            P = (int)(t * (float)(n - 1) * 256.0f + 0.5f);
            i = P >> 8;
            f = P & 255;
            if (i >= n - 1) { i = n - 2; f = 256; }
            L->ix[c][v] = ((uint32_t)(2 * i * stride[c]) << 9) | (uint32_t)f;
        }
    }
}

static void ld_put(uint32_t *node, int i, uint32_t r, uint32_t g, uint32_t b)
{
    /* 16-bit in, 8-bit stored, rounded */
    r = (r * 255 + 32768) >> 16; g = (g * 255 + 32768) >> 16; b = (b * 255 + 32768) >> 16;
    node[2 * i]     = r | (b << 16);
    node[2 * i + 1] = g;
}

/* the same colour as JPEG's Y, Cb, Cr (JFIF, as the encoder computes them) */
static void ld_put_ycc(uint32_t *node, int i, uint32_t r16, uint32_t g16, uint32_t b16)
{
    float r = (float)r16 * (255.0f / 65535.0f), g = (float)g16 * (255.0f / 65535.0f),
          b = (float)b16 * (255.0f / 65535.0f);
    float y  = 0.299f * r + 0.587f * g + 0.114f * b;
    float cb = -0.168736f * r - 0.331264f * g + 0.5f * b + 128.0f;
    float cr = 0.5f * r - 0.418688f * g - 0.081312f * b + 128.0f;
    int Y = (int)(y + 0.5f), Cb = (int)(cb + 0.5f), Cr = (int)(cr + 0.5f);
    Y = Y < 0 ? 0 : Y > 255 ? 255 : Y;
    Cb = Cb < 0 ? 0 : Cb > 255 ? 255 : Cb;
    Cr = Cr < 0 ? 0 : Cr > 255 ? 255 : Cr;
    node[2 * i]     = (uint32_t)Y | ((uint32_t)Cr << 16);
    node[2 * i + 1] = (uint32_t)Cb;
}

static void ld_store(const ld_lut *L, int i, uint32_t r, uint32_t g, uint32_t b)
{
    if (L->ycc) ld_put_ycc(L->node, i, r, g, b);
    else        ld_put(L->node, i, r, g, b);
}

#if defined(LD_LUT_ALL) || defined(LD_YUV_REF)       /* tests only */
void ld_lut_identity(ld_lut *L, uint32_t *node, int n)
{
    int r, g, b;
    float z[3] = { 0, 0, 0 }, o[3] = { 1, 1, 1 };
    memset(L, 0, sizeof *L);
    L->n = n;
    L->node = node;
    L->ycc = 1;
    for (b = 0; b < n; b++)
        for (g = 0; g < n; g++)
            for (r = 0; r < n; r++) {
                ld_store(L, (b * n + g) * n + r, (uint32_t)(r * 65535 / (n - 1)),
                       (uint32_t)(g * 65535 / (n - 1)), (uint32_t)(b * 65535 / (n - 1)));
            }
    ld_tables(L, z, o);
}
#endif

/* --------------------------------------------------------------- parse */

typedef struct {
    ld_lut  *L;
    uint32_t *node;
    const ld_post *post;                /* applied to every output, or 0      */
    ld_post *into;                      /* parsing a post LUT itself, or 0    */
    int      maxn;
    int      count, want;
    float    dmin[3], dmax[3];
    char    *err;
    int      errn;
    int      failed;
} ld_parse;

static void ld_fail(ld_parse *P, const char *msg)
{
    if (!P->failed) ld_copy(P->err, P->errn, msg, 200);
    P->failed = 1;
}

static int ld_three(const char *s, float *v)
{
    int i, k;
    for (i = 0; i < 3; i++) {
        while (*s == ' ' || *s == '\t') s++;
        k = ld_number(s, &v[i]);
        if (!k) return 0;
        s += k;
    }
    return 1;
}

static void ld_line(ld_parse *P, char *s)
{
    float v[3];
    while (*s == ' ' || *s == '\t') s++;
    if (!*s || *s == '#') return;

    if ((*s >= '0' && *s <= '9') || *s == '-' || *s == '+' || *s == '.') {
        if (!P->want) { ld_fail(P, "data before LUT_3D_SIZE"); return; }
        if (!ld_three(s, v)) { ld_fail(P, "bad data line"); return; }
        if (P->count < P->want) {
            if (P->into) {
                uint16_t *q = P->into->rgb + 3 * P->count;
                q[0] = ld_q16(v[0]); q[1] = ld_q16(v[1]); q[2] = ld_q16(v[2]);
            } else {
                if (P->post) ld_post_apply(P->post, v);
                ld_store(P->L, P->count, ld_q16(v[0]), ld_q16(v[1]), ld_q16(v[2]));
            }
        }
        P->count++;
        return;
    }
    if (ld_kw(s, "TITLE")) {
        const char *a = s + 5, *b;
        while (*a && *a != '"') a++;
        if (*a == '"') {
            a++;
            for (b = a; *b && *b != '"'; b++) ;
            ld_copy(P->L->title, LD_TITLE, a, (int)(b - a));
        }
        return;
    }
    if (ld_kw(s, "LUT_3D_SIZE")) {
        float f;
        const char *a = s + 11;
        while (*a == ' ' || *a == '\t') a++;
        if (!ld_number(a, &f)) { ld_fail(P, "bad LUT_3D_SIZE"); return; }
        P->L->n = (int)(f + 0.5f);
        if (P->L->n < 2 || P->L->n > P->maxn) { ld_fail(P, P->into ? "LUT_3D_SIZE too big for memory" : "LUT_3D_SIZE must be 2..33"); return; }
        P->want = P->L->n * P->L->n * P->L->n;
        if (P->into) P->into->n = P->L->n;
        return;
    }
    if (ld_kw(s, "LUT_1D_SIZE")) { ld_fail(P, "1D LUTs are not supported"); return; }
    if (ld_kw(s, "DOMAIN_MIN")) { if (ld_three(s + 10, v)) memcpy(P->dmin, v, sizeof v); return; }
    if (ld_kw(s, "DOMAIN_MAX")) { if (ld_three(s + 10, v)) memcpy(P->dmax, v, sizeof v); return; }
    if (ld_kw(s, "LUT_3D_INPUT_RANGE")) {
        float a = 0, b = 1;
        const char *q = s + 18;
        int k;
        while (*q == ' ' || *q == '\t') q++;
        k = ld_number(q, &a);
        if (k) { q += k; while (*q == ' ' || *q == '\t') q++; if (ld_number(q, &b)) {
            P->dmin[0] = P->dmin[1] = P->dmin[2] = a;
            P->dmax[0] = P->dmax[1] = P->dmax[2] = b; } }
        return;
    }
    /* anything else (LUT_IN_VIDEO_RANGE, vendor keywords): ignored */
}

static int ld_parse_stream(ld_lut *L, uint32_t *node, const ld_post *post, ld_post *into, int maxn,
                           ld_read_fn rd, void *ctx, uint8_t *buf, int bufsz, char *err, int errn)
{
    ld_parse P;
    char line[256];
    int ll = 0, k, i, overlong = 0;

    memset(L, 0, sizeof *L);
    memset(&P, 0, sizeof P);
    L->node = node;
    L->ycc = 1;
    P.L = L; P.node = node; P.err = err; P.errn = errn;
    P.post = post; P.into = into; P.maxn = maxn;
    P.dmax[0] = P.dmax[1] = P.dmax[2] = 1.0f;
    if (err && errn) err[0] = 0;

    for (;;) {
        k = rd(ctx, buf, bufsz);
        if (k < 0) { ld_fail(&P, "read error"); break; }
        for (i = 0; i < k && !P.failed; i++) {
            char c = (char)buf[i];
            if (c == '\n' || c == '\r') {
                line[ll] = 0;
                if (!overlong) ld_line(&P, line);
                ll = 0; overlong = 0;
            } else if (ll < (int)sizeof line - 1) {
                line[ll++] = c;
            } else {
                overlong = 1;
            }
        }
        if (k == 0 || P.failed) break;
    }
    if (!P.failed && ll) { line[ll] = 0; if (!overlong) ld_line(&P, line); }
    if (!P.failed && !P.want) ld_fail(&P, "no LUT_3D_SIZE");
    if (!P.failed && P.count != P.want) ld_fail(&P, "wrong number of data lines");
    if (P.failed) return -1;
    if (into) {
        for (i = 0; i < 3; i++) {
            into->dmin[i] = P.dmin[i];
            into->span[i] = P.dmax[i] - P.dmin[i] > 1e-6f ? P.dmax[i] - P.dmin[i] : 1.0f;
        }
        return 0;
    }
    ld_tables(L, P.dmin, P.dmax);
    return 0;
}

#if defined(LD_LUT_ALL) || defined(LD_YUV_REF)       /* tests only; the camera uses ld_cube_parse_post */
int ld_cube_parse(ld_lut *L, uint32_t *node, ld_read_fn rd, void *ctx,
                  uint8_t *buf, int bufsz, char *err, int errn)
{
    return ld_parse_stream(L, node, 0, 0, LD_LUT_MAXN, rd, ctx, buf, bufsz, err, errn);
}
#endif

int ld_cube_parse_post(ld_lut *L, uint32_t *node, const ld_post *post, ld_read_fn rd, void *ctx,
                       uint8_t *buf, int bufsz, char *err, int errn)
{
    return ld_parse_stream(L, node, post, 0, LD_LUT_MAXN, rd, ctx, buf, bufsz, err, errn);
}

/* black and white: every node grey (chroma within `tol` levels of neutral) */
int ld_lut_is_mono(const ld_lut *L, int tol)
{
    int i, n3 = L->n * L->n * L->n;
    if (L->n < 2 || !L->node) return 0;
    for (i = 0; i < n3; i++) {
        uint32_t a = L->node[2 * i], b = L->node[2 * i + 1];
        int d1, d2;
        if (L->ycc) { d1 = (int)(a >> 16) - 128; d2 = (int)(b & 0xFFFF) - 128; }       /* Cr, Cb */
        else { d1 = (int)(a & 0xFFFF) - (int)b; d2 = (int)(a >> 16) - (int)b; }        /* R-G, B-G */
        if (d1 < -tol || d1 > tol || d2 < -tol || d2 > tol) return 0;
    }
    return 1;
}

int ld_cube_size(const char *text, int n)
{
    int i = 0;
    while (i < n) {
        int s = i, v = 0;
        while (i < n && text[i] != '\n' && text[i] != '\r') i++;
        while (s < i && (text[s] == ' ' || text[s] == '\t')) s++;
        if (i - s > 12 && !strncmp(text + s, "LUT_3D_SIZE", 11)) {
            s += 11;
            while (s < i && (text[s] == ' ' || text[s] == '\t')) s++;
            while (s < i && text[s] >= '0' && text[s] <= '9') v = v * 10 + (text[s++] - '0');
            return v;
        }
        if (s < i && ((text[s] >= '0' && text[s] <= '9') || text[s] == '-' || text[s] == '.'))
            break;
        while (i < n && (text[i] == '\n' || text[i] == '\r')) i++;
    }
    return 0;
}

size_t ld_post_bytes(int n)
{
    return (size_t)n * (size_t)n * (size_t)n * 3 * sizeof(uint16_t);
}

int ld_post_parse(ld_post *P, uint16_t *mem, int maxn, ld_read_fn rd, void *ctx,
                  uint8_t *buf, int bufsz, char *err, int errn)
{
    ld_lut tmp;                          /* only for the header fields */
    memset(P, 0, sizeof *P);
    P->rgb = mem;
    return ld_parse_stream(&tmp, 0, 0, P, maxn, rd, ctx, buf, bufsz, err, errn);
}

/*
 * The post LUT on one colour (0..1 each, in place): tetrahedral
 * interpolation, as the camera's own LUTs.
 */
void ld_post_apply(const ld_post *P, float *v)
{
    const int n = P->n, sg = 3 * n, sb = 3 * n * n;
    float f[3];
    int i[3], c;
    const uint16_t *c0, *c1, *c2, *c3;
    float w0, w1, w2, w3, fr, fg, fb;
    for (c = 0; c < 3; c++) {
        float t = (v[c] - P->dmin[c]) / P->span[c];
        t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
        t *= (float)(n - 1);
        i[c] = (int)t;
        if (i[c] >= n - 1) i[c] = n - 2;
        f[c] = t - (float)i[c];
    }
    fr = f[0]; fg = f[1]; fb = f[2];
    c0 = P->rgb + 3 * i[0] + sg * i[1] + sb * i[2];
    c3 = c0 + 3 + sg + sb;
    if (fr >= fg) {
        if (fg >= fb)      { c1 = c0 + 3; c2 = c0 + 3 + sg; w0 = 1 - fr; w1 = fr - fg; w2 = fg - fb; w3 = fb; }
        else if (fr >= fb) { c1 = c0 + 3; c2 = c0 + 3 + sb; w0 = 1 - fr; w1 = fr - fb; w2 = fb - fg; w3 = fg; }
        else               { c1 = c0 + sb; c2 = c0 + 3 + sb; w0 = 1 - fb; w1 = fb - fr; w2 = fr - fg; w3 = fg; }
    } else {
        if (fb >= fg)      { c1 = c0 + sb; c2 = c0 + sg + sb; w0 = 1 - fb; w1 = fb - fg; w2 = fg - fr; w3 = fr; }
        else if (fb >= fr) { c1 = c0 + sg; c2 = c0 + sg + sb; w0 = 1 - fg; w1 = fg - fb; w2 = fb - fr; w3 = fr; }
        else               { c1 = c0 + sg; c2 = c0 + 3 + sg; w0 = 1 - fg; w1 = fg - fr; w2 = fr - fb; w3 = fb; }
    }
    for (c = 0; c < 3; c++)
        v[c] = ((float)c0[c] * w0 + (float)c1[c] * w1 + (float)c2[c] * w2 + (float)c3[c] * w3) * (1.0f / 65535.0f);
}

int ld_cube_title(const char *text, int n, char *title, int titlen)
{
    int i = 0;
    title[0] = 0;
    while (i < n) {
        int s = i;
        while (i < n && text[i] != '\n' && text[i] != '\r') i++;
        while (s < i && (text[s] == ' ' || text[s] == '\t')) s++;
        if (i - s > 6 && !strncmp(text + s, "TITLE", 5) && ld_isspace((unsigned char)text[s + 5])) {
            int a = s + 5, b;
            while (a < i && text[a] != '"') a++;
            if (a < i) {
                a++;
                for (b = a; b < i && text[b] != '"'; b++) ;
                ld_copy(title, titlen, text + a, b - a);
                return title[0] != 0;
            }
        }
        if (s < i && ((text[s] >= '0' && text[s] <= '9') || text[s] == '-' || text[s] == '.'))
            break;                          /* data reached: no title */
        while (i < n && (text[i] == '\n' || text[i] == '\r')) i++;
    }
    return 0;
}

/* --------------------------------------------------------------- grain */

static uint32_t ld_rand(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return *s = x;
}

static float ld_sqrtf(float v)
{
    float x = v > 1.0f ? v : 1.0f;
    int i;
    if (!(v > 0.0f)) return 0.0f;
    for (i = 0; i < 30; i++) x = 0.5f * (x + v / x);
    return x;
}

static void ld_tile(int8_t *out, int16_t *t, int16_t *u, int S, int passes, uint32_t *seed)
{
    int i, x, y, p;
    float ss = 0.0f, scale;
    for (i = 0; i < S * S; i++) {
        uint32_t r = ld_rand(seed);
        t[i] = (int16_t)((int)(r & 255) + (int)((r >> 8) & 255) +
                         (int)((r >> 16) & 255) + (int)(r >> 24) - 510);
    }
    for (p = 0; p < passes; p++) {
        for (y = 0; y < S; y++)                      /* [1 2 1] across, wrapping */
            for (x = 0; x < S; x++) {
                int l = x ? x - 1 : S - 1, r = x + 1 < S ? x + 1 : 0;
                u[y * S + x] = (int16_t)((t[y * S + l] + 2 * t[y * S + x] + t[y * S + r]) / 4);
            }
        for (y = 0; y < S; y++)                      /* and down */
            for (x = 0; x < S; x++) {
                int a = y ? y - 1 : S - 1, b = y + 1 < S ? y + 1 : 0;
                t[y * S + x] = (int16_t)((u[a * S + x] + 2 * u[y * S + x] + u[b * S + x]) / 4);
            }
    }
    for (i = 0; i < S * S; i++) ss += (float)t[i] * (float)t[i];
    ss /= (float)(S * S);
    scale = ss > 0.0f ? 32.0f / ld_sqrtf(ss) : 0.0f;
    for (y = 0; y < S; y++) {
        int8_t *o = out + y * (S + 16);
        for (x = 0; x < S; x++) {
            float v = (float)t[y * S + x] * scale;
            int q = (int)(v < 0 ? v - 0.5f : v + 0.5f);
            o[x] = (int8_t)(q < -127 ? -127 : q > 127 ? 127 : q);
        }
        for (x = 0; x < 16; x++) o[S + x] = o[x];
    }
}

void ld_grain_init(ld_grain *G, int8_t *mem, int16_t *tmp, int amount, int size,
                   uint32_t seed)
{
    int l;
    uint32_t s = seed ? seed : 0x2545F491u;
    if (size < 0) size = 0;
    if (size > 2) size = 2;
    if (amount < 0) amount = 0;
    if (amount > 200) amount = 200;
    G->a = mem;
    G->b = mem + LD_GA * (LD_GA + 16);
    ld_tile(G->a, tmp, tmp + LD_GA * LD_GA, LD_GA, size, &s);
    ld_tile(G->b, tmp, tmp + LD_GA * LD_GA, LD_GB, size, &s);
    /* the sum of the two tiles has a deviation of 32 * sqrt(2) */
    for (l = 0; l < 256; l++) {
        float t = (float)l / 255.0f;
        float w = 0.25f + 0.75f * 4.0f * t * (1.0f - t);
        float target = (float)amount / 10.0f * w;   /* levels */
        G->amp[l] = (int32_t)(target * 256.0f / 45.2548f + 0.5f);
    }
}

/* The apply and screen-preview code of betas 1-15, kept for the tests
 * (-DLD_LUT_ALL); the camera now uses ld_yuv.c. */
#if defined(LD_LUT_ALL) || defined(LD_YUV_REF)
/* --------------------------------------------------------------- apply */

static inline __attribute__((always_inline))
void ld_tetra(const uint32_t *node, const ld_lut *L, int sg, int sb,
              const uint8_t *p, uint32_t *rb, uint32_t *g)
{
    ld_tetra3(node, L, sg, sb, p[0], p[1], p[2], rb, g);
}

/*
 * The decoder's YCbCr -> RGB (4:2:2 / 4:2:0: one chroma sample a pixel
 * pair) and ld_apply in one pass: the same integers as converting the row
 * and then running it through the LUT, without writing the RGB out and
 * reading it back. `cl` is the decoder's clamp table (cl[v], v -384..639).
 */
void ld_apply_ycc(const ld_lut *L, const uint8_t *y, const uint8_t *cb, const uint8_t *cr,
                  uint8_t *out, int n, const uint8_t *cl)
{
    const uint32_t *node = L->node;
    const int sg = 2 * L->n, sb = 2 * L->n * L->n;
    uint32_t last = 0xffffffffu, o = 0, key[64];
    int x0;
    /* in runs of 64: first the colours (few registers), then the LUT */
    for (x0 = 0; x0 < n; x0 += 64) {
        int m = n - x0 < 64 ? n - x0 : 64, i;
        uint32_t *kp = key;
        for (i = 0; i < m; i += 2, kp += 2) {
            int Cbv = *cb++ - 128, Crv = *cr++ - 128;
            /* (Y << 16 + c) >> 16 is Y + (c >> 16): the decoder's sums */
            const uint8_t *cr_ = cl + ((91881 * Crv) >> 16);
            const uint8_t *cg_ = cl + (-(22554 * Cbv + 46802 * Crv) >> 16);
            const uint8_t *cb_ = cl + ((116130 * Cbv) >> 16);
            int Y0 = y[0], Y1 = y[1];
            kp[0] = cr_[Y0] | ((uint32_t)cg_[Y0] << 8) | ((uint32_t)cb_[Y0] << 16);
            kp[1] = cr_[Y1] | ((uint32_t)cg_[Y1] << 8) | ((uint32_t)cb_[Y1] << 16);
            y += 2;
        }
        for (i = 0; i < m; i++) {
            uint32_t k = key[i];
            if (k != last) {
                uint32_t lrb, lg;
                last = k;
                ld_tetra3(node, L, sg, sb, k & 0xff, (k >> 8) & 0xff, k >> 16, &lrb, &lg);
                lrb += 0x00800080u;                  /* round both lanes */
                o = ((lrb >> 8) & 0xff) | (((lg + 128) >> 8) << 8) | ((lrb >> 24) << 16);
            }
            out[0] = (uint8_t)o; out[1] = (uint8_t)(o >> 8); out[2] = (uint8_t)(o >> 16);
            out += 3;
        }
    }
}

void ld_apply(const ld_lut *L, uint8_t *rgb, int nrows, int width)
{
    const uint32_t *node = L->node;
    const int sg = 2 * L->n, sb = 2 * L->n * L->n;      /* strides, in words */
    uint8_t *p = rgb, *end = rgb + (size_t)nrows * width * 3;
    uint32_t rb = 0, g = 0;

    /* lanes: R | B << 16 and G, or Y | Cr << 16 and Cb; out in the
     * order R, G, B or Y, Cb, Cr: the same byte moves either way */
    /* A pixel the same as the one before it (flat sky, walls, shadows:
     * common after Canon's noise reduction) reuses its result. */
    uint32_t last = 0xffffffffu, o0 = 0, o1 = 0, o2 = 0;
    for (; p < end; p += 3) {
        uint32_t key = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
        if (key != last) {
            last = key;
            ld_tetra(node, L, sg, sb, p, &rb, &g);
            rb += 0x00800080u;                           /* round both lanes */
            o0 = (rb >> 8) & 0xff;
            o1 = (g + 128) >> 8;
            o2 = rb >> 24;
        }
        p[0] = (uint8_t)o0;
        p[1] = (uint8_t)o1;
        p[2] = (uint8_t)o2;
    }
}

/* ------------------------------------------------------------ preview */

static inline int ld_c255(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static inline int ld_cq8(int v) { return v < 0 ? 0 : v > 65280 ? 65280 : v; }   /* 0..255 in Q8 */

/*
 * src at a colour between whole levels (R, G, B in Q8): the tetrahedral
 * result at the eight neighbouring whole levels, blended (the LUT is linear
 * inside each of its cells, so this is very nearly the exact value). Out:
 * R, G, B in Q8. Integers only, as the camera has no FPU.
 */
static void ld_eval_q(const ld_lut *src, const int *c, int *o)
{
    const int sg = 2 * src->n, sb = 2 * src->n * src->n;
    int i0[3], f[3], k, j;
    int64_t acc[3] = { 0, 0, 0 };
    for (k = 0; k < 3; k++) {
        int v = ld_cq8(c[k]);
        i0[k] = v >> 8;
        if (i0[k] > 254) i0[k] = 254;
        f[k] = v - (i0[k] << 8);                 /* 0..256 */
    }
    for (j = 0; j < 8; j++) {
        uint8_t px[3];
        uint32_t l0, l1;
        int w = 1;
        for (k = 0; k < 3; k++) {
            int up = (j >> k) & 1;
            px[k] = (uint8_t)(i0[k] + up);
            w *= up ? f[k] : 256 - f[k];
        }
        if (!w) continue;
        ld_tetra(src->node, src, sg, sb, px, &l0, &l1);
        acc[0] += (int64_t)w * (l0 & 0xffff);
        acc[1] += (int64_t)w * (l0 >> 16);
        acc[2] += (int64_t)w * l1;
    }
    for (k = 0; k < 3; k++) acc[k] = (acc[k] + (1 << 23)) >> 24;    /* Q8 */
    if (src->ycc) {
        /* JFIF: Y, Cr, Cb (+128) back to R, G, B; Q14 coefficients */
        int Y = (int)acc[0], Cr = (int)acc[1] - 32768, Cb = (int)acc[2] - 32768;
        o[0] = ld_cq8(Y + ((22970 * Cr + 8192) >> 14));
        o[1] = ld_cq8(Y - ((5638 * Cb + 11700 * Cr + 8192) >> 14));
        o[2] = ld_cq8(Y + ((29032 * Cb + 8192) >> 14));
    } else {
        o[0] = ld_cq8((int)acc[0]); o[1] = ld_cq8((int)acc[2]); o[2] = ld_cq8((int)acc[1]);
    }
}

void ld_lut_preview(const ld_lut *src, ld_lut *dst, uint32_t *node)
{
    const int ny = LD_PV_NY, nc = LD_PV_NC;
    int y, u, v, c;
    memset(dst, 0, sizeof *dst);
    dst->n = ny;
    dst->node = node;
    dst->ycc = 2;
    memcpy(dst->title, src->title, LD_TITLE);
    for (v = 0; v < nc; v++)
        for (u = 0; u < nc; u++)
            for (y = 0; y < ny; y++) {
                /* the screen's Y, U, V at this node, Q8 (chroma signed) */
                int Y = (y * 65280 + (ny - 1) / 2) / (ny - 1);
                int U = (u * 65280 + (nc - 1) / 2) / (nc - 1) - 32768;
                int V = (v * 65280 + (nc - 1) / 2) / (nc - 1) - 32768;
                int in[3], o[3], i = (v * nc + u) * ny + y, oy, ou, ov;
                /* Rec.709 full range, as the screen holds it; Q14 coefficients */
                in[0] = Y + ((25801 * V + 8192) >> 14);
                in[1] = Y - ((3069 * U + 7669 * V + 8192) >> 14);
                in[2] = Y + ((30402 * U + 8192) >> 14);
                ld_eval_q(src, in, o);
                /* and back to the screen's Y, U, V, as Soup Engine paints it */
                oy = (217 * o[0] + 732 * o[1] + 73 * o[2] + (1 << 17)) >> 18;
                ou = (-117 * o[0] - 394 * o[1] + 512 * o[2] + (128 << 18) + (1 << 17)) >> 18;
                ov = (512 * o[0] - 465 * o[1] - 46 * o[2] + (128 << 18) + (1 << 17)) >> 18;
                node[2 * i]     = (uint32_t)ld_c255(oy) | ((uint32_t)ld_c255(ov) << 16);
                node[2 * i + 1] = (uint32_t)ld_c255(ou);
            }
    /* per level: offset in words << 9 | fraction */
    for (c = 0; c < 3; c++) {
        int n = c ? nc : ny, stride = c == 0 ? 2 : c == 1 ? 2 * ny : 2 * ny * nc, l;
        for (l = 0; l < 256; l++) {
            int P = (l * (n - 1) * 256 * 2 + 255) / (255 * 2), i = P >> 8, f = P & 255;
            if (i >= n - 1) { i = n - 2; f = 256; }
            dst->ix[c][l] = ((uint32_t)(i * stride) << 9) | (uint32_t)f;
        }
    }
}

/*
 * The two pixels of a UYVY word share their colour (U, V). Where their
 * brightness is nearly the same (most of a photo), one lookup at the mean
 * serves both and the difference is carried over as it is.
 */
void ld_apply_uyvy(const ld_lut *L, uint32_t *buf, int words)
{
    const uint32_t *node = L->node;
    const int sg = 2 * LD_PV_NY, sb = 2 * LD_PV_NY * LD_PV_NC;
    uint32_t lastw, lasto = 0;
    int i;
    if (words <= 0) return;
    lastw = ~buf[0];
    for (i = 0; i < words; i++) {
        uint32_t w = buf[i], yv, u, yv1, u1;
        int Y0, Y1, d, o0, o1, ou, ov;
        uint8_t p[3];
        if (w == lastw) { buf[i] = lasto; continue; }   /* same as the pair before */
        lastw = w;
        Y0 = (int)((w >> 8) & 0xff); Y1 = (int)(w >> 24);
        p[1] = (uint8_t)((w & 0xff) ^ 0x80);
        p[2] = (uint8_t)(((w >> 16) & 0xff) ^ 0x80);
        d = Y0 - Y1;
        if (d >= -2 && d <= 2) {
            int m = (Y0 + Y1 + 1) >> 1;
            p[0] = (uint8_t)m;
            ld_tetra(node, L, sg, sb, p, &yv, &u);
            o0 = (int)(yv & 0xffff) + ((Y0 - m) << 8);
            o1 = (int)(yv & 0xffff) + ((Y1 - m) << 8);
            ov = (int)(yv >> 16) * 2;
            ou = (int)u * 2;
        } else {
            p[0] = (uint8_t)Y0;
            ld_tetra(node, L, sg, sb, p, &yv, &u);
            p[0] = (uint8_t)Y1;
            ld_tetra(node, L, sg, sb, p, &yv1, &u1);
            o0 = (int)(yv & 0xffff);
            o1 = (int)(yv1 & 0xffff);
            ov = (int)((yv >> 16) + (yv1 >> 16));
            ou = (int)(u + u1);
        }
        o0 = ld_c255((o0 + 128) >> 8);
        o1 = ld_c255((o1 + 128) >> 8);
        ou = (ou + 256) >> 9;                 /* Q8, two summed: 0..255 */
        ov = (ov + 256) >> 9;
        buf[i] = lasto = (uint32_t)(ou ^ 0x80) | ((uint32_t)o0 << 8) |
                         ((uint32_t)(ov ^ 0x80) << 16) | ((uint32_t)o1 << 24);
    }
}
#endif
