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
    else if(!strcmp(key, "Position")){ if(s->position_ms != v) s->gen++; s->position_ms = v; s->pos_gen++; }
}
/* what an object path is: a player (…/playerN), the A2DP stream (…/fdN, …/sepN/fdN), a device (…/dev_XX) */
static int path_kind(const char *v){
    const char *q = strstr(v, "/player");
    if(q) return strchr(q + 1, '/') ? BSK_K_NONE : BSK_K_PLAYER;   /* the player itself, not a folder or an item under it */
    q = strstr(v, "/fd");
    if(q && !strchr(q + 1, '/')) return BSK_K_TRANSPORT;
    q = strstr(v, "/dev_");
    if(q && !strchr(q + 1, '/')) return BSK_K_DEVICE;
    return BSK_K_NONE;
}
static const char *kind_iface(int k){
    return k == BSK_K_PLAYER ? "org.bluez.MediaPlayer1" : k == BSK_K_TRANSPORT ? "org.bluez.MediaTransport1" :
           k == BSK_K_DEVICE ? "org.bluez.Device1" : "";
}
/* the player went away (the phone dropped it, or addresses another one that has not reported yet) */
static void player_gone(bsk_state *s){
    s->path[0] = s->title[0] = s->artist[0] = s->album[0] = s->status[0] = s->name[0] = 0;
    s->duration_ms = s->position_ms = 0; s->have_track = 0; s->gen++;
}
static void device_str(bsk_state *s, const char *path, const char *key, const char *v){
    if(strcmp(key, "Alias") && strcmp(key, "Name")) return;
    int slot = -1;
    for(int i = 0; i < BSK_DEVS; i++) if(!strcmp(s->dev[i].path, path)){ slot = i; break; }
    if(slot < 0) for(int i = 0; i < BSK_DEVS; i++) if(!s->dev[i].path[0]){ slot = i; break; }
    if(slot < 0) slot = 0;
    if(strcmp(s->dev[slot].path, path)){ cp(s->dev[slot].path, sizeof s->dev[slot].path, path); s->dev[slot].alias[0] = 0; }
    if(!strcmp(key, "Name") && s->dev[slot].alias[0]) return;   /* the Alias (the user's name for it) wins */
    if(strcmp(s->dev[slot].alias, v)){ cp(s->dev[slot].alias, sizeof s->dev[slot].alias, v); s->gen++; }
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
                p->kind = path_kind(p->path);
                if(!p->kind) p->path[0] = 0;
                p->first_string = 1;
            } else if(strstr(l, "member=InterfacesAdded")){
                p->msg_ok = 1;                            /* like GetManagedObjects: an object path, then its properties */
            } else if(strstr(l, "member=InterfacesRemoved")){
                p->removed = 1;
            }
        } else if(!strncmp(l, "method return", 13)) {
            /* a GetAll reply carries no path: it is about the player we asked (s->path), if any; GetManagedObjects names
             * each object with an `object path` line */
            if(s->path[0]){ cp(p->path, sizeof p->path, s->path); p->kind = BSK_K_PLAYER; }
            p->msg_ok = 1;
        }
        return;
    }
    if(!p->in_msg) return;
    if(!strncmp(l, "object path ", 12)){
        char v[BSK_PATH]; quoted(l, v, sizeof v);
        int k = path_kind(v);
        if(p->removed){                                   /* InterfacesRemoved: the object (or one interface of it) went */
            if(k == BSK_K_PLAYER && !strcmp(v, s->path)) player_gone(s);
            else if(k == BSK_K_TRANSPORT && !strcmp(v, s->tp_path)){ s->transport[0] = 0; s->gen++; }
            p->in_msg = 0;
            return;
        }
        cp(p->path, sizeof p->path, k ? v : "");
        p->kind = k;
        p->msg_ok = 1;
        if(k == BSK_K_TRANSPORT) s->seen_tp = 1;
        else if(k == BSK_K_PLAYER) s->seen_player = 1;
        return;
    }
    if(!strncmp(l, "dict entry(", 11)){ p->expect_key = 1; return; }
    if(!strncmp(l, "string ", 7)){
        char v[BSK_TEXT]; quoted(l, v, sizeof v);
        if(p->first_string){                              /* the signal's interface: the path's own */
            p->first_string = 0;
            p->msg_ok = p->kind && !strcmp(v, kind_iface(p->kind));
            return;
        }
        if(p->expect_key){ cp(p->key, sizeof p->key, v); p->expect_key = 0; }
        return;
    }
    if(!strncmp(l, "variant", 7)){
        p->expect_key = 0;
        if(!p->msg_ok || !p->path[0] || !p->key[0]) return;
        const char *v = skip_ws(l + 7);
        if(p->kind == BSK_K_TRANSPORT){                   /* the stream: its State only */
            if(!strcmp(p->key, "State") && !strncmp(v, "string ", 7)){
                char t[24]; quoted(v, t, sizeof t);
                if(strcmp(s->transport, t) || strcmp(s->tp_path, p->path)){
                    cp(s->transport, sizeof s->transport, t); cp(s->tp_path, sizeof s->tp_path, p->path); s->gen++;
                }
            }
            return;
        }
        if(p->kind == BSK_K_DEVICE){
            if(!strncmp(v, "string ", 7)){ char t[BSK_TEXT]; quoted(v, t, sizeof t); device_str(s, p->path, p->key, t); }
            return;
        }
        if(p->kind != BSK_K_PLAYER) return;
        if(strcmp(s->path, p->path)){                    /* another player (a second phone, a new object): follow it */
            bsk_state keep = *s;                          /* the stream, the names and the view's memory stay */
            memset(s, 0, sizeof *s);
            s->gen = keep.gen + 1; s->pos_gen = keep.pos_gen; s->track_gen = keep.track_gen;
            memcpy(s->transport, keep.transport, sizeof s->transport); memcpy(s->tp_path, keep.tp_path, sizeof s->tp_path);
            memcpy(s->dev, keep.dev, sizeof s->dev); s->ev = keep.ev;
            cp(s->path, sizeof s->path, p->path);
        }
        if(!strncmp(v, "array [", 7)){                   /* Track: a new song, its fields follow */
            if(!strcmp(p->key, "Track")){
                s->title[0] = s->artist[0] = s->album[0] = 0; s->duration_ms = 0; s->have_track = 1; s->gen++; s->track_gen++;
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
int bsk_transport_active(const bsk_state *s){ return !strcmp(s->transport, "active"); }

void bsk_poll_begin(bsk_state *s){ s->seen_tp = 0; s->seen_player = 0; }
void bsk_poll_end(bsk_state *s, long now){
    if(s->transport[0] && !s->seen_tp){ s->transport[0] = 0; s->tp_path[0] = 0; s->gen++; }   /* the stream object went */
    if(s->path[0] && !s->seen_player) player_gone(s);
    s->poll_t = now ? now : 1;
}

/* a Position value seen at `now`: does the song move in step with the clock? */
static void pos_report(bsk_state *s, long p, long now){
    if(!s->ev.have_run){
        s->ev.have_run = 1; s->ev.run_p = s->ev.last_p = p; s->ev.run_t = s->ev.last_t = now; return;
    }
    long dp = p - s->ev.last_p, dt = now - s->ev.last_t;
    if(dp < -500 || dp > dt + 1500 ||                                  /* went back (a frozen value again) or jumped (a seek) */
       (now - s->ev.run_t) - (p - s->ev.run_p) > 1000){               /* the clock ran on, the position did not */
        s->ev.run_p = p; s->ev.run_t = now;
    }
    s->ev.last_p = p; s->ev.last_t = now;
    if(p - s->ev.run_p >= BSK_PROGRESS_MS) s->ev.progress_t = now;
}

int bsk_phone_audio(bsk_state *s, long now){
    int active = bsk_transport_active(s), playing = bsk_playing(s);
    int polled = s->poll_t && now - s->poll_t < BSK_POLL_FRESH_MS;
    char ident[sizeof s->ev.ident];
    snprintf(ident, sizeof ident, "%s\x1f%s", s->title, s->artist);
    int named = s->title[0] || s->artist[0];
    if(!s->ev.init){                                   /* the first look: what is there now is no "new" song */
        s->ev.init = 1; s->ev.was_active = active; s->ev.quiet_since = now; s->ev.pos_gen = s->pos_gen;
        if(named) cp(s->ev.ident, sizeof s->ev.ident, ident);
    }
    /* another song from the player (an empty one is a Track being refilled, or "Not Provided"): show it */
    if(named && strcmp(ident, s->ev.ident)){
        cp(s->ev.ident, sizeof s->ev.ident, ident);
        s->ev.quiet_since = now; s->ev.on = 0; s->ev.have_run = 0;
    }
    if(active && !s->ev.was_active){ s->ev.quiet_since = now; s->ev.on = 0; s->ev.have_run = 0; }   /* the stream (re)started */
    s->ev.was_active = active;
    if(s->pos_gen != s->ev.pos_gen){ s->ev.pos_gen = s->pos_gen; pos_report(s, s->position_ms, now); }
    if(s->ev.progress_t == now){ s->ev.quiet_since = now; s->ev.on = 0; }   /* the song moves: it is what plays */
    if(playing && !polled){ s->ev.quiet_since = now; s->ev.on = 0; }        /* nothing reads Position: believe the Status */
    if(!active){ s->ev.on = 0; s->ev.quiet_since = now; return 0; }
    if(!s->path[0]){ s->ev.on = 1; return 1; }         /* sound, but no player to show */
    if(s->ev.on) return 1;
    if(now - s->ev.quiet_since >= (playing ? BSK_FROZEN_MS : BSK_STALE_MS)) s->ev.on = 1;
    return s->ev.on;
}

const char *bsk_phone_name(const bsk_state *s){
    const char *ref = s->path[0] ? s->path : s->tp_path;
    for(int i = 0; i < BSK_DEVS; i++){
        size_t n = strlen(s->dev[i].path);
        if(n && s->dev[i].alias[0] && !strncmp(ref, s->dev[i].path, n) && ref[n] == '/') return s->dev[i].alias;
    }
    return "";
}
