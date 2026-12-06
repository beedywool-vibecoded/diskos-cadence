/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Cadence on the Disc: the library cache (catalog.db, SQLite, on the card under .diskos/cadence, rebuildable).
 * One connection behind a mutex: the net worker writes delta pages, the UI thread reads short lists. */
#ifndef DISKOS_CADENCE_STORE_H
#define DISKOS_CADENCE_STORE_H
#include "cadence_proto.h"

int  cst_open(const char *path);      /* 0 ok; creates the tables */
void cst_close(void);
int  cst_is_open(void);
int  cst_begin(void);
int  cst_commit(void);
void cst_rollback(void);
int  cst_apply(const cad_rec *r);     /* inside a transaction; 0 ok */
int  cst_clear(void);                 /* forget everything (a full resync or another account) */
int  cst_meta_get(const char *k, char *v, size_t cap);   /* 1 found */
int  cst_meta_set(const char *k, const char *v);
int  cst_count_songs(void);
int  cst_lists_stale(char (*keys)[CAD_KEY_MAX], int max);   /* playlists to fetch members for */
int  cst_set_members(const char *pl, const char *keys, int n);   /* keys NUL-separated; 0 ok */

/* browse lists: a compact copy (offsets into one arena), at most max rows */
typedef enum { CL_SONGS, CL_ALBUMS, CL_ARTISTS, CL_PLAYLISTS, CL_LIKED, CL_ALBUM_SONGS, CL_ARTIST_SONGS, CL_PLAYLIST_SONGS, CL_SEARCH } cst_kind;
typedef struct {
    int n, cap;
    char *type;            /* 's' song, 'a' album, 'r' artist, 'p' playlist */
    int *key, *title, *sub; /* offsets into arena */
    float *dur;
    int *count;
    char *arena; size_t alen, acap;
} cst_list;
int  cst_query(cst_kind kind, const char *arg, cst_list *out, int max);   /* rows, -1 error */
int  cst_query_page(cst_kind kind, const char *arg, int offset, int max, cst_list *out);   /* rows [offset, offset+max) */
int  cst_count(cst_kind kind, const char *arg);   /* rows in that list, -1 unknown (closed, or a search) */
void cst_list_free(cst_list *l);
static inline const char *cst_key(const cst_list *l, int i){ return l->arena + l->key[i]; }
static inline const char *cst_title(const cst_list *l, int i){ return l->arena + l->title[i]; }
static inline const char *cst_sub(const cst_list *l, int i){ return l->arena + l->sub[i]; }

typedef struct { char key[CAD_KEY_MAX], title[CAD_TXT], artist[CAD_TXT], album[CAD_TXT], album_artist[CAD_TXT], art[128], fmt[16]; double dur; int64_t size; int track, liked; } cst_song;
int  cst_song_get(const char *key, cst_song *s);   /* 1 found */
#endif
