# lutdev.mo -- your own 3D LUT on every photo, put in by the camera itself
# (EOS 5D Mark II, firmware 2.1.2).
#
# Build with ../build.sh, which copies this directory into a Magic Lantern
# tree as modules/lutdev and passes LD_ENGINE.

MODULE_NAME = lutdev

LD_ENGINE  ?= ../../../lutdev/engine
ENGINE_SRC  = ld_lut ld_frame ld_yuv ld_glow

MODULE_OBJS = $(BUILD_DIR)/lutdev.o $(BUILD_DIR)/ld_direct.o $(addprefix $(BUILD_DIR)/le_,$(addsuffix .o,$(ENGINE_SRC)))

TOP_DIR = ../..

include $(TOP_DIR)/modules/Makefile
.DEFAULT_GOAL := $(BUILD_DIR)/module_complete

CFLAGS += -I$(LD_ENGINE)
ifdef LD_DIAG
CFLAGS += -DLD_DIAG
endif
ifdef LD_BENCH
CFLAGS += -DLD_BENCH
endif

# The engine is built without ML's -ffast-math / -fsingle-precision-constant,
# and its per-pixel files at -O2 (at -Os gcc calls __aeabi_idiv even for
# constant divisors; the ARM946E-S has no divide instruction).
$(BUILD_DIR)/le_%.o: $(LD_ENGINE)/%.c | $(BUILD_DIR)
	$(CC) $(filter-out -ffast-math -fsingle-precision-constant -Werror -Wdouble-promotion -Wextra,$(CFLAGS)) -std=gnu99 -fwrapv $(if $(filter ld_lut ld_frame ld_yuv ld_glow,$*),-O2) -c -o $@ $<
