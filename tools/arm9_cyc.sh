#!/bin/sh
# ARM946E-S cycle model of engine/ld_yuv.c (tools/arm9_cyc.py over a qemu-arm trace).
#   tools/arm9_cyc.sh MODE FG LUT.cube picture.uyvy(512x256)   [MODE: see sim/yuv_arm.c]
set -eu
cd "$(dirname "$0")/.."
M=$1; G=$2; CUBE=$3; PIC=$4
arm-none-eabi-gcc -O2 -march=armv5te -marm -mfloat-abi=soft --specs=rdimon.specs -std=gnu99 -fwrapv -g -DLD_YUV_REF -Iengine \
  -o /tmp/yuv_arm sim/yuv_arm.c engine/ld_yuv.c engine/ld_lut.c engine/ld_frame.c -lm
qemu-arm -d in_asm,exec,nochain -D /tmp/yuv_arm.log /tmp/yuv_arm "$CUBE" "$PIC" "$M" "$G" >/dev/null
python3 tools/arm9_cyc.py /tmp/yuv_arm.log /tmp/yuv_arm 131072 'yuv|memcpy|tetra'
