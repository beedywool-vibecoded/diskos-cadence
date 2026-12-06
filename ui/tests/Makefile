# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 diskOS contributors
# Off-device host tests for diskOS pure-logic modules (arch#5 harness).
# Native x86-64 build with sanitizers + CFG_* paths pointed at a temp dir. Does NOT touch the
# device build (separate dir, separate Makefile). Run: make -C tests run
CC ?= cc
CFLAGS := -g -O1 -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
TDIR := /tmp/diskos_cfgtest
DEFS := -DCFG_PATH='"$(TDIR)/diskos.conf"' -DCFG_DIR='"$(TDIR)"' \
        -DLEGACY_CONF='"$(TDIR)/nolegacy1"' -DLEGACY_SWIPE='"$(TDIR)/nolegacy2"'

config_test: ../config.c config_test.c ../config.h
	$(CC) $(CFLAGS) $(DEFS) -I.. ../config.c config_test.c -o $@

playstate_test: ../playstate.c playstate_test.c ../playstate.h
	$(CC) $(CFLAGS) -I.. ../playstate.c playstate_test.c -o $@

m3_color_test: ../m3_color.c m3_color_test.c ../m3_color.h m3_color_vectors.h
	$(CC) $(CFLAGS) -I.. ../m3_color.c m3_color_test.c -lm -o $@

btsink_test: ../btsink_proto.c btsink_test.c ../btsink_proto.h
	$(CC) $(CFLAGS) -I.. ../btsink_proto.c btsink_test.c -o $@
m3_loader_test: m3_loader_test.c ../m3_loader_geom.h ../m3_loader_shapes.inc
	$(CC) $(CFLAGS) -I.. m3_loader_test.c -lm -o $@
cadence_test: ../cadence_proto.c ../dispname.c cadence_test.c ../cadence_proto.h ../dispname.h
	$(CC) $(CFLAGS) -I.. ../cadence_proto.c ../dispname.c cadence_test.c -o $@

playgate_test: ../playgate.c playgate_test.c ../playgate.h
	$(CC) $(CFLAGS) -I.. ../playgate.c playgate_test.c -o $@

gesture_test: ../gesture.c gesture_test.c ../gesture.h
	$(CC) $(CFLAGS) -I.. ../gesture.c gesture_test.c -lm -o $@

.PHONY: run clean
run: config_test playstate_test m3_color_test m3_loader_test cadence_test btsink_test playgate_test gesture_test
	./config_test
	@echo "--- playstate ---"
	./playstate_test
	@echo "--- m3_color ---"
	./m3_color_test
	@echo "--- m3_loader ---"
	./m3_loader_test
	@echo "--- cadence ---"
	./cadence_test
	@echo "--- btsink ---"
	./btsink_test
	@echo "--- playgate ---"
	./playgate_test
	@echo "--- gesture ---"
	./gesture_test

clean:
	rm -f config_test playstate_test m3_color_test m3_loader_test cadence_test btsink_test playgate_test gesture_test
