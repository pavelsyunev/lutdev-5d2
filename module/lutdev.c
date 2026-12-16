/** \file
 * lutdev - your own 3D LUT on every photo, put in by the camera itself.
 * A Magic Lantern module for the Canon EOS 5D Mark II (firmware 2.1.2).
 *
 * Canon develops each shot into YUV 4:2:2 in memory and then hands it to
 * its hardware JPEG encoder. Just before that, lutdev holds Canon (see
 * ld_direct.c) and puts the chosen LUT, a fine monochrome film grain and a
 * film-scan frame into the picture in place (engine/ld_yuv.c); then
 * Canon encodes and writes the photo as always, its EXIF and thumbnail
 * included. When the card lamp goes off, the file has its LUT. JPEG L
 * (Fine and Normal); M and S are left as shot.
 *
 * Beta 21: every shot is noted at the shutter with the LUT, Grain, Frame
 * and Fade of that moment, and gets them even if the menu or the Picture
 * Style button changed them while it waited in Canon's buffer; the cell
 * shows a dot a photo waiting (grey: a black-and-white LUT, yellow: a
 * colour one); the frame sits off centre (FRAME_SHIFT).
 * Beta 22: the frame's edge nearly straight (FRAME_ROUGH 1) and slightly
 * blurred (FRAME_SOFT, 12 px); the boxes read G, B (border), F (fade).
 * Beta 23: the dots start under G, from its left edge.
 * Beta 24: the shifted frame never loses a side: solid black at least
 * FRAME_MIN (6) px.
 * Beta 25: the dots 8 px below the boxes (4 looked joined on the screen).
 * Beta 26: name, boxes and dots on one left edge; four dots at most, and
 * a red "wait" after them with four photos waiting (Canon says busy).
 * Beta 27: halation (H box, HALATION_AMOUNT): a red glow round highlights
 * as film's base reflects them back (engine/ld_glow.c); "Scan exposure":
 * a dark frame brightened as a lab scanner meters each negative; the
 * progress box under G with a plain number, the dots right of it; the
 * cell put back at once after Canon's own redraw (its OLC event wakes the
 * UI task). Beta 27b: Terminus Bold 20 in the boxes, clear of their frames;
 * the first shot after start-up logged with its number.
 * 1.0.0: the first release, beta 27b as tested in the field; SCAN_TARGET 5.
 * 1.0.1: halation from near-clipped light only, a dense warm line along the
 * edge where it meets dark, nothing on daylight frames without clipped light
 * (engine/ld_glow.c); HALATION_AMOUNT 50 (medium, 100 strong), FROM 80.
 * 1.0.2: the same halation, byte for byte, in about a sixth to a third
 * fewer ARM instructions: each grid blended down once a row, 8 px stretches
 * that round to nothing skipped, the colour step lighter.
 * 1.0.3: the same photos, byte for byte, faster (the 1.0.2-bench build
 * measured the camera: ARM946E-S about 160 MHz, 8 KB caches, 4 KB TCMs
 * Canon's own, RAM cached, a miss ~200 ns; the LUT pass 80-85 % of a
 * photo): rows coloured in place (no copies in and out), a colour cache of
 * 8192 sets of two (128 KB) in place of 4096 of one, and the grain loop by
 * hand in ARM code (engine/ld_yuv.c, yuv_run_g13_asm).
 *
 * Beta 16: only this way. The background developer of betas 1-15 (its
 * JPEG decoder and encoder, the queue on the card, the screen preview) is
 * gone; beta 14 is the last with it.
 *
 * Files on the card (all 8.3 names: the camera cannot open longer ones):
 *   ML/LUTS/NAME.CUB        your .cube LUTs (menu shows their TITLE)
 *   ML/SETTINGS/LUTDEV.CFG  chosen LUT, Grain, Frame and the hidden settings
 *   ML/LOGS/LUTDEV.LOG      one line a photo
 *
 * GPL v2, same as Magic Lantern.
 */
#ifdef LD_BENCH
#define LD_VERSION "1.0.3-bench"
#else
#define LD_VERSION "1.0.3"
#endif

#ifndef LD_SIM
#include <dryos.h>
#include <tasks.h>
#include <module.h>
#include <menu.h>
#include <bmp.h>
#include <zebra.h>
#include <gui-common.h>
#include <fio-ml.h>
#include <mem.h>
#include <shoot.h>
#include <lens.h>
#include <propvalues.h>
#include <beep.h>
#include <debug.h>
#define LD_UNCACHED_BIT 0x40000000u     /* the uncached alias of camera RAM */
#else
#include "ld_sim.h"            /* desktop simulator, see sim/ */
#define LD_UNCACHED_BIT 0u
#endif

#include "ld_lut.h"
#include "ld_yuv.h"
#include "ld_direct.h"
#include "ld_glow.h"

extern int ml_started;

/* ------------------------------------------------------------ files ---- */

#define LD_LUTDIR   "ML/LUTS/"
#define LD_CFG      "ML/SETTINGS/LUTDEV.CFG"
#define LD_LOGFILE  "ML/LOGS/LUTDEV.LOG"
#define LD_FADEFILE "FADE.CUB"          /* in ML/LUTS, not in the LUT list   */

#define LD_MAXLUTS  32
#define LD_FNAME    16                  /* 8.3 name + NUL                   */
#define LD_SHOWN    24                  /* name shown in the menu           */
#define LD_PATH     96

/* ------------------------------------------------------- settings ---- */

static int lut_sel;                     /* menu: 0 OFF, 1..lut_count         */
static int grain_on;                    /* menu: Grain OFF/ON                */
static int frame_on;                    /* menu: Frame OFF/ON                */
static int fade_on;                     /* menu: Fade OFF/ON (ML/LUTS/FADE.CUB) */
static int hal_on;                      /* menu: Halation OFF/ON             */
static int scan_on;                     /* menu: Scan exposure OFF/ON        */
static int saved_sel = -1, saved_grain = -1, saved_frame = -1, saved_fade = -1, saved_hal = -1, saved_scan = -1;

/* hidden, in LUTDEV.CFG only */
static int cfg_g_amount  = 40;          /* GRAIN_AMOUNT (tenths of a level)  */
static int cfg_g_size    = 1;           /* GRAIN_SIZE 0..2                   */
static int cfg_beep      = 0;           /* BEEP ON/OFF                       */
static int cfg_label     = 1;           /* LABEL ON/OFF                      */
static int cfg_fr_w      = 30;          /* FRAME_W: thinnest black, px (beta 20: 6) */
static int cfg_fr_rough  = 1;           /* FRAME_ROUGH: tenths (1 = 0.1)     */
static int cfg_fr_soft   = 12;          /* FRAME_SOFT: black to picture, px  */
static int cfg_fr_min    = 6;           /* FRAME_MIN: solid black at least, px, however shifted */
static int cfg_fr_shift  = 30;          /* FRAME_SHIFT: film off centre, px  */
static int cfg_fr_gate   = 1;           /* FRAME_GATE: CAMERA (1), RANDOM (-1), or a number */
static int hal_nomem;                   /* 1.0.1: the last photo had no memory for the glow grids */
static int cfg_hal_amount = 50;         /* HALATION_AMOUNT: 0..100, 50 medium, 100 strong (1.0.1) */
static int cfg_hal_thr    = 80;         /* HALATION_FROM: light it comes from, hundredths of white (1.0.1) */
static int cfg_scan_key   = 5;          /* SCAN_TARGET: the frame's log-average light, hundredths */
static int cfg_scan_max   = 10;         /* SCAN_MAX: tenths of a stop at most, 0..15 */
/*
 * The cell on the 5D Mark II's shooting settings screen (720x480 bitmap)
 * for the label: the empty one right of the exposure scale, measured from
 * a photo of LABEL_GRID (it held the progress up to beta 15).
 */
static int cfg_cx = 475, cfg_cy = 119, cfg_cw = 210, cfg_ch = 85;    /* CELL_X/Y/W/H */
static int cfg_grid      = 0;           /* LABEL_GRID: draw a grid to place it */
static char cfg_button[160] = "ALL";    /* BUTTON ALL, or file,file,...      */

static int  lut_count;
static char lut_file[LD_MAXLUTS][LD_FNAME];
static int8_t lut_mono[LD_MAXLUTS];      /* 1 black and white, 0 colour, -1 not known yet */
static char lut_name[LD_MAXLUTS + 1][LD_SHOWN];   /* [0] = "OFF"              */
static const char *lut_choices[LD_MAXLUTS + 1];

static struct semaphore *cfg_sem, *log_sem, *lut_sem;
static struct semaphore *ui_wake;        /* given on Canon's OLC event: its screen was just redrawn */

/* --------------------------------------------------------- status ---- */

static int direct_rc = -9;              /* ld_direct_start: 0 hooks on       */
static volatile int ui_req;             /* 1: Picture Style pressed          */
static volatile int shot_last = -1, shot_folder = -1;   /* newest shot      */
/*
 * Progress over every photo shot since the camera was last idle: shots
 * counted as their numbers appear (at the shutter), photos done as our
 * task finishes each; the one in hand by its rows.
 */
static volatile int batch_total, batch_done, photo_pct;
static int batch_most;                   /* most photos waiting at once, this batch */
#ifdef LD_DIAG
static volatile int cell_wipes;          /* times Canon cleared the cell and it was drawn again */
static volatile int ui_woken;            /* times an OLC event woke the UI task */
#define LD_WIPED() (cell_wipes++)
#define LD_WOKEN() (ui_woken++)
#else
#define LD_WIPED() ((void)0)
#define LD_WOKEN() ((void)0)
#endif

/* -------------------------------------------------------- helpers ---- */

static void ld_copy(char *dst, int n, const char *src)
{
    int i = 0;
    if (n <= 0) return;
    while (src[i] && i < n - 1) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}

static int ld_upper(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }

static int ld_eq_ci(const char *a, const char *b)
{
    int i;
    for (i = 0; a[i] && b[i]; i++) if (ld_upper(a[i]) != ld_upper(b[i])) return 0;
    return a[i] == 0 && b[i] == 0;
}

/* Whole small file into a DMA buffer (FIO_ReadFile wants uncacheable
 * memory on this body), NUL terminated. Free with fio_free. */
static char *ld_slurp(const char *path, int cap, int *len)
{
    char *b = fio_malloc((size_t)cap);
    int n;
    *len = 0;
    if (!b) return 0;
    n = (int)read_file(path, b, (size_t)cap - 1);
    if (n <= 0) { fio_free(b); return 0; }
    if (n > cap - 1) n = cap - 1;
    b[n] = 0;
    *len = n;
    return b;
}

void ld_log(const char *fmt, ...)
{
    char buf[200];
    va_list ap;
    int n;
    FILE *f;

    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof(buf) - 2) n = sizeof(buf) - 2;
    buf[n++] = '\n';
    if (log_sem) take_semaphore(log_sem, 0);
    f = FIO_CreateFileOrAppend(LD_LOGFILE);
    if (f) { FIO_WriteFile(f, buf, (size_t)n); FIO_CloseFile(f); }
    if (log_sem) give_semaphore(log_sem);
}

/* -------------------------------------------------------- the LUTs ---- */

/* Only printable ASCII is in the camera's font. */
static void ld_clean_name(char *s)
{
    for (; *s; s++) if ((unsigned char)*s < 32 || (unsigned char)*s > 126) *s = '?';
}

static int ld_is_cube(const char *name)
{
    int n = (int)strlen(name);
    if (n < 5 || name[0] == '.' || name[0] == '_') return 0;   /* macOS "._" files */
    return ld_eq_ci(name + n - 4, ".CUB") || (n >= 6 && ld_eq_ci(name + n - 5, ".CUBE"));
}

static void ld_scan_luts(void)
{
    struct fio_file *f = alloc_fio_file();
    struct fio_dirent *d;
    static char names[LD_MAXLUTS][LD_FNAME];
    int n = 0, i, j;

    if (f) {
        d = FIO_FindFirstEx(LD_LUTDIR, f);
        if (!IS_ERROR(d)) {
            do {
                struct file_info fi = convert_fio_file_info(f);
                if (fi.mode & ATTR_DIRECTORY) continue;
                if (!ld_is_cube(fi.name) || strlen(fi.name) >= LD_FNAME) continue;
                if (ld_eq_ci(fi.name, LD_FADEFILE)) continue;      /* Fade, not a LUT */
                if (n < LD_MAXLUTS) ld_copy(names[n++], LD_FNAME, fi.name);
            } while (FIO_FindNextEx(d, f) == 0);
            FIO_FindClose(d);
        }
        free(f);
    }
    /* by file name, so 1WARM.CUB, 2TEAL.CUB sets the order */
    for (i = 1; i < n; i++)
        for (j = i; j > 0 && strcmp(names[j - 1], names[j]) > 0; j--) {
            char t[LD_FNAME];
            ld_copy(t, LD_FNAME, names[j]);
            ld_copy(names[j], LD_FNAME, names[j - 1]);
            ld_copy(names[j - 1], LD_FNAME, t);
        }

    ld_copy(lut_name[0], LD_SHOWN, "OFF");
    lut_choices[0] = lut_name[0];
    for (i = 0; i < n; i++) {
        char path[LD_PATH], title[LD_TITLE];
        char *text;
        int got;
        ld_copy(lut_file[i], LD_FNAME, names[i]);
        title[0] = 0;
        snprintf(path, sizeof(path), "%s%s", LD_LUTDIR, names[i]);
        text = ld_slurp(path, 4096, &got);
        if (text) { ld_cube_title(text, got, title, sizeof title); fio_free(text); }
        if (!title[0]) {                     /* the file name, less ".CUB" */
            int k;
            ld_copy(title, sizeof title, names[i]);
            for (k = 0; title[k]; k++) if (title[k] == '.') { title[k] = 0; break; }
        }
        lut_mono[i] = -1;
        ld_copy(lut_name[i + 1], LD_SHOWN, title);
        ld_clean_name(lut_name[i + 1]);
        lut_choices[i + 1] = lut_name[i + 1];
    }
    lut_count = n;
}

static int ld_lut_index(const char *file)
{
    int i;
    for (i = 0; i < lut_count; i++) if (ld_eq_ci(lut_file[i], file)) return i;
    return -1;
}

static const char *ld_title_of(const char *file)
{
    int k = ld_lut_index(file);
    return k >= 0 ? lut_name[k + 1] : file;
}

/* ------------------------------------------------------ the config ---- */

static int ld_on(const char *v) { return ld_eq_ci(v, "ON") || ld_eq_ci(v, "1") || ld_eq_ci(v, "YES"); }

static void ld_read_cfg(void)
{
    char lut[LD_FNAME];
    char *text;
    int got, i, line0, had_shift = 0, had_soft = 0, had_amt = 0, had_from = 0;

    lut[0] = 0;
    text = ld_slurp(LD_CFG, 4096, &got);
    if (!text) return;
    line0 = 0;
    for (i = 0; i <= got; i++) {
        char *line, *v;
        if (text[i] != '\n' && text[i] != '\r' && text[i] != 0) continue;
        text[i] = 0;
        line = text + line0;
        line0 = i + 1;
        if (!line[0] || line[0] == '#') continue;
        for (v = line; *v && *v != '='; v++) ;
        if (!*v) continue;
        *v++ = 0;
        /* keys of betas 1-15 that are gone (IDLE_MS, QUALITY, OUTPUT, PREVIEW,
         * COVER, LED, DEVELOP, NAME_*, PROG_*) are passed over and dropped
         * at the next save */
        if      (ld_eq_ci(line, "LUT"))          ld_copy(lut, LD_FNAME, v);
        else if (ld_eq_ci(line, "GRAIN"))        grain_on = ld_on(v);
        else if (ld_eq_ci(line, "FRAME"))        frame_on = ld_on(v);
        else if (ld_eq_ci(line, "FADE"))         fade_on = ld_on(v);
        else if (ld_eq_ci(line, "HALATION"))     hal_on = ld_on(v);
        else if (ld_eq_ci(line, "SCAN"))         scan_on = ld_on(v);
        else if (ld_eq_ci(line, "HALATION_AMOUNT")) { cfg_hal_amount = COERCE(atoi(v), 0, 100); had_amt = 1; }
        else if (ld_eq_ci(line, "HALATION_FROM"))   { cfg_hal_thr = COERCE(atoi(v), 30, 98); had_from = 1; }
        else if (ld_eq_ci(line, "SCAN_TARGET"))  cfg_scan_key = COERCE(atoi(v), 1, 30);
        else if (ld_eq_ci(line, "SCAN_MAX"))     cfg_scan_max = COERCE(atoi(v), 0, LD_GLOW_EVMAX);
        else if (ld_eq_ci(line, "FRAME_W"))      cfg_fr_w = COERCE(atoi(v), 1, 200);
        else if (ld_eq_ci(line, "FRAME_ROUGH"))  cfg_fr_rough = COERCE(atoi(v), 0, 30);
        else if (ld_eq_ci(line, "FRAME_SHIFT"))  { cfg_fr_shift = COERCE(atoi(v), 0, 300); had_shift = 1; }
        else if (ld_eq_ci(line, "FRAME_SOFT"))   { cfg_fr_soft = COERCE(atoi(v), 1, 50); had_soft = 1; }
        else if (ld_eq_ci(line, "FRAME_MIN"))    cfg_fr_min = COERCE(atoi(v), 0, 200);
        else if (ld_eq_ci(line, "FRAME_GATE"))
            cfg_fr_gate = ld_eq_ci(v, "RANDOM") ? -1 : ld_eq_ci(v, "CAMERA") ? 1 : COERCE(atoi(v), 1, 9999);
        else if (ld_eq_ci(line, "GRAIN_AMOUNT")) cfg_g_amount = COERCE(atoi(v), 0, 200);
        else if (ld_eq_ci(line, "GRAIN_SIZE"))   cfg_g_size = COERCE(atoi(v), 0, 2);
        else if (ld_eq_ci(line, "BEEP"))         cfg_beep = ld_on(v);
        else if (ld_eq_ci(line, "LABEL"))        cfg_label = ld_on(v);
        else if (ld_eq_ci(line, "BUTTON"))       ld_copy(cfg_button, sizeof cfg_button, v);
        else if (ld_eq_ci(line, "CELL_X"))       cfg_cx = COERCE(atoi(v), 0, 700);
        else if (ld_eq_ci(line, "CELL_Y"))       cfg_cy = COERCE(atoi(v), 0, 460);
        else if (ld_eq_ci(line, "CELL_W"))       cfg_cw = COERCE(atoi(v), 120, 720);
        else if (ld_eq_ci(line, "CELL_H"))       cfg_ch = COERCE(atoi(v), 60, 480);
        else if (ld_eq_ci(line, "LABEL_GRID"))   cfg_grid = ld_on(v);
    }
    fio_free(text);
    /* written by beta 20 or earlier: its default thin frame becomes the new
     * wider one; a width or roughness of your own stays */
    if (!had_shift && cfg_fr_w == 6) cfg_fr_w = 30;
    /* beta 22: a scan's gate is nearly straight; the old defaults 4 (beta
     * 20) and 5 (beta 21) become 1, a roughness of your own stays */
    if (!had_soft && (cfg_fr_rough == 4 || cfg_fr_rough == 5)) cfg_fr_rough = 1;
    /* 1.0.1: halation works anew; beta 27's defaults 30 / 75 become the new
     * medium 50 / 80, values of your own stay */
    if (had_amt && had_from && cfg_hal_amount == 30 && cfg_hal_thr == 75) { cfg_hal_amount = 50; cfg_hal_thr = 80; }
    lut_sel = 0;
    if (lut[0] && !ld_eq_ci(lut, "OFF")) {
        int k = ld_lut_index(lut);
        if (k >= 0) lut_sel = k + 1;
    }
}

static void ld_write_cfg(void)
{
    static char buf[3000];                  /* under cfg_sem; off the GUI stack */
    char gate[12];
    int n;
    FILE *f;

    if (cfg_sem) take_semaphore(cfg_sem, 0);
    if (lut_sel < 0 || lut_sel > lut_count) lut_sel = 0;
    if (cfg_fr_gate < 0)       ld_copy(gate, sizeof gate, "RANDOM");
    else if (cfg_fr_gate == 1) ld_copy(gate, sizeof gate, "CAMERA");
    else                       snprintf(gate, sizeof gate, "%d", cfg_fr_gate);
    n = snprintf(buf, sizeof(buf),
                 "# lutdev settings. LUT, GRAIN, FRAME, FADE, HALATION and SCAN follow the menu; the rest you can edit here.\n"
                 "LUT=%s\nGRAIN=%s\nFRAME=%s\n"
                 "# FADE: ML/LUTS/FADE.CUB (Pixelmator Pro: Fade alone, Export Adjustments as LUT) after the LUT\nFADE=%s\n"
                 "# HALATION: a warm glow where clipped light meets dark, as film gives. HALATION_AMOUNT 0..100\n"
                 "# (50 medium, 100 strong); HALATION_FROM: light it comes from, hundredths of white (80)\nHALATION=%s\nHALATION_AMOUNT=%d\nHALATION_FROM=%d\n"
                 "# SCAN: a dark frame brightened as a lab scanner meters each negative (never darkened).\n"
                 "# SCAN_TARGET: the frame's average light it aims at, hundredths (5); SCAN_MAX: tenths of a stop at most (10)\n"
                 "SCAN=%s\nSCAN_TARGET=%d\nSCAN_MAX=%d\n"
                 "# grain strength in tenths of a level (40 = 4.0) and size 0..2\nGRAIN_AMOUNT=%d\nGRAIN_SIZE=%d\n"
                 "# frame: a black film-scan border with an uneven inner edge.\n"
                 "# FRAME_W: thinnest black in pixels of a full-size photo (5616 wide), 1..200\n"
                 "# FRAME_ROUGH: how far the edge wanders inwards, in tenths (1 = 0.1), 0..30\n"
                 "# FRAME_SOFT: how blurred the edge is: black to picture over this many pixels, 1..50\n"
                 "# FRAME_SHIFT: how far the film may sit off centre in the scanner, pixels, 0..300:\n"
                 "# one side wider, the other thinner; each photo its own (0 = centred)\n"
                 "# FRAME_MIN: however far it shifts, solid black stays at least this many pixels (0: a side may vanish)\n"
                 "# FRAME_GATE: CAMERA (one gate shape on every photo, as with one real camera),\n"
                 "# RANDOM (a new shape each photo), or a number 1..9999 (another camera)\n"
                 "FRAME_W=%d\nFRAME_ROUGH=%d\nFRAME_SOFT=%d\nFRAME_SHIFT=%d\nFRAME_MIN=%d\nFRAME_GATE=%s\n"
                 "# beeps when the Picture Style button switches LUT (1 = first, 2 = second)\nBEEP=%s\n"
                 "# the LUT's name, G, B, F, H, the progress and the photos waiting in a cell of the shooting screen\nLABEL=%s\n"
                 "# LUTs the Picture Style button cycles through: ALL, or file names, comma separated\nBUTTON=%s\n"
                 "# that cell, in a 720x480 grid (x, y of the top left corner, width, height);\n"
                 "# LABEL_GRID=ON draws the grid to find the place\n"
                 "CELL_X=%d\nCELL_Y=%d\nCELL_W=%d\nCELL_H=%d\nLABEL_GRID=%s\n",
                 lut_sel ? lut_file[lut_sel - 1] : "OFF", grain_on ? "ON" : "OFF", frame_on ? "ON" : "OFF",
                 fade_on ? "ON" : "OFF",
                 hal_on ? "ON" : "OFF", cfg_hal_amount, cfg_hal_thr, scan_on ? "ON" : "OFF", cfg_scan_key, cfg_scan_max,
                 cfg_g_amount, cfg_g_size, cfg_fr_w, cfg_fr_rough, cfg_fr_soft, cfg_fr_shift, cfg_fr_min, gate,
                 cfg_beep ? "ON" : "OFF", cfg_label ? "ON" : "OFF", cfg_button,
                 cfg_cx, cfg_cy, cfg_cw, cfg_ch, cfg_grid ? "ON" : "OFF");
    if (n > 0 && n < (int)sizeof(buf)) {
        f = FIO_CreateFile(LD_CFG);
        if (f) { FIO_WriteFile(f, buf, (size_t)n); FIO_CloseFile(f); }
    }
    saved_sel = lut_sel;
    saved_grain = grain_on;
    saved_frame = frame_on;
    saved_fade = fade_on;
    saved_hal = hal_on;
    saved_scan = scan_on;
    if (cfg_sem) give_semaphore(cfg_sem);
}

/* --------------------------------------------- the LUT and the grain ---- */

static uint32_t *lut_mem;               /* LD_LUT_BYTES, for the loaded LUT  */
static ld_lut     lut_now;
static char       lut_loaded[LD_FNAME];
static int8_t    *grain_mem;
static ld_grain   grain_now;
static int        grain_ready;

typedef struct { FILE *f; } ld_rd;

static int ld_file_read(void *ctx, uint8_t *dst, int n)
{
    ld_rd *r = (ld_rd *)ctx;
    int k = FIO_ReadFile(r->f, dst, (size_t)n);
    return k < 0 ? -1 : k;
}

static int lut_loaded_fade;              /* lut_now has Fade folded in       */
static volatile int fade_missing;       /* Fade wanted, FADE.CUB unusable    */

/* ML/LUTS/FADE.CUB into P (memory from malloc, the caller frees *mem) */
static int ld_load_fade(ld_post *P, uint16_t **mem, uint8_t *buf)
{
    char path[LD_PATH], err[64], *head;
    ld_rd r;
    int n, got, rc;
    *mem = 0;
    snprintf(path, sizeof(path), "%s%s", LD_LUTDIR, LD_FADEFILE);
    head = ld_slurp(path, 4096, &got);
    if (!head) { ld_log("Fade: %s not found", path); return -1; }
    n = ld_cube_size(head, got);
    fio_free(head);
    if (n < 2 || n > 65) { ld_log("Fade: %s has no usable LUT_3D_SIZE", path); return -1; }
    *mem = malloc(ld_post_bytes(n));
    if (!*mem) { ld_log("Fade: no memory for %d^3", n); return -1; }
    r.f = FIO_OpenFile(path, O_RDONLY);
    if (!r.f) { ld_log("Fade: cannot open %s", path); return -1; }
    rc = ld_post_parse(P, *mem, n, ld_file_read, &r, buf, 64 * 1024, err, sizeof err);
    FIO_CloseFile(r.f);
    if (rc != 0) { ld_log("Fade: %s", err); return -1; }
    return 0;
}

static int ld_load_lut(const char *file, int fade)
{
    char path[LD_PATH], err[64];
    uint8_t *buf;
    uint16_t *fmem = 0;
    ld_post post;
    ld_rd r;
    int rc, t0 = get_ms_clock(), with = 0;

    take_semaphore(lut_sem, 0);
    if (lut_loaded[0] && ld_eq_ci(lut_loaded, file) && lut_loaded_fade == fade) { give_semaphore(lut_sem); return 0; }
    lut_loaded[0] = 0;
    rc = -1;
    if (!lut_mem) goto out;
    buf = fio_malloc(64 * 1024);
    if (!buf) goto out;
    if (fade) {
        with = ld_load_fade(&post, &fmem, buf) == 0;
        fade_missing = !with;
    }
    snprintf(path, sizeof(path), "%s%s", LD_LUTDIR, file);
    r.f = FIO_OpenFile(path, O_RDONLY);
    if (!r.f) ld_log("LUT %s: cannot open", file);
    else {
        rc = ld_cube_parse_post(&lut_now, lut_mem, with ? &post : 0, ld_file_read, &r, buf, 64 * 1024, err, sizeof err);
        FIO_CloseFile(r.f);
        if (rc != 0) ld_log("LUT %s: %s", file, err);
    }
    fio_free(buf);
    if (fmem) free(fmem);
    if (rc == 0) {
        int k = ld_lut_index(file);
        ld_copy(lut_loaded, LD_FNAME, file);
        lut_loaded_fade = fade;
        if (k >= 0 && !with) lut_mono[k] = (int8_t)ld_lut_is_mono(&lut_now, 3);   /* the LUT alone */
        ld_log("LUT %s loaded: %d^3, \"%s\"%s, %d ms", file, lut_now.n, lut_now.title,
               with ? ", with Fade" : fade ? ", Fade wanted but missing" : "", get_ms_clock() - t0);
    }
out:
    give_semaphore(lut_sem);
    return rc;
}

static void ld_make_grain(void)
{
    int16_t *tmp;
    if (grain_ready) return;
    grain_mem = malloc(LD_GRAIN_BYTES);
    tmp = malloc(LD_GRAIN_TMP);
    if (grain_mem && tmp) {
        ld_grain_init(&grain_now, grain_mem, tmp, cfg_g_amount, cfg_g_size, 0x4C555444u);
        grain_ready = 1;
    } else {
        ld_log("no memory for the grain");
        if (grain_mem) { free(grain_mem); grain_mem = 0; }
    }
    if (tmp) free(tmp);
}

/* ------------------------------------------- in camera (ld_direct.c) ---- */

/*
 * The LUT, frame and grain go into Canon's own picture (YUV 4:2:2) while
 * Canon holds its encoder for us: the top half (rows 0 .. h/2-1) at `top`,
 * the bottom half at `bottom`, 2 bytes a pixel, both read through the
 * cached alias and written back (sync_caches) before Canon's DMA reads
 * them. ld_yuv_span2 with a colour cache of 4096 entries: 15-28 s a photo
 * alone, 35-55 s in a series, when Canon develops the next one meanwhile
 * (beta 20 log, 57 photos). Anything missing (LUT, memory) leaves the
 * photo as Canon made it.
 */
#define LD_PIECE   512                  /* pairs a piece: 2 KB */
#define LD_CC_BITS 13                  /* 1.0.3: 8192 sets of two, 128 KB */

/*
 * One note a shot (beta 21), taken as the file number steps at the
 * shutter: what the menu said then. Canon hands its encoder the photos in
 * the order they were shot, one /F call each (any JPEG size; RAW alone
 * makes none, and is not noted), so each call takes the oldest note. A
 * photo gets the LUT it was shot with even when the button switched LUT
 * while it waited in Canon's buffer (beta 20 gave it whatever was chosen
 * when Canon got to it). A note of another size than the call's says the
 * two are out of step: the notes are dropped and that photo gets the menu
 * as it is now, as before. Notes left over are dropped once Canon is idle.
 */
typedef struct {
    int16_t sel;                        /* LUT, 1..lut_count; 0 OFF          */
    uint8_t grain, frame, fade, hal, scan;
    uint8_t size;                       /* JPEG 0 L, 1 M, 2 S, 3 other       */
    uint8_t noted;                      /* 0: no note, the menu at that time */
    int     num, folder;                /* IMG_nnnn, 1nnCANON                */
} ld_shot;

#define LD_QN 32
static ld_shot shot_q[LD_QN];
static volatile unsigned shot_head, shot_tail;   /* next for Canon, next new */
static volatile int shot_missed;        /* calls that found no note yet      */
static volatile int shot_desync;        /* times the notes were out of step  */
static ld_shot job;                     /* set at /F, read by the work        */
/* the newest file number noted or handed out (beta 27b): a call that comes
 * before its shot was noted (the UI task busy reading a LUT, or a shot in
 * the first second after start-up) still knows which file it is */
static volatile int shot_noted_num = -1, shot_noted_folder = -1;

#ifndef LD_SIM
#define LD_LOCK()   uint32_t ld_lk = cli()
#define LD_UNLOCK() sei(ld_lk)
#else
#define LD_LOCK()   sim_lock()
#define LD_UNLOCK() sim_unlock()
#endif

/* the JPEG a shot now makes: 0 L, 1 M, 2 S, 3 another, -1 none (RAW alone) */
static int ld_jpeg_size(void)
{
    int q = pic_quality, sz;
    if (!(q & 0x10000)) return -1;
    sz = (q >> 8) & 0xFF;
    return sz > 2 ? 3 : sz;
}

/* a shot: note what the menu says now (UI task) */
static void ld_note_shot(int num, int folder)
{
    ld_shot n;
    int sz = ld_jpeg_size();
    if (sz < 0) return;                    /* RAW alone: Canon's encoder never sees it */
    memset(&n, 0, sizeof n);
    n.sel = (int16_t)(direct_rc == 0 && !is_movie_mode() ? lut_sel : 0);
    n.grain = (uint8_t)grain_on; n.frame = (uint8_t)frame_on; n.fade = (uint8_t)fade_on;
    n.hal = (uint8_t)hal_on; n.scan = (uint8_t)scan_on;
    n.size = (uint8_t)sz; n.noted = 1; n.num = num; n.folder = folder;
    if (folder != shot_noted_folder || num > shot_noted_num) { shot_noted_num = num; shot_noted_folder = folder; }
    if (n.sel > 0 && sz == 0) batch_total++;
    {
        LD_LOCK();
        if (shot_missed > 0) shot_missed--;        /* its call came first: it went by the menu */
        else if (shot_tail - shot_head < LD_QN) { shot_q[shot_tail % LD_QN] = n; shot_tail++; }
        LD_UNLOCK();
    }
}

/* Canon reaches its encoder with a photo of size code `size` (in Canon's
 * task; must not wait): take its note; 1 = put the LUT in */
static int ld_direct_want(int size)
{
    int have = 0, sz = size < 0 || size > 2 ? 3 : size;
    {
        LD_LOCK();
        if (shot_head != shot_tail) { job = shot_q[shot_head % LD_QN]; shot_head++; have = 1; }
        else shot_missed++;
        if (have && job.size != sz) { shot_head = shot_tail; shot_desync++; have = 0; }
        LD_UNLOCK();
    }
    if (!have) {                           /* no note: the menu as it is now */
        struct card_info *card = get_shooting_card();
        memset(&job, 0, sizeof job);
        job.sel = (int16_t)lut_sel;
        job.grain = (uint8_t)grain_on; job.frame = (uint8_t)frame_on; job.fade = (uint8_t)fade_on;
        job.hal = (uint8_t)hal_on; job.scan = (uint8_t)scan_on;
        job.size = (uint8_t)sz; job.num = shot_last; job.folder = shot_folder;
        if (card) {
            /* the oldest shot not noted yet: the one after the newest noted,
             * or, with none noted since start-up, the card's own number */
            job.folder = card->folder_number;
            if (shot_noted_num >= 0 && card->folder_number == shot_noted_folder &&
                card->file_number > shot_noted_num)
                job.num = shot_noted_num + 1;
            else
                job.num = card->file_number;
            shot_noted_num = job.num; shot_noted_folder = job.folder;
        }
    }
    return direct_rc == 0 && job.sel > 0 && job.sel <= lut_count && job.size == 0 && !is_movie_mode();
}

/* photos with a LUT not yet done: the one in hand, then those waiting;
 * marks: 'W' black and white, 'Y' colour, as many as fit in `n` - 1 */
static int ld_waiting(char *marks, int n)
{
    int k = 0, c = 0;
    unsigned h, t, i;
    {
        LD_LOCK();
        h = shot_head; t = shot_tail;
        LD_UNLOCK();
    }
    if (ld_direct_busy() && job.sel > 0 && job.size == 0) {
        if (k < n - 1) marks[k++] = lut_mono[job.sel - 1] == 1 ? 'W' : 'Y';
        c++;
    }
    for (i = h; i != t; i++) {
        const ld_shot *q = &shot_q[i % LD_QN];
        if (q->sel <= 0 || q->sel > lut_count || q->size != 0) continue;
        if (k < n - 1) marks[k++] = lut_mono[q->sel - 1] == 1 ? 'W' : 'Y';
        c++;
    }
    if (n > 0) marks[k] = 0;
    return c;
}

static uintptr_t ld_row_addr(uintptr_t top, uintptr_t bottom, int w, int h, int y)
{
    uintptr_t base = (y < h / 2 ? top + (uintptr_t)y * (uintptr_t)w * 2u
                                : bottom + (uintptr_t)(y - h / 2) * (uintptr_t)w * 2u);
    return base & ~(uintptr_t)LD_UNCACHED_BIT;
}

static char direct_what[128];             /* for ld_direct_after: what was put in */
static int  direct_num = -1;             /* and its file number (-1 not known) */

static ld_lut lut_photo;                  /* lut_now with this photo's scan exposure */

/* the picture's rows for the glow's rolling grids (ld_glow_rowfn) */
typedef struct { uintptr_t top, bottom; int w, h; } ld_rows;
static const uint32_t *ld_glow_rows(void *ctx, int y)
{
    const ld_rows *R = (const ld_rows *)ctx;
    return (const uint32_t *)ld_row_addr(R->top, R->bottom, R->w, R->h, y);
}

static uint32_t hal_us;                  /* this photo's time in the glow, us */
#ifdef LD_BENCH
/* bench build: this photo's time in each step, us, and where its buffers are */
static uint32_t b_measure, b_lut;
static uintptr_t b_top, b_bottom, b_cache, b_lutmem, b_grain;
#define B_T0() uint32_t bt0 = (uint32_t)get_us_clock()
#define B_ADD(v) (v += (uint32_t)get_us_clock() - bt0)
#else
#define B_T0() ((void)0)
#define B_ADD(v) ((void)0)
#endif

static int ld_direct_work(uintptr_t top, uintptr_t bottom, int w, int h, volatile int *stop)
{
    uint8_t *scr;
    uint32_t *cache;
    int16_t *fmem = 0;
    void *gmem = 0;
    ld_frame fr;
    ld_frame_cfg fc;
    ld_glow gl;
    ld_rows rows;
    uint32_t t0;
    const ld_grain *G;
    const ld_lut *L = &lut_now;
    ld_shot me = job;                        /* this photo's note */
    int y, x, sel = me.sel, use_grain = me.grain, use_frame = me.frame, use_fade = me.fade;
    int use_hal = me.hal && cfg_hal_amount > 0, use_scan = me.scan && cfg_scan_max > 0, ev = 0;

    direct_what[0] = 0;
    direct_num = me.num > 0 ? me.num : -1;   /* beta 27b: also when the call came before its note */
    photo_pct = 0;
    if (sel <= 0 || sel > lut_count) return -1;
    if (ld_load_lut(lut_file[sel - 1], use_fade) != 0) return -2;
    if (use_grain) ld_make_grain();
    scr = malloc(ld_yuv_scratch_bytes(w));
    cache = malloc(ld_yuv_cache_bytes(LD_CC_BITS));
    if (!scr || !cache) {
        if (scr) free(scr);
        if (cache) free(cache);
        return -3;
    }
    if (use_frame) {
        fmem = malloc(ld_frame_bytes(w, h));
        if (fmem) {
            fc.minw = cfg_fr_w; fc.rough = cfg_fr_rough; fc.shift = cfg_fr_shift; fc.soft = cfg_fr_soft; fc.thin = cfg_fr_min;
            fc.shot = (uint32_t)me.folder * 10000u + (uint32_t)me.num;
            fc.gate = cfg_fr_gate < 0 ? fc.shot : (uint32_t)cfg_fr_gate;
            ld_frame_init(&fr, fmem, w, h, &fc);
        }
    }
    hal_us = 0;
    if (use_hal || use_scan) gmem = malloc(ld_glow_bytes(w, h));   /* 1.0.1: about 170 KB */
    if (!gmem && (use_hal || use_scan)) { hal_nomem = 1; use_hal = 0; use_scan = 0; } else hal_nomem = 0;
    ld_yuv_cache_clear(cache, LD_CC_BITS);
    take_semaphore(lut_sem, 0);
    G = (use_grain && grain_ready) ? &grain_now : 0;
    sync_caches();
    if (gmem) {
        /* the picture measured first (1.0.1: every pixel of every 2nd
         * row): where it glows, and how bright the frame is */
        rows.top = top; rows.bottom = bottom; rows.w = w; rows.h = h;
        t0 = get_us_clock();
#ifdef LD_BENCH
        b_measure = 0;
#endif
        ld_glow_begin(&gl, gmem, w, h, cfg_hal_thr, ld_glow_rows, &rows);
        for (y = 0; y < h && !*stop; y += LD_GLOW_STEP)
            ld_glow_row(&gl, (const uint32_t *)ld_row_addr(top, bottom, w, h, y), y);
        ld_glow_end(&gl);
        if (use_hal) hal_us = get_us_clock() - t0;
#ifdef LD_BENCH
        b_measure = (uint32_t)get_us_clock() - t0;
#endif
        if (use_scan) ev = ld_glow_scan_ev(&gl, cfg_scan_key, cfg_scan_max);
        if (ev > 0) { ld_glow_expose_lut(&lut_photo, &lut_now, ev); L = &lut_photo; }
        if (!use_hal || !gl.any) { free(gmem); gmem = 0; }
    }
    {
        char sc[12];
        if (ev > 0) snprintf(sc, sizeof sc, " +%d.%dEV", ev / 10, ev % 10); else sc[0] = 0;
        snprintf(direct_what, sizeof direct_what, "%s%s%s%s%s%s%s", ld_title_of(lut_file[sel - 1]),
                 use_fade && !fade_missing ? " +fade" : "", G ? " +grain" : "", fmem ? " +frame" : "",
                 use_hal ? " +halation" : "", sc, hal_nomem ? " (no memory for halation and scan)" : "");
    }
    ld_yuv_prepare(scr);
#ifdef LD_BENCH
    b_lut = 0;
    b_top = top; b_bottom = bottom; b_cache = (uintptr_t)cache; b_lutmem = (uintptr_t)L->node;
    b_grain = (uintptr_t)grain_mem;
#endif
    for (y = 0; y < h && !*stop; y++) {
        uintptr_t base = ld_row_addr(top, bottom, w, h, y);
        for (x = 0; x < w; x += 2 * LD_PIECE) {
            int pairs = (w - x) / 2 < LD_PIECE ? (w - x) / 2 : LD_PIECE;
            /* 1.0.3: in place, through the cached alias (no copy in and out) */
            uint32_t *src = (uint32_t *)(base + (uintptr_t)x * 2u);
            if (gmem) {
                t0 = get_us_clock();
                ld_glow_span(&gl, src, x, pairs, y, cfg_hal_amount);
                hal_us += get_us_clock() - t0;
            }
            { B_T0(); ld_yuv_span2(L, fmem ? &fr : 0, G, src, x, pairs, y, scr, cache, LD_CC_BITS); B_ADD(b_lut); }
        }
        if (!(y & 31)) photo_pct = y * 100 / h;
    }
    sync_caches();                           /* Canon's DMA reads RAM, not our cache */
    give_semaphore(lut_sem);
    free(scr);
    free(cache);
    if (fmem) free(fmem);
    if (gmem) free(gmem);
    return 0;
}

static void ld_direct_after(int rc, int ms, int w, int h)
{
    char img[16];
    if (direct_num >= 0) snprintf(img, sizeof img, " IMG_%04d", direct_num); else img[0] = 0;
    switch (rc) {
    case 0:
        if (hal_us) {
            int hm = (int)((hal_us + 50000u) / 100000u);    /* tenths of a second */
            ld_log("photo%s: %s, %dx%d, %d.%d s (halation %d.%d s)", img, direct_what, w, h,
                   ms / 1000, ms / 100 % 10, hm / 10, hm % 10);
        } else ld_log("photo%s: %s, %dx%d, %d.%d s", img, direct_what, w, h, ms / 1000, ms / 100 % 10);
#ifdef LD_BENCH
        ld_log("bench photo: measure %d ms, halation %d ms (with measure), LUT+grain+frame %d ms, all %d ms",
               (int)(b_measure / 1000), (int)(hal_us / 1000), (int)(b_lut / 1000), ms);
        ld_log("bench buffers: picture %08X / %08X, colour cache %08X, LUT nodes %08X, grain %08X",
               (int)b_top, (int)b_bottom, (int)b_cache, (int)b_lutmem, (int)b_grain);
#endif
        break;
    case -2: ld_log("photo left as shot: the LUT did not load"); break;
    case -3: ld_log("photo left as shot: no memory"); break;
    case LD_DIRECT_TIMEOUT: ld_log("photo only partly done: Canon would not wait longer (%d s)", ms / 1000); break;
    case LD_DIRECT_BUSY:    ld_log("photo left as shot: still on the photo before"); break;
    default: break;
    }
    photo_pct = 0;
    if (batch_done < batch_total) batch_done++;
#ifdef LD_DIAG
    ld_log("diag: the cell was cleared by Canon and drawn again %d times so far, OLC wake-ups %d", cell_wipes, ui_woken);
#endif
}

/* ------------------------------------------- Picture Style and label ---- */

static int ld_in_button_list(int idx)          /* idx: 0..lut_count-1 */
{
    const char *s = cfg_button;
    char name[LD_FNAME];
    int k;
    if (!s[0] || ld_eq_ci(s, "ALL")) return 1;
    while (*s) {
        while (*s == ' ' || *s == ',') s++;
        for (k = 0; *s && *s != ',' && k < LD_FNAME - 1; s++)
            if (*s != ' ') name[k++] = *s;
        name[k] = 0;
        if (k && ld_eq_ci(name, lut_file[idx])) return 1;
        while (*s && *s != ',') s++;
    }
    return 0;
}

static void ld_switch_lut(void)
{
    int list[LD_MAXLUTS], n = 0, i, pos = -1;
    for (i = 0; i < lut_count; i++) if (ld_in_button_list(i)) list[n++] = i;
    if (!n) return;
    for (i = 0; i < n; i++) if (list[i] == lut_sel - 1) pos = i;
    pos = pos < 0 ? 0 : (pos + 1) % n;
    lut_sel = list[pos] + 1;
    ld_write_cfg();
    /* no message: the name in its cell changes, and that says it all */
    if (cfg_beep) beep_times(pos + 1);
}

/*
 * The label, in one cell of Canon's shooting settings screen (CELL_*): the
 * LUT's name in big type, and under it four boxes side by side, G (grain),
 * B (border: the frame) and F (Fade; beta 22, before: F frame, M Fade),
 * green when on and grey when off, and the progress of the
 * photos in hand ("67%", over every photo shot since the camera was idle;
 * an empty grey box when there is none), in steps of 10%. Under the boxes
 * a dot for each photo not yet done (beta 21): grey for a black-and-white
 * LUT, yellow for a colour one, the one in hand first; four at most, then
 * a red "wait" (the camera's buffer is full). When only the progress and the dots change, only they are
 * repainted, with no blank moment.
 *
 * The cell is read back from the screen before anything is drawn. It is
 * painted only when it is empty (one colour: Canon's cell background) or
 * still holds what was drawn last, so it never covers what Canon shows.
 * Nothing is repainted while the screen still shows it.
 */
#define AREA_SAMPLES 1200

typedef struct {
    int     *x, *y, *w, *h;            /* the cfg values                    */
    int      drawn;                    /* what is on screen is ours         */
    uint8_t  bg;                       /* Canon's background in the cell    */
    char     key[64];                  /* what was drawn                    */
    uint8_t  snap[AREA_SAMPLES];       /* how the cell looked after drawing */
    int      nsnap;
    int      partial;                  /* draw may repaint only what changed */
} ld_area;

static ld_area area_cell = { .x = &cfg_cx, .y = &cfg_cy, .w = &cfg_cw, .h = &cfg_ch };
static uint8_t area_cur[AREA_SAMPLES];

/* every 4th pixel each way, 2 px in from the edges */
static int area_read(const ld_area *A, uint8_t *out)
{
    int x, y, n = 0;
    for (y = *A->y + 2; y < *A->y + *A->h - 2; y += 4)
        for (x = *A->x + 2; x < *A->x + *A->w - 2 && n < AREA_SAMPLES; x += 4)
            out[n++] = bmp_getpixel(x, y);
    return n;
}

static void ld_box(int x, int y, int w, int h, int c)
{
    bmp_fill(c, x, y, w, 2);
    bmp_fill(c, x, y + h - 2, w, 2);
    bmp_fill(c, x, y, 2, h);
    bmp_fill(c, x + w - 2, y, 2, h);
}

#define LD_BOX_W   46
#define LD_BOX_H   25                   /* beta 27: two rows of boxes (26: 28) */
#define LD_BOX_GAP 4
#define LD_ROW_GAP 2                    /* between the two rows              */
#define LD_TITLE_GAP 1                  /* under the name (its font has room below) */
/*
 * The letters and numbers in the boxes (beta 27b): Terminus Bold 20, its
 * ink rows 2..14 (read from ML's data/fonts/term20.rbf), set so the ink,
 * not the font's cell, is centred: 4 px clear of the frame above and below.
 * Sans 23 (ink rows 2..16) was placed by its cell and sat on the top edge.
 */
#define LD_BOX_FONT FONT_MONO_20
#define LD_INK_TOP  2
#define LD_INK_H    13

/*
 * One box: `t` centred, its frame in colour c. With no blank moment, so the
 * progress can change in place: only the inside around the text is
 * filled, the text printed with its background over the old one, then
 * the frame drawn over the edges (the text keeps 1 px clear of it).
 */
static void ld_badge(const ld_area *A, int x, int y, const char *t, int c)
{
    uint32_t font = FONT(LD_BOX_FONT, c, A->bg);
    int ix = x + 2, iy = y + 2, iw = LD_BOX_W - 4, ih = LD_BOX_H - 4, tw, th, tx, ty;
    if (!t[0]) { bmp_fill(A->bg, ix, iy, iw, ih); ld_box(x, y, LD_BOX_W, LD_BOX_H, c); return; }
    tw = bmp_string_width(font, t);
    th = fontspec_height(font);
    tx = x + (LD_BOX_W - tw) / 2;
    ty = y + (LD_BOX_H - LD_INK_H) / 2 - LD_INK_TOP;
    if (tx > ix) bmp_fill(A->bg, ix, iy, tx - ix, ih);
    if (tx + tw < ix + iw) bmp_fill(A->bg, tx + tw, iy, ix + iw - (tx + tw), ih);
    if (ty > iy) bmp_fill(A->bg, tx, iy, tw, ty - iy);
    if (ty + th < iy + ih) bmp_fill(A->bg, tx, ty + th, tw, iy + ih - (ty + th));
    bmp_printf(font, tx, ty, "%s", t);
    ld_box(x, y, LD_BOX_W, LD_BOX_H, c);
}

#define LD_DOTS    4                    /* dots at most, then a red "wait" (beta 26: Canon is busy at 4) */
#define LD_DOT_R   5                    /* radius                            */
#define LD_DOT_STEP 18                  /* centre to centre                  */
#define LD_DOT_GAP 8                    /* from the progress box to the first dot */

typedef struct { const char *title; int g, f, m, hl, pct; char dots[LD_DOTS + 2]; char skey[48]; } ld_view;   /* pct < 0: none */
static char cell_skey[48];               /* name, G, B, F and H as on screen */
static int  pct_x, pct_y;                /* where the progress box is */
static int  dots_x, dots_y;              /* the row of dots: left, centre line */

/*
 * The progress box alone, under G (beta 27): a plain number 0..100, white
 * while photos are in hand; empty and grey otherwise. Drawn as ld_badge:
 * its inside, the number, then its frame.
 */
static void ld_pct_box(const ld_area *A, int pct)
{
    char t[8];
    if (pct >= 0) snprintf(t, sizeof t, "%d", pct); else t[0] = 0;
    ld_badge(A, pct_x, pct_y, t, pct >= 0 ? COLOR_WHITE : COLOR_GRAY(50));
}

/* a round dot of radius r, row by row: its size exactly as drawn here */
static void ld_dot(int cx, int cy, int r, int c)
{
    int j;
    for (j = -r; j <= r; j++) {
        int hw = 0;
        while ((hw + 1) * (hw + 1) + j * j <= r * r + r / 2) hw++;
        bmp_fill(c, cx - hw, cy + j, 2 * hw + 1, 1);
    }
}

/*
 * The dots, slot by slot: each slot painted over with its dot or with the
 * background, never the row cleared first.
 * d: 'W' / 'Y' a dot each, then '!' when the camera's buffer is full
 */
static void ld_dots(const ld_area *A, const char *d)
{
    int i, n = (int)strlen(d), full = n > 0 && d[n - 1] == '!';
    uint32_t font = FONT(FONT_SMALL, COLOR_RED, A->bg);
    int wx = dots_x + LD_DOTS * LD_DOT_STEP + 2, wy = dots_y - fontspec_height(font) / 2;
    if (full) n--;
    for (i = 0; i < LD_DOTS; i++) {
        int cx = dots_x + LD_DOT_R + i * LD_DOT_STEP;
        bmp_fill(A->bg, cx - LD_DOT_R, dots_y - LD_DOT_R - 1, 2 * LD_DOT_R + 2, 2 * LD_DOT_R + 3);
        if (i < n) ld_dot(cx, dots_y, LD_DOT_R, d[i] == 'W' ? COLOR_GRAY(75) : COLOR_YELLOW);
    }
    if (full) bmp_printf(font, wx, wy, "wait");
    else bmp_fill(A->bg, wx, wy, bmp_string_width(font, "wait") + 2, fontspec_height(font));
}

/*
 * Beta 27:  LUT name
 *           [G] [B] [F] [H]
 *           [nn]  o o o o  wait
 */
static void ld_draw_cell(ld_area *A, void *ctx)
{
    static const uint32_t sizes[3] = { FONT_LARGE, FONT_MED_LARGE, FONT_MED };
    const ld_view *v = (const ld_view *)ctx;
    int x = *A->x, y = *A->y, w = *A->w, h = *A->h, i, k, th, top, row, step = LD_BOX_W + LD_BOX_GAP;
    uint32_t font = 0;
    char t[LD_SHOWN + 4];
    if (A->partial && !strcmp(v->skey, cell_skey)) {   /* only the progress and the dots changed */
        ld_pct_box(A, v->pct);
        ld_dots(A, v->dots);
        return;
    }
    ld_copy(cell_skey, sizeof cell_skey, v->skey);
    ld_copy(t, sizeof t, v->title);
    /* everything starts at one left edge, the boxes' (beta 26) */
    row = x + (w - (4 * LD_BOX_W + 3 * LD_BOX_GAP)) / 2;
    for (i = 0; i < 3; i++) {             /* the largest font that fits, across and down */
        font = FONT(sizes[i], COLOR_WHITE, A->bg);
        if (bmp_string_width(font, t) <= x + w - 2 - row &&
            (int)fontspec_height(font) + LD_TITLE_GAP + 2 * LD_BOX_H + LD_ROW_GAP <= h) break;
    }
    for (k = (int)strlen(t); k > 1 && bmp_string_width(font, t) > x + w - 2 - row; k--) t[k - 1] = 0;
    th = fontspec_height(font);
    top = y + (h - (th + LD_TITLE_GAP + 2 * LD_BOX_H + LD_ROW_GAP)) / 2;
    if (top < y) top = y;
    bmp_fill(A->bg, x, y, w, h);
    bmp_printf(font, row, top, "%s", t);
    top += th + LD_TITLE_GAP;
    ld_badge(A, row, top, "G", v->g ? COLOR_GREEN1 : COLOR_GRAY(50));
    ld_badge(A, row + step, top, "B", v->f ? COLOR_GREEN1 : COLOR_GRAY(50));       /* border */
    ld_badge(A, row + 2 * step, top, "F", v->m ? COLOR_GREEN1 : COLOR_GRAY(50));   /* fade */
    ld_badge(A, row + 3 * step, top, "H", v->hl ? COLOR_GREEN1 : COLOR_GRAY(50));  /* halation */
    top += LD_BOX_H + LD_ROW_GAP;
    pct_x = row;                          /* under G */
    pct_y = top;
    ld_pct_box(A, v->pct);
    dots_x = row + LD_BOX_W + LD_DOT_GAP;
    dots_y = top + LD_BOX_H / 2;
    ld_dots(A, v->dots);
}

/*
 * The cell's pixels as last drawn, to put back at once when Canon clears
 * it (diag 2: about 4 times a second while a photo is in hand; drawing it
 * again took long enough to be seen). Copied straight into the bitmap.
 */
static uint8_t *cell_px;                 /* CELL_W x CELL_H, malloc'd once */
static int cell_px_ok;

static void ld_cell_save(const ld_area *A)
{
    uint8_t *b = bmp_vram();
    int y;
    cell_px_ok = 0;
    if (!cell_px) cell_px = malloc((size_t)*A->w * (size_t)*A->h);
    if (!cell_px || !b) return;
    for (y = 0; y < *A->h; y++)
        memcpy(cell_px + y * *A->w, b + *A->x + (*A->y + y) * BMPPITCH, (size_t)*A->w);
    cell_px_ok = 1;
}

static int ld_cell_restore(const ld_area *A)
{
    uint8_t *b = bmp_vram();
    int y;
    if (!cell_px_ok || !b) return 0;
    for (y = 0; y < *A->h; y++)
        memcpy(b + *A->x + (*A->y + y) * BMPPITCH, cell_px + y * *A->w, (size_t)*A->w);
#ifdef LD_SIM
    sim_bmp_put(*A->x, *A->y, *A->w, *A->h);
#endif
    return 1;
}

/*
 * One cell, one tick. `key` names what should be shown ("" = nothing);
 * draw(A) paints it.
 */
static void ld_area_step(ld_area *A, const char *key, void (*draw)(ld_area *A, void *ctx), void *ctx)
{
    int n = area_read(A, area_cur), i, mine = A->nsnap == n;
    uint8_t bg;

    if (A->drawn && mine && !memcmp(area_cur, A->snap, n)) {
        /* ours, untouched */
        if (!key[0]) { bmp_fill(A->bg, *A->x, *A->y, *A->w, *A->h); A->drawn = 0; A->nsnap = 0; return; }
        if (!strcmp(key, A->key)) return;
        A->partial = 1;                      /* all of it is ours, as drawn */
        draw(A, ctx);
        ld_copy(A->key, sizeof A->key, key);
        A->nsnap = area_read(A, A->snap);
        ld_cell_save(A);
        return;
    }
    /*
     * Something changed. The cell is ours to paint if every point is
     * Canon's empty background or still what we drew there: Canon often
     * clears only part of it (after a shot it wiped the left side and left
     * our right edge), and those leftovers are ours, not Canon's text.
     * A point that is neither is Canon showing something: stay out.
     */
    bg = bmp_getpixel(*A->x + 2, *A->y + 2);
    for (i = 0; i < n; i++)
        if (area_cur[i] != bg && !(mine && area_cur[i] == A->snap[i])) {
            A->drawn = 0;
            return;
        }
    if (!key[0]) {
        if (A->drawn || mine) bmp_fill(bg, *A->x, *A->y, *A->w, *A->h);   /* clear leftovers */
        A->drawn = 0; A->nsnap = 0;
        return;
    }
    if (A->drawn) {
        LD_WIPED();                          /* Canon cleared it under us */
        /* the same thing to show, the same background: put it back as it was */
        if (bg == A->bg && !strcmp(key, A->key) && ld_cell_restore(A)) {
            A->nsnap = area_read(A, A->snap);
            return;
        }
    }
    A->bg = bg;
    A->partial = 0;
    draw(A, ctx);
    ld_copy(A->key, sizeof A->key, key);
    A->nsnap = area_read(A, A->snap);
    ld_cell_save(A);
    A->drawn = 1;
}

/* LABEL_GRID=ON: lines every 40 px with their coordinates, and the cell,
 * to find where it belongs on this screen */
static void ld_grid_paint(void)
{
    uint32_t sm = FONT(FONT_SMALL, COLOR_ORANGE, COLOR_BLACK);
    int i;
    for (i = 40; i < 720; i += 40) {
        bmp_fill(COLOR_ORANGE, i, 0, 1, 480);
        bmp_printf(sm, i + 2, 2 + (i / 40 % 2) * 14, "%d", i);
    }
    for (i = 40; i < 480; i += 40) {
        bmp_fill(COLOR_ORANGE, 0, i, 720, 1);
        bmp_printf(sm, 2, i + 2, "%d", i);
    }
    ld_box(cfg_cx, cfg_cy, cfg_cw, cfg_ch, COLOR_WHITE);
}

/* the progress over the photos in hand in steps of 10 (0, 10 .. 100; 100
 * only once all are written), or -1 */
static int ld_batch_pct(void)
{
    int t = batch_total, d = batch_done;
    if (t <= 0) return -1;
    if (d >= t) return 100;
    return (d * 100 + (ld_direct_busy() ? photo_pct : 0)) / t / 10 * 10;
}

static int label_last_ms;

static void ld_label_step(void)
{
    int now = get_ms_clock();
    /* not on the sensor-cleaning screen Canon shows while switching off */
    int visible = display_idle() && !gui_menu_shown() && !lv && !is_play_or_qr_mode() &&
                  !sensor_cleaning && !ml_shutdown_requested;
    char key[64];
    ld_view v;
    int waiting;

    /* while photos are in hand Canon redraws its screen, clearing the
     * cell: it is looked at every 10 ms then and put back as it was
     * (beta 19: every 300 ms and drawn anew, and it blinked) */
    if (!visible || now - label_last_ms < (batch_total ? 10 : 300)) return;
    label_last_ms = now;
    if (cfg_grid) { ld_grid_paint(); return; }
    v.title = lut_name[lut_sel];
    v.g = grain_on; v.f = frame_on; v.m = fade_on && !fade_missing; v.hl = hal_on;
    v.pct = ld_batch_pct();
    waiting = ld_waiting(v.dots, LD_DOTS + 1);
    if (waiting >= LD_DOTS) { v.dots[LD_DOTS] = '!'; v.dots[LD_DOTS + 1] = 0; }   /* buffer full: "wait" */
    snprintf(v.skey, sizeof v.skey, "%s|%d|%d|%d|%d", v.title, v.g, v.f, v.m, v.hl);
    /* shown with a LUT chosen, or while photos shot with one are not done */
    if (cfg_label && (lut_sel || waiting)) snprintf(key, sizeof key, "%s|%d|%s", v.skey, v.pct, v.dots);
    else key[0] = 0;
    ld_area_step(&area_cell, key, ld_draw_cell, &v);
}

/* ------------------------------------------ shots and the UI task ---- */

/*
 * New shots, by the card's file number (it steps at the shutter): each is
 * noted (ld_note_shot); those with a LUT count into the batch. The batch
 * ends once Canon has been idle for 1.5 s with nothing in our hands and
 * no note waiting (10 s if one is left: a shot that never reached the
 * encoder); the box empties and leftover notes are dropped.
 */
static void ld_watch_step(void)
{
    static int last_num = -1, last_folder = -1, idle_since, desync_seen;
    struct card_info *card = get_shooting_card();
    int now = get_ms_clock(), queued, waiting;
    if (card) {
        int cur = card->file_number, fol = card->folder_number, k;
        if (last_num >= 0 && fol == last_folder + 1 && cur >= 1 && cur <= 20 && last_num >= 9980) {
            for (k = 1; k <= cur; k++) ld_note_shot(k, fol);   /* IMG_9999, then a new folder */
            last_num = cur;
            last_folder = fol;
        } else if (last_num < 0 || fol != last_folder || cur < last_num || cur - last_num > 20) {
            last_num = cur;                      /* start-up, another folder or card */
            last_folder = fol;
        } else if (cur > last_num) {
            for (k = last_num + 1; k <= cur; k++) ld_note_shot(k, fol);
            last_num = cur;
        }
        shot_last = cur;
        shot_folder = fol;
    }
    if (shot_desync != desync_seen) {
        desync_seen = shot_desync;
        ld_log("shots and Canon's encoder out of step: notes dropped, the photo got the menu as it was then");
    }
    queued = shot_head != shot_tail;
    if (!batch_total && !queued) return;
    waiting = ld_waiting(0, 0);
    if (waiting > batch_most) batch_most = waiting;
    if (!job_state_ready_to_take_pic() || ld_direct_busy()) { idle_since = 0; return; }
    if (!idle_since) idle_since = now ? now : 1;
    else if (now - idle_since > (queued ? 10000 : 1500)) {
        if (batch_total >= 2) ld_log("series: %d photos, up to %d waiting at once", batch_total, batch_most);
        {
            LD_LOCK();
            shot_head = shot_tail;
            shot_missed = 0;
            LD_UNLOCK();
        }
        batch_total = batch_done = batch_most = 0;
        idle_since = 0;
    }
}

/*
 * Whether each LUT is black and white (its dots grey), found once while
 * the camera is idle: a LUT not loaded yet is read into memory of its own
 * (about 1 s for 33^3) and looked at. Loading one sets it too.
 */
static void ld_mono_step(void)
{
    static int8_t tried[LD_MAXLUTS];
    static ld_lut probe;
    char path[LD_PATH], err[64];
    uint32_t *node;
    uint8_t *buf;
    ld_rd r;
    int i;
    for (i = 0; i < lut_count; i++) if (lut_mono[i] < 0 && !tried[i]) break;
    if (i >= lut_count) return;
    tried[i] = 1;
    node = malloc(LD_LUT_BYTES);
    buf = fio_malloc(64 * 1024);
    if (node && buf) {
        snprintf(path, sizeof(path), "%s%s", LD_LUTDIR, lut_file[i]);
        r.f = FIO_OpenFile(path, O_RDONLY);
        if (r.f) {
            if (ld_cube_parse_post(&probe, node, 0, ld_file_read, &r, buf, 64 * 1024, err, sizeof err) == 0)
                lut_mono[i] = (int8_t)ld_lut_is_mono(&probe, 3);
            FIO_CloseFile(r.f);
        }
    }
    if (node) free(node);
    if (buf) fio_free(buf);
}

#ifdef LD_BENCH
/*
 * Bench build only: what the CPU is and how fast its memory answers, once
 * after start, written to the log as raw numbers. Only reads CP15 (as ML's
 * own patch code does from a task); writes only its own buffer.
 */
#if defined(__arm__) && !defined(LD_SIM)
#define CP15(op1, crn, crm, op2) ({ uint32_t v_; __asm__ volatile ("mrc p15, " #op1 ", %0, " #crn ", " #crm ", " #op2 : "=r"(v_)); v_; })
#else
#define CP15(op1, crn, crm, op2) 0u
#endif

static uint32_t b_rand;
static uint32_t b_rnd(void) { b_rand = b_rand * 1664525u + 1013904223u; return b_rand >> 8; }

/* a random cycle through one word in each 32-byte line of `bytes` at buf,
 * the words holding addresses with `alias` or'ed in; then `loads` loads
 * along it. perm: scratch of bytes/32 words. Returns us. */
static uint32_t b_chase(uint32_t *buf, uint32_t *perm, int bytes, uint32_t alias, int loads)
{
    int lines = bytes / 32, i, k;
    volatile uint32_t *q;
    uint32_t t0, sink;
    for (i = 0; i < lines; i++) perm[i] = (uint32_t)i;
    for (i = lines - 1; i > 0; i--) {               /* Sattolo: one cycle through all */
        int j = (int)(b_rnd() % (uint32_t)i);
        uint32_t t = perm[i]; perm[i] = perm[j]; perm[j] = t;
    }
    for (i = 0; i < lines; i++)
        buf[perm[i] * 8] = ((uint32_t)(uintptr_t)&buf[perm[(i + 1) % lines] * 8]) | alias;
    sync_caches();
    q = (volatile uint32_t *)(((uintptr_t)&buf[perm[0] * 8]) | alias);
    t0 = (uint32_t)get_us_clock();
    for (k = 0; k < loads; k += 8) {
        q = (volatile uint32_t *)*q; q = (volatile uint32_t *)*q; q = (volatile uint32_t *)*q; q = (volatile uint32_t *)*q;
        q = (volatile uint32_t *)*q; q = (volatile uint32_t *)*q; q = (volatile uint32_t *)*q; q = (volatile uint32_t *)*q;
    }
    t0 = (uint32_t)get_us_clock() - t0;
    sink = (uint32_t)(uintptr_t)q;
    buf[0] ^= sink & 0;                             /* keep q */
    return t0;
}

/* `iters` turns of 16 register adds, a subtract and a branch: 18 instructions */
static uint32_t b_alu(int iters)
{
    uint32_t t0 = (uint32_t)get_us_clock();
#if defined(__arm__) && !defined(LD_SIM)
    int n = iters, a = 1;
    __asm__ volatile (
        "1:\n"
        "add %1, %1, %1\n add %1, %1, %1\n add %1, %1, %1\n add %1, %1, %1\n"
        "add %1, %1, %1\n add %1, %1, %1\n add %1, %1, %1\n add %1, %1, %1\n"
        "add %1, %1, %1\n add %1, %1, %1\n add %1, %1, %1\n add %1, %1, %1\n"
        "add %1, %1, %1\n add %1, %1, %1\n add %1, %1, %1\n add %1, %1, %1\n"
        "subs %0, %0, #1\n bne 1b\n"
        : "+r"(n), "+r"(a) : : "cc");
#else
    volatile int a = 1, k;
    for (k = 0; k < iters * 16; k++) a += a;
#endif
    return (uint32_t)get_us_clock() - t0;
}

static void ld_bench(void)
{
    static const int sizes[] = { 2048, 4096, 8192, 16384, 32768, 65536, 262144 };
    uint32_t *buf, *perm, t, sum = 0;
    int i, k, n = (int)(sizeof sizes / sizeof sizes[0]);
    uint32_t dtcm = CP15(0, c9, c1, 0), itcm = CP15(0, c9, c1, 1);

    ld_log("bench cp15: id %08X cache type %08X tcm size %08X control %08X",
           (int)CP15(0, c0, c0, 0), (int)CP15(0, c0, c0, 1), (int)CP15(0, c0, c0, 2), (int)CP15(0, c1, c0, 0));
    ld_log("bench cp15: d-cacheable %08X i-cacheable %08X bufferable %08X data ap %08X instr ap %08X",
           (int)CP15(0, c2, c0, 0), (int)CP15(0, c2, c0, 1), (int)CP15(0, c3, c0, 0),
           (int)CP15(0, c5, c0, 2), (int)CP15(0, c5, c0, 3));
    ld_log("bench cp15: regions %08X %08X %08X %08X %08X %08X %08X %08X",
           (int)CP15(0, c6, c0, 0), (int)CP15(0, c6, c1, 0), (int)CP15(0, c6, c2, 0), (int)CP15(0, c6, c3, 0),
           (int)CP15(0, c6, c4, 0), (int)CP15(0, c6, c5, 0), (int)CP15(0, c6, c6, 0), (int)CP15(0, c6, c7, 0));
    ld_log("bench cp15: dtcm %08X itcm %08X", (int)dtcm, (int)itcm);

    t = b_alu(500000);
    ld_log("bench cpu: 500000 x (16 adds + subs + bne) in %d us", (int)t);

    buf = malloc(1024 * 1024 + 64 * 1024);
    if (!buf) { ld_log("bench: no 1 MB to measure memory with"); return; }
    perm = buf + 1024 * 1024 / 4;
    ld_log("bench buffer at %08X", (int)(uintptr_t)buf);
    b_rand = 12345;
    for (i = 0; i < n; i++) {
        t = b_chase(buf, perm, sizes[i], 0, 400000);
        ld_log("bench chase cached %d KB: 400000 loads in %d us", sizes[i] / 1024, (int)t);
    }
    t = b_chase(buf, perm, 262144, LD_UNCACHED_BIT, 100000);
    ld_log("bench chase uncached 256 KB: 100000 loads in %d us", (int)t);
    /* sequential: 1 MB read through the cache, three times; 512 KB copied */
    sync_caches();
    t = (uint32_t)get_us_clock();
    for (k = 0; k < 3; k++) for (i = 0; i < 1024 * 1024 / 4; i += 8)
        sum += buf[i] + buf[i + 1] + buf[i + 2] + buf[i + 3] + buf[i + 4] + buf[i + 5] + buf[i + 6] + buf[i + 7];
    t = (uint32_t)get_us_clock() - t;
    ld_log("bench read 3 MB through the cache: %d us (sum %08X)", (int)t, (int)sum);
    t = (uint32_t)get_us_clock();
    for (k = 0; k < 4; k++) memcpy(buf + 128 * 1024, buf, 512 * 1024);
    t = (uint32_t)get_us_clock() - t;
    ld_log("bench memcpy 4 x 512 KB: %d us", (int)t);
    if (dtcm & 1) {                                  /* the data TCM, read only */
        volatile uint32_t *d = (volatile uint32_t *)(uintptr_t)(dtcm & 0xFFFFF000u);
        int words = 1024;                            /* 4 KB, the smallest a TCM is */
        t = (uint32_t)get_us_clock();
        for (k = 0; k < 200; k++) for (i = 0; i < words; i += 8)
            sum += d[i] + d[i + 1] + d[i + 2] + d[i + 3] + d[i + 4] + d[i + 5] + d[i + 6] + d[i + 7];
        t = (uint32_t)get_us_clock() - t;
        ld_log("bench read 200 x 4 KB of DTCM: %d us (sum %08X)", (int)t, (int)sum);
    }
    free(buf);
}
#endif

static void ld_ui_task(void *unused)
{
    int tried_sel = -1, tried_fade = -1;
    (void)unused;
    while (!ml_started) msleep(100);
    msleep(1500);
#ifdef LD_DIAG
    ld_log("lutdev DIAGNOSTIC build (sizes and qualities): every /F and /R call is logged");
#endif
    ld_log("lutdev " LD_VERSION " started: %d LUTs, LUT %s, grain %s, frame %s, fade %s, halation %s, scan %s, in camera: %s",
           lut_count, lut_sel ? lut_file[lut_sel - 1] : "OFF", grain_on ? "ON" : "OFF", frame_on ? "ON" : "OFF",
           fade_on ? "ON" : "OFF", hal_on ? "ON" : "OFF", scan_on ? "ON" : "OFF",
           direct_rc == 0 ? "ready" : direct_rc == -1 ? "not a 5D Mark II 2.1.2, nothing to do" : "hooks refused");
#ifdef LD_BENCH
    {
        int tries;
        for (tries = 0; tries < 600 && (ld_direct_busy() || !job_state_ready_to_take_pic()); tries++) msleep(100);
        ld_bench();
    }
#endif
    for (;;) {
#ifdef LD_DIAG
        ld_direct_diag_ev e;
        while (ld_direct_diag(&e)) {
            if (e.kind == 'F')
                ld_log("diag /F t=%d size code r3=%d r0=%08X r1=%08X r2=%08X cpsr=%X, table %dx%d, top sum %08X; last /R for this size %08X sum %08X",
                       e.t, (int)e.r3, (int)e.r0, (int)e.r1, (int)e.r2, (int)e.cpsr, e.w, e.h, (int)e.sum_top, (int)e.guess, (int)e.sum);
            else
                ld_log("diag /R t=%d r0=%08X r1=%08X r2=%08X r3=%08X, sum %08X", e.t, (int)e.r0, (int)e.r1, (int)e.r2, (int)e.r3, (int)e.sum);
            ld_log("  EDMAC 13: addr %08X size %d xa %d xb %d ya %d yb %d xn %d yn %d",
                   (int)e.dma_addr, (int)e.dma_size, (int)e.dma_xa, (int)e.dma_xb, (int)e.dma_ya, (int)e.dma_yb, (int)e.dma_xn, (int)e.dma_yn);
        }
#endif
        if (ui_req) { ui_req = 0; ld_switch_lut(); }
        ld_watch_step();
        /* the chosen LUT (and Fade) read in while the camera is idle, so a
         * shot does not wait for it */
        if (lut_sel > 0 && lut_sel <= lut_count && direct_rc == 0 && !ld_direct_busy() && job_state_ready_to_take_pic() &&
            (!ld_eq_ci(lut_loaded, lut_file[lut_sel - 1]) || lut_loaded_fade != fade_on) &&
            (tried_sel != lut_sel || tried_fade != fade_on)) {
            tried_sel = lut_sel; tried_fade = fade_on;   /* once: a bad file is not read again and again */
            ld_load_lut(lut_file[lut_sel - 1], fade_on);
        } else if (direct_rc == 0 && !batch_total && shot_head == shot_tail && !ui_req &&
                   !ld_direct_busy() && job_state_ready_to_take_pic()) {
            ld_mono_step();                  /* black-and-white LUTs, once each */
        }
        ld_label_step();
        /*
         * Beta 27: while photos are in hand Canon redraws the screen and
         * clears the cell; its redraws come with a GMT_OLC_INFO_CHANGED
         * event, and that event wakes this task (ld_keypress_raw), so the
         * cell is put back right after, not up to a tick or two later.
         */
        if (batch_total && ui_wake) {
            if (take_semaphore(ui_wake, 10) == 0) { LD_WOKEN(); label_last_ms = 0; }
        } else {
            msleep(batch_total ? 10 : 100);
        }
    }
}

/* GMT_OLC_INFO_CHANGED on the 5D Mark II 2.1.2 (platform/5D2.212/gui.h; modules do not see it) */
#define LD_OLC_EVENT 59

/* every GUI event, raw (in Canon's GUI task: give, never wait) */
static unsigned int ld_keypress_raw(uintptr_t ctx)
{
    const struct event *ev = (const struct event *)ctx;
    if (ev && ev->param == LD_OLC_EVENT && batch_total && ui_wake) give_semaphore(ui_wake);
    return 1;                                /* always passed on */
}

static unsigned int ld_keypress(unsigned int key)
{
    if (key == MODULE_KEY_PICSTYLE && lut_count > 0 && !gui_menu_shown() &&
        !is_play_mode() && !lv && !is_movie_mode()) {
        ui_req = 1;                          /* handled on the UI task */
        return 0;                            /* and not by Canon */
    }
    return 1;
}

/* ------------------------------------------------------------- menu ---- */

static MENU_UPDATE_FUNC(ld_save_update)
{
    if (lut_sel != saved_sel || grain_on != saved_grain || frame_on != saved_frame || fade_on != saved_fade ||
        hal_on != saved_hal || scan_on != saved_scan)
        ld_write_cfg();
}

static MENU_UPDATE_FUNC(ld_fade_update)
{
    ld_save_update(entry, info);
    if (fade_on && (fade_missing || !is_file(LD_LUTDIR LD_FADEFILE)))
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "No usable ML/LUTS/FADE.CUB on the card: photos get no Fade.");
}

static MENU_UPDATE_FUNC(ld_lut_update)
{
    ld_save_update(entry, info);
    if (direct_rc != 0) {
        MENU_SET_RINFO("Not working");
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "lutdev works on the 5D Mark II with firmware 2.1.2 only.");
    } else if (lut_sel) {
        MENU_SET_RINFO("JPEG");
    }
    if (!lut_count)
        MENU_SET_WARNING(MENU_WARN_ADVICE, "No LUTs: put .CUB files in ML/LUTS on the card, then restart.");
}

static struct menu_entry ld_menu[] = {
    {
        .name    = "LUT",
        .priv    = &lut_sel,
        .min     = 0,
        .max     = 0,                     /* set from ML/LUTS at start-up */
        .choices = lut_choices,
        .update  = ld_lut_update,
        .help    = "Your LUT on every new JPEG L, before the camera writes it. Picture Style: next LUT.",
        .help2   = "lutdev " LD_VERSION ". LUTs: .CUB files in ML/LUTS. Log: ML/LOGS/LUTDEV.LOG",
    },
    {
        .name    = "Grain",
        .priv    = &grain_on,
        .max     = 1,
        .choices = CHOICES("OFF", "ON"),
        .update  = ld_save_update,
        .help    = "Fine monochrome film grain on new photos.",
        .help2   = "Strength and size: GRAIN_AMOUNT, GRAIN_SIZE in ML/SETTINGS/LUTDEV.CFG",
    },
    {
        .name    = "Frame",
        .priv    = &frame_on,
        .max     = 1,
        .choices = CHOICES("OFF", "ON"),
        .update  = ld_save_update,
        .help    = "Black film-scan border with an uneven edge, off centre as on a scan.",
        .help2   = "FRAME_W, _ROUGH, _SOFT, _SHIFT, _MIN, _GATE in ML/SETTINGS/LUTDEV.CFG",
    },
    {
        .name    = "Fade",
        .priv    = &fade_on,
        .max     = 1,
        .choices = CHOICES("OFF", "ON"),
        .update  = ld_fade_update,
        .help    = "Washed-out film look after the LUT: ML/LUTS/FADE.CUB (Pixelmator Pro Fade).",
        .help2   = "Pixelmator Pro: Fade alone, then LUT > Export Adjustments as LUT, name it FADE.",
    },
    {
        .name    = "Halation",
        .priv    = &hal_on,
        .max     = 1,
        .choices = CHOICES("OFF", "ON"),
        .update  = ld_save_update,
        .help    = "Warm glow where clipped light meets dark, as film's base reflects it.",
        .help2   = "HALATION_AMOUNT: 50 medium, 100 strong (ML/SETTINGS/LUTDEV.CFG)",
    },
    {
        .name    = "Scan exposure",
        .priv    = &scan_on,
        .max     = 1,
        .choices = CHOICES("OFF", "ON"),
        .update  = ld_save_update,
        .help    = "A dark frame brightened before the LUT, as a lab scanner meters each negative.",
        .help2   = "Never darker; at most SCAN_MAX tenths of a stop (10). SCAN_TARGET in LUTDEV.CFG",
    },
};

/* ----------------------------------------------------------- module ---- */

static unsigned int ld_init(void)
{
    cfg_sem = create_named_semaphore("lutdev_cfg", 1);
    log_sem = create_named_semaphore("lutdev_log", 1);
    lut_sem = create_named_semaphore("lutdev_lut", 1);
    ui_wake = create_named_semaphore("lutdev_wake", 0);

    ld_scan_luts();
    ld_read_cfg();
    saved_sel = lut_sel;
    saved_grain = grain_on;
    saved_frame = frame_on;
    saved_fade = fade_on;
    saved_hal = hal_on;
    saved_scan = scan_on;
    ld_write_cfg();                         /* the current keys, old ones dropped */
    lut_mem = malloc(LD_LUT_BYTES);

    ld_menu[0].max = lut_count;
    menu_add("Shoot", ld_menu, COUNT(ld_menu));
    direct_rc = ld_direct_start(ld_direct_want, ld_direct_work, ld_direct_after);
    task_create("lutdev_ui", 0x1c, 0x4000, ld_ui_task, 0);
    return 0;
}

static unsigned int ld_deinit(void)
{
    return 0;                               /* modules unload only at shutdown */
}

MODULE_INFO_START()
    MODULE_INIT(ld_init)
    MODULE_DEINIT(ld_deinit)
MODULE_INFO_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_KEYPRESS, ld_keypress, 0)
    MODULE_CBR(CBR_KEYPRESS_RAW, ld_keypress_raw, 0)
MODULE_CBRS_END()
