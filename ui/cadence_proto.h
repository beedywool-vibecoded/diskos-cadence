/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Cadence on the Disc: the protocol's pure parts (docs/CADENCE.md; the server's docs/linked-devices.md is the source of truth).
 * No LVGL, no sockets, no threads: JSON field reading, NDJSON records, the SSE line parser, HTTP head and chunked
 * decoding, URL handling, path safety, the card index (index.tsv), the manifest diff, play records and the offline play
 * queue file. Everything here is bounded and unit-tested (tests/cadence_test.c). */
#ifndef DISKOS_CADENCE_PROTO_H
#define DISKOS_CADENCE_PROTO_H
#include <stddef.h>
#include <stdint.h>

#define CAD_API_VERSION 1           /* /api/device/v1 */
#define CAD_CLIENT_VERSION 1        /* this client's version, compared with hello.minClient */
#define CAD_KEY_MAX 320             /* "<source>:<id>", at most 300 bytes per the protocol */
#define CAD_TXT 192
#define CAD_PATH_MAX 512

/* ---- JSON (one object, read in place; no allocation) ----
 * A value is found by key at the top level of an object (nested values are skipped correctly). Strings are unescaped
 * into the caller's buffer (\uXXXX and surrogate pairs to UTF-8), cut at cap - 1 bytes on a character boundary. */
typedef struct { const char *p; size_t n; } cad_span;
int  cad_json_find(const char *js, size_t n, const char *key, cad_span *val);   /* 1 found */
int  cad_json_str(const char *js, size_t n, const char *key, char *out, size_t cap);   /* 1 found as a string */
int  cad_json_unescape(cad_span s, char *out, size_t cap);   /* s = a quoted string token; 1 ok */
int64_t cad_json_int(const char *js, size_t n, const char *key, int64_t def);
double  cad_json_num(const char *js, size_t n, const char *key, double def);
int  cad_json_bool(const char *js, size_t n, const char *key, int def);   /* true/false, or a number != 0 */
int  cad_json_is_null(cad_span v);
/* Iterate an array value: cb gets each element's span (strings with their quotes). cb returns 0 to stop.
 * Returns the number of elements visited, -1 if v is not an array. */
int  cad_json_array(cad_span v, int (*cb)(void *ctx, cad_span el, int index), void *ctx);
/* JSON string escaping for building bodies: writes "..." (with the quotes); returns bytes written or -1 when cap is
 * too small (out is then empty). */
int  cad_json_quote(char *out, size_t cap, const char *s);

/* ---- answers ---- */
typedef struct {
    int api, min_client, rotate, discord_linked, plays_batch, page_max;
    int64_t now;
    int device_id;
    char device_name[96], account_name[96], account_hash[24], server_name[48], revision[48];
    char library_cursor[64], manifest_etag[96];
    /* settings (hello.settings) */
    int remote_enabled, remote_volume_max, remote_allow_play, discord_show;
    cad_span sync_picks_v, sync_playlists_v;   /* the arrays, pointing into the parsed body */
    char sync_mode[16];             /* liked | everything | picks | off */
    char sync_folder[96];           /* settings.sync.folder: where synced music goes on the card ("Cadence") */
    char device_icon[32];
    int sync_liked, sync_everything, sync_wifi_only, sync_charging_only, sync_playlists, sync_picks;
    int64_t sync_cap_bytes, sync_keep_free;
} cad_hello;
int cad_parse_hello(const char *js, size_t n, cad_hello *h);   /* 1 ok (api present) */
typedef struct { char device_code[160], user_code[24], verify_url[300]; int expires_in, interval; int64_t now; } cad_link_start;
int cad_parse_link_start(const char *js, size_t n, cad_link_start *s);
typedef struct { char token[160]; int device_id; char device_name[96], account_name[96], account_hash[24]; int64_t now; } cad_link_ok;
int cad_parse_link_ok(const char *js, size_t n, cad_link_ok *o);
/* the kit's error shape { detail, code }; either may be empty */
void cad_parse_error(const char *js, size_t n, char *code, size_t ccap, char *detail, size_t dcap);

/* ---- NDJSON records (library/changes and sync/manifest) ---- */
typedef enum {
    CR_UNKNOWN = 0, CR_SONG, CR_ALBUM, CR_ARTIST, CR_PLAYLIST, CR_LIKES, CR_DEL, CR_PAGE,
    CR_HEAD, CR_FILE, CR_COVER, CR_SKIP, CR_KEEP, CR_END, CR_ITEM
} cad_rec_type;
typedef struct {
    cad_rec_type t;
    int64_t seq;
    char key[CAD_KEY_MAX];
    char title[CAD_TXT], artist[CAD_TXT], album[CAD_TXT], album_artist[CAD_TXT], name[CAD_TXT];
    char album_key[64], artist_key[64], genre[64], mode[16], fmt[16], art[128], kind[16], rev[64], reason[24];
    int track, disc, year, liked, plays, count, more, keep, size_exact;
    double dur;
    int64_t size, added, updated, now, total, cap_bytes, bytes, liked_at;
    char cursor[64], etag[96], sha256[72], folder[96];
    char path[CAD_PATH_MAX], cover[CAD_PATH_MAX];
    cad_span songs;   /* playlist / likes: the "songs" array, pointing into the parsed line (valid while it lives) */
} cad_rec;
int cad_parse_record(const char *line, size_t n, cad_rec *r);   /* 1 parsed (t may be CR_UNKNOWN: ignore it) */
/* Split a byte stream into lines without holding more than max bytes per line. Lines longer than max are dropped
 * whole (the callback sees them with truncated = 1, empty). */
typedef struct {
    char *buf; size_t len, cap, max;
    int overflow;
    int (*line)(void *ctx, char *line, size_t n, int truncated);   /* return < 0 to stop */
    void *ctx;
} cad_lines;
int  cad_lines_init(cad_lines *l, size_t max, int (*line)(void *, char *, size_t, int), void *ctx);
int  cad_lines_feed(cad_lines *l, const char *p, size_t n);   /* < 0 = stopped by the callback or out of memory */
int  cad_lines_end(cad_lines *l);                             /* a last line without its newline */
void cad_lines_free(cad_lines *l);

/* ---- Server-Sent Events ---- */
typedef struct {
    char event[48];
    char *data; size_t dlen, dcap;
    char line[1024]; size_t llen; int lskip;   /* a field line longer than line[] is a data line streamed in */
    int (*dispatch)(void *ctx, const char *event, const char *data, size_t n);   /* < 0 = stop */
    void *ctx;
    int64_t last_byte_ms;
} cad_sse;
int  cad_sse_init(cad_sse *s, size_t data_cap, int (*dispatch)(void *, const char *, const char *, size_t), void *ctx);
int  cad_sse_feed(cad_sse *s, const char *p, size_t n);
void cad_sse_free(cad_sse *s);

/* ---- commands on the live stream (8.3) ---- */
typedef enum { CC_NONE = 0, CC_PAUSE, CC_RESUME, CC_TOGGLE, CC_NEXT, CC_PREV, CC_SEEK, CC_VOLUME, CC_PLAY, CC_PLAYSONG,
               CC_PLAYLIST, CC_QUEUE, CC_MODE } cad_cmd_kind;
#define CAD_QUEUE_MAX 100
typedef struct {
    cad_cmd_kind kind;
    char id[64], list[CAD_KEY_MAX];
    double position;          /* seconds; seek / play / playSong */
    int level, step, has_level, index, playing, shuffle, mode, queue_end;
    int nkeys;
    char (*keys)[CAD_KEY_MAX];   /* caller's buffer of CAD_QUEUE_MAX keys (play.state.queue / queue.keys) */
} cad_cmd;
int cad_parse_command(const char *js, size_t n, cad_cmd *c);   /* 1 = a known kind */
/* "<source>:<id>" from a queue item { id, source }: 1 ok, 0 = a song the Disc can't play (device/local/together) */
int cad_item_key(const char *js, size_t n, char *key, size_t cap);

/* ---- HTTP/1.1 ---- */
typedef struct {
    int https, port;
    char host[256];
    char prefix[256];         /* the path the user gave before /api, without a trailing slash ("" or "/cadence") */
} cad_url;
int cad_url_parse(const char *in, cad_url *u);   /* "cadence.example", "https://h:8443/x", "http://192.168.1.5:3000": 1 ok */
int cad_url_format(const cad_url *u, char *out, size_t cap);
int cad_host_is_private(const char *host);       /* a literal RFC 1918 / loopback / link-local IPv4 or ::1, or "localhost" */
int cad_urlenc(const char *s, char *out, size_t cap);   /* percent-encode for a path segment or query value */
typedef struct {
    int status, chunked, keep_alive, has_length;
    int64_t content_length, range_start, range_total;
    int retry_after;
    char etag[128], content_type[96], repr_digest[128], date[64], x_rev[96], code[48];
    char retry_date[64];      /* Retry-After as an HTTP date (retry_after is then worked out against Date) */
} cad_resp;
/* Parse "HTTP/1.1 200 OK\r\nName: value\r\n...\r\n\r\n" (head = up to and including the blank line). 1 ok */
int cad_http_parse_head(const char *head, size_t n, cad_resp *r);
int64_t cad_http_date_ms(const char *date);      /* RFC 7231 IMF-fixdate to Unix ms, -1 if not one */
typedef struct { int state; uint64_t left; int done; char hex[20]; int hl; } cad_chunked;
/* Feed raw chunked bytes; decoded payload bytes are passed to out(). Returns < 0 on a framing error or when out()
 * returns < 0; done is set after the last chunk. */
int cad_chunked_feed(cad_chunked *c, const char *p, size_t n, int (*out)(void *, const char *, size_t), void *ctx);
/* Repr-Digest "sha-256=:<base64>:" -> 32 bytes. 1 ok */
int cad_repr_digest_sha256(const char *hdr, unsigned char out[32]);
int cad_base64_decode(const char *in, size_t n, unsigned char *out, size_t cap);   /* bytes written, -1 bad */
void cad_hex(const unsigned char *in, size_t n, char *out);   /* out: 2n + 1 */

/* ---- paths on the card (7.1) ---- */
/* A manifest path is accepted only when: relative, starts with "Cadence/", no "..", no empty, "." or dot-led
 * components, no backslash or FAT-forbidden character, no control byte, each component <= 80 bytes, whole <= 240. */
int cad_path_ok(const char *rel);                         /* cad_path_in(rel, "Cadence") */
int cad_path_safe(const char *rel);                       /* the rules without the folder (an index line) */
int cad_folder_ok(const char *folder);                    /* sync.folder: 1 to 3 safe parts, never a dot-led one */
int cad_path_in(const char *rel, const char *folder);     /* safe and under folder/ */

/* ---- the card index: Cadence/.cadence/index.tsv (7.5) ---- */
typedef struct { char key[CAD_KEY_MAX], rev[64], path[CAD_PATH_MAX], fp[72]; int64_t size, written; } cad_idx_ent;
typedef struct {
    char server[160], account[24];
    cad_idx_ent *e; int n, cap;
} cad_index;
int  cad_index_load(cad_index *ix, const char *file);    /* 1 read, 0 absent (empty index), -1 error */
int  cad_index_save(const cad_index *ix, const char *file);   /* tmp + fsync + rename; 0 ok */
/* The journal beside it (index.tsv.log): one line per file written or deleted during a pass, appended with fsync, so a
 * power cut never leaves a written file unknown; replayed by cad_index_replay and folded in by the next save. */
int  cad_index_journal(const char *file, const cad_idx_ent *e, int deleted);   /* 0 ok */
int  cad_index_replay(cad_index *ix, const char *file);   /* lines applied */
int  cad_index_find_key(const cad_index *ix, const char *key);   /* entry index, -1 */
int  cad_index_find_path(const cad_index *ix, const char *path); /* by path relative to the card root, -1 */
int  cad_index_put(cad_index *ix, const cad_idx_ent *e);   /* add or replace by key; 0 ok */
void cad_index_del(cad_index *ix, int i);
void cad_index_free(cad_index *ix);

/* ---- the manifest diff (7.4) ---- */
typedef struct { char key[CAD_KEY_MAX], rev[64], path[CAD_PATH_MAX], sha256[72]; int64_t size; int size_exact; } cad_mfile;
typedef struct {
    int *add; int nadd;        /* indexes into the manifest's files, in manifest order */
    int *remove; int nremove;  /* indexes into the index */
    int *move; int nmove;      /* same key and rev, but the manifest gives a new path: indexes into files */
    int keep;
    int64_t add_bytes, remove_bytes;
} cad_diff;
/* have_size(path) returns the size of the file on the card, -1 when missing. keep_keys are the manifest's "keep" lines
 * (a disconnected source: never removed). Removals happen only when complete is set. Returns 0 ok, -1 no memory. */
int  cad_manifest_diff(const cad_index *ix, const cad_mfile *files, int nfiles, const char *const *keep_keys, int nkeep,
                       int complete, int64_t (*have_size)(void *, const char *), void *ctx, cad_diff *d);
void cad_diff_free(cad_diff *d);
/* trim the add list from its end until add_bytes - remove_bytes fits in budget; returns how many were dropped */
int  cad_diff_fit(cad_diff *d, const cad_mfile *files, int64_t budget);

/* ---- play records and the offline queue (9.2, 9.4) ---- */
typedef struct {
    char id[72], key[CAD_KEY_MAX], title[CAD_TXT], artist[CAD_TXT], album[CAD_TXT], art[160];
    char end[12], via[8], clock[12], boot[40];
    int64_t at, mono;          /* at = Unix ms (as known at the time), mono = CLOCK_MONOTONIC ms at the start */
    double listened, length;   /* seconds */
} cad_play;
int  cad_play_json(const cad_play *p, char *out, size_t cap);   /* one line, no newline; bytes or -1 */
int  cad_play_parse(const char *line, size_t n, cad_play *p);   /* 1 ok (a torn line is refused) */
int  cad_queue_append(const char *file, const cad_play *p);     /* O_APPEND + fsync; 0 ok */
int  cad_queue_count(const char *file);                         /* complete lines */
/* read up to max complete plays from the start; returns the count read (torn or bad lines are skipped and counted
 * in *skipped so the pop drops them too) */
int  cad_queue_peek(const char *file, cad_play *out, int max, int *lines_used);
int  cad_queue_pop(const char *file, int lines);                /* drop the first n lines (tmp + fsync + rename); 0 ok */
int  cad_queue_trim(const char *file, int max_lines);           /* keep the newest max_lines; returns dropped */
/* the batch body { "plays": [ ... ] } for n plays; bytes or -1 */
int  cad_plays_body(const cad_play *p, int n, char *out, size_t cap);
/* "local:<artist>|<album>|<title>", lower-cased ASCII, spaces squeezed (Q3) */
void cad_local_key(const char *artist, const char *album, const char *title, char *out, size_t cap);
/* a play counts in Cadence's rule: longer than 30 s, heard half or 4 minutes */
int  cad_play_counts(double listened, double length);

/* ---- clock (3.5) ---- */
typedef struct { int64_t off[10]; int rtt[10]; int n, next; int64_t best; int have; } cad_clock;
void cad_clock_sample(cad_clock *c, int64_t server_ms, int64_t local_before_ms, int64_t local_after_ms);
int  cad_clock_offset(const cad_clock *c, int64_t *off);   /* 1 = have a measured offset */

/* exponential backoff with full jitter: random in [0, min(cap, base * 2^n)] (rnd in [0,1)) */
int64_t cad_backoff_ms(int n, int64_t base, int64_t cap, double rnd);

/* ---- player state report (8.4) ---- */
typedef struct {
    char key[CAD_KEY_MAX], title[CAD_TXT], artist[CAD_TXT], album[CAD_TXT], art[160], cover_hash[72];
    double duration;
} cad_qitem;
typedef struct {
    int have, index, playing, n;
    double position;
    const cad_qitem *queue;
    int volume, battery, charging;
    int64_t free_bytes, total_bytes, cadence_bytes;
    const char *sync_state; int sync_have, sync_total;
    const char *device_id;        /* "disc-<id>" for local files */
    const char *device_name;
} cad_state;
int cad_state_json(const cad_state *s, char *out, size_t cap);   /* bytes or -1 */

/* ---- progressive streaming (the Disc's side of 5.4) ---- */
/* Where the bytes must reach (absolute offset) before the player may (re)start at pos_byte: lead_s of audio ahead
 * always, and when the download is slower than 1.25 x the audio's byte rate, enough that it never catches up with
 * the player before the end. total <= 0 (unknown length) assumes 40 KB/s audio; rate_Bps <= 0 (not measured yet)
 * asks for twice the lead. Never beyond total. */
int64_t cad_stream_need(int64_t total, double dur_s, double rate_Bps, int64_t pos_byte, double lead_s);
/* the byte offset of a time in a song of total bytes and dur_s seconds (linear: CBR, or close enough to ask a range) */
int64_t cad_stream_byte_at(int64_t total, double dur_s, double t_s);
/* A file name for the stream cache the stock player can show if it ever does: "<title> - <artist> [<tag>].<ext>",
 * FAT-safe (no \ / : * ? " < > | or control characters, no leading/trailing dots or spaces), cut on a UTF-8 boundary
 * to fit 120 bytes. tag keeps names unique. Returns the length. */
int cad_stream_name(const char *title, const char *artist, const char *tag, const char *ext, char *out, size_t cap);
/* byte ranges held by a partly downloaded file (sorted, merged) */
#define CAD_RANGES_MAX 8
typedef struct { int64_t a[CAD_RANGES_MAX], b[CAD_RANGES_MAX]; int n; } cad_ranges;
void cad_ranges_add(cad_ranges *r, int64_t a, int64_t b);           /* [a, b) */
int64_t cad_ranges_end_from(const cad_ranges *r, int64_t at);       /* end of the held run containing at, else at */
/* the next gap to fetch: the first at or after at, else the first from 0; 0 = none below total. *to = gap end */
int cad_ranges_gap(const cad_ranges *r, int64_t at, int64_t total, int64_t *from, int64_t *to);

/* ---- the end of a queued song (cadence_play.c), from several signals ---- */
typedef struct {
    long dur_ms;              /* the song's length (catalog, else the player's) */
    long max_pos_ms;          /* the furthest position seen for this item */
    long pos_ms;              /* the latest position */
    int  playing;             /* the player plays (position moving) */
    int  have_track, ours;    /* the player reports a track, and it is this item's file */
    long idle_ms;             /* how long it has not been playing */
    long played_ms;           /* wall-clock time it spent playing since this item started */
    int  user_paused;         /* the person paused it on the Disc or remotely */
} cad_end_in;
enum { CAD_END_NO = 0, CAD_END_NEAR_END, CAD_END_STOPPED, CAD_END_GONE, CAD_END_CLOCK };
/* why the song is over (CAD_END_*), or CAD_END_NO. A pause in the middle is never an end. */
int cad_end_check(const cad_end_in *in);
const char *cad_end_name(int why);
#endif
