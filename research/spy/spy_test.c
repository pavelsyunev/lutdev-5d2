/* spy_test.c - desktop test of module/ld_spy.c: hooks are installed, events
 * logged, the delays kept, the input buffers dumped once, and no wait in an
 * interrupt. Time runs 100x faster than on the camera. */
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include "spy_test.h"
#include "ld_spy.h"

const char *camera_model = "Canon EOS 5D Mark II", *firmware_version = "2.1.2 (test)";
static char dir[256];
static int fake_ms;                          /* the camera's clock */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;

uint32_t get_us_clock(void) { return (uint32_t)fake_ms * 1000u; }
int get_ms_clock(void) { return fake_ms; }
void msleep(int ms) { while (ms > 0) { int s = ms > 100 ? 100 : ms; usleep(s * 10); pthread_mutex_lock(&mu); fake_ms += s; pthread_mutex_unlock(&mu); ms -= s; } }

struct semaphore { pthread_mutex_t m; pthread_cond_t c; int n; };
struct semaphore *create_named_semaphore(const char *name, int initial)
{ struct semaphore *s = calloc(1, sizeof *s); (void)name; pthread_mutex_init(&s->m, 0); pthread_cond_init(&s->c, 0); s->n = initial; return s; }
int take_semaphore(struct semaphore *s, int timeout)
{
    struct timespec t; int rc = 0;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_nsec += (long)timeout * 10000L;     /* 100x faster */
    t.tv_sec += t.tv_nsec / 1000000000L; t.tv_nsec %= 1000000000L;
    pthread_mutex_lock(&s->m);
    while (!s->n && rc == 0) rc = pthread_cond_timedwait(&s->c, &s->m, &t);
    if (s->n) { s->n--; rc = 0; } else rc = 9;
    pthread_mutex_unlock(&s->m);
    return rc;
}
int give_semaphore(struct semaphore *s) { pthread_mutex_lock(&s->m); s->n++; pthread_cond_signal(&s->c); pthread_mutex_unlock(&s->m); return 0; }
static void *tramp(void *a) { void **p = a; ((void (*)(void *))p[0])(p[1]); return 0; }
void task_create(const char *name, int prio, int stack, void (*fn)(void *), void *arg)
{ static void *args[8][2]; static int n; pthread_t t; (void)name; (void)prio; (void)stack; args[n][0] = (void *)fn; args[n][1] = arg; pthread_create(&t, 0, tramp, args[n++]); pthread_detach(t); }

static struct { uint32_t addr; patch_hook_function_cbr f; } hk[32];
static int nhk;
int patch_hook_function(uintptr_t addr, uint32_t orig, patch_hook_function_cbr f, const char *d)
{ (void)orig; (void)d; if (addr == 0xFFA59480) return 0x10; /* a cache collision */ hk[nhk].addr = (uint32_t)addr; hk[nhk++].f = f; return 0; }

static FILE *open_in(const char *p, const char *mode) { char q[512]; const char *b = strrchr(p, '/'); snprintf(q, sizeof q, "%s/%s", dir, b ? b + 1 : p); return fopen(q, mode); }
FILE *FIO_CreateFileOrAppend(const char *p) { return open_in(p, "ab"); }
FILE *FIO_CreateFile(const char *p) { return open_in(p, "wb"); }
int FIO_WriteFile(FILE *f, const void *b, size_t n) { return (int)fwrite(b, 1, n, f); }
void FIO_CloseFile(FILE *f) { fclose(f); }

/* the camera's memory: the hooked instructions, Canon's blocks, its picture */
#define PIC 0x10000000u
static uint8_t *pic;                         /* 5616 x 3744 x 2 */
uint32_t spy_test_peek32(uint32_t a)
{
    static const uint32_t rom[][2] = {
        {0xFF888884,0xE92D4FF8},{0xFF8867A0,0xE92D47F0},{0xFFA594C4,0xE92D43F0},{0xFFA59430,0xE92D40FE},
        {0xFFA59480,0xE92D403E},{0xFF889374,0xE92D4070},{0xFF8896F8,0xE92D4070},{0xFF88AA40,0xE92D40FE},
        {0xFF887918,0xE92D40FE},{0xFF88AB70,0x12345678 /* another firmware */},{0xFF887BA8,0xE92D40F8},
        {0xFF887EF4,0xE92D40FE},{0xFF88AFCC,0xE92D40F8}};
    int i;
    for (i = 0; i < (int)(sizeof rom / sizeof rom[0]); i++) if (rom[i][0] == a) return rom[i][1];
    if (a == 0x369C + 0xA8) return 0x00100000;          /* the size table */
    if (a == 0x00100000 + 0x58) return 5616;
    if (a == 0x00100000 + 0x5C) return 3744;
    if (a == 0x00100000 + 0x60) return 3861;            /* M: odd, refused */
    return a ^ 0x5A5A0000u;                  /* any other RAM: a pattern */
}
static uint8_t bot[1 << 20];
void *spy_test_ptr(uint32_t a)
{
    if (a >= PIC && a < PIC + 5616u * 3744u * 2u) return pic + (a - PIC);
    if (a >= 0x5E000000u && a < 0x5E000000u + sizeof bot) return bot + (a - 0x5E000000u);
    return 0;
}
struct edmac_info edmac_get_info(uint32_t ch) { struct edmac_info e = { 1, 2, 3, 4, 5, 11232, 6, 1871, 7, 8, 9 }; (void)ch; return e; }
uint32_t edmac_get_address(uint32_t ch) { return ch == 13 ? 0x5F40D600u : 0x1000u * ch; }
uint32_t edmac_get_total_size(struct edmac_info *info, int k) { (void)info; (void)k; return 42052608; }

static int inplace_calls, inplace_w, inplace_h;
static uint32_t inplace_a, inplace_b;
static int inplace_bits[8];
int ld_inplace(uint32_t yuv, uint32_t bottom, int w, int h, int bits, char *what, int whatn)
{
    inplace_bits[inplace_calls & 7] = bits;
    inplace_calls++; inplace_a = yuv; inplace_b = bottom; inplace_w = w; inplace_h = h;
    msleep(14000);                           /* about what the camera will take */
    snprintf(what, (size_t)whatn, "Test LUT +grain +frame");
    return 14000;
}

static int watch_calls;
int ld_spy_watch(char *what, int whatn) { static int last = -1; int now = fake_ms / 5000; watch_calls++; if (now == last) return 0; last = now; snprintf(what, (size_t)whatn, "camera: job state %d, file number 1", now & 1); return 1; }

static int fails;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); fails++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static void call(uint32_t addr, uint32_t r0, uint32_t r1, uint32_t r2, uint32_t r3, uint32_t cpsr)
{
    uint32_t frame[1 + 14] = { cpsr, r0, r1, r2, r3 }, stack[4] = { 0x77, 0x88 };
    int i;
    frame[14] = 0xFF800000;                  /* lr */
    for (i = 0; i < nhk; i++) if (hk[i].addr == addr) hk[i].f(frame + 1, stack, addr);
}

static char *slurp(const char *name)
{
    static char buf[1 << 20]; FILE *f = open_in(name, "rb"); size_t n;
    if (!f) return 0;
    n = fread(buf, 1, sizeof buf - 1, f); fclose(f); buf[n] = 0; return buf;
}

static int count(const char *log, const char *what)
{ int n = 0; const char *p = log; while ((p = strstr(p, what)) != 0) { n++; p++; } return n; }

static void shot(int size)
{
    msleep(3000);
    call(0xFF88AA40, 1, 2, 0x80000000u, 3, 0x13);                     /* stage */
    call(0xFF888884, PIC, 0, 0x0004F000u, (uint32_t)size, 0x13);       /* the photo, in a task */
    call(0xFFA594C4, 0x0002AB90u, 0, 0, 0, 0x13);                       /* TTJ start */
    call(0xFFA59430, 0x2a5000, 0, 0, 0, 0x92);                          /* complete, in an IRQ */
    call(0xFF8867A0, 0x5E000000u, 0, 0x0004F000u, 0, 0x13);            /* /R: no job, gives the bottom half */
    call(0xFF887BA8, 0, 0, 0, 0, 0x13);                                  /* complete /R */
}

int main(void)
{
    char *log; int i, t0, waited;
    snprintf(dir, sizeof dir, "/tmp/spytest.%d", (int)getpid()); mkdir(dir, 0700);
    pic = malloc(5616u * 3744u * 2u);
    for (i = 0; i < 5616 * 3744 * 2; i++) pic[i] = (uint8_t)(i / 11232);   /* a row's bytes: its number */
    for (i = 0; i < (int)sizeof bot; i++) bot[i] = (uint8_t)(200 + i / 11232);

    CHECK(ld_spy_start() == 11, "11 hooks on (one skipped as another firmware, none failed here)");
    shot(0);                                 /* photo 1: middle saved */
    t0 = get_ms_clock(); shot(0); waited = get_ms_clock() - t0;   /* photo 2: LUT */
    shot(0);                                 /* photo 3: LUT */
    shot(1);                                 /* photo 4: M, left alone */
    msleep(3000);
    call(0xFF888884, PIC, 0, 0, 0, 0x92);    /* in an interrupt */
    usleep(400000);
    log = slurp("LUTSPY.LOG");
    CHECK(log != 0, "LUTSPY.LOG written");
    if (!log) return 1;
    CHECK(watch_calls > 10 && count(log, "camera: job state") >= 2, "timeline noted (%d polls)", watch_calls);
    CHECK(inplace_calls == 3 && inplace_a == PIC && inplace_b == 0x5E000000u && inplace_w == 5616 && inplace_h == 3744,
          "LUT in place on photos 1, 2, 3: top half at Canon's buffer, bottom half where /R said (%d, %08X)", inplace_calls, inplace_b);
    CHECK(strstr(log, "EDMAC 13: addr 5F40D600 size 42052608 xa 11232") != 0, "the encoder's read DMA is logged");
    CHECK(waited >= 14000 + 3000, "Canon waited for it (%d ms)", waited);
    CHECK(count(log, "Canon waited") == 3, "three photos waited for (%d)", count(log, "Canon waited"));
    CHECK(strstr(log, "photo 1: 5616x3744, top half at 10000000, bottom half at 5E000000: Test LUT +grain +frame, 14000 ms") != 0, "result line");
    CHECK(strstr(log, "(not JPEG L: left alone)") != 0, "other sizes left alone");
    CHECK(strstr(log, "(cannot wait here)") != 0, "no wait inside an interrupt");
    CHECK(count(log, "sdfExecuteYuvToJpegPath/R r0=") == 4 && count(log, "(LUT in place") == 3, "/R never starts a job");
    CHECK(strstr(log, "TTJ JpCoreCompleteCBR r0=002A5000") != 0, "interrupt-time event logged");
    printf("%s\n", fails ? "SOME FAILED" : "all passed");
    return fails != 0;
}
