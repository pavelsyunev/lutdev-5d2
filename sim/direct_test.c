/* direct_test.c - desktop test of module/ld_direct.c: only on a 5D Mark II
 * 2.1.2 with the expected instructions; /R then /F hand the work the right
 * halves and size; Canon is held until the work is done; nothing waits in
 * an interrupt; other sizes, LUT off, a bad size table are left alone; a
 * work that will not finish is stopped. Time runs 100x faster. GPL v2. */
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include "direct_test.h"
#include "ld_direct.h"

const char *camera_model = "Canon EOS 5D Mark II", *firmware_version = "2.1.2 (test)";
static int fake_ms;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
int get_ms_clock(void) { int t; pthread_mutex_lock(&mu); t = fake_ms; pthread_mutex_unlock(&mu); return t; }
static void msleep(int ms) { while (ms > 0) { int s = ms > 100 ? 100 : ms; usleep(s * 10); pthread_mutex_lock(&mu); fake_ms += s; pthread_mutex_unlock(&mu); ms -= s; } }

struct semaphore { pthread_mutex_t m; pthread_cond_t c; int n; };
struct semaphore *create_named_semaphore(const char *name, int initial)
{ struct semaphore *s = calloc(1, sizeof *s); (void)name; pthread_mutex_init(&s->m, 0); pthread_cond_init(&s->c, 0); s->n = initial; return s; }
int take_semaphore(struct semaphore *s, int timeout)
{
    struct timespec t; int rc = 0;
    clock_gettime(CLOCK_REALTIME, &t);
    if (timeout <= 0) timeout = 1 << 24;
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

static struct { uint32_t addr; patch_hook_function_cbr f; } hk[8];
static int nhk, unpatched;
int patch_hook_function(uintptr_t addr, uint32_t orig, patch_hook_function_cbr f, const char *d)
{ (void)orig; (void)d; hk[nhk].addr = (uint32_t)addr; hk[nhk++].f = f; return 0; }
int unpatch_memory(uintptr_t addr) { (void)addr; unpatched++; return 0; }

static uint32_t rom_f = 0xE92D4FF8, size_tbl = 0x00500000;
uint32_t direct_test_peek32(uint32_t a)
{
    if (a == 0xFF888884) return rom_f;
    if (a == 0xFF8867A0) return 0xE92D47F0;
    if (a == 0x0000369C + 0xA8) return size_tbl;
    if (a == 0x00500000 + 0x58) return 5616;
    if (a == 0x00500000 + 0x5C) return 3744;
    if (a == 0x00500000 + 0x60) return 4080;  /* M */
    if (a == 0x00500000 + 0x64) return 2720;
    if (a == 0x00500000 + 0x78) return 2784;  /* S */
    if (a == 0x00500000 + 0x7C) return 1856;
    if (a == 0x00600000 + 0x58) return 5617;  /* odd width: nonsense */
    if (a == 0x00600000 + 0x5C) return 3744;
    return 0;
}

static volatile int want = 1, works, after_rc = 1, after_n, work_ms = 15000, wait_stop;
static volatile uint32_t got_top, got_bot;
static volatile int got_w, got_h;
static volatile int offers, offer_size = -1;
static int w_want(int size) { offers++; offer_size = size; return want; }
static int w_work(uintptr_t top, uintptr_t bottom, int w, int h, volatile int *stop)
{
    int t0 = get_ms_clock();
    got_top = top; got_bot = bottom; got_w = w; got_h = h; works++;
    if (wait_stop) { while (!*stop) msleep(100); return 0; }
    while (get_ms_clock() - t0 < work_ms) msleep(100);
    return 0;
}
static void w_after(int rc, int ms, int w, int h) { (void)ms; (void)w; (void)h; after_rc = rc; after_n++; }

static int fails;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); fails++; } printf(__VA_ARGS__); printf("\n"); } while (0)

/* Canon reaching a hooked address */
static void call(uint32_t addr, uint32_t r0, uint32_t r3, uint32_t cpsr)
{
    uint32_t regs[15] = { 0 }, stack[4] = { 0 };
    int i;
    regs[0] = cpsr;                       /* regs[-1] */
    regs[1] = r0; regs[4] = r3;
    for (i = 0; i < nhk; i++) if (hk[i].addr == addr) hk[i].f(regs + 1, stack, addr);
}
#define F 0xFF888884u
#define R 0xFF8867A0u
#define TASK 0x13u                        /* SVC, interrupts on */

int main(void)
{
    int t0, n;
    camera_model = "Canon EOS 550D";
    CHECK(ld_direct_start(w_want, w_work, w_after) == -1 && !ld_direct_hooked() && nhk == 0, "another camera: no hooks");
    camera_model = "Canon EOS 5D Mark II"; rom_f = 0x12345678;
    CHECK(ld_direct_start(w_want, w_work, w_after) == -2 && nhk == 0, "another instruction at /F: no hooks");
    rom_f = 0xE92D4FF8;
    CHECK(ld_direct_start(w_want, w_work, w_after) == 0 && ld_direct_hooked() && nhk == 2 && hk[0].addr == R && hk[1].addr == F,
          "5D Mark II 2.1.2: /R and /F hooked, /R first");

    call(R, 0x5E000000, 0, TASK);
    t0 = get_ms_clock();
    call(F, 0x5CAFCE80, 0, TASK);
    n = get_ms_clock() - t0;
    msleep(200);
    CHECK(works == 1 && got_top == 0x5CAFCE80 && got_bot == 0x5E000000 && got_w == 5616 && got_h == 3744,
          "a photo: the work gets both halves and the size from Canon's table");
    CHECK(n >= 15000, "Canon held until the work was done (%d ms)", n);
    CHECK(after_n == 1 && after_rc == 0, "and told afterwards");
    CHECK(!ld_direct_busy(), "not busy afterwards");

    call(F, 0x5CAFCE80, 0, TASK);
    msleep(200);
    CHECK(works == 2 && got_bot == 0x5E000000, "no /R before /F: the bottom half where it always was");
    call(R, 0x5D000000, 0, TASK);         /* inside the top half: nonsense */
    call(F, 0x5CAFCE80, 0, TASK);
    msleep(200);
    CHECK(works == 3 && got_bot == 0x5E000000, "a /R address inside the top half is not believed");

    work_ms = 100;
    call(F, 0x5CAFCE80, 0, 0x12);         /* IRQ */
    call(F, 0x5CAFCE80, 0, 0x93);         /* interrupts off */
    msleep(200);
    CHECK(works == 3, "never waits in an interrupt or with interrupts off");
    call(F, 0x5CAFCE80, 3, TASK);
    msleep(200);
    CHECK(works == 3, "a size code past L: left alone");
    want = 0;
    call(F, 0x5CAFCE80, 0, TASK);
    msleep(200);
    CHECK(works == 3, "not wanted (LUT off, Background, movie): left alone");
    want = 1;
    size_tbl = 0x00600000;
    call(F, 0x5CAFCE80, 0, TASK);
    size_tbl = 0;
    call(F, 0x5CAFCE80, 0, TASK);
    size_tbl = 0x00500000;
    msleep(200);
    CHECK(works == 3, "a size table that makes no sense: left alone");

    call(F, 0x5CAFCE80, 1, TASK);
    call(F, 0x5CAFCE80, 2, TASK);
    msleep(200);
    CHECK(works == 3, "M and S: left alone (Canon scales them on the way to the encoder)");
    CHECK(offer_size == 2, "but offered with their size code, so lutdev can match them to their shots");
    n = offers;
    call(F, 0x5CAFCE80, 0, 0x12);
    CHECK(offers == n + 1 && works == 3, "a call from an interrupt is offered too, never held");

    wait_stop = 1;
    t0 = get_ms_clock();
    call(F, 0x5CAFCE80, 0, TASK);
    n = get_ms_clock() - t0;
    msleep(300);
    CHECK(works == 4 && n >= 100000 && n < 150000, "a work that would not end: Canon held 120 s, then goes on (%d ms)", n);
    CHECK(after_rc == LD_DIRECT_TIMEOUT, "told: stopped part way");
    wait_stop = 0;
    call(F, 0x5CAFCE80, 0, TASK);
    msleep(300);
    CHECK(works == 5 && after_rc == 0, "the next photo is fine");
    printf("%d failed\n", fails);
    return fails;
}
