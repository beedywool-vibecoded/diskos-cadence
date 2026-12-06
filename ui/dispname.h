/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* What the Disc shows for a song's name (owner rule): never a file extension. A title that falls back to a file name
 * (an untagged file, a stock-scanner row, the player's own report) loses its audio extension wherever it is shown.
 * Pure string work: no I/O, safe on any thread. */
#ifndef DISKOS_DISPNAME_H
#define DISKOS_DISPNAME_H
#include <stddef.h>
/* the audio extension at the end of name (".mp3", ".FLAC"...), or NULL; never the whole name (".mp3" alone stays) */
const char *dn_audio_ext(const char *name);
/* strip that extension in place (and the spaces before it); 1 = something was cut */
int dn_strip_audio_ext(char *s);
/* out = in without its audio extension (out may be in) */
void dn_copy(char *out, size_t cap, const char *in);
#endif
