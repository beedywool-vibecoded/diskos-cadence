/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Cadence on the Disc: the UI-thread side (linked-devices.md 5.4, 7, 8). Everything here runs on the LVGL thread from
 * cadence_tick(), every 250 ms, and never blocks: files come from the dl worker, requests go through cadence.c.
 *
 *  - The Cadence queue: songs play one at a time from the reserved list slot in Single play-mode (a synced file
 *    from the card, else the whole-file stream cache); at a song's end the next one starts. Next / previous on the
 *    Now Playing screen, Home and Quick Settings come here while the queue owns playback.
 *  - The play tracker: every song that plays (Cadence's, synced, or the Disc's own files when "Report my own files"
 *    is on) becomes a play record in /usr/data/cadence/plays.jsonl, with the boot id and monotonic start.
 *  - Remote commands from the live stream, each acked.
 *  - State reports while the live stream is up (Discord presence is worked out by the server from them).
 *  - The library rescan after a sync pass changed the card, and the synced playlists into song.db. */
#include "cadence.h"
#include "cadence_store.h"
#include "ipc.h"
#include "screens.h"
#include "musicdb.h"
#include "scanner.h"
#include "system.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>
static int tr_restart;                                 /* the queue started a file: a new play even when it is the same file */
#define LOG(...) do{ fprintf(stderr, "cadence: " __VA_ARGS__); fputc('\n', stderr); }while(0)

int  ui_is_playing(void);
int  ui_transport_command(const char *cmd);
int  ui_local_playback_allowed(void);
int  ui_receiver_active(void);
int  ui_screen_backlight_on(void);
int  power_charging(long *current_now, int *report);
int  ui_cadence_screen_open(void);                 /* cadence_ui.c */
void ui_toast(const char *msg);
extern atomic_int g_cadence_rescan;

#define QMAX CAD_QUEUE_MAX
typedef struct { char key[CAD_KEY_MAX], title[CAD_TXT], artist[CAD_TXT], album[CAD_TXT], art[128]; double dur; } pitem;
static pitem *Q; static int qn, qi;
enum { PS_IDLE = 0, PS_WAIT_FILE, PS_STARTING, PS_OWNED };
static int ps;
static char cur_path[TRACK_PATH_MAX];
static int64_t ps_deadline;
static double pend_seek; static int pend_play = 1;
static char pend_ack[64];
static int user_paused, user_skip;
static long last_pos_ms, last_dur_ms;
static int64_t now_mono(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static int64_t now_real(void){ struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

static void fill_item(pitem *it, const char *key){
    memset(it, 0, sizeof *it);
    snprintf(it->key, sizeof it->key, "%s", key);
    cst_song s;
    if(cst_song_get(key, &s)){
        snprintf(it->title, sizeof it->title, "%s", s.title); snprintf(it->artist, sizeof it->artist, "%s", s.artist);
        snprintf(it->album, sizeof it->album, "%s", s.album); snprintf(it->art, sizeof it->art, "%s", s.art);
        it->dur = s.dur;
    } else {
        const char *c = strchr(key, ':');
        snprintf(it->title, sizeof it->title, "%s", c ? c + 1 : key);
    }
}
static int ensure_q(void){ if(!Q) Q = calloc(QMAX, sizeof *Q); return Q != NULL; }
static void finish_ack(int ok, const char *code){
    if(pend_ack[0]){ cadence_post_ack(pend_ack, ok, code); pend_ack[0] = 0; }
}
static void go_item(int i, double seek, int play){
    if(i < 0 || i >= qn){ ps = PS_IDLE; cadence_stream_want(NULL, NULL); return; }
    qi = i; ps = PS_WAIT_FILE; pend_seek = seek; pend_play = play; user_paused = 0;
    ps_deadline = now_mono() + 120000;
    cur_path[0] = 0;
}
/* start a queue (the browse screens and remote play); 1 = taken */
int cadence_play_keys(const char *const *keys, int n, int start, double position, int playing){
    if(!ensure_q() || n <= 0) return 0;
    if(!ui_local_playback_allowed() || ui_receiver_active()){ ui_toast("Return to local playback first"); return 0; }
    int from = 0;
    if(n > QMAX){ from = start - QMAX / 4; if(from < 0) from = 0; if(from + QMAX > n) from = n - QMAX; }   /* a window around the start */
    qn = 0;
    for(int i = from; i < n && qn < QMAX; i++) fill_item(&Q[qn++], keys[i]);
    go_item(start - from, position, playing);
    return 1;
}
static void queue_add(char (*keys)[CAD_KEY_MAX], int n, int at_end){
    if(!ensure_q()) return;
    if(ps == PS_IDLE){ qn = 0; for(int i = 0; i < n && qn < QMAX; i++) fill_item(&Q[qn++], keys[i]); go_item(0, 0, 1); return; }
    for(int i = 0; i < n && qn < QMAX; i++){
        int at = at_end ? qn : qi + 1 + i;
        memmove(&Q[at + 1], &Q[at], sizeof *Q * (size_t)(qn - at));
        fill_item(&Q[at], keys[i]);
        qn++;
    }
}
int cadence_play_active(void){ return ps != PS_IDLE; }
/* next / previous while the Cadence queue plays; 1 = handled */
int cadence_play_transport(int next){
    if(ps == PS_IDLE) return 0;
    user_skip = 1;
    if(next){ if(qi + 1 < qn) go_item(qi + 1, 0, 1); else { ui_transport_command("0201000C0000"); ps = PS_IDLE; } return 1; }
    if(last_pos_ms > 3000 || qi == 0){ ui_seek_to(0); return 1; }
    go_item(qi - 1, 0, 1);
    return 1;
}
/* a play / pause tap on any screen: a pause by the person is not a song's end */
void cadence_play_note_toggle(void){ if(ps == PS_OWNED) user_paused = ui_is_playing(); }

static void stream_hint(void){
    char path[CAD_PATH_MAX], now_k[CAD_KEY_MAX] = "", next_k[CAD_KEY_MAX] = "";
    if(ps != PS_IDLE && qi < qn && !cadence_synced_path(Q[qi].key, path, sizeof path)) snprintf(now_k, sizeof now_k, "%s", Q[qi].key);
    if(ps != PS_IDLE && qi + 1 < qn && !cadence_synced_path(Q[qi + 1].key, path, sizeof path)) snprintf(next_k, sizeof next_k, "%s", Q[qi + 1].key);
    cadence_stream_want(now_k[0] ? now_k : NULL, next_k[0] ? next_k : NULL);
    static char prepared[CAD_KEY_MAX];
    if(next_k[0] && strcmp(prepared, next_k)){ const char *k[1] = { next_k }; cadence_prepare(k, 1); snprintf(prepared, sizeof prepared, "%s", next_k); }
}
static void queue_tick(void){
    if(ps == PS_IDLE) return;
    track_state_t st; ipc_get_state(&st);
    if(ps == PS_WAIT_FILE){
        char path[CAD_PATH_MAX], code[32];
        int ok = cadence_synced_path(Q[qi].key, path, sizeof path) || cadence_stream_ready(Q[qi].key, path, sizeof path);
        if(ok){
            if(ui_play_cadence_file(path, Q[qi].title, Q[qi].artist, Q[qi].album, (long)(Q[qi].dur * 1000))){
                snprintf(cur_path, sizeof cur_path, "%s", path);
                tr_restart = 1;
                ps = PS_STARTING; ps_deadline = now_mono() + 15000;
            } else { LOG("play: the player refused %s", path); finish_ack(0, "busy"); ps = PS_IDLE; }
            return;
        }
        cadence_status s; cadence_status_get(&s);
        if(!s.linked){ ui_toast("Link this Disc to Cadence first."); finish_ack(0, "not_found"); ps = PS_IDLE; return; }
        if(!s.wifi){ ui_toast("Connect to Wi-Fi to play this song."); finish_ack(0, "offline_source"); ps = PS_IDLE; return; }
        if(cadence_stream_failed(Q[qi].key, code, sizeof code) || now_mono() > ps_deadline){
            int gone = !strcmp(code, "not_found");
            ui_toast(gone ? "This song is no longer in Cadence." : !strcmp(code, "card_full") ? "Card full: couldn't load the song."
                     : !strcmp(code, "card") ? "The card is busy. Try again." : "Can't reach Cadence.");
            finish_ack(0, gone ? "not_found" : "offline_source");
            if(gone && qi + 1 < qn) go_item(qi + 1, 0, 1); else ps = PS_IDLE;
        }
        return;
    }
    int ours = st.have_track && !strcmp(st.path, cur_path);
    if(ps == PS_STARTING){
        if(ours && st.player_confirmed && !st.provisional){
            ps = PS_OWNED; last_pos_ms = 0; last_dur_ms = st.duration_ms;
            if(pend_seek > 1) ui_seek_to((long)(pend_seek * 1000));
            if(!pend_play){ ui_transport_command("0201000C0000"); user_paused = 1; }
            finish_ack(1, NULL);
        } else if(now_mono() > ps_deadline){
            LOG("play: no start in 15 s (track %d confirmed %d provisional %d path %s)", st.have_track, st.player_confirmed, st.provisional, st.path);
            ui_toast("Couldn't play that song"); finish_ack(0, "busy"); ps = PS_IDLE; }
        return;
    }
    /* PS_OWNED */
    if(st.have_track && !ours && st.player_confirmed){ ps = PS_IDLE; cadence_stream_want(NULL, NULL); return; }   /* something else plays now */
    if(ours){ if(st.position_ms >= 0) last_pos_ms = st.position_ms; if(st.duration_ms > 0) last_dur_ms = st.duration_ms; }
    long dur = last_dur_ms > 0 ? last_dur_ms : (long)(Q[qi].dur * 1000);
    int at_end = dur > 0 && last_pos_ms >= dur - 2000;
    if(!ui_is_playing() && !user_paused && (at_end || !st.have_track)){
        if(qi + 1 < qn) go_item(qi + 1, 0, 1);
        else ps = PS_IDLE;
    }
}

/* ================================================================ play tracker */
static cad_play cur; static int open_play, counted_sent;
static char tr_path[TRACK_PATH_MAX];
static long tr_last_pos = -1; static int64_t tr_last_t;
static unsigned g_play_counter; static char g_boot6[8];
static void play_close(const char *end){
    if(!open_play) return;
    open_play = 0;
    snprintf(cur.end, sizeof cur.end, "%s", end);
    if(cur.listened > 1 || counted_sent) cadence_play_closed(&cur);
}
static void play_open(const track_state_t *st){
    memset(&cur, 0, sizeof cur);
    int owned = ps == PS_OWNED && !strcmp(st->path, cur_path) && qi < qn;
    if(owned){
        snprintf(cur.key, sizeof cur.key, "%s", Q[qi].key);
        snprintf(cur.title, sizeof cur.title, "%s", Q[qi].title); snprintf(cur.artist, sizeof cur.artist, "%s", Q[qi].artist);
        snprintf(cur.album, sizeof cur.album, "%s", Q[qi].album); snprintf(cur.art, sizeof cur.art, "%s", Q[qi].art);
        cur.length = Q[qi].dur;
    } else if(cadence_key_for_path(st->path, cur.key, sizeof cur.key)){
        cst_song s;
        if(cst_song_get(cur.key, &s)){ snprintf(cur.title, sizeof cur.title, "%s", s.title); snprintf(cur.artist, sizeof cur.artist, "%s", s.artist);
                                       snprintf(cur.album, sizeof cur.album, "%s", s.album); snprintf(cur.art, sizeof cur.art, "%s", s.art); cur.length = s.dur; }
    } else {
        if(!cadence_report_local() || !st->title[0]) return;   /* the person's own files only with the switch on */
        cad_local_key(st->artist, st->album, st->title, cur.key, sizeof cur.key);
        snprintf(cur.title, sizeof cur.title, "%s", st->title); snprintf(cur.artist, sizeof cur.artist, "%s", st->artist);
        snprintf(cur.album, sizeof cur.album, "%s", st->album);
    }
    if(!cur.title[0]) snprintf(cur.title, sizeof cur.title, "%s", st->title);
    if(cur.length <= 0) cur.length = st->duration_ms > 0 ? st->duration_ms / 1000.0 : 0;
    if(!g_boot6[0]){ const char *b = cadence_boot_id(); int o = 0; for(; *b && o < 6; b++) if(*b != '-') g_boot6[o++] = *b; g_boot6[o] = 0; }
    const char *tab = cadence_device_tab();
    int dev = 0; sscanf(tab, "device-%d", &dev);
    /* the counter follows the uptime in seconds: unique within a boot even when mq_ui restarts (a counter from 0 would
     * repeat ids the server already has, and it keeps the first) */
    unsigned up = (unsigned)((now_mono() / 1000) % 1000000);
    g_play_counter = up > g_play_counter ? up : g_play_counter + 1;
    snprintf(cur.id, sizeof cur.id, "d%d-%s-%06u", dev, g_boot6, g_play_counter % 1000000);
    cur.mono = now_mono();
    int64_t off;
    if(cadence_clock(&off)){ cur.at = cur.mono + off; snprintf(cur.clock, sizeof cur.clock, "server"); }
    else { cur.at = now_real(); snprintf(cur.clock, sizeof cur.clock, cur.at > 1735689600000LL ? "device" : "estimated"); }
    snprintf(cur.boot, sizeof cur.boot, "%s", cadence_boot_id());
    snprintf(cur.via, sizeof cur.via, "%s", strstr(st->path, "/.diskos/cadence/stream/") ? "stream" : "storage");
    open_play = 1; counted_sent = 0;
}
static void tracker_tick(void){
    track_state_t st; ipc_get_state(&st);
    int64_t t = now_mono();
    int same = st.have_track && !strcmp(st.path, tr_path);
    if(same && tr_restart && ps == PS_OWNED){ same = 0; tr_restart = 0; }
    /* the same file from its start again after its end (repeat one, or a second play of it): a new play */
    if(same && open_play && st.position_ms >= 0 && st.position_ms < 2000 && tr_last_pos > 10000 && cur.length > 0
       && tr_last_pos >= (long)(cur.length * 1000) - 5000) same = 0;
    if(!same){
        if(open_play){
            int fin = cur.length > 0 && cur.listened >= cur.length - 5;
            play_close(fin ? "finished" : user_skip ? "skipped" : "stopped");
        }
        user_skip = 0;
        if(ps == PS_OWNED) tr_restart = 0;
        snprintf(tr_path, sizeof tr_path, "%s", st.have_track ? st.path : "");
        tr_last_pos = -1;
        if(st.have_track && st.player_confirmed && !st.provisional) play_open(&st);
        else tr_path[0] = 0;                           /* not confirmed yet: look again next tick */
        tr_last_t = t;
        return;
    }
    if(!open_play) return;
    /* listened grows only while the position moves forward (linked-devices.md 8) */
    if(ui_is_playing() && st.position_ms >= 0){
        if(tr_last_pos >= 0){
            long d = st.position_ms - tr_last_pos;
            if(d > 0 && d <= 4000 && d <= (t - tr_last_t) + 1500) cur.listened += d / 1000.0;
            if(cur.length > 0 && cur.listened > cur.length) cur.listened = cur.length;   /* a restart of the same file */
        }
        tr_last_pos = st.position_ms;
    } else if(st.position_ms >= 0) tr_last_pos = st.position_ms;
    tr_last_t = t;
    if(!counted_sent && cad_play_counts(cur.listened, cur.length)){
        counted_sent = 1;                              /* once it counts, and again at its end with the same id */
        cad_play p = cur; snprintf(p.end, sizeof p.end, "%s", "");
        cadence_play_closed(&p);
    }
}

/* ================================================================ state reports (7.3) */
static void state_tick(void){
    static int was_up; static char sig[400]; static int64_t due, last_sent;
    int up = cadence_live_up();
    if(!up){ was_up = 0; return; }
    track_state_t st; ipc_get_state(&st);
    int playing = ui_is_playing();
    char s[400], lkey[CAD_KEY_MAX], lcover[72] = "";
    long pos_bucket = st.position_ms / 1000;
    /* the Disc's own file: its sidecar cover's hash (worked out by the net worker), so the server can ask for it */
    if(ps != PS_OWNED && st.have_track && !cadence_key_for_path(st.path, lkey, sizeof lkey)) cadence_local_cover(st.path, lcover, sizeof lcover);
    snprintf(s, sizeof s, "%s|%d|%d|%d|%d|%.8s", st.have_track ? st.path : "", playing, ps == PS_OWNED ? qi : -1, st.volume, ps, lcover);
    int64_t t = now_mono();
    static long last_pos_s = -1;
    int jumped = last_pos_s >= 0 && (pos_bucket < last_pos_s - 1 || pos_bucket > last_pos_s + 3);   /* a seek: at once */
    last_pos_s = pos_bucket;
    if(!was_up || strcmp(s, sig)){ snprintf(sig, sizeof sig, "%s", s); if(!due) due = t + (was_up ? 500 : 0); }
    if(jumped) due = t;
    if(playing && t - last_sent > 15000 && !due) due = t;
    was_up = 1;
    if(!due || t < due) return;
    due = 0; last_sent = t;
    static cad_qitem items[QMAX];
    cad_state cs; memset(&cs, 0, sizeof cs);
    if(ps == PS_OWNED && qn){
        int from = qi > 10 ? qi - 10 : 0, n = 0;
        for(int i = from; i < qn && n < QMAX; i++, n++){
            memset(&items[n], 0, sizeof items[n]);
            snprintf(items[n].key, sizeof items[n].key, "%s", Q[i].key);
            snprintf(items[n].title, sizeof items[n].title, "%s", Q[i].title); snprintf(items[n].artist, sizeof items[n].artist, "%s", Q[i].artist);
            snprintf(items[n].album, sizeof items[n].album, "%s", Q[i].album); snprintf(items[n].art, sizeof items[n].art, "%s", Q[i].art);
            items[n].duration = Q[i].dur;
        }
        cs.have = 1; cs.n = n; cs.index = qi - from;
    } else if(st.have_track){
        memset(&items[0], 0, sizeof items[0]);
        if(!cadence_key_for_path(st.path, items[0].key, sizeof items[0].key))
            cad_local_key(st.artist, st.album, st.title, items[0].key, sizeof items[0].key);   /* the Disc's own file: source device */
        cst_song so;
        if(strncmp(items[0].key, "local:", 6) && cst_song_get(items[0].key, &so)) snprintf(items[0].art, sizeof items[0].art, "%s", so.art);
        snprintf(items[0].title, sizeof items[0].title, "%s", st.title); snprintf(items[0].artist, sizeof items[0].artist, "%s", st.artist);
        snprintf(items[0].album, sizeof items[0].album, "%s", st.album);
        if(!strncmp(items[0].key, "local:", 6)) snprintf(items[0].cover_hash, sizeof items[0].cover_hash, "%s", lcover);
        items[0].duration = st.duration_ms / 1000.0;
        cs.have = 1; cs.n = 1; cs.index = 0;
    }
    cs.queue = items; cs.position = st.position_ms > 0 ? st.position_ms / 1000.0 : 0; cs.playing = playing;
    cs.volume = st.volume;
    cs.battery = sys_read_battery(&SYS_DEV_PATHS);
    long cur_now = 0; int rep = -1; cs.charging = power_charging(&cur_now, &rep) == 1;
    struct statvfs sv;
    if(statvfs(CADENCE_SD_ROOT, &sv) == 0){ cs.free_bytes = (int64_t)sv.f_bavail * sv.f_frsize; cs.total_bytes = (int64_t)sv.f_blocks * sv.f_frsize; }
    cadence_status cst; cadence_status_get(&cst);
    static const char *const SS[] = { "idle", "running", "done", "partial", "failed" };
    cs.sync_state = SS[cst.sync_state % 5]; cs.sync_have = cst.sync_have; cs.sync_total = cst.sync_total;
    cs.device_id = cadence_device_tab(); cs.device_name = cadence_device_name();
    char *js = malloc(64 * 1024);
    if(js && cad_state_json(&cs, js, 64 * 1024) > 0) cadence_post_state(js);
    free(js);
}

/* ================================================================ remote commands (7.2) */
static void command_tick(void){
    char *js = malloc(16 * 1024);
    if(!js) return;
    static char (*keys)[CAD_KEY_MAX];
    if(!keys) keys = malloc(sizeof *keys * CAD_QUEUE_MAX);
    for(int guard = 0; keys && guard < 4 && cadence_command_take(js, 16 * 1024); guard++){
        cad_cmd c; c.keys = keys;
        if(!cad_parse_command(js, strlen(js), &c)){ continue; }   /* an unknown kind: ignored (no ack needed) */
        int busy = ui_receiver_active() || !ui_local_playback_allowed();
        int playing = ui_is_playing();
        track_state_t st; ipc_get_state(&st);
        switch(c.kind){
        case CC_PAUSE: case CC_RESUME: case CC_TOGGLE:
            if(busy){ cadence_post_ack(c.id, 0, "busy"); break; }
            if(!st.have_track && ps == PS_IDLE){ cadence_post_ack(c.id, 0, "not_found"); break; }
            if(c.kind == CC_TOGGLE || (c.kind == CC_PAUSE) == playing){
                if(ps == PS_OWNED) user_paused = playing;
                ui_transport_command("0201000C0000");
            }
            cadence_post_ack(c.id, 1, NULL);
            break;
        case CC_NEXT: case CC_PREV:
            if(busy){ cadence_post_ack(c.id, 0, "busy"); break; }
            if(!cadence_play_transport(c.kind == CC_NEXT)) ui_transport_command(c.kind == CC_NEXT ? "0201000C0001" : "0201000C0002");
            cadence_post_ack(c.id, 1, NULL);
            break;
        case CC_SEEK:
            if(busy || !st.have_track){ cadence_post_ack(c.id, 0, busy ? "busy" : "not_found"); break; }
            cadence_post_ack(c.id, ui_seek_to((long)(c.position * 1000)) == 0, NULL);
            break;
        case CC_VOLUME: {
            int v = c.level, mx = cadence_remote_volume_max();
            if(v < 0) v = 0;
            if(v > mx) v = mx;                         /* the server clamps too; the Disc never trusts it alone */
            if(v > VOL_MAX) v = VOL_MAX;
            cadence_post_ack(c.id, ui_set_volume(v) == 0, NULL);
            break;
        }
        case CC_PLAY: case CC_PLAYSONG: {
            if(busy){ cadence_post_ack(c.id, 0, "busy"); break; }
            if(!c.nkeys){ cadence_post_ack(c.id, 0, "not_found"); break; }
            const char *kp[CAD_QUEUE_MAX];
            for(int i = 0; i < c.nkeys; i++) kp[i] = keys[i];
            finish_ack(0, "busy");                     /* a play still pending is superseded */
            if(cadence_play_keys(kp, c.nkeys, c.kind == CC_PLAY ? c.index : 0, c.position, c.kind == CC_PLAY ? c.playing : 1))
                snprintf(pend_ack, sizeof pend_ack, "%s", c.id);   /* acked once it plays or fails */
            else cadence_post_ack(c.id, 0, "busy");
            break;
        }
        case CC_QUEUE:
            if(busy){ cadence_post_ack(c.id, 0, "busy"); break; }
            queue_add(keys, c.nkeys, c.queue_end);
            cadence_post_ack(c.id, c.nkeys > 0, c.nkeys ? NULL : "not_found");
            break;
        default:
            cadence_post_ack(c.id, 0, "busy");
            break;
        }
    }
    free(js);
}

/* ================================================================ rescan and song.db playlists (6.6 step 5) */
#define PL_MAP CADENCE_DATA_DIR "/playlists.tsv"
#define PL_PENDING CADENCE_DATA_DIR "/playlists.pending"
static void apply_playlists(void){
    FILE *f = fopen(PL_PENDING, "r");
    if(!f) return;
    /* the lists diskOS made for Cadence last time: name -> id (only those are replaced or removed) */
    char (*names)[MDB_STR] = calloc(64, MDB_STR); long ids[64]; int nmap = 0;
    FILE *m = fopen(PL_MAP, "r");
    char line[600];
    if(m && names){ while(nmap < 64 && fgets(line, sizeof line, m)){ char *t = strchr(line, '\t'); if(!t) continue; *t = 0; ids[nmap] = atol(t + 1); snprintf(names[nmap++], MDB_STR, "%s", line); } }
    if(m) fclose(m);
    char (*user)[MDB_STR] = calloc(256, MDB_STR); long uids[256];
    int nuser = user ? mdb_playlists(user, uids, 256) : 0;
    for(int i = 0; i < nmap; i++) mdb_playlist_delete(ids[i]);
    char out[64 * 160]; size_t o = 0;
    char *buf = malloc(256 * 1024);
    while(buf && names && fgets(buf, 256 * 1024, f)){
        buf[strcspn(buf, "\n")] = 0;
        char *save, *name = strtok_r(buf, "\t", &save);
        if(!name || !name[0]) continue;
        char nm[MDB_STR]; snprintf(nm, sizeof nm, "%s", name);
        for(int u = 0; u < nuser; u++){
            int ours = 0;
            for(int k = 0; k < nmap; k++) if(uids[u] == ids[k]) ours = 1;
            if(!ours && !strcasecmp(user[u], nm)){ snprintf(nm, sizeof nm, "%.*s (Cadence)", MDB_STR - 12, name); break; }   /* a name clash with the person's list */
        }
        long pid = mdb_playlist_create(nm);
        if(pid <= 0) continue;
        for(char *p = strtok_r(NULL, "\t", &save); p; p = strtok_r(NULL, "\t", &save)) mdb_playlist_add_song(pid, p);
        if(o + strlen(nm) + 24 < sizeof out) o += (size_t)snprintf(out + o, sizeof out - o, "%s\t%ld\n", nm, pid);
    }
    fclose(f);
    free(buf); free(names); free(user);
    FILE *w = fopen(PL_MAP ".tmp", "w");
    if(w){ fwrite(out, 1, o, w); fflush(w); fsync(fileno(w)); fclose(w); rename(PL_MAP ".tmp", PL_MAP); }
    unlink(PL_PENDING);
}
static void rescan_tick(void){
    static int waiting;
    if(waiting){
        if(!scanner_active()){ waiting = 0; apply_playlists(); }
        return;
    }
    if(!atomic_load(&g_cadence_rescan)) return;
    if(ui_is_playing() && ui_screen_backlight_on()) return;   /* waits for a pause or the screen off */
    if(scanner_active()) return;
    if(scanner_start() == 0){ atomic_store(&g_cadence_rescan, 0); waiting = 1; }
}

/* ================================================================ Bluetooth next / previous (AVRCP)
 * Headphones' next / previous reach the stock player as MPRIS method calls from BlueZ. In Single mode they have nowhere
 * to go, so while the Cadence queue plays a dbus-monitor child watches those calls and moves the queue instead. */
#define DBUS_MONITOR "/usr/bin/dbus-monitor"
static pid_t g_mon = -1;
static int g_mon_fd = -1;
static int64_t g_mon_retry;
static char g_mon_line[512]; static size_t g_mon_len;
static void avrcp_stop(void){
    if(g_mon > 0){ kill(g_mon, SIGKILL); while(waitpid(g_mon, NULL, 0) < 0 && errno == EINTR){} }
    if(g_mon_fd >= 0) close(g_mon_fd);
    g_mon = -1; g_mon_fd = -1; g_mon_len = 0;
}
static void avrcp_start(void){
    int p[2];
    if(access(DBUS_MONITOR, X_OK) || pipe2(p, O_CLOEXEC)) return;
    pid_t owner = getpid(), pid = fork();
    if(pid < 0){ close(p[0]); close(p[1]); return; }
    if(!pid){
        if(prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != owner) _exit(126);
        dup2(p[1], 1);
        int nul = open("/dev/null", O_RDWR); if(nul >= 0){ dup2(nul, 0); dup2(nul, 2); }
        for(int fd = 3; fd < 1024; fd++) close(fd);
        char *const argv[] = { "dbus-monitor", "--system", "type='method_call',interface='org.mpris.MediaPlayer2.Player'", NULL };
        execv(DBUS_MONITOR, argv);
        _exit(127);
    }
    close(p[1]);
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    g_mon = pid; g_mon_fd = p[0]; g_mon_len = 0;
    LOG("avrcp: watching MPRIS next/previous (pid %d)", (int)pid);
}
static void avrcp_line(const char *l){
    if(!strstr(l, "method call") || !strstr(l, "interface=org.mpris.MediaPlayer2.Player")) return;
    const char *m = strstr(l, "member=");
    if(!m) return;
    m += 7;
    if(!strncmp(m, "Next", 4) && (m[4] == 0 || m[4] == ' ' || m[4] == '\n')){ LOG("avrcp: next"); cadence_play_transport(1); }
    else if(!strncmp(m, "Previous", 8) && (m[8] == 0 || m[8] == ' ' || m[8] == '\n')){ LOG("avrcp: previous"); cadence_play_transport(0); }
}
static void avrcp_tick(void){
    int want = ps != PS_IDLE;
    if(!want){ if(g_mon > 0) avrcp_stop(); return; }
    int64_t t = now_mono();
    if(g_mon < 0){ if(t >= g_mon_retry){ g_mon_retry = t + 30000; avrcp_start(); } return; }
    for(;;){
        char b[512];
        ssize_t n = read(g_mon_fd, b, sizeof b);
        if(n < 0 && (errno == EAGAIN || errno == EINTR)) break;
        if(n <= 0){ avrcp_stop(); break; }   /* the monitor ended (no bus, no right to watch): tried again in 30 s */
        for(ssize_t i = 0; i < n; i++){
            if(b[i] == '\n'){ g_mon_line[g_mon_len] = 0; avrcp_line(g_mon_line); g_mon_len = 0; }
            else if(g_mon_len < sizeof g_mon_line - 1) g_mon_line[g_mon_len++] = b[i];
        }
    }
}

void cadence_play_tick(void){
    command_tick();
    avrcp_tick();
    queue_tick();
    stream_hint();
    tracker_tick();
    state_tick();
    rescan_tick();
    cadence_live_want(ui_cadence_screen_open(), ui_is_playing() || ps != PS_IDLE, ui_screen_backlight_on());
}
