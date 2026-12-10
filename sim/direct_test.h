/* direct_test.h - the few Magic Lantern calls ld_direct.c uses, for a desktop test. */
#ifndef DIRECT_TEST_H
#define DIRECT_TEST_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
extern const char *camera_model, *firmware_version;
int  get_ms_clock(void);
struct semaphore;
struct semaphore *create_named_semaphore(const char *name, int initial);
int  take_semaphore(struct semaphore *s, int timeout);
int  give_semaphore(struct semaphore *s);
void task_create(const char *name, int prio, int stack, void (*fn)(void *), void *arg);
typedef void (*patch_hook_function_cbr)(uint32_t *regs, uint32_t *stack, uint32_t pc);
int patch_hook_function(uintptr_t addr, uint32_t orig, patch_hook_function_cbr f, const char *d);
int unpatch_memory(uintptr_t addr);
uint32_t direct_test_peek32(uint32_t a);
static inline uint32_t cli(void) { return 0; }
static inline void sei(uint32_t o) { (void)o; }
#endif
