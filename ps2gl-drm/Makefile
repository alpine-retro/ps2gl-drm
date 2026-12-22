# ps2gl-drm: DRM backend for ps2gl on PS2 Linux
#
# The PS2 build is a freestanding o32 program for the PS2 Linux user space;
# the host build only compiles libgs so the GIF wire format can be tested on
# the build machine.

CROSS		?= mips64r5900el-ps2-elf-
CC		:= $(CROSS)gcc
AR		:= $(CROSS)ar
OBJCOPY		:= $(CROSS)objcopy
HOSTCC		?= cc

BUILD		:= build
INCLUDES	:= -I include -I include/uapi -I include/uapi/asm -I ../include

CFLAGS		:= -O2 -mabi=32 -march=r5900 -mhard-float -nostdlib \
		   -ffreestanding -fno-builtin -fno-common \
		   -Wall -Wextra -Wno-unused-parameter $(INCLUDES)
LDFLAGS		:= -nostdlib -static -lgcc -Wl,-melf32lr5900 -Wl,-Ttext=0x400000 \
		   -Wl,-e,_start

SRC_DRM		:= libdrm_ps2/ps2_drm.c \
		   libdrm_ps2/ps2_platform_ps2.c \
		   libdrm_ps2/ps2_platform_mem.c
SRC_GS		:= libgs/gs_packet.c libgs/gs_state.c libgs/gs_texture.c
SRC_PGL		:= src/pgl_core.c src/pgl_matrix.c src/pgl_math.c \
		   src/pgl_light.c src/pgl_draw.c src/pgl_texture.c \
		   src/pgl_state.c src/pgl_gl.c

OBJ_DRM		:= $(SRC_DRM:%.c=$(BUILD)/%.o)
OBJ_GS		:= $(SRC_GS:%.c=$(BUILD)/%.o)
OBJ_PGL		:= $(SRC_PGL:%.c=$(BUILD)/%.o)

LIB_DRM		:= $(BUILD)/libdrm_ps2.a
LIB_GS		:= $(BUILD)/libgs.a
LIB_PGL		:= $(BUILD)/libps2gl_drm.a

DEMO		:= $(BUILD)/ps2gl-drm-demo
DEMO_ELF	:= $(DEMO).elf

all: $(DEMO_ELF)

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(LIB_DRM): $(OBJ_DRM)
	$(AR) rcs $@ $^

$(LIB_GS): $(OBJ_GS)
	$(AR) rcs $@ $^

$(LIB_PGL): $(OBJ_PGL)
	$(AR) rcs $@ $^

$(DEMO_ELF): demo/ps2gl_drm_demo.c $(LIB_PGL) $(LIB_GS) $(LIB_DRM)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $(DEMO) demo/ps2gl_drm_demo.c \
		$(LIB_PGL) $(LIB_GS) $(LIB_DRM)
	$(OBJCOPY) -R .MIPS.abiflags -R .note -R .comment --strip-all \
		$(DEMO) $(DEMO)
	python3 tools/fix-init-elf.py $(DEMO)

# Host-side unit test of the packet encoder (no DRM device required).
HOST_CFLAGS := -O2 -Wall -Wextra -Wno-unused-parameter -I include \
	       -I include/uapi -I include/uapi/asm

test: $(BUILD)/gs_packet_test
	$(BUILD)/gs_packet_test

$(BUILD)/gs_packet_test: tests/gs_packet_test.c $(SRC_GS) tests/host_platform.c
	@mkdir -p $(BUILD)
	$(HOSTCC) $(HOST_CFLAGS) -o $@ tests/gs_packet_test.c $(SRC_GS) \
		tests/host_platform.c

# Replay a whole frame through a fake DRM device and check it with the
# kernel's display-list rules; catches packet-layout bugs without the
# emulator.
replay: $(BUILD)/host_replay
	$(BUILD)/host_replay

$(BUILD)/host_replay: tests/host_replay.c $(SRC_PGL) $(SRC_GS) \
		libdrm_ps2/ps2_drm.c tests/host_platform.c
	@mkdir -p $(BUILD)
	$(HOSTCC) $(HOST_CFLAGS) -I ../include -o $@ tests/host_replay.c \
		$(SRC_PGL) $(SRC_GS) libdrm_ps2/ps2_drm.c tests/host_platform.c \
		-lm

clean:
	rm -rf $(BUILD)

.PHONY: all test replay clean
