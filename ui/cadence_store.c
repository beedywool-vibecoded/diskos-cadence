/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Cadence on the Disc: the library cache. See cadence_store.h. */
#include "dispname.h"
#include "cadence_store.h"
#include "sqlite3.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define STORE_VERSION 2
static sqlite3 *g_db;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

static const char *SCHEMA =
    "PRAGMA journal_mode=DELETE;PRAGMA synchronous=NORMAL;"
    "CREATE TABLE IF NOT EXISTS meta(k TEXT PRIMARY KEY, v TEXT);"
    "CREATE TABLE IF NOT EXISTS song(key TEXT PRIMARY KEY, title TEXT, artist TEXT, album_artist TEXT, album TEXT,"
    " album_key TEXT, track INT, disc INT, year INT, genre TEXT, dur REAL, size INT, fmt TEXT, art TEXT, liked INT,"
    " added INT, plays INT, sort TEXT, artist_key TEXT, liked_at INT);"
    "CREATE INDEX IF NOT EXISTS song_liked ON song(liked, liked_at);"
    "CREATE INDEX IF NOT EXISTS song_artist ON song(artist_key);"
    "CREATE INDEX IF NOT EXISTS song_sort ON song(sort);"
    "CREATE INDEX IF NOT EXISTS song_album ON song(album_key, disc, track);"
    "CREATE TABLE IF NOT EXISTS album(key TEXT PRIMARY KEY, name TEXT, artist TEXT, year INT, count INT, art TEXT, sort TEXT);"
    "CREATE TABLE IF NOT EXISTS artist(key TEXT PRIMARY KEY, name TEXT, count INT, art TEXT, sort TEXT);"
    "CREATE TABLE IF NOT EXISTS playlist(key TEXT PRIMARY KEY, name TEXT, count INT, updated INT, art TEXT, keep INT, sort TEXT,"
    " rev TEXT, mrev TEXT);"   /* mrev: the rev its members were fetched at (lists/:key) */
    "CREATE TABLE IF NOT EXISTS plsong(pl TEXT, pos INT, song TEXT, PRIMARY KEY(pl, pos));";

int cst_is_open(void){ return g_db != NULL; }
int cst_open(const char *path){
    pthread_mutex_lock(&g_mu);
    if(g_db){ pthread_mutex_unlock(&g_mu); return 0; }
    int r = sqlite3_open_v2(path, &g_db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, NULL);
    if(r == SQLITE_OK){
        sqlite3_busy_timeout(g_db, 2000);
        sqlite3_soft_heap_limit64(2 * 1024 * 1024);
        /* the catalog is a cache: another schema version is dropped and fetched again */
        sqlite3_stmt *v; int ver = -1;
        if(sqlite3_prepare_v2(g_db, "PRAGMA user_version", -1, &v, NULL) == SQLITE_OK){ if(sqlite3_step(v) == SQLITE_ROW) ver = sqlite3_column_int(v, 0); sqlite3_finalize(v); }
        if(ver != STORE_VERSION)
            sqlite3_exec(g_db, "DROP TABLE IF EXISTS song;DROP TABLE IF EXISTS album;DROP TABLE IF EXISTS artist;DROP TABLE IF EXISTS playlist;"
                               "DROP TABLE IF EXISTS plsong;DROP TABLE IF EXISTS liked;DROP TABLE IF EXISTS meta;", NULL, NULL, NULL);
        r = sqlite3_exec(g_db, SCHEMA, NULL, NULL, NULL);
        if(r == SQLITE_OK && ver != STORE_VERSION){ char q[48]; snprintf(q, sizeof q, "PRAGMA user_version=%d", STORE_VERSION); r = sqlite3_exec(g_db, q, NULL, NULL, NULL); }
    }
    if(r != SQLITE_OK){ if(g_db) sqlite3_close(g_db); g_db = NULL; }
    pthread_mutex_unlock(&g_mu);
    return r == SQLITE_OK ? 0 : -1;
}
void cst_close(void){
    pthread_mutex_lock(&g_mu);
    if(g_db) sqlite3_close(g_db);
    g_db = NULL;
    pthread_mutex_unlock(&g_mu);
}
static int exec_locked(const char *sql){ return g_db && sqlite3_exec(g_db, sql, NULL, NULL, NULL) == SQLITE_OK ? 0 : -1; }
int cst_begin(void){ pthread_mutex_lock(&g_mu); int r = exec_locked("BEGIN IMMEDIATE;"); if(r) pthread_mutex_unlock(&g_mu); return r; }
int cst_commit(void){ int r = exec_locked("COMMIT;"); if(r) exec_locked("ROLLBACK;"); pthread_mutex_unlock(&g_mu); return r; }
void cst_rollback(void){ exec_locked("ROLLBACK;"); pthread_mutex_unlock(&g_mu); }
int cst_clear(void){
    pthread_mutex_lock(&g_mu);
    int r = exec_locked("BEGIN;DELETE FROM song;DELETE FROM album;DELETE FROM artist;DELETE FROM playlist;DELETE FROM plsong;DELETE FROM meta;COMMIT;");
    pthread_mutex_unlock(&g_mu);
    return r;
}
int cst_meta_get(const char *k, char *v, size_t cap){
    int found = 0;
    if(cap) v[0] = 0;
    pthread_mutex_lock(&g_mu);
    sqlite3_stmt *st;
    if(g_db && sqlite3_prepare_v2(g_db, "SELECT v FROM meta WHERE k=?1", -1, &st, NULL) == SQLITE_OK){
        sqlite3_bind_text(st, 1, k, -1, SQLITE_STATIC);
        if(sqlite3_step(st) == SQLITE_ROW){ snprintf(v, cap, "%s", (const char *)sqlite3_column_text(st, 0) ? (const char *)sqlite3_column_text(st, 0) : ""); found = 1; }
        sqlite3_finalize(st);
    }
    pthread_mutex_unlock(&g_mu);
    return found;
}
static int meta_set_locked(const char *k, const char *v){
    sqlite3_stmt *st; int r = -1;
    if(g_db && sqlite3_prepare_v2(g_db, "INSERT OR REPLACE INTO meta(k,v) VALUES(?1,?2)", -1, &st, NULL) == SQLITE_OK){
        sqlite3_bind_text(st, 1, k, -1, SQLITE_STATIC); sqlite3_bind_text(st, 2, v, -1, SQLITE_STATIC);
        r = sqlite3_step(st) == SQLITE_DONE ? 0 : -1;
        sqlite3_finalize(st);
    }
    return r;
}
/* a meta write inside an open transaction (the mutex is held by cst_begin) or on its own */
int cst_meta_set(const char *k, const char *v){
    if(pthread_mutex_trylock(&g_mu) == 0){ int r = meta_set_locked(k, v); pthread_mutex_unlock(&g_mu); return r; }
    return meta_set_locked(k, v);   /* the caller holds the transaction (same thread) */
}
/* sort key: lower-cased, a leading "the " dropped */
static void sortkey(const char *s, char *out, size_t cap){
    if(!strncasecmp(s, "the ", 4)) s += 4;
    size_t o = 0;
    for(; *s && o + 1 < cap; s++) out[o++] = (char)((unsigned char)*s < 128 ? tolower((unsigned char)*s) : *s);
    out[o] = 0;
}
static const char *col0(sqlite3_stmt *st){ const char *s = (const char *)sqlite3_column_text(st, 0); return s ? s : ""; }
static void bt(sqlite3_stmt *st, int i, const char *s){ sqlite3_bind_text(st, i, s ? s : "", -1, SQLITE_TRANSIENT); }
int cst_apply(const cad_rec *r){
    if(!g_db) return -1;
    sqlite3_stmt *st = NULL; int rc = SQLITE_DONE; char sk[CAD_TXT];
    switch(r->t){
    case CR_SONG:
        if(sqlite3_prepare_v2(g_db, "INSERT OR REPLACE INTO song(key,title,artist,album_artist,album,album_key,track,disc,year,genre,dur,size,fmt,art,liked,added,plays,sort,artist_key,liked_at)"
                                    " VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17,?18,?19,?20)", -1, &st, NULL) != SQLITE_OK) return -1;
        sortkey(r->title[0] ? r->title : r->key, sk, sizeof sk);
        bt(st, 1, r->key); bt(st, 2, r->title[0] ? r->title : r->key); bt(st, 3, r->artist); bt(st, 4, r->album_artist[0] ? r->album_artist : r->artist);
        bt(st, 5, r->album); bt(st, 6, r->album_key); sqlite3_bind_int(st, 7, r->track); sqlite3_bind_int(st, 8, r->disc);
        sqlite3_bind_int(st, 9, r->year); bt(st, 10, r->genre); sqlite3_bind_double(st, 11, r->dur); sqlite3_bind_int64(st, 12, r->size);
        bt(st, 13, r->fmt); bt(st, 14, r->art); sqlite3_bind_int(st, 15, r->liked); sqlite3_bind_int64(st, 16, r->added);
        sqlite3_bind_int(st, 17, r->plays); bt(st, 18, sk); bt(st, 19, r->artist_key); sqlite3_bind_int64(st, 20, r->liked_at);
        rc = sqlite3_step(st);
        break;
    case CR_ALBUM:
        if(sqlite3_prepare_v2(g_db, "INSERT OR REPLACE INTO album(key,name,artist,year,count,art,sort) VALUES(?1,?2,?3,?4,?5,?6,?7)", -1, &st, NULL) != SQLITE_OK) return -1;
        sortkey(r->name, sk, sizeof sk);
        bt(st, 1, r->key); bt(st, 2, r->name); bt(st, 3, r->artist); sqlite3_bind_int(st, 4, r->year); sqlite3_bind_int(st, 5, r->count);
        bt(st, 6, r->art); bt(st, 7, sk);
        rc = sqlite3_step(st);
        break;
    case CR_ARTIST:
        if(sqlite3_prepare_v2(g_db, "INSERT OR REPLACE INTO artist(key,name,count,art,sort) VALUES(?1,?2,?3,?4,?5)", -1, &st, NULL) != SQLITE_OK) return -1;
        sortkey(r->name, sk, sizeof sk);
        bt(st, 1, r->key); bt(st, 2, r->name); sqlite3_bind_int(st, 3, r->count); bt(st, 4, r->art); bt(st, 5, sk);
        rc = sqlite3_step(st);
        break;
    case CR_PLAYLIST:
        /* the members come from lists/:key when rev changes (cst_lists_stale / cst_set_members) */
        if(sqlite3_prepare_v2(g_db, "INSERT INTO playlist(key,name,count,updated,art,keep,sort,rev,mrev) VALUES(?1,?2,?3,?4,?5,0,?6,?7,'')"
                                    " ON CONFLICT(key) DO UPDATE SET name=excluded.name,count=excluded.count,updated=excluded.updated,"
                                    "art=excluded.art,sort=excluded.sort,rev=excluded.rev", -1, &st, NULL) != SQLITE_OK) return -1;
        sortkey(r->name, sk, sizeof sk);
        bt(st, 1, r->key); bt(st, 2, r->name); sqlite3_bind_int(st, 3, r->count); sqlite3_bind_int64(st, 4, r->updated);
        bt(st, 5, r->art); bt(st, 6, sk); bt(st, 7, r->rev[0] ? r->rev : "-");
        rc = sqlite3_step(st);
        break;
    case CR_DEL: {
        const char *tbl = !strcmp(r->kind, "album") ? "album" : !strcmp(r->kind, "artist") ? "artist" : !strcmp(r->kind, "playlist") ? "playlist" : "song";
        char sql[96]; snprintf(sql, sizeof sql, "DELETE FROM %s WHERE key=?1", tbl);
        if(sqlite3_prepare_v2(g_db, sql, -1, &st, NULL) != SQLITE_OK) return -1;
        bt(st, 1, r->key);
        rc = sqlite3_step(st);
        if(!strcmp(tbl, "playlist")){
            sqlite3_stmt *d;
            if(sqlite3_prepare_v2(g_db, "DELETE FROM plsong WHERE pl=?1", -1, &d, NULL) == SQLITE_OK){ bt(d, 1, r->key); sqlite3_step(d); sqlite3_finalize(d); }
        }
        break;
    }
    default: return 0;
    }
    if(st) sqlite3_finalize(st);
    return rc == SQLITE_DONE ? 0 : -1;
}
/* playlists whose members are older than their rev: up to max keys into keys[] */
int cst_lists_stale(char (*keys)[CAD_KEY_MAX], int max){
    int n = 0;
    pthread_mutex_lock(&g_mu);
    sqlite3_stmt *st;
    if(g_db && sqlite3_prepare_v2(g_db, "SELECT key FROM playlist WHERE rev IS NOT mrev LIMIT ?1", -1, &st, NULL) == SQLITE_OK){
        sqlite3_bind_int(st, 1, max);
        while(n < max && sqlite3_step(st) == SQLITE_ROW) snprintf(keys[n++], CAD_KEY_MAX, "%s", col0(st));
        sqlite3_finalize(st);
    }
    pthread_mutex_unlock(&g_mu);
    return n;
}
/* replace a playlist's members (keys: NUL-separated, n of them) and mark them fetched at its current rev */
int cst_set_members(const char *pl, const char *keys, int n){
    if(cst_begin()) return -1;
    sqlite3_stmt *st; int ok = 1;
    if(sqlite3_prepare_v2(g_db, "DELETE FROM plsong WHERE pl=?1", -1, &st, NULL) == SQLITE_OK){ bt(st, 1, pl); sqlite3_step(st); sqlite3_finalize(st); } else ok = 0;
    if(ok && sqlite3_prepare_v2(g_db, "INSERT OR REPLACE INTO plsong(pl,pos,song) VALUES(?1,?2,?3)", -1, &st, NULL) == SQLITE_OK){
        const char *k = keys;
        for(int i = 0; i < n && k; i++, k += strlen(k) + 1){
            sqlite3_reset(st); bt(st, 1, pl); sqlite3_bind_int(st, 2, i); bt(st, 3, k);
            if(sqlite3_step(st) != SQLITE_DONE){ ok = 0; break; }
        }
        sqlite3_finalize(st);
    } else ok = 0;
    if(ok && sqlite3_prepare_v2(g_db, "UPDATE playlist SET mrev=rev, count=?2 WHERE key=?1", -1, &st, NULL) == SQLITE_OK){
        bt(st, 1, pl); sqlite3_bind_int(st, 2, n); sqlite3_step(st); sqlite3_finalize(st);
    }
    if(!ok){ cst_rollback(); return -1; }
    return cst_commit();
}
int cst_count_songs(void){
    int n = 0;
    pthread_mutex_lock(&g_mu);
    sqlite3_stmt *st;
    if(g_db && sqlite3_prepare_v2(g_db, "SELECT count(*) FROM song", -1, &st, NULL) == SQLITE_OK){
        if(sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int(st, 0);
        sqlite3_finalize(st);
    }
    pthread_mutex_unlock(&g_mu);
    return n;
}

/* ---- lists ---- */
void cst_list_free(cst_list *l){
    free(l->type); free(l->key); free(l->title); free(l->sub); free(l->dur); free(l->count); free(l->arena);
    memset(l, 0, sizeof *l);
}
static int arena_put(cst_list *l, const char *s){
    size_t n = strlen(s ? s : "") + 1;
    if(l->alen + n > l->acap){
        size_t nc = l->acap ? l->acap * 2 : 16384;
        while(nc < l->alen + n) nc *= 2;
        char *a = realloc(l->arena, nc);
        if(!a) return -1;
        l->arena = a; l->acap = nc;
    }
    memcpy(l->arena + l->alen, s ? s : "", n);
    int off = (int)l->alen; l->alen += n;
    return off;
}
static int list_add(cst_list *l, char type, const char *key, const char *title, const char *sub, double dur, int count){
    if(l->n == l->cap){
        int nc = l->cap ? l->cap * 2 : 64;
        char *t = realloc(l->type, (size_t)nc); if(!t) return -1; l->type = t;
        int *k = realloc(l->key, sizeof(int) * (size_t)nc); if(!k) return -1; l->key = k;
        int *ti = realloc(l->title, sizeof(int) * (size_t)nc); if(!ti) return -1; l->title = ti;
        int *s = realloc(l->sub, sizeof(int) * (size_t)nc); if(!s) return -1; l->sub = s;
        float *d = realloc(l->dur, sizeof(float) * (size_t)nc); if(!d) return -1; l->dur = d;
        int *c = realloc(l->count, sizeof(int) * (size_t)nc); if(!c) return -1; l->count = c;
        l->cap = nc;
    }
    char shown[CAD_TXT]; dn_copy(shown, sizeof shown, title ? title : "");   /* a title that is a file name: no extension */
    int ok = arena_put(l, key), ot = arena_put(l, shown), os = arena_put(l, sub);
    if(ok < 0 || ot < 0 || os < 0) return -1;
    l->type[l->n] = type; l->key[l->n] = ok; l->title[l->n] = ot; l->sub[l->n] = os; l->dur[l->n] = (float)dur; l->count[l->n] = count;
    l->n++;
    return 0;
}
static const char *col(sqlite3_stmt *st, int i){ const char *s = (const char *)sqlite3_column_text(st, i); return s ? s : ""; }
static int run(cst_list *l, char type, const char *sql, const char *arg, int max, int sub_mode){
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(g_db, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    if(arg) sqlite3_bind_text(st, 1, arg, -1, SQLITE_STATIC);
    sqlite3_bind_int(st, arg ? 2 : 1, max);
    while(l->n < max && sqlite3_step(st) == SQLITE_ROW){
        char sub[CAD_TXT * 2];
        const char *a = col(st, 2), *b = col(st, 3);
        int cnt = sqlite3_column_int(st, 5);
        if(sub_mode == 0) snprintf(sub, sizeof sub, "%s", a);                       /* songs: the artist */
        else if(sub_mode == 1) snprintf(sub, sizeof sub, "%s", a);                  /* albums: the artist */
        else if(sub_mode == 2) snprintf(sub, sizeof sub, "%d song%s", cnt, cnt == 1 ? "" : "s");
        else snprintf(sub, sizeof sub, "%s%s%s", a, a[0] && b[0] ? " \xC2\xB7 " : "", b);
        if(list_add(l, type, col(st, 0), col(st, 1), sub, sqlite3_column_double(st, 4), cnt) < 0) break;
    }
    sqlite3_finalize(st);
    return l->n;
}
/* one page of a browse list: rows [offset, offset + max) in the list's order (search: offset ignored, at most max) */
int cst_query_page(cst_kind kind, const char *arg, int offset, int max, cst_list *out){
    memset(out, 0, sizeof *out);
    if(max <= 0) max = 2000;
    if(offset < 0) offset = 0;
    static const char *const SQL[] = {
        [CL_SONGS] = "SELECT key,title,artist,album,dur,0 FROM song ORDER BY sort LIMIT ?1",
        [CL_LIKED] = "SELECT key,title,artist,album,dur,0 FROM song WHERE liked=1 ORDER BY liked_at DESC, sort LIMIT ?1",
        [CL_ALBUMS] = "SELECT key,name,artist,'',0,count FROM album ORDER BY sort LIMIT ?1",
        [CL_ARTISTS] = "SELECT key,name,'','',0,count FROM artist ORDER BY sort LIMIT ?1",
        [CL_PLAYLISTS] = "SELECT key,name,'','',0,count FROM playlist ORDER BY sort LIMIT ?1",
        [CL_ALBUM_SONGS] = "SELECT key,title,artist,'',dur,track FROM song WHERE album_key=?1 ORDER BY disc,track,sort LIMIT ?2",
        [CL_ARTIST_SONGS] = "SELECT key,title,album,'',dur,0 FROM song WHERE artist_key=?1 ORDER BY album, disc, track LIMIT ?2",
        [CL_PLAYLIST_SONGS] = "SELECT s.key,s.title,s.artist,s.album,s.dur,0 FROM plsong p JOIN song s ON s.key=p.song WHERE p.pl=?1 ORDER BY p.pos LIMIT ?2",
    };
    static const char TYPE[] = { [CL_SONGS] = 's', [CL_LIKED] = 's', [CL_ALBUMS] = 'a', [CL_ARTISTS] = 'r', [CL_PLAYLISTS] = 'p',
                                 [CL_ALBUM_SONGS] = 's', [CL_ARTIST_SONGS] = 's', [CL_PLAYLIST_SONGS] = 's' };
    static const int SUB[] = { [CL_ALBUMS] = 1, [CL_ARTISTS] = 2, [CL_PLAYLISTS] = 2 };
    static const int ARG[] = { [CL_ALBUM_SONGS] = 1, [CL_ARTIST_SONGS] = 1, [CL_PLAYLIST_SONGS] = 1 };
    pthread_mutex_lock(&g_mu);
    if(!g_db){ pthread_mutex_unlock(&g_mu); return -1; }
    int r = 0;
    if(kind == CL_SEARCH){
        char like[200]; size_t o = 0;
        like[o++] = '%';
        for(const char *c = arg ? arg : ""; *c && o + 3 < sizeof like; c++){ if(*c == '%' || *c == '_' || *c == '\\') like[o++] = '\\'; like[o++] = *c; }
        like[o++] = '%'; like[o] = 0;
        int each = max / 3 > 0 ? max / 3 : 1;
        r = run(out, 'r', "SELECT key,name,'','',0,count FROM artist WHERE name LIKE ?1 ESCAPE '\\' ORDER BY sort LIMIT ?2", like, each, 2);
        if(r >= 0) r = run(out, 'a', "SELECT key,name,artist,'',0,count FROM album WHERE name LIKE ?1 ESCAPE '\\' ORDER BY sort LIMIT ?2", like, out->n + each, 1);
        if(r >= 0) r = run(out, 's', "SELECT key,title,artist,album,dur,0 FROM song WHERE title LIKE ?1 ESCAPE '\\' OR artist LIKE ?1 ESCAPE '\\' OR album LIKE ?1 ESCAPE '\\' ORDER BY sort LIMIT ?2", like, max, 0);
    } else if((unsigned)kind < sizeof SQL / sizeof SQL[0] && SQL[kind]){
        char sql[400];
        snprintf(sql, sizeof sql, "%s OFFSET %d", SQL[kind], offset);
        r = run(out, TYPE[kind], sql, ARG[kind] ? arg : NULL, max, SUB[kind]);
    } else r = -1;
    pthread_mutex_unlock(&g_mu);
    return r < 0 ? -1 : out->n;
}
int cst_query(cst_kind kind, const char *arg, cst_list *out, int max){ return cst_query_page(kind, arg, 0, max, out); }
/* how many rows a browse list has (-1: unknown, the catalog is closed or the kind is a search) */
int cst_count(cst_kind kind, const char *arg){
    static const char *const SQL[] = {
        [CL_SONGS] = "SELECT COUNT(*) FROM song",
        [CL_LIKED] = "SELECT COUNT(*) FROM song WHERE liked=1",
        [CL_ALBUMS] = "SELECT COUNT(*) FROM album",
        [CL_ARTISTS] = "SELECT COUNT(*) FROM artist",
        [CL_PLAYLISTS] = "SELECT COUNT(*) FROM playlist",
        [CL_ALBUM_SONGS] = "SELECT COUNT(*) FROM song WHERE album_key=?1",
        [CL_ARTIST_SONGS] = "SELECT COUNT(*) FROM song WHERE artist_key=?1",
        [CL_PLAYLIST_SONGS] = "SELECT COUNT(*) FROM plsong p JOIN song s ON s.key=p.song WHERE p.pl=?1",
    };
    if((unsigned)kind >= sizeof SQL / sizeof SQL[0] || !SQL[kind]) return -1;
    int n = -1;
    pthread_mutex_lock(&g_mu);
    sqlite3_stmt *st;
    if(g_db && sqlite3_prepare_v2(g_db, SQL[kind], -1, &st, NULL) == SQLITE_OK){
        if(strstr(SQL[kind], "?1")) sqlite3_bind_text(st, 1, arg ? arg : "", -1, SQLITE_STATIC);
        if(sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int(st, 0);
        sqlite3_finalize(st);
    }
    pthread_mutex_unlock(&g_mu);
    return n;
}
int cst_song_get(const char *key, cst_song *s){
    memset(s, 0, sizeof *s);
    int found = 0;
    pthread_mutex_lock(&g_mu);
    sqlite3_stmt *st;
    if(g_db && sqlite3_prepare_v2(g_db, "SELECT key,title,artist,album,album_artist,art,fmt,dur,size,track,liked FROM song WHERE key=?1", -1, &st, NULL) == SQLITE_OK){
        sqlite3_bind_text(st, 1, key, -1, SQLITE_STATIC);
        if(sqlite3_step(st) == SQLITE_ROW){
            snprintf(s->key, sizeof s->key, "%s", col(st, 0)); snprintf(s->title, sizeof s->title, "%s", col(st, 1)); dn_strip_audio_ext(s->title);
            snprintf(s->artist, sizeof s->artist, "%s", col(st, 2)); snprintf(s->album, sizeof s->album, "%s", col(st, 3));
            snprintf(s->album_artist, sizeof s->album_artist, "%s", col(st, 4)); snprintf(s->art, sizeof s->art, "%s", col(st, 5));
            snprintf(s->fmt, sizeof s->fmt, "%s", col(st, 6)); s->dur = sqlite3_column_double(st, 7); s->size = sqlite3_column_int64(st, 8);
            s->track = sqlite3_column_int(st, 9); s->liked = sqlite3_column_int(st, 10);
            found = 1;
        }
        sqlite3_finalize(st);
    }
    pthread_mutex_unlock(&g_mu);
    return found;
}
