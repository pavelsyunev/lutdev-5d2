/*
 * ld_direct.h - the LUT straight into Canon's JPEG (5D Mark II, firmware
 * 2.1.2): see ld_direct.c. GPL v2.
 */
#ifndef LD_DIRECT_H
#define LD_DIRECT_H
#include <stdint.h>

/* 1: put the LUT into this photo now (asked for every photo Canon hands
 * its encoder, in Canon's task, just before the encoder starts; must not
 * wait). size: Canon's size code, 0 L, 1 M, 2 S */
typedef int  (*ld_direct_want_fn)(int size);
/* the work, in our task: the picture's two halves (YUV 4:2:2, U Y0 V Y1),
 * w x h; stop at the next band once *stop is set. 0: done, < 0: left alone */
typedef int  (*ld_direct_work_fn)(uintptr_t top, uintptr_t bottom, int w, int h, volatile int *stop);
/* after Canon went on: rc of the work (or LD_DIRECT_*), its time */
typedef void (*ld_direct_after_fn)(int rc, int ms, int w, int h);

#define LD_DIRECT_TIMEOUT  (-100)      /* Canon would not wait longer: stopped part way */
#define LD_DIRECT_BUSY     (-101)      /* still on the photo before: this one left alone */

/* the hooks: 0 on, < 0 not (another camera or firmware, a hook refused) */
int ld_direct_start(ld_direct_want_fn want, ld_direct_work_fn work, ld_direct_after_fn after);
int ld_direct_hooked(void);
/* a photo in our hands right now (Canon waiting for it) */
int ld_direct_busy(void);

#ifdef LD_DIAG
/* diagnostic builds: one call of /F or /R as Canon made it (see ld_direct.c) */
typedef struct {
    int t, kind;                           /* ms; 'F' or 'R' */
    uint32_t r0, r1, r2, r3, cpsr;
    int w, h;                              /* the size table, for r3 (F) */
    uint32_t guess, sum, sum_top;          /* F: last /R for this size and its sum; R: sum at r0 */
    uint32_t dma_addr, dma_size, dma_xa, dma_ya, dma_xn, dma_yn, dma_xb, dma_yb;   /* EDMAC 13 */
    volatile int ready;
} ld_direct_diag_ev;
int ld_direct_diag(ld_direct_diag_ev *out);
#endif

#endif
