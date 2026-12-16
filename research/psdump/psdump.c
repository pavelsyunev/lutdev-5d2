/*
 * psdump.mo 2 -- read-only look at the 5D Mark II's picture styles.
 *
 * Asks Canon's property manager for each picture style property once a
 * second (firmware 2.1.2 getter at 0xFF85F344, the one ML's stubs list as
 * _prop_get_value) and writes a copy to the card whenever one changes.
 * Nothing is ever written to the camera's settings.
 *
 * (psdump 1 used ML's module property handlers; on this build they are
 * never registered with Canon once ML is up, so it saw nothing.)
 *
 *   ML/LOGS/PSx_n.BIN   property x (A..P, see PSDUMP.LOG), its n-th version
 *   ML/LOGS/PSDUMP.LOG  every change, small properties in hex
 */
#include <dryos.h>
#include <module.h>
#include <fio-ml.h>
#include <beep.h>

#define PSD_LOG  "ML/LOGS/PSDUMP.LOG"
#define BIG      20000
#define SMALLB    256

typedef int (*getter_t)(unsigned prop, void **addr, size_t *len);
#define FW_GET ((getter_t)0xFF85F344)

static const unsigned props[] = {
    0x80000028,                                         /* A  style in use */
    0x02060001, 0x02060002, 0x02060003, 0x02060004,     /* B..E std portrait landscape neutral */
    0x02060005, 0x02060006,                             /* F, G faithful monochrome */
    0x02060007, 0x02060008, 0x02060009,                 /* H..J user 1..3 settings */
    0x0206000a, 0x0206000b, 0x0206000c,                 /* K..M user 1..3 base style */
    0x04010001, 0x04010003, 0x04010005,                 /* N..P user 1..3 PC_FLAVOR param */
};
#define NP ((int)(sizeof props / sizeof props[0]))

static uint8_t big[3][BIG], small[NP - 3][SMALLB], tmp[BIG];
static uint32_t have_len[NP];
static int seq[NP], failed[NP], known[NP];

static uint8_t *slot(int i) { return i >= NP - 3 ? big[i - (NP - 3)] : small[i]; }
static unsigned cap(int i) { return i >= NP - 3 ? BIG : SMALLB; }

static void psd_log(const char *fmt, ...)
{
    char b[400]; va_list ap; FILE *f; int n;
    va_start(ap, fmt); n = vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    if (n <= 0) return;
    if (n > (int)sizeof b - 1) n = sizeof b - 1;
    f = FIO_CreateFileOrAppend(PSD_LOG);
    if (f) { FIO_WriteFile(f, b, (size_t)n); FIO_CloseFile(f); }
}

static void psd_poll(int i)
{
    void *addr = 0; size_t len = 0; unsigned n;
    int err = FW_GET(props[i], &addr, &len);
    if (err || !addr) {
        if (!failed[i]) psd_log("%08x: not readable (err %d)\n", props[i], err);
        failed[i] = 1; return;
    }
    n = len < cap(i) ? len : cap(i);
    memcpy(tmp, addr, n);
    if (known[i] && n == have_len[i] && !memcmp(tmp, slot(i), n)) return;
    memcpy(slot(i), tmp, n); have_len[i] = n; known[i] = 1;
    if (seq[i] < 36) {
        char name[32], hex[200]; FILE *f; unsigned k, m = 0;
        /* ML's snprintf has no %c or %u: the name is put together by hand */
        memcpy(name, "ML/LOGS/PSx_y.BIN", 18);
        name[10] = (char)('A' + i);
        name[12] = (char)(seq[i] < 10 ? '0' + seq[i] : 'A' + seq[i] - 10);
        f = FIO_CreateFile(name);
        if (f) { FIO_WriteFile(f, tmp, n); FIO_CloseFile(f); }
        hex[0] = 0;
        for (k = 0; k < n && k < 64 && m < sizeof hex - 4; k++) m += snprintf(hex + m, sizeof hex - m, "%02x", tmp[k]);
        psd_log("%s %08x: %d bytes (of %d)%s %s\n", name, props[i], (int)n, (int)len, f ? "" : " NOT WRITTEN", hex);
        seq[i]++;
    }
}

static void psd_task(void *unused)
{
    int i, round = 0;
    msleep(4000);
    psd_log("psdump 2 started\n");
    for (;;) {
        for (i = 0; i < NP; i++) psd_poll(i);
        if (++round == 1) { psd_log("first round done\n"); beep(); }
        msleep(1000);
    }
}

static unsigned int psd_init(void)
{
    task_create("psdump", 0x1e, 0x2000, psd_task, 0);
    return 0;
}
static unsigned int psd_deinit(void) { return 0; }

MODULE_INFO_START()
    MODULE_INIT(psd_init)
    MODULE_DEINIT(psd_deinit)
MODULE_INFO_END()
