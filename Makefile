#
# Makefile for the BMCoco kernel image.
#
# Run ./make_all.sh once first; it builds circle-stdlib and then this.
# After that "make" rebuilds the kernel image for the board circle-stdlib is
# built for: kernel7.img (Pi 2), kernel8-32.img (Pi 3), kernel8-rpi4.img
# (Pi 4, 64-bit) or kernel_2712.img (Pi 5, 64-bit).
# ./build_sdcard.sh stages everything for the SD card in build/sdcard.
#

ROOT := $(CURDIR)

ifeq ($(wildcard third_party/circle-stdlib/Config.mk),)
$(error circle-stdlib is not configured. Run ./make_all.sh first)
endif

include third_party/circle-stdlib/Config.mk
# RASPPI (the board) is in Circle's own Config.mk, which circle-stdlib's
# configure writes and Circle's Rules.mk reads; it's needed here first to
# pick the board's display and sound code.
include $(CIRCLEHOME)/Config.mk

BMCOCO_VERSION ?= $(shell tools/version.sh --semver)
BMCOCO_GIT ?= $(shell tools/version.sh --git)
XROAR := third_party/xroar
XROAR_VERSION := $(shell tools/xroar_version.sh)

include src/port/xroar.mk

BUILD := build
XROAR_OBJS := $(addprefix $(BUILD)/portalib/,$(XROAR_PORTALIB_SRCS:.c=.o)) \
              $(addprefix $(BUILD)/xroar/,$(XROAR_SRCS:.c=.o))
XROAR_LIB := $(BUILD)/libxroar.a

# zlib's compression, for PNG screen captures (third_party/zlib/UPDATING.md).
ZLIB_OBJS := $(addprefix third_party/zlib/,adler32.o crc32.o zutil.o deflate.o trees.o)

OBJS = src/main.o src/kernel.o src/logging.o src/options.o src/settings.o \
       src/profiles/profile_boot.o src/profiles/profile_kv.o src/profiles/profile_store.o \
       src/port/platform.o src/port/joystick.o src/port/menu.o src/port/osd.o \
       src/port/activity.o src/port/becker.o src/port/cartbus.o src/port/dwserver.o src/port/hires.o src/port/imgfile.o src/port/rs232.o src/port/netcall.o src/port/posix_extra.o src/port/fswrap.o \
       src/port/screen_capture.o src/port/screen_capture_name.o src/port/web_requests.o \
       src/port/menu_profiles.o src/port/profile_summary.o \
       src/network.o src/network_time_sync.o \
       src/webui/webui.o src/webui/webui_http.o src/webui/webui_fs.o \
       src/webui/webui_machine.o src/webui/webui_media.o src/webui/webui_profiles.o src/webui/webui_assets.o \
       src/sdcard/sd_fs_fatfs.o src/sdcard/sd_fs_file.o \
       $(ZLIB_OBJS)

# Display and sound. The Pi 2 and 3 use the VideoCore through VCHIQ
# (dispmanx, from BMC64); the Pi 4 and 5 use Circle's framebuffer and HDMI
# sound drivers (src/av/, shared by both; see docs/PI4.md and docs/PI5.md).
ifneq ($(filter 4 5,$(RASPPI)),)
OBJS += src/av/video.o src/av/sound.o src/av/hdmisound.o src/av/scaler.o \
        src/kms/common/filter.o src/kms/common/modes.o \
        src/v3d/gpu.o src/v3d/draw.o src/v3d/crt.o \
        src/v3d/shaders.o
# The direct display driver: the Pi 4's (src/kms/pi4/) or the Pi 5's
# (src/kms/pi5/), with shared filter kernels and mode calculations.
ifeq ($(RASPPI),4)
OBJS += src/kms/pi4/dlist.o src/kms/pi4/hvs.o src/kms/pi4/display.o \
        src/kms/pi4/phy.o src/kms/pi4/modeset.o
else
OBJS += src/kms/pi5/dlist.o src/kms/pi5/hvs.o src/kms/pi5/display.o \
        src/kms/pi5/phy.o src/kms/pi5/modeset.o \
        src/pi45/board.o src/pi45/fan.o
endif
# Smooth scaling and the CRT shader are drawn by the ARM: -O3 lets GCC turn
# their per-pixel loops into NEON code (tools/pi4scaler tests the same).
src/av/scaler.o: OPTIMIZE = -O3
else
OBJS += src/fbl.o src/crt_pi_idx.o src/crt_pi_rgb.o src/vchiqsound.o \
        src/vchiqsoundbasedevice.o
endif

include $(CIRCLEHOME)/Rules.mk

INCLUDE := $(CIRCLE_STDLIB_INCLUDES) $(INCLUDE) -I $(CIRCLEHOME)/addon/fatfs

# See src/port/fswrap.c
LDFLAGS += --wrap=stat

VERSION_DEFINES = -DBMCOCO_VERSION=\"$(BMCOCO_VERSION)\" \
                  -DBMCOCO_GIT=\"$(BMCOCO_GIT)\" -DXROAR_VERSION=\"$(XROAR_VERSION)\"
CFLAGS += $(VERSION_DEFINES)
CPPFLAGS += $(VERSION_DEFINES)

# The port's C files include XRoar headers, and src/port/config.h must be
# found before anything else called config.h.
#
# XRoar's serialisation code (serialise.h) picks a type with _Generic and
# expects int32_t to be int, as on most hosts. arm-none-eabi makes it long,
# also 32 bits; making it int for XRoar's code changes nothing else.
XROAR_INCLUDE = -DHAVE_CONFIG_H -I src/port -I $(XROAR) -I $(XROAR)/src -I $(XROAR)/portalib \
                -U__INT32_TYPE__ -D__INT32_TYPE__=int \
                -U__UINT32_TYPE__ '-D__UINT32_TYPE__=unsigned int'
src/port/%.o src/port/%.d: CFLAGS += $(XROAR_INCLUDE) -std=gnu11

# zlib without its gz* file functions; screen_capture.c supplies zalloc and
# zfree. It is built unchanged, without warnings, like XRoar.
third_party/zlib/%.o third_party/zlib/%.d: CFLAGS += -DZ_SOLO -w
src/port/screen_capture.o src/port/screen_capture.d: CFLAGS += -DZ_SOLO -I third_party/zlib

# XRoar itself: compiled into build/ so the submodule stays clean.
XROAR_CFLAGS = $(XROAR_INCLUDE) -std=gnu11 -w

$(BUILD)/xroar/%.o: $(XROAR)/src/%.c src/port/config.h
	@mkdir -p $(dir $@)
	@echo "  CC    $<"
	@$(CC) $(CFLAGS) $(XROAR_CFLAGS) -c -o $@ $<

# Floppy disk images are read and written in big pieces (vdisk_fopen.h).
$(BUILD)/xroar/vdisk.o: XROAR_CFLAGS += -include src/port/vdisk_fopen.h
$(BUILD)/xroar/vdisk.o: src/port/vdisk_fopen.h
# So are hard disk images (imgfile.c).
$(BUILD)/xroar/blockdev.o: XROAR_CFLAGS += -include src/port/blockdev_files.h
$(BUILD)/xroar/blockdev.o: src/port/blockdev_files.h src/port/imgfile.h

$(BUILD)/portalib/%.o: $(XROAR)/portalib/%.c src/port/config.h
	@mkdir -p $(dir $@)
	@echo "  CC    $<"
	@$(CC) $(CFLAGS) $(XROAR_CFLAGS) -c -o $@ $<

$(XROAR_LIB): $(XROAR_OBJS)
	@echo "  AR    $@"
	@rm -f $@
	@$(AR) cr $@ $(XROAR_OBJS)

# The web UI's pages are compiled in. Regenerate them when they change.
WEBUI_ASSETS = $(shell find src/webui/assets -type f)
src/webui/webui_assets.c: $(WEBUI_ASSETS) tools/gen_webui_assets.py
	@echo "  GEN   $@"
	@python3 tools/gen_webui_assets.py

# XRoar's configure writes config.h at its top level, which would be picked
# up instead of src/port/config.h. It must not exist in the submodule.
check-submodule:
	@if [ -f $(XROAR)/config.h ]; then \
		echo "Remove $(XROAR)/config.h (generated by XRoar's configure)"; \
		exit 1; \
	fi

$(TARGET).img: check-submodule $(XROAR_LIB)

ifneq ($(filter 4 5,$(RASPPI)),)
VIDEOCORE_LIBS :=
else
VIDEOCORE_LIBS := \
	$(CIRCLEHOME)/addon/vc4/vchiq/libvchiq.a \
	$(CIRCLEHOME)/addon/vc4/interface/bcm_host/libbcm_host.a \
	$(CIRCLEHOME)/addon/vc4/interface/khronos/libkhrn_client.a \
	$(CIRCLEHOME)/addon/vc4/interface/vmcs_host/libvmcs_host.a \
	$(CIRCLEHOME)/addon/vc4/interface/vcos/libvcos.a \
	$(CIRCLEHOME)/addon/linux/liblinuxemu.a
endif

LIBS := $(XROAR_LIB) \
	$(CIRCLE_STDLIB_INSTALL_DIR)/lib/libm.a \
	$(CIRCLE_STDLIB_INSTALL_DIR)/lib/libc.a \
	$(CIRCLE_STDLIB_INSTALL_DIR)/lib/libcirclenewlib.a \
	$(CIRCLEHOME)/addon/SDCard/libsdcard.a \
	$(CIRCLEHOME)/lib/usb/libusb.a \
	$(CIRCLEHOME)/lib/input/libinput.a \
	$(CIRCLEHOME)/addon/fatfs/libfatfs.a \
	$(CIRCLEHOME)/lib/fs/libfs.a \
	$(CIRCLEHOME)/lib/net/libnet.a \
	$(CIRCLEHOME)/addon/wlan/hostap/wpa_supplicant/libwpa_supplicant.a \
	$(CIRCLEHOME)/addon/wlan/libwlan.a \
	$(VIDEOCORE_LIBS) \
	$(CIRCLEHOME)/lib/sound/libsound.a \
	$(CIRCLEHOME)/lib/sched/libsched.a \
	$(CIRCLEHOME)/lib/libcircle.a

EXTRACLEAN += $(OBJS) src/*.o src/port/*.d src/*.d src/webui/*.d src/sdcard/*.d src/profiles/*.d \
              src/av/*.o src/av/*.d src/kms/common/*.o src/kms/common/*.d \
              src/kms/pi4/*.o src/kms/pi4/*.d \
              src/kms/pi5/*.o src/kms/pi5/*.d src/v3d/*.o src/v3d/*.d \
              src/pi45/*.o src/pi45/*.d
.PHONY: check-submodule distclean

distclean: clean
	rm -rf $(BUILD)

-include $(DEPS)
