# rhitest: see run.sh. Builds natively, or for Windows with
#   make CC=x86_64-w64-mingw32-gcc WINDOWS=1
ROOT    := ../..
CC      ?= cc
# gnu89 for the comments in the vendored headers
CFLAGS  += -std=gnu89 -Wdeclaration-after-statement -Wno-long-long -Wall -Wextra -O1 -g \
           -I$(ROOT)/Src/OSD/libretro/libretro-common/include -isystem $(ROOT)/deps/vulkan/include
SOURCES := host.c host_gl.c host_vulkan.c

ifeq ($(OS),Windows_NT)
WINDOWS := 1
endif
ifeq ($(WINDOWS),1)
SOURCES += host_d3d9.c host_d3d11.c host_d3d12.c
TARGET  := rhitest.exe
LIBS    := -lopengl32 -lgdi32 -luser32 -ld3d9 -ld3d11 -ldxguid
else
TARGET  := rhitest
LIBS    := -ldl -lEGL -lGL
endif

# deko3d off the console: DEKO3D=<its sources> DEKO3D_HOST=<what deko3d/build.sh made>.
# The core takes the library from here: build it with HAVE_DEKO3D=1 and
#   CC="gcc -I<deko3d/libnx here> -I$DEKO3D/include"
ifneq ($(DEKO3D_HOST),)
SOURCES += host_deko3d.c deko3d/dk_gl.c
CFLAGS  += -DHOST_DEKO3D -DDEKO3D_GLSL='"$(DEKO3D_HOST)/glsl"' -Wno-unused-parameter \
           -Ideko3d/libnx -I$(DEKO3D)/include -I$(DEKO3D_HOST) -I$(ROOT)/Src/Graphics/RHI/shaders
LIBS    += -rdynamic -Wl,--whole-archive $(DEKO3D_HOST)/libdeko3d_host.a -Wl,--no-whole-archive -lstdc++ -lm
endif

$(TARGET): $(SOURCES) host.h
	$(CC) $(CFLAGS) $(SOURCES) -o $@ $(LDFLAGS) $(LIBS)

clean:
	rm -f rhitest rhitest.exe

.PHONY: clean
