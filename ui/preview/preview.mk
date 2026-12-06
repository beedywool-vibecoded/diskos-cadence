# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 diskOS contributors
# Host preview of the real diskOS UI (x86-64 Linux, SDL2 window or headless PNG).
#
#   make -C ui preview                              build ui/out/preview/mq_ui-preview and its sandbox
#   make -C ui preview-run [SCREEN=nowplaying]      open the 360x360 window (mouse = touch, keys = the Disc's buttons)
#   make -C ui preview-shots [SHOTS=dir PREFIX=name SCREENS="home library"]   headless PNGs (see preview/README.md)
#
# Every app source the device build compiles is compiled here too (the list is read from ../Makefile), except
# fb_pan.c, which preview/display.c replaces. Nothing here is part of the device build: objects, libraries and the
# sandbox live under ui/out/preview/, and the device Makefile never names a file in preview/.
# The binary is linked with --wrap so every absolute path, process start, network socket and message queue goes
# through preview/host_shim.c: the UI only ever sees the sandbox (out/preview/root), never this PC's /usr/data,
# /dev or /sys, and it cannot start a program or reach the network. The stock player is preview/fake_player.c.
APP   := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
PV    := $(APP)/preview
OUT   ?= $(APP)/out/preview
LVGL  := $(APP)/lvgl
TLS_DIR := $(APP)/third_party
DEP   := $(OUT)/deps
HOSTCC ?= gcc
HOSTCXX ?= g++
SDL_CFLAGS := $(shell pkg-config --cflags sdl2 2>/dev/null)
SDL_LIBS   := $(shell pkg-config --libs sdl2 2>/dev/null || echo -lSDL2)

# The device source list, verbatim from ../Makefile (one APP_SRCS := line), so new files are picked up.
$(eval DEV_SRCS := $(shell sed -n 's/^APP_SRCS *:= *//p' $(APP)/Makefile))
APP_SRCS := $(filter-out $(APP)/fb_pan.c,$(DEV_SRCS)) $(APP)/sqlite3.c
PV_SRCS  := $(PV)/host_shim.c $(PV)/fake_player.c $(PV)/display.c
LVGL_SRCS := $(sort $(shell find $(LVGL)/src -name '*.c'))

obj = $(patsubst $(APP)/%.c,$(OUT)/obj/%.o,$(1))
OBJS := $(call obj,$(LVGL_SRCS) $(APP_SRCS) $(PV_SRCS))

# Same include paths and defines as the device build; DISKOS_HOST is the upstream host-renderer switch (no Cast
# browsing, host font overrides), DISKOS_PREVIEW marks preview-only hooks. No fortify: the shim wraps open/stat.
CFLAGS := -O1 -g -pipe -std=gnu11 -pthread -D_GNU_SOURCE -DLV_CONF_INCLUDE_SIMPLE -DDISKOS_HOST -DDISKOS_PREVIEW \
  -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -fno-strict-aliasing -w \
  -I$(APP) -I$(LVGL)/.. \
  -I$(TLS_DIR)/freetype-2.13.3/include -I$(TLS_DIR)/harfbuzz-14.6.0/src -I$(DEP)/sheen/src/Headers \
  -I$(TLS_DIR)/monocypher-4.0.2/src -I$(TLS_DIR)/monocypher-4.0.2/src/optional -I$(TLS_DIR)/libplist-2.6.0/include \
  -I$(TLS_DIR)/dr_libs-dfe8377631000664666519fdb83da193fd8037f4 -I$(TLS_DIR)/speexdsp-1.2.1/include/speex \
  -I$(TLS_DIR)/speexconfig -I$(TLS_DIR)/mbedtls-3.6.7/include -I$(TLS_DIR)/mbedconfig \
  -DMBEDTLS_CONFIG_FILE='"airplay_mbedtls_config.h"' -DPB_VALIDATE_UTF8=1 -I$(TLS_DIR)/nanopb-0.4.9.1 -I$(TLS_DIR)/cast \
  -MMD -MP
SQLITE_CFLAGS := -O1 -pipe -DSQLITE_THREADSAFE=1 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_DEFAULT_MEMSTATUS=0 -DSQLITE_DQS=0 \
  -DSQLITE_OMIT_DEPRECATED -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -MMD -MP

HOST_LIBS := $(DEP)/host/libmbedtls.a $(DEP)/host/libmbedx509.a $(DEP)/host/libmbedcrypto.a \
  $(DEP)/host/libmonocypher.a $(DEP)/host/libplist.a $(DEP)/host/libspeexdsp.a
FT_LIB := $(DEP)/host/libfreetype.a
HB_LIB := $(DEP)/hb/libharfbuzz.a
SB_LIB := $(DEP)/sheen/libsheenbidi.a
DEPS_RUNNER := $(APP)/tools/build-native-deps.py
DEPS_ARGS := --app "$(APP)" --third-party "$(TLS_DIR)" --output "$(DEP)"

# Calls the shim takes over (see host_shim.c for what each one does).
WRAPS := open open64 openat fopen fopen64 freopen stat lstat stat64 lstat64 access faccessat opendir mkdir rmdir unlink unlinkat \
  rename renameat chmod chown lchown truncate statvfs statfs readlink realpath symlink link creat utime utimes \
  utimensat fstatat mkdirat inotify_add_watch glob mkstemp mkstemps mkostemp mkdtemp mkfifo chdir scandir \
  execv execve execvp execvpe execl execlp system popen pclose posix_spawn posix_spawnp \
  socket connect mq_open mq_unlink kill killpg reboot mount umount umount2 settimeofday clock_settime sethostname \
  lv_evdev_create
comma := ,
LDFLAGS := -pthread $(addprefix -Wl$(comma)--wrap=,$(WRAPS))

.PHONY: all sandbox
all: $(OUT)/mq_ui-preview $(OUT)/root/opt/diskos/bin/diskos-artdec $(OUT)/root/bin/sh sandbox

$(OUT)/mq_ui-preview: $(OBJS) $(HOST_LIBS) $(FT_LIB) $(HB_LIB) $(SB_LIB)
	$(HOSTCXX) $(LDFLAGS) -o $@ $(OBJS) $(SB_LIB) $(HB_LIB) $(FT_LIB) $(HOST_LIBS) $(SDL_LIBS) -lz -lcrypt -lm -lrt
	@echo "preview: $@"

# The artwork helper the UI starts for every cover (tools/diskos_artdec.c), built for this PC and linked with the
# same shim: it runs as a child of the preview and reads the sandbox's card.
$(OUT)/root/opt/diskos/bin/diskos-artdec: $(APP)/tools/diskos_artdec.c $(PV)/host_shim.c $(DEP)/host/libmbedcrypto.a
	mkdir -p $(dir $@) $(OUT)/obj/artdec
	$(HOSTCC) -O2 -g -std=gnu11 -D_GNU_SOURCE -DDISKOS_PREVIEW_HELPER -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -w -I$(APP) \
	  -I$(TLS_DIR)/mbedtls-3.6.7/include -I$(TLS_DIR)/mbedconfig -DMBEDTLS_CONFIG_FILE='"airplay_mbedtls_config.h"' \
	  $(addprefix -Wl$(comma)--wrap=,$(filter-out lv_evdev_create,$(WRAPS))) \
	  -o $@ $(APP)/tools/diskos_artdec.c $(PV)/host_shim.c $(DEP)/host/libmbedcrypto.a -lm -lpthread -lrt

$(OUT)/root/bin/sh: $(PV)/fake_sh.c
	mkdir -p $(dir $@)
	$(HOSTCC) -O1 -o $@ $<

# The sandbox: a fake card with a few tagged songs and generated covers, plus the files the UI reads at boot.
sandbox: $(OUT)/root/.preview-ready
.PHONY: sandbox
$(OUT)/root/.preview-ready: $(PV)/mksandbox.py
	python3 -I -B $(PV)/mksandbox.py "$(OUT)/root"
	touch $@

$(OUT)/obj/sqlite3.o: $(APP)/sqlite3.c
	mkdir -p $(dir $@)
	$(HOSTCC) $(SQLITE_CFLAGS) -c $< -o $@
$(OUT)/obj/preview/display.o: CFLAGS += $(SDL_CFLAGS)
# system.c has a host-renderer stub of ui_ota_idle for renderers without main.c; the preview links the real main.c.
$(OUT)/obj/system.o: CFLAGS += -UDISKOS_HOST
$(OUT)/obj/%.o: $(APP)/%.c
	mkdir -p $(dir $@)
	$(HOSTCC) $(CFLAGS) -c $< -o $@
$(filter %/indic_faces.o,$(OBJS)): $(APP)/indic_fonts.inc
$(filter %/fontft.o %/indic_faces.o %/indic_layout.o %/indic_rtl.o,$(OBJS)): | $(FT_LIB) $(SB_LIB)

$(FT_LIB):
	CC=$(HOSTCC) python3 $(DEPS_RUNNER) host freetype $(DEPS_ARGS)
$(DEP)/host/libmbedtls.a $(DEP)/host/libmbedx509.a $(DEP)/host/libmbedcrypto.a &:
	CC=$(HOSTCC) python3 $(DEPS_RUNNER) host mbedtls $(DEPS_ARGS)
$(DEP)/host/libmonocypher.a:
	CC=$(HOSTCC) python3 $(DEPS_RUNNER) host monocypher $(DEPS_ARGS)
$(DEP)/host/libplist.a:
	CC=$(HOSTCC) python3 $(DEPS_RUNNER) host libplist $(DEPS_ARGS)
$(DEP)/host/libspeexdsp.a:
	CC=$(HOSTCC) python3 $(DEPS_RUNNER) host speexdsp $(DEPS_ARGS)
$(HB_LIB): $(FT_LIB)
	HB_OUT=$(DEP)/hb CXX=$(HOSTCXX) FT_SRC=$(TLS_DIR)/freetype-2.13.3 sh $(TLS_DIR)/build-harfbuzz.sh host
$(SB_LIB):
	SB_OUT=$(DEP)/sheen CC=$(HOSTCC) sh $(TLS_DIR)/build-sheenbidi.sh host

-include $(OBJS:.o=.d)

# ---- running it ----
SCREEN ?= home
SHOTS  ?= $(APP)/../docs/assets/preview
PREFIX ?= shot
.PHONY: run shots
run: all
	python3 -I -B $(PV)/mksandbox.py "$(OUT)/root" >/dev/null
	DISKOS_PREVIEW_ROOT="$(OUT)/root" $(OUT)/mq_ui-preview $(SCREEN); \
	  echo "preview log: $(OUT)/root/usr/data/diskos_boot.log"
shots: all
	sh $(PV)/shots.sh "$(OUT)" "$(SHOTS)" "$(PREFIX)" $(SCREENS)
