# Tests of parts of the core. Run by hand: make check [SANITIZER=thread]
ROOT        := ../../../..
COMMON      := $(ROOT)/Src/OSD/libretro/libretro-common
CC          ?= gcc
CFLAGS      += -std=gnu89 -O2 -g -Wall -Wextra -Wno-long-long -DRETRO_EVENTCOUNT_FIXED_SPIN=0 -I$(COMMON)/include -I.. -I$(ROOT)/Src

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

all: board_thread_test$(EXE) blockfile_test$(EXE) net_board_test$(EXE) scsp_test$(EXE)

board_thread_test$(EXE): $(SOURCES) ../board_thread.h
	$(CC) $(CFLAGS) $(SOURCES) $(LDFLAGS) $(LIBS) -o $@

blockfile_test$(EXE): blockfile_test.c $(ROOT)/Src/BlockFile.c $(ROOT)/Src/BlockFile.h
	$(CC) $(CFLAGS) blockfile_test.c $(ROOT)/Src/BlockFile.c $(LDFLAGS) $(LIBS) -o $@

net_board_test$(EXE): net_board_test.c $(ROOT)/Src/Network/net_board.c $(ROOT)/Src/Network/net_board.h $(ROOT)/Src/BlockFile.c
	$(CC) $(CFLAGS) net_board_test.c $(ROOT)/Src/Network/net_board.c $(ROOT)/Src/BlockFile.c $(LDFLAGS) $(LIBS) -o $@

scsp_test$(EXE): scsp_test.c $(ROOT)/Src/Sound/SCSP.c $(ROOT)/Src/Sound/SCSP.h $(ROOT)/Src/BlockFile.c
	$(CC) $(CFLAGS) scsp_test.c $(ROOT)/Src/Sound/SCSP.c $(ROOT)/Src/BlockFile.c $(LDFLAGS) $(LIBS) -lm -o $@

check: all
	./board_thread_test$(EXE)
	./blockfile_test$(EXE)
	./net_board_test$(EXE)
	./scsp_test$(EXE)

clean:
	rm -f board_thread_test board_thread_test.exe blockfile_test blockfile_test.exe net_board_test net_board_test.exe scsp_test scsp_test.exe

.PHONY: all check clean
