/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Cadence on the Disc: the protocol's pure parts. See cadence_proto.h. */
#include "cadence_proto.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

/* ================================================================ JSON */
static const char *ws(const char *p, const char *e){ while(p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++; return p; }
/* end of the value starting at p (exclusive); NULL when malformed */
static const char *skip_value(const char *p, const char *e){
    p = ws(p, e);
    if(p >= e) return NULL;
    if(*p == '"'){
        for(p++; p < e; p++){
            if(*p == '\\'){ p++; continue; }
            if(*p == '"') return p + 1;
        }
        return NULL;
    }
    if(*p == '{' || *p == '['){
        int depth = 0;
        for(; p < e; p++){
            if(*p == '"'){
                for(p++; p < e && *p != '"'; p++) if(*p == '\\') p++;
                if(p >= e) return NULL;
                continue;
            }
            if(*p == '{' || *p == '[') depth++;
            else if(*p == '}' || *p == ']'){ if(--depth == 0) return p + 1; }
        }
        return NULL;
    }
    while(p < e && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') p++;
    return p;
}
int cad_json_find(const char *js, size_t n, const char *key, cad_span *val){
    if(!js) return 0;
    const char *p = js, *e = js + n;
    p = ws(p, e);
    if(p >= e || *p != '{') return 0;
    p++;
    size_t kl = strlen(key);
    for(;;){
        p = ws(p, e);
        if(p >= e || *p == '}') return 0;
        if(*p != '"') return 0;
        const char *ks = p + 1, *ke = skip_value(p, e);
        if(!ke) return 0;
        size_t klen = (size_t)(ke - 1 - ks);
        p = ws(ke, e);
        if(p >= e || *p != ':') return 0;
        p = ws(p + 1, e);
        const char *ve = skip_value(p, e);
        if(!ve) return 0;
        if(klen == kl && !memcmp(ks, key, kl)){
            if(val){ val->p = p; val->n = (size_t)(ve - p); }
            return 1;
        }
        p = ws(ve, e);
        if(p < e && *p == ',') p++;
    }
}
static int hexv(int c){ return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static size_t put_utf8(char *o, unsigned cp){
    if(cp < 0x80){ o[0] = (char)cp; return 1; }
    if(cp < 0x800){ o[0] = (char)(0xC0 | cp >> 6); o[1] = (char)(0x80 | (cp & 63)); return 2; }
    if(cp < 0x10000){ o[0] = (char)(0xE0 | cp >> 12); o[1] = (char)(0x80 | (cp >> 6 & 63)); o[2] = (char)(0x80 | (cp & 63)); return 3; }
    o[0] = (char)(0xF0 | cp >> 18); o[1] = (char)(0x80 | (cp >> 12 & 63)); o[2] = (char)(0x80 | (cp >> 6 & 63)); o[3] = (char)(0x80 | (cp & 63));
    return 4;
}
int cad_json_unescape(cad_span s, char *out, size_t cap){
    if(!out || !cap) return 0;
    out[0] = 0;
    if(s.n < 2 || s.p[0] != '"') return 0;
    const char *p = s.p + 1, *e = s.p + s.n - 1;
    size_t o = 0;
    while(p < e){
        char tmp[4]; size_t k;
        if(*p == '\\' && p + 1 < e){
            p++;
            switch(*p){
            case 'n': tmp[0] = '\n'; k = 1; p++; break;
            case 't': tmp[0] = '\t'; k = 1; p++; break;
            case 'r': tmp[0] = '\r'; k = 1; p++; break;
            case 'b': tmp[0] = '\b'; k = 1; p++; break;
            case 'f': tmp[0] = '\f'; k = 1; p++; break;
            case 'u': {
                if(p + 4 >= e){ k = 0; p = e; break; }
                int a = hexv(p[1]), b = hexv(p[2]), c = hexv(p[3]), d = hexv(p[4]);
                if(a < 0 || b < 0 || c < 0 || d < 0){ tmp[0] = '?'; k = 1; p++; break; }
                unsigned cp = (unsigned)(a << 12 | b << 8 | c << 4 | d);
                p += 5;
                if(cp >= 0xD800 && cp < 0xDC00 && p + 5 < e && p[0] == '\\' && p[1] == 'u'){
                    int a2 = hexv(p[2]), b2 = hexv(p[3]), c2 = hexv(p[4]), d2 = hexv(p[5]);
                    unsigned lo = (a2 < 0 || b2 < 0 || c2 < 0 || d2 < 0) ? 0 : (unsigned)(a2 << 12 | b2 << 8 | c2 << 4 | d2);
                    if(lo >= 0xDC00 && lo < 0xE000){ cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); p += 6; }
                    else cp = 0xFFFD;
                } else if(cp >= 0xD800 && cp < 0xE000) cp = 0xFFFD;
                if(cp == 0) cp = 0xFFFD;
                k = put_utf8(tmp, cp);
                break;
            }
            default: tmp[0] = *p; k = 1; p++; break;
            }
        } else { tmp[0] = *p++; k = 1; }
        if(o + k >= cap) break;
        memcpy(out + o, tmp, k); o += k;
    }
    /* never end inside a UTF-8 sequence */
    while(o > 0 && ((unsigned char)out[o - 1] & 0xC0) == 0x80){
        size_t s0 = o - 1;
        while(s0 > 0 && ((unsigned char)out[s0] & 0xC0) == 0x80) s0--;
        unsigned char lead = (unsigned char)out[s0];
        size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        if(o - s0 >= need) break;
        o = s0;
    }
    out[o] = 0;
    return 1;
}
int cad_json_str(const char *js, size_t n, const char *key, char *out, size_t cap){
    cad_span v;
    if(cap) out[0] = 0;
    if(!cad_json_find(js, n, key, &v) || v.n < 2 || v.p[0] != '"') return 0;
    return cad_json_unescape(v, out, cap);
}
int cad_json_is_null(cad_span v){ return v.n == 4 && !memcmp(v.p, "null", 4); }
static int span_num(cad_span v, double *d){
    char b[48];
    if(!v.n || v.n >= sizeof b) return 0;
    if(v.p[0] == '"' || v.p[0] == '{' || v.p[0] == '[' || v.p[0] == 'n') return 0;
    if(v.p[0] == 't'){ *d = 1; return 1; }
    if(v.p[0] == 'f'){ *d = 0; return 1; }
    memcpy(b, v.p, v.n); b[v.n] = 0;
    char *end; double x = strtod(b, &end);
    if(end == b) return 0;
    *d = x; return 1;
}
int64_t cad_json_int(const char *js, size_t n, const char *key, int64_t def){
    cad_span v; double d;
    if(!cad_json_find(js, n, key, &v)) return def;
    /* integers up to 2^63 without going through a double (timestamps and sizes) */
    if(v.n && (v.p[0] == '-' || (v.p[0] >= '0' && v.p[0] <= '9'))){
        char b[32];
        if(v.n < sizeof b){
            memcpy(b, v.p, v.n); b[v.n] = 0;
            if(!strpbrk(b, ".eE")){ char *end; long long x = strtoll(b, &end, 10); if(end != b) return (int64_t)x; }
        }
    }
    return span_num(v, &d) ? (int64_t)d : def;
}
double cad_json_num(const char *js, size_t n, const char *key, double def){
    cad_span v; double d;
    return cad_json_find(js, n, key, &v) && span_num(v, &d) ? d : def;
}
int cad_json_bool(const char *js, size_t n, const char *key, int def){
    cad_span v; double d;
    return cad_json_find(js, n, key, &v) && span_num(v, &d) ? d != 0 : def;
}
int cad_json_array(cad_span v, int (*cb)(void *, cad_span, int), void *ctx){
    const char *p = v.p, *e = v.p + v.n;
    p = ws(p, e);
    if(p >= e || *p != '[') return -1;
    p++;
    int i = 0;
    for(;;){
        p = ws(p, e);
        if(p >= e || *p == ']') return i;
        const char *ve = skip_value(p, e);
        if(!ve) return i;
        cad_span el = { p, (size_t)(ve - p) };
        int go = cb ? cb(ctx, el, i) : 1;
        i++;
        if(!go) return i;
        p = ws(ve, e);
        if(p < e && *p == ',') p++;
    }
}
int cad_json_quote(char *out, size_t cap, const char *s){
    static const char hx[] = "0123456789abcdef";
    size_t o = 0;
    if(cap < 3) return -1;
    out[o++] = '"';
    for(const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++){
        char t[8]; size_t k = 0;
        if(*p == '"' || *p == '\\'){ t[0] = '\\'; t[1] = (char)*p; k = 2; }
        else if(*p == '\n'){ t[0] = '\\'; t[1] = 'n'; k = 2; }
        else if(*p == '\r'){ t[0] = '\\'; t[1] = 'r'; k = 2; }
        else if(*p == '\t'){ t[0] = '\\'; t[1] = 't'; k = 2; }
        else if(*p < 0x20){ t[0] = '\\'; t[1] = 'u'; t[2] = '0'; t[3] = '0'; t[4] = hx[*p >> 4]; t[5] = hx[*p & 15]; k = 6; }
        else { t[0] = (char)*p; k = 1; }
        if(o + k + 2 > cap){ out[0] = 0; return -1; }
        memcpy(out + o, t, k); o += k;
    }
    out[o++] = '"'; out[o] = 0;
    return (int)o;
}

/* ================================================================ answers */
static void sub_obj(const char *js, size_t n, const char *key, const char **p, size_t *len){
    cad_span v;
    if(cad_json_find(js, n, key, &v) && v.n && v.p[0] == '{'){ *p = v.p; *len = v.n; }
    else { *p = "{}"; *len = 2; }
}
int cad_parse_hello(const char *js, size_t n, cad_hello *h){
    memset(h, 0, sizeof *h);
    cad_span v;
    if(!cad_json_find(js, n, "api", &v)) return 0;
    h->api = (int)cad_json_int(js, n, "api", 0);
    h->min_client = (int)cad_json_int(js, n, "minClient", 1);
    h->now = cad_json_int(js, n, "now", 0);
    h->rotate = cad_json_bool(js, n, "rotate", 0);
    h->discord_linked = cad_json_bool(js, n, "discordLinked", 0);
    cad_json_str(js, n, "libraryCursor", h->library_cursor, sizeof h->library_cursor);
    cad_json_str(js, n, "manifestEtag", h->manifest_etag, sizeof h->manifest_etag);
    const char *o; size_t ol;
    sub_obj(js, n, "server", &o, &ol);
    cad_json_str(o, ol, "name", h->server_name, sizeof h->server_name);
    cad_json_str(o, ol, "revision", h->revision, sizeof h->revision);
    sub_obj(js, n, "device", &o, &ol);
    h->device_id = (int)cad_json_int(o, ol, "id", 0);
    cad_json_str(o, ol, "name", h->device_name, sizeof h->device_name);
    cad_json_str(o, ol, "icon", h->device_icon, sizeof h->device_icon);
    sub_obj(js, n, "account", &o, &ol);
    cad_json_str(o, ol, "name", h->account_name, sizeof h->account_name);
    cad_json_str(o, ol, "hash", h->account_hash, sizeof h->account_hash);
    sub_obj(js, n, "limits", &o, &ol);
    h->plays_batch = (int)cad_json_int(o, ol, "playsBatch", 100);
    h->page_max = (int)cad_json_int(o, ol, "pageMax", 500);
    if(h->plays_batch < 1 || h->plays_batch > 100) h->plays_batch = 100;
    const char *st; size_t sl;
    sub_obj(js, n, "settings", &st, &sl);
    sub_obj(st, sl, "remote", &o, &ol);
    h->remote_enabled = cad_json_bool(o, ol, "enabled", 1);
    h->remote_volume_max = (int)cad_json_int(o, ol, "volumeMax", 90);
    h->remote_allow_play = cad_json_bool(o, ol, "allowPlay", 1);
    sub_obj(st, sl, "discord", &o, &ol);
    h->discord_show = cad_json_bool(o, ol, "show", 0);
    sub_obj(st, sl, "sync", &o, &ol);
    if(!cad_json_str(o, ol, "mode", h->sync_mode, sizeof h->sync_mode) || !h->sync_mode[0])
        snprintf(h->sync_mode, sizeof h->sync_mode, "%s", cad_json_bool(o, ol, "everything", 0) ? "everything" : "liked");
    h->sync_liked = cad_json_bool(o, ol, "liked", 1);
    h->sync_everything = !strcmp(h->sync_mode, "everything");
    h->sync_wifi_only = cad_json_bool(o, ol, "wifiOnly", 1);
    h->sync_charging_only = cad_json_bool(o, ol, "chargingOnly", 0);
    h->sync_cap_bytes = cad_json_int(o, ol, "capBytes", 0);
    h->sync_keep_free = cad_json_int(o, ol, "keepFreeBytes", 1000000000LL);
    if(!cad_json_str(o, ol, "folder", h->sync_folder, sizeof h->sync_folder) || !cad_folder_ok(h->sync_folder))
        snprintf(h->sync_folder, sizeof h->sync_folder, "Cadence");
    if(cad_json_find(o, ol, "playlists", &v)){ h->sync_playlists = cad_json_array(v, NULL, NULL); h->sync_playlists_v = v; }
    if(cad_json_find(o, ol, "picks", &v)){ h->sync_picks = cad_json_array(v, NULL, NULL); h->sync_picks_v = v; }
    if(h->sync_playlists < 0) h->sync_playlists = 0;
    if(h->sync_picks < 0) h->sync_picks = 0;
    if(h->remote_volume_max <= 0 || h->remote_volume_max > 120) h->remote_volume_max = 120;
    return 1;
}
int cad_parse_link_start(const char *js, size_t n, cad_link_start *s){
    memset(s, 0, sizeof *s);
    if(!cad_json_str(js, n, "deviceCode", s->device_code, sizeof s->device_code) ||
       !cad_json_str(js, n, "userCode", s->user_code, sizeof s->user_code)) return 0;
    cad_json_str(js, n, "verifyUrl", s->verify_url, sizeof s->verify_url);
    s->expires_in = (int)cad_json_int(js, n, "expiresIn", 600);
    s->interval = (int)cad_json_int(js, n, "interval", 5);
    if(s->interval < 2) s->interval = 2;
    if(s->interval > 60) s->interval = 60;
    s->now = cad_json_int(js, n, "now", 0);
    return s->device_code[0] && s->user_code[0];
}
int cad_parse_link_ok(const char *js, size_t n, cad_link_ok *o){
    memset(o, 0, sizeof *o);
    if(!cad_json_str(js, n, "token", o->token, sizeof o->token) || !o->token[0]) return 0;
    const char *p; size_t pl;
    sub_obj(js, n, "device", &p, &pl);
    o->device_id = (int)cad_json_int(p, pl, "id", 0);
    cad_json_str(p, pl, "name", o->device_name, sizeof o->device_name);
    sub_obj(js, n, "account", &p, &pl);
    cad_json_str(p, pl, "name", o->account_name, sizeof o->account_name);
    cad_json_str(p, pl, "hash", o->account_hash, sizeof o->account_hash);
    o->now = cad_json_int(js, n, "now", 0);
    /* only printable token bytes: it goes into a header */
    for(const char *c = o->token; *c; c++) if((unsigned char)*c <= 32 || (unsigned char)*c >= 127) return 0;
    return 1;
}
void cad_parse_error(const char *js, size_t n, char *code, size_t ccap, char *detail, size_t dcap){
    if(ccap) code[0] = 0;
    if(dcap) detail[0] = 0;
    if(!js || !n) return;
    if(ccap) cad_json_str(js, n, "code", code, ccap);
    if(dcap) cad_json_str(js, n, "detail", detail, dcap);
}

/* ================================================================ records */
static cad_rec_type rec_type(const char *t){
    static const struct { const char *n; cad_rec_type t; } T[] = {
        {"song", CR_SONG}, {"album", CR_ALBUM}, {"artist", CR_ARTIST}, {"playlist", CR_PLAYLIST}, {"likes", CR_LIKES},
        {"del", CR_DEL}, {"page", CR_PAGE}, {"head", CR_HEAD}, {"file", CR_FILE}, {"cover", CR_COVER}, {"skip", CR_SKIP},
        {"keep", CR_KEEP}, {"end", CR_END}, {"item", CR_ITEM},
    };
    for(unsigned i = 0; i < sizeof T / sizeof T[0]; i++) if(!strcmp(t, T[i].n)) return T[i].t;
    return CR_UNKNOWN;
}
int cad_parse_record(const char *line, size_t n, cad_rec *r){
    memset(r, 0, sizeof *r);
    char t[16];
    if(!cad_json_str(line, n, "t", t, sizeof t)) return 0;
    r->t = rec_type(t);
    r->seq = cad_json_int(line, n, "seq", 0);
    cad_json_str(line, n, "key", r->key, sizeof r->key);
    cad_json_str(line, n, "title", r->title, sizeof r->title);
    cad_json_str(line, n, "artist", r->artist, sizeof r->artist);
    cad_json_str(line, n, "album", r->album, sizeof r->album);
    cad_json_str(line, n, "albumArtist", r->album_artist, sizeof r->album_artist);
    cad_json_str(line, n, "name", r->name, sizeof r->name);
    cad_json_str(line, n, "albumKey", r->album_key, sizeof r->album_key);
    cad_json_str(line, n, "artistKey", r->artist_key, sizeof r->artist_key);
    cad_json_str(line, n, "genre", r->genre, sizeof r->genre);
    cad_json_str(line, n, "fmt", r->fmt, sizeof r->fmt);
    cad_json_str(line, n, "art", r->art, sizeof r->art);
    cad_json_str(line, n, "kind", r->kind, sizeof r->kind);
    cad_json_str(line, n, "mode", r->mode, sizeof r->mode);
    cad_json_str(line, n, "rev", r->rev, sizeof r->rev);
    cad_json_str(line, n, "reason", r->reason, sizeof r->reason);
    cad_json_str(line, n, "cursor", r->cursor, sizeof r->cursor);
    cad_json_str(line, n, "etag", r->etag, sizeof r->etag);
    cad_json_str(line, n, "folder", r->folder, sizeof r->folder);
    cad_json_str(line, n, "sha256", r->sha256, sizeof r->sha256);
    cad_json_str(line, n, "path", r->path, sizeof r->path);
    cad_json_str(line, n, "cover", r->cover, sizeof r->cover);
    r->track = (int)cad_json_int(line, n, "track", 0);
    r->disc = (int)cad_json_int(line, n, "disc", 0);
    r->year = (int)cad_json_int(line, n, "year", 0);
    r->liked = cad_json_bool(line, n, "liked", 0);
    r->plays = (int)cad_json_int(line, n, "plays", 0);
    r->count = (int)cad_json_int(line, n, "count", 0);
    r->more = cad_json_bool(line, n, "more", 0);
    r->keep = cad_json_bool(line, n, "keep", 0);
    r->size_exact = cad_json_bool(line, n, "sizeExact", 0);
    r->dur = cad_json_num(line, n, "dur", 0);
    r->size = cad_json_int(line, n, "size", 0);
    r->added = cad_json_int(line, n, "added", 0);
    r->liked_at = cad_json_int(line, n, "likedAt", 0);
    r->updated = cad_json_int(line, n, "updated", 0);
    r->now = cad_json_int(line, n, "now", 0);
    r->total = cad_json_int(line, n, "total", 0);
    r->cap_bytes = cad_json_int(line, n, "capBytes", 0);
    r->bytes = cad_json_int(line, n, "bytes", 0);
    cad_span v;
    if(cad_json_find(line, n, "songs", &v) && v.n && v.p[0] == '[') r->songs = v;
    if(r->dur < 0 || r->dur > 86400 * 2) r->dur = 0;
    if(r->size < 0) r->size = 0;
    return 1;
}
int cad_lines_init(cad_lines *l, size_t max, int (*line)(void *, char *, size_t, int), void *ctx){
    memset(l, 0, sizeof *l);
    l->max = max; l->line = line; l->ctx = ctx;
    l->cap = max < 8192 ? max + 1 : 8192;
    l->buf = malloc(l->cap);
    return l->buf ? 0 : -1;
}
static int lines_emit(cad_lines *l){
    int r;
    if(l->overflow) r = l->line(l->ctx, l->buf, 0, 1);
    else {
        size_t n = l->len;
        if(n && l->buf[n - 1] == '\r') n--;
        l->buf[n] = 0;
        r = n ? l->line(l->ctx, l->buf, n, 0) : 0;
    }
    l->len = 0; l->overflow = 0;
    return r;
}
int cad_lines_feed(cad_lines *l, const char *p, size_t n){
    for(size_t i = 0; i < n; ){
        const char *nl = memchr(p + i, '\n', n - i);
        size_t take = nl ? (size_t)(nl - (p + i)) : n - i;
        if(!l->overflow){
            if(l->len + take > l->max) { l->overflow = 1; l->len = 0; }
            else {
                if(l->len + take + 1 > l->cap){
                    size_t nc = l->cap;
                    while(nc < l->len + take + 1) nc *= 2;
                    if(nc > l->max + 1) nc = l->max + 1;
                    char *b = realloc(l->buf, nc);
                    if(!b) return -1;
                    l->buf = b; l->cap = nc;
                }
                memcpy(l->buf + l->len, p + i, take); l->len += take;
            }
        }
        i += take;
        if(nl){ i++; if(lines_emit(l) < 0) return -1; }
    }
    return 0;
}
int cad_lines_end(cad_lines *l){ return (l->len || l->overflow) ? lines_emit(l) : 0; }
void cad_lines_free(cad_lines *l){ free(l->buf); memset(l, 0, sizeof *l); }

/* ================================================================ SSE */
int cad_sse_init(cad_sse *s, size_t data_cap, int (*dispatch)(void *, const char *, const char *, size_t), void *ctx){
    memset(s, 0, sizeof *s);
    s->dcap = data_cap; s->dispatch = dispatch; s->ctx = ctx;
    s->data = malloc(data_cap + 1);
    return s->data ? 0 : -1;
}
void cad_sse_free(cad_sse *s){ free(s->data); s->data = NULL; }
static void sse_data_add(cad_sse *s, const char *p, size_t n, int newline){
    if(s->dlen == (size_t)-1) return;   /* already over: dropped at dispatch */
    if(s->dlen + n + 1 > s->dcap){ s->dlen = (size_t)-1; return; }
    if(newline && s->dlen) s->data[s->dlen++] = '\n';
    memcpy(s->data + s->dlen, p, n); s->dlen += n;
}
static int sse_line(cad_sse *s, const char *l, size_t n){
    if(n == 0){                                       /* dispatch */
        int r = 0;
        if(s->dlen && s->dlen != (size_t)-1){
            s->data[s->dlen] = 0;
            r = s->dispatch(s->ctx, s->event[0] ? s->event : "message", s->data, s->dlen);
        }
        s->dlen = 0; s->event[0] = 0;
        return r;
    }
    if(l[0] == ':') return 0;                        /* comment (ping) */
    const char *c = memchr(l, ':', n);
    size_t fl = c ? (size_t)(c - l) : n;
    const char *v = c ? c + 1 : l + n;
    if(v < l + n && *v == ' ') v++;
    size_t vl = (size_t)(l + n - v);
    if(fl == 5 && !memcmp(l, "event", 5)){ size_t k = vl < sizeof s->event - 1 ? vl : sizeof s->event - 1; memcpy(s->event, v, k); s->event[k] = 0; }
    else if(fl == 4 && !memcmp(l, "data", 4)) sse_data_add(s, v, vl, 1);
    return 0;
}
int cad_sse_feed(cad_sse *s, const char *p, size_t n){
    for(size_t i = 0; i < n; i++){
        char ch = p[i];
        if(ch == '\r') continue;
        if(ch == '\n'){
            int r;
            if(s->lskip){ s->lskip = 0; r = 0; }   /* the tail of a long data line was streamed already */
            else r = sse_line(s, s->line, s->llen);
            s->llen = 0;
            if(r < 0) return r;
            continue;
        }
        if(s->lskip){ sse_data_add(s, &ch, 1, 0); continue; }
        if(s->llen < sizeof s->line - 1){ s->line[s->llen++] = ch; continue; }
        /* a field longer than line[]: only data may be that long; stream the rest into data */
        if(s->llen >= 5 && !memcmp(s->line, "data:", 5)){
            const char *v = s->line + 5; size_t vl = s->llen - 5;
            if(vl && *v == ' '){ v++; vl--; }
            sse_data_add(s, v, vl, 1);
            sse_data_add(s, &ch, 1, 0);
            s->lskip = 1;
        } else s->lskip = 1;                         /* an over-long other field: dropped */
        s->llen = 0;
    }
    return 0;
}

/* ================================================================ commands */
static cad_cmd_kind cmd_kind(const char *k){
    static const struct { const char *n; cad_cmd_kind k; } K[] = {
        {"pause", CC_PAUSE}, {"resume", CC_RESUME}, {"toggle", CC_TOGGLE}, {"next", CC_NEXT}, {"prev", CC_PREV},
        {"seek", CC_SEEK}, {"volume", CC_VOLUME}, {"play", CC_PLAY}, {"playSong", CC_PLAYSONG}, {"playList", CC_PLAYLIST},
        {"queue", CC_QUEUE}, {"mode", CC_MODE},
    };
    for(unsigned i = 0; i < sizeof K / sizeof K[0]; i++) if(!strcmp(k, K[i].n)) return K[i].k;
    return CC_NONE;
}
int cad_item_key(const char *js, size_t n, char *key, size_t cap){
    char id[CAD_KEY_MAX], src[32];
    key[0] = 0;
    if(!cad_json_str(js, n, "id", id, sizeof id) || !cad_json_str(js, n, "source", src, sizeof src)) return 0;
    if(!id[0] || !src[0] || !strcmp(src, "device") || !strcmp(src, "local") || !strcmp(src, "together")) return 0;
    if(cad_json_find(js, n, "together", NULL)) return 0;
    return snprintf(key, cap, "%s:%s", src, id) < (int)cap;
}
typedef struct { cad_cmd *c; int start; } q_ctx;
static int q_item(void *ctx, cad_span el, int i){
    (void)i;
    cad_cmd *c = ((q_ctx *)ctx)->c;
    if(c->nkeys >= CAD_QUEUE_MAX || !c->keys) return 0;
    if(el.n && el.p[0] == '"'){ cad_json_unescape(el, c->keys[c->nkeys], CAD_KEY_MAX); if(c->keys[c->nkeys][0] && strchr(c->keys[c->nkeys], ':')) c->nkeys++; }
    else if(el.n && el.p[0] == '{' && cad_item_key(el.p, el.n, c->keys[c->nkeys], CAD_KEY_MAX)) c->nkeys++;
    else if(el.n && el.p[0] == '{' && i < ((q_ctx *)ctx)->start) c->index--;   /* a skipped song before the start moves the start */
    return 1;
}
int cad_parse_command(const char *js, size_t n, cad_cmd *c){
    char (*keys)[CAD_KEY_MAX] = c->keys;
    memset(c, 0, sizeof *c);
    c->keys = keys;
    char k[24];
    if(!cad_json_str(js, n, "kind", k, sizeof k)) return 0;
    c->kind = cmd_kind(k);
    cad_json_str(js, n, "id", c->id, sizeof c->id);
    c->position = cad_json_num(js, n, "position", 0);
    cad_span v;
    c->has_level = cad_json_find(js, n, "level", &v);
    c->level = (int)cad_json_int(js, n, "level", 0);
    c->step = (int)cad_json_int(js, n, "step", 0);
    c->index = (int)cad_json_int(js, n, "index", 0);
    c->shuffle = cad_json_bool(js, n, "shuffle", 0);
    c->mode = (int)cad_json_int(js, n, "mode", 0);
    c->playing = 1;
    switch(c->kind){
    case CC_PLAY: {
        const char *st = "{}"; size_t sl = 2;
        if(cad_json_find(js, n, "state", &v) && v.n && v.p[0] == '{'){ st = v.p; sl = v.n; }
        c->index = (int)cad_json_int(st, sl, "index", 0);
        c->position = cad_json_num(st, sl, "position", 0);
        c->playing = cad_json_bool(st, sl, "playing", 1);
        q_ctx q = { c, c->index };
        if(cad_json_find(st, sl, "queue", &v)) cad_json_array(v, q_item, &q);
        if(c->index < 0) c->index = 0;
        if(c->index >= c->nkeys) c->index = c->nkeys ? c->nkeys - 1 : 0;
        break;
    }
    case CC_PLAYSONG:
        if(c->keys && cad_json_str(js, n, "key", c->keys[0], CAD_KEY_MAX) && strchr(c->keys[0], ':')) c->nkeys = 1;
        break;
    case CC_PLAYLIST:
        cad_json_str(js, n, "list", c->list, sizeof c->list);
        break;
    case CC_QUEUE: {
        char m[8] = "";
        cad_json_str(js, n, "mode", m, sizeof m);
        c->queue_end = strcmp(m, "next") != 0;
        q_ctx q = { c, 0 };
        if(cad_json_find(js, n, "keys", &v)) cad_json_array(v, q_item, &q);
        break;
    }
    default: break;
    }
    if(c->position < 0) c->position = 0;
    return c->kind != CC_NONE;
}

/* ================================================================ HTTP */
int cad_url_parse(const char *in, cad_url *u){
    memset(u, 0, sizeof *u);
    if(!in) return 0;
    while(*in == ' ' || *in == '\t') in++;
    const char *p = in;
    u->https = 1;
    if(!strncasecmp(p, "https://", 8)) p += 8;
    else if(!strncasecmp(p, "http://", 7)){ p += 7; u->https = 0; }
    else if(strstr(p, "://")) return 0;
    const char *hs = p, *he;
    if(*p == '['){ he = strchr(p, ']'); if(!he) return 0; hs = p + 1; p = he + 1; }
    else { while(*p && *p != ':' && *p != '/' && *p != '?' && *p != '#' && *p != ' ') p++; he = p; }
    size_t hl = (size_t)(he - hs);
    if(!hl || hl >= sizeof u->host) return 0;
    memcpy(u->host, hs, hl); u->host[hl] = 0;
    for(char *c = u->host; *c; c++){
        unsigned char ch = (unsigned char)*c;
        if(!(isalnum(ch) || ch == '.' || ch == '-' || ch == '_' || ch == ':')) return 0;
        *c = (char)tolower(ch);
    }
    u->port = u->https ? 443 : 80;
    if(*p == ':'){
        char *end; long port = strtol(p + 1, &end, 10);
        if(end == p + 1 || port < 1 || port > 65535) return 0;
        u->port = (int)port; p = end;
    }
    if(*p == '/'){
        const char *ps = p;
        while(*p && *p != '?' && *p != '#' && *p != ' ') p++;
        size_t pl = (size_t)(p - ps);
        while(pl && ps[pl - 1] == '/') pl--;
        if(pl >= sizeof u->prefix) return 0;
        memcpy(u->prefix, ps, pl); u->prefix[pl] = 0;
        for(char *c = u->prefix; *c; c++) if((unsigned char)*c <= 32 || *c == '"' || *c == '\\') return 0;
    }
    while(*p == ' ' || *p == '\t') p++;
    if(*p && *p != '?' && *p != '#') return 0;
    return 1;
}
int cad_url_format(const cad_url *u, char *out, size_t cap){
    int def = u->port == (u->https ? 443 : 80);
    int ipv6 = strchr(u->host, ':') != NULL;
    char port[12] = "";
    if(!def) snprintf(port, sizeof port, ":%d", u->port);
    int w = snprintf(out, cap, "%s://%s%s%s%s%s", u->https ? "https" : "http", ipv6 ? "[" : "", u->host, ipv6 ? "]" : "", port, u->prefix);
    return w > 0 && (size_t)w < cap;
}
int cad_host_is_private(const char *h){
    if(!strcmp(h, "localhost") || !strcmp(h, "::1")) return 1;
    unsigned a, b, c, d; char tail;
    if(sscanf(h, "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4 || a > 255 || b > 255 || c > 255 || d > 255) {
        size_t l = strlen(h);
        return l > 6 && !strcasecmp(h + l - 6, ".local");
    }
    return a == 10 || a == 127 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168) || (a == 169 && b == 254);
}
int cad_urlenc(const char *s, char *out, size_t cap){
    static const char hx[] = "0123456789ABCDEF";
    size_t o = 0;
    for(const unsigned char *p = (const unsigned char *)s; *p; p++){
        if(isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~'){ if(o + 1 >= cap) return -1; out[o++] = (char)*p; }
        else { if(o + 3 >= cap) return -1; out[o++] = '%'; out[o++] = hx[*p >> 4]; out[o++] = hx[*p & 15]; }
    }
    if(o >= cap) return -1;
    out[o] = 0;
    return (int)o;
}
static void hdr_copy(char *dst, size_t cap, const char *v, size_t n){
    while(n && (*v == ' ' || *v == '\t')){ v++; n--; }
    while(n && (v[n - 1] == ' ' || v[n - 1] == '\t')) n--;
    if(n >= cap) n = cap - 1;
    memcpy(dst, v, n); dst[n] = 0;
}
int cad_http_parse_head(const char *head, size_t n, cad_resp *r){
    memset(r, 0, sizeof *r);
    r->content_length = -1; r->range_total = -1;
    if(n < 12 || strncmp(head, "HTTP/1.", 7)) return 0;
    r->keep_alive = head[7] == '1';
    r->status = atoi(head + 9);
    if(r->status < 100 || r->status > 999) return 0;
    const char *p = memchr(head, '\n', n), *e = head + n;
    while(p && p < e){
        p++;
        const char *le = memchr(p, '\n', (size_t)(e - p));
        if(!le) break;
        size_t ll = (size_t)(le - p);
        if(ll && p[ll - 1] == '\r') ll--;
        if(!ll) break;
        const char *c = memchr(p, ':', ll);
        if(c){
            size_t nl = (size_t)(c - p), vl = ll - nl - 1;
            const char *v = c + 1;
            char val[256]; hdr_copy(val, sizeof val, v, vl);
#define IS(name) (nl == sizeof(name) - 1 && !strncasecmp(p, name, nl))
            if(IS("content-length")){ r->content_length = strtoll(val, NULL, 10); r->has_length = r->content_length >= 0; }
            else if(IS("transfer-encoding")) r->chunked = strcasestr(val, "chunked") != NULL;
            else if(IS("connection")){ if(strcasestr(val, "close")) r->keep_alive = 0; else if(strcasestr(val, "keep-alive")) r->keep_alive = 1; }
            else if(IS("etag")) hdr_copy(r->etag, sizeof r->etag, val, strlen(val));
            else if(IS("content-type")) hdr_copy(r->content_type, sizeof r->content_type, val, strlen(val));
            else if(IS("repr-digest")) hdr_copy(r->repr_digest, sizeof r->repr_digest, val, strlen(val));
            else if(IS("date")) hdr_copy(r->date, sizeof r->date, val, strlen(val));
            else if(IS("x-cadence-rev")) hdr_copy(r->x_rev, sizeof r->x_rev, val, strlen(val));
            else if(IS("retry-after")){ if(val[0] >= '0' && val[0] <= '9') r->retry_after = atoi(val); else hdr_copy(r->retry_date, sizeof r->retry_date, val, strlen(val)); }
            else if(IS("content-range")){
                long long a = -1, b = -1, t = -1;
                if(sscanf(val, "bytes %lld-%lld/%lld", &a, &b, &t) >= 2){ r->range_start = a; r->range_total = t; }
                else if(sscanf(val, "bytes */%lld", &t) == 1) r->range_total = t;
            }
#undef IS
        }
        p = le;
    }
    /* Retry-After as a date: the seconds from the answer's own Date (the Disc's clock may be wrong), at least 1 */
    if(!r->retry_after && r->retry_date[0]){
        int64_t a = cad_http_date_ms(r->retry_date), b = cad_http_date_ms(r->date);
        if(a > 0 && b > 0) r->retry_after = a > b ? (int)((a - b + 999) / 1000) : 1;
    }
    return 1;
}
int64_t cad_http_date_ms(const char *d){
    static const char *const M[] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    char wd[4], mon[4]; int day, year, hh, mm, ss;
    if(!d || sscanf(d, "%3s, %d %3s %d %d:%d:%d GMT", wd, &day, mon, &year, &hh, &mm, &ss) != 7) return -1;
    int m = -1;
    for(int i = 0; i < 12; i++) if(!strcmp(mon, M[i])) m = i;
    if(m < 0 || day < 1 || day > 31 || year < 1970 || hh > 23 || mm > 59 || ss > 60) return -1;
    /* days from civil (Howard Hinnant) */
    int y = year - (m < 2), mo = m + 1;
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (unsigned)((153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + day - 1);
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = (int64_t)era * 146097 + (int64_t)doe - 719468;
    return ((days * 86400) + hh * 3600 + mm * 60 + ss) * 1000;
}
enum { CK_SIZE, CK_EXT, CK_DATA, CK_DATA_CR, CK_DATA_LF, CK_TRAILER, CK_TRAILER_LF, CK_DONE };
int cad_chunked_feed(cad_chunked *c, const char *p, size_t n, int (*out)(void *, const char *, size_t), void *ctx){
    size_t i = 0;
    while(i < n && !c->done){
        char ch = p[i];
        switch(c->state){
        case CK_SIZE:
            if(hexv(ch) >= 0){ if(c->hl >= 15) return -1; c->hex[c->hl++] = ch; i++; }
            else if(ch == ';' || ch == ' ' || ch == '\t'){ c->state = CK_EXT; i++; }
            else if(ch == '\r'){ i++; }
            else if(ch == '\n'){
                if(!c->hl) return -1;
                c->hex[c->hl] = 0; c->left = strtoull(c->hex, NULL, 16); c->hl = 0; i++;
                c->state = c->left ? CK_DATA : CK_TRAILER;
            } else return -1;
            break;
        case CK_EXT:
            if(ch == '\n'){ c->hex[c->hl] = 0; c->left = strtoull(c->hex, NULL, 16); c->hl = 0; c->state = c->left ? CK_DATA : CK_TRAILER; }
            i++;
            break;
        case CK_DATA: {
            size_t k = n - i; if(k > c->left) k = (size_t)c->left;
            if(out && out(ctx, p + i, k) < 0) return -1;
            i += k; c->left -= k;
            if(!c->left) c->state = CK_DATA_CR;
            break;
        }
        case CK_DATA_CR: if(ch == '\r'){ c->state = CK_DATA_LF; i++; } else if(ch == '\n'){ c->state = CK_SIZE; i++; } else return -1; break;
        case CK_DATA_LF: if(ch != '\n') return -1; c->state = CK_SIZE; i++; break;
        case CK_TRAILER:   /* trailer lines end with an empty line */
            if(ch == '\r'){ i++; }
            else if(ch == '\n'){ c->done = 1; c->state = CK_DONE; i++; }
            else { c->state = CK_TRAILER_LF; i++; }
            break;
        case CK_TRAILER_LF: if(ch == '\n') c->state = CK_TRAILER; i++; break;
        default: c->done = 1; break;
        }
    }
    return 0;
}
int cad_base64_decode(const char *in, size_t n, unsigned char *out, size_t cap){
    unsigned v = 0; int bits = 0; size_t o = 0;
    for(size_t i = 0; i < n; i++){
        char c = in[i]; int d;
        if(c >= 'A' && c <= 'Z') d = c - 'A';
        else if(c >= 'a' && c <= 'z') d = c - 'a' + 26;
        else if(c >= '0' && c <= '9') d = c - '0' + 52;
        else if(c == '+' || c == '-') d = 62;
        else if(c == '/' || c == '_') d = 63;
        else if(c == '=') break;
        else if(c == ' ' || c == '\n' || c == '\r') continue;
        else return -1;
        v = (v << 6) | (unsigned)d; bits += 6;
        if(bits >= 8){ bits -= 8; if(o >= cap) return -1; out[o++] = (unsigned char)(v >> bits); }
    }
    return (int)o;
}
int cad_repr_digest_sha256(const char *h, unsigned char out[32]){
    const char *p = h ? strcasestr(h, "sha-256=:") : NULL;
    if(!p) return 0;
    p += 9;
    const char *e = strchr(p, ':');
    if(!e) return 0;
    return cad_base64_decode(p, (size_t)(e - p), out, 32) == 32;
}
void cad_hex(const unsigned char *in, size_t n, char *out){
    static const char hx[] = "0123456789abcdef";
    for(size_t i = 0; i < n; i++){ out[2 * i] = hx[in[i] >> 4]; out[2 * i + 1] = hx[in[i] & 15]; }
    out[2 * n] = 0;
}

/* ================================================================ paths */
int cad_path_ok(const char *rel){ return cad_path_in(rel, "Cadence"); }
static int parts(const char *p){ int k = 1; for(; *p; p++) k += *p == '/'; return k; }
int cad_folder_ok(const char *f){ return f && f[0] && strlen(f) <= 80 && parts(f) <= 3 && cad_path_safe(f); }
int cad_path_in(const char *rel, const char *folder){
    size_t fl = folder ? strlen(folder) : 0;
    if(!rel || !cad_folder_ok(folder) || strncasecmp(rel, folder, fl) || rel[fl] != '/') return 0;
    return cad_path_safe(rel) && parts(rel) > parts(folder);
}
int cad_path_safe(const char *rel){
    if(!rel || !rel[0]) return 0;
    size_t total = strlen(rel);
    if(total > 240) return 0;
    const char *c = rel;
    while(*c){
        const char *e = strchr(c, '/');
        size_t l = e ? (size_t)(e - c) : strlen(c);
        if(l == 0 || l > 80 || c[0] == '.' || c[l - 1] == ' ' || c[l - 1] == '.') return 0;
        for(size_t i = 0; i < l; i++){
            unsigned char ch = (unsigned char)c[i];
            if(ch < 0x20 || ch == 0x7F || strchr("<>:\"\\|?*", ch)) return 0;
        }
        if(!e) break;
        c = e + 1;
        if(!*c) return 0;   /* a trailing slash */
    }
    return 1;
}

/* ================================================================ the index */
void cad_index_free(cad_index *ix){ free(ix->e); memset(ix, 0, sizeof *ix); }
int cad_index_put(cad_index *ix, const cad_idx_ent *e){
    int i = cad_index_find_key(ix, e->key);
    if(i >= 0){ ix->e[i] = *e; return 0; }
    if(ix->n == ix->cap){
        int nc = ix->cap ? ix->cap * 2 : 64;
        cad_idx_ent *m = realloc(ix->e, (size_t)nc * sizeof *m);
        if(!m) return -1;
        ix->e = m; ix->cap = nc;
    }
    ix->e[ix->n++] = *e;
    return 0;
}
void cad_index_del(cad_index *ix, int i){
    if(i < 0 || i >= ix->n) return;
    memmove(ix->e + i, ix->e + i + 1, (size_t)(ix->n - i - 1) * sizeof *ix->e);
    ix->n--;
}
int cad_index_find_key(const cad_index *ix, const char *key){
    for(int i = 0; i < ix->n; i++) if(!strcmp(ix->e[i].key, key)) return i;
    return -1;
}
int cad_index_find_path(const cad_index *ix, const char *path){
    for(int i = 0; i < ix->n; i++) if(!strcmp(ix->e[i].path, path)) return i;
    return -1;
}
static int tsv_field(char **p, char *out, size_t cap){
    char *s = *p;
    if(!s) return 0;
    char *t = strchr(s, '\t');
    if(t) *t = 0;
    snprintf(out, cap, "%s", s);
    *p = t ? t + 1 : NULL;
    return 1;
}
int cad_index_load(cad_index *ix, const char *file){
    memset(ix, 0, sizeof *ix);
    FILE *f = fopen(file, "r");
    if(!f) return errno == ENOENT ? 0 : -1;
    char line[1200];
    while(fgets(line, sizeof line, f)){
        size_t l = strlen(line);
        if(!l || line[l - 1] != '\n') continue;      /* torn or over-long line */
        line[--l] = 0;
        if(l && line[l - 1] == '\r') line[--l] = 0;
        if(line[0] == '#'){
            char *s = strstr(line, "server="), *a = strstr(line, "account=");
            if(s){ s += 7; size_t k = strcspn(s, "\t"); if(k >= sizeof ix->server) k = sizeof ix->server - 1; memcpy(ix->server, s, k); ix->server[k] = 0; }
            if(a){ a += 8; size_t k = strcspn(a, "\t"); if(k >= sizeof ix->account) k = sizeof ix->account - 1; memcpy(ix->account, a, k); ix->account[k] = 0; }
            continue;
        }
        cad_idx_ent e; memset(&e, 0, sizeof e);
        char *p = line, sz[24] = "", wr[24] = "";
        if(!tsv_field(&p, e.key, sizeof e.key) || !tsv_field(&p, e.rev, sizeof e.rev) || !tsv_field(&p, e.path, sizeof e.path)) continue;
        tsv_field(&p, sz, sizeof sz); tsv_field(&p, wr, sizeof wr);
        e.size = strtoll(sz, NULL, 10); e.written = strtoll(wr, NULL, 10);
        if(!e.key[0] || !cad_path_safe(e.path)) continue;
        if(cad_index_put(ix, &e) < 0){ fclose(f); return -1; }
    }
    fclose(f);
    return 1;
}
static int fsync_dir_of(const char *file){
    char d[CAD_PATH_MAX + 64]; snprintf(d, sizeof d, "%s", file);
    char *s = strrchr(d, '/');
    if(!s) return 0;
    *s = 0;
    int fd = open(d[0] ? d : "/", O_RDONLY | O_DIRECTORY);
    if(fd < 0) return -1;
    int r = fsync(fd); close(fd);
    return r;
}
static int write_all(int fd, const char *p, size_t n){
    while(n){ ssize_t w = write(fd, p, n); if(w < 0){ if(errno == EINTR) continue; return -1; } p += w; n -= (size_t)w; }
    return 0;
}
int cad_index_save(const cad_index *ix, const char *file){
    char tmp[CAD_PATH_MAX + 80]; snprintf(tmp, sizeof tmp, "%s.tmp", file);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if(fd < 0) return -1;
    char line[1300];
    int ok = 1;
    int n = snprintf(line, sizeof line, "# cadence-index 1\tserver=%s\taccount=%s\n", ix->server, ix->account);
    if(write_all(fd, line, (size_t)n)) ok = 0;
    for(int i = 0; ok && i < ix->n; i++){
        const cad_idx_ent *e = &ix->e[i];
        n = snprintf(line, sizeof line, "%s\t%s\t%s\t%lld\t%lld\n", e->key, e->rev, e->path, (long long)e->size, (long long)e->written);
        if(n < 0 || (size_t)n >= sizeof line || write_all(fd, line, (size_t)n)) ok = 0;
    }
    if(ok && fsync(fd)) ok = 0;
    if(close(fd)) ok = 0;
    if(!ok || rename(tmp, file)){ unlink(tmp); return -1; }
    fsync_dir_of(file);
    char jf[CAD_PATH_MAX + 16]; snprintf(jf, sizeof jf, "%s.log", file);
    unlink(jf);                                       /* folded in: the saved index holds every journal line */
    return 0;
}

int cad_index_journal(const char *file, const cad_idx_ent *e, int deleted){
    char line[1300], jf[CAD_PATH_MAX + 16];
    snprintf(jf, sizeof jf, "%s.log", file);
    int n = deleted ? snprintf(line, sizeof line, "-\t%s\n", e->key)
                    : snprintf(line, sizeof line, "%s\t%s\t%s\t%lld\t%lld\n", e->key, e->rev, e->path, (long long)e->size, (long long)e->written);
    if(n < 0 || (size_t)n >= sizeof line) return -1;
    int fd = open(jf, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if(fd < 0) return -1;
    int r = write_all(fd, line, (size_t)n);
    if(!r) r = fsync(fd);
    close(fd);
    return r ? -1 : 0;
}
int cad_index_replay(cad_index *ix, const char *file){
    char jf[CAD_PATH_MAX + 16];
    snprintf(jf, sizeof jf, "%s.log", file);
    FILE *f = fopen(jf, "r");
    if(!f) return 0;
    char line[1200]; int n = 0;
    while(fgets(line, sizeof line, f)){
        size_t l = strlen(line);
        if(!l || line[l - 1] != '\n') continue;
        line[--l] = 0;
        char *p = line;
        if(line[0] == '-' && line[1] == '\t'){ int i = cad_index_find_key(ix, line + 2); if(i >= 0){ cad_index_del(ix, i); n++; } continue; }
        cad_idx_ent e; memset(&e, 0, sizeof e);
        char sz[24] = "", wr[24] = "";
        if(!tsv_field(&p, e.key, sizeof e.key) || !tsv_field(&p, e.rev, sizeof e.rev) || !tsv_field(&p, e.path, sizeof e.path)) continue;
        tsv_field(&p, sz, sizeof sz); tsv_field(&p, wr, sizeof wr);
        e.size = strtoll(sz, NULL, 10); e.written = strtoll(wr, NULL, 10);
        if(!e.key[0] || !cad_path_safe(e.path)) continue;
        if(cad_index_put(ix, &e) == 0) n++;
    }
    fclose(f);
    return n;
}

/* ================================================================ manifest diff */
typedef struct { const char *key; int i; } kref;
static int kref_cmp(const void *a, const void *b){ return strcmp(((const kref *)a)->key, ((const kref *)b)->key); }
static int kref_find(const kref *v, int n, const char *key){
    int lo = 0, hi = n - 1;
    while(lo <= hi){ int m = (lo + hi) / 2, c = strcmp(v[m].key, key); if(!c) return v[m].i; if(c < 0) lo = m + 1; else hi = m - 1; }
    return -1;
}
void cad_diff_free(cad_diff *d){ free(d->add); free(d->remove); free(d->move); memset(d, 0, sizeof *d); }
int cad_manifest_diff(const cad_index *ix, const cad_mfile *files, int nfiles, const char *const *keep_keys, int nkeep,
                      int complete, int64_t (*have_size)(void *, const char *), void *ctx, cad_diff *d){
    memset(d, 0, sizeof *d);
    d->add = malloc(sizeof(int) * (size_t)(nfiles + 1));
    d->move = malloc(sizeof(int) * (size_t)(nfiles + 1));
    d->remove = malloc(sizeof(int) * (size_t)(ix->n + 1));
    kref *mk = malloc(sizeof(kref) * (size_t)(nfiles + 1)), *kk = malloc(sizeof(kref) * (size_t)(nkeep + 1));
    if(!d->add || !d->move || !d->remove || !mk || !kk){ free(mk); free(kk); cad_diff_free(d); return -1; }
    for(int i = 0; i < nfiles; i++){ mk[i].key = files[i].key; mk[i].i = i; }
    for(int i = 0; i < nkeep; i++){ kk[i].key = keep_keys[i]; kk[i].i = i; }
    qsort(mk, (size_t)nfiles, sizeof *mk, kref_cmp);
    qsort(kk, (size_t)nkeep, sizeof *kk, kref_cmp);
    /* index entries by key, for the add test */
    kref *ik = malloc(sizeof(kref) * (size_t)(ix->n + 1));
    if(!ik){ free(mk); free(kk); cad_diff_free(d); return -1; }
    for(int i = 0; i < ix->n; i++){ ik[i].key = ix->e[i].key; ik[i].i = i; }
    qsort(ik, (size_t)ix->n, sizeof *ik, kref_cmp);
    for(int i = 0; i < nfiles; i++){
        int j = kref_find(ik, ix->n, files[i].key);
        if(j < 0){ d->add[d->nadd++] = i; d->add_bytes += files[i].size; continue; }
        const cad_idx_ent *e = &ix->e[j];
        int64_t have = have_size ? have_size(ctx, e->path) : e->size;
        if(strcmp(e->rev, files[i].rev) || have < 0 || have != e->size){ d->add[d->nadd++] = i; d->add_bytes += files[i].size; continue; }
        if(strcmp(e->path, files[i].path)){ d->move[d->nmove++] = i; continue; }
        d->keep++;
    }
    if(complete){
        for(int j = 0; j < ix->n; j++){
            if(kref_find(mk, nfiles, ix->e[j].key) >= 0 || kref_find(kk, nkeep, ix->e[j].key) >= 0) continue;
            d->remove[d->nremove++] = j; d->remove_bytes += ix->e[j].size;
        }
    }
    free(mk); free(kk); free(ik);
    return 0;
}
int cad_diff_fit(cad_diff *d, const cad_mfile *files, int64_t budget){
    int dropped = 0;
    while(d->nadd > 0 && d->add_bytes - d->remove_bytes > budget){
        d->add_bytes -= files[d->add[d->nadd - 1]].size;
        d->nadd--; dropped++;
    }
    return dropped;
}

/* ================================================================ plays */
static int jq(char **o, size_t *left, const char *name, const char *v){
    char q[1400];
    if(cad_json_quote(q, sizeof q, v) < 0) return -1;
    int w = snprintf(*o, *left, "\"%s\":%s,", name, q);
    if(w < 0 || (size_t)w >= *left) return -1;
    *o += w; *left -= (size_t)w;
    return 0;
}
static int jraw(char **o, size_t *left, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
#include <stdarg.h>
static int jraw(char **o, size_t *left, const char *fmt, ...){
    va_list ap; va_start(ap, fmt);
    int w = vsnprintf(*o, *left, fmt, ap);
    va_end(ap);
    if(w < 0 || (size_t)w >= *left) return -1;
    *o += w; *left -= (size_t)w;
    return 0;
}
int cad_play_json(const cad_play *p, char *out, size_t cap){
    char *o = out; size_t left = cap;
    const char *colon = strchr(p->key, ':');
    char src[40] = "", id[CAD_KEY_MAX] = "";
    if(colon){ size_t sl = (size_t)(colon - p->key); if(sl >= sizeof src) sl = sizeof src - 1; memcpy(src, p->key, sl); src[sl] = 0; snprintf(id, sizeof id, "%s", colon + 1); }
    if(jraw(&o, &left, "{") || jq(&o, &left, "id", p->id) || jraw(&o, &left, "\"at\":%lld,", (long long)p->at)
       || jq(&o, &left, "kind", "track") || jq(&o, &left, "key", p->key) || jraw(&o, &left, "\"track\":{")
       || jq(&o, &left, "id", id) || jq(&o, &left, "source", src) || jq(&o, &left, "title", p->title)
       || jq(&o, &left, "artist", p->artist) || jq(&o, &left, "album", p->album))
        return -1;
    if(p->art[0] && jq(&o, &left, "art", p->art)) return -1;
    if(jraw(&o, &left, "\"duration\":%.1f},\"listened\":%.1f,\"length\":%.1f,", p->length, p->listened, p->length)) return -1;
    if(p->end[0] && jq(&o, &left, "end", p->end)) return -1;
    if(p->via[0] && jq(&o, &left, "via", p->via)) return -1;
    if(p->clock[0] && jq(&o, &left, "clock", p->clock)) return -1;
    if(p->boot[0] && jq(&o, &left, "boot", p->boot)) return -1;
    if(jraw(&o, &left, "\"mono\":%lld}", (long long)p->mono)) return -1;
    return (int)(o - out);
}
int cad_play_parse(const char *line, size_t n, cad_play *p){
    memset(p, 0, sizeof *p);
    while(n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ')) n--;
    if(!n || line[0] != '{' || line[n - 1] != '}') return 0;
    if(!cad_json_str(line, n, "id", p->id, sizeof p->id) || !cad_json_str(line, n, "key", p->key, sizeof p->key)) return 0;
    p->at = cad_json_int(line, n, "at", 0);
    p->mono = cad_json_int(line, n, "mono", 0);
    p->listened = cad_json_num(line, n, "listened", 0);
    p->length = cad_json_num(line, n, "length", 0);
    cad_json_str(line, n, "end", p->end, sizeof p->end);
    cad_json_str(line, n, "via", p->via, sizeof p->via);
    cad_json_str(line, n, "clock", p->clock, sizeof p->clock);
    cad_json_str(line, n, "boot", p->boot, sizeof p->boot);
    cad_span t;
    if(cad_json_find(line, n, "track", &t) && t.n && t.p[0] == '{'){
        cad_json_str(t.p, t.n, "title", p->title, sizeof p->title);
        cad_json_str(t.p, t.n, "artist", p->artist, sizeof p->artist);
        cad_json_str(t.p, t.n, "album", p->album, sizeof p->album);
        cad_json_str(t.p, t.n, "art", p->art, sizeof p->art);
    }
    return 1;
}
int cad_queue_append(const char *file, const cad_play *p){
    char line[2600];
    int n = cad_play_json(p, line, sizeof line - 1);
    if(n < 0) return -1;
    line[n++] = '\n';
    int fd = open(file, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if(fd < 0) return -1;
    int r = write_all(fd, line, (size_t)n);
    if(!r) r = fsync(fd);
    close(fd);
    return r ? -1 : 0;
}
int cad_queue_count(const char *file){
    FILE *f = fopen(file, "r");
    if(!f) return 0;
    int n = 0, c, last = '\n';
    while((c = getc(f)) != EOF){ if(c == '\n') n++; last = c; }
    (void)last;
    fclose(f);
    return n;
}
int cad_queue_peek(const char *file, cad_play *out, int max, int *lines_used){
    *lines_used = 0;
    FILE *f = fopen(file, "r");
    if(!f) return 0;
    char line[2600];
    int got = 0;
    while(got < max && fgets(line, sizeof line, f)){
        size_t l = strlen(line);
        if(!l || line[l - 1] != '\n'){
            if(l == sizeof line - 1){ int c; while((c = getc(f)) != EOF && c != '\n'){} if(c == '\n') (*lines_used)++; }
            break;                                    /* a torn last line (power cut): left for the trim */
        }
        (*lines_used)++;
        if(cad_play_parse(line, l, &out[got])) got++;
    }
    fclose(f);
    return got;
}
static int rewrite_from(const char *file, long skip_lines, long keep_from_line_total){
    (void)keep_from_line_total;
    FILE *f = fopen(file, "r");
    if(!f) return errno == ENOENT ? 0 : -1;
    char tmp[CAD_PATH_MAX + 16]; snprintf(tmp, sizeof tmp, "%s.tmp", file);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if(fd < 0){ fclose(f); return -1; }
    long ln = 0; int c, ok = 1;
    char buf[4096]; size_t bl = 0;
    while((c = getc(f)) != EOF){
        if(ln >= skip_lines){
            buf[bl++] = (char)c;
            if(bl == sizeof buf){ if(write_all(fd, buf, bl)) ok = 0; bl = 0; }
        }
        if(c == '\n') ln++;
    }
    if(bl && write_all(fd, buf, bl)) ok = 0;
    fclose(f);
    if(ok && fsync(fd)) ok = 0;
    if(close(fd)) ok = 0;
    if(!ok || rename(tmp, file)){ unlink(tmp); return -1; }
    fsync_dir_of(file);
    return 0;
}
int cad_queue_pop(const char *file, int lines){ return lines <= 0 ? 0 : rewrite_from(file, lines, 0); }
int cad_queue_trim(const char *file, int max_lines){
    int n = cad_queue_count(file);
    if(n <= max_lines) return 0;
    return rewrite_from(file, n - max_lines, 0) ? -1 : n - max_lines;
}
int cad_plays_body(const cad_play *p, int n, char *out, size_t cap){
    size_t o = 0;
    int w = snprintf(out, cap, "{\"plays\":[");
    if(w < 0 || (size_t)w >= cap) return -1;
    o = (size_t)w;
    for(int i = 0; i < n; i++){
        if(i){ if(o + 1 >= cap) return -1; out[o++] = ','; }
        int k = cad_play_json(&p[i], out + o, cap - o);
        if(k < 0) return -1;
        o += (size_t)k;
    }
    if(o + 3 > cap) return -1;
    memcpy(out + o, "]}", 3);
    return (int)(o + 2);
}
void cad_local_key(const char *artist, const char *album, const char *title, char *out, size_t cap){
    size_t o = 0;
    const char *parts[3] = { artist ? artist : "", album ? album : "", title ? title : "" };
    const char *pre = "local:";
    for(const char *c = pre; *c && o + 1 < cap; c++) out[o++] = *c;
    for(int k = 0; k < 3; k++){
        if(k && o + 1 < cap) out[o++] = '|';
        int sp = 0, started = 0;
        for(const unsigned char *c = (const unsigned char *)parts[k]; *c && o + 1 < cap; c++){
            if(*c == ' ' || *c == '\t'){ sp = started; continue; }
            if(*c == '|') continue;
            if(sp && o + 1 < cap){ out[o++] = ' '; sp = 0; }
            out[o++] = (char)(*c < 128 ? tolower(*c) : *c);
            started = 1;
        }
    }
    out[o] = 0;
}
int cad_play_counts(double listened, double length){
    if(length <= 30) return 0;
    double need = length / 2 < 240 ? length / 2 : 240;
    return listened >= need;
}

/* ================================================================ clock */
void cad_clock_sample(cad_clock *c, int64_t server_ms, int64_t before, int64_t after){
    int64_t rtt = after - before;
    if(server_ms <= 0 || rtt < 0 || rtt > 2000) return;
    int64_t off = server_ms - (before + rtt / 2);
    c->off[c->next] = off; c->rtt[c->next] = (int)rtt;
    c->next = (c->next + 1) % 10;
    if(c->n < 10) c->n++;
    int best = -1;
    for(int i = 0; i < c->n; i++) if(best < 0 || c->rtt[i] < c->rtt[best]) best = i;
    c->best = c->off[best]; c->have = 1;
}
int cad_clock_offset(const cad_clock *c, int64_t *off){ if(!c->have) return 0; *off = c->best; return 1; }
int64_t cad_backoff_ms(int n, int64_t base, int64_t cap, double rnd){
    int64_t m = base;
    for(int i = 0; i < n && m < cap; i++) m *= 2;
    if(m > cap) m = cap;
    if(rnd < 0) rnd = 0;
    if(rnd >= 1) rnd = 0.999;
    return (int64_t)(rnd * (double)m);
}

/* ================================================================ state */
int cad_state_json(const cad_state *s, char *out, size_t cap){
    char *o = out; size_t left = cap;
    if(jraw(&o, &left, "{\"state\":")) return -1;
    if(!s->have || s->n <= 0){ if(jraw(&o, &left, "null")) return -1; }
    else {
        if(jraw(&o, &left, "{\"queue\":[")) return -1;
        for(int i = 0; i < s->n; i++){
            const cad_qitem *q = &s->queue[i];
            const char *colon = strchr(q->key, ':');
            char src[40] = "device", id[CAD_KEY_MAX];
            int local = !colon || !strncmp(q->key, "local:", 6);
            if(local) snprintf(id, sizeof id, "%s:%.200s", s->device_id ? s->device_id : "device", q->key);
            else { size_t sl = (size_t)(colon - q->key); if(sl >= sizeof src) sl = sizeof src - 1; memcpy(src, q->key, sl); src[sl] = 0; snprintf(id, sizeof id, "%s", colon + 1); }
            if(jraw(&o, &left, "%s{", i ? "," : "") || jq(&o, &left, "id", id) || jq(&o, &left, "source", src)
               || jq(&o, &left, "title", q->title) || jq(&o, &left, "artist", q->artist) || jq(&o, &left, "album", q->album)) return -1;
            if(q->art[0] && jq(&o, &left, "art", q->art)) return -1;
            if(q->cover_hash[0] && jq(&o, &left, "coverHash", q->cover_hash)) return -1;
            if(jraw(&o, &left, "\"duration\":%.1f}", q->duration)) return -1;
        }
        if(jraw(&o, &left, "],\"index\":%d,\"position\":%.1f,\"playing\":%s,\"rate\":1}", s->index, s->position, s->playing ? "true" : "false")) return -1;
    }
    if(jraw(&o, &left, ",\"device\":{\"volume\":%d,\"battery\":%d,\"charging\":%s,\"output\":\"headphones\","
                       "\"storage\":{\"free\":%lld,\"total\":%lld,\"cadence\":%lld},",
            s->volume, s->battery, s->charging ? "true" : "false", (long long)s->free_bytes, (long long)s->total_bytes, (long long)s->cadence_bytes)) return -1;
    if(jraw(&o, &left, "\"sync\":{") || jq(&o, &left, "state", s->sync_state ? s->sync_state : "idle")
       || jraw(&o, &left, "\"have\":%d,\"total\":%d}}}", s->sync_have, s->sync_total)) return -1;
    return (int)(o - out);
}

/* ================================================================ progressive streaming */
int64_t cad_stream_byte_at(int64_t total, double dur_s, double t_s){
    if(total <= 0 || dur_s <= 0) return t_s > 0 ? (int64_t)(t_s * 40000.0) : 0;
    if(t_s <= 0) return 0;
    if(t_s >= dur_s) return total;
    return (int64_t)((double)total * (t_s / dur_s));
}
int64_t cad_stream_need(int64_t total, double dur_s, double rate_Bps, int64_t pos_byte, double lead_s){
    double B = total > 0 && dur_s > 1 ? (double)total / dur_s : 40000.0;   /* the audio's bytes a second */
    if(pos_byte < 0) pos_byte = 0;
    double lead = B * lead_s;
    if(lead < 32768) lead = 32768;                     /* headers (ID3 with a cover, Ogg's) come first */
    if(rate_Bps <= 0) lead *= 2;
    double need = lead;
    if(rate_Bps > 0 && total > 0 && rate_Bps < B * 1.25){
        /* the download is not comfortably ahead: hold back what it could not catch up before the end */
        double rest = (double)(total - pos_byte);
        need = rest * (1.0 - rate_Bps / (B * 1.25)) + lead;
    }
    int64_t at = pos_byte + (int64_t)need;
    if(total > 0 && at > total) at = total;
    return at;
}
int cad_stream_name(const char *title, const char *artist, const char *tag, const char *ext, char *out, size_t cap){
    char base[128]; size_t o = 0;
    const char *parts[3] = { title && *title ? title : "Song", artist && *artist ? " - " : NULL, artist };
    for(int k = 0; k < 3; k++){
        const char *s = parts[k];
        if(!s || (k == 2 && !parts[1])) continue;
        for(; *s && o < 100; s++){
            unsigned char c = (unsigned char)*s;
            if(c < 0x20 || strchr("\\/:*?\"<>|", c)) c = c == '/' || c == ':' ? '-' : ' ';
            base[o++] = (char)c;
        }
    }
    base[o] = 0;
    /* a UTF-8 sequence cut at 100 bytes is dropped whole */
    while(o && ((unsigned char)base[o - 1] & 0xC0) == 0x80) o--;
    if(o && ((unsigned char)base[o - 1] & 0x80)){
        unsigned char lead = (unsigned char)base[o - 1];
        if(lead >= 0xC0) o--;                           /* a lead byte with its continuation cut off */
    }
    /* check the last sequence is whole: walk back to its lead and count */
    { size_t i = o; while(i && ((unsigned char)base[i - 1] & 0xC0) == 0x80) i--;
      if(i){ unsigned char l = (unsigned char)base[i - 1]; size_t want = l >= 0xF0 ? 4 : l >= 0xE0 ? 3 : l >= 0xC0 ? 2 : 1; if(o - (i - 1) < want) o = i - 1; } }
    base[o] = 0;
    /* squeeze spaces, trim spaces and dots at both ends */
    char *w = base; const char *r = base; int sp = 0;
    while(*r == ' ' || *r == '.') r++;
    for(; *r; r++){ if(*r == ' '){ if(!sp) *w++ = ' '; sp = 1; } else { *w++ = *r; sp = 0; } }
    while(w > base && (w[-1] == ' ' || w[-1] == '.')) w--;
    *w = 0;
    if(!base[0]) snprintf(base, sizeof base, "Song");
    int n = snprintf(out, cap, "%s [%s].%s", base, tag ? tag : "", ext && *ext ? ext : "mp3");
    return n < 0 ? 0 : (size_t)n >= cap ? (int)cap - 1 : n;
}
void cad_ranges_add(cad_ranges *r, int64_t a, int64_t b){
    if(b <= a) return;
    /* merge every run that touches [a, b), then insert in order */
    int64_t na = a, nb = b; int k = 0;
    int64_t ta[CAD_RANGES_MAX + 1], tb[CAD_RANGES_MAX + 1]; int placed = 0;
    for(int i = 0; i < r->n; i++){
        if(r->b[i] < na || r->a[i] > nb){                 /* apart */
            if(!placed && r->a[i] > nb){ ta[k] = na; tb[k] = nb; k++; placed = 1; }
            ta[k] = r->a[i]; tb[k] = r->b[i]; k++;
        } else { if(r->a[i] < na) na = r->a[i]; if(r->b[i] > nb) nb = r->b[i]; }
    }
    if(!placed){ ta[k] = na; tb[k] = nb; k++; }
    if(k > CAD_RANGES_MAX){                               /* too many holes: keep the first runs, the last one is dropped */
        k = CAD_RANGES_MAX;
    }
    for(int i = 0; i < k; i++){ r->a[i] = ta[i]; r->b[i] = tb[i]; }
    r->n = k;
}
int64_t cad_ranges_end_from(const cad_ranges *r, int64_t at){
    for(int i = 0; i < r->n; i++) if(r->a[i] <= at && at < r->b[i]) return r->b[i];
    return at;
}
int cad_ranges_gap(const cad_ranges *r, int64_t at, int64_t total, int64_t *from, int64_t *to){
    for(int pass = 0; pass < 2; pass++){
        int64_t p = pass ? 0 : at;
        if(pass && at == 0) break;
        for(;;){
            int64_t e = cad_ranges_end_from(r, p);
            if(e != p){ p = e; continue; }
            break;
        }
        if(total > 0 && p >= total) continue;
        if(total <= 0 && pass) break;
        int64_t nx = total > 0 ? total : -1;
        for(int i = 0; i < r->n; i++) if(r->a[i] > p && (nx < 0 || r->a[i] < nx)) nx = r->a[i];
        *from = p; *to = nx;
        return 1;
    }
    return 0;
}

/* ================================================================ the end of a queued song */
int cad_end_check(const cad_end_in *in){
    if(!in->have_track && in->played_ms > 1500) return CAD_END_GONE;   /* the player let the track go */
    if(in->playing) return CAD_END_NO;
    long dur = in->dur_ms;
    if(in->ours && dur > 0){
        /* the position reached the end: no pause by the person this close to the end counts as a pause */
        if(in->idle_ms >= 1000 && in->pos_ms >= dur - 700) return CAD_END_NEAR_END;
        if(in->idle_ms >= 1200 && !in->user_paused && in->max_pos_ms >= dur - 3000) return CAD_END_NEAR_END;
        /* some firmwares put the position back to 0 when a Single-mode song stops */
        if(in->idle_ms >= 1200 && !in->user_paused && in->max_pos_ms >= dur - 8000 && in->pos_ms < 1500) return CAD_END_STOPPED;
    }
    /* no usable position at all: the time it spent playing says the song is over */
    if(dur > 0 && !in->user_paused && in->max_pos_ms < 1000 && in->idle_ms >= 1500 && in->played_ms >= dur + 4000) return CAD_END_CLOCK;
    return CAD_END_NO;
}
const char *cad_end_name(int why){
    static const char *const N[] = { "none", "position at the end", "stopped after the end", "track gone", "time played" };
    return why >= 0 && why <= CAD_END_CLOCK ? N[why] : "?";
}
