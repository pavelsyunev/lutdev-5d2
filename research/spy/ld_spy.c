/*
 * ld_spy.c - debug builds only (LD_SPY). Watches how Canon's firmware
 * turns a photo into a JPEG with its hardware engine (JPCORE), for the
 * research on putting the LUT in before Canon's own encoder.
 * EOS 5D Mark II, firmware 2.1.2 only; see research/jpcore_5d2.md.
 *
 * It hooks a few of Canon's develop functions (Magic Lantern's
 * patch_hook_function: a branch locked in the instruction cache; nothing
 * is written to the camera's flash, all is gone at power off) and notes
 * their arguments and the parameter blocks into a ring in RAM. A task of
 * ours writes the ring to ML/LOGS/LUTSPY.LOG.
 *
 Spy 2, path B: just before Canon's hardware encoder compresses a photo
 * (JPEG L), the LUT, frame and grain chosen in the menu are put over
 * Canon's own picture in place (ld_inplace in lutdev.c, engine/ld_yuv.c),
 * by our task, while Canon's waits. Canon keeps the bottom half of the
 * picture apart from the top half (spy 2: the last 90 rows were left out);
 * its address is taken from sdfExecuteYuvToJpegPath/R (r0, 0x5E000000 on
 * every photo, and the encoder's read DMA, channel 13, reads it there).
 * Spy 4 showed the time goes to the LUT itself (memory 1-3 s of 30), so
 * spy 5 adds a colour cache (exact: the LUT results of recent colours),
 * 4096 entries on odd photos, 16384 on even ones. Spy 5 showed the big
 * cache slower on foliage: the 8 KB data cache, not the instructions,
 * sets the pace. Spy 6 compares four ways band by band (ld_inplace),
 * measures the CPU and its memory once (ld_bench, since removed) and notes the camera's
 * job state and file number as they change (ld_spy_watch), so the time
 * the card lamp is on can be laid against ours. Spy 6: the new layout
 * gained nothing (the CPU, about 160 MHz, not the memory, sets the pace)
 * and the lamp stays on 14-17 s after the camera's job is done; spy 7
 * keeps the colour cache only where it pays and notes the card lamp.
 * Spy 7: the lamp goes off 0.04 s after the job (no hidden card time);
 * even at 92 % cache hits 25 s: the rest of the loop costs. Spy 8 runs
 * the faster loop (ld_yuv_span2) and profiles nine ways on a copy.
 * Spy 8: v2 15.4 s simple, 26.0 foliage (spy 7: 25.5, 33.6). Spy 9:
 * cache always on, profile of bigger caches and grain / frame apart.
 * Spy 9: 14.5 / 23.8 / 22.0 s; grain about 9 s on the simple photo, three
 * times the model: spy 10 checks whether malloc gave uncached memory.
 *
 * Hooks never sleep in an interrupt or with interrupts disabled. GPL v2.
 */
#ifdef LD_SPY

#ifdef LD_SPY_TEST
#include "spy_test.h"          /* desktop test, see sim/spy_test.c */
#else
#include <dryos.h>
#include <tasks.h>
#include <fio-ml.h>
#include <patch.h>
#include <mem.h>
#include <propvalues.h>
#include <edmac.h>
#endif
#include "ld_spy.h"

#define SPY_LOG   "ML/LOGS/LUTSPY.LOG"
#define SPY_BOT_GUESS 0x5E000000u
#define SPY_DUMP  (1024 * 1024)
#ifndef SPY_PTR
#define SPY_PTR(a) UNCACHEABLE(a)     /* the encoder's input was written by DMA */
#endif

/* Canon's RAM: shooting/develop state and the [TTJ] argument block */
#define SPY_STATE 0x0000369Cu
#define SPY_ARGS  0x0002AB90u

enum { K_EXEC, K_STAGE, K_DONE, K_TTJ, K_ISR };

typedef struct {
    uint32_t    addr, insn;           /* where, and the instruction expected there */
    const char *name;
    int         kind;
} spy_hook;

static const spy_hook hooks[] = {
    { 0xFF888884, 0xE92D4FF8, "sdfExecuteYuvToJpegPath/F", K_EXEC  },
    { 0xFF8867A0, 0xE92D47F0, "sdfExecuteYuvToJpegPath/R", K_EXEC  },
    { 0xFFA594C4, 0xE92D43F0, "TTJ start",                 K_TTJ   },
    { 0xFFA59430, 0xE92D40FE, "TTJ JpCoreCompleteCBR",     K_ISR   },
    { 0xFFA59480, 0xE92D403E, "TTJ JpCoreErrorCBR",        K_ISR   },
    { 0xFF889374, 0xE92D4070, "SDS overrun A",             K_ISR   },
    { 0xFF8896F8, 0xE92D4070, "SDS overrun B",             K_ISR   },
    { 0xFF88AA40, 0xE92D40FE, "sdsYuvToJpegCompression/F", K_STAGE },
    { 0xFF887918, 0xE92D40FE, "sdsYuvToJpegCompression/R", K_STAGE },
    { 0xFF88AB70, 0xE92D4070, "sdsYuvToJpegComplete/F",    K_DONE  },
    { 0xFF887BA8, 0xE92D40F8, "sdsYuvToJpegComplete/R",    K_DONE  },
    { 0xFF887EF4, 0xE92D40FE, "sdsYuvToDcfCompression",    K_STAGE },
    { 0xFF88AFCC, 0xE92D40F8, "DISP jpeg/F",               K_STAGE },
};
#define NHOOK ((int)(sizeof(hooks) / sizeof(hooks[0])))

int ld_inplace(uint32_t top, uint32_t bottom, int w, int h, int bits, char *what, int whatn);   /* lutdev.c */
int ld_spy_watch(char *what, int whatn);

/* --------------------------------------------------------- the ring ---- */

#define RING   64                     /* on the heap: the module's own size is near its limit */
#define BLOB   0xC0

typedef struct {
    uint32_t t_us;
    uint16_t hook, kind;
    uint32_t r[4], s[2], lr, cpsr;
    uint32_t blob_addr;                /* 0: no blob */
    volatile uint32_t ready;           /* set last: the writer may read it */
    uint8_t  blob[BLOB];
    int32_t  note;                     /* delay ms, or -1 */
} spy_ev;

static spy_ev  *ring;
static volatile uint32_t ring_w, ring_r, ring_lost;

/* the work our task does while Canon waits */
enum { JOB_DUMP = 1, JOB_LUT = 2 };
static volatile int shot_n;
static volatile int job, job_w, job_h, job_photo;
static volatile uint32_t job_addr, job_bottom;
static volatile uint32_t bottom_seen;          /* /R's r0: the picture's bottom half */
static struct semaphore *dump_req, *dump_done;

static uint32_t spy_peek32(uint32_t a)
{
#ifdef LD_SPY_TEST
    return spy_test_peek32(a);
#else
    return *(volatile uint32_t *)a;
#endif
}

static void spy_copy(uint8_t *d, uint32_t a, int n)
{
    int i;
    for (i = 0; i < n; i += 4) {
        uint32_t v = spy_peek32(a + (uint32_t)i);
        memcpy(d + i, &v, 4);
    }
}

/* RAM we may read: a plain or uncached address below 512 MB */
static int spy_ram(uint32_t a)
{
    uint32_t p = a & ~0x40000000u;
    return a && !(a & 3) && p >= 0x1000 && p < 0x20000000u;
}

/* a slot of the ring, taken with interrupts off (hooks run in tasks and in
 * interrupts); the caller fills it and sets ready */
static spy_ev *spy_new(int hook, uint32_t *regs, uint32_t *stack)
{
    uint32_t old = cli(), w = ring_w;
    spy_ev *e;
    if (!ring || w - ring_r >= RING) { ring_lost++; sei(old); return 0; }
    ring_w = w + 1;
    sei(old);
    e = &ring[w % RING];
    memset(e, 0, sizeof *e);
    e->t_us = (uint32_t)get_us_clock();
    e->hook = (uint16_t)hook;
    e->kind = (uint16_t)hooks[hook].kind;
    e->r[0] = regs[0]; e->r[1] = regs[1]; e->r[2] = regs[2]; e->r[3] = regs[3];
    e->lr = regs[13];
    e->cpsr = regs[-1];
    if (stack) { e->s[0] = stack[0]; e->s[1] = stack[1]; }
    e->note = -1;
    return e;
}

static void spy_commit(spy_ev *e) { e->ready = 1; }

/* may this hook sleep: a task, interrupts on */
static int spy_can_sleep(uint32_t cpsr)
{
    return (cpsr & 0x1F) != 0x12 && (cpsr & 0x1F) != 0x11 && !(cpsr & 0x80);
}

static int spy_index(uint32_t pc)
{
    int i;
    for (i = 0; i < NHOOK; i++) if (hooks[i].addr == pc) return i;
    return -1;
}

/* What to do with this photo: -5 save its middle rows, -6 the LUT,
 * -4 not JPEG L (left alone), -2 cannot wait here. Reads the picture size
 * as sdfExecuteYuvToJpegPath does: a table at state +0xA8, by size. */
static int spy_job(uint32_t *regs)
{
    static const int8_t off[8] = { 0x58, 0x60, 0x78, -1, -1, 0x68, 0x70, -1 };
    uint32_t sz = regs[3], tbl;
    int n = shot_n++;
    if (!spy_can_sleep(regs[-1])) return -2;
    if (sz != 0) return -4;
    tbl = spy_peek32(SPY_STATE + 0xA8);
    if (!spy_ram(tbl)) return -4;
    job_w = (int)spy_peek32(tbl + (uint32_t)off[sz]);
    job_h = (int)spy_peek32(tbl + (uint32_t)off[sz] + 4);
    job_addr = regs[0];
    job_photo = n + 1;
    if (job_w < 16 || job_w > 8192 || (job_w & 1) || job_h < 16 || job_h > 8192 || !spy_ram(job_addr)) return -4;
    /* the bottom half: where /R said, if it lies past the top half */
    job_bottom = bottom_seen;
    {
        uint32_t top_end = (job_addr & ~0x40000000u) + (uint32_t)(job_h / 2) * (uint32_t)job_w * 2u;
        uint32_t b = job_bottom & ~0x40000000u;
        if (!spy_ram(job_bottom) || b < top_end || !spy_ram(job_bottom + (uint32_t)(job_h / 2) * (uint32_t)job_w * 2u - 4))
            job_bottom = SPY_BOT_GUESS;     /* seen on every photo so far, and in the DMA */
    }
    job = JOB_LUT;
    return -6;
}

static void spy_hook_cbr(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    int h = spy_index(pc), kind, delay = 0;
    spy_ev *e;
    if (h < 0) return;
    kind = hooks[h].kind;
    e = spy_new(h, regs, kind == K_ISR ? 0 : stack);
    if (!e) return;

    if (kind == K_DONE) {
        /* the encoder's read DMA as it was used for this photo */
        struct edmac_info ei = edmac_get_info(13);
        uint32_t v[16];
        int k = 0;
        v[k++] = 0xED000013u; v[k++] = edmac_get_address(13); v[k++] = edmac_get_total_size(&ei, 1);
        v[k++] = ei.xa; v[k++] = ei.xb; v[k++] = ei.ya; v[k++] = ei.yb; v[k++] = ei.xn; v[k++] = ei.yn;
        v[k++] = ei.off1a; v[k++] = ei.off1b; v[k++] = ei.off2a; v[k++] = ei.off2b; v[k++] = ei.off3;
        v[k++] = edmac_get_address(4); v[k++] = edmac_get_address(0x11);
        e->blob_addr = 0xED000013u;
        memcpy(e->blob, v, sizeof v);
    } else if (kind == K_STAGE) {
        e->blob_addr = SPY_STATE;
        spy_copy(e->blob, SPY_STATE, BLOB);
    } else if (kind == K_TTJ) {
        uint32_t a = spy_ram(regs[0]) ? regs[0] : SPY_ARGS;
        e->blob_addr = a;
        spy_copy(e->blob, a, BLOB);
    } else if (kind == K_EXEC) {
        if (spy_ram(regs[2])) {                   /* the output: its first bytes */
            e->blob_addr = regs[2];
            spy_copy(e->blob, regs[2], 64);
        }
        if (pc == hooks[0].addr)                  /* the photo itself (/F) */
            delay = spy_job(regs);
        else if (spy_ram(regs[0]))                /* /R: the bottom half */
            bottom_seen = regs[0];
        e->note = delay;
    }
    spy_commit(e);

    if (delay == -6 || delay == -5) {
        int t0 = get_ms_clock();
        give_semaphore(dump_req);
        if (take_semaphore(dump_done, 120000) != 0) delay = -7;
        e = spy_new(h, regs, stack);           /* "done, Canon goes on" */
        if (e) { e->note = delay == -7 ? -7 : -100 - (get_ms_clock() - t0); spy_commit(e); }
    }
}

/* ------------------------------------------------------- the writer ---- */

static void spy_write(const char *fmt, ...)
{
    char buf[600];
    va_list ap;
    int n;
    FILE *f;
    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof(buf) - 2) n = sizeof(buf) - 2;
    buf[n++] = '\n';
    f = FIO_CreateFileOrAppend(SPY_LOG);
    if (f) { FIO_WriteFile(f, buf, (size_t)n); FIO_CloseFile(f); }
}

static void spy_write_blob(const uint8_t *b, uint32_t a, int n)
{
    int i, j;
    for (i = 0; i < n; i += 32) {
        char line[120];
        int k = snprintf(line, sizeof line, "    +%02X:", i);
        for (j = 0; j < 32 && i + j < n; j += 4) {
            uint32_t v;
            memcpy(&v, b + i + j, 4);
            k += snprintf(line + k, sizeof line - (size_t)k, " %08X", (unsigned)v);
        }
        spy_write("%s", line);
    }
    (void)a;
}

static void spy_flush(void)
{
    while (ring_r != ring_w) {
        spy_ev *e = &ring[ring_r % RING];
        if (!e->ready) break;                  /* still being filled */
        const spy_hook *h = &hooks[e->hook];
        char note[48] = "";
        if (e->note == -2)       snprintf(note, sizeof note, " (cannot wait here)");
        else if (e->note == -4)  snprintf(note, sizeof note, " (not JPEG L: left alone)");
        else if (e->note == -5)  snprintf(note, sizeof note, " (photo 1: saving its middle)");
        else if (e->note == -6)  snprintf(note, sizeof note, " (LUT in place...)");
        else if (e->note == -7)  snprintf(note, sizeof note, " (our task took over 120 s: going on)");
        else if (e->note <= -100) snprintf(note, sizeof note, " Canon waited %d ms, goes on", -100 - e->note);
        spy_write("%6d.%03d %s r0=%08X r1=%08X r2=%08X r3=%08X s0=%08X s1=%08X lr=%08X cpsr=%08X%s",
                  (int)(e->t_us / 1000000u), (int)(e->t_us / 1000u % 1000u), h->name, (unsigned)e->r[0], (unsigned)e->r[1], (unsigned)e->r[2],
                  (unsigned)e->r[3], (unsigned)e->s[0], (unsigned)e->s[1], (unsigned)e->lr,
                  (unsigned)e->cpsr, note);
        if (e->blob_addr)
        {
            spy_write("  [%08X]", (unsigned)e->blob_addr);
            if (e->blob_addr == 0xED000013u)
                spy_write("    EDMAC 13: addr %08X size %d xa %d xb %d ya %d yb %d xn %d yn %d off1a %d off1b %d off2a %d off2b %d off3 %d; addr ch4 %08X ch17 %08X",
                          (int)((uint32_t *)e->blob)[1], (int)((uint32_t *)e->blob)[2], (int)((uint32_t *)e->blob)[3], (int)((uint32_t *)e->blob)[4],
                          (int)((uint32_t *)e->blob)[5], (int)((uint32_t *)e->blob)[6], (int)((uint32_t *)e->blob)[7], (int)((uint32_t *)e->blob)[8],
                          (int)((uint32_t *)e->blob)[9], (int)((uint32_t *)e->blob)[10], (int)((uint32_t *)e->blob)[11], (int)((uint32_t *)e->blob)[12],
                          (int)((uint32_t *)e->blob)[13], (int)((uint32_t *)e->blob)[14], (int)((uint32_t *)e->blob)[15]);
            else
                spy_write_blob(e->blob, e->blob_addr, e->kind == K_EXEC ? 64 : BLOB);
        }
        e->ready = 0;
        ring_r++;
    }
    if (ring_lost) { spy_write("(%d events lost)", (int)ring_lost); ring_lost = 0; }
}

void ld_spy_note(const char *s)
{
    spy_write("%s", s);
}

static void spy_watch(void)
{
    char what[96];
    if (ld_spy_watch(what, sizeof what)) {
        uint32_t t = get_us_clock();
        spy_write("%6d.%03d %s", (int)(t / 1000000u), (int)(t / 1000u % 1000u), what);
    }
}

static void spy_task(void *unused)
{
    (void)unused;
    for (;;) {
        spy_watch();
        if (take_semaphore(dump_req, 20) == 0) {
            int w = job_w, h = job_h, rows = SPY_DUMP / (w * 2);
            uint32_t a = job_addr;
            spy_flush();
            (void)rows;
            {
                char what[480] = "";
                uint32_t bot = job_bottom;
                int ms = ld_inplace(a, bot, w, h, job_photo & 1 ? 12 : 14, what, sizeof what);
                spy_write("photo %d: %dx%d, top half at %08X, bottom half at %08X: %s, %d ms",
                          job_photo, w, h, (int)a, (int)bot, what, ms);
            }
            job = 0;
            give_semaphore(dump_done);
        }
        spy_flush();
    }
}

int ld_spy_start(void)
{
    int i, ok = 0;
    spy_write("== lutdev spy 10: the LUT before Canon's hardware JPEG encoder, cached memory + profile (debug build) ==");
    if (!strstr(camera_model, "5D Mark II") || strncmp(firmware_version, "2.1.2", 5)) {
        spy_write("not a 5D Mark II with firmware 2.1.2: no hooks");
        return -1;
    }
    ring = malloc(RING * sizeof(spy_ev));
    if (!ring) { spy_write("no memory for the spy: no hooks"); return -1; }
    memset(ring, 0, RING * sizeof(spy_ev));
    dump_req = create_named_semaphore("lutspy_req", 0);
    dump_done = create_named_semaphore("lutspy_done", 0);
    for (i = 0; i < NHOOK; i++) {
        uint32_t have = spy_peek32(hooks[i].addr);
        int err;
        if (have != hooks[i].insn) {
            spy_write("hook %08X %s: found %08X, expected %08X: skipped",
                      (unsigned)hooks[i].addr, hooks[i].name, (unsigned)have, (unsigned)hooks[i].insn);
            continue;
        }
        err = patch_hook_function(hooks[i].addr, hooks[i].insn, spy_hook_cbr, hooks[i].name);
        ok += !err;
        spy_write("hook %08X %s: %s (%x)", (unsigned)hooks[i].addr, hooks[i].name, err ? "FAILED" : "on", err);
    }
    spy_write("%d of %d hooks on; the LUT goes in before Canon's encoder on every photo, colour cache where it pays", ok, NHOOK);
    task_create("lutdev_spy", 0x1e, 0x2000, spy_task, 0);
    return ok;
}

#endif
