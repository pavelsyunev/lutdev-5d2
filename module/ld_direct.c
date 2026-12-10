/*
 * ld_direct.c - the LUT straight into Canon's JPEG (5D Mark II, firmware
 * 2.1.2).
 *
 * Canon develops a photo into YUV 4:2:2 (U Y0 V Y1, chroma signed) in two
 * halves and hands it to its hardware JPEG encoder: sdfExecuteYuvToJpegPath
 * /R runs first with the bottom half's address in r0, then /F with the top
 * half's in r0 and the picture size in r3 (0 L, 1 M, 2 S). A hook on /F holds
 * Canon's task there while our task puts the LUT, grain and frame into the
 * picture in place; then Canon encodes and writes the photo, thumbnail
 * included, as it always does. Canon waits as long as it takes (tested to
 * 34 s). Found and proven by the spy builds 1-10, see research/jpcore_5d2.md
 * (their code: research/spy/).
 *
 * Hooks (ML's patch_hook_function, the cache lock) only on this camera and
 * firmware, and only where the instruction found is the one expected. A
 * hook never waits inside an interrupt or with interrupts off; anything
 * unexpected (another picture size, a size table that makes no sense, our
 * task still busy) leaves the photo as Canon made it. GPL v2.
 */
#ifdef LD_DIRECT_TEST
#include "direct_test.h"           /* desktop test, see sim/direct_test.c */
#else
#include <dryos.h>
#include <tasks.h>
#include <patch.h>
#include <propvalues.h>
#endif
#include "ld_direct.h"

#define LD_STATE     0x0000369Cu   /* Canon's shooting state; +0xA8: the size table */
#define LD_BOT_GUESS 0x5E000000u   /* the bottom half on every photo the spy builds saw */
#define LD_WAIT_MS   120000        /* how long Canon is held at most */
#define LD_SIZES_MAX 0             /* r3 0: JPEG L only */

static const struct { uint32_t addr, insn; const char *name; } dh[2] = {
    { 0xFF888884u, 0xE92D4FF8u, "sdfExecuteYuvToJpegPath/F" },
    { 0xFF8867A0u, 0xE92D47F0u, "sdfExecuteYuvToJpegPath/R" },
};

static ld_direct_want_fn  want_fn;
static ld_direct_work_fn  work_fn;
static ld_direct_after_fn after_fn;
static struct semaphore *req, *done;
static int hooked;
static volatile int holding, working, stop, skipped;
static volatile int job_w, job_h;
static volatile uint32_t job_top, job_bottom, bottom_seen;

static uint32_t peek32(uint32_t a)
{
#ifdef LD_DIRECT_TEST
    return direct_test_peek32(a);
#else
    return *(volatile uint32_t *)a;
#endif
}

/* RAM: a plain or uncached address below 512 MB */
static int is_ram(uint32_t a)
{
    uint32_t p = a & ~0x40000000u;
    return a && !(a & 3) && p >= 0x1000 && p < 0x20000000u;
}

/* a task with interrupts on: it may wait */
static int can_wait(uint32_t cpsr)
{
    return (cpsr & 0x1F) != 0x12 && (cpsr & 0x1F) != 0x11 && !(cpsr & 0x80);
}

#ifdef LD_DIAG
#ifndef LD_DIRECT_TEST
#include <edmac.h>
#endif
/*
 * Diagnostic build (LD_DIAG=1): what Canon hands its encoder for every
 * picture size and quality, to bring M and S in. Each /F and /R call is
 * noted (size code r3, address, the size table's width and height for
 * that code, a checksum of the first 2 KB where the bottom half was last
 * seen for this size and of what /R hands over), read by lutdev.c's UI
 * task (ld_direct_diag) and logged. Nothing else changes: only L gets
 * the LUT, as always.
 */
#define DIAG_N 32
static ld_direct_diag_ev diag[DIAG_N];
static volatile uint32_t diag_w, diag_r;
static uint32_t last_r[8];               /* /R's address, by size code */
static volatile int last_sz = -1;

static uint32_t diag_sum(uint32_t a)
{
    uint32_t s = 0, i;
    if (!is_ram(a) || !is_ram(a + 2044)) return 0;
    for (i = 0; i < 2048; i += 4) s = s * 31u + peek32((a & ~0x40000000u) + i);
    return s;
}

static void diag_note(int kind, uint32_t *regs)
{
    static const int8_t off[8] = { 0x58, 0x60, 0x78, -1, -1, 0x68, 0x70, -1 };
    ld_direct_diag_ev *e;
    uint32_t old = cli(), w = diag_w, tbl;
    if (w - diag_r >= DIAG_N) { sei(old); return; }
    diag_w = w + 1;
    sei(old);
    e = &diag[w % DIAG_N];
    memset(e, 0, sizeof *e);
    e->t = get_ms_clock();
    e->kind = kind;
    e->r0 = regs[0]; e->r1 = regs[1]; e->r2 = regs[2]; e->r3 = regs[3];
    e->cpsr = regs[-1];
#ifndef LD_DIRECT_TEST
    {   /* the encoder's read DMA as Canon last set it: at /R, the top half's transfer */
        struct edmac_info ei = edmac_get_info(13);
        e->dma_addr = edmac_get_address(13);
        e->dma_size = edmac_get_total_size(&ei, 1);
        e->dma_xa = ei.xa; e->dma_ya = ei.ya; e->dma_xn = ei.xn; e->dma_yn = ei.yn; e->dma_xb = ei.xb; e->dma_yb = ei.yb;
    }
#endif
    if (kind == 'F') {
        uint32_t sz = regs[3];
        tbl = peek32(LD_STATE + 0xA8);
        if (sz < 8 && off[sz] >= 0 && is_ram(tbl)) {
            e->w = (int)peek32(tbl + (uint32_t)off[sz]);
            e->h = (int)peek32(tbl + (uint32_t)off[sz] + 4);
        }
        if (sz < 8) { e->guess = last_r[sz]; e->sum = diag_sum(last_r[sz]); last_sz = (int)sz; }
        e->sum_top = diag_sum(regs[0]);
    } else {
        e->sum = diag_sum(regs[0]);
        if (last_sz >= 0 && last_sz < 8 && is_ram(regs[0])) last_r[last_sz] = regs[0];
    }
    e->ready = 1;
}

int ld_direct_diag(ld_direct_diag_ev *out)
{
    ld_direct_diag_ev *e;
    if (diag_r == diag_w) return 0;
    e = &diag[diag_r % DIAG_N];
    if (!e->ready) return 0;
    *out = *e;
    e->ready = 0;
    diag_r++;
    return 1;
}
#endif

static void direct_cbr(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    uint32_t tbl, top, bot, top_end, half;
    int w, h;
    (void)stack;
#ifdef LD_DIAG
    diag_note(pc == dh[1].addr ? 'R' : 'F', regs);
#endif
    if (pc == dh[1].addr) {                      /* /R: remember the bottom half */
        if (is_ram(regs[0])) bottom_seen = regs[0];
        return;
    }
    if (pc != dh[0].addr) return;
    /* r3: the picture size, 0 L, 1 M, 2 S (diag 1: Fine and Normal alike,
     * the size table at +0x58, +0x60, +0x78). L only: for M and S Canon
     * develops the full picture and scales it on the way to the encoder
     * (diag 2), so they would take as long as L; the owner keeps L. */
    /* every photo is offered (beta 21: lutdev.c matches it to its shot) */
    if (!want_fn || !want_fn((int)regs[3])) return;
    if (!can_wait(regs[-1]) || regs[3] > LD_SIZES_MAX) return;   /* not a task, or not a size we know */
    tbl = peek32(LD_STATE + 0xA8);
    if (!is_ram(tbl)) return;
    {
        static const uint8_t off[3] = { 0x58, 0x60, 0x78 };
        w = (int)peek32(tbl + off[regs[3]]);
        h = (int)peek32(tbl + off[regs[3]] + 4);
    }
    top = regs[0];
    if (w < 16 || w > 8192 || (w & 1) || h < 16 || h > 8192 || (h & 1) || !is_ram(top)) return;
    half = (uint32_t)(h / 2) * (uint32_t)w * 2u;
    top_end = (top & ~0x40000000u) + half;
    bot = bottom_seen;
    if (!is_ram(bot) || (bot & ~0x40000000u) < top_end || !is_ram(bot + half - 4)) bot = LD_BOT_GUESS;
    bottom_seen = 0;                             /* each photo its own */
    if (working) { skipped++; return; }          /* the photo before still in our hands */
    while (take_semaphore(done, 1) == 0) ;      /* nothing stale */
    job_top = top; job_bottom = bot; job_w = w; job_h = h;
    stop = 0;
    working = 1;
    holding = 1;
    give_semaphore(req);
    if (take_semaphore(done, LD_WAIT_MS) != 0) {
        stop = 1;                                /* our task stops at the next band */
        take_semaphore(done, 10000);
    }
    holding = 0;
}

static void direct_task(void *unused)
{
    (void)unused;
    for (;;) {
        int rc, t0, ms;
        take_semaphore(req, 0);
        t0 = get_ms_clock();
        rc = work_fn ? work_fn((uintptr_t)job_top, (uintptr_t)job_bottom, job_w, job_h, &stop) : -1;
        ms = get_ms_clock() - t0;
        if (stop && rc == 0) rc = LD_DIRECT_TIMEOUT;
        give_semaphore(done);                    /* Canon goes on */
        working = 0;
        if (after_fn) {
            while (skipped) { skipped--; after_fn(LD_DIRECT_BUSY, 0, job_w, job_h); }
            after_fn(rc, ms, job_w, job_h);
        }
    }
}

int ld_direct_start(ld_direct_want_fn want, ld_direct_work_fn work, ld_direct_after_fn after)
{
    int i;
    if (hooked) return 0;
    if (!strstr(camera_model, "5D Mark II") || strncmp(firmware_version, "2.1.2", 5)) return -1;
    for (i = 0; i < 2; i++)
        if (peek32(dh[i].addr) != dh[i].insn) return -2;
    want_fn = want; work_fn = work; after_fn = after;
    req = create_named_semaphore("lutdev_direct_req", 0);
    done = create_named_semaphore("lutdev_direct_done", 0);
    if (!req || !done) return -3;
    task_create("lutdev_direct", 0x1e, 0x2000, direct_task, 0);
    /* /R first: /F must never run without it */
    if (patch_hook_function(dh[1].addr, dh[1].insn, direct_cbr, dh[1].name)) return -4;
    if (patch_hook_function(dh[0].addr, dh[0].insn, direct_cbr, dh[0].name)) {
        unpatch_memory(dh[1].addr);
        return -5;
    }
    hooked = 1;
    return 0;
}

int ld_direct_hooked(void) { return hooked; }
int ld_direct_busy(void)   { return holding || working; }
