/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#ifndef PLAYSTATE_H
#define PLAYSTATE_H

/* Pure play/pause inference from the player's position samples. The raw A2 'state' field is
 * unreliable (reports 0 while playing), so play/pause is derived from whether the reported
 * position is advancing. Kept pure + dependency-free so it is unit-tested off-device and used as
 * ONE source of truth (the main-loop transport glyph + g_playing for routing/lastfm). */
typedef struct {
    long     last_pos_ms;   /* last observed position; -1 = no observation yet */
    unsigned change_tick;   /* monotonic tick at the last position ADVANCE */
} playstate_t;

/* reset to "no track / no observation" (e.g. on player reconnect). */
void playstate_reset(playstate_t *ps);

/* Return 1 if the track is playing. Call once per sample.
 *   have_track  : 0 -> not playing (and resets the observation).
 *   position_ms : the player's reported position.
 *   now_tick    : a monotonic millisecond tick (wrap-safe; e.g. lv_tick_get()).
 *   grace_ms    : still "playing" for this long after the last advance (absorbs a missed tick).
 *   max_adv_ms  : a forward jump larger than this is treated as a SEEK, not playback (0 = disabled,
 *                 i.e. any positive change counts - matches the pre-extraction behavior). A BACKWARD
 *                 jump never counts as advancing, regardless of max_adv_ms. */
int playstate_playing(playstate_t *ps, int have_track, long position_ms,
                      unsigned now_tick, unsigned grace_ms, unsigned max_adv_ms);

typedef struct {
    unsigned active, landed, sent_tick, landing_tick, pos_seq;
} playstate_seek_t;

/* Notify only after a successful local seek; never turn a paused seek into play. */
void playstate_seek_sent(playstate_seek_t *s, unsigned now, unsigned pos_seq,
                         int was_playing);
/* pos_seq changes only on a fresh position report, not on metadata updates. */
int playstate_seek_playing(playstate_t *ps, playstate_seek_t *s,
                           int have_track, long position_ms, unsigned pos_seq,
                           unsigned now, unsigned grace_ms, unsigned max_adv_ms);

/* ---- what the play key shows (the one play state for the glyphs and Cover only) ----
 * The inference above lags a pause by its grace (1.6 s). A toggle the Disc knows about (a tap on a play key, or the Disc's
 * own play/pause key, which the stock player acts on by itself) predicts the opposite of what was shown, at once; a newer
 * complete a2 report of the player (state 0 playing, 1 paused, 2 stopped) then confirms or corrects the prediction and is
 * held until the inference catches up. Pure: no clock, no I/O (tests/playstate_test.c). */
#define PPT_HINT_MS     2200u   /* a prediction with no report: trusted this long (exceeds the inference's grace) */
#define PPT_DISAGREE_MS  300u   /* a report saying the toggle did not happen counts only once the player had this long */
#define PPT_REPORT_MS   2500u   /* a report's verdict is held this long at most, or until the inference agrees */
typedef struct {
    int hint;                   /* -1 none, else the predicted state (1 playing) */
    unsigned hint_at;           /* when the toggle was made */
    unsigned serial;            /* the a2 report serial at that moment */
    int rep;                    /* -1 none, else what a newer report said */
    unsigned rep_until, rep_serial;
} pptruth_t;
void ppt_init(pptruth_t *t);
/* a toggle was sent or the Disc's key was pressed: predict !shown */
void ppt_toggle(pptruth_t *t, int shown, unsigned now, unsigned a2_serial);
/* inferred: the position-based state; a2_valid: the report belongs to the current player and track; a2_state its state */
int  ppt_effective(pptruth_t *t, int inferred, unsigned now, int a2_valid, unsigned a2_serial, int a2_state);

/* ---- a song that is loading (tap -> first audio): the loader in the play key ----
 * loadvis: the kit's timing (design.md "Loading"): nothing for 300 ms, then at least 500 ms once shown.
 * firstaudio: after a play request, the first position report that proves audio comes out of the new song: the track
 * changed (or started again, or nothing was playing), then a fresh position frame that advances (or a first one in the
 * first 3 s). */
#define LOAD_DELAY_MS 300u
#define LOAD_MIN_MS   500u
typedef struct { int pending, shown; unsigned since, shown_at; } loadvis_t;
int loadvis_step(loadvis_t *v, int pending, unsigned now);   /* 1 = the loader shows */

typedef struct { int have_track; unsigned long long token; long pos_ms; unsigned pos_seq; } fa_obs;
typedef struct {
    int active, moved, have_last;
    unsigned long long token0; long pos0;
    unsigned last_seq; long last_pos;
    int song_new;                /* set by fa_step when the player first reports another song (the caller clears it) */
    int song_seen;
} firstaudio_t;
/* pre: the state when the request was sent; was_playing: the play state then */
void fa_begin(firstaudio_t *f, const fa_obs *pre, int was_playing);
int  fa_step(firstaudio_t *f, const fa_obs *o);              /* 1 once, when the first audio is proven */

/* One play's time split, for the log: every stamp in ms after the tap, 0 = not seen (song: the player reported the new
 * song, the nearest the UI sees to the stock player's [START]; cover: the UI asked for the song's cover, so its decoder
 * ran from there, alongside the player). preamble: 1 = 0666/0657 went before the play. Writes the line without the
 * newline; returns its length. */
typedef struct { unsigned sent, song, cover, audio; int preamble; } play_split_t;
int play_split_line(char *buf, unsigned cap, const char *kind, const play_split_t *s);

#endif
