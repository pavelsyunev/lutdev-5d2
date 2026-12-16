#!/bin/sh
# Build lutdev.mo for the EOS 5D Mark II (firmware 2.1.2).
#
#   ./build.sh /path/to/magiclantern_simplified   (checked out at ed3e7c0)
#   LD_DIAG=1 ./build.sh ...   diagnostic build logging Canon's JPEG calls (card_diag/)
#   LD_BENCH=1 ./build.sh ...  bench build: CPU and memory measured once, each photo's steps timed (card_bench/)
#
# Copies module/ into the Magic Lantern tree as modules/lutdev, builds ML's
# 5D2.212 symbol list, builds the module, checks every symbol it imports is
# exported by the 5D2 build, and writes card/ laid out as the card root.
set -eu
ML=${1:?usage: build.sh /path/to/magiclantern_simplified}
HERE=$(cd "$(dirname "$0")" && pwd)
OUT="$HERE/card"
DIAG=""
if [ -n "${LD_DIAG:-}" ]; then DIAG="LD_DIAG=1"; OUT="$HERE/card_diag"; echo "diagnostic build (LD_DIAG)"; fi
if [ -n "${LD_BENCH:-}" ]; then DIAG="LD_BENCH=1"; OUT="$HERE/card_bench"; echo "bench build (LD_BENCH)"; fi

rm -rf "$ML/modules/lutdev"
cp -r "$HERE/module" "$ML/modules/lutdev"
make -s -C "$ML/platform/5D2.212" build/5D2_212.sym >/dev/null
make -s -C "$ML/modules/lutdev" LD_ENGINE="$HERE/engine" clean >/dev/null
make -C "$ML/modules/lutdev" LD_ENGINE="$HERE/engine" $DIAG

SYM="$ML/platform/5D2.212/build/magiclantern.sym"
DEP="$ML/modules/lutdev/build/lutdev.dep"
missing=0
for s in $(cat "$DEP"); do
    grep -q " $s\$" "$SYM" || { echo "MISSING on 5D2: $s"; missing=1; }
done
[ $missing -eq 0 ] || { echo "lutdev.mo imports symbols the 5D2 build does not export"; exit 1; }
echo "all $(wc -l < "$DEP") imported symbols are exported by 5D2.212"

rm -rf "$OUT"
mkdir -p "$OUT/ML/modules" "$OUT/ML/SETTINGS" "$OUT/ML/LUTS"
cp "$ML/modules/lutdev/build/lutdev.mo" "$OUT/ML/modules/"
: > "$OUT/ML/SETTINGS/lutdev.en"     # tells Magic Lantern to load the module
bad=$(cd "$OUT" && find . -type f | sed 's|.*/||' | awk -F. '{ if (length($1) > 8 || NF > 2 || (NF == 2 && length($2) > 3)) print }')
[ -z "$bad" ] || { echo "not 8.3: $bad"; exit 1; }
ls -l "$OUT/ML/modules/lutdev.mo"
