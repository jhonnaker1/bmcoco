#
# Builds the PC test harness for the emulator port (see host_sim.c).
#
#   make -C tools/hostsim
#   tools/hostsim/run_tests.sh
#

ROOT := ../..
XROAR := $(ROOT)/third_party/xroar
ZLIB := $(ROOT)/third_party/zlib
include $(ROOT)/src/port/xroar.mk

XROAR_VERSION := $(shell $(ROOT)/tools/xroar_version.sh)

CC ?= cc
# The simulator runs in a directory standing in for the SD card.
CFLAGS = -O2 -g -std=gnu11 -DHAVE_CONFIG_H -I $(ROOT)/src/port -I $(XROAR) -I $(XROAR)/src \
         -I $(XROAR)/portalib -DXROAR_VERSION=\"$(XROAR_VERSION)\" \
         -DROMPATH=\"roms:.\" -DCONFPATH=\".\" \
         -DBMCOCO_HOST_LIBC -Dregcomp=bmcoco_regcomp -Dregexec=bmcoco_regexec \
         -Dregfree=bmcoco_regfree

OUT := build
OBJS := $(addprefix $(OUT)/portalib/,$(XROAR_PORTALIB_SRCS:.c=.o)) \
        $(addprefix $(OUT)/xroar/,$(XROAR_SRCS:.c=.o)) \
        $(OUT)/port/platform.o $(OUT)/port/joystick.o $(OUT)/port/menu.o \
        $(OUT)/port/osd.o $(OUT)/port/activity.o $(OUT)/port/becker.o $(OUT)/port/cartbus.o $(OUT)/port/dwserver.o $(OUT)/port/hires.o $(OUT)/port/imgfile.o $(OUT)/port/rs232.o $(OUT)/port/netcall.o $(OUT)/port/posix_extra.o \
        $(OUT)/port/screen_capture.o $(OUT)/port/screen_capture_name.o $(OUT)/port/web_requests.o \
        $(OUT)/port/menu_profiles.o $(OUT)/port/profile_summary.o \
        $(addprefix $(OUT)/bmcoco/,settings.o profiles/profile_boot.o profiles/profile_kv.o profiles/profile_store.o sdcard/sd_fs_file.o) \
        $(OUT)/sd_fs_posix.o \
        $(addprefix $(OUT)/zlib/,adler32.o crc32.o zutil.o deflate.o trees.o) \
        $(OUT)/host_sim.o $(OUT)/live.o

all: $(OUT)/bmcoco_sim $(OUT)/imgfile_test

$(OUT)/imgfile_test: imgfile_test.c $(ROOT)/src/port/imgfile.c $(ROOT)/src/port/imgfile.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Wall -Wextra -o $@ $<

$(OUT)/bmcoco_sim: $(OBJS)
	$(CC) -o $@ $(OBJS) -lm

$(OUT)/portalib/%.o: $(XROAR)/portalib/%.c $(ROOT)/src/port/config.h
	@mkdir -p $(dir $@)
	@$(CC) $(CFLAGS) -w -c -o $@ $<

$(OUT)/xroar/%.o: $(XROAR)/src/%.c $(ROOT)/src/port/config.h
	@mkdir -p $(dir $@)
	@$(CC) $(CFLAGS) -w -c -o $@ $<

# As in the kernel's Makefile
$(OUT)/xroar/vdisk.o: CFLAGS += -include $(ROOT)/src/port/vdisk_fopen.h
$(OUT)/xroar/vdisk.o $(OUT)/port/platform.o: $(ROOT)/src/port/vdisk_fopen.h
$(OUT)/xroar/blockdev.o: CFLAGS += -include $(ROOT)/src/port/blockdev_files.h
$(OUT)/xroar/blockdev.o: $(ROOT)/src/port/blockdev_files.h
$(OUT)/xroar/blockdev.o $(OUT)/port/platform.o $(OUT)/port/dwserver.o $(OUT)/port/imgfile.o: $(ROOT)/src/port/imgfile.h

$(OUT)/port/%.o: $(ROOT)/src/port/%.c $(ROOT)/src/port/config.h $(ROOT)/src/port/bmcoco.h \
                 $(ROOT)/src/port/osd.h $(ROOT)/src/port/web_requests.h $(ROOT)/src/host.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Wall -Wextra -Wno-unused-parameter -c -o $@ $<

$(OUT)/port/screen_capture.o: CFLAGS += -DZ_SOLO -I $(ZLIB)

$(OUT)/zlib/%.o: $(ZLIB)/%.c
	@mkdir -p $(dir $@)
	@$(CC) $(CFLAGS) -DZ_SOLO -w -c -o $@ $<

BMCOCO_HEADERS := $(ROOT)/src/settings.h $(wildcard $(ROOT)/src/profiles/*.h) $(ROOT)/src/sdcard/sd_fs.h

$(OUT)/bmcoco/%.o: $(ROOT)/src/%.c $(BMCOCO_HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Wall -Wextra -c -o $@ $<

# The card is the directory the simulator runs in.
$(OUT)/sd_fs_posix.o: $(ROOT)/tools/sdcard/sd_fs_posix.c $(ROOT)/src/sdcard/sd_fs.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Wall -c -o $@ $<

$(OUT)/host_sim.o: host_sim.c live.h $(ROOT)/src/host.h $(ROOT)/src/port/web_requests.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Wall -c -o $@ $<

$(OUT)/live.o: live.c live.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Wall -Wextra -DLIVE_HTML=\"$(abspath live.html)\" -c -o $@ $<

clean:
	rm -rf $(OUT)

.PHONY: all clean
