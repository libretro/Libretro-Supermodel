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

$(TARGET): $(SOURCES) host.h
	$(CC) $(CFLAGS) $(SOURCES) -o $@ $(LDFLAGS) $(LIBS)

clean:
	rm -f rhitest rhitest.exe

.PHONY: clean
