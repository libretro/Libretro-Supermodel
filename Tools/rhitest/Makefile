# rhitest: see run.sh. Builds natively, or for Windows with
#   make CC=x86_64-w64-mingw32-gcc WINDOWS=1
# METAL=1 adds Metal off a Mac: the stand-in under metal/, with the shaders of
# Src/Graphics/RHI/shaders/air.h as this machine's code (x86-64; python3, and
# llvm-dis and clang of LLVM 18 or so: LLVM_DIS and CLANG name them). On a Mac it
# is Apple's Metal and nothing else.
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
else ifeq ($(shell uname -s),Darwin)
SOURCES := host.c host_metal.c
CFLAGS  += -DHOST_METAL -DHOST_ONLY_METAL
TARGET  := rhitest
LIBS    := -framework Metal -framework Foundation -lobjc
else
TARGET  := rhitest
LIBS    := -ldl -lEGL -lGL
endif

ifeq ($(METAL),1)
CLANG   ?= clang
NATIVE  := metal/native
AIR     := $(ROOT)/Src/Graphics/RHI/shaders/air.h
SOURCES += host_metal.c metal/mtlsim.c
CFLAGS  += -DHOST_METAL -DMTLSIM -isystem metal
# the core takes the Objective-C runtime from here
LIBS    += -rdynamic $(NATIVE)/air_native.c $(NATIVE)/*.o -lm
NATIVE_STAMP := $(NATIVE)/air_native.c

$(NATIVE_STAMP): metal/air_native.py $(AIR)
	rm -rf $(NATIVE)
	mkdir -p $(NATIVE)
	python3 metal/air_native.py $(NATIVE) $(AIR)
	for ll in $(NATIVE)/*.ll; do $(CLANG) -O2 -w -c -x ir $$ll -o $${ll%.ll}.o || exit 1; done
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

.DEFAULT_GOAL := $(TARGET)

$(TARGET): $(SOURCES) host.h $(NATIVE_STAMP) $(wildcard metal/mtlsim.h)
	$(CC) $(CFLAGS) $(SOURCES) -o $@ $(LDFLAGS) $(LIBS)

clean:
	rm -f rhitest rhitest.exe
	rm -rf metal/native

.PHONY: clean
