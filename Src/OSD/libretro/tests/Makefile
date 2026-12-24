# Tests of the core's threading. Run by hand: make check [SANITIZER=thread]
ROOT        := ../../../..
COMMON      := $(ROOT)/Src/OSD/libretro/libretro-common
CC          ?= gcc
CFLAGS      += -std=gnu89 -O2 -g -Wall -Wextra -Wno-long-long -DRETRO_EVENTCOUNT_FIXED_SPIN=0 -I$(COMMON)/include -I..

ifneq ($(SANITIZER),)
CFLAGS      += -fsanitize=$(SANITIZER) -fno-omit-frame-pointer
LDFLAGS     += -fsanitize=$(SANITIZER)
endif
ifneq ($(OS),Windows_NT)
LIBS        += -lpthread
else
EXE         := .exe
endif

SOURCES := board_thread_test.c ../board_thread.c \
           $(COMMON)/rthreads/rthreads.c $(COMMON)/rthreads/retro_eventcount.c

all: board_thread_test$(EXE)

board_thread_test$(EXE): $(SOURCES) ../board_thread.h
	$(CC) $(CFLAGS) $(SOURCES) $(LDFLAGS) $(LIBS) -o $@

check: board_thread_test$(EXE)
	./board_thread_test$(EXE)

clean:
	rm -f board_thread_test board_thread_test.exe

.PHONY: all check clean
