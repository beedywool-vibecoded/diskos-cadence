/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Cadence on the Disc: link, browse, stream, sync, remote control, play history and Discord presence through the
 * owner's Cadence server (docs/CADENCE.md, the server's docs/linked-devices.md).
 *
 * Threads (all network and card work is off the LVGL thread, at the lowest CPU and disk priority):
 *   net   REST: link, hello, library deltas, plays, state, acks, settings
 *   live  the Server-Sent Events stream (remote commands), reconnecting with backoff
 *   dl    stream downloads into the card's stream cache (one at a time: the current song, then the next)
 *   sync  the offline sync pass into /tmp/sdcard/Cadence
 * The UI thread runs cadence_tick(): it drains the mailboxes, owns the Cadence play queue (cadence_play.c), the play
 * tracker and every player command. Workers only publish into mutex-guarded mailboxes and call ui_notify(). */
#ifndef DISKOS_CADENCE_H
#define DISKOS_CADENCE_H
#include "cadence_proto.h"
#include <stdint.h>

#ifndef CADENCE_DATA_DIR
#define CADENCE_DATA_DIR  "/usr/data/cadence"
#endif
#ifndef CADENCE_SD_ROOT
#define CADENCE_SD_ROOT   "/tmp/sdcard"
#endif
#define CADENCE_MUSIC_DIR CADENCE_SD_ROOT "/Cadence"
#define CADENCE_INDEX     CADENCE_MUSIC_DIR "/.cadence/index.tsv"
#define CADENCE_CACHE_DIR CADENCE_SD_ROOT "/.diskos/cadence"
#define CADENCE_STREAM_DIR CADENCE_CACHE_DIR "/stream"
#define CADENCE_INCOMING_DIR CADENCE_CACHE_DIR "/incoming"

enum { CAD_LINK_NONE = 0, CAD_LINK_CHECKING, CAD_LINK_CODE, CAD_LINK_DONE, CAD_LINK_FAILED };
enum { CAD_SYNC_IDLE = 0, CAD_SYNC_RUNNING, CAD_SYNC_DONE, CAD_SYNC_PARTIAL, CAD_SYNC_FAILED };
typedef struct {
    int linked, link_phase, online, live, wifi, card;
    char server[200], device_name[96], account_name[96];
    char user_code[24], verify_url[300], link_error[160];
    int library_songs, library_busy;
    int64_t library_updated;          /* Unix ms of the last delta */
    /* sync */
    int sync_state, sync_done, sync_total, sync_failed, sync_have;
    int64_t sync_bytes_done, sync_bytes_total, sync_last;
    char sync_note[160], sync_folder[96];   /* sync_folder: settings.sync.folder ("Cadence"), set in Cadence */
    int sync_mode, sync_playlists, sync_picks, sync_charging_only, sync_other_account;
    int64_t sync_cap;
    /* settings */
    int discord_show, discord_linked, remote_on, remote_volume_max, report_local, allow_http;
    int plays_queued, plays_other;
    /* streaming */
    char stream_key[CAD_KEY_MAX]; int stream_pct;
} cadence_status;

void cadence_init(void);             /* main.c startup, UI thread */
void cadence_tick(void);             /* UI thread, about every 250 ms */
void cadence_status_get(cadence_status *s);
int  cadence_linked(void);

/* linking (UI thread) */
void cadence_link_begin(const char *server);              /* "Get a code" (linked-devices.md 3: the code is typed in Cadence) */
void cadence_link_cancel(void);
void cadence_unlink(void);
/* settings (UI thread). Show on Discord, remote control and its volume limit are per-device settings changed in Cadence
 * (Settings > Linked devices): linked-devices.md gives a device no call to change them, so the Disc shows them read-only. */
void cadence_set_report_local(int on);
enum { CAD_MODE_LIKED = 0, CAD_MODE_EVERYTHING, CAD_MODE_PICKED, CAD_MODE_OFF };
void cadence_set_sync_mode(int mode, int64_t cap_bytes);
void cadence_pick(const char *key, int add);              /* "Download to Disc" for a song, album (al:) or artist (ar:) */
int  cadence_picked(const char *key);                     /* 1 = in sync.picks (as Cadence said last) */
void cadence_set_allow_http(int on);                      /* "Allow unencrypted (LAN only)" */
void cadence_sync_adopt(void);                            /* "Use this card" on a card from another account */
void cadence_plays_other(int send);                       /* the old account's queued plays: 1 send here, 0 delete */
void cadence_live_want(int screen_open, int playing, int screen_on);   /* UI tick: when the live stream stays open */
void cadence_sync_now(void);
void cadence_refresh(void);           /* hello + library delta now (a Cadence screen opened) */

/* ---- for cadence_play.c (UI thread) and the workers ---- */
/* the card path of a synced song, "" when not on the card (index.tsv, in memory) */
int  cadence_synced_path(const char *key, char *out, size_t cap);
int  cadence_scan_excluded(const char *abs_dir);           /* scanner.c: a folder of Cadence's synced songs */
int  cadence_scan_exclusion_dirs(char (*out)[CAD_PATH_MAX], int cap);   /* those folders, absolute */
int  cadence_key_for_path(const char *path, char *key, size_t cap);   /* synced or stream cache file -> key */
int  cadence_cover_for_path(const char *track, char *out, size_t cap); /* any thread: 1 = the song's server cover file */
int  cadence_cover_take_ready(char *track, size_t cap);
int  cadence_file_whole(const char *path);                 /* any thread: not a stream part still growing */   /* UI: 1 = a cover asked for above has landed */
int  cadence_local_cover(const char *path, char *hash, size_t cap);   /* UI: the Disc's own file's sidecar cover hash */
/* stream downloads: want = the song to fetch now (priority) and the next one, with their tags (the file's name) */
void cadence_stream_want(const char *now_key, const char *now_title, const char *now_artist,
                         const char *next_key, const char *next_title, const char *next_artist);
int  cadence_stream_ready(const char *key, char *path, size_t cap);   /* 1 = whole file on the card */
typedef struct {
    char path[CAD_PATH_MAX];
    int active, complete;            /* active: being fetched now */
    int64_t total, have_from0;       /* bytes; have_from0: held without a hole from the start */
    cad_ranges have;                 /* what is held (active only) */
    double rate;                     /* bytes a second of this download */
} cadence_stream_st;
int  cadence_stream_status(const char *key, cadence_stream_st *out);  /* 1 = a file (whole or part) exists */
void cadence_stream_seek(const char *key, int64_t byte);  /* the player needs this byte next (a seek beyond the part) */
int  cadence_stream_failed(const char *key, char *code, size_t cap);  /* 1 = the last try failed */
void cadence_prepare(const char *const *keys, int n);    /* POST songs/prepare (warm the server) */
void cadence_post_state(const char *json);                /* the next state report (latest wins) */
void cadence_post_ack(const char *id, int ok, const char *code);
void cadence_play_closed(const cad_play *p);              /* a finished play: into the offline queue */
int  cadence_live_up(void);
int  cadence_remote_volume_max(void);
int  cadence_remote_on(void);
int  cadence_report_local(void);
const char *cadence_device_tab(void);                     /* "disc-<id>" */
const char *cadence_device_name(void);
int  cadence_clock(int64_t *server_minus_mono);           /* 1 = a measured offset this boot */
const char *cadence_boot_id(void);
void cadence_toast(const char *msg);                      /* any thread: shown by the next tick */
/* from cadence_play.c (UI thread) */
void cadence_play_tick(void);
int  cadence_play_keys(const char *const *keys, int n, int start, double position, int playing);   /* 1 = taken */
int  cadence_play_active(void);                           /* the Cadence queue owns playback */
int  cadence_play_transport(int next);                    /* next/previous while it does; 1 = handled */
void cadence_play_note_toggle(void);
int  cadence_play_buffering(void);                        /* the song waits for its bytes (the theme's loader shows) */
int  cadence_play_loading(void);                          /* asked for and not yet taken by the player (the play key's loader) */
int  cadence_play_seek_hook(long ms);                     /* main.c ui_seek_to: 1 = deferred until the bytes are here */
typedef struct { char title[CAD_TXT], artist[CAD_TXT]; long dur_ms; int index; } cadence_row;
int  cadence_play_rows(cadence_row *out, int cap, int *more);   /* Up Next: the current song first; 0 = no queue */
int  cadence_play_jump(int index);                        /* 1 = that song starts */                      /* a play/pause tap (a pause is not a song's end) */
int  cadence_command_take(char *json, size_t cap);        /* the next live command for the UI thread, 1 = got one */
#endif
