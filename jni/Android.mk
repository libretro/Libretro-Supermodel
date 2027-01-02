LOCAL_PATH := $(call my-dir)

CORE_DIR := $(LOCAL_PATH)/..
COMM_DIR := $(CORE_DIR)/Src/OSD/libretro/libretro-common
DEPS_DIR := $(CORE_DIR)/deps

GIT_VERSION := $(shell git -C $(CORE_DIR) rev-parse --short HEAD 2>/dev/null || echo unknown)

COREFLAGS := \
    -DANDROID -D__LIBRETRO__ -DSUPERMODEL_OSD_LIBRETRO -DPSS_STYLE=1 -DRETRO_EVENTCOUNT_FIXED_SPIN=0 \
    -D_FILE_OFFSET_BITS=64 -D_POSIX_C_SOURCE=200809L -D_GNU_SOURCE \
    -DEGL_EGLEXT_PROTOTYPES \
    -DGLES -Dgles -DHAVE_OPENGLES=1 -DHAVE_OPENGLES3=1 -DCORE_GLES -D__glext_h_ -D__GLEXT_H_ \
    -DHAVE_VULKAN \
    -DGIT_VERSION=\"$(GIT_VERSION)\" \
    -O3 -DNDEBUG \
    -ffunction-sections -fdata-sections \
    -Wno-write-strings \
    -I$(CORE_DIR) \
    -I$(COMM_DIR)/include \
    -I$(CORE_DIR)/Src/OSD/libretro \
    -I$(CORE_DIR)/Src \
    -I$(CORE_DIR)/Src/CPU/68K/Musashi \
    -I$(CORE_DIR)/Src/CPU/68K/Musashi/generated \
    -isystem $(DEPS_DIR)/vulkan/include

SOURCES_C := \
    $(CORE_DIR)/Src/CPU/68K/Musashi/m68kcpu.c \
    $(CORE_DIR)/Src/CPU/68K/Musashi/generated/m68kops.c \
    $(CORE_DIR)/Src/CPU/68K/Musashi/generated/m68kopac.c \
    $(CORE_DIR)/Src/CPU/68K/Musashi/generated/m68kopdm.c \
    $(CORE_DIR)/Src/CPU/68K/Musashi/generated/m68kopnz.c \
    $(CORE_DIR)/Src/BlockFile.c \
    $(CORE_DIR)/Src/GameLoader.c \
    $(CORE_DIR)/Src/Inputs/Inputs.c \
    $(CORE_DIR)/Src/Util/Config.c \
    $(CORE_DIR)/Src/Util/ByteSwap.c \
    $(CORE_DIR)/Src/OSD/libretro/libretroConfig.c \
    $(CORE_DIR)/Src/OSD/libretro/libretro.c \
    $(CORE_DIR)/Src/OSD/libretro/libretroOptions.c \
    $(CORE_DIR)/Src/OSD/libretro/libretroSession.c \
    $(CORE_DIR)/Src/OSD/libretro/libretroNvram.c \
    $(CORE_DIR)/Src/OSD/libretro/libretroState.c \
    $(CORE_DIR)/Src/OSD/libretro/libretroUI.c \
    $(CORE_DIR)/Src/OSD/libretro/libretroCrosshair.c \
    $(CORE_DIR)/Src/OSD/libretro/libretroOverlay.c \
    $(CORE_DIR)/Src/OSD/libretro/nvram_settings.c \
    $(CORE_DIR)/Src/OSD/libretro/nvram_model2.c \
    $(CORE_DIR)/Src/OSD/libretro/nvram_namco22.c \
    $(CORE_DIR)/Src/OSD/libretro/nvram_templates.c \
    $(CORE_DIR)/Src/OSD/libretro/libretroInput.c \
    $(CORE_DIR)/Src/CPU/Bus.c \
    $(CORE_DIR)/Src/Network/net_board.c \
    $(CORE_DIR)/Src/Network/net_ring.c \
    $(CORE_DIR)/Src/Sound/MultiPCM.c \
    $(CORE_DIR)/Src/Sound/RF5C68.c \
    $(CORE_DIR)/Src/Sound/Resampler.c \
    $(CORE_DIR)/Src/Sound/SCSP.c \
    $(CORE_DIR)/Src/Sound/C140.c \
    $(CORE_DIR)/Src/Sound/YM2151.c \
    $(CORE_DIR)/Src/Sound/YM3438.c \
    $(CORE_DIR)/Src/Sound/YMOperator.c \
    $(CORE_DIR)/Src/Sound/SCSPKernels.c \
    $(CORE_DIR)/Src/Sound/MPEG/MpegAudio.c \
    $(CORE_DIR)/Src/Model3/DSB.c \
    $(CORE_DIR)/Src/Model3/SoundBoard.c \
    $(CORE_DIR)/Src/OSD/libretro/libretroAudio.c \
    $(CORE_DIR)/Src/OSD/libretro/net_packet.c \
    $(CORE_DIR)/Src/OSD/libretro/net_link.c \
    $(CORE_DIR)/Src/CPU/PowerPC/ppc.c \
    $(CORE_DIR)/Src/CPU/PowerPC/Jit/JitArm64.c \
    $(CORE_DIR)/Src/CPU/PowerPC/Jit/JitArm32.c \
    $(CORE_DIR)/Src/CPU/PowerPC/Jit/JitBlocks.c \
    $(CORE_DIR)/Src/CPU/PowerPC/Jit/JitX86.c \
    $(CORE_DIR)/Src/CPU/Z80/Z80.c \
    $(CORE_DIR)/Src/CPU/68K/68K.c \
    $(CORE_DIR)/Src/CPU/68K/68KLoops.c \
    $(CORE_DIR)/Src/Model3/93C46.c \
    $(CORE_DIR)/Src/Model3/JTAG.c \
    $(CORE_DIR)/Src/Model3/IRQ.c \
    $(CORE_DIR)/Src/Model3/53C810.c \
    $(CORE_DIR)/Src/Model3/PCI.c \
    $(CORE_DIR)/Src/Model3/RTC72421.c \
    $(CORE_DIR)/Src/Model3/DriveBoard/DriveBoard.c \
    $(CORE_DIR)/Src/Graphics/Render2D.c \
    $(CORE_DIR)/Src/Graphics/Mat4.c \
    $(CORE_DIR)/Src/Graphics/New3D/New3D.c \
    $(CORE_DIR)/Src/Graphics/New3D/New3DGL.c \
    $(CORE_DIR)/Src/Model3/Model3.c \
    $(CORE_DIR)/Src/Model3/Real3D.c \
    $(CORE_DIR)/Src/Model3/TileGen.c \
    $(CORE_DIR)/Src/Model2/Decompressor.c \
    $(CORE_DIR)/Src/Model2/Model1SoundBoard.c \
    $(CORE_DIR)/Src/Model2/Model2.c \
    $(CORE_DIR)/Src/Model2/Model2Comm.c \
    $(CORE_DIR)/Src/Model2/Model2Drive.c \
    $(CORE_DIR)/Src/Model2/Model2Layers.c \
    $(CORE_DIR)/Src/Model1/Model1.c \
    $(CORE_DIR)/Src/Model1/Model1Comm.c \
    $(CORE_DIR)/Src/Model1/Model1Geometry.c \
    $(CORE_DIR)/Src/CPU/H8/H8.c \
    $(CORE_DIR)/Src/CPU/H8/H8Periph.c \
    $(CORE_DIR)/Src/CPU/H8/H83002.c \
    $(CORE_DIR)/Src/CPU/H8/H83334.c \
    $(CORE_DIR)/Src/CPU/M37710/M37710.c \
    $(CORE_DIR)/Src/CPU/F2MC16/F2MC16.c \
    $(CORE_DIR)/Src/CPU/F2MC16/MB90611A.c \
    $(CORE_DIR)/Src/CPU/HD63705/HD63705.c \
    $(CORE_DIR)/Src/CPU/M6809/M6809.c \
    $(CORE_DIR)/Src/CPU/M740/M740.c \
    $(CORE_DIR)/Src/CPU/MIPS3/R4650.c \
    $(CORE_DIR)/Src/CPU/MIPS3/R4650Jit.c \
    $(CORE_DIR)/Src/CPU/MIPS3/R4650Jit32.c \
    $(CORE_DIR)/Src/CPU/MIPS3/R4650JitArm32.c \
    $(CORE_DIR)/Src/CPU/MIPS3/R4650JitArm64.c \
    $(CORE_DIR)/Src/CPU/MIPS3/R4650JitX86.c \
    $(CORE_DIR)/Src/CPU/MIPS3/R4650JitX86_32.c \
    $(CORE_DIR)/Src/CPU/Jit/JitEmitArm32.c \
    $(CORE_DIR)/Src/CPU/Jit/JitEmitArm64.c \
    $(CORE_DIR)/Src/CPU/Jit/JitEmitX86.c \
    $(CORE_DIR)/Src/CPU/Jit/JitMemory.c \
    $(CORE_DIR)/Src/CPU/TMS32025/TMS32025.c \
    $(CORE_DIR)/Src/CPU/TMS32025/TMS32025Jit.c \
    $(CORE_DIR)/Src/System32/System32.c \
    $(CORE_DIR)/Src/System32/System32Comm.c \
    $(CORE_DIR)/Src/System32/System32Video.c \
    $(CORE_DIR)/Src/Namco21/Namco21.c \
    $(CORE_DIR)/Src/Namco21/Namco21Render.c \
    $(CORE_DIR)/Src/Namco21/Namco21Video.c \
    $(CORE_DIR)/Src/Namco22/Namco22.c \
    $(CORE_DIR)/Src/Namco22/Namco22Link.c \
    $(CORE_DIR)/Src/Namco22/Namco22Polygons.c \
    $(CORE_DIR)/Src/Namco22/Namco22Render.c \
    $(CORE_DIR)/Src/Namco22/Namco22RenderCore.c \
    $(CORE_DIR)/Src/Namco22/Namco22RenderGL.c \
    $(CORE_DIR)/Src/Namco22/Namco22Video.c \
    $(CORE_DIR)/Src/Namco23/Namco23.c \
    $(CORE_DIR)/Src/Namco23/Namco23AMC.c \
    $(CORE_DIR)/Src/Namco23/Namco23Camera.c \
    $(CORE_DIR)/Src/Namco23/Namco23Geometry.c \
    $(CORE_DIR)/Src/Namco23/Namco23IO.c \
    $(CORE_DIR)/Src/Namco23/Namco23Wheel.c \
    $(CORE_DIR)/Src/Namco23/Namco23Picture.c \
    $(CORE_DIR)/Src/Namco23/Namco23Render.c \
    $(CORE_DIR)/Src/Sound/C352.c \
    $(CORE_DIR)/Src/CPU/V25/V25.c \
    $(CORE_DIR)/Src/CPU/V60/V60.c \
    $(CORE_DIR)/Src/Model2/Model2Quad.c \
    $(CORE_DIR)/Src/Model2/Model2Render.c \
    $(CORE_DIR)/Src/Model2/Model2RenderGL.c \
    $(CORE_DIR)/Src/Model2/Model2Tilemap.c \
    $(CORE_DIR)/Src/Model2/Model2Video.c \
    $(CORE_DIR)/Src/Model2/UART.c \
    $(CORE_DIR)/Src/CPU/I960/I960.c \
    $(CORE_DIR)/Src/CPU/MB86233/MB86233.c \
    $(CORE_DIR)/Src/CPU/MB86235/MB86235.c \
    $(CORE_DIR)/Src/CPU/SHARC/SHARC.c \
    $(CORE_DIR)/Src/OSD/libretro/libretroMachine.c \
    $(CORE_DIR)/Src/Model3/DriveBoard/Z80CTC.c \
    $(CORE_DIR)/Src/Model3/MPC10x.c \
    $(CORE_DIR)/Src/Model3/Crypto.c \
    $(CORE_DIR)/Src/OSD/Logger.c \
    $(CORE_DIR)/Src/Graphics/RHI/rhi.c \
    $(CORE_DIR)/Src/Graphics/RHI/rhi_vulkan.c \
    $(COMM_DIR)/streams/file_stream.c \
    $(COMM_DIR)/file/file_path.c \
    $(COMM_DIR)/file/file_path_io.c \
    $(COMM_DIR)/vfs/vfs_implementation.c \
    $(COMM_DIR)/string/rstrtod.c \
    $(COMM_DIR)/compat/compat_strl.c \
    $(COMM_DIR)/compat/fopen_utf8.c \
    $(COMM_DIR)/compat/compat_posix_string.c \
    $(COMM_DIR)/compat/compat_snprintf.c \
    $(COMM_DIR)/encodings/encoding_utf.c \
    $(COMM_DIR)/time/rtime.c \
    $(COMM_DIR)/formats/mp3/rmp3.c \
    $(COMM_DIR)/formats/xml/rxml.c \
    $(COMM_DIR)/formats/zip/rzip_archive.c \
    $(COMM_DIR)/formats/bmp/rbmp_encode.c \
    $(COMM_DIR)/encodings/encoding_deflate.c \
    $(COMM_DIR)/encodings/encoding_crc32.c \
    $(COMM_DIR)/features/features_cpu.c \
    $(COMM_DIR)/rthreads/rthreads.c \
    $(COMM_DIR)/rthreads/retro_eventcount.c \
    $(CORE_DIR)/Src/OSD/libretro/board_bands.c \
    $(CORE_DIR)/Src/OSD/libretro/board_thread.c \
    $(COMM_DIR)/glsym/glsym_es3.c

include $(CLEAR_VARS)
LOCAL_MODULE := retro

LOCAL_SRC_FILES := $(SOURCES_C)

# A product is rounded before something is added to it, as on other machines: see the Makefile
LOCAL_CFLAGS   := $(COREFLAGS) -ffp-contract=off
LOCAL_LDFLAGS  := -Wl,--no-undefined -Wl,-version-script,$(CORE_DIR)/link.T
LOCAL_LDLIBS   := -lGLESv3 -llog -lm

# arm64-v8a: JIT dynarec + NEON
ifeq ($(TARGET_ARCH_ABI),arm64-v8a)
    LOCAL_CFLAGS   += -DHAVE_PPC_JIT -DHAVE_NEON -D__ARM_NEON__
endif

# armeabi-v7a: NEON
ifeq ($(TARGET_ARCH_ABI),armeabi-v7a)
    LOCAL_ARM_NEON  := true
    LOCAL_CFLAGS   += -DHAVE_NEON -D__ARM_NEON__ -march=armv7-a -mfloat-abi=softfp -mfpu=neon
endif

include $(BUILD_SHARED_LIBRARY)
