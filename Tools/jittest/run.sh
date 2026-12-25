#!/bin/sh
# Holds the 64-bit ARM recompiler up to the interpreter (jittest.c), with its
# code cache as on other systems and as on the Switch 2.
#
#    CC=<compiler for 64-bit ARM> RUN=<what runs its programs> Tools/jittest/run.sh [count]
#
# On another machine they are aarch64-linux-gnu-gcc and qemu-aarch64-static.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
if [ "$(uname -m)" != aarch64 ]; then
   : "${CC:=aarch64-linux-gnu-gcc}" "${RUN:=qemu-aarch64-static}"
fi
cpu="$root/Src/CPU/PowerPC"
flags="-O2 -Wall -Wno-unknown-pragmas -static -ffunction-sections -Wl,--gc-sections -fno-strict-aliasing -DHAVE_PPC_JIT -DINLINE=inline -D__LIBRETRO__ -DSUPERMODEL_OSD_LIBRETRO"
flags="$flags -I$here/sdk -I$root/Src -I$root/Src/OSD/libretro -I$root/Src/OSD/libretro/libretro-common/include"
common="$here/jittest.c $cpu/ppc.c $cpu/Jit/JitArm64.c $cpu/Jit/JitBlocks.c $root/Src/CPU/Bus.c"
${CC:-cc} $flags -o "$work/jittest" $common -lm
${CC:-cc} $flags -D__SWITCH__ -D__SWITCH2__ -o "$work/jittest_switch2" $common "$cpu/Jit/switch_jit.c" -lm
for test in jittest jittest_switch2; do
   echo "$test"
   ${RUN:-} "$work/$test" "$@"
done
