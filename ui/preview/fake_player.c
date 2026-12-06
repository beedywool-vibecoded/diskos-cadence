/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Host preview only: a stand-in for the stock mq_player, on the same POSIX message queues the real UI uses (ipc.c).
 * It speaks the subset of the frame protocol the UI needs to show music (docs/COMMAND_MAP.md):
 *   in  (/player): 0100 play list, 0201 play/pause/next/prev, 0202 state request, 0103 seek, 0104 love, 0715 volume,
 *                  0657 source mode (echoed as a607), 0102 play mode (4 = Single: stop at the song's end). A 0100 play of
 *                  list type 5 plays diskOS's reserved slot (song.db CUSTOM_PLAYLIST, PLAYLIST_ID -1000: a book or a
 *                  Cadence song) as a one-song queue. Anything else is accepted and ignored.
 *   out (/ui):     a202 state + song JSON, a103 position (twice a second while playing), a714 volume, a607 mode,
 *                  aa23 screen on/off (the power key).
 * The songs are the sandbox's card (out/preview/root/preview/songs.tsv, written by mksandbox.py). No audio plays.
 * Environment: DISKOS_PREVIEW_TRACK (start index, default 0), DISKOS_PREVIEW_POS_MS (start position, default 74000),
 * DISKOS_PREVIEW_PAUSED=1 (start paused). */
#include <errno.h>
#include <fcntl.h>
#include <mqueue.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <sys/prctl.h>
#include "sqlite3.h"

#define MAXSONGS 64
typedef struct { char path[256], title[128], artist[128], album[128]; long dur; int id; } song_t;
static song_t S[MAXSONGS];
static int g_n, g_cur, g_playing, g_love[MAXSONGS], g_volume = 60, g_screen = 1;
static int g_list[MAXSONGS], g_list_n;   /* the queue: indexes into S */
static int g_qpos, g_single;
#define SLOT (MAXSONGS - 1)   /* S[SLOT]: the reserved slot's song */
static long g_pos;
/* The Disc's start costs, measured in its player log (2026-12-06), to try the play key's loader and the start path:
 * DISKOS_PREVIEW_START_MS = from a play to the first audio (V2.57 decodes the file's cover before the decoder starts: about
 * 2.1 s for a 2000 x 2000 PNG cover, 0.5 s for a small one); DISKOS_PREVIEW_0657_MS = a 0657 work-mode frame while a song
 * is loaded (the player releases and re-inits its local player: 1.0 to 1.1 s), blocking the frames after it. 0 = instant. */
static long g_start_ms, g_0657_ms;
static int g_idle;   /* DISKOS_PREVIEW_IDLE: nothing loaded (state 2, no song) until a play */
static uint64_t g_hold_until;   /* a started song makes no sound (no position frames) before this */
static mqd_t g_tx = (mqd_t)-1, g_rx = (mqd_t)-1;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

static uint64_t now_ms(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

static void load_songs(void){
    FILE *f = fopen("/preview/songs.tsv", "r");   /* mapped into the sandbox by host_shim.c */
    if(!f){ fprintf(stderr, "fake player: no /preview/songs.tsv in the sandbox\n"); return; }
    char line[1024];
    while(g_n < SLOT && fgets(line, sizeof line, f)){
        line[strcspn(line, "\r\n")] = 0;
        char *fld[6] = {0}; int k = 0; char *p = line;
        while(k < 6){ fld[k++] = p; p = strchr(p, '\t'); if(!p) break; *p++ = 0; }
        if(k < 6) continue;
        song_t *s = &S[g_n];
        snprintf(s->path, sizeof s->path, "%s", fld[0]); snprintf(s->title, sizeof s->title, "%s", fld[1]);
        snprintf(s->artist, sizeof s->artist, "%s", fld[2]); snprintf(s->album, sizeof s->album, "%s", fld[3]);
        s->dur = atol(fld[4]); s->id = atoi(fld[5]); g_n++;
    }
    fclose(f);
    for(int i = 0; i < g_n; i++) g_list[i] = i;
    g_list_n = g_n;
}

static void send_frame(const char *f){
    if(g_tx == (mqd_t)-1) g_tx = mq_open("/ui", O_WRONLY | O_NONBLOCK);
    if(g_tx != (mqd_t)-1) (void)mq_send(g_tx, f, strlen(f), 0);
}
/* JSON string body with " and \ escaped (twice for the inner song object, which travels as a string). */
static void esc(char *o, size_t cap, const char *s){
    size_t j = 0;
    for(; *s && j + 3 < cap; s++){ if(*s == '"' || *s == '\\') o[j++] = '\\'; o[j++] = *s; }
    o[j] = 0;
}
static void send_state_locked(void){
    char inner[2048], song[3072], frame[4096], t[300], a[300], al[300], pa[600];
    if(g_n == 0 || g_idle){ snprintf(frame + 8, sizeof frame - 8, "{\"state\":2}"); }
    else {
        song_t *s = &S[g_cur];
        esc(t, sizeof t, s->title); esc(a, sizeof a, s->artist); esc(al, sizeof al, s->album); esc(pa, sizeof pa, s->path);
        snprintf(inner, sizeof inner, "{\"id\":%d,\"pos_id\":%d,\"song_name\":\"%s\",\"song_artist_name\":\"%s\","
                 "\"song_album_name\":\"%s\",\"song_file_path\":\"%s\",\"song_duration_time\":%ld,"
                 "\"song_sample_rate\":44100,\"is_dsd\":0,\"is_cue\":0,\"is_sacd\":0}",
                 s->id, g_qpos + 1, t, a, al, pa, s->dur);
        esc(song, sizeof song, inner);
        snprintf(frame + 8, sizeof frame - 8, "{\"state\":%d,\"playing_num\":\"%d/%d\",\"work_mode\":\"LOCALPLAYER\","
                 "\"love\":%d,\"song\":\"%s\"}", g_playing ? 0 : 1, g_qpos + 1, g_list_n, g_love[g_cur], song);
    }
    char head[9]; snprintf(head, sizeof head, "a202%04X", (unsigned)(strlen(frame + 8) + 8));
    memcpy(frame, head, 8);
    send_frame(frame);
}
static void send_pos_locked(void){ char f[24]; snprintf(f, sizeof f, "a1030010%08lX", (unsigned long)g_pos); send_frame(f); }
static void send_vol_locked(void){ char f[24]; snprintf(f, sizeof f, "a714000C00%02X", g_volume & 0xFF); send_frame(f); }

/* The sandbox's ALSA status file: the UI also reads it to tell playing from paused. */
static void write_pcm_locked(void){
    FILE *f = fopen("/proc/asound/card0/pcm0p/sub0/status", "w");
    if(f){ fputs(g_playing ? "state: RUNNING\n" : "closed\n", f); fclose(f); }
}
static void go_to_locked(int qpos){
    if(g_list_n <= 0) return;
    g_qpos = (qpos % g_list_n + g_list_n) % g_list_n; g_cur = g_list[g_qpos]; g_pos = 0;
}
static uint64_t now_ms(void);
static void hold_start_locked(void){ g_hold_until = g_start_ms > 0 ? now_ms() + (uint64_t)g_start_ms : 0; }
/* the reserved slot's first row, read fresh from song.db on each type-5 play (as the stock player does) */
static int load_slot_locked(void){
    sqlite3 *d; sqlite3_stmt *st; int ok = 0;
    if(sqlite3_open_v2("/usr/data/fiio/db/song.db", &d, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK){ sqlite3_close(d); return 0; }
    if(sqlite3_prepare_v2(d, "SELECT PATH, IFNULL(TITLE,''), IFNULL(ARTIST,''), IFNULL(ALBUM,''), IFNULL(DURATION,0) FROM CUSTOM_PLAYLIST"
                             " WHERE PLAYLIST_ID=-1000 ORDER BY ID LIMIT 1", -1, &st, NULL) == SQLITE_OK){
        if(sqlite3_step(st) == SQLITE_ROW){
            song_t *s = &S[SLOT];
            snprintf(s->path, sizeof s->path, "%s", (const char *)sqlite3_column_text(st, 0));
            snprintf(s->title, sizeof s->title, "%s", (const char *)sqlite3_column_text(st, 1));
            snprintf(s->artist, sizeof s->artist, "%s", (const char *)sqlite3_column_text(st, 2));
            snprintf(s->album, sizeof s->album, "%s", (const char *)sqlite3_column_text(st, 3));
            s->dur = (long)sqlite3_column_int64(st, 4);
            if(s->dur <= 0 || s->dur >= 86400000) s->dur = 180000;
            s->id = 900000; ok = 1;
        }
        sqlite3_finalize(st);
    }
    sqlite3_close(d);
    return ok;
}
static void handle(const char *f, int n){
    char tag[5] = {0}; if(n < 8) return; memcpy(tag, f, 4);
    unsigned v = 0; if(n >= 12){ char h[5] = { f[8], f[9], f[10], f[11], 0 }; v = (unsigned)strtoul(h, 0, 16); }
    pthread_mutex_lock(&g_mu);
    if(!strcmp(tag, "0201")){
        if(g_idle){ pthread_mutex_unlock(&g_mu); return; }   /* nothing loaded: the keys do nothing */
        if(v == 0) g_playing = !g_playing;
        else if(v == 1){ go_to_locked(g_qpos + 1); g_playing = 1; hold_start_locked(); }
        else if(v == 2){ if(g_pos > 3000) g_pos = 0; else go_to_locked(g_qpos - 1); g_playing = 1; hold_start_locked(); }
        write_pcm_locked(); send_state_locked(); send_pos_locked();
    } else if(!strcmp(tag, "0202")){ send_state_locked(); send_pos_locked(); }
    else if(!strcmp(tag, "0103") && n >= 16){
        char h[9]; memcpy(h, f + 8, 8); h[8] = 0; g_pos = strtol(h, 0, 16); send_pos_locked();
    } else if(!strcmp(tag, "0104")){ g_love[g_cur] = !g_love[g_cur]; send_state_locked(); }
    else if(!strcmp(tag, "0715")){ g_volume = (int)(v > 120 ? 120 : v); send_vol_locked(); }
    else if(!strcmp(tag, "0102")){ g_single = v == 4; }
    else if(!strcmp(tag, "0100") && n >= 16 && strtol((char[5]){ f[12], f[13], f[14], f[15], 0 }, 0, 16) == 5){
        if(load_slot_locked()){ g_list[0] = SLOT; g_list_n = 1; g_qpos = 0; g_cur = SLOT; g_pos = 0; g_playing = 1; g_idle = 0; hold_start_locked(); }
        write_pcm_locked(); send_state_locked(); send_pos_locked();
    }
    else if(!strcmp(tag, "0657")){
        if(g_0657_ms > 0 && g_list_n > 0){ pthread_mutex_unlock(&g_mu); usleep((useconds_t)g_0657_ms * 1000); pthread_mutex_lock(&g_mu); }
        char m[16]; snprintf(m, sizeof m, "a607000C%04X", v); send_frame(m);
    }
    else if(!strcmp(tag, "0100") && n >= 16){
        char h[5] = { f[8], f[9], f[10], f[11], 0 }; int idx = (int)strtol(h, 0, 16);
        const char *name = n > 16 ? f + 16 : "";
        int nn = 0;
        for(int i = 0; i < g_n; i++)
            if(!name[0] || !strncmp(S[i].album, name, (size_t)(n - 16)) || !strncmp(S[i].artist, name, (size_t)(n - 16)))
                g_list[nn++] = i;
        if(!nn){ for(int i = 0; i < g_n; i++) g_list[i] = i; nn = g_n; }
        g_list_n = nn; go_to_locked(idx); g_playing = 1; g_idle = 0; hold_start_locked();
        write_pcm_locked(); send_state_locked(); send_pos_locked();
    }
    pthread_mutex_unlock(&g_mu);
}

static void *player_thread(void *arg){
    (void)arg;
    char buf[1100]; uint64_t last = now_ms(), last_pos = 0;
    for(;;){
        struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 100 * 1000000L; if(ts.tv_nsec >= 1000000000L){ ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
        ssize_t n = mq_timedreceive(g_rx, buf, sizeof buf, NULL, &ts);
        if(n > 0){ buf[n < (ssize_t)sizeof buf ? n : (ssize_t)sizeof buf - 1] = 0; handle(buf, (int)n); }
        uint64_t t = now_ms();
        pthread_mutex_lock(&g_mu);
        if(g_idle){ last = t; pthread_mutex_unlock(&g_mu); continue; }
        if(g_playing && g_n && g_hold_until && t >= g_hold_until){ g_hold_until = 0; last_pos = 0; }   /* the first audio */
        if(g_playing && g_n && !g_hold_until){
            g_pos += (long)(t - last);
            if(g_pos >= S[g_cur].dur){
                if(g_single){ g_pos = S[g_cur].dur; g_playing = 0; write_pcm_locked(); send_state_locked(); send_pos_locked(); }   /* Single: stops at the end */
                else { go_to_locked(g_qpos + 1); send_state_locked(); }
            }
            if(t - last_pos >= 500){ send_pos_locked(); last_pos = t; }
        }
        last = t;
        pthread_mutex_unlock(&g_mu);
    }
    return NULL;
}

/* The Disc's physical buttons (display.c maps the keyboard here). The stock player owns these keys on the Disc. */
void preview_disc_key(int code);   /* main.c: the UI reads the same key press (x2000_key on the Disc) */
void fake_player_key(int key){
    pthread_mutex_lock(&g_mu);
    switch(key){
    case 'u': g_volume = g_volume + 2 > 120 ? 120 : g_volume + 2; send_vol_locked(); break;
    case 'd': g_volume = g_volume - 2 < 0 ? 0 : g_volume - 2; send_vol_locked(); break;
    case 'p': g_playing = !g_playing; write_pcm_locked(); send_state_locked(); send_pos_locked(); preview_disc_key(250); break;
    case 'n': go_to_locked(g_qpos + 1); g_playing = 1; write_pcm_locked(); send_state_locked(); send_pos_locked(); break;
    case 'b': go_to_locked(g_qpos - 1); g_playing = 1; write_pcm_locked(); send_state_locked(); send_pos_locked(); break;
    case 'w': { g_screen = !g_screen; char f[16]; snprintf(f, sizeof f, "aa23000C%04X", g_screen); send_frame(f); break; }
    }
    pthread_mutex_unlock(&g_mu);
}

/* The UI admits SD features only after the player launcher's verdict names a live process called mq_player
 * (main.c launch_status_get). A sleeping child with that name stands in for the stock player's process. */
static void stand_in_process(void){
    pid_t pid = fork();
    if(pid == 0){
        prctl(PR_SET_PDEATHSIG, SIGKILL); prctl(PR_SET_NAME, "mq_player");
        for(;;) pause();
    }
    if(pid < 0) return;
    FILE *f = fopen("/tmp/.diskos_launch_status", "w");
    if(f){ fprintf(f, "guard=1 local=1 pid=%d\n", (int)pid); fclose(f); }
}
/* the stock player creates its playlist tables in song.db (docs/RE_CATALOGUE.md); the reserved slot lives there */
static void stock_tables(void){
    sqlite3 *d;
    if(sqlite3_open_v2("/usr/data/fiio/db/song.db", &d, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) == SQLITE_OK)
        sqlite3_exec(d, "CREATE TABLE IF NOT EXISTS CUSTOM_PLAYLIST (ID INTEGER PRIMARY KEY AUTOINCREMENT, PLAYLIST_ID INTEGER,"
                        " PATH TEXT, NAME TEXT, TITLE TEXT, ALBUM TEXT, ARTIST TEXT, GENRE TEXT, DISC INTEGER, TRACK INTEGER,"
                        " IS_CUE INTEGER, IS_ISO INTEGER, IS_DSD INTEGER, OFFSET BIGINT, DURATION BIGINT, ALBUM_ARTIST TEXT,"
                        " UNIQUE(PLAYLIST_ID,PATH,TRACK));"
                        "CREATE TABLE IF NOT EXISTS CUSTOM_PLAYLIST_INDEX (LIST_ID INTEGER PRIMARY KEY, LIST_NAME TEXT, M3U_PATH TEXT);"
                        /* V2.57 favourites: without it the book check before a music play fails and every Library tap
                         * says "Library is finishing setup" */
                        "CREATE TABLE IF NOT EXISTS MY_LOVE (ID INTEGER PRIMARY KEY AUTOINCREMENT, PATH TEXT, NAME TEXT,"
                        " TITLE TEXT, ALBUM TEXT, ARTIST TEXT, GENRE TEXT, TRACK INTEGER, IS_CUE INTEGER, IS_ISO INTEGER,"
                        " DURATION BIGINT);",
                     0, 0, 0);
    sqlite3_close(d);
}
void preview_mq_cleanup(void);   /* host_shim.c */
void fake_player_start(void){
    static int started; if(started) return; started = 1;
    load_songs();
    stock_tables();
    stand_in_process();
    preview_mq_cleanup(); atexit(preview_mq_cleanup);
    struct mq_attr pa = { .mq_maxmsg = 10, .mq_msgsize = 1024 }, ua = { .mq_maxmsg = 10, .mq_msgsize = 8192 };
    g_rx = mq_open("/player", O_RDONLY | O_CREAT, 0600, &pa);
    mqd_t ui = mq_open("/ui", O_RDONLY | O_CREAT, 0600, &ua);   /* created here so ipc.c inherits these attributes */
    if(g_rx == (mqd_t)-1 || ui == (mqd_t)-1){ perror("fake player: mq_open"); return; }
    mq_close(ui);
    const char *e;
    g_cur = (e = getenv("DISKOS_PREVIEW_TRACK")) ? atoi(e) : 0;
    if(g_cur < 0 || g_cur >= g_n) g_cur = 0;
    g_qpos = g_cur;
    g_pos = (e = getenv("DISKOS_PREVIEW_POS_MS")) ? atol(e) : 74000;
    g_playing = !getenv("DISKOS_PREVIEW_PAUSED");
    if(getenv("DISKOS_PREVIEW_IDLE")){ g_idle = 1; g_playing = 0; }
    g_start_ms = (e = getenv("DISKOS_PREVIEW_START_MS")) ? atol(e) : 0;
    g_0657_ms = (e = getenv("DISKOS_PREVIEW_0657_MS")) ? atol(e) : 0;
    pthread_mutex_lock(&g_mu);
    write_pcm_locked(); send_frame("a607000C0008"); send_state_locked(); send_pos_locked();
    pthread_mutex_unlock(&g_mu);
    pthread_t t; pthread_create(&t, NULL, player_thread, NULL); pthread_detach(t);
}
