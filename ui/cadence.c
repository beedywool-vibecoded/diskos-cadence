/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Cadence on the Disc: the service (config, the net / live / dl / sync workers, the mailboxes). See cadence.h.
 *
 * Safety on the card: the only places written are CADENCE_MUSIC_DIR (synced songs, their covers and playlists, and
 * .cadence/index.tsv) and CADENCE_CACHE_DIR (catalog.db, incoming/, stream/); plus CADENCE_DATA_DIR on internal storage
 * (device.json, plays.jsonl). Every file is written as <name>.part / .tmp, fsynced and renamed, so a power cut leaves
 * either the old file or the new one. The SD write guard (sd_write_begin) is held only around a write, never across a
 * network read, so a USB export never waits for the network. A file is deleted only when the card index says Cadence
 * wrote it, its size still matches, and the manifest that dropped it was complete. */
#include "cadence.h"
#include "cadence_http.h"
#include "cadence_store.h"
#include "ui_wake.h"
#include "system.h"
#include "fwcaps.h"
#include "version.h"
#include <mbedtls/sha256.h>
#include <mbedtls/sha1.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

int  sd_write_begin(void); void sd_write_end(void);   /* main.c */
int  scanner_active(void);
int  power_charging(long *current_now, int *report);

#define CFG_FILE   CADENCE_DATA_DIR "/device.json"
#define PLAYS_FILE CADENCE_DATA_DIR "/plays.jsonl"
#define PLAYS_OTHER CADENCE_DATA_DIR "/plays.other.jsonl"
#define PLAYS_MAX  5000
#define STREAM_CAP (300LL * 1024 * 1024)
#define SYNC_FILES_MAX 20000
#define LOG(...) do{ fprintf(stderr, "cadence: " __VA_ARGS__); fputc('\n', stderr); }while(0)

/* ================================================================ shared state */
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;     /* net, live, dl, sync all wait on it with a timeout */
typedef struct {
    char server[200], token[160], device_name[96], account_name[96], account_hash[24];
    int device_id, discord_show, remote_on, report_local, sync_mode, allow_http, caps_sent;
    int64_t sync_cap;
} cad_cfg;
static cad_cfg g_cfg;                       /* guarded */
static cad_url g_url;                       /* guarded, from g_cfg.server */
static cadence_status g_st;                 /* guarded: what the screens show */
static atomic_int g_wifi, g_live_up, g_live_wanted, g_started;
static char g_boot[40];
static cad_clock g_clock;                   /* guarded: server - CLOCK_MONOTONIC */
static char g_tab[32];

/* net jobs */
enum { J_LINK_START = 1, J_LINK_POLL = 2, J_ROTATE = 4, J_HELLO = 8, J_LIBRARY = 16, J_SETTINGS = 32, J_PLAYS = 64,
       J_STATE = 128, J_ACK = 256, J_PREPARE = 512, J_UNLINK = 1024, J_PICKS = 2048, J_ART = 4096, J_LCOVER = 8192,
       J_COVER_UP = 16384 };
static unsigned g_jobs;                     /* guarded */
static char g_link_device_code[160];
static char *g_picks_have; static size_t g_picks_len;   /* sync.picks as Cadence said last: NUL-separated keys */
static char g_manifest_etag[96], g_done_etag[96];       /* hello's, and the one of the last complete pass */
static int64_t g_keep_free = 1000000000LL;
static int64_t g_link_next_poll, g_link_expires;
static int g_link_interval;
static char *g_state_json;                  /* latest state report (guarded, malloc) */
typedef struct { char id[64], code[24]; int ok; } ack_t;
static ack_t g_acks[8]; static int g_nacks;
static char g_prepare[3][CAD_KEY_MAX]; static int g_nprepare;
typedef struct { char key[CAD_KEY_MAX]; int add; } pick_t;
static pick_t g_picks[16]; static int g_npicks;
static int64_t g_next_hello, g_next_plays;
static int g_plays_fail;
static int64_t g_caps_free = -1;            /* guarded: the free space the last description said */
static char g_folder[96] = "Cadence";       /* guarded: settings.sync.folder, where synced music goes on the card */
static int64_t g_hold_until;                /* guarded: CLOCK_MONOTONIC ms; 429 Retry-After: no REST call before it */
/* covers on Now Playing: a streamed song's picture from the art endpoint, kept under CADENCE_ART_DIR by its ref */
#define CADENCE_ART_DIR CADENCE_CACHE_DIR "/art"
static char g_art_ref[128], g_art_track[512], g_art_ready[512];   /* guarded: wanted ref + its track; the track whose cover landed */
static char g_art_failed[128];
/* the Disc's own file playing: its sidecar JPEG cover for Discord (state coverHash, uploaded on coverMissing) */
typedef struct { char path[512], file[CAD_PATH_MAX], hash[72]; int state; } lcover_t;   /* state 0 none, 1 asked, 2 have, 3 none */
static lcover_t g_lc;                       /* guarded */
static char g_cover_missing[72];            /* guarded: what the last state answer asked for */
static char *g_state_last;                  /* guarded: the last state sent, sent again after a cover upload */
#define ETAG_FILE CADENCE_MUSIC_DIR "/.cadence/manifest.etag"
static int64_t file_size(const char *p);
enum { DL_OK = 0, DL_NET = -1, DL_GONE = -2, DL_CARD = -3, DL_FULL = -4, DL_DIGEST = -5, DL_WAIT = -6, DL_AUTH = -7, DL_STOP = -8 };
static int card_ready(void);
static int64_t card_free(void);
static int download(const char *path, const char *part, const char *expect_sha_hex, int (*cancel)(void *), void *cctx,
                    int (*progress)(int64_t, int64_t), char *ctype, size_t ccap, int *retry_after, char xrev[96]);

/* mailboxes to the UI thread */
#define CMD_SLOTS 8
static char *g_cmds[CMD_SLOTS]; static int g_cmd_head, g_cmd_n;
static char g_toasts[4][160]; static int g_toast_n;

/* the folders synced songs go to (now and before), left out of the Library's scan (owner decision): Cadence's songs
 * are browsed in Apps > Cadence only. Kept in CADENCE_DATA_DIR so a scan before the first hello still knows them. */
#define SCAN_EXCLUDE CADENCE_DATA_DIR "/scan_exclude.txt"
static int mkdirs(const char *path, int last_too);
static int write_file_atomic(const char *path, const char *data, size_t n, int mode);
static char g_excl[8][96]; static int g_nexcl, g_excl_loaded;
static void excl_load_locked(void){
    if(g_excl_loaded) return;
    g_excl_loaded = 1;
    FILE *f = fopen(SCAN_EXCLUDE, "r");
    char line[128];
    while(f && g_nexcl < 8 && fgets(line, sizeof line, f)){
        line[strcspn(line, "\r\n")] = 0;
        if(line[0] && !strstr(line, "..") && line[0] != '/') snprintf(g_excl[g_nexcl++], sizeof g_excl[0], "%s", line);
    }
    if(f) fclose(f);
}
static void excl_note_locked(const char *folder){
    excl_load_locked();
    if(!folder || !folder[0] || strstr(folder, "..") || folder[0] == '/') return;
    for(int i = 0; i < g_nexcl; i++) if(!strcmp(g_excl[i], folder)) return;
    if(g_nexcl == 8){ memmove(g_excl[0], g_excl[1], sizeof g_excl[0] * 7); g_nexcl = 7; }
    snprintf(g_excl[g_nexcl++], sizeof g_excl[0], "%s", folder);
    char b[8 * 100]; size_t o = 0;
    for(int i = 0; i < g_nexcl; i++) o += (size_t)snprintf(b + o, sizeof b - o, "%s\n", g_excl[i]);
    mkdirs(CADENCE_DATA_DIR, 1);
    write_file_atomic(SCAN_EXCLUDE, b, o, 0644);
}
/* scanner.c (its thread): 1 = this directory holds Cadence's synced songs, not the person's own */
int cadence_scan_excluded(const char *abs_dir){
    size_t rl = strlen(CADENCE_SD_ROOT);
    if(strncmp(abs_dir, CADENCE_SD_ROOT "/", rl + 1)) return 0;
    const char *rel = abs_dir + rl + 1;
    struct stat st;
    if(!strcmp(rel, "Cadence") && stat(CADENCE_MUSIC_DIR "/.cadence", &st) == 0) return 1;   /* the index's home */
    pthread_mutex_lock(&g_mu);
    excl_load_locked();
    int r = 0;
    for(int i = 0; i < g_nexcl && !r; i++) if(!strcasecmp(g_excl[i], rel)) r = 1;   /* FAT names: any case */
    pthread_mutex_unlock(&g_mu);
    return r;
}
int cadence_scan_exclusion_dirs(char (*out)[CAD_PATH_MAX], int cap){
    int n = 0;
    struct stat st;
    if(n < cap && stat(CADENCE_MUSIC_DIR "/.cadence", &st) == 0) snprintf(out[n++], CAD_PATH_MAX, "%s", CADENCE_MUSIC_DIR);
    pthread_mutex_lock(&g_mu);
    excl_load_locked();
    for(int i = 0; i < g_nexcl && n < cap; i++) if(strcasecmp(g_excl[i], "Cadence")) snprintf(out[n++], CAD_PATH_MAX, "%s/%s", CADENCE_SD_ROOT, g_excl[i]);
    pthread_mutex_unlock(&g_mu);
    return n;
}

/* the card index, in memory (guarded) */
static cad_index g_ix;
static int g_ix_loaded;

/* stream cache */
typedef struct { char key[CAD_KEY_MAX], file[160], etag[128]; int part; int64_t prefix; } smap_t;   /* part: still being fetched */
static smap_t *g_smap; static int g_smap_n, g_smap_cap;
static char g_want_now[CAD_KEY_MAX], g_want_next[CAD_KEY_MAX];
static char g_fail_key[CAD_KEY_MAX], g_fail_code[32];
static int64_t g_fail_at;

/* sync */
static int g_sync_req, g_sync_adopt;
int g_cadence_volmax = 90;
atomic_int g_cadence_rescan;                /* read by cadence_play.c: a pass changed the card */

static void wake(void){ pthread_cond_broadcast(&g_cv); }
static void sha1_hex(const char *s, char out[41]){
    unsigned char d[20];
    mbedtls_sha1((const unsigned char *)s, strlen(s), d);
    cad_hex(d, 20, out);
}
static int64_t now_ms(void){ struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static void lowest_priority(void){
    long tid = syscall(SYS_gettid);
    setpriority(PRIO_PROCESS, (id_t)tid, 19);
#ifdef SYS_ioprio_set
    syscall(SYS_ioprio_set, 1, (int)tid, 3 << 13);
#endif
}
void cadence_toast(const char *msg){
    pthread_mutex_lock(&g_mu);
    if(g_toast_n < 4) snprintf(g_toasts[g_toast_n++], sizeof g_toasts[0], "%s", msg);
    pthread_mutex_unlock(&g_mu);
    ui_notify(UI_WAKE_CADENCE);
}

/* ================================================================ config */
static int mkdirs(const char *path, int last_too){
    char p[CAD_PATH_MAX + 64]; snprintf(p, sizeof p, "%s", path);
    for(char *c = p + 1; *c; c++) if(*c == '/'){ *c = 0; if(mkdir(p, 0755) && errno != EEXIST) return -1; *c = '/'; }
    if(last_too && mkdir(p, 0755) && errno != EEXIST) return -1;
    return 0;
}
static int write_file_atomic(const char *path, const char *data, size_t n, int mode){
    char tmp[CAD_PATH_MAX + 16]; snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    if(fd < 0) return -1;
    int ok = write(fd, data, n) == (ssize_t)n && fsync(fd) == 0;
    if(close(fd)) ok = 0;
    if(!ok || rename(tmp, path)){ unlink(tmp); return -1; }
    return 0;
}
/* the ETag of the last complete sync pass, kept on the card (Cadence/.cadence/manifest.etag) so a reboot asks with
 * If-None-Match instead of diffing the whole manifest again */
static void etag_load_locked(void){
    FILE *f = fopen(ETAG_FILE, "r");
    if(!f) return;
    char e[100] = "";
    if(fgets(e, sizeof e, f)){ e[strcspn(e, "\r\n")] = 0; snprintf(g_done_etag, sizeof g_done_etag, "%s", e); }
    fclose(f);
}
static void cfg_save_locked(void){
    char b[1400], q[6][420];
    cad_json_quote(q[0], sizeof q[0], g_cfg.server); cad_json_quote(q[1], sizeof q[1], g_cfg.token);
    cad_json_quote(q[2], sizeof q[2], g_cfg.device_name); cad_json_quote(q[3], sizeof q[3], g_cfg.account_name);
    cad_json_quote(q[4], sizeof q[4], g_cfg.account_hash);
    int n = snprintf(b, sizeof b, "{\"server\":%s,\"token\":%s,\"deviceId\":%d,\"deviceName\":%s,\"accountName\":%s,\"accountHash\":%s,"
                     "\"discordShow\":%d,\"remoteOn\":%d,\"reportLocal\":%d,\"syncMode\":%d,\"syncCap\":%lld,\"allowHttp\":%d,\"capsSent\":%d}\n",
                     q[0], q[1], g_cfg.device_id, q[2], q[3], q[4], g_cfg.discord_show, g_cfg.remote_on, g_cfg.report_local,
                     g_cfg.sync_mode, (long long)g_cfg.sync_cap, g_cfg.allow_http, g_cfg.caps_sent);
    mkdirs(CADENCE_DATA_DIR, 1);
    if(n > 0 && (size_t)n < sizeof b && write_file_atomic(CFG_FILE, b, (size_t)n, 0600)) LOG("couldn't save %s", CFG_FILE);
}
static void cfg_load(void){
    memset(&g_cfg, 0, sizeof g_cfg);
    g_cfg.remote_on = 1; g_cfg.report_local = 1;
    char b[2048]; size_t n = 0;
    FILE *f = fopen(CFG_FILE, "r");
    if(f){ n = fread(b, 1, sizeof b - 1, f); fclose(f); }
    b[n] = 0;
    if(!n) return;
    cad_json_str(b, n, "server", g_cfg.server, sizeof g_cfg.server);
    cad_json_str(b, n, "token", g_cfg.token, sizeof g_cfg.token);
    cad_json_str(b, n, "deviceName", g_cfg.device_name, sizeof g_cfg.device_name);
    cad_json_str(b, n, "accountName", g_cfg.account_name, sizeof g_cfg.account_name);
    cad_json_str(b, n, "accountHash", g_cfg.account_hash, sizeof g_cfg.account_hash);
    g_cfg.device_id = (int)cad_json_int(b, n, "deviceId", 0);
    g_cfg.discord_show = cad_json_bool(b, n, "discordShow", 0);
    g_cfg.remote_on = cad_json_bool(b, n, "remoteOn", 1);
    g_cfg.report_local = cad_json_bool(b, n, "reportLocal", 1);
    g_cfg.sync_mode = (int)cad_json_int(b, n, "syncMode", CAD_MODE_LIKED);
    g_cfg.sync_cap = cad_json_int(b, n, "syncCap", 0);
    g_cfg.allow_http = cad_json_bool(b, n, "allowHttp", 0);
    g_cfg.caps_sent = (int)cad_json_int(b, n, "capsSent", 0);
}
static int linked_locked(void){ return g_cfg.token[0] && g_url.host[0]; }
int cadence_linked(void){ pthread_mutex_lock(&g_mu); int l = linked_locked(); pthread_mutex_unlock(&g_mu); return l; }
static void forget_token_locked(const char *why){
    g_cfg.token[0] = 0;
    cfg_save_locked();
    g_st.linked = 0; g_st.online = 0;
    if(why) snprintf(g_st.link_error, sizeof g_st.link_error, "%s", why);
    g_jobs &= J_LINK_START | J_LINK_POLL;
}

/* ================================================================ requests */
typedef struct { int64_t gen; } cancel_ctx;
static atomic_long g_net_gen;               /* bumped by unlink / server change: in-flight requests stop */
static int cancel_gen(void *ctx){ return ((cancel_ctx *)ctx)->gen != atomic_load(&g_net_gen) || !atomic_load(&g_wifi); }
/* 429 too_many: every REST call waits Retry-After seconds (30 when absent; a date is turned into seconds by the head
 * parser), the live stream and the sync pass too. Audio downloads wait their own Retry-After (their own limit). */
static void hold_for(int secs){
    if(secs <= 0) secs = 30;
    if(secs > 3600) secs = 3600;
    pthread_mutex_lock(&g_mu);
    int64_t t = cad_mono_ms() + (int64_t)secs * 1000;
    if(t > g_hold_until) g_hold_until = t;
    pthread_mutex_unlock(&g_mu);
    LOG("429: waiting %d s", secs);
}
static int64_t hold_left(void){
    pthread_mutex_lock(&g_mu); int64_t l = g_hold_until - cad_mono_ms(); pthread_mutex_unlock(&g_mu);
    return l > 0 ? l : 0;
}
/* one REST call with the current server and token; the body is collected into buf. Returns CH_* or the status. */
static int call(const char *method, const char *path, const char *body, char *buf, size_t cap, cad_resp *resp, int with_token){
    cad_url u; char tok[160]; int plain_ok;
    pthread_mutex_lock(&g_mu);
    u = g_url; snprintf(tok, sizeof tok, "%s", g_cfg.token); plain_ok = g_cfg.allow_http;
    pthread_mutex_unlock(&g_mu);
    if(!u.host[0]) return CH_E_ARG;
    if(!u.https && !plain_ok) return CH_E_INSECURE;     /* plain http only behind the switch, and only to the LAN */
    cancel_ctx cc = { atomic_load(&g_net_gen) };
    cad_req rq; memset(&rq, 0, sizeof rq);
    rq.url = &u; rq.method = method; rq.path = path; rq.token = with_token && tok[0] ? tok : NULL;
    rq.body = body; rq.body_len = body ? strlen(body) : 0;
    rq.buf = buf; rq.cap = cap; rq.cancel = cancel_gen; rq.cctx = &cc;
    int r = cad_http_do(&rq, resp);
    if(r == CH_OK){
        int64_t srv = buf && cap ? cad_json_int(buf, rq.len, "now", 0) : 0;
        if(srv <= 0) srv = cad_http_date_ms(resp->date);
        /* local reference = CLOCK_MONOTONIC: the offset holds for this boot whatever the wall clock says */
        pthread_mutex_lock(&g_mu);
        cad_clock_sample(&g_clock, srv, rq.t_sent_ms, rq.t_head_ms);
        pthread_mutex_unlock(&g_mu);
        if(resp->status == 429) hold_for(resp->retry_after);
        return resp->status;
    }
    LOG("%s %s: %s", method, path, cad_http_err(r));
    return r;
}
/* the common answers: 401 unlinks, 426 says update; 1 = handled (the caller stops) */
static int common_status(int st, const char *buf){
    char code[48] = "", detail[160] = "";
    if(st == 401 || st == 426) cad_parse_error(buf, strlen(buf), code, sizeof code, detail, sizeof detail);
    if(st == 401){
        pthread_mutex_lock(&g_mu);
        int was = linked_locked();
        forget_token_locked("Unlinked in Cadence. Link again.");
        pthread_mutex_unlock(&g_mu);
        if(was) cadence_toast("This Disc was unlinked from Cadence.");
        return 1;
    }
    if(st == 426){ cadence_toast("Update diskOS to use Cadence."); return 1; }
    return 0;
}
/* the server and token for a request built by hand; 0 = plain http without the switch */
static int target(cad_url *u, char tok[160]){
    pthread_mutex_lock(&g_mu);
    *u = g_url; snprintf(tok, 160, "%s", g_cfg.token);
    int ok = u->host[0] && (u->https || g_cfg.allow_http);
    pthread_mutex_unlock(&g_mu);
    return ok;
}
static void set_online(int on){
    pthread_mutex_lock(&g_mu); g_st.online = on; pthread_mutex_unlock(&g_mu);
}
static const char *net_text(int r){
    switch(r){
    case CH_E_DNS: return "Server not found. Check the address.";
    case CH_E_VERIFY: return "Couldn't verify the server's certificate.";
    case CH_E_INSECURE: return "Use https://, or allow unencrypted for a server on your network.";
    case CH_E_TLS: return "Secure connection failed.";
    case CH_E_TIMEOUT: case CH_E_CONNECT: return "Can't reach Cadence. Check the address.";
    default: return "Can't reach Cadence.";
    }
}

/* ================================================================ linking */
/* linked-devices.md 3.6: the description (link/start, POST hello). The Disc's choices are its section 14. */
#define CAD_CAPS_REV 2   /* bumped when the description changes: the next hello POSTs it once */
static void caps_body(char *b, size_t cap, const char *extra){
    char name[120]; cad_json_quote(name, sizeof name, "Snowsky Disc");
    int fw = fw_os_ver();
    char firmware[16]; if(fw > 0) snprintf(firmware, sizeof firmware, "V%d.%02d", fw / 100, fw % 100); else firmware[0] = 0;
    struct statvfs sv; long long total = 0, freeb = 0;
    if(statvfs(CADENCE_SD_ROOT, &sv) == 0){ total = (long long)sv.f_blocks * sv.f_frsize; freeb = (long long)sv.f_bavail * sv.f_frsize; }
    char storage[96] = "";
    if(total > 0) snprintf(storage, sizeof storage, ",\"storage\":{\"total\":%lld,\"free\":%lld}", total, freeb);
    snprintf(b, cap, "{%s\"name\":%s,\"model\":\"FiiO Snowsky Disc\",\"firmware\":\"%s\",\"client\":\"diskOS %s / cadence %d\","
                     "\"icon\":\"album\",\"caps\":{\"formats\":[\"mp3\",\"flac\",\"m4a\",\"ogg\",\"opus\"],\"maxRate\":192000,\"maxBits\":24,"
                     "\"mono\":false,\"artSize\":360,\"playlist\":\"m3u8\",\"folder\":\"Cadence\"%s,\"volumeMax\":120,"
                     "\"stream\":true,\"sync\":true,\"remote\":true,\"plays\":true,\"presence\":true}}",
             extra ? extra : "", name, firmware, DISKOS_VERSION, CAD_CLIENT_VERSION, storage);
    pthread_mutex_lock(&g_mu); g_caps_free = freeb; pthread_mutex_unlock(&g_mu);
}
static void link_failed(const char *why){
    pthread_mutex_lock(&g_mu);
    g_st.link_phase = CAD_LINK_FAILED;
    snprintf(g_st.link_error, sizeof g_st.link_error, "%s", why);
    g_jobs &= ~(J_LINK_POLL | J_LINK_START);
    pthread_mutex_unlock(&g_mu);
}
static void link_ok(const char *buf){
    cad_link_ok ok;
    if(!cad_parse_link_ok(buf, strlen(buf), &ok)){ link_failed("Cadence sent an answer this Disc doesn't understand."); return; }
    pthread_mutex_lock(&g_mu);
    int known = g_cfg.account_hash[0] != 0, same = !known || !strcmp(g_cfg.account_hash, ok.account_hash);
    snprintf(g_cfg.token, sizeof g_cfg.token, "%s", ok.token);
    snprintf(g_cfg.device_name, sizeof g_cfg.device_name, "%s", ok.device_name[0] ? ok.device_name : "Snowsky Disc");
    snprintf(g_cfg.account_name, sizeof g_cfg.account_name, "%s", ok.account_name);
    snprintf(g_cfg.account_hash, sizeof g_cfg.account_hash, "%s", ok.account_hash);
    g_cfg.device_id = ok.device_id;
    snprintf(g_tab, sizeof g_tab, "device-%d", ok.device_id);
    cfg_save_locked();
    g_st.linked = 1; g_st.link_phase = CAD_LINK_DONE; g_st.link_error[0] = 0; g_st.user_code[0] = 0;
    g_jobs &= ~(J_LINK_POLL | J_LINK_START);
    g_jobs |= J_HELLO | J_LIBRARY | J_PLAYS;
    g_cfg.caps_sent = CAD_CAPS_REV;                     /* link/start carried the description */
    cfg_save_locked();
    pthread_mutex_unlock(&g_mu);
    if(!same){
        /* another account (linked-devices.md 8): the old account's queued plays are kept aside until the person says */
        if(cad_queue_count(PLAYS_FILE) > 0) rename(PLAYS_FILE, PLAYS_OTHER);
        pthread_mutex_lock(&g_mu); g_st.plays_other = cad_queue_count(PLAYS_OTHER); g_st.plays_queued = 0; pthread_mutex_unlock(&g_mu);
    }
    /* the catalog is a cache of one account on one server: kept only for a re-link to the account it holds */
    if(!same || !known) cst_clear();
    cadence_toast("Linked to Cadence.");
    wake();
}
static void do_link_start(void){
    char body[700], buf[2048]; cad_resp resp;
    caps_body(body, sizeof body, NULL);
    pthread_mutex_lock(&g_mu); g_st.link_phase = CAD_LINK_CHECKING; pthread_mutex_unlock(&g_mu);
    int st = call("POST", "/api/device/v1/link/start", body, buf, sizeof buf, &resp, 0);
    if(st < 0){ link_failed(net_text(st)); return; }
    cad_link_start ls;
    if(st == 404){
        /* a Cadence from before linked devices still answers its own pages (and the Disc's first protocol): say what
         * to do about it, and keep "no server" for an address that is not a Cadence at all */
        char b2[2048]; cad_resp r2;
        int old_api = call("POST", "/api/disc/v1/link/start", "{}", b2, sizeof b2, &r2, 0);
        int web = old_api == 404 || old_api < 0 ? call("GET", "/", NULL, b2, sizeof b2, &r2, 0) : 0;
        int cadence = (old_api > 0 && old_api != 404) || (web == 200 && strcasestr(b2, "<title>Cadence</title>"));
        LOG("link: no linked-devices API (old API %d, web %d)%s", old_api, web, cadence ? ": a Cadence that needs updating" : "");
        link_failed(cadence ? "Cadence on this server needs updating." : "No server at this address.");
        return;
    }
    if(st != 200 || !cad_parse_link_start(buf, strlen(buf), &ls)){
        char code[48], detail[160]; cad_parse_error(buf, strlen(buf), code, sizeof code, detail, sizeof detail);
        link_failed(detail[0] ? detail : st == 429 ? "Too many tries, wait a moment." : "Cadence refused the link.");
        return;
    }
    pthread_mutex_lock(&g_mu);
    snprintf(g_link_device_code, sizeof g_link_device_code, "%s", ls.device_code);
    snprintf(g_st.user_code, sizeof g_st.user_code, "%s", ls.user_code);
    snprintf(g_st.verify_url, sizeof g_st.verify_url, "%s", ls.verify_url);
    g_link_interval = ls.interval;
    g_link_next_poll = cad_mono_ms() + ls.interval * 1000;
    g_link_expires = cad_mono_ms() + (int64_t)ls.expires_in * 1000;
    g_st.link_phase = CAD_LINK_CODE;
    g_jobs |= J_LINK_POLL;
    pthread_mutex_unlock(&g_mu);
}
static void do_link_poll(void){
    char body[300], buf[2048], dc[180]; cad_resp resp;
    pthread_mutex_lock(&g_mu);
    if(cad_mono_ms() < g_link_next_poll){ pthread_mutex_unlock(&g_mu); return; }
    if(cad_mono_ms() > g_link_expires){ pthread_mutex_unlock(&g_mu); link_failed("The code expired. Get a new one."); return; }
    cad_json_quote(dc, sizeof dc, g_link_device_code);
    g_link_next_poll = cad_mono_ms() + g_link_interval * 1000;
    pthread_mutex_unlock(&g_mu);
    snprintf(body, sizeof body, "{\"deviceCode\":%s}", dc);
    int st = call("POST", "/api/device/v1/link/poll", body, buf, sizeof buf, &resp, 0);
    if(st < 0) return;                                 /* try again at the next interval */
    if(st == 200){ link_ok(buf); return; }
    char code[48], detail[160]; cad_parse_error(buf, strlen(buf), code, sizeof code, detail, sizeof detail);
    if(!strcmp(code, "authorization_pending")) return;
    if(!strcmp(code, "slow_down")){ pthread_mutex_lock(&g_mu); g_link_interval += 5; pthread_mutex_unlock(&g_mu); return; }
    if(!strcmp(code, "expired_token")){ link_failed("The code expired. Get a new one."); return; }
    if(!strcmp(code, "access_denied")){ link_failed("Linking was cancelled in Cadence."); return; }
    link_failed(detail[0] ? detail : "Cadence refused the link.");
}
static void do_unlink(void){
    char buf[512]; cad_resp resp;
    int st = call("DELETE", "/api/device/v1/self", NULL, buf, sizeof buf, &resp, 1);
    LOG("unlink: %d", st);
}

/* ================================================================ hello and library */
typedef struct { char *buf; size_t len; } keyacc;
static int key_acc(void *ctx, cad_span el, int i){
    (void)i;
    keyacc *a = ctx; char k[CAD_KEY_MAX];
    if(!cad_json_unescape(el, k, sizeof k) || !k[0]) return 1;
    size_t l = strlen(k) + 1;
    char *b = realloc(a->buf, a->len + l); if(!b) return 0;
    a->buf = b; memcpy(b + a->len, k, l); a->len += l;
    return 1;
}
static int mode_of(const char *m){
    return !strcmp(m, "everything") ? CAD_MODE_EVERYTHING : !strcmp(m, "picks") ? CAD_MODE_PICKED : !strcmp(m, "off") ? CAD_MODE_OFF : CAD_MODE_LIKED;
}
static void do_hello(void){
    char *buf = malloc(16384); cad_resp resp;
    if(!buf) return;
    int post;
    /* POST the description after a diskOS update, and when the card's free space moved by 1 GB or more (3.5) */
    int64_t fr = card_free();
    pthread_mutex_lock(&g_mu);
    post = g_cfg.caps_sent < CAD_CAPS_REV || (fr >= 0 && (g_caps_free < 0 || llabs((long long)(fr - g_caps_free)) >= 1000000000LL));
    pthread_mutex_unlock(&g_mu);
    char body[900];
    if(post) caps_body(body, sizeof body, NULL);
    int st = call(post ? "POST" : "GET", "/api/device/v1/hello", post ? body : NULL, buf, 16384, &resp, 1);
    if(st < 0){ set_online(0); free(buf); return; }
    if(common_status(st, buf)){ free(buf); return; }
    cad_hello h;
    if(st != 200 || !cad_parse_hello(buf, strlen(buf), &h)){ set_online(0); free(buf); return; }
    if(h.min_client > CAD_CLIENT_VERSION){ free(buf); cadence_toast("Update diskOS to use Cadence."); set_online(0); return; }
    keyacc picks = {0};
    if(h.sync_picks_v.n) cad_json_array(h.sync_picks_v, key_acc, &picks);
    free(buf);
    char cur[64] = "";
    cst_meta_get("cursor", cur, sizeof cur);
    pthread_mutex_lock(&g_mu);
    if(post) g_cfg.caps_sent = CAD_CAPS_REV;
    snprintf(g_folder, sizeof g_folder, "%s", h.sync_folder);
    excl_note_locked(g_folder);
    g_st.online = 1;
    if(h.device_id) g_cfg.device_id = h.device_id;
    if(h.device_name[0]) snprintf(g_cfg.device_name, sizeof g_cfg.device_name, "%s", h.device_name);
    if(h.account_name[0]) snprintf(g_cfg.account_name, sizeof g_cfg.account_name, "%s", h.account_name);
    if(h.account_hash[0]) snprintf(g_cfg.account_hash, sizeof g_cfg.account_hash, "%s", h.account_hash);
    snprintf(g_tab, sizeof g_tab, "device-%d", g_cfg.device_id);
    g_cfg.discord_show = h.discord_show;
    g_st.discord_linked = h.discord_linked;
    g_cfg.remote_on = h.remote_enabled;
    g_cadence_volmax = h.remote_volume_max;
    g_st.remote_volume_max = h.remote_volume_max;
    g_st.sync_playlists = h.sync_playlists; g_st.sync_picks = h.sync_picks;
    g_st.sync_charging_only = h.sync_charging_only;
    g_cfg.sync_mode = mode_of(h.sync_mode);
    g_cfg.sync_cap = h.sync_cap_bytes;
    g_keep_free = h.sync_keep_free > 0 ? h.sync_keep_free : 0;
    free(g_picks_have); g_picks_have = picks.buf; g_picks_len = picks.len;
    snprintf(g_manifest_etag, sizeof g_manifest_etag, "%s", h.manifest_etag);
    if(!g_done_etag[0]) etag_load_locked();
    /* the manifest moved since the last complete pass: a pass is due (it still waits for its conditions) */
    if(h.manifest_etag[0] && strcmp(h.manifest_etag, g_done_etag)) g_sync_req = 1;
    if(h.rotate) g_jobs |= J_ROTATE;
    cfg_save_locked();
    if(strcmp(cur, h.library_cursor) || !cst_count_songs()) g_jobs |= J_LIBRARY;
    pthread_mutex_unlock(&g_mu);
    wake();
    LOG("hello: device %d, cursor %s (have %s), manifest %s", h.device_id, h.library_cursor, cur, h.manifest_etag);
}
/* a new token is written (tmp + fsync + rename) before it is used; the old one keeps working 10 minutes */
static void do_rotate(void){
    char buf[1024]; cad_resp resp;
    int st = call("POST", "/api/device/v1/token/rotate", "{}", buf, sizeof buf, &resp, 1);
    if(st < 0 || common_status(st, buf) || st != 200) return;
    char tok[160];
    if(!cad_json_str(buf, strlen(buf), "token", tok, sizeof tok) || strncmp(tok, "ld_", 3)) return;
    for(const char *c = tok; *c; c++) if((unsigned char)*c <= 32 || (unsigned char)*c >= 127) return;
    pthread_mutex_lock(&g_mu);
    snprintf(g_cfg.token, sizeof g_cfg.token, "%s", tok);
    cfg_save_locked();
    pthread_mutex_unlock(&g_mu);
    LOG("token rotated");
}
int cadence_picked(const char *key){
    int found = 0;
    pthread_mutex_lock(&g_mu);
    for(const char *k = g_picks_have; k && k < g_picks_have + g_picks_len; k += strlen(k) + 1) if(!strcmp(k, key)){ found = 1; break; }
    pthread_mutex_unlock(&g_mu);
    return found;
}
typedef struct { char *buf; size_t len, cap; } membuf;
static int mem_sink(void *ctx, const char *p, size_t n){
    membuf *m = ctx;
    if(m->len + n + 1 > m->cap){
        size_t nc = m->cap ? m->cap * 2 : 65536;
        while(nc < m->len + n + 1) nc *= 2;
        if(nc > 4 * 1024 * 1024) return -1;           /* a page never needs more */
        char *b = realloc(m->buf, nc);
        if(!b) return -1;
        m->buf = b; m->cap = nc;
    }
    memcpy(m->buf + m->len, p, n); m->len += n; m->buf[m->len] = 0;
    return 0;
}
typedef struct { int applied, failed, more, page; char cursor[64]; int total; } lib_ctx;
static int lib_line(void *ctx, char *line, size_t n, int truncated){
    lib_ctx *c = ctx;
    if(truncated) return 0;
    cad_rec r;
    if(!cad_parse_record(line, n, &r)) return 0;
    if(r.t == CR_PAGE){ c->page = 1; c->more = r.more; snprintf(c->cursor, sizeof c->cursor, "%s", r.cursor); c->total = (int)r.total; return 0; }
    if(cst_apply(&r)) c->failed++; else c->applied++;
    return 0;
}
/* playlist members (linked-devices.md 4.4): fetched for each playlist whose rev moved */
typedef struct { keyacc keys; int n; } list_ctx;
static int list_line(void *ctx, char *line, size_t n, int truncated){
    list_ctx *c = ctx; cad_rec r;
    if(truncated || !cad_parse_record(line, n, &r) || r.t != CR_ITEM || !r.key[0]) return 0;
    size_t l = strlen(r.key) + 1;
    char *b = realloc(c->keys.buf, c->keys.len + l); if(!b) return -1;
    c->keys.buf = b; memcpy(b + c->keys.len, r.key, l); c->keys.len += l; c->n++;
    return c->n >= 20000 ? -1 : 0;
}
static int lines_sink(void *ctx, const char *p, size_t n){ return cad_lines_feed(ctx, p, n); }
static void do_lists(void){
    char (*keys)[CAD_KEY_MAX] = malloc(sizeof *keys * 64);
    if(!keys) return;
    int n = cst_lists_stale(keys, 64);
    for(int i = 0; i < n; i++){
        char enc[CAD_KEY_MAX * 3], path[CAD_KEY_MAX * 3 + 40];
        cad_urlenc(keys[i], enc, sizeof enc);
        snprintf(path, sizeof path, "/api/device/v1/lists/%s", enc);
        cad_url u; char tok[160];
        if(!target(&u, tok)) break;
        list_ctx lc; memset(&lc, 0, sizeof lc);
        cad_lines l;
        if(cad_lines_init(&l, 8192, list_line, &lc)) break;
        cancel_ctx cc = { atomic_load(&g_net_gen) };
        cad_req rq; memset(&rq, 0, sizeof rq);
        rq.url = &u; rq.method = "GET"; rq.path = path; rq.token = tok; rq.sink = lines_sink; rq.sctx = &l;
        rq.cancel = cancel_gen; rq.cctx = &cc;
        cad_resp resp;
        int r = cad_http_do(&rq, &resp);
        cad_lines_end(&l); cad_lines_free(&l);
        if(r == CH_OK && resp.status == 200){
            if(sd_write_begin()){ cst_set_members(keys[i], lc.keys.buf ? lc.keys.buf : "", lc.n); sd_write_end(); }
        } else if(r == CH_OK && resp.status == 404){
            if(sd_write_begin()){ cst_set_members(keys[i], "", 0); sd_write_end(); }   /* gone: empty until the next delta drops it */
        } else { free(lc.keys.buf); if(r == CH_OK) common_status(resp.status, ""); break; }
        free(lc.keys.buf);
    }
    free(keys);
}
static void do_library(void){
    pthread_mutex_lock(&g_mu); g_st.library_busy = 1; pthread_mutex_unlock(&g_mu);
    for(int pages = 0; pages < 400; pages++){
        char cur[64] = "", path[200], enc[140];
        cst_meta_get("cursor", cur, sizeof cur);
        cad_urlenc(cur, enc, sizeof enc);
        snprintf(path, sizeof path, "/api/device/v1/library/changes?cursor=%s&limit=500", enc);
        cad_url u; char tok[160];
        if(!target(&u, tok)) break;
        membuf m = {0};
        cancel_ctx cc = { atomic_load(&g_net_gen) };
        cad_req rq; memset(&rq, 0, sizeof rq);
        rq.url = &u; rq.method = "GET"; rq.path = path; rq.token = tok; rq.sink = mem_sink; rq.sctx = &m;
        rq.cancel = cancel_gen; rq.cctx = &cc; rq.idle_ms = 60000;
        cad_resp resp;
        int r = cad_http_do(&rq, &resp);
        if(r != CH_OK){ free(m.buf); LOG("library: %s", cad_http_err(r)); break; }
        if(resp.status == 410){ free(m.buf); cst_clear(); continue; }   /* cursor too old: start again from empty */
        if(resp.status != 200){ common_status(resp.status, m.buf ? m.buf : ""); free(m.buf); break; }
        /* the page is in memory: apply it in one transaction, under the SD write guard only now */
        lib_ctx lc; memset(&lc, 0, sizeof lc);
        int ok = 0;
        if(sd_write_begin()){
            if(cst_begin() == 0){
                cad_lines l;
                if(cad_lines_init(&l, 2 * 1024 * 1024, lib_line, &lc) == 0){
                    cad_lines_feed(&l, m.buf ? m.buf : "", m.len);
                    cad_lines_end(&l);
                    cad_lines_free(&l);
                }
                if(lc.page && lc.cursor[0]) cst_meta_set("cursor", lc.cursor);
                ok = lc.page && cst_commit() == 0;
                if(!lc.page) cst_rollback();
            }
            sd_write_end();
        }
        free(m.buf);
        if(!ok){ LOG("library: page not applied (%d records)", lc.applied); break; }
        pthread_mutex_lock(&g_mu);
        g_st.library_updated = now_ms();
        pthread_mutex_unlock(&g_mu);
        ui_notify(UI_WAKE_CADENCE);
        if(!lc.more) break;
    }
    do_lists();
    int n = cst_count_songs();
    pthread_mutex_lock(&g_mu); g_st.library_busy = 0; g_st.library_songs = n; pthread_mutex_unlock(&g_mu);
    ui_notify(UI_WAKE_CADENCE);
}

/* ================================================================ settings, plays, state, acks */
static void do_settings(void){
    char body[300], buf[2048]; cad_resp resp;
    pthread_mutex_lock(&g_mu);
    int mode = g_cfg.sync_mode; int64_t cap = g_cfg.sync_cap;
    pthread_mutex_unlock(&g_mu);
    static const char *const M[] = { "liked", "everything", "picks", "off" };
    snprintf(body, sizeof body, "{\"sync\":{\"mode\":\"%s\",\"capBytes\":%lld}}", M[mode & 3], (long long)cap);
    int st = call("PUT", "/api/device/v1/sync/settings", body, buf, sizeof buf, &resp, 1);
    if(st < 0){ pthread_mutex_lock(&g_mu); g_jobs |= J_SETTINGS; pthread_mutex_unlock(&g_mu); return; }   /* retried later */
    if(common_status(st, buf)) return;
    if(st == 200){ pthread_mutex_lock(&g_mu); g_jobs |= J_HELLO; g_sync_req = 1; pthread_mutex_unlock(&g_mu); wake(); }
}
static void do_picks(void){
    char body[4096], buf[2048]; cad_resp resp;
    pthread_mutex_lock(&g_mu);
    size_t o = 0; int any = 0;
    o += (size_t)snprintf(body + o, sizeof body - o, "{\"add\":[");
    for(int pass = 0; pass < 2; pass++){
        if(pass) o += (size_t)snprintf(body + o, sizeof body - o, "],\"remove\":[");
        int first = 1;
        for(int i = 0; i < g_npicks; i++){
            if(g_picks[i].add != !pass) continue;
            char q[700]; cad_json_quote(q, sizeof q, g_picks[i].key);
            if(o + strlen(q) + 4 >= sizeof body) break;
            o += (size_t)snprintf(body + o, sizeof body - o, "%s%s", first ? "" : ",", q); first = 0; any = 1;
        }
    }
    snprintf(body + o, sizeof body - o, "]}");
    g_npicks = 0;
    pthread_mutex_unlock(&g_mu);
    if(!any) return;
    int st = call("POST", "/api/device/v1/sync/picks", body, buf, sizeof buf, &resp, 1);
    if(st >= 0 && !common_status(st, buf) && st == 200){ pthread_mutex_lock(&g_mu); g_sync_req = 1; g_jobs |= J_HELLO; pthread_mutex_unlock(&g_mu); wake(); }
}
static void do_plays(void){
    int64_t off; int have;
    pthread_mutex_lock(&g_mu); have = cad_clock_offset(&g_clock, &off); pthread_mutex_unlock(&g_mu);
    cad_play *p = malloc(sizeof(cad_play) * 100);
    char *body = malloc(120 * 1024), buf[1024];
    if(!p || !body){ free(p); free(body); return; }
    for(int rounds = 0; rounds < 50; rounds++){
        int used, n = cad_queue_peek(PLAYS_FILE, p, 100, &used);
        if(!used) break;
        int64_t floor_ms = 1577836800000LL + 1;        /* the server refuses plays before 2020 */
        for(int i = 0; i < n; i++){
            if(strcmp(p[i].clock, "server") && have && !strcmp(p[i].boot, g_boot)){ p[i].at = p[i].mono + off; snprintf(p[i].clock, sizeof p[i].clock, "server"); }
            if(p[i].at < floor_ms){ p[i].at = floor_ms + i; snprintf(p[i].clock, sizeof p[i].clock, "estimated"); }
        }
        int batch = n;
        int len = -1;
        while(batch > 0 && (len = cad_plays_body(p, batch, body, 120 * 1024)) < 0) batch /= 2;
        if(!n){ cad_queue_pop(PLAYS_FILE, used); continue; }   /* only bad lines: drop them */
        if(len < 0) break;
        cad_resp resp;
        int st = call("POST", "/api/device/v1/plays", body, buf, sizeof buf, &resp, 1);
        if(st < 0){ g_plays_fail++; break; }
        if(common_status(st, buf)) break;
        if(st == 413 && batch > 1) continue;
        if(st == 400){ cad_queue_pop(PLAYS_FILE, 1); continue; }   /* a proven-bad record: drop the oldest only */
        if(st != 200){ g_plays_fail++; break; }
        g_plays_fail = 0;
        cad_queue_pop(PLAYS_FILE, batch == n ? used : batch);
        LOG("plays: sent %d", batch);
    }
    free(p); free(body);
    int q = cad_queue_count(PLAYS_FILE);
    pthread_mutex_lock(&g_mu); g_st.plays_queued = q; pthread_mutex_unlock(&g_mu);
}
static void do_state(void){
    pthread_mutex_lock(&g_mu);
    char *js = g_state_json; g_state_json = NULL;
    pthread_mutex_unlock(&g_mu);
    if(!js) return;
    char buf[1024]; cad_resp resp;
    int st = call("POST", "/api/device/v1/state", js, buf, sizeof buf, &resp, 1);
    if(st == 409){
        /* live_closed: dropped; the state goes again once the stream is back (live hello) */
    } else if(st >= 0) common_status(st, buf);
    char miss[72] = "";
    if(st == 200) cad_json_str(buf, strlen(buf), "coverMissing", miss, sizeof miss);
    pthread_mutex_lock(&g_mu);
    free(g_state_last); g_state_last = js;
    if(miss[0] && strcmp(miss, g_cover_missing)){   /* once per picture: a refused upload is not retried in a loop */
        snprintf(g_cover_missing, sizeof g_cover_missing, "%s", miss);
        g_jobs |= J_COVER_UP;
    }
    pthread_mutex_unlock(&g_mu);
}
/* 7.4: the Disc's own song's cover, asked for by a state answer: the raw JPEG, then the same state again */
static void do_cover_up(void){
    char file[CAD_PATH_MAX] = "";
    pthread_mutex_lock(&g_mu);
    if(g_lc.state == 2 && !strcmp(g_lc.hash, g_cover_missing)) snprintf(file, sizeof file, "%s", g_lc.file);
    pthread_mutex_unlock(&g_mu);
    if(!file[0]) return;
    unsigned char *img = malloc(256 * 1024);
    FILE *f = img ? fopen(file, "rb") : NULL;
    size_t n = f ? fread(img, 1, 256 * 1024, f) : 0;
    int extra = f ? fgetc(f) != EOF : 1;
    if(f) fclose(f);
    if(!n || extra){ free(img); return; }
    cad_url u; char tok[160];
    if(!target(&u, tok)){ free(img); return; }
    char buf[512]; cad_resp resp;
    cancel_ctx cc = { atomic_load(&g_net_gen) };
    cad_req rq; memset(&rq, 0, sizeof rq);
    rq.url = &u; rq.method = "POST"; rq.path = "/api/device/v1/cover"; rq.token = tok;
    rq.body = img; rq.body_len = n; rq.ctype = "image/jpeg";
    rq.buf = buf; rq.cap = sizeof buf; rq.cancel = cancel_gen; rq.cctx = &cc;
    int r = cad_http_do(&rq, &resp);
    free(img);
    LOG("cover upload: %s, status %d", cad_http_err(r), r == CH_OK ? resp.status : 0);
    if(r != CH_OK || resp.status != 200){ if(r == CH_OK && resp.status == 429) hold_for(resp.retry_after); return; }
    pthread_mutex_lock(&g_mu);
    if(g_state_last && !g_state_json){ g_state_json = g_state_last; g_state_last = NULL; g_jobs |= J_STATE; }
    pthread_mutex_unlock(&g_mu);
    wake();
}
/* a streamed song's cover (4.3) into CADENCE_ART_DIR/<sha1 of the ref>.jpg; the art worker (ui.c) uses it when the
 * file carries no picture of its own */
static void art_file(const char *ref, char *out, size_t cap){ char h[41]; sha1_hex(ref, h); snprintf(out, cap, "%s/%s.jpg", CADENCE_ART_DIR, h); }
static void do_art(void){
    char ref[128], track[512];
    pthread_mutex_lock(&g_mu);
    snprintf(ref, sizeof ref, "%s", g_art_ref); snprintf(track, sizeof track, "%s", g_art_track);
    pthread_mutex_unlock(&g_mu);
    if(!ref[0] || !card_ready()) return;
    char file[CAD_PATH_MAX], part[CAD_PATH_MAX + 8], enc[300], path[400];
    art_file(ref, file, sizeof file);
    if(file_size(file) > 0) goto ready;
    if(!sd_write_begin()) return;
    mkdirs(CADENCE_ART_DIR, 1);
    sd_write_end();
    snprintf(part, sizeof part, "%s.part", file);
    cad_urlenc(ref, enc, sizeof enc);
    snprintf(path, sizeof path, "/api/device/v1/art/%s?s=360", enc);
    int ra, r = download(path, part, NULL, cancel_gen, &(cancel_ctx){ atomic_load(&g_net_gen) }, NULL, NULL, 0, &ra, NULL);
    if(r != DL_OK || !sd_write_begin()){
        unlink(part);
        LOG("cover of %s: not fetched (%d)", ref, r);
        pthread_mutex_lock(&g_mu); snprintf(g_art_failed, sizeof g_art_failed, "%s", ref); pthread_mutex_unlock(&g_mu);
        return;
    }
    int ok = rename(part, file) == 0;
    sd_write_end();
    if(!ok){ unlink(part); return; }
ready:
    pthread_mutex_lock(&g_mu);
    snprintf(g_art_ready, sizeof g_art_ready, "%s", track);
    pthread_mutex_unlock(&g_mu);
    ui_notify(UI_WAKE_CADENCE);
}
/* the cover of a Cadence song playing from the stream cache or the card: 1 = a picture file in out (any thread). When it
 * is not here yet the net worker fetches it, and cadence_cover_take_ready() says so later. */
int cadence_cover_for_path(const char *track, char *out, size_t cap){
    char key[CAD_KEY_MAX];
    if(!track || !cadence_key_for_path(track, key, sizeof key)) return 0;
    cst_song so;
    if(!cst_song_get(key, &so) || !so.art[0]) return 0;
    art_file(so.art, out, cap);
    if(file_size(out) > 0) return 1;
    pthread_mutex_lock(&g_mu);
    if(strcmp(g_art_failed, so.art) && (strcmp(g_art_ref, so.art) || strcmp(g_art_track, track))){
        snprintf(g_art_ref, sizeof g_art_ref, "%s", so.art); snprintf(g_art_track, sizeof g_art_track, "%s", track);
        g_jobs |= J_ART;
    }
    pthread_mutex_unlock(&g_mu);
    wake();
    return 0;
}
/* any thread: 1 = this Cadence file is whole (synced, or a finished stream download), not a part still growing */
int cadence_file_whole(const char *path){
    size_t sl = strlen(CADENCE_STREAM_DIR);
    if(strncmp(path, CADENCE_STREAM_DIR "/", sl + 1)) return 1;
    pthread_mutex_lock(&g_mu);
    int whole = 0;
    for(int i = 0; i < g_smap_n; i++) if(!strcmp(g_smap[i].file, path + sl + 1)){ whole = !g_smap[i].part; break; }
    pthread_mutex_unlock(&g_mu);
    return whole;
}
int cadence_cover_take_ready(char *track, size_t cap){
    pthread_mutex_lock(&g_mu);
    int r = g_art_ready[0] != 0;
    if(r){ snprintf(track, cap, "%s", g_art_ready); g_art_ready[0] = 0; }
    pthread_mutex_unlock(&g_mu);
    return r;
}
/* the Disc's own song: a JPEG beside it (cover.jpg, folder.jpg...) of at most 256 KB is its cover for Discord */
static void do_lcover(void){
    char path[512];
    pthread_mutex_lock(&g_mu); snprintf(path, sizeof path, "%s", g_lc.path); pthread_mutex_unlock(&g_mu);
    if(!path[0]) return;
    static const char *const N[] = { "cover.jpg", "folder.jpg", "front.jpg", "album.jpg", "Cover.jpg", "Folder.jpg", "Front.jpg",
                                     "Album.jpg", "AlbumArt.jpg", "cover.jpeg", "folder.jpeg", "COVER.JPG", "FOLDER.JPG" };
    char dir[512]; snprintf(dir, sizeof dir, "%s", path);
    char *sl = strrchr(dir, '/'); if(sl) *sl = 0;
    char file[CAD_PATH_MAX] = "", hex[72] = "";
    for(unsigned i = 0; i < sizeof N / sizeof N[0] && !hex[0]; i++){
        char f[CAD_PATH_MAX]; snprintf(f, sizeof f, "%s/%s", dir, N[i]);
        int64_t sz = file_size(f);
        if(sz < 4 || sz > 256 * 1024) continue;
        unsigned char *b = malloc((size_t)sz); FILE *fp = b ? fopen(f, "rb") : NULL;
        size_t n = fp ? fread(b, 1, (size_t)sz, fp) : 0;
        if(fp) fclose(fp);
        if(n == (size_t)sz && b[0] == 0xFF && b[1] == 0xD8){
            unsigned char d[32]; mbedtls_sha256(b, n, d, 0); cad_hex(d, 32, hex);
            snprintf(file, sizeof file, "%s", f);
        }
        free(b);
    }
    pthread_mutex_lock(&g_mu);
    if(!strcmp(g_lc.path, path)){
        g_lc.state = hex[0] ? 2 : 3;
        snprintf(g_lc.hash, sizeof g_lc.hash, "%s", hex); snprintf(g_lc.file, sizeof g_lc.file, "%s", file);
    }
    pthread_mutex_unlock(&g_mu);
    if(hex[0]) ui_notify(UI_WAKE_CADENCE);
}
/* UI thread: the coverHash for the Disc's own file at path (1 = in hash), worked out once per file by the net worker */
int cadence_local_cover(const char *path, char *hash, size_t cap){
    int r = 0;
    pthread_mutex_lock(&g_mu);
    if(strcmp(g_lc.path, path)){
        memset(&g_lc, 0, sizeof g_lc);
        snprintf(g_lc.path, sizeof g_lc.path, "%s", path);
        g_lc.state = 1; g_jobs |= J_LCOVER;
    } else if(g_lc.state == 2){ snprintf(hash, cap, "%s", g_lc.hash); r = 1; }
    int asked = g_lc.state == 1;
    pthread_mutex_unlock(&g_mu);
    if(asked) wake();
    return r;
}
static void do_acks(void){
    ack_t a[8]; int n;
    pthread_mutex_lock(&g_mu); n = g_nacks; memcpy(a, g_acks, sizeof a); g_nacks = 0; pthread_mutex_unlock(&g_mu);
    for(int i = 0; i < n; i++){
        char id[100], code[60], body[240], buf[512]; cad_resp resp;
        cad_json_quote(id, sizeof id, a[i].id);
        if(a[i].code[0]){ cad_json_quote(code, sizeof code, a[i].code); snprintf(body, sizeof body, "{\"id\":%s,\"ok\":%s,\"code\":%s}", id, a[i].ok ? "true" : "false", code); }
        else snprintf(body, sizeof body, "{\"id\":%s,\"ok\":%s}", id, a[i].ok ? "true" : "false");
        call("POST", "/api/device/v1/ack", body, buf, sizeof buf, &resp, 1);
    }
}
static void do_prepare(void){
    char keys[3][CAD_KEY_MAX]; int n;
    pthread_mutex_lock(&g_mu); n = g_nprepare; memcpy(keys, g_prepare, sizeof keys); g_nprepare = 0; pthread_mutex_unlock(&g_mu);
    if(!n) return;
    char body[2200], buf[512]; size_t o = 0; cad_resp resp;
    o += (size_t)snprintf(body, sizeof body, "{\"keys\":[");
    for(int i = 0; i < n; i++){ char q[700]; cad_json_quote(q, sizeof q, keys[i]); o += (size_t)snprintf(body + o, sizeof body - o, "%s%s", i ? "," : "", q); }
    snprintf(body + o, sizeof body - o, "],\"profile\":\"stream\"}");
    call("POST", "/api/device/v1/songs/prepare", body, buf, sizeof buf, &resp, 1);
}
static void *net_worker(void *arg){
    (void)arg;
    lowest_priority();
    int was_wifi = 0;
    for(;;){
        pthread_mutex_lock(&g_mu);
        struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_sec += 1;
        if(!g_jobs) pthread_cond_timedwait(&g_cv, &g_mu, &ts);
        int wifi = atomic_load(&g_wifi), linked = linked_locked();
        int64_t now = cad_mono_ms();
        if(wifi && !was_wifi && linked){ g_jobs |= J_HELLO | J_PLAYS; }   /* a Wi-Fi connect: hello, then send the queue */
        was_wifi = wifi;
        if(linked && now >= g_next_hello){ g_jobs |= J_HELLO; }
        if(linked && now >= g_next_plays){ g_jobs |= J_PLAYS; }
        unsigned jobs = wifi && g_hold_until <= now ? g_jobs : 0;   /* a 429 holds every job until Retry-After */
        /* take the one-shot jobs; LINK_POLL stays until the link ends */
        g_jobs &= ~(jobs & ~J_LINK_POLL);
        pthread_mutex_unlock(&g_mu);
        if(!jobs) continue;
        if(jobs & J_LINK_START) do_link_start();
        if(jobs & J_LINK_POLL) do_link_poll();
        if(jobs & J_UNLINK) do_unlink();
        if(!cadence_linked()) continue;
        if(jobs & J_HELLO){ do_hello(); pthread_mutex_lock(&g_mu); g_next_hello = cad_mono_ms() + 30 * 60000; pthread_mutex_unlock(&g_mu); }
        if(jobs & J_ROTATE) do_rotate();
        if(jobs & J_SETTINGS) do_settings();
        if(jobs & J_PICKS) do_picks();
        if(jobs & J_ACK) do_acks();
        if(jobs & J_STATE) do_state();
        if(jobs & J_PREPARE) do_prepare();
        if(jobs & J_COVER_UP) do_cover_up();
        if(jobs & J_ART) do_art();
        if(jobs & J_LCOVER) do_lcover();
        pthread_mutex_lock(&g_mu); unsigned lib = g_jobs & J_LIBRARY; g_jobs &= ~J_LIBRARY; pthread_mutex_unlock(&g_mu);
        if((jobs | lib) & J_LIBRARY) do_library();
        if(jobs & J_PLAYS){
            do_plays();
            int64_t wait = g_plays_fail ? cad_backoff_ms(g_plays_fail, 30000, 300000, (double)rand() / RAND_MAX) + 5000 : 120000;
            pthread_mutex_lock(&g_mu); g_next_plays = cad_mono_ms() + wait; pthread_mutex_unlock(&g_mu);
        }
    }
    return NULL;
}

/* ================================================================ live (SSE) */
static int live_cancel(void *ctx){
    (void)ctx;
    return !atomic_load(&g_wifi) || !atomic_load(&g_live_wanted) || !cadence_linked() || ((cancel_ctx *)ctx)->gen != atomic_load(&g_net_gen);
}
static int live_event(void *ctx, const char *ev, const char *data, size_t n){
    (void)ctx;
    int64_t srv = cad_json_int(data, n, "now", 0);
    if(srv > 0){ pthread_mutex_lock(&g_mu); int64_t m = cad_mono_ms(); cad_clock_sample(&g_clock, srv, m, m); pthread_mutex_unlock(&g_mu); }
    if(!strcmp(ev, "hello")){
        atomic_store(&g_live_up, 1);
        pthread_mutex_lock(&g_mu); g_st.live = 1; g_st.online = 1; pthread_mutex_unlock(&g_mu);
        ui_notify(UI_WAKE_CADENCE);                      /* the UI thread posts its state again */
    } else if(!strcmp(ev, "command")){
        char *c = malloc(n + 1);
        if(c){
            memcpy(c, data, n); c[n] = 0;
            pthread_mutex_lock(&g_mu);
            if(g_cmd_n < CMD_SLOTS){ g_cmds[(g_cmd_head + g_cmd_n) % CMD_SLOTS] = c; g_cmd_n++; c = NULL; }
            pthread_mutex_unlock(&g_mu);
            free(c);
            ui_notify(UI_WAKE_CADENCE);
        }
    } else if(!strcmp(ev, "sync")){
        pthread_mutex_lock(&g_mu); g_sync_req = 1; g_jobs |= J_HELLO; pthread_mutex_unlock(&g_mu); wake();
    } else if(!strcmp(ev, "library")){
        pthread_mutex_lock(&g_mu); g_jobs |= J_LIBRARY; pthread_mutex_unlock(&g_mu); wake();
    } else if(!strcmp(ev, "unlinked")){
        pthread_mutex_lock(&g_mu); forget_token_locked("Unlinked in Cadence. Link again."); pthread_mutex_unlock(&g_mu);
        cadence_toast("This Disc was unlinked from Cadence.");
        return -1;
    }
    return 0;
}
static int live_sink(void *ctx, const char *p, size_t n){ return cad_sse_feed(ctx, p, n); }
static int live_head(void *ctx, const cad_resp *r){ (void)ctx; return r->status == 200 ? 0 : -1; }
int cadence_command_take(char *json, size_t cap){
    pthread_mutex_lock(&g_mu);
    char *c = NULL;
    if(g_cmd_n){ c = g_cmds[g_cmd_head]; g_cmds[g_cmd_head] = NULL; g_cmd_head = (g_cmd_head + 1) % CMD_SLOTS; g_cmd_n--; }
    pthread_mutex_unlock(&g_mu);
    if(!c) return 0;
    snprintf(json, cap, "%s", c);
    free(c);
    return 1;
}
static void *live_worker(void *arg){
    (void)arg;
    lowest_priority();
    int fails = 0;
    for(;;){
        if(!atomic_load(&g_wifi) || !atomic_load(&g_live_wanted) || !cadence_linked() || !cadence_remote_on()){
            atomic_store(&g_live_up, 0);
            pthread_mutex_lock(&g_mu); g_st.live = 0;
            struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_sec += 1;
            pthread_cond_timedwait(&g_cv, &g_mu, &ts);
            pthread_mutex_unlock(&g_mu);
            continue;
        }
        cad_url u; char tok[160];
        if(!target(&u, tok)){ sleep(5); continue; }
        cad_sse sse;
        if(cad_sse_init(&sse, 64 * 1024, live_event, NULL)){ sleep(5); continue; }
        cancel_ctx cc = { atomic_load(&g_net_gen) };
        cad_req rq; memset(&rq, 0, sizeof rq);
        rq.url = &u; rq.method = "GET"; rq.path = "/api/device/v1/live"; rq.token = tok;
        rq.headers = "Accept: text/event-stream\r\nCache-Control: no-cache\r\n";
        rq.sink = live_sink; rq.sctx = &sse; rq.on_head = live_head; rq.cancel = live_cancel; rq.cctx = &cc;
        rq.idle_ms = 60000;                            /* the server pings every 25 s: 60 s of silence is a dead stream */
        cad_resp resp;
        int64_t t0 = cad_mono_ms();
        int r = cad_http_do(&rq, &resp);
        cad_sse_free(&sse);
        int was_up = atomic_exchange(&g_live_up, 0);
        pthread_mutex_lock(&g_mu); g_st.live = 0; pthread_mutex_unlock(&g_mu);
        if(was_up) ui_notify(UI_WAKE_CADENCE);
        if(resp.status == 401){ common_status(401, ""); continue; }
        if(resp.status == 403 || resp.status == 404){ fails = 8; }
        if(resp.status == 429) hold_for(resp.retry_after);
        LOG("live ended: %s, status %d", cad_http_err(r), resp.status);
        if(cad_mono_ms() - t0 > 120000) fails = 0;     /* it ran a while: a fresh drop, start the backoff again */
        int64_t wait = 1000 + cad_backoff_ms(fails++, 1000, 60000, (double)rand() / RAND_MAX);
        if(hold_left() > wait) wait = hold_left();
        for(int64_t end = cad_mono_ms() + wait; cad_mono_ms() < end && !live_cancel(&cc); ) usleep(200000);
    }
    return NULL;
}

/* ================================================================ files on the card */
static int64_t file_size(const char *p){ struct stat st; return stat(p, &st) == 0 && S_ISREG(st.st_mode) ? (int64_t)st.st_size : -1; }
static int64_t card_free(void){
    struct statvfs sv;
    return statvfs(CADENCE_SD_ROOT, &sv) == 0 ? (int64_t)sv.f_bavail * (int64_t)sv.f_frsize : -1;
}
static int card_ready(void){ return sys_is_mounted("/proc/mounts", CADENCE_SD_ROOT) && card_free() >= 0; }
static void index_load_locked(void){
    if(g_ix_loaded) return;
    cad_index_free(&g_ix);
    if(cad_index_load(&g_ix, CADENCE_INDEX) >= 0){ cad_index_replay(&g_ix, CADENCE_INDEX); g_ix_loaded = 1; }
}
int cadence_synced_path(const char *key, char *out, size_t cap){
    out[0] = 0;
    pthread_mutex_lock(&g_mu);
    index_load_locked();
    int i = cad_index_find_key(&g_ix, key);
    if(i >= 0) snprintf(out, cap, "%s/%s", CADENCE_SD_ROOT, g_ix.e[i].path);
    pthread_mutex_unlock(&g_mu);
    return out[0] && file_size(out) >= 0;
}
int cadence_key_for_path(const char *path, char *key, size_t cap){
    key[0] = 0;
    size_t rl = strlen(CADENCE_SD_ROOT);
    if(strncmp(path, CADENCE_SD_ROOT "/", rl + 1)) return 0;
    const char *rel = path + rl + 1;
    pthread_mutex_lock(&g_mu);
    if(strncmp(rel, ".diskos/", 8)){                /* synced music, in sync.folder or a folder it had before */
        index_load_locked();
        int i = cad_index_find_path(&g_ix, rel);
        if(i >= 0) snprintf(key, cap, "%s", g_ix.e[i].key);
    } else if(!strncmp(path, CADENCE_STREAM_DIR "/", strlen(CADENCE_STREAM_DIR) + 1)){
        const char *f = path + strlen(CADENCE_STREAM_DIR) + 1;
        for(int i = 0; i < g_smap_n; i++) if(!strcmp(g_smap[i].file, f)){ snprintf(key, cap, "%s", g_smap[i].key); break; }
    }
    pthread_mutex_unlock(&g_mu);
    return key[0] != 0;
}

/* ---- a download with SHA-256 while writing, resumable from <part> ---- */
typedef struct {
    int fd; int64_t written, total, start; int restart;
    mbedtls_sha256_context sha;
    int sha_on;
    char etag[128];
    int status;
    int (*progress)(int64_t done, int64_t total);
    int fail;
} dl_ctx;
static int dl_head(void *ctx, const cad_resp *r){
    dl_ctx *d = ctx;
    d->status = r->status;
    if(r->status == 200 && d->written){             /* the ETag changed (If-Range): start the part again */
        if(ftruncate(d->fd, 0) || lseek(d->fd, 0, SEEK_SET)) return -1;
        d->written = 0;
        mbedtls_sha256_free(&d->sha); mbedtls_sha256_init(&d->sha); mbedtls_sha256_starts(&d->sha, 0);
    }
    if(r->status != 200 && r->status != 206) return -1;
    snprintf(d->etag, sizeof d->etag, "%s", r->etag);
    d->total = r->status == 206 && r->range_total > 0 ? r->range_total : r->has_length ? r->content_length + d->written : -1;
    return 0;
}
static int dl_sink(void *ctx, const char *p, size_t n){
    dl_ctx *d = ctx;
    if(!sd_write_begin()){ d->fail = 1; return -1; }   /* the card went to USB: stop, the part stays */
    ssize_t w = write(d->fd, p, n);
    sd_write_end();
    if(w != (ssize_t)n){ d->fail = errno == ENOSPC ? 2 : 1; return -1; }
    mbedtls_sha256_update(&d->sha, (const unsigned char *)p, n);
    d->written += (int64_t)n;
    if(d->progress && d->progress(d->written, d->total) < 0) return -1;
    return 0;
}
/* hash what a part already holds (one read), so a resumed download still checks the whole file */
static int hash_existing(dl_ctx *d){
    if(lseek(d->fd, 0, SEEK_SET)) return -1;
    char *b = malloc(65536); if(!b) return -1;
    int64_t left = d->written;
    while(left > 0){
        ssize_t k = read(d->fd, b, left > 65536 ? 65536 : (size_t)left);
        if(k <= 0){ free(b); return -1; }
        mbedtls_sha256_update(&d->sha, (unsigned char *)b, (size_t)k);
        left -= k;
    }
    free(b);
    return lseek(d->fd, 0, SEEK_END) == d->written ? 0 : -1;
}
/* GET path into part; on success *ctype / digest checked. etag_file keeps the ETag for If-Range. */
static int download(const char *path, const char *part, const char *expect_sha_hex, int (*cancel)(void *), void *cctx,
                    int (*progress)(int64_t, int64_t), char *ctype, size_t ccap, int *retry_after, char xrev[96]){
    char etagf[CAD_PATH_MAX + 16]; snprintf(etagf, sizeof etagf, "%s.etag", part);
    dl_ctx d; memset(&d, 0, sizeof d);
    d.progress = progress;
    if(!sd_write_begin()) return DL_CARD;
    d.fd = open(part, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    sd_write_end();
    if(d.fd < 0) return DL_CARD;
    mbedtls_sha256_init(&d.sha); mbedtls_sha256_starts(&d.sha, 0);
    char old_etag[128] = "";
    { FILE *f = fopen(etagf, "r"); if(f){ if(fgets(old_etag, sizeof old_etag, f)) old_etag[strcspn(old_etag, "\r\n")] = 0; fclose(f); } }
    d.written = lseek(d.fd, 0, SEEK_END);
    if(d.written < 0) d.written = 0;
    if(d.written && (!old_etag[0] || hash_existing(&d))){ if(ftruncate(d.fd, 0) == 0) lseek(d.fd, 0, SEEK_SET); d.written = 0; mbedtls_sha256_free(&d.sha); mbedtls_sha256_init(&d.sha); mbedtls_sha256_starts(&d.sha, 0); }
    char hdr[300] = "";
    if(d.written) snprintf(hdr, sizeof hdr, "Range: bytes=%lld-\r\nIf-Range: %s\r\n", (long long)d.written, old_etag);
    cad_url u; char tok[160];
    if(!target(&u, tok)){ close(d.fd); mbedtls_sha256_free(&d.sha); return DL_NET; }
    cad_req rq; memset(&rq, 0, sizeof rq);
    rq.url = &u; rq.method = "GET"; rq.path = path; rq.token = tok; rq.headers = hdr[0] ? hdr : NULL;
    rq.sink = dl_sink; rq.sctx = &d; rq.on_head = dl_head; rq.cancel = cancel; rq.cctx = cctx; rq.idle_ms = 30000;
    cad_resp resp;
    int r = cad_http_do(&rq, &resp);
    if(resp.etag[0] && sd_write_begin()){ write_file_atomic(etagf, resp.etag, strlen(resp.etag), 0644); sd_write_end(); }
    unsigned char got[32], want[32];
    mbedtls_sha256_finish(&d.sha, got);
    mbedtls_sha256_free(&d.sha);
    int ok = r == CH_OK && (resp.status == 200 || resp.status == 206);
    if(ok && sd_write_begin()){ if(fsync(d.fd)) ok = 0; sd_write_end(); }
    close(d.fd);
    if(ctype) snprintf(ctype, ccap, "%s", resp.content_type);
    if(xrev) snprintf(xrev, 96, "%s", resp.x_rev);
    if(retry_after) *retry_after = resp.retry_after > 0 ? resp.retry_after : 2;
    if(!ok){
        if(d.fail == 2) return DL_FULL;
        if(d.fail) return DL_CARD;
        if(resp.status == 401) return DL_AUTH;
        if(resp.status == 404 || resp.status == 410) return DL_GONE;
        if(resp.status == 416){ unlink(part); unlink(etagf); return DL_NET; }
        if(resp.status == 503 || resp.status == 429){ if(retry_after && resp.status == 429 && resp.retry_after <= 0) *retry_after = 30; return DL_WAIT; }
        if(r == CH_E_CANCEL || r == CH_E_SINK) return DL_STOP;
        return DL_NET;
    }
    if(resp.has_length && resp.status == 200 && d.written != resp.content_length) return DL_NET;
    if(d.total > 0 && d.written != d.total) return DL_NET;
    /* the digest: the answer's Repr-Digest is the authority, else the manifest's sha256 */
    int checked = 0;
    if(cad_repr_digest_sha256(resp.repr_digest, want)){ checked = 1; if(memcmp(got, want, 32)) return DL_DIGEST; }
    else if(expect_sha_hex && strlen(expect_sha_hex) == 64){
        char hx[65]; cad_hex(got, 32, hx);
        checked = 1;
        if(strcasecmp(hx, expect_sha_hex)) return DL_DIGEST;
    }
    (void)checked;
    unlink(etagf);
    return DL_OK;
}

/* ================================================================ stream cache (dl worker)
 * Progressive: a streamed song is written straight into its final file (a readable name, its real extension) as the
 * bytes arrive, so the player can start once a few seconds are on the card (cadence_play.c decides when, with
 * cad_stream_need) and the file is kept whole for the next play. A seek beyond what is here asks the rest from that
 * byte (Range), then fills the hole. Complete files are listed in stream/index.tsv; a part keeps its ETag and the
 * length held from the start, so a restart resumes it. */
typedef struct {
    char key[CAD_KEY_MAX], title[CAD_TXT], artist[CAD_TXT];
} sname_t;
static sname_t g_names[2];                  /* guarded: the now / next songs' tags, for the file name */
typedef struct {
    char key[CAD_KEY_MAX], file[160], etag[128], digest[128], profile[16];
    int complete, failed_digest;
    int64_t total;
    cad_ranges have;
    double rate;                            /* bytes a second, this download */
    int64_t want;                           /* the byte the player needs next (a seek), -1 none */
} sactive_t;
static sactive_t g_sa;                      /* guarded: the download in progress */
static int smap_find(const char *key){ for(int i = 0; i < g_smap_n; i++) if(!strcmp(g_smap[i].key, key)) return i; return -1; }
static int smap_put_locked(const char *key, const char *file, int part, int64_t prefix, const char *etag){
    int i = smap_find(key);
    if(i < 0){
        if(g_smap_n == g_smap_cap){ int nc = g_smap_cap ? g_smap_cap * 2 : 32; smap_t *m = realloc(g_smap, sizeof *m * (size_t)nc); if(!m) return -1; g_smap = m; g_smap_cap = nc; }
        i = g_smap_n++;
    }
    smap_t *e = &g_smap[i];
    snprintf(e->key, sizeof e->key, "%s", key); snprintf(e->file, sizeof e->file, "%s", file);
    e->part = part; e->prefix = prefix; snprintf(e->etag, sizeof e->etag, "%s", etag ? etag : "");
    return i;
}
static void smap_load(void){
    FILE *f = fopen(CADENCE_STREAM_DIR "/index.tsv", "r");
    if(!f) return;
    char line[1200];
    while(fgets(line, sizeof line, f)){
        line[strcspn(line, "\r\n")] = 0;
        char *fld[5] = {0}; int k = 0; char *p = line;
        while(k < 5){ fld[k++] = p; p = strchr(p, '\t'); if(!p) break; *p++ = 0; }
        if(k < 2 || !fld[0][0] || strchr(fld[0], '/')) continue;
        char path[CAD_PATH_MAX]; snprintf(path, sizeof path, "%s/%s", CADENCE_STREAM_DIR, fld[0]);
        int64_t sz = file_size(path);
        int part = k >= 3 && !strcmp(fld[2], "part");
        int64_t prefix = k >= 4 ? atoll(fld[3]) : 0;
        if(sz < 0 || (!part && sz == 0)) continue;
        if(part && prefix > sz) prefix = sz;
        smap_put_locked(fld[1], fld[0], part, prefix, k >= 5 ? fld[4] : "");
    }
    fclose(f);
}
static void smap_save_locked(void){
    char *b = malloc((size_t)g_smap_n * (CAD_KEY_MAX + 360) + 1); if(!b) return;
    size_t o = 0;
    for(int i = 0; i < g_smap_n; i++){
        const smap_t *e = &g_smap[i];
        if(e->part) o += (size_t)sprintf(b + o, "%s\t%s\tpart\t%lld\t%s\n", e->file, e->key, (long long)e->prefix, e->etag);
        else o += (size_t)sprintf(b + o, "%s\t%s\n", e->file, e->key);
    }
    if(sd_write_begin()){ write_file_atomic(CADENCE_STREAM_DIR "/index.tsv", b, o, 0644); sd_write_end(); }
    free(b);
}
static int complete_locked(const char *key){ int i = smap_find(key); return i >= 0 && !g_smap[i].part; }
int cadence_stream_ready(const char *key, char *path, size_t cap){
    pthread_mutex_lock(&g_mu);
    int i = smap_find(key), ok = i >= 0 && !g_smap[i].part;
    if(ok) snprintf(path, cap, "%s/%s", CADENCE_STREAM_DIR, g_smap[i].file);
    pthread_mutex_unlock(&g_mu);
    return ok && file_size(path) > 0;
}
int cadence_stream_status(const char *key, cadence_stream_st *o){
    memset(o, 0, sizeof *o);
    pthread_mutex_lock(&g_mu);
    int i = smap_find(key);
    if(i >= 0){
        snprintf(o->path, sizeof o->path, "%s/%s", CADENCE_STREAM_DIR, g_smap[i].file);
        o->complete = !g_smap[i].part;
        o->have_from0 = g_smap[i].prefix;
    }
    if(g_sa.key[0] && !strcmp(g_sa.key, key) && g_sa.file[0]){
        snprintf(o->path, sizeof o->path, "%s/%s", CADENCE_STREAM_DIR, g_sa.file);
        o->active = 1; o->complete = g_sa.complete; o->total = g_sa.total; o->have = g_sa.have; o->rate = g_sa.rate;
        o->have_from0 = cad_ranges_end_from(&g_sa.have, 0);
    }
    if(o->complete && !o->total) o->total = file_size(o->path);
    int r = o->path[0] != 0;
    pthread_mutex_unlock(&g_mu);
    return r;
}
void cadence_stream_seek(const char *key, int64_t byte){
    pthread_mutex_lock(&g_mu);
    if(g_sa.key[0] && !strcmp(g_sa.key, key)) g_sa.want = byte;
    pthread_mutex_unlock(&g_mu);
    wake();
}
int cadence_stream_failed(const char *key, char *code, size_t cap){
    pthread_mutex_lock(&g_mu);
    int f = g_fail_key[0] && !strcmp(g_fail_key, key);
    if(f) snprintf(code, cap, "%s", g_fail_code);
    pthread_mutex_unlock(&g_mu);
    return f;
}
void cadence_stream_want(const char *now_key, const char *now_title, const char *now_artist,
                         const char *next_key, const char *next_title, const char *next_artist){
    pthread_mutex_lock(&g_mu);
    int changed = strcmp(g_want_now, now_key ? now_key : "") || strcmp(g_want_next, next_key ? next_key : "");
    snprintf(g_want_now, sizeof g_want_now, "%s", now_key ? now_key : "");
    snprintf(g_want_next, sizeof g_want_next, "%s", next_key ? next_key : "");
    snprintf(g_names[0].key, sizeof g_names[0].key, "%s", now_key ? now_key : "");
    snprintf(g_names[0].title, sizeof g_names[0].title, "%s", now_title ? now_title : "");
    snprintf(g_names[0].artist, sizeof g_names[0].artist, "%s", now_artist ? now_artist : "");
    snprintf(g_names[1].key, sizeof g_names[1].key, "%s", next_key ? next_key : "");
    snprintf(g_names[1].title, sizeof g_names[1].title, "%s", next_title ? next_title : "");
    snprintf(g_names[1].artist, sizeof g_names[1].artist, "%s", next_artist ? next_artist : "");
    if(changed && now_key && !strcmp(g_fail_key, now_key) && cad_mono_ms() - g_fail_at > 3000) g_fail_key[0] = 0;   /* a new try */
    pthread_mutex_unlock(&g_mu);
    if(changed) wake();
}
static char g_dl_key[CAD_KEY_MAX];
static int g_slow;
static int dl_cancel(void *ctx){
    (void)ctx;
    pthread_mutex_lock(&g_mu);
    int keep = !strcmp(g_dl_key, g_want_now) || !strcmp(g_dl_key, g_want_next);
    pthread_mutex_unlock(&g_mu);
    return !keep || !atomic_load(&g_wifi) || !cadence_linked();
}
typedef struct { char name[192]; time_t t; int64_t sz; } sent_t;
static int sent_cmp(const void *a, const void *b){ time_t x = ((const sent_t *)a)->t, y = ((const sent_t *)b)->t; return (x > y) - (x < y); }
/* keep the stream cache under its cap (and 10 % of the free space), oldest first, never the current or next song */
static void stream_prune(void){
    DIR *d = opendir(CADENCE_STREAM_DIR);
    if(!d) return;
    sent_t *v = NULL; int n = 0, cap = 0; int64_t total = 0;
    struct dirent *e;
    while((e = readdir(d))){
        if(e->d_name[0] == '.' || !strcmp(e->d_name, "index.tsv") || strlen(e->d_name) >= sizeof v->name) continue;
        char p[CAD_PATH_MAX]; snprintf(p, sizeof p, "%s/%s", CADENCE_STREAM_DIR, e->d_name);
        struct stat st; if(stat(p, &st)) continue;
        if(n == cap){ int nc = cap ? cap * 2 : 32; sent_t *m = realloc(v, sizeof *m * (size_t)nc); if(!m) break; v = m; cap = nc; }
        snprintf(v[n].name, sizeof v[n].name, "%s", e->d_name); v[n].t = st.st_mtime; v[n].sz = st.st_size; total += st.st_size; n++;
    }
    closedir(d);
    int64_t limit = STREAM_CAP, fr = card_free();
    if(fr >= 0 && (fr + total) / 10 < limit) limit = (fr + total) / 10;
    qsort(v, (size_t)n, sizeof *v, sent_cmp);
    pthread_mutex_lock(&g_mu);
    int k1 = smap_find(g_want_now), k2 = smap_find(g_want_next);
    const char *keep1 = k1 >= 0 ? g_smap[k1].file : NULL, *keep2 = k2 >= 0 ? g_smap[k2].file : NULL;
    const char *keep3 = g_sa.file[0] ? g_sa.file : NULL;
    int dropped = 0;
    for(int i = 0; i < n && total > limit; i++){
        if((keep1 && !strcmp(keep1, v[i].name)) || (keep2 && !strcmp(keep2, v[i].name)) || (keep3 && !strcmp(keep3, v[i].name))) continue;
        char p[CAD_PATH_MAX]; snprintf(p, sizeof p, "%s/%s", CADENCE_STREAM_DIR, v[i].name);
        if(sd_write_begin()){ if(unlink(p) == 0){ total -= v[i].sz; dropped++; } sd_write_end(); }
        for(int j = 0; j < g_smap_n; j++) if(!strcmp(g_smap[j].file, v[i].name)){ g_smap[j] = g_smap[--g_smap_n]; break; }
    }
    if(dropped) smap_save_locked();
    pthread_mutex_unlock(&g_mu);
    free(v);
}
static const char *ext_for(const char *ctype){
    if(strcasestr(ctype, "flac")) return "flac";
    if(strcasestr(ctype, "mp4") || strcasestr(ctype, "m4a") || strcasestr(ctype, "aac")) return "m4a";
    if(strcasestr(ctype, "opus")) return "opus";
    if(strcasestr(ctype, "ogg")) return "ogg";
    if(strcasestr(ctype, "wav")) return "wav";
    return "mp3";
}
/* one ranged GET of the active song into its file */
typedef struct {
    int fd; int64_t at, stop_at, t0, bytes, last_note; int reset, boundary, reseek, fail;
    char tag[12], hex[41];
} sget_t;
static int sget_head(void *ctx, const cad_resp *r){
    sget_t *g = ctx;
    if(r->status != 200 && r->status != 206) return -1;
    pthread_mutex_lock(&g_mu);
    if(r->status == 200 && g->at > 0){              /* the file changed on the server (If-Range): from the start */
        memset(&g_sa.have, 0, sizeof g_sa.have); g->at = 0; g->reset = 1;
    }
    if(r->status == 206 && r->range_start != g->at){ pthread_mutex_unlock(&g_mu); return -1; }
    int64_t total = r->status == 206 && r->range_total > 0 ? r->range_total : r->has_length ? r->content_length : -1;
    if(total > 0) g_sa.total = total;
    if(r->etag[0]) snprintf(g_sa.etag, sizeof g_sa.etag, "%s", r->etag);
    if(r->repr_digest[0]) snprintf(g_sa.digest, sizeof g_sa.digest, "%s", r->repr_digest);
    if(!g_sa.file[0]){                               /* the name, now that the type is known */
        const char *t = "", *a = "";
        for(int k = 0; k < 2; k++) if(!strcmp(g_names[k].key, g_sa.key)){ t = g_names[k].title; a = g_names[k].artist; }
        cad_stream_name(t, a, g->tag, ext_for(r->content_type), g_sa.file, sizeof g_sa.file);
        int k = smap_find(g_sa.key);
        if(k < 0 || g_smap[k].part) smap_put_locked(g_sa.key, g_sa.file, 1, 0, g_sa.etag);   /* findable at once (covers, plays) */
    }
    char path[CAD_PATH_MAX]; snprintf(path, sizeof path, "%s/%s", CADENCE_STREAM_DIR, g_sa.file);
    pthread_mutex_unlock(&g_mu);
    if(!sd_write_begin()){ g->fail = 1; return -1; }
    g->fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if(g->fd >= 0 && g->reset && ftruncate(g->fd, 0)){ close(g->fd); g->fd = -1; }
    sd_write_end();
    if(g->fd < 0){ g->fail = 1; return -1; }
    return 0;
}
static int sget_sink(void *ctx, const char *p, size_t n){
    sget_t *g = ctx;
    if(g->stop_at > 0 && g->at + (int64_t)n > g->stop_at) n = (size_t)(g->stop_at - g->at);   /* up to the next held run */
    if(n){
        if(!sd_write_begin()){ g->fail = 1; return -1; }
        ssize_t w = pwrite(g->fd, p, n, g->at);
        sd_write_end();
        if(w != (ssize_t)n){ g->fail = errno == ENOSPC ? 2 : 1; return -1; }
    }
    int64_t a = g->at; g->at += (int64_t)n; g->bytes += (int64_t)n;
    int64_t el = cad_mono_ms() - g->t0;
    pthread_mutex_lock(&g_mu);
    cad_ranges_add(&g_sa.have, a, g->at);
    if(el > 400) g_sa.rate = (double)g->bytes * 1000.0 / (double)el;
    int pct = g_sa.total > 0 ? (int)(cad_ranges_end_from(&g_sa.have, 0) * 100 / g_sa.total) : 0;
    g_st.stream_pct = pct;
    /* the player asked for a part far from here (a seek): stop and fetch that first */
    int64_t want = g_sa.want;
    if(want >= 0){
        if(cad_ranges_end_from(&g_sa.have, want) != want || (want >= g->at && want < g->at + (int64_t)(g_sa.rate * 3 + 65536))) g_sa.want = -1;
        else g->reseek = 1;
    }
    pthread_mutex_unlock(&g_mu);
    if(g->at - g->last_note >= 32768){ g->last_note = g->at; ui_notify(UI_WAKE_CADENCE); }
    if(g->stop_at > 0 && g->at >= g->stop_at){ g->boundary = 1; return -1; }
    return g->reseek ? -1 : 0;
}
/* the whole file's SHA-256 against Repr-Digest, one read: 1 ok or no digest, 0 mismatch, -1 read error */
static int stream_digest_ok(const char *path, const char *digest){
    unsigned char want[32], got[32];
    if(!cad_repr_digest_sha256(digest, want)) return 1;
    int fd = open(path, O_RDONLY | O_CLOEXEC); if(fd < 0) return -1;
    mbedtls_sha256_context c; mbedtls_sha256_init(&c); mbedtls_sha256_starts(&c, 0);
    char *b = malloc(65536); ssize_t k; int bad = !b;
    while(b && (k = read(fd, b, 65536)) > 0) mbedtls_sha256_update(&c, (unsigned char *)b, (size_t)k);
    if(b && k < 0) bad = 1;
    free(b); close(fd);
    mbedtls_sha256_finish(&c, got); mbedtls_sha256_free(&c);
    return bad ? -1 : !memcmp(got, want, 32);
}
static void stream_fail(const char *key, const char *code){
    pthread_mutex_lock(&g_mu);
    snprintf(g_fail_key, sizeof g_fail_key, "%s", key); snprintf(g_fail_code, sizeof g_fail_code, "%s", code); g_fail_at = cad_mono_ms();
    pthread_mutex_unlock(&g_mu);
    LOG("stream failed: %s (%s)", key, code);
}
/* fetch one song until it is whole, the person moved on, or it failed */
static void stream_song(const char *key){
    char hex[41], hk[CAD_KEY_MAX + 16], enc[CAD_KEY_MAX * 3], path[CAD_KEY_MAX * 3 + 64];
    const char *profile = g_slow >= 2 ? "stream-low" : "stream";   /* Q11: two slow downloads drop to 192 kbps */
    snprintf(hk, sizeof hk, "%s%s", key, profile); sha1_hex(hk, hex);
    cad_urlenc(key, enc, sizeof enc);
    snprintf(path, sizeof path, "/api/device/v1/songs/%s/audio?profile=%s", enc, profile);
    if(!card_ready() || !sd_write_begin()){ sleep(2); return; }
    mkdirs(CADENCE_STREAM_DIR, 1);
    sd_write_end();
    pthread_mutex_lock(&g_mu);
    memset(&g_sa, 0, sizeof g_sa);
    snprintf(g_sa.key, sizeof g_sa.key, "%s", key); snprintf(g_sa.profile, sizeof g_sa.profile, "%s", profile);
    g_sa.want = -1;
    int i = smap_find(key);
    if(i >= 0 && g_smap[i].part){                    /* a part from before: resume what it holds from the start */
        snprintf(g_sa.file, sizeof g_sa.file, "%s", g_smap[i].file); snprintf(g_sa.etag, sizeof g_sa.etag, "%s", g_smap[i].etag);
        if(g_smap[i].prefix > 0 && g_sa.etag[0]) cad_ranges_add(&g_sa.have, 0, g_smap[i].prefix);
    }
    snprintf(g_st.stream_key, sizeof g_st.stream_key, "%s", key); g_st.stream_pct = 0;
    pthread_mutex_unlock(&g_mu);
    int64_t t_start = cad_mono_ms(), got_bytes = 0;
    int tries = 0, digest_retry = 0;
    for(;;){
        if(dl_cancel(NULL)) break;
        int64_t from = 0, to = -1;
        pthread_mutex_lock(&g_mu);
        int64_t at = g_sa.want >= 0 ? g_sa.want : 0;
        int gap = g_sa.total > 0 || g_sa.have.n == 0 ? cad_ranges_gap(&g_sa.have, at, g_sa.total, &from, &to) : 1;
        if(g_sa.total <= 0 && g_sa.have.n){ from = cad_ranges_end_from(&g_sa.have, 0); to = -1; }
        if(g_sa.want >= 0 && cad_ranges_end_from(&g_sa.have, g_sa.want) == g_sa.want){
            /* a seek target in the middle of a gap: start a little before it (the decoder needs a frame start) */
            from = g_sa.want > 16384 ? g_sa.want - 16384 : 0;   /* held bytes written again are the same bytes */
        }
        g_sa.want = -1;
        char etag[128]; snprintf(etag, sizeof etag, "%s", g_sa.etag);
        int have_any = g_sa.have.n > 0;
        pthread_mutex_unlock(&g_mu);
        if(!gap){                                    /* everything is here */
            char full[CAD_PATH_MAX]; pthread_mutex_lock(&g_mu); snprintf(full, sizeof full, "%s/%s", CADENCE_STREAM_DIR, g_sa.file);
            char digest[128]; snprintf(digest, sizeof digest, "%s", g_sa.digest); pthread_mutex_unlock(&g_mu);
            int ok = stream_digest_ok(full, digest);
            if(ok == 0){
                LOG("stream digest mismatch: %s", key);
                if(sd_write_begin()){ unlink(full); sd_write_end(); }
                pthread_mutex_lock(&g_mu); int k = smap_find(key); if(k >= 0){ g_smap[k] = g_smap[--g_smap_n]; smap_save_locked(); }
                memset(&g_sa.have, 0, sizeof g_sa.have); g_sa.file[0] = 0; g_sa.etag[0] = 0; pthread_mutex_unlock(&g_mu);
                if(digest_retry++ == 0) continue;     /* one fresh try, then the error */
                stream_fail(key, "digest"); return;
            }
            pthread_mutex_lock(&g_mu);
            g_sa.complete = 1;
            smap_put_locked(key, g_sa.file, 0, g_sa.total, "");
            smap_save_locked();
            g_st.stream_pct = 100;
            double rate = g_sa.rate;
            pthread_mutex_unlock(&g_mu);
            /* slow = under 60 KB/s of transfer (a 320 kbps song needs 40): counted toward stream-low */
            int64_t ms = cad_mono_ms() - t_start;
            if(got_bytes > 0 && ms > 3000 && rate > 0 && rate < 60 * 1024) g_slow++;
            else if(g_slow < 2) g_slow = 0;
            LOG("stream ready: %s -> %s (%lld bytes in %lld ms)", key, g_sa.file, (long long)got_bytes, (long long)ms);
            ui_notify(UI_WAKE_CADENCE);
            return;
        }
        cad_url u; char tok[160];
        if(!target(&u, tok)){ sleep(1); continue; }
        char hdr[300] = "";
        if(from > 0 || have_any){
            int o = snprintf(hdr, sizeof hdr, "Range: bytes=%lld-\r\n", (long long)from);
            if(etag[0] && o > 0) snprintf(hdr + o, sizeof hdr - (size_t)o, "If-Range: %s\r\n", etag);
        }
        sget_t g; memset(&g, 0, sizeof g);
        g.fd = -1; g.at = from; g.stop_at = to > 0 ? to : 0; g.t0 = cad_mono_ms();
        snprintf(g.tag, sizeof g.tag, "%.8s", hex);
        cad_req rq; memset(&rq, 0, sizeof rq);
        rq.url = &u; rq.method = "GET"; rq.path = path; rq.token = tok; rq.headers = hdr[0] ? hdr : NULL;
        rq.sink = sget_sink; rq.sctx = &g; rq.on_head = sget_head; rq.cancel = dl_cancel; rq.idle_ms = 15000;
        cad_resp resp;
        int r = cad_http_do(&rq, &resp);
        got_bytes += g.bytes;
        if(g.fd >= 0){ if(sd_write_begin()){ fsync(g.fd); sd_write_end(); } close(g.fd); }
        /* keep the part findable after a restart: its name, ETag and what it holds from the start */
        pthread_mutex_lock(&g_mu);
        if(g_sa.file[0] && !g_sa.complete){ smap_put_locked(key, g_sa.file, 1, cad_ranges_end_from(&g_sa.have, 0), g_sa.etag); smap_save_locked(); }
        pthread_mutex_unlock(&g_mu);
        if(g.boundary || g.reseek){ tries = 0; continue; }
        if(r == CH_OK && (resp.status == 200 || resp.status == 206)){
            pthread_mutex_lock(&g_mu);
            if(g_sa.total <= 0) g_sa.total = g.at;   /* no length given: the body's end is the file's */
            pthread_mutex_unlock(&g_mu);
            tries = 0; continue;
        }
        if(g.fail == 2){ stream_fail(key, "card_full"); cadence_toast("Card full: couldn't load the song."); return; }
        if(g.fail){ stream_fail(key, "card"); return; }
        if(r == CH_E_CANCEL) break;
        if(r == CH_OK){
            if(resp.status == 401){ stream_fail(key, "unlinked"); common_status(401, ""); return; }
            if(resp.status == 404 || resp.status == 410){ stream_fail(key, "not_found"); return; }
            if(resp.status == 416){                  /* what we hold no longer fits: from the start */
                pthread_mutex_lock(&g_mu); memset(&g_sa.have, 0, sizeof g_sa.have); g_sa.etag[0] = 0; g_sa.total = 0; pthread_mutex_unlock(&g_mu);
                continue;
            }
            if(resp.status == 503 || resp.status == 429){   /* being made (transcoding) or too many: wait as told */
                int ra = resp.retry_after > 0 ? resp.retry_after : resp.status == 429 ? 30 : 3;
                for(int s = 0; s < ra * 5 && !dl_cancel(NULL); s++) usleep(200000);
                continue;
            }
        }
        /* the network: bytes came, so the link works: count again. Nothing held yet: a few quick tries, then the error
         * (the queue shows it). A part already playing: patient, about 40 s (a Wi-Fi drop and its reconnect), while the
         * player goes on with what it holds; the part stays for later either way */
        if(g.bytes > 0) tries = 0;
        LOG("stream %s: %s (status %d), try %d", key, cad_http_err(r), r == CH_OK ? resp.status : 0, tries + 1);
        if(++tries >= (have_any ? 8 : 4)){ stream_fail(key, "network"); return; }
        int wait_s = have_any ? (tries * 2 < 8 ? tries * 2 : 8) : tries;
        for(int s = 0; s < wait_s * 5 && !dl_cancel(NULL); s++) usleep(200000);
    }
    pthread_mutex_lock(&g_mu);
    if(!strcmp(g_sa.key, key) && !g_sa.complete) g_sa.key[0] = 0;   /* moved on: the part stays for later */
    pthread_mutex_unlock(&g_mu);
}
static void *dl_worker(void *arg){
    (void)arg;
    lowest_priority();
    pthread_mutex_lock(&g_mu); smap_load(); pthread_mutex_unlock(&g_mu);
    for(;;){
        char key[CAD_KEY_MAX] = "";
        pthread_mutex_lock(&g_mu);
        for(;;){
            int ready_now = !g_want_now[0] || complete_locked(g_want_now) || !strcmp(g_fail_key, g_want_now);
            int ready_next = !g_want_next[0] || complete_locked(g_want_next) || !strcmp(g_fail_key, g_want_next);
            if(atomic_load(&g_wifi) && linked_locked()){
                if(!ready_now){ snprintf(key, sizeof key, "%s", g_want_now); break; }
                if(!ready_next){ snprintf(key, sizeof key, "%s", g_want_next); break; }
            }
            struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_sec += 1;
            pthread_cond_timedwait(&g_cv, &g_mu, &ts);
        }
        snprintf(g_dl_key, sizeof g_dl_key, "%s", key);
        pthread_mutex_unlock(&g_mu);
        stream_song(key);
        stream_prune();
        ui_notify(UI_WAKE_CADENCE);
    }
    return NULL;
}

/* ================================================================ sync (linked-devices.md 6) */
typedef struct { char path[CAD_PATH_MAX], art[128]; } mcover;
typedef struct { char key[CAD_KEY_MAX], name[CAD_TXT], path[CAD_PATH_MAX]; } mplaylist;
typedef struct {
    cad_mfile *files; int nfiles, cap;
    char **keep; int nkeep, kcap;
    mcover *covers; int ncovers, ccap;
    mplaylist *pls; int npls, pcap;
    int complete, bad, off;
    char etag[96], folder[96];   /* folder: sync.folder, from hello, then the head's */
} manifest;
static void manifest_free(manifest *m){
    free(m->files);
    for(int i = 0; i < m->nkeep; i++) free(m->keep[i]);
    free(m->keep); free(m->covers); free(m->pls);
    memset(m, 0, sizeof *m);
}
#define GROW(arr, n, cap, init) do{ if((n) == (cap)){ int nc_ = (cap) ? (cap) * 2 : (init); void *p_ = realloc((arr), sizeof *(arr) * (size_t)nc_); if(!p_) return -1; (arr) = p_; (cap) = nc_; } }while(0)
static int manifest_line(void *ctx, char *line, size_t n, int truncated){
    manifest *m = ctx;
    if(truncated){ m->bad++; return 0; }
    cad_rec r;
    if(!cad_parse_record(line, n, &r)) return 0;
    switch(r.t){
    case CR_HEAD:
        snprintf(m->etag, sizeof m->etag, "%s", r.etag); m->off = !strcmp(r.mode, "off");
        if(r.folder[0] && cad_folder_ok(r.folder)) snprintf(m->folder, sizeof m->folder, "%s", r.folder);
        break;
    case CR_FILE:
        if(!r.key[0] || !r.rev[0] || !cad_path_in(r.path, m->folder) || r.size > 4294967295LL){ m->bad++; break; }   /* never a path outside F/ */
        if(m->nfiles >= SYNC_FILES_MAX){ m->bad++; break; }
        GROW(m->files, m->nfiles, m->cap, 256);
        { cad_mfile *f = &m->files[m->nfiles++]; memset(f, 0, sizeof *f);
          snprintf(f->key, sizeof f->key, "%s", r.key); snprintf(f->rev, sizeof f->rev, "%s", r.rev);
          snprintf(f->path, sizeof f->path, "%s", r.path); snprintf(f->sha256, sizeof f->sha256, "%s", r.sha256);
          f->size = r.size > 0 ? r.size : 8000000; f->size_exact = r.size_exact; }
        break;
    case CR_KEEP:
        GROW(m->keep, m->nkeep, m->kcap, 16);
        m->keep[m->nkeep] = strdup(r.key);
        if(m->keep[m->nkeep]) m->nkeep++;
        break;
    case CR_COVER:
        if(!cad_path_in(r.path, m->folder) || !r.art[0]) break;
        GROW(m->covers, m->ncovers, m->ccap, 32);
        snprintf(m->covers[m->ncovers].path, sizeof m->covers[0].path, "%s", r.path);
        snprintf(m->covers[m->ncovers].art, sizeof m->covers[0].art, "%s", r.art);
        m->ncovers++;
        break;
    case CR_PLAYLIST:
        if(!r.key[0] || !cad_path_in(r.path, m->folder)) break;
        GROW(m->pls, m->npls, m->pcap, 8);
        snprintf(m->pls[m->npls].key, sizeof m->pls[0].key, "%s", r.key);
        snprintf(m->pls[m->npls].name, sizeof m->pls[0].name, "%s", r.name[0] ? r.name : r.key);
        snprintf(m->pls[m->npls].path, sizeof m->pls[0].path, "%s", r.path);
        m->npls++;
        break;
    case CR_END: m->complete = 1; break;
    default: break;
    }
    return 0;
}
static int manifest_sink(void *ctx, const char *p, size_t n){ return cad_lines_feed(ctx, p, n); }
static atomic_int g_sync_stop;
static int sync_cancel(void *ctx){ (void)ctx; return atomic_load(&g_sync_stop) || !atomic_load(&g_wifi) || !cadence_linked(); }
static void sync_status(int state, const char *note){
    pthread_mutex_lock(&g_mu);
    g_st.sync_state = state;
    if(note) snprintf(g_st.sync_note, sizeof g_st.sync_note, "%s", note);
    pthread_mutex_unlock(&g_mu);
    ui_notify(UI_WAKE_CADENCE);
}
static int64_t g_prog_base;
static int sync_progress(int64_t done, int64_t total){
    (void)total;
    pthread_mutex_lock(&g_mu);
    if(done < g_prog_base) g_prog_base = 0;
    g_st.sync_bytes_done += done - g_prog_base; g_prog_base = done;
    pthread_mutex_unlock(&g_mu);
    return 0;
}
static int64_t idx_have_size(void *ctx, const char *rel){
    (void)ctx;
    char p[CAD_PATH_MAX + 32]; snprintf(p, sizeof p, "%s/%s", CADENCE_SD_ROOT, rel);
    return file_size(p);
}
/* rmdir empty folders from rel's folder up to sync.folder (or the top folder of a path from an older folder) */
static void prune_dirs(const char *rel){
    char p[CAD_PATH_MAX + 32]; snprintf(p, sizeof p, "%s/%s", CADENCE_SD_ROOT, rel);
    char top[96]; pthread_mutex_lock(&g_mu); snprintf(top, sizeof top, "%s", g_folder); pthread_mutex_unlock(&g_mu);
    if(strncasecmp(rel, top, strlen(top)) || rel[strlen(top)] != '/') snprintf(top, sizeof top, "%.*s", (int)strcspn(rel, "/"), rel);
    for(;;){
        char *s = strrchr(p, '/');
        if(!s) break;
        *s = 0;
        if(strlen(p) <= strlen(CADENCE_SD_ROOT) + 1 + strlen(top)) break;
        if(rmdir(p)) break;
    }
}
static int charging_now(void){ long cur = 0; int rep = -1; return power_charging(&cur, &rep) == 1; }
/* linked-devices.md 6.6: charging, or battery >= 40 % and the pass needs < 500 MB; stop at 20 % */
static int battery_ok(int64_t need, int running){
    if(charging_now()) return 1;
    int b = sys_read_battery(&SYS_DEV_PATHS);
    if(b < 0) return 1;                                /* unreadable (the preview): not a reason to refuse */
    if(running) return b >= 20;
    return b >= 40 && need < 500LL * 1024 * 1024;
}
/* GET a kept playlist's .m3u8 (6.5), write it at its path, and add its songs to playlists.pending for song.db */
static void fetch_playlists(const manifest *m, char **pending, size_t *plen, size_t *pcap){
    for(int i = 0; i < m->npls; i++){
        const mplaylist *p = &m->pls[i];
        char enc[CAD_KEY_MAX * 3], path[CAD_KEY_MAX * 3 + 48];
        cad_urlenc(p->key, enc, sizeof enc);
        snprintf(path, sizeof path, "/api/device/v1/sync/playlists/%s", enc);
        cad_url u; char tok[160];
        if(!target(&u, tok)) return;
        membuf mb = {0};
        cad_req rq; memset(&rq, 0, sizeof rq);
        rq.url = &u; rq.method = "GET"; rq.path = path; rq.token = tok; rq.sink = mem_sink; rq.sctx = &mb; rq.cancel = sync_cancel;
        cad_resp resp;
        if(cad_http_do(&rq, &resp) != CH_OK || resp.status != 200 || !mb.buf){ free(mb.buf); continue; }
        char full[CAD_PATH_MAX + 32]; snprintf(full, sizeof full, "%s/%s", CADENCE_SD_ROOT, p->path);
        if(sd_write_begin()){ mkdirs(full, 0); write_file_atomic(full, mb.buf, mb.len, 0644); sd_write_end(); }
        /* the song.db list: name \t absolute path ... (paths are relative to F/Playlists/) */
        size_t need = strlen(p->name) + 2 + mb.len * 2 + 64;
        if(*plen + need > *pcap){
            size_t nc = *pcap ? *pcap : 4096;
            while(nc < *plen + need) nc *= 2;
            char *nb = realloc(*pending, nc); if(!nb){ free(mb.buf); continue; }
            *pending = nb; *pcap = nc;
        }
        char *o = *pending + *plen;
        o += sprintf(o, "%s", p->name);
        for(char *line = strtok(mb.buf, "\r\n"); line; line = strtok(NULL, "\r\n")){
            if(line[0] == '#' || !line[0]) continue;
            const char *rel = line;
            if(!strncmp(rel, "../", 3)) rel += 3;
            char chk[CAD_PATH_MAX + 16]; snprintf(chk, sizeof chk, "%s/%s", m->folder, rel);
            if(!cad_path_in(chk, m->folder)) continue;
            o += sprintf(o, "\t%s/%s", CADENCE_SD_ROOT, chk);
        }
        *o++ = '\n';
        *plen = (size_t)(o - *pending);
        free(mb.buf);
    }
}
/* the .m3u8 files this Disc wrote (Cadence/.cadence/playlists.txt): one no longer in a complete manifest is deleted.
 * Only files from that list are touched, never one the person put in Cadence/Playlists. */
#define PLAYLISTS_WRITTEN CADENCE_MUSIC_DIR "/.cadence/playlists.txt"
static void prune_playlists(const manifest *m){
    FILE *f = fopen(PLAYLISTS_WRITTEN, "r");
    if(f){
        char line[CAD_PATH_MAX + 4];
        while(fgets(line, sizeof line, f)){
            line[strcspn(line, "\r\n")] = 0;
            if(!line[0] || !cad_path_safe(line) || !strstr(line, "/Playlists/")) continue;   /* written by this Disc, any folder */
            int keep = 0;
            for(int i = 0; i < m->npls && !keep; i++) keep = !strcmp(m->pls[i].path, line);
            if(keep) continue;
            char full[CAD_PATH_MAX + 32]; snprintf(full, sizeof full, "%s/%s", CADENCE_SD_ROOT, line);
            if(sd_write_begin()){ unlink(full); sd_write_end(); }
        }
        fclose(f);
    }
    size_t cap = 64 + (size_t)m->npls * (CAD_PATH_MAX + 1), n = 0;
    char *b = malloc(cap);
    if(!b) return;
    for(int i = 0; i < m->npls; i++) n += (size_t)snprintf(b + n, cap - n, "%s\n", m->pls[i].path);
    if(sd_write_begin()){ mkdirs(PLAYLISTS_WRITTEN, 0); write_file_atomic(PLAYLISTS_WRITTEN, b, n, 0644); sd_write_end(); }
    free(b);
}
static void sync_report(const char *state, int have, int total, int64_t bytes, const char *fail_json){
    char *body = malloc(24 * 1024), buf[512]; cad_resp resp;
    if(!body) return;
    snprintf(body, 24 * 1024, "{\"state\":\"%s\",\"have\":%d,\"total\":%d,\"bytes\":%lld,\"free\":%lld,\"failed\":%s}",
             state, have, total, (long long)bytes, (long long)card_free(), fail_json);
    call("POST", "/api/device/v1/sync/report", body, buf, sizeof buf, &resp, 1);
    free(body);
}
static void fail_add(char *fj, size_t cap, size_t *o, int *count, const char *key, const char *code){
    if(*count >= 50) return;
    char q[700]; if(cad_json_quote(q, sizeof q, key) < 0) return;
    if(*o + strlen(q) + 48 >= cap) return;
    *o += (size_t)snprintf(fj + *o, cap - *o, "%s{\"key\":%s,\"code\":\"%s\"}", *count ? "," : "", q, code);
    (*count)++;
}
static int sync_pass(void){
    if(!card_ready()){ sync_status(CAD_SYNC_FAILED, "No microSD card."); return 0; }
    if(scanner_active()){ sync_status(CAD_SYNC_IDLE, "Waiting for the library scan."); return 0; }
    pthread_mutex_lock(&g_mu); int charging_only = g_st.sync_charging_only, mode = g_cfg.sync_mode; pthread_mutex_unlock(&g_mu);
    if(charging_only && !charging_now()){ sync_status(CAD_SYNC_IDLE, "Waiting for the charger."); return 0; }
    if(!battery_ok(0, 1)){ sync_status(CAD_SYNC_IDLE, "Battery low: sync waits for the charger."); return 0; }
    /* the card index first: "have" goes with the manifest request */
    pthread_mutex_lock(&g_mu);
    g_ix_loaded = 0; index_load_locked();
    cad_index ix = g_ix; g_ix.e = NULL; g_ix.n = g_ix.cap = 0; g_ix_loaded = 0;   /* this pass owns the index now */
    char acct[24]; snprintf(acct, sizeof acct, "%s", g_cfg.account_hash);
    char server[160]; snprintf(server, sizeof server, "%s", g_url.host);
    if(!g_done_etag[0]) etag_load_locked();
    char done_etag[96]; snprintf(done_etag, sizeof done_etag, "%s", g_done_etag);
    int adopt = g_sync_adopt; g_sync_adopt = 0;
    g_st.sync_done = g_st.sync_total = g_st.sync_failed = 0; g_st.sync_bytes_done = g_st.sync_bytes_total = 0;
    g_st.sync_other_account = 0;
    pthread_mutex_unlock(&g_mu);
    int64_t have_bytes = 0;
    for(int i = 0; i < ix.n; i++) have_bytes += ix.e[i].size;
#define GIVE_BACK() do{ pthread_mutex_lock(&g_mu); cad_index_free(&g_ix); g_ix = ix; g_ix_loaded = 1; pthread_mutex_unlock(&g_mu); }while(0)
    /* a card from another account: nothing is touched until the person says "Use this card" */
    if(ix.n > 0 && ix.account[0] && acct[0] && strcmp(ix.account, acct)){
        if(!adopt){
            pthread_mutex_lock(&g_mu); g_st.sync_other_account = 1; pthread_mutex_unlock(&g_mu);
            GIVE_BACK();
            sync_status(CAD_SYNC_IDLE, "Waiting for Use this card.");
            return 0;
        }
        snprintf(ix.account, sizeof ix.account, "%s", acct);
    }
    if(!ix.account[0]) snprintf(ix.account, sizeof ix.account, "%s", acct);
    snprintf(ix.server, sizeof ix.server, "%s", server);
    sync_status(CAD_SYNC_RUNNING, "Checking what to keep.");
    manifest m; memset(&m, 0, sizeof m);
    pthread_mutex_lock(&g_mu); snprintf(m.folder, sizeof m.folder, "%s", g_folder); pthread_mutex_unlock(&g_mu);
    cad_lines l;
    if(cad_lines_init(&l, 8192, manifest_line, &m)){ GIVE_BACK(); sync_status(CAD_SYNC_FAILED, "Out of memory."); return 0; }
    char path[200], hdr[160] = "";
    snprintf(path, sizeof path, "/api/device/v1/sync/manifest?free=%lld&have=%lld", (long long)card_free(), (long long)have_bytes);
    if(done_etag[0]) snprintf(hdr, sizeof hdr, "If-None-Match: %s\r\n", done_etag);
    cad_url u; char tok[160];
    if(!target(&u, tok)){ cad_lines_free(&l); GIVE_BACK(); sync_status(CAD_SYNC_FAILED, "Can't reach Cadence."); return 0; }
    cad_req rq; memset(&rq, 0, sizeof rq);
    rq.url = &u; rq.method = "GET"; rq.path = path; rq.token = tok; rq.headers = hdr[0] ? hdr : NULL;
    rq.sink = manifest_sink; rq.sctx = &l; rq.cancel = sync_cancel; rq.idle_ms = 60000;
    cad_resp resp;
    int r = cad_http_do(&rq, &resp);
    cad_lines_end(&l); cad_lines_free(&l);
    if(r == CH_OK && resp.status == 304){
        manifest_free(&m);
        int have = ix.n;
        GIVE_BACK();
        pthread_mutex_lock(&g_mu); g_st.sync_have = have; g_st.sync_last = now_ms(); pthread_mutex_unlock(&g_mu);
        sync_status(CAD_SYNC_DONE, "Up to date.");
        return 0;
    }
    if(r == CH_OK && resp.status == 429){
        /* too_many: the pass comes back once Retry-After is over (the worker waits on the hold) */
        manifest_free(&m); GIVE_BACK();
        hold_for(resp.retry_after);
        pthread_mutex_lock(&g_mu); g_sync_req = 1; pthread_mutex_unlock(&g_mu);
        sync_status(CAD_SYNC_IDLE, "Cadence is busy, sync tries again soon.");
        return 0;
    }
    if(r != CH_OK || resp.status != 200){
        if(resp.status == 401) common_status(401, "");
        manifest_free(&m); GIVE_BACK();
        sync_status(CAD_SYNC_FAILED, r != CH_OK ? "Can't reach Cadence." : "Cadence couldn't list the songs to keep.");
        return 0;
    }
    if(!m.etag[0]) snprintf(m.etag, sizeof m.etag, "%s", resp.etag);
    if(m.off){
        /* linked-devices.md 6.6: a manifest with mode "off" is never diffed: nothing added, nothing removed */
        int have = ix.n; int64_t bytes = 0;
        for(int i = 0; i < ix.n; i++) bytes += ix.e[i].size;
        manifest_free(&m); GIVE_BACK();
        pthread_mutex_lock(&g_mu); g_st.sync_have = have; g_st.sync_last = now_ms(); pthread_mutex_unlock(&g_mu);
        sync_report("done", have, have, bytes, "[]");
        sync_status(CAD_SYNC_IDLE, "Sync is off.");
        return 0;
    }
    cad_diff d;
    int complete = m.complete && !m.bad;
    if(cad_manifest_diff(&ix, m.files, m.nfiles, (const char *const *)m.keep, m.nkeep, complete, idx_have_size, NULL, &d)){
        manifest_free(&m); GIVE_BACK(); sync_status(CAD_SYNC_FAILED, "Out of memory."); return 0;
    }
    const int64_t margin = 64LL * 1024 * 1024;         /* the server's cap line already keeps keepFreeBytes free */
    int64_t budget = card_free() - margin + d.remove_bytes;
    int trimmed = cad_diff_fit(&d, m.files, budget);
    pthread_mutex_lock(&g_mu);
    g_st.sync_total = d.nadd; g_st.sync_bytes_total = d.add_bytes;
    pthread_mutex_unlock(&g_mu);
    LOG("sync: %d files (%s, mode %d), add %d, move %d, remove %d, keep %d, trimmed %d",
        m.nfiles, m.complete ? "complete" : "no end", mode, d.nadd, d.nmove, d.nremove, d.keep, trimmed);
    int changed = 0, failed = 0, nfail = 0, stopped = 0, refetch = 0;
    char *fail_json = malloc(20000); size_t fj = 1;
    if(!fail_json){ cad_diff_free(&d); manifest_free(&m); GIVE_BACK(); return 0; }
    fail_json[0] = '[';
    if(!battery_ok(d.add_bytes, 0)){ sync_status(CAD_SYNC_IDLE, "Battery low: sync waits for the charger."); stopped = 1; }
    /* removals first: they free space */
    for(int i = d.nremove - 1; i >= 0 && !stopped; i--){
        cad_idx_ent e = ix.e[d.remove[i]];
        char full[CAD_PATH_MAX + 32]; snprintf(full, sizeof full, "%s/%s", CADENCE_SD_ROOT, e.path);
        int64_t sz = file_size(full);
        if(!sd_write_begin()){ stopped = 1; break; }
        if(sz >= 0 && sz == e.size && unlink(full) == 0){ changed = 1; prune_dirs(e.path); }
        /* a file the person replaced (another size) is theirs now: it leaves the index but stays on the card */
        cad_index_journal(CADENCE_INDEX, &e, 1);
        sd_write_end();
        cad_index_del(&ix, d.remove[i]);
    }
    /* moves: same content, a new place */
    for(int i = 0; i < d.nmove && !stopped; i++){
        const cad_mfile *f = &m.files[d.move[i]];
        int j = cad_index_find_key(&ix, f->key); if(j < 0) continue;
        char from[CAD_PATH_MAX + 32], to[CAD_PATH_MAX + 32];
        snprintf(from, sizeof from, "%s/%s", CADENCE_SD_ROOT, ix.e[j].path);
        snprintf(to, sizeof to, "%s/%s", CADENCE_SD_ROOT, f->path);
        if(file_size(to) >= 0 || !sd_write_begin()) continue;
        mkdirs(to, 0);
        if(rename(from, to) == 0){ prune_dirs(ix.e[j].path); snprintf(ix.e[j].path, sizeof ix.e[j].path, "%s", f->path); cad_index_journal(CADENCE_INDEX, &ix.e[j], 0); changed = 1; }
        sd_write_end();
    }
    /* downloads, in manifest order, one at a time */
    for(int i = 0; i < d.nadd && !stopped; i++){
        if(sync_cancel(NULL)){ stopped = 1; break; }
        /* streaming comes first: wait while a song for playback is being fetched */
        for(int w = 0; w < 600; w++){
            pthread_mutex_lock(&g_mu);
            int busy = g_want_now[0] && !complete_locked(g_want_now) && strcmp(g_fail_key, g_want_now);
            pthread_mutex_unlock(&g_mu);
            if(!busy || sync_cancel(NULL)) break;
            usleep(500000);
        }
        if(!battery_ok(0, 1)){ sync_status(CAD_SYNC_PARTIAL, "Battery low: sync paused."); stopped = 1; break; }
        const cad_mfile *f = &m.files[d.add[i]];
        char final[CAD_PATH_MAX + 32]; snprintf(final, sizeof final, "%s/%s", CADENCE_SD_ROOT, f->path);
        char note[200]; snprintf(note, sizeof note, "Getting %d of %d.", i + 1, d.nadd);
        sync_status(CAD_SYNC_RUNNING, note);
        if(card_free() < f->size + margin){ sync_status(CAD_SYNC_PARTIAL, "Card full: sync stopped."); cadence_toast("Card full: sync stopped."); stopped = 1; break; }
        char hex[41], part[CAD_PATH_MAX], enc[CAD_KEY_MAX * 3], apath[CAD_KEY_MAX * 3 + 64], xrev[96] = "";
        sha1_hex(f->key, hex);
        if(!sd_write_begin()){ stopped = 1; break; }
        mkdirs(CADENCE_INCOMING_DIR, 1);
        sd_write_end();
        snprintf(part, sizeof part, "%s/%s.part", CADENCE_INCOMING_DIR, hex);
        cad_urlenc(f->key, enc, sizeof enc);
        snprintf(apath, sizeof apath, "/api/device/v1/songs/%s/audio?profile=sync", enc);
        int ra = 2, dr = DL_NET;
        g_prog_base = 0;
        for(int tries = 0; tries < 6; tries++){
            dr = download(apath, part, f->sha256[0] ? f->sha256 : NULL, sync_cancel, NULL, sync_progress, NULL, 0, &ra, xrev);
            if(dr == DL_DIGEST && tries == 0){ unlink(part); continue; }
            if(dr == DL_WAIT){ for(int s2 = 0; s2 < ra * 5 && !sync_cancel(NULL); s2++) usleep(200000); continue; }
            break;
        }
        if(dr == DL_STOP || dr == DL_CARD){ stopped = 1; break; }
        if(dr == DL_FULL){ sync_status(CAD_SYNC_PARTIAL, "Card full: sync stopped."); cadence_toast("Card full: sync stopped."); stopped = 1; break; }
        if(dr == DL_AUTH){ common_status(401, ""); stopped = 1; break; }
        if(dr == DL_OK && xrev[0] && strcmp(xrev, f->rev)){
            /* 5.2: the format guess was wrong; the manifest has another path for it now */
            unlink(part); refetch = 1; continue;
        }
        if(dr != DL_OK){
            failed++;
            fail_add(fail_json, 20000, &fj, &nfail, f->key, dr == DL_GONE ? "song_gone" : dr == DL_DIGEST ? "digest" : dr == DL_WAIT ? "transcoding" : "network");
            pthread_mutex_lock(&g_mu); g_st.sync_failed = failed; pthread_mutex_unlock(&g_mu);
            continue;
        }
        /* into place: never over a file Cadence did not write (the collision suffix, reported as path_taken) */
        char target_p[CAD_PATH_MAX + 48]; snprintf(target_p, sizeof target_p, "%s", final);
        char relpath[CAD_PATH_MAX]; snprintf(relpath, sizeof relpath, "%s", f->path);
        int j = cad_index_find_key(&ix, f->key);
        int own_path = cad_index_find_path(&ix, f->path) >= 0;
        if(file_size(target_p) >= 0 && !own_path){
            char *dot = strrchr(relpath, '.');
            char tail[16]; snprintf(tail, sizeof tail, "%s", dot ? dot : "");
            if(dot) *dot = 0;
            size_t rl = strlen(relpath);
            snprintf(relpath + rl, sizeof relpath - rl, " [%.6s]%s", hex, tail);
            snprintf(target_p, sizeof target_p, "%s/%s", CADENCE_SD_ROOT, relpath);
            fail_add(fail_json, 20000, &fj, &nfail, f->key, "path_taken");
        }
        if(!sd_write_begin()){ stopped = 1; break; }
        mkdirs(target_p, 0);
        int moved = rename(part, target_p) == 0;
        if(moved){
            if(j >= 0 && strcmp(ix.e[j].path, relpath)){   /* the old copy of this song elsewhere */
                char old[CAD_PATH_MAX + 32]; snprintf(old, sizeof old, "%s/%s", CADENCE_SD_ROOT, ix.e[j].path);
                if(file_size(old) == ix.e[j].size){ unlink(old); prune_dirs(ix.e[j].path); }
            }
            cad_idx_ent e; memset(&e, 0, sizeof e);
            snprintf(e.key, sizeof e.key, "%s", f->key); snprintf(e.rev, sizeof e.rev, "%s", f->rev);
            snprintf(e.path, sizeof e.path, "%s", relpath); e.size = file_size(target_p); e.written = time(NULL);
            cad_index_put(&ix, &e);
            cad_index_journal(CADENCE_INDEX, &e, 0);
            changed = 1;
        }
        sd_write_end();
        if(!moved){ failed++; continue; }
        pthread_mutex_lock(&g_mu); g_st.sync_done = i + 1; pthread_mutex_unlock(&g_mu);
        ui_notify(UI_WAKE_CADENCE);
    }
    /* covers for the album folders (cover.jpg, 360 px), when missing */
    for(int i = 0; i < m.ncovers && !stopped; i++){
        char full[CAD_PATH_MAX + 32]; snprintf(full, sizeof full, "%s/%s", CADENCE_SD_ROOT, m.covers[i].path);
        if(file_size(full) > 0) continue;
        char dir[CAD_PATH_MAX + 32]; snprintf(dir, sizeof dir, "%s", full);
        char *sl = strrchr(dir, '/'); if(!sl) continue; *sl = 0;
        struct stat st; if(stat(dir, &st) || !S_ISDIR(st.st_mode)) continue;   /* only beside songs that are here */
        char enc[200], apath[300], part[CAD_PATH_MAX + 40];
        cad_urlenc(m.covers[i].art, enc, sizeof enc);
        snprintf(apath, sizeof apath, "/api/device/v1/art/%s?s=360", enc);
        snprintf(part, sizeof part, "%s.part", full);
        int ra;
        if(download(apath, part, NULL, sync_cancel, NULL, NULL, NULL, 0, &ra, NULL) == DL_OK && sd_write_begin()){
            if(rename(part, full)) unlink(part);
            else changed = 1;
            sd_write_end();
        } else unlink(part);
    }
    /* the index, folded */
    if(sd_write_begin()){ mkdirs(CADENCE_INDEX, 0); cad_index_save(&ix, CADENCE_INDEX); sd_write_end(); }
    /* playlists, then song.db's lists after the rescan */
    if(!stopped){
        char *pend = NULL; size_t plen = 0, pcap = 0;
        fetch_playlists(&m, &pend, &plen, &pcap);
        if(complete) prune_playlists(&m);
        /* the .m3u8 files stay beside the songs (for other players); the Disc's own playlists are not touched: Cadence's
         * lists live in Apps > Cadence (owner decision), never in the Library */
        free(pend);
    }
    int have = ix.n; int64_t bytes = 0;
    for(int i = 0; i < ix.n; i++) bytes += ix.e[i].size;
    GIVE_BACK();
    pthread_mutex_lock(&g_mu);
    g_st.sync_have = have; g_st.sync_last = now_ms();
    int keep_etag = complete && !stopped && !failed && !refetch && !trimmed && strcmp(g_done_etag, m.etag);
    if(complete && !stopped && !failed && !refetch && !trimmed) snprintf(g_done_etag, sizeof g_done_etag, "%s", m.etag);
    pthread_mutex_unlock(&g_mu);
    if(keep_etag && sd_write_begin()){   /* on the card beside the songs: kept across reboots, gone with the card */
        char e[100]; int n = snprintf(e, sizeof e, "%s\n", m.etag);
        mkdirs(CADENCE_MUSIC_DIR "/.cadence", 1);
        write_file_atomic(ETAG_FILE, e, (size_t)n, 0644);
        sd_write_end();
    }
    (void)changed;                      /* no Library rescan: synced songs are Cadence's, not the Library's */
    snprintf(fail_json + fj, 20000 - fj, "]");
    const char *state = stopped || failed || !complete ? "partial" : "done";
    sync_report(state, have, m.nfiles, bytes, fail_json);
    free(fail_json);
    if(stopped){ pthread_mutex_lock(&g_mu); int st2 = g_st.sync_state; pthread_mutex_unlock(&g_mu); if(st2 == CAD_SYNC_RUNNING) sync_status(CAD_SYNC_PARTIAL, "Sync paused."); }
    else if(failed){ char n2[96]; snprintf(n2, sizeof n2, "%d song%s couldn't be copied.", failed, failed == 1 ? "" : "s"); sync_status(CAD_SYNC_PARTIAL, n2); }
    else if(trimmed){ char n2[96]; snprintf(n2, sizeof n2, "Card full: %d song%s left out.", trimmed, trimmed == 1 ? "" : "s"); sync_status(CAD_SYNC_PARTIAL, n2); }
    else sync_status(CAD_SYNC_DONE, "Up to date.");
    cad_diff_free(&d);
    manifest_free(&m);
    LOG("sync: done, %d on the card, %d failed%s%s", have, failed, stopped ? ", stopped" : "", refetch ? ", manifest again" : "");
#undef GIVE_BACK
    return refetch;
}
static void *sync_worker(void *arg){
    (void)arg;
    lowest_priority();
    int64_t next_auto = cad_mono_ms() + 60000;
    for(;;){
        pthread_mutex_lock(&g_mu);
        struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_sec += 2;
        if(!g_sync_req) pthread_cond_timedwait(&g_cv, &g_mu, &ts);
        int req = g_sync_req;
        int ok = linked_locked() && atomic_load(&g_wifi) && g_hold_until <= cad_mono_ms();
        if(req && ok) g_sync_req = 0;
        pthread_mutex_unlock(&g_mu);
        long cur = 0; int rep = -1;
        int charging = power_charging(&cur, &rep) == 1;
        if(!req && ok && charging && cad_mono_ms() >= next_auto){ req = 1; }   /* every 6 h while charging on Wi-Fi */
        if(!req || !ok) continue;
        atomic_store(&g_sync_stop, 0);
        if(sync_pass()) sync_pass();                   /* a rev changed under a download: the manifest once more */
        next_auto = cad_mono_ms() + 6LL * 3600 * 1000;
    }
    return NULL;
}

/* ================================================================ public */
void cadence_status_get(cadence_status *s){
    pthread_mutex_lock(&g_mu);
    *s = g_st;
    s->linked = linked_locked();
    s->wifi = atomic_load(&g_wifi);
    s->live = atomic_load(&g_live_up);
    snprintf(s->server, sizeof s->server, "%s", g_cfg.server);
    snprintf(s->device_name, sizeof s->device_name, "%s", g_cfg.device_name);
    snprintf(s->sync_folder, sizeof s->sync_folder, "%s", g_folder);
    snprintf(s->account_name, sizeof s->account_name, "%s", g_cfg.account_name);
    s->discord_show = g_cfg.discord_show; s->remote_on = g_cfg.remote_on; s->report_local = g_cfg.report_local;
    s->sync_cap = g_cfg.sync_cap; s->sync_mode = g_cfg.sync_mode; s->allow_http = g_cfg.allow_http;
    s->remote_volume_max = g_cadence_volmax;
    if(!s->sync_have && g_ix_loaded) s->sync_have = g_ix.n;
    pthread_mutex_unlock(&g_mu);
}
static int set_server_locked(const char *server){
    cad_url u;
    if(!cad_url_parse(server, &u)) return 0;
    char norm[200]; cad_url_format(&u, norm, sizeof norm);
    if(strcmp(norm, g_cfg.server)){ atomic_fetch_add(&g_net_gen, 1); }
    snprintf(g_cfg.server, sizeof g_cfg.server, "%s", norm);
    g_url = u;
    return 1;
}
void cadence_link_begin(const char *server){
    pthread_mutex_lock(&g_mu);
    if(!set_server_locked(server)){
        g_st.link_phase = CAD_LINK_FAILED; snprintf(g_st.link_error, sizeof g_st.link_error, "That address doesn't look right.");
        pthread_mutex_unlock(&g_mu); return;
    }
    cfg_save_locked();
    g_st.link_phase = CAD_LINK_CHECKING; g_st.link_error[0] = 0; g_st.user_code[0] = 0; g_st.verify_url[0] = 0;
    g_jobs = (g_jobs & ~J_LINK_POLL) | J_LINK_START;
    pthread_mutex_unlock(&g_mu);
    wake();
}
void cadence_link_cancel(void){
    pthread_mutex_lock(&g_mu);
    g_jobs &= ~(J_LINK_POLL | J_LINK_START);
    g_st.link_phase = CAD_LINK_NONE; g_st.user_code[0] = 0;
    pthread_mutex_unlock(&g_mu);
}
void cadence_unlink(void){
    /* tell Cadence (best effort, with the token still known), then forget it here: synced files and queued plays stay */
    pthread_mutex_lock(&g_mu);
    g_jobs |= J_UNLINK;
    pthread_mutex_unlock(&g_mu);
    wake();
    for(int i = 0; i < 20; i++){                       /* up to 2 s for the DELETE to go out */
        pthread_mutex_lock(&g_mu); int pending = g_jobs & J_UNLINK; pthread_mutex_unlock(&g_mu);
        if(!pending || !atomic_load(&g_wifi)) break;
        usleep(100000);
    }
    usleep(200000);
    pthread_mutex_lock(&g_mu);
    atomic_fetch_add(&g_net_gen, 1);
    forget_token_locked(NULL);
    g_st.link_phase = CAD_LINK_NONE; g_st.link_error[0] = 0;
    pthread_mutex_unlock(&g_mu);
    atomic_store(&g_sync_stop, 1);
    wake();
}
void cadence_set_allow_http(int on){ pthread_mutex_lock(&g_mu); g_cfg.allow_http = on; cfg_save_locked(); pthread_mutex_unlock(&g_mu); wake(); }
void cadence_sync_adopt(void){ pthread_mutex_lock(&g_mu); g_sync_adopt = 1; g_sync_req = 1; pthread_mutex_unlock(&g_mu); wake(); }
void cadence_plays_other(int send){
    FILE *in = send ? fopen(PLAYS_OTHER, "r") : NULL;
    if(in){
        char *line = malloc(8192);
        while(line && fgets(line, 8192, in)){ cad_play p; if(cad_play_parse(line, strlen(line), &p)) cad_queue_append(PLAYS_FILE, &p); }
        free(line); fclose(in);
    }
    unlink(PLAYS_OTHER);
    int q = cad_queue_count(PLAYS_FILE);
    pthread_mutex_lock(&g_mu); g_st.plays_other = 0; g_st.plays_queued = q; g_next_plays = 0; pthread_mutex_unlock(&g_mu);
    wake();
}
/* linked-devices.md 7.1: open while a Cadence screen is open, something plays or it charges; closed after 10 minutes paused with
 * the screen off on battery */
void cadence_live_want(int screen_open, int playing, int screen_on){
    static int64_t idle_since;
    long cur = 0; int rep = -1;
    int charging = power_charging(&cur, &rep) == 1;
    int64_t now = cad_mono_ms();
    int active = screen_open || playing || charging;
    if(active || screen_on) idle_since = 0;          /* the 10 minutes count with the screen off */
    else if(!idle_since) idle_since = now;
    int was = atomic_load(&g_live_wanted);
    int want = active || (was && (!idle_since || now - idle_since < 10 * 60000));
    if(atomic_exchange(&g_live_wanted, want) != want) wake();
}
void cadence_set_report_local(int on){ pthread_mutex_lock(&g_mu); g_cfg.report_local = on; cfg_save_locked(); pthread_mutex_unlock(&g_mu); }
void cadence_set_sync_mode(int mode, int64_t cap){
    pthread_mutex_lock(&g_mu);
    g_cfg.sync_mode = mode; g_cfg.sync_cap = cap;
    cfg_save_locked();
    g_jobs |= J_SETTINGS;
    pthread_mutex_unlock(&g_mu);
    wake();
}
void cadence_pick(const char *key, int add){
    pthread_mutex_lock(&g_mu);
    if(g_npicks < 16){ snprintf(g_picks[g_npicks].key, sizeof g_picks[0].key, "%s", key); g_picks[g_npicks].add = add; g_npicks++; }
    g_jobs |= J_PICKS;
    pthread_mutex_unlock(&g_mu);
    wake();
}
void cadence_sync_now(void){ pthread_mutex_lock(&g_mu); g_sync_req = 1; pthread_mutex_unlock(&g_mu); wake(); }
void cadence_refresh(void){
    pthread_mutex_lock(&g_mu);
    if(linked_locked()) g_jobs |= J_HELLO;
    pthread_mutex_unlock(&g_mu);
    wake();
}
void cadence_prepare(const char *const *keys, int n){
    pthread_mutex_lock(&g_mu);
    g_nprepare = 0;
    for(int i = 0; i < n && i < 3; i++) if(keys[i] && keys[i][0]) snprintf(g_prepare[g_nprepare++], CAD_KEY_MAX, "%s", keys[i]);
    if(g_nprepare) g_jobs |= J_PREPARE;
    pthread_mutex_unlock(&g_mu);
    wake();
}
void cadence_post_state(const char *json){
    char *c = strdup(json);
    if(!c) return;
    pthread_mutex_lock(&g_mu);
    free(g_state_json); g_state_json = c;
    g_jobs |= J_STATE;
    pthread_mutex_unlock(&g_mu);
    wake();
}
void cadence_post_ack(const char *id, int ok, const char *code){
    if(!id || !id[0]) return;
    pthread_mutex_lock(&g_mu);
    if(g_nacks < 8){ snprintf(g_acks[g_nacks].id, sizeof g_acks[0].id, "%s", id); snprintf(g_acks[g_nacks].code, sizeof g_acks[0].code, "%s", code ? code : ""); g_acks[g_nacks].ok = ok; g_nacks++; }
    g_jobs |= J_ACK;
    pthread_mutex_unlock(&g_mu);
    wake();
}
void cadence_play_closed(const cad_play *p){
    mkdirs(CADENCE_DATA_DIR, 1);
    if(cad_queue_append(PLAYS_FILE, p)) LOG("couldn't queue a play");
    LOG("play queued: %s %s, %.0f s of %.0f (%s)", p->key, p->end[0] ? p->end : "counts", p->listened, p->length, p->via);
    static int n;
    if(++n % 50 == 0) cad_queue_trim(PLAYS_FILE, PLAYS_MAX);
    pthread_mutex_lock(&g_mu);
    g_st.plays_queued++;
    g_next_plays = cad_mono_ms() + 10000;              /* send it soon when online */
    pthread_mutex_unlock(&g_mu);
}
int cadence_live_up(void){ return atomic_load(&g_live_up); }
int cadence_remote_volume_max(void){ return g_cadence_volmax; }
int cadence_remote_on(void){ pthread_mutex_lock(&g_mu); int r = g_cfg.remote_on; pthread_mutex_unlock(&g_mu); return r; }
int cadence_report_local(void){ pthread_mutex_lock(&g_mu); int r = g_cfg.report_local; pthread_mutex_unlock(&g_mu); return r; }
const char *cadence_device_tab(void){ return g_tab[0] ? g_tab : "device"; }
const char *cadence_device_name(void){ return g_cfg.device_name[0] ? g_cfg.device_name : "Snowsky Disc"; }
int cadence_clock(int64_t *off){ pthread_mutex_lock(&g_mu); int r = cad_clock_offset(&g_clock, off); pthread_mutex_unlock(&g_mu); return r; }
const char *cadence_boot_id(void){ return g_boot; }

int wifi_connectivity(void);
int ui_cadence_screen_open(void);
int ui_is_playing(void);
void cadence_init(void){
    if(atomic_exchange(&g_started, 1)) return;
    pthread_mutex_lock(&g_mu);
    cfg_load();
    if(g_cfg.server[0]){ cad_url u; if(cad_url_parse(g_cfg.server, &u)) g_url = u; }
    if(g_cfg.device_id) snprintf(g_tab, sizeof g_tab, "device-%d", g_cfg.device_id);
    g_st.plays_queued = cad_queue_count(PLAYS_FILE);
    g_st.plays_other = cad_queue_count(PLAYS_OTHER);
    g_next_plays = cad_mono_ms() + 20000;
    pthread_mutex_unlock(&g_mu);
    FILE *f = fopen("/proc/sys/kernel/random/boot_id", "r");
    if(f){ if(fgets(g_boot, sizeof g_boot, f)) g_boot[strcspn(g_boot, "\r\n")] = 0; fclose(f); }
    if(!g_boot[0]) snprintf(g_boot, sizeof g_boot, "b%lld", (long long)time(NULL));
    srand((unsigned)(time(NULL) ^ getpid()));
    static void *(*const W[])(void *) = { net_worker, live_worker, dl_worker, sync_worker };
    for(unsigned i = 0; i < sizeof W / sizeof W[0]; i++){
        pthread_attr_t a; pthread_attr_init(&a);
        pthread_attr_setstacksize(&a, 256 * 1024);
        pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
        pthread_t t;
        if(pthread_create(&t, &a, W[i], NULL)) LOG("couldn't start a worker");
        pthread_attr_destroy(&a);
    }
}
/* the catalog lives on the card: opened once the card is up */
static void store_open_tick(void){
    static int64_t next;
    if(cst_is_open() || cad_mono_ms() < next) return;
    next = cad_mono_ms() + 5000;
    if(!card_ready() || !sd_write_begin()) return;
    mkdirs(CADENCE_CACHE_DIR, 1);
    int r = cst_open(CADENCE_CACHE_DIR "/catalog.db");
    sd_write_end();
    if(r == 0){
        int n = cst_count_songs();
        pthread_mutex_lock(&g_mu); g_st.library_songs = n; pthread_mutex_unlock(&g_mu);
    }
}
void ui_toast(const char *msg);
void cadence_tick(void){
    int w;
#ifdef DISKOS_PREVIEW
    w = getenv("DISKOS_PREVIEW_NET") != NULL;          /* the preview has no Wi-Fi: its loopback stands in */
#else
    w = wifi_connectivity() == 1;
#endif
    if(atomic_exchange(&g_wifi, w) != w) wake();
    pthread_mutex_lock(&g_mu); g_st.card = card_ready(); pthread_mutex_unlock(&g_mu);
    store_open_tick();
    char t[4][160]; int nt = 0;
    pthread_mutex_lock(&g_mu);
    nt = g_toast_n; memcpy(t, g_toasts, sizeof t); g_toast_n = 0;
    pthread_mutex_unlock(&g_mu);
    for(int i = 0; i < nt; i++) ui_toast(t[i]);
    cadence_play_tick();
}
