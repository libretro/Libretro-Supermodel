# Tests of parts of the core. Run by hand: make check [SANITIZER=thread]
ROOT        := ../../../..
COMMON      := $(ROOT)/Src/OSD/libretro/libretro-common
CC          ?= gcc
CFLAGS      += -std=gnu89 -O2 -g -ffp-contract=off -Wall -Wextra -Wno-long-long -DRETRO_EVENTCOUNT_FIXED_SPIN=0 -I$(COMMON)/include -I.. -I$(ROOT)/Src

ifneq ($(SANITIZER),)
CFLAGS      += -fsanitize=$(SANITIZER) -fno-omit-frame-pointer
LDFLAGS     += -fsanitize=$(SANITIZER)
endif
ifneq ($(OS),Windows_NT)
LIBS        += -lpthread
else
EXE         := .exe
endif

BANDS_SOURCES := ../board_bands.c ../board_thread.c $(COMMON)/rthreads/rthreads.c $(COMMON)/rthreads/retro_eventcount.c
BANDS_HEADERS := ../board_bands.h ../board_thread.h

SOURCES := board_thread_test.c $(BANDS_SOURCES) \
           $(COMMON)/features/features_cpu.c $(COMMON)/compat/compat_strl.c $(COMMON)/time/rtime.c

PPC_SOURCES := ppc_jit_test.c $(ROOT)/Src/CPU/PowerPC/ppc.c $(ROOT)/Src/CPU/PowerPC/Jit/JitBlocks.c \
               $(ROOT)/Src/CPU/PowerPC/Jit/JitX86.c $(ROOT)/Src/CPU/PowerPC/Jit/JitArm32.c \
               $(ROOT)/Src/CPU/PowerPC/Jit/JitArm64.c $(COMMON)/features/features_cpu.c \
               $(COMMON)/compat/compat_strl.c $(COMMON)/time/rtime.c $(ROOT)/Src/CPU/Bus.c $(ROOT)/Src/BlockFile.c
PPC_HEADERS := $(ROOT)/Src/CPU/PowerPC/ppc.h $(ROOT)/Src/CPU/PowerPC/ppc_regs.h $(ROOT)/Src/CPU/PowerPC/Jit/Jit.h \
               $(ROOT)/Src/CPU/PowerPC/Jit/JitBlocks.h

all: board_thread_test$(EXE) blockfile_test$(EXE) net_board_test$(EXE) scsp_test$(EXE) dsb_test$(EXE) ppc_jit_test$(EXE) real3d_test$(EXE) new3d_test$(EXE) inputs_test$(EXE) game_loader_test$(EXE) options_test$(EXE) tilegen_test$(EXE) sound_board_test$(EXE) devices_test$(EXE) state_test$(EXE) model2_cpu_test$(EXE) model2_video_test$(EXE) model2_comm_test$(EXE) model1_link_test$(EXE) system32_link_test$(EXE) namco22_link_test$(EXE) sound_chips_test$(EXE) model1_test$(EXE) namco21_test$(EXE) namco22_test$(EXE) namco23_test$(EXE) system32_test$(EXE) m68k_test$(EXE)

board_thread_test$(EXE): $(SOURCES) $(BANDS_HEADERS)
	$(CC) $(CFLAGS) $(SOURCES) $(LDFLAGS) $(LIBS) -o $@

blockfile_test$(EXE): blockfile_test.c $(ROOT)/Src/BlockFile.c $(ROOT)/Src/BlockFile.h
	$(CC) $(CFLAGS) blockfile_test.c $(ROOT)/Src/BlockFile.c $(LDFLAGS) $(LIBS) -o $@

net_board_test$(EXE): net_board_test.c $(ROOT)/Src/Network/net_board.c $(ROOT)/Src/Network/net_board.h $(ROOT)/Src/BlockFile.c
	$(CC) $(CFLAGS) net_board_test.c $(ROOT)/Src/Network/net_board.c $(ROOT)/Src/BlockFile.c $(LDFLAGS) $(LIBS) -o $@

SCSP_SOURCES := $(ROOT)/Src/Sound/SCSP.c $(ROOT)/Src/Sound/SCSPKernels.c $(COMMON)/features/features_cpu.c \
                $(COMMON)/compat/compat_strl.c $(COMMON)/time/rtime.c

scsp_test$(EXE): scsp_test.c $(SCSP_SOURCES) $(ROOT)/Src/Sound/SCSP.h $(ROOT)/Src/Sound/SCSPKernels.h $(ROOT)/Src/Sound/SCSPVector.h $(ROOT)/Src/BlockFile.c
	$(CC) $(CFLAGS) scsp_test.c $(SCSP_SOURCES) $(ROOT)/Src/BlockFile.c $(LDFLAGS) $(LIBS) -lm -o $@

DSB_SOURCES := dsb_test.c $(ROOT)/Src/Model3/DSB.c $(ROOT)/Src/Sound/Resampler.c $(ROOT)/Src/Sound/MPEG/MpegAudio.c $(ROOT)/Src/CPU/Z80/Z80.c \
               $(ROOT)/Src/CPU/Bus.c $(ROOT)/Src/BlockFile.c $(COMMON)/formats/mp3/rmp3.c

# The test includes DSB.c
dsb_test$(EXE): $(DSB_SOURCES) $(ROOT)/Src/Model3/DSB.h $(ROOT)/Src/Sound/MPEG/MpegAudio.h
	$(CC) $(CFLAGS) $(filter-out %/DSB.c,$(DSB_SOURCES)) $(LDFLAGS) $(LIBS) -lm -o $@

MUSASHI     := $(ROOT)/Src/CPU/68K/Musashi
MUSASHI_OPS := $(addprefix $(MUSASHI)/generated/,m68kops.c m68kopac.c m68kopdm.c m68kopnz.c)
SOUND_SOURCES := sound_board_test.c $(ROOT)/Src/Model3/SoundBoard.c $(SCSP_SOURCES) $(ROOT)/Src/CPU/68K/68K.c $(ROOT)/Src/CPU/68K/68KLoops.c \
                 $(MUSASHI)/m68kcpu.c $(MUSASHI_OPS) $(filter-out dsb_test.c,$(DSB_SOURCES))

sound_board_test$(EXE): $(SOUND_SOURCES) $(ROOT)/Src/Model3/SoundBoard.h $(ROOT)/Src/Sound/SCSP.h
	$(CC) $(CFLAGS) -std=gnu99 -w -I$(MUSASHI) -I$(MUSASHI)/generated $(SOUND_SOURCES) $(LDFLAGS) $(LIBS) -lm -o $@

M68K_SOURCES := m68k_test.c $(ROOT)/Src/CPU/68K/68K.c $(ROOT)/Src/CPU/68K/68KLoops.c $(MUSASHI)/m68kcpu.c $(MUSASHI_OPS) \
                $(ROOT)/Src/CPU/Bus.c $(ROOT)/Src/BlockFile.c

m68k_test$(EXE): $(M68K_SOURCES) $(ROOT)/Src/CPU/68K/68K.h $(ROOT)/Src/CPU/68K/68KLoops.h $(ROOT)/Src/CPU/Bus.h
	$(CC) $(CFLAGS) -std=gnu99 -w -I$(MUSASHI) -I$(MUSASHI)/generated $(M68K_SOURCES) $(LDFLAGS) $(LIBS) -lm -o $@

# JIT_ABI=win64 has the x86-64 recompiler use the Windows calling convention elsewhere
# For the ones of other processors, with qemu:
#   make ppc_jit_test CC="aarch64-linux-gnu-gcc -static -DHAVE_PPC_JIT" && qemu-aarch64 ppc_jit_test 1
#   make namco23_test CC="aarch64-linux-gnu-gcc -static -DHAVE_PPC_JIT" && qemu-aarch64 namco23_test, and so for namco21_test
#   make namco23_test CC="arm-linux-gnueabihf-gcc -static -marm" && qemu-arm namco23_test
#   make ppc_jit_test CC="arm-linux-gnueabihf-gcc -static -marm" && qemu-arm ppc_jit_test 1
ppc_jit_test$(EXE): $(PPC_SOURCES) $(PPC_HEADERS)
	$(CC) $(CFLAGS) $(if $(filter win64,$(JIT_ABI)),-DJIT_TEST_WIN64_ABI) $(PPC_SOURCES) $(LDFLAGS) $(LIBS) -lm -o $@

REAL3D_SOURCES := real3d_test.c $(ROOT)/Src/Model3/Real3D.c $(ROOT)/Src/Model3/IRQ.c $(ROOT)/Src/CPU/Bus.c $(ROOT)/Src/BlockFile.c

real3d_test$(EXE): $(REAL3D_SOURCES) $(ROOT)/Src/Model3/Real3D.h
	$(CC) $(CFLAGS) $(REAL3D_SOURCES) $(LDFLAGS) $(LIBS) -o $@

NEW3D_SOURCES := new3d_test.c $(ROOT)/Src/Graphics/New3D/New3D.c $(ROOT)/Src/Graphics/Mat4.c

new3d_test$(EXE): $(NEW3D_SOURCES) $(ROOT)/Src/Graphics/New3D/New3D.h $(ROOT)/Src/Graphics/New3D/New3DGL.h
	$(CC) $(CFLAGS) $(NEW3D_SOURCES) $(LDFLAGS) $(LIBS) -lm -o $@

TILEGEN_SOURCES := tilegen_test.c $(ROOT)/Src/Model3/TileGen.c $(ROOT)/Src/Model3/IRQ.c $(ROOT)/Src/BlockFile.c

tilegen_test$(EXE): $(TILEGEN_SOURCES) $(ROOT)/Src/Model3/TileGen.h
	$(CC) $(CFLAGS) $(TILEGEN_SOURCES) $(LDFLAGS) $(LIBS) -o $@

DEVICES_SOURCES := devices_test.c $(ROOT)/Src/Model2/Decompressor.c $(ROOT)/Src/Model2/Model2Drive.c $(ROOT)/Src/Model3/53C810.c $(ROOT)/Src/Model3/Crypto.c $(ROOT)/Src/Model3/IRQ.c \
                   $(ROOT)/Src/Model3/DriveBoard/DriveBoard.c $(ROOT)/Src/Model3/DriveBoard/Z80CTC.c \
                   $(ROOT)/Src/CPU/Z80/Z80.c $(ROOT)/Src/CPU/Bus.c $(ROOT)/Src/BlockFile.c \
                   $(COMMON)/encodings/encoding_crc32.c $(COMMON)/features/features_cpu.c $(COMMON)/compat/compat_strl.c \
                   $(COMMON)/time/rtime.c

devices_test$(EXE): $(DEVICES_SOURCES) $(ROOT)/Src/Model3/DriveBoard/DriveBoard.h $(ROOT)/Src/Model2/Model2Drive.h
	$(CC) $(CFLAGS) $(DEVICES_SOURCES) $(LDFLAGS) $(LIBS) -o $@

STATE_SOURCES := state_test.c ../libretroState.c $(ROOT)/Src/BlockFile.c $(COMMON)/encodings/encoding_crc32.c \
                 $(COMMON)/features/features_cpu.c $(COMMON)/compat/compat_strl.c $(COMMON)/time/rtime.c

state_test$(EXE): $(STATE_SOURCES) ../libretroState.h ../libretroSession.h
	$(CC) $(CFLAGS) $(STATE_SOURCES) $(LDFLAGS) $(LIBS) -o $@

MODEL2_CPU_SOURCES := model2_cpu_test.c $(ROOT)/Src/CPU/I960/I960.c $(ROOT)/Src/CPU/MB86233/MB86233.c \
                      $(ROOT)/Src/CPU/MB86235/MB86235.c $(ROOT)/Src/CPU/SHARC/SHARC.c $(ROOT)/Src/CPU/Bus.c $(ROOT)/Src/BlockFile.c

model2_cpu_test$(EXE): $(MODEL2_CPU_SOURCES) $(ROOT)/Src/CPU/I960/I960.h $(ROOT)/Src/CPU/MB86233/MB86233.h \
                       $(ROOT)/Src/CPU/MB86235/MB86235.h $(ROOT)/Src/CPU/SHARC/SHARC.h
	$(CC) $(CFLAGS) $(MODEL2_CPU_SOURCES) $(LDFLAGS) $(LIBS) -lm -o $@

MODEL2_VIDEO_SOURCES := model2_video_test.c $(ROOT)/Src/Model2/Model2Video.c $(ROOT)/Src/Model2/Model2Quad.c \
                        $(ROOT)/Src/Model2/Model2Tilemap.c $(ROOT)/Src/BlockFile.c \
                        $(COMMON)/features/features_cpu.c $(COMMON)/compat/compat_strl.c $(COMMON)/time/rtime.c

model2_video_test$(EXE): $(MODEL2_VIDEO_SOURCES) $(ROOT)/Src/Model2/Model2Video.h $(ROOT)/Src/Model2/Model2Quad.h $(ROOT)/Src/Model2/Model2Tilemap.h $(ROOT)/Src/Model2/Model2Span.h
	$(CC) $(CFLAGS) $(MODEL2_VIDEO_SOURCES) $(LDFLAGS) $(LIBS) -lm -o $@

MODEL2_COMM_SOURCES := model2_comm_test.c $(ROOT)/Src/Model2/Model2Comm.c $(ROOT)/Src/BlockFile.c

model2_comm_test$(EXE): $(MODEL2_COMM_SOURCES) $(ROOT)/Src/Model2/Model2Comm.h $(ROOT)/Src/Network/net_port.h
	$(CC) $(CFLAGS) $(MODEL2_COMM_SOURCES) $(LDFLAGS) $(LIBS) -o $@

MODEL1_LINK_SOURCES := model1_link_test.c $(ROOT)/Src/Model1/Model1Comm.c $(ROOT)/Src/Network/net_ring.c $(ROOT)/Src/BlockFile.c

model1_link_test$(EXE): $(MODEL1_LINK_SOURCES) fake_network.h $(ROOT)/Src/Model1/Model1Comm.h $(ROOT)/Src/Network/net_ring.h
	$(CC) $(CFLAGS) $(MODEL1_LINK_SOURCES) $(LDFLAGS) $(LIBS) -o $@

SYSTEM32_LINK_SOURCES := system32_link_test.c $(ROOT)/Src/System32/System32Comm.c $(ROOT)/Src/Network/net_ring.c $(ROOT)/Src/BlockFile.c

system32_link_test$(EXE): $(SYSTEM32_LINK_SOURCES) fake_network.h $(ROOT)/Src/System32/System32Comm.h $(ROOT)/Src/Network/net_ring.h
	$(CC) $(CFLAGS) $(SYSTEM32_LINK_SOURCES) $(LDFLAGS) $(LIBS) -o $@

NAMCO22_LINK_SOURCES := namco22_link_test.c $(ROOT)/Src/Namco22/Namco22Link.c $(ROOT)/Src/Network/net_ring.c $(ROOT)/Src/BlockFile.c

namco22_link_test$(EXE): $(NAMCO22_LINK_SOURCES) fake_network.h $(ROOT)/Src/Namco22/Namco22Link.h $(ROOT)/Src/Network/net_ring.h
	$(CC) $(CFLAGS) $(NAMCO22_LINK_SOURCES) $(LDFLAGS) $(LIBS) -o $@

# The test includes Model1.c
MODEL1_SOURCES := model1_test.c no_network.c $(ROOT)/Src/Network/net_ring.c $(ROOT)/Src/Model1/Model1Comm.c $(ROOT)/Src/Model1/Model1Geometry.c $(ROOT)/Src/CPU/V60/V60.c \
                  $(ROOT)/Src/CPU/MB86233/MB86233.c $(ROOT)/Src/Model2/Model1SoundBoard.c $(ROOT)/Src/Model2/Model2Layers.c \
                  $(ROOT)/Src/Model2/Model2Tilemap.c $(ROOT)/Src/Model2/UART.c $(ROOT)/Src/Sound/MultiPCM.c $(ROOT)/Src/Sound/YM3438.c $(ROOT)/Src/Sound/YMOperator.c \
                  $(ROOT)/Src/Util/Config.c $(ROOT)/Src/OSD/Logger.c $(COMMON)/string/rstrtod.c $(ROOT)/Src/CPU/68K/68K.c $(ROOT)/Src/CPU/68K/68KLoops.c \
                  $(MUSASHI)/m68kcpu.c $(MUSASHI_OPS) $(filter-out dsb_test.c,$(DSB_SOURCES)) \
                  $(COMMON)/features/features_cpu.c $(COMMON)/compat/compat_strl.c $(COMMON)/time/rtime.c

model1_test$(EXE): $(MODEL1_SOURCES) $(ROOT)/Src/Model1/Model1.c $(ROOT)/Src/Model1/Model1.h $(ROOT)/Src/Model1/Model1Geometry.h $(ROOT)/Src/Model1/Model1Comm.h
	$(CC) $(CFLAGS) -std=gnu99 -w -I$(MUSASHI) -I$(MUSASHI)/generated $(MODEL1_SOURCES) $(LDFLAGS) $(LIBS) -lm -o $@

# The test includes Namco21.c
NAMCO21_SOURCES := namco21_test.c no_network.c $(ROOT)/Src/Network/net_ring.c $(ROOT)/Src/Namco21/Namco21Video.c $(ROOT)/Src/Namco22/Namco22Link.c $(ROOT)/Src/CPU/M740/M740.c \
                   $(ROOT)/Src/CPU/HD63705/HD63705.c \
                   $(ROOT)/Src/CPU/M6809/M6809.c $(wildcard $(ROOT)/Src/CPU/TMS32025/*.c) $(wildcard $(ROOT)/Src/CPU/Jit/*.c) $(ROOT)/Src/Sound/C140.c $(ROOT)/Src/Sound/YM2151.c \
                   $(ROOT)/Src/Sound/YMOperator.c $(ROOT)/Src/Sound/Resampler.c \
                   $(ROOT)/Src/Util/Config.c $(ROOT)/Src/OSD/Logger.c $(COMMON)/string/rstrtod.c $(ROOT)/Src/CPU/68K/68K.c $(ROOT)/Src/CPU/68K/68KLoops.c \
                   $(MUSASHI)/m68kcpu.c $(MUSASHI_OPS) $(ROOT)/Src/CPU/Bus.c $(ROOT)/Src/BlockFile.c \
                   $(COMMON)/features/features_cpu.c $(COMMON)/compat/compat_strl.c $(COMMON)/time/rtime.c

namco21_test$(EXE): $(NAMCO21_SOURCES) $(ROOT)/Src/Namco21/Namco21.c $(wildcard $(ROOT)/Src/Namco21/*.h) $(ROOT)/Src/CPU/M740/M740.h $(ROOT)/Src/CPU/HD63705/HD63705.h $(ROOT)/Src/CPU/M6809/M6809.h $(ROOT)/Src/CPU/TMS32025/TMS32025.h
	$(CC) $(CFLAGS) -std=gnu99 -w -I$(MUSASHI) -I$(MUSASHI)/generated $(if $(filter win64,$(JIT_ABI)),-DJIT_TEST_WIN64_ABI) $(NAMCO21_SOURCES) $(LDFLAGS) $(LIBS) -lm -o $@

# The test includes Namco22.c
NAMCO22_SOURCES := namco22_test.c no_network.c $(BANDS_SOURCES) $(ROOT)/Src/Network/net_ring.c $(ROOT)/Src/Namco22/Namco22Link.c $(ROOT)/Src/Namco22/Namco22Polygons.c $(ROOT)/Src/Namco22/Namco22Video.c \
                   $(ROOT)/Src/CPU/M37710/M37710.c $(wildcard $(ROOT)/Src/CPU/TMS32025/*.c) $(wildcard $(ROOT)/Src/CPU/Jit/*.c) $(ROOT)/Src/Sound/C352.c \
                   $(ROOT)/Src/Util/Config.c $(ROOT)/Src/OSD/Logger.c $(COMMON)/string/rstrtod.c $(ROOT)/Src/CPU/68K/68K.c $(ROOT)/Src/CPU/68K/68KLoops.c \
                   $(MUSASHI)/m68kcpu.c $(MUSASHI_OPS) $(ROOT)/Src/CPU/Bus.c $(ROOT)/Src/BlockFile.c \
                   $(COMMON)/features/features_cpu.c $(COMMON)/compat/compat_strl.c $(COMMON)/time/rtime.c

namco22_test$(EXE): $(NAMCO22_SOURCES) $(BANDS_HEADERS) $(ROOT)/Src/Namco22/Namco22.c $(ROOT)/Src/Namco22/Namco22.h $(ROOT)/Src/Namco22/Namco22Link.h $(ROOT)/Src/Namco22/Namco22Polygons.h $(ROOT)/Src/Namco22/Namco22Video.h
	$(CC) $(CFLAGS) -std=gnu99 -w -DHAVE_BOARD_THREAD -I$(MUSASHI) -I$(MUSASHI)/generated $(NAMCO22_SOURCES) $(LDFLAGS) $(LIBS) -lm -o $@

# The test includes Namco23.c
NAMCO23_SOURCES := namco23_test.c no_network.c $(BANDS_SOURCES) $(ROOT)/Src/Network/net_ring.c $(ROOT)/Src/CPU/F2MC16/F2MC16.c $(ROOT)/Src/CPU/F2MC16/MB90611A.c $(ROOT)/Src/Namco23/Namco23AMC.c $(ROOT)/Src/Namco23/Namco23Camera.c $(ROOT)/Src/Namco23/Namco23Geometry.c $(ROOT)/Src/Namco23/Namco23IO.c $(ROOT)/Src/Namco23/Namco23Wheel.c \
                   $(ROOT)/Src/Namco23/Namco23Picture.c $(ROOT)/Src/Namco22/Namco22Link.c $(ROOT)/Src/Model3/RTC72421.c \
                   $(ROOT)/Src/CPU/MIPS3/R4650.c $(wildcard $(ROOT)/Src/CPU/MIPS3/R4650Jit*.c) $(ROOT)/Src/CPU/Jit/JitMemory.c $(ROOT)/Src/CPU/H8/H8.c $(ROOT)/Src/CPU/H8/H8Periph.c $(ROOT)/Src/CPU/H8/H83002.c \
                   $(ROOT)/Src/CPU/H8/H83334.c $(ROOT)/Src/Sound/C352.c $(ROOT)/Src/Util/Config.c \
                   $(ROOT)/Src/OSD/Logger.c $(COMMON)/string/rstrtod.c $(ROOT)/Src/CPU/Bus.c $(ROOT)/Src/BlockFile.c \
                   $(COMMON)/features/features_cpu.c $(COMMON)/compat/compat_strl.c $(COMMON)/time/rtime.c

namco23_test$(EXE): $(NAMCO23_SOURCES) $(BANDS_HEADERS) $(ROOT)/Src/Namco23/Namco23.c $(wildcard $(ROOT)/Src/Namco23/*.h) $(wildcard $(ROOT)/Src/CPU/F2MC16/*.h) $(wildcard $(ROOT)/Src/CPU/H8/*.h) $(wildcard $(ROOT)/Src/CPU/MIPS3/*.h)
	$(CC) $(CFLAGS) -std=gnu99 -w -DHAVE_BOARD_THREAD $(if $(filter win64,$(JIT_ABI)),-DJIT_TEST_WIN64_ABI) $(NAMCO23_SOURCES) $(LDFLAGS) $(LIBS) -lm -o $@

# The test includes System32.c
SYSTEM32_SOURCES := system32_test.c no_network.c $(BANDS_SOURCES) $(ROOT)/Src/Network/net_ring.c $(ROOT)/Src/System32/System32Comm.c $(ROOT)/Src/System32/System32Video.c \
                    $(ROOT)/Src/CPU/V60/V60.c $(ROOT)/Src/CPU/V25/V25.c $(ROOT)/Src/CPU/Z80/Z80.c $(ROOT)/Src/Model3/93C46.c $(ROOT)/Src/Sound/RF5C68.c $(ROOT)/Src/Sound/MultiPCM.c \
                    $(ROOT)/Src/Sound/YM3438.c $(ROOT)/Src/Sound/YMOperator.c $(ROOT)/Src/Sound/Resampler.c $(ROOT)/Src/Util/Config.c $(ROOT)/Src/OSD/Logger.c \
                    $(COMMON)/string/rstrtod.c $(ROOT)/Src/CPU/Bus.c $(ROOT)/Src/BlockFile.c $(COMMON)/features/features_cpu.c $(COMMON)/compat/compat_strl.c $(COMMON)/time/rtime.c

system32_test$(EXE): $(SYSTEM32_SOURCES) $(BANDS_HEADERS) $(ROOT)/Src/System32/System32.c $(wildcard $(ROOT)/Src/System32/*.h) $(wildcard $(ROOT)/Src/CPU/V60/*.h) $(ROOT)/Src/CPU/V25/V25.h
	$(CC) $(CFLAGS) -std=gnu99 -w -DHAVE_BOARD_THREAD $(SYSTEM32_SOURCES) $(LDFLAGS) $(LIBS) -lm -o $@

SOUND_CHIPS_SOURCES := sound_chips_test.c $(ROOT)/Src/Sound/Resampler.c $(ROOT)/Src/Sound/YM3438.c $(ROOT)/Src/Sound/YMOperator.c $(ROOT)/Src/Sound/MultiPCM.c $(ROOT)/Src/BlockFile.c

sound_chips_test$(EXE): $(SOUND_CHIPS_SOURCES) $(ROOT)/Src/Sound/YM3438.h $(ROOT)/Src/Sound/MultiPCM.h
	$(CC) $(CFLAGS) $(SOUND_CHIPS_SOURCES) $(LDFLAGS) $(LIBS) -lm -o $@

INPUTS_SOURCES := inputs_test.c $(ROOT)/Src/Inputs/Inputs.c $(ROOT)/Src/BlockFile.c $(ROOT)/Src/Util/Config.c $(ROOT)/Src/OSD/Logger.c \
                  ../libretroInput.c ../libretroConfig.c $(COMMON)/string/rstrtod.c

inputs_test$(EXE): $(INPUTS_SOURCES) $(ROOT)/Src/Inputs/Inputs.h $(ROOT)/Src/Inputs/InputDevices.h $(ROOT)/Src/Util/Config.h
	$(CC) $(CFLAGS) $(INPUTS_SOURCES) $(LDFLAGS) $(LIBS) -lm -o $@

GAME_LOADER_SOURCES := game_loader_test.c $(ROOT)/Src/GameLoader.c $(ROOT)/Src/Util/Config.c $(ROOT)/Src/OSD/Logger.c \
                       $(COMMON)/formats/zip/rzip_archive.c $(COMMON)/encodings/encoding_deflate.c \
                       $(COMMON)/encodings/encoding_crc32.c $(COMMON)/features/features_cpu.c \
                       $(COMMON)/rthreads/rthreads.c $(COMMON)/string/rstrtod.c \
                       $(COMMON)/formats/xml/rxml.c $(COMMON)/streams/file_stream.c $(COMMON)/vfs/vfs_implementation.c \
                       $(COMMON)/file/file_path.c $(COMMON)/file/file_path_io.c $(COMMON)/time/rtime.c \
                       $(COMMON)/encodings/encoding_utf.c $(COMMON)/compat/compat_strl.c \
                       $(COMMON)/compat/compat_posix_string.c $(COMMON)/compat/fopen_utf8.c

game_loader_test$(EXE): $(GAME_LOADER_SOURCES) $(ROOT)/Src/GameLoader.h
	$(CC) $(CFLAGS) $(GAME_LOADER_SOURCES) $(LDFLAGS) $(LIBS) -lm -o $@

OPTIONS_SOURCES := options_test.c ../libretroOptions.c ../nvram_settings.c ../nvram_model2.c ../nvram_namco22.c ../nvram_templates.c $(COMMON)/compat/compat_strl.c

options_test$(EXE): $(OPTIONS_SOURCES) ../libretroOptions.h ../libretro_core_options.h ../nvram_settings.h ../nvram_model2.h ../nvram_namco22.h
	$(CC) $(CFLAGS) $(OPTIONS_SOURCES) $(LDFLAGS) $(LIBS) -o $@

check: all
	./board_thread_test$(EXE)
	./blockfile_test$(EXE)
	./net_board_test$(EXE)
	./scsp_test$(EXE)
	./sound_board_test$(EXE)
	./dsb_test$(EXE)
	./ppc_jit_test$(EXE)
	./real3d_test$(EXE)
	./new3d_test$(EXE)
	./inputs_test$(EXE)
	./game_loader_test$(EXE)
	./options_test$(EXE)
	./tilegen_test$(EXE)
	./devices_test$(EXE)
	./m68k_test$(EXE)
	./state_test$(EXE)
	./model2_cpu_test$(EXE)
	./model2_video_test$(EXE)
	./model2_comm_test$(EXE)
	./model1_link_test$(EXE)
	./system32_link_test$(EXE)
	./namco22_link_test$(EXE)
	./sound_chips_test$(EXE)
	./model1_test$(EXE)
	./namco21_test$(EXE)
	./namco22_test$(EXE)
	./namco23_test$(EXE)
	./system32_test$(EXE)

clean:
	rm -f board_thread_test board_thread_test.exe blockfile_test blockfile_test.exe net_board_test net_board_test.exe scsp_test scsp_test.exe dsb_test dsb_test.exe ppc_jit_test ppc_jit_test.exe real3d_test real3d_test.exe new3d_test new3d_test.exe inputs_test inputs_test.exe game_loader_test game_loader_test.exe options_test options_test.exe tilegen_test tilegen_test.exe sound_board_test sound_board_test.exe devices_test devices_test.exe state_test state_test.exe model2_cpu_test model2_cpu_test.exe model2_video_test model2_video_test.exe model2_comm_test model2_comm_test.exe model1_link_test model1_link_test.exe system32_link_test system32_link_test.exe namco22_link_test namco22_link_test.exe sound_chips_test sound_chips_test.exe model1_test model1_test.exe namco21_test namco21_test.exe namco22_test namco22_test.exe namco23_test namco23_test.exe system32_test system32_test.exe m68k_test m68k_test.exe

.PHONY: all check clean
