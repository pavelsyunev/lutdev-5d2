/*
 * ld_sim.h - a desktop stand-in for the parts of Magic Lantern lutdev uses,
 * so lutdev.c itself (menu, queue, watcher, pause, recovery) can be run and
 * tested against a card folder on disk. Not used on the camera. GPL v2.
 */
#ifndef LD_SIM_H
#define LD_SIM_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>

/* ---- the card: "A:/x" and relative "ML/x" both live under sim_card */
extern char sim_card[256];

#define O_RDONLY 0
FILE *FIO_OpenFile(const char *p, int mode);
FILE *FIO_CreateFile(const char *p);
FILE *FIO_CreateFileOrAppend(const char *p);
void  FIO_CloseFile(FILE *f);
int   FIO_ReadFile(FILE *f, void *b, size_t n);
int   FIO_WriteFile(FILE *f, const void *b, size_t n);
int   is_file(const char *p);
int   read_file(const char *p, void *buf, size_t n);

struct fio_file { char name[256]; int mode; };
struct fio_dirent;
struct file_info { char name[256]; int mode; };
#define ATTR_DIRECTORY 0x10
#define IS_ERROR(p) ((uintptr_t)(p) & 1)
struct fio_file *alloc_fio_file(void);
struct fio_dirent *FIO_FindFirstEx(const char *dir, struct fio_file *f);
int   FIO_FindNextEx(struct fio_dirent *d, struct fio_file *f);
void  FIO_FindClose(struct fio_dirent *d);
struct file_info convert_fio_file_info(struct fio_file *f);

#define fio_malloc(n) malloc(n)
#define fio_free(p)   free(p)

/* ---- time, tasks, semaphores */
int  get_ms_clock(void);
uint64_t get_us_clock(void);
void msleep(int ms);
void task_create(const char *name, int prio, int stack, void (*fn)(void *), void *arg);
struct semaphore;
struct semaphore *create_named_semaphore(const char *name, int initial);
int  take_semaphore(struct semaphore *s, int timeout);
int  give_semaphore(struct semaphore *s);
/* a GUI event as Magic Lantern hands it to CBR_KEYPRESS_RAW */
struct event { int type; int param; void *obj; int arg; };

/* ---- the camera's state, set by the test */
extern int pic_quality;                    /* 0x3010000 JPEG L Fine */
void sim_lock(void);                       /* cli() / sei() */
void sim_unlock(void);
struct card_info { char *drive_letter; char *type; int cluster_size; int free_space_raw;
                   int file_number; int folder_number; char *maker; char *model; };
struct card_info *get_shooting_card(void);
extern volatile int sim_ready, sim_movie, sim_menu, sim_play, sim_display;
extern int lv, ml_started, image_review_time;
static inline int job_state_ready_to_take_pic(void) { return sim_ready; }
static inline int is_movie_mode(void) { return sim_movie; }
static inline int gui_menu_shown(void) { return sim_menu; }
static inline int is_play_mode(void) { return sim_play; }
static inline int is_play_or_qr_mode(void) { return sim_play; }
static inline int display_idle(void) { return sim_display; }
extern int sim_beeps;
extern char sim_badge[128];
static inline void beep_times(int n) { sim_beeps = n; }

/* ---- drawing */
#define FONT_MED 1
#define FONT_SMALL 2
#define FONT_MED_LARGE 3
#define FONT_LARGE 4
#define FONT_MONO_20 5
#define COLOR_GRAY(p) (38 + (p) * 41 / 100)
#define COLOR_WHITE 1
#define COLOR_BLACK 2
#define COLOR_ORANGE 3
#define COLOR_GREEN1 6
#define COLOR_YELLOW 9
#define COLOR_RED 10
#define COLOR_ALMOST_BLACK 0x26
#define BMPPITCH 720
#define FONT(f, fg, bg) ((uint32_t)(fg) | ((uint32_t)(bg) << 8) | ((uint32_t)(f) << 16))
static inline int sim_font_w(uint32_t font) { static const int w[6] = { 12, 12, 8, 14, 16, 10 }; return w[(font >> 16) & 7]; }
static inline int bmp_string_width(uint32_t font, const char *s) { return sim_font_w(font) * (int)strlen(s); }
static inline int fontspec_height(uint32_t font) { static const int h[6] = { 23, 23, 12, 28, 32, 20 }; return h[(font >> 16) & 7]; }
extern uint8_t sim_bmp[480][720];
static inline uint8_t *bmp_vram(void) { return &sim_bmp[0][0]; }
void bmp_fill(int c, int x, int y, int w, int h);
void fill_circle(int x, int y, int r, int c);
void sim_dump(const char *path);              /* the bitmap as a PPM */
uint8_t bmp_getpixel(int x, int y);
void bmp_printf(uint32_t font, int x, int y, const char *fmt, ...);
int  sim_screen_has(const char *t);        /* text now on screen (not painted over) */
int  sim_screen_eq(const char *t);         /* exactly that text, on screen */
int  sim_text_box_clear(int x0, int y0, int n, int step, int w, int h);
extern int sim_printf_count;

/* ---- menu and module glue */
#define MENU_MAX_RINFO_LEN 64
struct menu_display_info { char rinfo[MENU_MAX_RINFO_LEN]; char warning[128]; int warning_level; };
struct menu_entry;
typedef void (*menu_update_func)(struct menu_entry *, struct menu_display_info *);
struct menu_entry {
    const char *name; int *priv; int min, max; const char **choices;
    menu_update_func update; const char *help, *help2;
};
#define MENU_UPDATE_FUNC(f) void f(struct menu_entry *entry, struct menu_display_info *info)
#define MENU_SET_RINFO(fmt, ...) snprintf(info->rinfo, MENU_MAX_RINFO_LEN, fmt, ## __VA_ARGS__)
#define MENU_SET_WARNING(lvl, fmt, ...) do { info->warning_level = (lvl); snprintf(info->warning, 128, fmt, ## __VA_ARGS__); } while (0)
enum { MENU_WARN_NONE, MENU_WARN_INFO, MENU_WARN_ADVICE, MENU_WARN_NOT_WORKING };
#define CHOICES(...) (const char *[]) { __VA_ARGS__ }
#define COUNT(x) ((int)(sizeof(x) / sizeof((x)[0])))
void menu_add(const char *tab, struct menu_entry *e, int n);
extern struct menu_entry *sim_menu_entries;
extern int sim_menu_count;

#define MODULE_KEY_PRESS_HALFSHUTTER 1
#define MODULE_KEY_WHEEL_UP 5
#define MODULE_KEY_WHEEL_DOWN 6
#define MODULE_KEY_WHEEL_LEFT 7
#define MODULE_KEY_WHEEL_RIGHT 8
#define MODULE_KEY_PLAY 24
#define MODULE_KEY_UNPRESS_HALFSHUTTER 2
#define MODULE_KEY_UNPRESS_SET 10
#define MODULE_KEY_PRESS_UP 12
#define MODULE_KEY_UNPRESS_UDLR 20
#define MODULE_KEY_PRESS_ZOOMIN 21
#define MODULE_KEY_MENU 22
#define MODULE_KEY_INFO 23
#define MODULE_KEY_TRASH 25
#define MODULE_KEY_PRESS_SET 9
#define MODULE_KEY_PICSTYLE 30
#define MODULE_INFO_START()
#define MODULE_INIT(f)
#define MODULE_DEINIT(f)
#define MODULE_INFO_END()
#define MODULE_CBRS_START()
#define MODULE_CBR(a, b, c)
#define MODULE_CBRS_END()

#define COERCE(x, lo, hi) ((x) < (lo) ? (lo) : (x) > (hi) ? (hi) : (x))
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
extern char sim_texts[32][96];
extern int sim_text_n;

/* the in-camera path (ld_direct.c) stands in here: sim_direct 1 = hooks on;
 * sim_direct_fire() is Canon reaching its encoder with a photo */
static inline void sync_caches(void) { }
extern int sensor_cleaning, ml_shutdown_requested;
extern int sim_direct, sim_direct_works;
/* Canon reaching its encoder with a w x h picture at img (top half, then
 * bottom half right after it): the work runs on its own thread, as on the
 * camera; sim_direct_wait() is Canon going on. 0: not wanted. */
int  sim_direct_fire(uint8_t *img, int w, int h);
int  sim_direct_fire_size(uint8_t *img, int w, int h, int size);   /* M: 1, S: 2 */
void sim_direct_wait(void);
int  sim_text_fg(const char *t);           /* colour of a text on screen, or -1 */
void sim_bmp_put(int x, int y, int w, int h);  /* pixels written straight: texts there are back */

#endif
