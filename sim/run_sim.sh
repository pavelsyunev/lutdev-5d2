#!/bin/sh
# Build lutdev.c against the desktop stand-in for Magic Lantern and run the
# camera scenarios on a card folder. Needs test/data (tools/make_test_data.py).
set -eu
cd "$(dirname "$0")/.."
D=test/data
cc -O1 -g -std=gnu99 -Wall -Wno-unused-function -DLD_SIM -DSE_HOSTED -Isim -Iengine -Imodule -pthread \
   -o test/sim_main sim/sim_main.c sim/ld_sim.c engine/ld_lut.c engine/ld_frame.c engine/ld_yuv.c engine/ld_glow.c
CARD=$(mktemp -d)
mkdir -p $CARD/DCIM/100EOS5D $CARD/ML/LUTS $CARD/ML/SETTINGS $CARD/ML/LOGS
cp $D/WARMTEST.CUB $CARD/ML/LUTS/WARMTEST.CUB
cp $D/SMALL17.CUB  $CARD/ML/LUTS/2SMALL.CUB
printf 'junk' > $CARD/ML/LUTS/._WARMT.CUB
# LUTDEV.CFG as beta 15 left it
printf 'LUT=WARMTEST.CUB\nGRAIN=ON\nFRAME=OFF\nDEVELOP=CAMERA\nIDLE_MS=2000\nQUALITY=95\nFRAME_W=9\nOUTPUT=REPLACE\nLED=ON\nNAME_X=32\nPROG_X=475\n' > $CARD/ML/SETTINGS/LUTDEV.CFG
echo "== phase 1 (another camera)"
r1=0; ./test/sim_main $CARD phase1 || r1=$?
# a Fade LUT as Pixelmator exports it: 9^3, blacks lifted to 0.08
awk 'BEGIN { print "#Created by: test"; print "TITLE \"Fade\""; print "LUT_3D_SIZE 9";
  for (b = 0; b < 9; b++) for (g = 0; g < 9; g++) for (r = 0; r < 9; r++)
    printf "%.6f %.6f %.6f\n", 0.08 + 0.92 * r / 8, 0.08 + 0.92 * g / 8, 0.08 + 0.92 * b / 8 }' > $CARD/ML/LUTS/FADE.CUB
# a black-and-white LUT: every output its input's luma
awk 'BEGIN { print "TITLE \"Mono\""; print "LUT_3D_SIZE 9";
  for (b = 0; b < 9; b++) for (g = 0; g < 9; g++) for (r = 0; r < 9; r++) {
    y = (0.299 * r + 0.587 * g + 0.114 * b) / 8; printf "%.6f %.6f %.6f\n", y, y, y } }' > $CARD/ML/LUTS/3MONO.CUB
echo "== phase 2 (5D Mark II 2.1.2)"
r2=0; ./test/sim_main $CARD phase2 || r2=$?
echo "== log"; cat $CARD/ML/LOGS/LUTDEV.LOG
echo "== LUTDEV.CFG"; cat $CARD/ML/SETTINGS/LUTDEV.CFG
exit $((r1 + r2))
