/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#ifndef DISKOS_VERSION_H
#define DISKOS_VERSION_H
/* The upstream diskOS release this fork is based on (shown in Settings > Device > Device Info, AirPlay identity). */
#define DISKOS_VERSION "1.2.3"
/* This fork's own release (diskos-cadence). It is the version over-the-air updates compare and sign: strict N.N.N,
 * released on GitHub as tag dc-<CADENCE_VERSION> with a manifest carrying the same version and CADENCE_EPOCH.
 * tools/ota-release.sh reads both from here and checks the built mq_ui carries them (CADENCE_RELEASE_MARKER).
 * Every release: bump CADENCE_VERSION and add 1 to CADENCE_EPOCH (docs/OTA.md). */
#define CADENCE_VERSION "1.0.2"
#define CADENCE_EPOCH 3
#define CADENCE_TAG_PREFIX "dc-"
#define CADENCE_STR_(x) #x
#define CADENCE_STR(x) CADENCE_STR_(x)
#define CADENCE_RELEASE_MARKER "diskos-cadence-release version=" CADENCE_VERSION " epoch=" CADENCE_STR(CADENCE_EPOCH) ";"
/* What the Device Info row and the update texts show: "1.2.3 · Cadence 1.0.0". */
#define CADENCE_DISPLAY DISKOS_VERSION " \xC2\xB7 Cadence " CADENCE_VERSION
#endif
