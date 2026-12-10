/* spy_test.h - the few Magic Lantern calls ld_spy.c uses, for a desktop test. */
#ifndef SPY_TEST_H
#define SPY_TEST_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdlib.h>
extern const char *camera_model, *firmware_version;
uint32_t get_us_clock(void);
int  get_ms_clock(void);
void msleep(int ms);
static inline uint32_t cli(void) { return 0; }
static inline void sei(uint32_t o) { (void)o; }
struct semaphore;
struct semaphore *create_named_semaphore(const char *name, int initial);
int  take_semaphore(struct semaphore *s, int timeout);
int  give_semaphore(struct semaphore *s);
void task_create(const char *name, int prio, int stack, void (*fn)(void *), void *arg);
typedef void (*patch_hook_function_cbr)(uint32_t *regs, uint32_t *stack, uint32_t pc);
int patch_hook_function(uintptr_t addr, uint32_t orig, patch_hook_function_cbr f, const char *d);
FILE *FIO_CreateFileOrAppend(const char *p);
FILE *FIO_CreateFile(const char *p);
int  FIO_WriteFile(FILE *f, const void *b, size_t n);
void FIO_CloseFile(FILE *f);
struct edmac_info { unsigned int off1a, off1b, off2a, off2b, off3, xa, xb, ya, yb, xn, yn; };
struct edmac_info edmac_get_info(uint32_t ch);
uint32_t edmac_get_address(uint32_t ch);
uint32_t edmac_get_total_size(struct edmac_info *info, int include_offsets);
uint32_t spy_test_peek32(uint32_t a);
void *spy_test_ptr(uint32_t a);
#define SPY_PTR(a) spy_test_ptr(a)
#endif
