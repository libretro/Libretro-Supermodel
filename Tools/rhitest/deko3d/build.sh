#!/bin/sh
# build.sh OUT: what rhitest's deko3d frontend needs that is not in this tree:
#
#   libdeko3d_host.a   devkitPro's deko3d with its checks on, for this machine,
#                      over the stand-in for libnx in libnx/
#   glsl/*.glsl        the text the renderer's DKSH was made of
#   dksh_names.h       which bytecode is which text
#
#   DEKO3D=<deko3d's sources> DEKOTOOLS=<where dekodef and dekomme are>
#   RSLC_DIR=<RetroArch>/libretro-common sh build.sh OUT
#
# With SWITCH2=1 the names are of the Switch 2's bytecode: the core is then built
# with -DRHI_DRAKO3D.
#
# deko3d and dekotools (built with meson) are at github.com/devkitPro.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
SHADERS=$HERE/../../../Src/Graphics/RHI/shaders
: "${DEKO3D:?set DEKO3D to the sources of deko3d}" "${DEKOTOOLS:?set DEKOTOOLS to the directory of dekodef and dekomme}"
: "${RSLC_DIR:?set RSLC_DIR to the libretro-common of a RetroArch checkout}"
OUT=${1:?usage: build.sh OUT}
SRC=$DEKO3D/source
mkdir -p "$OUT/obj" "$OUT/glsl"
for d in "$SRC"/maxwell/*.def; do
   n=$(basename "$d" .def)
   case $n in
      *_3d) "$DEKOTOOLS/dekodef" -h "$OUT/obj/$n.h" -m "$OUT/obj/$n.mme" "$d" ;;
      *)    "$DEKOTOOLS/dekodef" -h "$OUT/obj/$n.h" "$d" ;;
   esac
done
"$DEKOTOOLS/dekomme" -o "$OUT/obj/mme_macros.h" "$OUT/obj/engine_3d.mme" "$SRC"/maxwell/*.mme
# the functions dk_gl.c stands in front of are there as real_*
sed -n 's/^.*real_\(dk[A-Za-z]*\)(.*;.*REAL.*$/\1 real_\1/p' "$HERE/dk_gl.c" > "$OUT/obj/names"
rm -f "$OUT"/obj/*.o "$OUT/libdeko3d_host.a"
for f in "$SRC"/*.cpp "$SRC"/maxwell/*.cpp; do
   n=$(basename "$f" .cpp)
   # a window's, and what is written in the Switch's own assembly
   case $n in dk_swapchain|dk_variable) continue ;; esac
   ${CXX:-g++} -std=gnu++17 -O1 -g -w -fPIC -fno-rtti -fno-exceptions -DDEBUG -D__DK_INTERNAL__ \
      -I"$HERE/libnx" -I"$OUT/obj" -I"$SRC" -I"$SRC/maxwell" -I"$DEKO3D/include" -c "$f" -o "$OUT/obj/$n.o"
   ${OBJCOPY:-objcopy} --redefine-syms="$OUT/obj/names" "$OUT/obj/$n.o"
done
${AR:-ar} rcs "$OUT/libdeko3d_host.a" "$OUT"/obj/*.o

${CC:-cc} -O1 -w -DRSLC_EXTENDED -I"$RSLC_DIR/include" -I"$RSLC_DIR/gfx/shaders" -o "$OUT/rslc_gen" \
   "$HERE/../../shaders/rslc_gen.c" "$RSLC_DIR"/gfx/shaders/rslc_*.c -lm
{
   echo "#include \"dksh${SWITCH2:+2}.h\""
   echo 'static const struct { const char *name; const unsigned char *code; unsigned bytes; int fragment; } dksh_names[] ='
   echo '{'
} > "$OUT/dksh_names.h"
for f in "$SHADERS"/glsl/*.vert "$SHADERS"/glsl/*.frag; do
   n=$(basename "$f")
   case $n in *_log.frag) continue ;; esac      # Vulkan's
   s=$(echo "$n" | tr . _)
   "$OUT/rslc_gen" text "$OUT/obj/$n" "$f"
   # as Tools/shaders/regen.sh does for uam
   sed -e 's/set = 0, //' -e 's/push_constant/std140, binding = 1/' -e 's/gl_VertexIndex/gl_VertexID/g' \
      "$OUT/obj/$n" > "$OUT/glsl/$s.glsl"
   case $n in *.frag) fragment=1 ;; *) fragment=0 ;; esac
   echo "   { \"$s\", (const unsigned char *)dksh_$s, sizeof(dksh_$s), $fragment }," >> "$OUT/dksh_names.h"
done
{
   echo '};'
   echo '#define DKSH_NAMES ((int)(sizeof(dksh_names) / sizeof(dksh_names[0])))'
} >> "$OUT/dksh_names.h"
