#!/bin/sh
# Compares the renderers' pictures with the OpenGL renderer's over the core's
# video options, on a synthetic machine (make_rom.py):
#
#    Tools/rhitest/run.sh <core> [api]...
#
# The apis are rhitest's: gl (ARB2), vulkan, and on Windows d3d9 d3d11 d3d12. Without any, those of the
# platform are run. metal is run when it is named, with the core that
# Tools/rhitest/metal/build.sh makes: Metal is a stand-in then (metal/mtlsim.h) that
# runs the shipped AIR and holds the renderer to Metal's rules. WORK keeps the pictures
# in a directory of yours. A frame differs where a channel is off by more than
# two; rounding on polygon edges and in the noise the textures are made of gives a
# few such pixels in each picture, up to LIMIT percent of it.
#
# d3d9 is run three times: as the device is, and as devices of shader model 2 with
# 512 and with 64 instructions to a pixel (host_d3d9.c). The last one filters by
# the sampler and may differ in LITE_LIMIT percent of the noise. It also has the
# textures wrong that go past the end of a page in its right half, and those in the
# left half may differ as the others do, LITE_BELOW_LIMIT. After a reset, which uploads all of
# the texture memory, the others have noise there: LITE_RESET_LIMIT.
#
# WINE names a command that runs Windows programs: <core> is a DLL then, and gl
# d3d9 are run off Windows. CC is the MinGW compiler of rhitest.exe.
#
# RHITEST_VALIDATION=1 runs Vulkan and Direct3D with their validation layers.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
CORE=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
shift
FRAMES=${FRAMES:-26}
LIMIT=${LIMIT:-0.08}
LITE_LIMIT=${LITE_LIMIT:-10}
LITE_RESET_LIMIT=${LITE_RESET_LIMIT:-35}
LITE_BELOW_LIMIT=${LITE_BELOW_LIMIT:-14}
[ -z "${WINE:-}" ] || CORE=Z:$CORE
case "${WINE:+MINGW}$(uname -s)" in
   MINGW*|MSYS*) HOST=$HERE/rhitest.exe; ALL="gl vulkan d3d9 d3d11 d3d12" ;;
   *)            HOST=$HERE/rhitest;     ALL="gl vulkan" ;;
esac
if [ -n "${WINE:-}" ]; then
   ALL="gl d3d9"
fi
[ $# -gt 0 ] || set -- $ALL
case " $* " in
   *" metal "*) make -s -C "$HERE" METAL=1 || exit 2 ;;
   *)           make -s -C "$HERE" ${WINE:+WINDOWS=1 CC="${CC:-x86_64-w64-mingw32-gcc}"} || exit 2 ;;
esac
if [ -z "${WORK:-}" ]; then
   WORK=$(mktemp -d)
   trap 'rm -rf "$WORK"' EXIT
fi
mkdir -p "$WORK"
python3 "$HERE/make_rom.py" "$WORK" || exit 2
cd "$WORK" || exit 2

failed=0
# Mesa's rasterizers raise to a power by an approximation that is several steps
# off in dark tones, which the CRT colour modes with a gamma or a wide gamut
# show. Vulkan on Mesa is off the same way as the reference; the stand-in for
# Metal uses the C library's pow(), which agrees with the exact conversion to a
# step, and so differs from the reference in those pixels.
METAL_CRT_LIMIT=${METAL_CRT_LIMIT:-0.5}
QUAD_LIMIT=${QUAD_LIMIT:-0.25}
# unquoted: WINE may have arguments, and is nothing on Windows and Linux
host() {
   ${WINE:-} "$HOST" "$@"
}
lane() { # lane <limit> <options>...
   limit=$1
   shift
   # not all have anti-aliased edges and quads; the first of an option counts
   set -- "$@" edge_antialiasing=disabled quad_rendering=disabled
   host "$CORE" glcore "$FRAMES" reference.ppm "$@" > reference.log 2>&1 || { cat reference.log; failed=1; return; }
   for api in $APIS; do
      own=$limit
      case "$api $*" in
         metal*crt_colors=[125]*) own=$METAL_CRT_LIMIT ;;
         # the sampler averages the supersampled picture to 1 / 255, which the
         # curve of a CRT makes more of in dark tones
         d3d9*)
            case "${RHITEST_D3D9_SM2:-} $*" in
               "2x "*crt_colors*) own=$METAL_CRT_LIMIT ;;
               "2 "*)
                  own=$LITE_LIMIT
                  [ -z "${RHITEST_RESETS:-}" ] || own=$LITE_RESET_LIMIT ;;
            esac ;;
      esac
      printf '%-8s %-56s ' "$api" "$*"
      if host "$CORE" "$api" "$FRAMES" "$api.ppm" "$@" > "$api.log" 2>&1; then
         python3 "$HERE/compare.py" reference.ppm "$api.ppm" 2 "$own" || failed=1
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
# anti-aliased edges and true quads, where there are any: the triangles those are
# made of differ. Some polygons are cut by the near plane.
QUADS=
EDGES=
for api in $APIS; do
   case $api in vulkan|d3d11|d3d12) QUADS="$QUADS $api" ;; esac
   case "$api ${RHITEST_D3D9_SM2:-}" in "gl "*|"d3d9 2"*) ;; *) EDGES="$EDGES $api" ;; esac
done
if [ -n "$EDGES" ]; then
   APIS=$EDGES
   lane "$LIMIT" edge_antialiasing=enabled
   lane "$LIMIT" edge_antialiasing=enabled supersampling=2
   APIS=$*
fi
if [ -n "$QUADS" ]; then
   APIS=$QUADS
   lane "$QUAD_LIMIT" quad_rendering=enabled
   lane "$QUAD_LIMIT" quad_rendering=enabled edge_antialiasing=enabled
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
case " $APIS " in
   *" d3d9 "*)
      APIS=d3d9
      for model in 2x 2; do
         echo "Direct3D 9, shader model $model:"
         RHITEST_D3D9_SM2=$model
         export RHITEST_D3D9_SM2
         lane "$LIMIT"
         lane "$LIMIT" upscale_mode=3 resolution=2x
         lane "$LIMIT" upscale_mode=1 crosshairs=3 wide_screen=enabled
         lane "$LIMIT" supersampling=3 crt_colors=1
         lane "$LIMIT" supersampling=4
         # past the 2048 of the smaller one
         [ $model = 2 ] || lane "$LIMIT" supersampling=7 crt_colors=1
         lane "$LIMIT" supersampling=2 crt_colors=2
         RHITEST_RESETS=2
         export RHITEST_RESETS
         lane "$LIMIT" crosshairs=3
         if [ $model = 2 ]; then
            echo "textures that go past the end of a page, in its left half:"
            python3 "$HERE/make_rom.py" "$WORK" below || exit 2
            LITE_RESET_LIMIT=$LITE_BELOW_LIMIT
            lane "$LIMIT"
            python3 "$HERE/make_rom.py" "$WORK" || exit 2
         fi
         unset RHITEST_RESETS
      done
      unset RHITEST_D3D9_SM2
      APIS=$*
      ;;
esac
case " $APIS " in
   *" metal "*)
      # The GPU behind by so many command buffers: the frames the renderer
      # records with are still in use, it must not wait for them, and what it
      # does draw has to be what the reference draws in the same frame.
      APIS=metal
      RHITEST_FRAMES=$WORK/frames.txt
      export RHITEST_FRAMES
      for lag in 2 5; do
         echo "Metal, the GPU $lag command buffers behind:"
         RHITEST_METAL_LAG=$lag
         export RHITEST_METAL_LAG
         lane "$LIMIT" supersampling=2
         lane "$LIMIT" crosshairs=3
      done
      unset RHITEST_METAL_LAG
      # No frame can be drawn for a while, and the game goes on uploading textures
      # and models. A frame drawn after one that was not is not what the reference
      # has, with any renderer: the host leaves those out, and the rest must match.
      echo "Metal, no command buffer completing during frames 8 to 12, then 3 to 6:"
      RHITEST_METAL_BUSY=8-12
      export RHITEST_METAL_BUSY
      lane "$LIMIT" supersampling=2
      RHITEST_METAL_BUSY=3-6
      lane "$LIMIT" crosshairs=3 wide_screen=enabled
      unset RHITEST_METAL_BUSY RHITEST_FRAMES
      # So far behind that every other frame is not drawn. Nothing to compare
      # with: the run is held to Metal's rules, and must not wait.
      echo "Metal, the GPU 12 command buffers behind:"
      printf '%-8s %-56s ' metal "supersampling=2 crosshairs=3"
      if RHITEST_METAL_LAG=12 host "$CORE" metal "$FRAMES" - supersampling=2 crosshairs=3 > metal.log 2>&1; then
         tail -n 2 metal.log | tr '\n' ' '
         echo
      else
         echo FAILED
         cat metal.log
         failed=1
      fi
      APIS=$*
      ;;
esac
# the context goes away and comes back
RHITEST_RESETS=2
export RHITEST_RESETS
lane "$LIMIT" crosshairs=3
exit $failed
