#!/bin/sh
# The Metal renderer on the stand-in for Metal, with the core, the test
# frontend and the stand-in itself under ASan and UBSan:
#
#    sh Tools/rhitest/metal/sanitize.sh <build directory> <work directory>
#
# Nothing is compared here (run.sh does that): the runs fail on what the
# sanitizers find, on what the stand-in holds against the renderer, and on an
# error of the core's.
set -eu
[ $# -eq 2 ] || { sed -n '2,10p' "$0"; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1" "$2"
out=$(cd "$1" && pwd)
work=$(cd "$2" && pwd)
FRAMES=${FRAMES:-26}
SANITIZE=address,undefined sh "$here/build.sh" "$out"
# (from the environment, for the Makefile to add its own to)
CFLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" make -s -C "$here/.." METAL=1 TARGET=rhitest_san
python3 "$here/../make_rom.py" "$work"
cd "$work"
# (the stand-in keeps the memory of dead objects, to tell a message to one)
ASAN_OPTIONS=detect_leaks=0
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
export ASAN_OPTIONS UBSAN_OPTIONS
failed=0
run() {
   printf 'sanitized %-66s ' "$*"
   if "$here/../rhitest_san" "$out/supermodel_metal.so" metal "$FRAMES" - "$@" > sanitized.log 2>&1; then
      tail -n 1 sanitized.log
   else
      echo FAILED
      cat sanitized.log
      failed=1
   fi
}
run
run supersampling=2 crosshairs=3 timing_overlay=enabled
run wide_screen=enabled upscale_mode=3 resolution=2x crt_colors=2
RHITEST_RESETS=2
export RHITEST_RESETS
run crosshairs=3
unset RHITEST_RESETS
RHITEST_METAL_LAG=12
export RHITEST_METAL_LAG
run supersampling=2 crosshairs=3
exit $failed
