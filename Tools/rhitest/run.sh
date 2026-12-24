#!/bin/sh
# Compares the renderers' pictures with the OpenGL renderer's over the core's
# video options, on a synthetic machine (make_rom.py):
#
#    Tools/rhitest/run.sh <core> [api]...
#
# The apis are rhitest's: gl (ARB2), vulkan, and on Windows d3d9 d3d11 d3d12. Without any, those of the
# platform are run. WORK keeps the pictures
# in a directory of yours. A frame differs where a channel is off by more than
# two; rounding on polygon edges and in the noise the textures are made of gives a
# few such pixels in each picture, up to LIMIT percent of it.
#
# RHITEST_VALIDATION=1 runs Vulkan and Direct3D with their validation layers.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
CORE=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
shift
FRAMES=${FRAMES:-26}
LIMIT=${LIMIT:-0.06}
case "$(uname -s)" in
   MINGW*|MSYS*) HOST=$HERE/rhitest.exe; ALL="gl vulkan d3d9 d3d11 d3d12" ;;
   *)            HOST=$HERE/rhitest;     ALL="gl vulkan" ;;
esac
[ $# -gt 0 ] || set -- $ALL
make -s -C "$HERE" || exit 2
if [ -z "${WORK:-}" ]; then
   WORK=$(mktemp -d)
   trap 'rm -rf "$WORK"' EXIT
fi
mkdir -p "$WORK"
python3 "$HERE/make_rom.py" "$WORK" || exit 2
cd "$WORK" || exit 2

failed=0
lane() { # lane <limit> <options>...
   limit=$1
   shift
   "$HOST" "$CORE" glcore "$FRAMES" reference.ppm "$@" > reference.log 2>&1 || { cat reference.log; failed=1; return; }
   for api in $APIS; do
      printf '%-8s %-56s ' "$api" "$*"
      if "$HOST" "$CORE" "$api" "$FRAMES" "$api.ppm" "$@" > "$api.log" 2>&1; then
         python3 "$HERE/compare.py" reference.ppm "$api.ppm" 2 "$limit" || failed=1
      else
         echo FAILED
         cat "$api.log"
         failed=1
      fi
   done
}

APIS=$*
lane "$LIMIT"
lane "$LIMIT" supersampling=2
lane "$LIMIT" supersampling=3 crt_colors=1
lane "$LIMIT" crt_colors=2
lane "$LIMIT" crt_colors=3
lane "$LIMIT" crt_colors=5
lane "$LIMIT" wide_screen=enabled
lane "$LIMIT" wide_screen=wide_background upscale_mode=3 resolution=2x
lane "$LIMIT" upscale_mode=0 resolution=2x
lane "$LIMIT" upscale_mode=1 resolution=2x
lane "$LIMIT" upscale_mode=2 resolution=3x
lane "$LIMIT" crosshairs=3
lane "$LIMIT" crosshairs=3 wide_screen=enabled supersampling=2
lane "$LIMIT" emulation_threading=single
lane "$LIMIT" frameskip=2
# the numbers it shows differ from run to run
lane 0.5 timing_overlay=enabled
# true quads, where there are any: the triangles they are made of differ, and so
# do polygons that the near plane cuts
QUADS=
for api in $APIS; do
   case $api in vulkan|d3d11|d3d12) QUADS="$QUADS $api" ;; esac
done
if [ -n "$QUADS" ]; then
   APIS=$QUADS
   lane 0.8 quad_rendering=enabled
   APIS=$*
fi
case " $APIS " in
   *" gl "*)
      # ARB2's other tiers, and what it does without the optional extensions
      APIS=gl
      for tier in 4 5; do
         echo "NV_gpu_program$tier:"
         RHITEST_GL_NV=$tier
         export RHITEST_GL_NV
         lane "$LIMIT" supersampling=2
      done
      unset RHITEST_GL_NV
      echo "without buffer storage, float depth and batched parameters:"
      RHITEST_GL_HIDE=GL_ARB_buffer_storage,GL_ARB_depth_buffer_float,GL_EXT_gpu_program_parameters
      export RHITEST_GL_HIDE
      lane "$LIMIT" supersampling=2
      unset RHITEST_GL_HIDE
      APIS=$*
      ;;
esac
# the context goes away and comes back
RHITEST_RESETS=2
export RHITEST_RESETS
lane "$LIMIT" crosshairs=3
exit $failed
