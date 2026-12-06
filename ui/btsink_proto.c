/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bluetooth DAC mode: the phone's track from BlueZ's MediaPlayer1, as dbus-monitor / dbus-send print it (btsink_proto.h).
 *
 *   signal time=… sender=:1.5 -> destination=(null destination) serial=9 path=/org/bluez/hci0/dev_AA_…/player0;
 *       interface=org.freedesktop.DBus.Properties; member=PropertiesChanged
 *      string "org.bluez.MediaPlayer1"
 *      array [
 *         dict entry(
 *            string "Track"
 *            variant             array [
 *                  dict entry(
 *                     string "Title"
 *                     variant                      string "Song"
 *   …
 * The stock dbus-send / dbus-monitor print string contents raw (no escaping, btalias.c): a value runs from the first
 * quote to the last one on its line. */
#include "btsink_proto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static void cp(char *d, size_t n, const char *s){ size_t l = strlen(s); if(l >= n) l = n - 1; memcpy(d, s, l); d[l] = 0; }
void bsk_init(bsk_state *s, bsk_parser *p){
    if(s) memset(s, 0, sizeof *s);
    if(p) memset(p, 0, sizeof *p);
}
static const char *skip_ws(const char *l){ while(*l == ' ' || *l == '\t') l++; return l; }
/* `string "…"` at l: the text between the first and the last quote */
static int quoted(const char *l, char *out, size_t cap){
    const char *a = strchr(l, '"'), *b = strrchr(l, '"');
    if(!a || b <= a){ if(cap) out[0] = 0; return 0; }
    size_t n = (size_t)(b - a - 1);
    if(n >= cap) n = cap - 1;
    memcpy(out, a + 1, n); out[n] = 0;
    return 1;
}
static void apply_str(bsk_state *s, const char *key, const char *v){
    char *dst = NULL; size_t cap = 0;
    if(!strcmp(key, "Title")){ dst = s->title; cap = sizeof s->title; s->have_track = 1; }
    else if(!strcmp(key, "Artist")){ dst = s->artist; cap = sizeof s->artist; }
    else if(!strcmp(key, "Album")){ dst = s->album; cap = sizeof s->album; }
    else if(!strcmp(key, "Status")){ dst = s->status; cap = sizeof s->status; }
    else if(!strcmp(key, "Name")){ dst = s->name; cap = sizeof s->name; }
    /* AVRCP's "no such attribute" text (Android sends "Not Provided" before the song's metadata): shown as nothing,
     * so the view falls back to a neutral placeholder (btsink.c: the player's name, else "Phone") */
    if(dst != s->status && dst != s->name && (!strcasecmp(v, "Not Provided") || !strcasecmp(v, "Not provided."))) v = "";
    if(!dst || !strcmp(dst, v)) return;
    cp(dst, cap, v); s->gen++;
}
static void apply_num(bsk_state *s, const char *key, long v){
    if(!strcmp(key, "Duration")){ if(s->duration_ms != v){ s->duration_ms = v; s->gen++; } }
    else if(!strcmp(key, "Position")){ s->position_ms = v; s->pos_gen++; s->gen++; }
}
void bsk_line(bsk_state *s, bsk_parser *p, const char *line){
    const char *l = skip_ws(line);
    /* a new message */
    if(!strncmp(l, "signal ", 7) || !strncmp(l, "method return", 13) || !strncmp(l, "method call", 11) || !strncmp(l, "error ", 6)){
        memset(p, 0, sizeof *p);
        p->in_msg = 1;
        if(!strncmp(l, "signal ", 7)){
            const char *a = strstr(l, " path=");
            if(a && strstr(l, "member=PropertiesChanged")){
                a += 6;
                size_t n = strcspn(a, "; ");
                if(n >= sizeof p->path) n = sizeof p->path - 1;
                memcpy(p->path, a, n); p->path[n] = 0;
                if(!strstr(p->path, "/player")) p->path[0] = 0;
                p->first_string = 1;
            }
        } else if(!strncmp(l, "method return", 13)) {
            /* a GetAll reply carries no path: it is about the player we asked (s->path), if any; GetManagedObjects names
             * each object with an `object path` line */
            if(s->path[0]) cp(p->path, sizeof p->path, s->path);
            p->msg_ok = 1;
        }
        return;
    }
    if(!p->in_msg) return;
    if(!strncmp(l, "object path ", 12)){
        char v[BSK_PATH]; quoted(l, v, sizeof v);
        const char *q = strstr(v, "/player");
        /* the player itself, not an object under it (a folder, an item) */
        cp(p->path, sizeof p->path, q && !strchr(q + 1, '/') ? v : "");
        p->msg_ok = 1;
        return;
    }
    if(!strncmp(l, "dict entry(", 11)){ p->expect_key = 1; return; }
    if(!strncmp(l, "string ", 7)){
        char v[BSK_TEXT]; quoted(l, v, sizeof v);
        if(p->first_string){                              /* the signal's interface */
            p->first_string = 0;
            p->msg_ok = !strcmp(v, "org.bluez.MediaPlayer1");
            return;
        }
        if(p->expect_key){ cp(p->key, sizeof p->key, v); p->expect_key = 0; }
        return;
    }
    if(!strncmp(l, "variant", 7)){
        p->expect_key = 0;
        if(!p->msg_ok || !p->path[0] || !p->key[0]) return;
        if(strcmp(s->path, p->path)){                    /* another player (a second phone, a new object): follow it */
            char keep[BSK_PATH]; cp(keep, sizeof keep, p->path);
            bsk_state fresh; memset(&fresh, 0, sizeof fresh);
            fresh.gen = s->gen + 1; fresh.pos_gen = s->pos_gen;
            *s = fresh; cp(s->path, sizeof s->path, keep);
        }
        const char *v = skip_ws(l + 7);
        if(!strncmp(v, "array [", 7)){                   /* Track: a new song, its fields follow */
            if(!strcmp(p->key, "Track")){
                s->title[0] = s->artist[0] = s->album[0] = 0; s->duration_ms = 0; s->have_track = 1; s->gen++;
            }
            return;
        }
        if(!strncmp(v, "string ", 7)){ char t[BSK_TEXT]; quoted(v, t, sizeof t); apply_str(s, p->key, t); return; }
        if(!strncmp(v, "uint32 ", 7) || !strncmp(v, "int32 ", 6) || !strncmp(v, "uint64 ", 7) || !strncmp(v, "int64 ", 6)){
            apply_num(s, p->key, strtol(strchr(v, ' ') + 1, NULL, 10));
            return;
        }
    }
}
int bsk_playing(const bsk_state *s){
    return !strcmp(s->status, "playing") || !strcmp(s->status, "forward-seek") || !strcmp(s->status, "reverse-seek");
}
long bsk_position_now(const bsk_state *s, long ms_since_report){
    long p = s->position_ms;
    if(bsk_playing(s) && ms_since_report > 0) p += ms_since_report;
    if(s->duration_ms > 0 && p > s->duration_ms) p = s->duration_ms;
    return p < 0 ? 0 : p;
}
