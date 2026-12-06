/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#ifndef PLAYGATE_H
#define PLAYGATE_H
/* Is sound really playing? The gate in front of an update's Install and the automatic download (system.c).
 * Pure logic, host-tested (tests/playgate_test.c).
 *
 * The UI's own play state decides first: it covers every source (the local player with the play key's prediction,
 * Cadence, the Bluetooth DAC, AirPlay / Cast). When the UI shows a song paused, nothing is playing, whatever ALSA says:
 * on the Disc a paused stock player (or the Bluetooth sink) can keep a playback substream RUNNING. Only when the UI
 * knows of nothing loaded does an ALSA substream count, and then only RUNNING with hw_ptr or appl_ptr moving between
 * two reads (a few hundred ms apart). */

#define PG_SUB_MAX 8
typedef struct {
    char path[96];                      /* the status file it was read from (the log names it) */
    int running;                        /* "state: RUNNING" */
    unsigned long hw_ptr, appl_ptr;
} pg_sub_t;

typedef enum { PG_IDLE = 0, PG_UI = 1, PG_PCM = 2 } pg_reason_t;

/* parse one /proc/asound/cardN/pcmMp/subK/status text; 1 when it had a state line */
int pg_parse_status(const char *text, pg_sub_t *out);

/* ui_playing: the play state the UI shows; ui_paused: the UI shows something loaded and paused.
 * before / after: the substreams read about 200 ms apart (before may be NULL / 0: no earlier read, nothing counts).
 * *which: the index in after of the substream that moved (PG_PCM), else -1. */
pg_reason_t pg_decide(int ui_playing, int ui_paused, const pg_sub_t *before, int nbefore,
                      const pg_sub_t *after, int nafter, int *which);

/* "ui", "pcm" or "idle" */
const char *pg_reason_name(pg_reason_t r);
#endif
