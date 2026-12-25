#!/bin/sh
# The core with its Metal renderer, for this machine and the stand-in for Metal
# here (mtlsim.h):
#
#    sh Tools/rhitest/metal/build.sh <directory>
#
# leaves <directory>/supermodel_metal.so, for Tools/rhitest/run.sh <core> metal.
# It is built with Metal and with no other renderer beside OpenGL's, out of the
# tree, whose objects are another build's. SANITIZE=address,undefined builds it
# with those. x86-64 only.
set -e
[ $# -eq 1 ] || { sed -n '2,10p' "$0"; exit 2; }
mkdir -p "$1"
out=$(cd "$1" && pwd)
cd "$(dirname "$0")/../../.."
src=$out/src
rm -rf "$src"
mkdir -p "$src"
cp -R Makefile link.T Config Src deps "$src"/
mkdir -p "$src/Tools/rhitest"
cp -R Tools/rhitest/metal "$src/Tools/rhitest/"
find "$src" \( -name '*.o' -o -name '*.d' \) -delete
SAN=${SANITIZE:+-fsanitize=$SANITIZE -fno-omit-frame-pointer -g}
make -C "$src" -j"${JOBS:-2}" platform=unix HAVE_METAL=1 HAVE_VULKAN=0 HAVE_ARB2=0 \
   METAL_HEADERS=Tools/rhitest/metal CC="${CC:-cc} $SAN" > "$out/build.log" 2>&1 \
   || { tail -20 "$out/build.log"; exit 1; }
mv "$src/supermodel_libretro.so" "$out/supermodel_metal.so"
rm -rf "$src"
