#!/bin/sh
# Writes the bytecode headers of Src/Graphics/RHI/shaders from the GLSL in
# shaders/glsl: SPIR-V for Vulkan, DXBC for Direct3D 11, DXIL for Direct3D 12.
# rslc of RetroArch's libretro-common does all three:
#
#    RSLC_DIR=<RetroArch>/libretro-common sh Tools/shaders/regen.sh [check]
#
# With check nothing is written: it fails when a header is not what the GLSL
# makes. Where spirv-val is installed the SPIR-V is validated.
set -eu
cd "$(dirname "$0")/../.."
: "${RSLC_DIR:?set RSLC_DIR to the libretro-common of a RetroArch checkout}"
OUT=Src/Graphics/RHI/shaders
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
${CC:-cc} -O1 -w -DRSLC_EXTENDED -I"$RSLC_DIR/include" -I"$RSLC_DIR/gfx/shaders" -o "$TMP/rslc_gen" \
   Tools/shaders/rslc_gen.c "$RSLC_DIR"/gfx/shaders/rslc_*.c -lm

SOURCES=$(ls $OUT/glsl/*.vert $OUT/glsl/*.frag)
for format in spirv dxbc dxil; do
   "$TMP/rslc_gen" $format "$TMP/$format.h" $SOURCES
   if [ "${1:-}" = check ]; then
      cmp "$TMP/$format.h" "$OUT/$format.h"
   else
      cp "$TMP/$format.h" "$OUT/$format.h"
   fi
done
if command -v spirv-val > /dev/null 2>&1; then
   cat > "$TMP/dump.c" <<'END'
#include <stdint.h>
#include <stdio.h>
#include "spirv.h"
#define DUMP(name) { FILE *f = fopen(#name ".spv", "wb"); fwrite(name, 1, sizeof(name), f); fclose(f); }
int main(void)
{
END
   sed -n 's/^static const uint32_t \([a-z0-9_]*\).*/   DUMP(\1)/p' "$TMP/spirv.h" >> "$TMP/dump.c"
   echo '   return 0; }' >> "$TMP/dump.c"
   (cd "$TMP" && ${CC:-cc} -w -o dump dump.c && ./dump
    for f in *.spv; do spirv-val --target-env vulkan1.0 "$f" || { echo "$f"; exit 1; }; done)
fi
