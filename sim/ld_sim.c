/* ld_sim.c - the desktop stand-in for Magic Lantern (see ld_sim.h). GPL v2. */
#define _GNU_SOURCE
#include "ld_sim.h"
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>

char sim_card[256] = "/tmp/card";
volatile int sim_ready = 1, sim_movie, sim_menu, sim_play, sim_display = 1;
char sim_texts[32][96];
int sim_text_n;
int lv, ml_started, image_review_time = 2;
int sim_beeps;
char sim_badge[128];
struct menu_entry *sim_menu_entries;
int sim_menu_count;
static struct card_info card = { "A", "CF", 32768, 0, 0, 100, 0, 0 };

static const char *map(const char *p, char *out)
{
    if (p[0] == 'A' && p[1] == ':') p += 2;
    if (p[0] == '/') snprintf(out, 512, "%s%s", sim_card, p);
    else             snprintf(out, 512, "%s/%s", sim_card, p);
    return out;
}

FILE *FIO_OpenFile(const char *p, int mode) { char m[512]; (void)mode; return fopen(map(p, m), "rb"); }
FILE *FIO_CreateFile(const char *p) { char m[512]; return fopen(map(p, m), "wb"); }
FILE *FIO_CreateFileOrAppend(const char *p) { char m[512]; return fopen(map(p, m), "ab"); }
void  FIO_CloseFile(FILE *f) { fclose(f); }
int   FIO_ReadFile(FILE *f, void *b, size_t n) { return (int)fread(b, 1, n, f); }
int   FIO_WriteFile(FILE *f, const void *b, size_t n) { return (int)fwrite(b, 1, n, f); }
int   is_file(const char *p) { char m[512]; struct stat st; return !stat(map(p, m), &st) && S_ISREG(st.st_mode); }
int   read_file(const char *p, void *buf, size_t n)
{
    char m[512]; FILE *f = fopen(map(p, m), "rb"); int k;
    if (!f) return -1;
    k = (int)fread(buf, 1, n, f); fclose(f); return k;
}

struct fio_dirent { DIR *d; char dir[512]; };
struct fio_file *alloc_fio_file(void) { return calloc(1, sizeof(struct fio_file)); }
static int sim_next(struct fio_dirent *d, struct fio_file *f)
{
    struct dirent *e;
    while ((e = readdir(d->d))) {
        char full[1100]; struct stat st;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(full, sizeof full, "%s/%s", d->dir, e->d_name);
        stat(full, &st);
        snprintf(f->name, sizeof f->name, "%s", e->d_name);
        f->mode = S_ISDIR(st.st_mode) ? ATTR_DIRECTORY : 0;
        return 0;
    }
    return -1;
}
struct fio_dirent *FIO_FindFirstEx(const char *dir, struct fio_file *f)
{
    struct fio_dirent *d = calloc(1, sizeof *d);
    map(dir, d->dir);
    d->d = opendir(d->dir);
    if (!d->d || sim_next(d, f)) { if (d->d) closedir(d->d); free(d); return (struct fio_dirent *)1; }
    return d;
}
int  FIO_FindNextEx(struct fio_dirent *d, struct fio_file *f) { return sim_next(d, f); }
void FIO_FindClose(struct fio_dirent *d) { closedir(d->d); free(d); }
struct file_info convert_fio_file_info(struct fio_file *f) { struct file_info i; memcpy(i.name, f->name, sizeof i.name); i.mode = f->mode; return i; }

int get_ms_clock(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int)(t.tv_sec * 1000 + t.tv_nsec / 1000000); }
uint64_t get_us_clock(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000u + (uint64_t)(t.tv_nsec / 1000); }
void msleep(int ms) { usleep((useconds_t)ms * 1000); }
typedef struct { void (*fn)(void *); void *arg; } tstart;
static void *trun(void *p) { tstart t = *(tstart *)p; free(p); t.fn(t.arg); return 0; }
void task_create(const char *name, int prio, int stack, void (*fn)(void *), void *arg)
{
    pthread_t th; tstart *t = malloc(sizeof *t); (void)name; (void)prio; (void)stack;
    t->fn = fn; t->arg = arg;
    pthread_create(&th, 0, trun, t); pthread_detach(th);
}
/* DryOS semaphores: a count; take waits up to `timeout` ms (0: for ever),
 * 0 when taken, non-zero when the time ran out */
struct semaphore { pthread_mutex_t m; pthread_cond_t c; int n; };
struct semaphore *create_named_semaphore(const char *name, int initial)
{
    struct semaphore *s = malloc(sizeof *s); (void)name;
    pthread_mutex_init(&s->m, 0); pthread_cond_init(&s->c, 0); s->n = initial; return s;
}
int take_semaphore(struct semaphore *s, int timeout)
{
    int rc = 0;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_nsec += (long)(timeout % 1000) * 1000000L; ts.tv_sec += timeout / 1000 + ts.tv_nsec / 1000000000L;
    ts.tv_nsec %= 1000000000L;
    pthread_mutex_lock(&s->m);
    while (s->n <= 0 && rc == 0)
        rc = timeout ? pthread_cond_timedwait(&s->c, &s->m, &ts) : pthread_cond_wait(&s->c, &s->m);
    if (s->n > 0) { s->n--; rc = 0; } else rc = 9;
    pthread_mutex_unlock(&s->m);
    return rc;
}
int give_semaphore(struct semaphore *s)
{
    pthread_mutex_lock(&s->m); s->n++; pthread_cond_signal(&s->c); pthread_mutex_unlock(&s->m);
    return 0;
}

struct card_info *get_shooting_card(void) { return &card; }
void sim_set_file_number(int n) { card.file_number = n; }

/* the bitmap screen: pixels, and what text sits where */
uint8_t sim_bmp[480][720];
int sim_printf_count;
static struct { int x, y, w, h; char t[96]; int on, fg; } sim_txt[64];

/*
 * A text's glyphs sit inside its rectangle: ML's fonts leave about a sixth
 * of their height empty above and below (the font's background only), so
 * painting over those rows (a box's frame, beta 27) leaves the text whole.
 */
#define SIM_LEAD(h) ((h) / 6)
static void sim_txt_cover(int x, int y, int w, int h)
{
    int i;
    for (i = 0; i < 64; i++) {
        int gy = sim_txt[i].y + SIM_LEAD(sim_txt[i].h), gh = sim_txt[i].h - 2 * SIM_LEAD(sim_txt[i].h);
        if (sim_txt[i].on && x < sim_txt[i].x + sim_txt[i].w && sim_txt[i].x < x + w &&
            y < gy + gh && gy < y + h)
            sim_txt[i].on = 0;
    }
}

void bmp_fill(int c, int x, int y, int w, int h)
{
    int i, j;
    for (j = y; j < y + h; j++) for (i = x; i < x + w; i++)
        if (i >= 0 && i < 720 && j >= 0 && j < 480) sim_bmp[j][i] = (uint8_t)c;
    sim_txt_cover(x, y, w, h);
}

uint8_t bmp_getpixel(int x, int y) { return (x >= 0 && x < 720 && y >= 0 && y < 480) ? sim_bmp[y][x] : 0; }

void bmp_printf(uint32_t font, int x, int y, const char *fmt, ...)
{
    va_list ap; int w, h, i, j, k;
    va_start(ap, fmt); vsnprintf(sim_badge, sizeof sim_badge, fmt, ap); va_end(ap);
    snprintf(sim_texts[sim_text_n++ % 32], 96, "%s", sim_badge);
    sim_printf_count++;
    w = bmp_string_width(font, sim_badge); h = fontspec_height(font);
    for (j = y; j < y + h; j++) for (i = x; i < x + w; i++)          /* glyph-ish strokes, in from the top and bottom */
        if (i >= 0 && i < 720 && j >= 0 && j < 480)
            sim_bmp[j][i] = (uint8_t)(((i + j) % 3 || j < y + SIM_LEAD(h) || j >= y + h - SIM_LEAD(h)) ? ((font >> 8) & 0xff) : (font & 0xff));
    sim_txt_cover(x, y, w, h);
    for (k = 0; k < 64 && sim_txt[k].on; k++) ;
    if (k < 64) { sim_txt[k].x = x; sim_txt[k].y = y; sim_txt[k].w = w; sim_txt[k].h = h; sim_txt[k].on = 1;
                  sim_txt[k].fg = (int)(font & 0xff);
                  snprintf(sim_txt[k].t, 96, "%s", sim_badge); }
}

/* on screen: recorded, not painted over, and its strokes still there */
/* every text on screen that starts inside one of n boxes (w x h, `step`
 * apart from x0, y0) keeps at least 1 px clear of the box's 2 px frame */
int sim_text_box_clear(int x0, int y0, int n, int step, int w, int h)
{
    int i, k;
    for (i = 0; i < 64; i++) {
        if (!sim_txt[i].on || sim_txt[i].y < y0 - 4 || sim_txt[i].y > y0 + h) continue;
        for (k = 0; k < n; k++) {
            int bx = x0 + k * step;
            if (sim_txt[i].x < bx || sim_txt[i].x >= bx + w) continue;
            /* the glyphs, not the font's background (SIM_LEAD) */
            if (sim_txt[i].y + SIM_LEAD(sim_txt[i].h) < y0 + 3 ||
                sim_txt[i].y + sim_txt[i].h - SIM_LEAD(sim_txt[i].h) > y0 + h - 3 ||
                sim_txt[i].x < bx + 3 || sim_txt[i].x + sim_txt[i].w > bx + w - 3) return 0;
        }
    }
    return 1;
}

/* text t, exactly, printed and still to be seen */
int sim_screen_eq(const char *t)
{
    int i, x, y;
    for (i = 0; i < 64; i++)
        if (sim_txt[i].on && !strcmp(sim_txt[i].t, t))
            for (y = sim_txt[i].y; y < sim_txt[i].y + sim_txt[i].h && y < 480; y++)
                for (x = sim_txt[i].x; x < sim_txt[i].x + sim_txt[i].w && x < 720; x++)
                    if (x >= 0 && y >= 0 && sim_bmp[y][x] == sim_txt[i].fg) return 1;
    return 0;
}

int sim_screen_has(const char *t)
{
    int i, x, y;
    for (i = 0; i < 64; i++)
        if (sim_txt[i].on && strstr(sim_txt[i].t, t))
            for (y = sim_txt[i].y; y < sim_txt[i].y + sim_txt[i].h && y < 480; y++)
                for (x = sim_txt[i].x; x < sim_txt[i].x + sim_txt[i].w && x < 720; x++)
                    if (x >= 0 && y >= 0 && sim_bmp[y][x] == sim_txt[i].fg) return 1;
    return 0;
}

void menu_add(const char *tab, struct menu_entry *e, int n) { (void)tab; sim_menu_entries = e; sim_menu_count = n; }

/* ------------------------------------------------ in camera (stand-in) -- */
#include "../module/ld_direct.h"
int sim_direct, sim_direct_works;
int sensor_cleaning, ml_shutdown_requested;
static ld_direct_want_fn sd_want;
static ld_direct_work_fn sd_work;
static ld_direct_after_fn sd_after;
static volatile int sd_busy, sd_stop;
static pthread_t sd_thread;
static struct { uint8_t *img; int w, h; } sd_job;
int ld_direct_start(ld_direct_want_fn want, ld_direct_work_fn work, ld_direct_after_fn after)
{
    sd_want = want; sd_work = work; sd_after = after;
    return sim_direct ? 0 : -1;
}
int ld_direct_hooked(void) { return sim_direct; }
int ld_direct_busy(void) { return sd_busy; }
static void *sd_run(void *u)
{
    int t0 = get_ms_clock(), rc;
    (void)u;
    rc = sd_work((uintptr_t)sd_job.img, (uintptr_t)(sd_job.img + (size_t)sd_job.w * 2 * (sd_job.h / 2)),
                 sd_job.w, sd_job.h, &sd_stop);
    sd_busy = 0;
    if (sd_after) sd_after(rc, get_ms_clock() - t0, sd_job.w, sd_job.h);
    return 0;
}
int pic_quality = 0x3010000;
static pthread_mutex_t sim_mx = PTHREAD_MUTEX_INITIALIZER;
void sim_lock(void) { pthread_mutex_lock(&sim_mx); }
void sim_unlock(void) { pthread_mutex_unlock(&sim_mx); }

void fill_circle(int x, int y, int r, int c)
{
    int i, j;
    for (j = -r; j <= r; j++) for (i = -r; i <= r; i++)
        if (i * i + j * j <= r * r && x + i >= 0 && x + i < 720 && y + j >= 0 && y + j < 480)
            sim_bmp[y + j][x + i] = (uint8_t)c;
    sim_txt_cover(x - r, y - r, 2 * r + 1, 2 * r + 1);
}

int sim_direct_fire(uint8_t *img, int w, int h) { return sim_direct_fire_size(img, w, h, 0); }

int sim_direct_fire_size(uint8_t *img, int w, int h, int size)
{
    if (!sim_direct || !sd_want || !sd_want(size) || size != 0) return 0;
    sim_direct_works++;
    sd_job.img = img; sd_job.w = w; sd_job.h = h;
    sd_stop = 0; sd_busy = 1;
    pthread_create(&sd_thread, 0, sd_run, 0);
    return 1;
}
void sim_direct_wait(void) { pthread_join(sd_thread, 0); }

int sim_text_fg(const char *t)
{
    int i;
    for (i = 0; i < 64; i++) if (sim_txt[i].on && !strcmp(sim_txt[i].t, t)) return sim_txt[i].fg;
    return -1;
}

void sim_bmp_put(int x, int y, int w, int h)
{
    int i, xx, yy;
    for (i = 0; i < 64; i++)
        if (!sim_txt[i].on && sim_txt[i].t[0] && sim_txt[i].x >= x && sim_txt[i].y >= y &&
            sim_txt[i].x + sim_txt[i].w <= x + w && sim_txt[i].y + sim_txt[i].h <= y + h)
            for (yy = sim_txt[i].y; yy < sim_txt[i].y + sim_txt[i].h && !sim_txt[i].on; yy++)
                for (xx = sim_txt[i].x; xx < sim_txt[i].x + sim_txt[i].w; xx++)
                    if (sim_bmp[yy][xx] == sim_txt[i].fg) { sim_txt[i].on = 1; break; }
}

/* the bitmap as a picture, for a look (SIM_DUMP=dir) */
void sim_dump(const char *path)
{
    FILE *f = fopen(path, "wb");
    int x, y;
    if (!f) return;
    fprintf(f, "P6\n720 480\n255\n");
    for (y = 0; y < 480; y++) for (x = 0; x < 720; x++) {
        int c = sim_bmp[y][x];
        uint8_t p[3] = { 0, 0, 0 };
        if (c == COLOR_WHITE) p[0] = p[1] = p[2] = 255;
        else if (c == COLOR_GREEN1) { p[1] = 200; }
        else if (c == COLOR_YELLOW) { p[0] = 230; p[1] = 200; }
        else if (c == COLOR_RED) { p[0] = 230; p[1] = 30; p[2] = 30; }
        else if (c == 30) { p[2] = 70; p[0] = 10; p[1] = 15; }      /* Canon navy */
        else if (c == 20) { p[0] = p[1] = 120; p[2] = 140; }        /* Canon grey */
        else if (c >= 38 && c <= 79) p[0] = p[1] = p[2] = (uint8_t)((c - 38) * 255 / 41);
        else { p[0] = (uint8_t)(c * 3); p[1] = (uint8_t)(c * 2); p[2] = (uint8_t)c; }
        fwrite(p, 1, 3, f);
    }
    fclose(f);
}
