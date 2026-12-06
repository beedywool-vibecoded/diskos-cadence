/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Host preview only: replaces fb_pan.c (the /dev/fb0 driver) with the same LVGL display, partial rendering into
 * 60-row bands copied into one persistent 360x360 frame, shown either in an SDL2 window with the Disc's round mask
 * or kept in memory and written to a PNG (headless).
 *
 * Environment (see ui/preview/README.md):
 *   DISKOS_PREVIEW_HEADLESS=1       no window
 *   DISKOS_PREVIEW_SHOT=<file.png>  write the screen to this PNG after DISKOS_PREVIEW_SHOT_MS (default 3500) and exit
 *   DISKOS_PREVIEW_INPUT="<ms> tap X Y; <ms> drag X1 Y1 X2 Y2; <ms> hold X Y; ..."  scripted touches (ms from start;
 *                                   hold = a one-second long press)
 *   DISKOS_PREVIEW_SHOTS="<ms> <file.png>; ..."  several screenshots at those times, then exit after the last
 *   DISKOS_PREVIEW_ZOOM=<n>         window scale (default 2)
 *   DISKOS_PREVIEW_FRAMELOG=1       log each redraw: time from start, render time, pixels flushed ("[frame] ...")
 * Window keys = the Disc's buttons: Up/Down volume, Space play/pause, Right/Left next/previous (double/triple press),
 * P power (screen off/on). Extras: Backspace = Back, Home = Home, F12 = PNG of the screen in the current folder. */
#include "fb_pan.h"
#include "screens.h"
#include "scanner.h"
#include <unistd.h>
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>
#include <sqlite3.h>

#define W 360
#define H 360
static uint32_t g_fb[W * H];
static int g_headless;
static SDL_Window *g_win;
static SDL_Renderer *g_ren;
static SDL_Texture *g_tex;
static uint32_t g_start;
static lv_indev_t *g_ptr;
static int g_mx, g_my, g_down;

void fake_player_start(void);
void fake_player_key(int key);

static uint32_t tick_cb(void){
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u);
}
static int inside(int x, int y){ int dx = 2 * x + 1 - W, dy = 2 * y + 1 - H; return dx * dx + dy * dy <= W * W; }

FILE *__real_fopen(const char *, const char *);   /* host_shim.c wraps fopen */
/* ---- PNG (RGBA, outside the glass transparent) ---- */
static void be32(unsigned char *p, uint32_t v){ p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static void chunk(FILE *f, const char *type, const unsigned char *d, uint32_t n){
    unsigned char h[8]; be32(h, n); memcpy(h + 4, type, 4); fwrite(h, 1, 8, f);
    if(n) fwrite(d, 1, n, f);
    uLong c = crc32(0, (const Bytef *)type, 4); if(n) c = crc32(c, d, n);
    unsigned char t[4]; be32(t, (uint32_t)c); fwrite(t, 1, 4, f);
}
int preview_write_png(const char *path){
    size_t raw_n = (size_t)H * (1 + W * 4);
    unsigned char *raw = malloc(raw_n), *z = NULL;
    if(!raw) return -1;
    for(int y = 0; y < H; y++){
        unsigned char *r = raw + (size_t)y * (1 + W * 4); *r++ = 0;
        for(int x = 0; x < W; x++){
            uint32_t p = g_fb[y * W + x];
            *r++ = p >> 16; *r++ = p >> 8; *r++ = p; *r++ = inside(x, y) ? 255 : 0;
        }
    }
    uLongf zn = compressBound(raw_n); z = malloc(zn);
    FILE *f = z ? __real_fopen(path, "wb") : NULL;   /* a path on this PC, not in the sandbox */
    if(!f || compress2(z, &zn, raw, raw_n, 9) != Z_OK){ if(f) fclose(f); free(raw); free(z); return -1; }
    static const unsigned char sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    fwrite(sig, 1, 8, f);
    unsigned char ih[13]; be32(ih, W); be32(ih + 4, H); ih[8] = 8; ih[9] = 6; ih[10] = ih[11] = ih[12] = 0;
    chunk(f, "IHDR", ih, 13); chunk(f, "IDAT", z, (uint32_t)zn); chunk(f, "IEND", NULL, 0);
    fclose(f); free(raw); free(z);
    return 0;
}

/* ---- window ---- */
static void present(void){
    if(!g_tex) return;
    void *px; int pitch;
    if(SDL_LockTexture(g_tex, NULL, &px, &pitch)) return;
    for(int y = 0; y < H; y++){
        uint32_t *o = (uint32_t *)((char *)px + (size_t)y * pitch);
        for(int x = 0; x < W; x++) o[x] = inside(x, y) ? (0xFF000000u | g_fb[y * W + x]) : 0xFF26262Au;
    }
    SDL_UnlockTexture(g_tex);
    SDL_RenderClear(g_ren); SDL_RenderCopy(g_ren, g_tex, NULL, NULL); SDL_RenderPresent(g_ren);
}
static int g_framelog; static long g_frame_px; static struct timespec g_frame_t0;
static void frame_ev(lv_event_t *e){
    if(lv_event_get_code(e) == LV_EVENT_RENDER_START){ g_frame_px = 0; clock_gettime(CLOCK_MONOTONIC, &g_frame_t0); return; }
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    double ms = (t.tv_sec - g_frame_t0.tv_sec) * 1e3 + (t.tv_nsec - g_frame_t0.tv_nsec) / 1e6;
    fprintf(stderr, "[frame] t=%u render=%.3f ms px=%ld\n", tick_cb() - g_start, ms, g_frame_px);
}
static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px){
    const uint32_t *s = (const uint32_t *)px; int w = a->x2 - a->x1 + 1;
    g_frame_px += (long)w * (a->y2 - a->y1 + 1);
    for(int y = a->y1; y <= a->y2; y++) if(y >= 0 && y < H)
        memcpy(&g_fb[y * W + a->x1], s + (size_t)(y - a->y1) * w, (size_t)w * 4);
    if(lv_display_flush_is_last(d)) present();
    lv_display_flush_ready(d);
}

/* ---- touch: the mouse, or the scripted input ---- */
typedef struct { uint32_t at; int kind; int x1, y1, x2, y2, ms; } step_t;   /* kind 0 tap, 1 drag (ms: its length, 300 by default), 2 hold (x2 = ms) */
static step_t g_steps[32]; static int g_nsteps;
static void parse_input(const char *s){
    while(s && *s && g_nsteps < 32){
        step_t st = {0}; char kind[8] = "";
        int used = 0;
        if(sscanf(s, " %u %7s %d %d%n", &st.at, kind, &st.x1, &st.y1, &used) >= 4){
            st.kind = !strcmp(kind, "drag") ? 1 : !strcmp(kind, "hold") ? 2 : !strcmp(kind, "key") ? 3 : 0;   /* key: "<ms> key <char> 0" */
            if(st.kind == 1){ int u2 = 0, u3 = 0; sscanf(s + used, " %d %d%n", &st.x2, &st.y2, &u2); used += u2;
                              if(sscanf(s + used, " %d%n", &st.ms, &u3) == 1) used += u3; else st.ms = 0; }
            if(st.kind == 2 && sscanf(s + used, " %d", &st.x2) != 1) st.x2 = 1000;
            g_steps[g_nsteps++] = st;
        }
        s = strchr(s, ';'); if(s) s++;
    }
}
static void ptr_read(lv_indev_t *in, lv_indev_data_t *data){
    (void)in;
    if(g_nsteps){
        uint32_t t = tick_cb() - g_start; data->state = LV_INDEV_STATE_RELEASED; data->point.x = g_mx; data->point.y = g_my;
        /* (hold: pressed at one place for its given ms, 1000 by default: past LVGL's long-press time) */
        for(int i = 0; i < g_nsteps; i++){
            step_t *s = &g_steps[i];
            if(s->kind == 3){ if(t >= s->at && !s->y2){ s->y2 = 1; fake_player_key(s->x1); } continue; }   /* a Disc button, once */
            uint32_t len = s->kind == 2 ? (uint32_t)s->x2 : s->kind ? (s->ms > 0 ? (uint32_t)s->ms : 300) : 80;
            if(t >= s->at && t < s->at + len){
                float k = s->kind == 1 ? (float)(t - s->at) / len : 0;
                g_mx = s->x1 + (int)((s->x2 - s->x1) * k); g_my = s->y1 + (int)((s->y2 - s->y1) * k);
                data->state = LV_INDEV_STATE_PRESSED; data->point.x = g_mx; data->point.y = g_my;
            }
        }
        return;
    }
    data->point.x = g_mx; data->point.y = g_my;
    data->state = g_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}
lv_indev_t *preview_pointer_indev(void){
    if(!g_ptr){ g_ptr = lv_indev_create(); lv_indev_set_type(g_ptr, LV_INDEV_TYPE_POINTER); lv_indev_set_read_cb(g_ptr, ptr_read); }
    return g_ptr;
}

static void shot_now(const char *path){
    if(preview_write_png(path) == 0) fprintf(stderr, "[preview] wrote %s\n", path);
    else fprintf(stderr, "[preview] could not write %s\n", path);
}
static void events_cb(lv_timer_t *t){
    (void)t;
    SDL_Event e;
    while(SDL_PollEvent(&e)){
        switch(e.type){
        case SDL_QUIT: exit(0);
        case SDL_MOUSEBUTTONDOWN: if(e.button.button == SDL_BUTTON_LEFT){ g_down = 1; g_mx = e.button.x; g_my = e.button.y; } break;
        case SDL_MOUSEBUTTONUP: if(e.button.button == SDL_BUTTON_LEFT){ g_down = 0; g_mx = e.button.x; g_my = e.button.y; } break;
        case SDL_MOUSEMOTION: g_mx = e.motion.x; g_my = e.motion.y; break;
        case SDL_WINDOWEVENT: if(e.window.event == SDL_WINDOWEVENT_EXPOSED) present(); break;
        case SDL_KEYDOWN:
            switch(e.key.keysym.sym){
            case SDLK_UP: case SDLK_PLUS: case SDLK_EQUALS: case SDLK_KP_PLUS: fake_player_key('u'); break;
            case SDLK_DOWN: case SDLK_MINUS: case SDLK_KP_MINUS: fake_player_key('d'); break;
            case SDLK_SPACE: case SDLK_RETURN: if(!e.key.repeat) fake_player_key('p'); break;
            case SDLK_RIGHT: if(!e.key.repeat) fake_player_key('n'); break;
            case SDLK_LEFT: if(!e.key.repeat) fake_player_key('b'); break;
            case SDLK_p: if(!e.key.repeat) fake_player_key('w'); break;
            case SDLK_BACKSPACE: case SDLK_ESCAPE: screen_back(); break;
            case SDLK_HOME: screen_home(); break;
            case SDLK_F12: { char n[64]; snprintf(n, sizeof n, "diskos-preview-%ld.png", (long)time(NULL)); shot_now(n); break; }
            default: break;
            }
            break;
        default: break;
        }
    }
}
/* The sandbox has no player database (on a Disc the stock player made one): index the sample songs once with the
 * UI's own scanner, as a Settings rescan would, so the library, covers and album-art accents are real. */
static int have_songs(void){   /* the fake player makes song.db for its playlist tables: look for the SONG table */
    sqlite3 *d = NULL; sqlite3_stmt *q = NULL; int r = 0;
    if(sqlite3_open_v2("/usr/data/fiio/db/song.db", &d, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK
       && sqlite3_prepare_v2(d, "SELECT 1 FROM SONG LIMIT 1", -1, &q, NULL) == SQLITE_OK) r = sqlite3_step(q) == SQLITE_ROW;
    sqlite3_finalize(q); sqlite3_close(d);
    return r;
}
static void scan_cb(lv_timer_t *t){
    static int tries;
    if(have_songs() || ++tries > 60){ lv_timer_delete(t); return; }
    if(!scanner_active() && scanner_start() == 0){ fprintf(stderr, "[preview] indexing the sample songs\n"); lv_timer_delete(t); }
}
void ui_header_probe(void);
void ui_glyph_probe(void);
typedef struct { uint32_t at; char file[512]; } shot_t;
static shot_t g_shots[24]; static int g_nshots;
static void shots_cb(lv_timer_t *t){
    uint32_t now = tick_cb() - g_start;
    int left = 0;
    for(int i = 0; i < g_nshots; i++){
        if(!g_shots[i].file[0]) continue;
        if(now >= g_shots[i].at){ lv_refr_now(NULL); fprintf(stderr, "[preview] shot %s\n", g_shots[i].file); if(getenv("DISKOS_PREVIEW_GLYPHS")) ui_glyph_probe(); shot_now(g_shots[i].file); g_shots[i].file[0] = 0; }
        else left++;
    }
    if(!left){ lv_timer_delete(t); exit(0); }
}
static void parse_shots(const char *s){
    while(s && *s && g_nshots < 24){
        unsigned at; char f[512];
        if(sscanf(s, " %u %511[^;]", &at, f) == 2){
            size_t l = strlen(f); while(l && f[l - 1] == ' ') f[--l] = 0;
            g_shots[g_nshots].at = at; snprintf(g_shots[g_nshots].file, sizeof g_shots[0].file, "%s", f); g_nshots++;
        }
        s = strchr(s, ';'); if(s) s++;
    }
    if(g_nshots) lv_timer_create(shots_cb, 50, NULL);
}
static void shot_cb(lv_timer_t *t){
    (void)t;
    lv_refr_now(NULL);
    if(getenv("DISKOS_PREVIEW_HEADERS")) ui_header_probe();
    if(getenv("DISKOS_PREVIEW_GLYPHS")) ui_glyph_probe();
    shot_now(getenv("DISKOS_PREVIEW_SHOT"));
    exit(0);
}

lv_display_t *fbpan_create(const char *dev){
    (void)dev;
    g_headless = getenv("DISKOS_PREVIEW_HEADLESS") != NULL;
    fake_player_start();   /* first: it forks its stand-in process before SDL starts any thread */
    lv_tick_set_cb(tick_cb);
    g_start = tick_cb();
    if(!g_headless){
        if(SDL_Init(SDL_INIT_VIDEO) != 0){ fprintf(stderr, "preview: SDL_Init: %s (use DISKOS_PREVIEW_HEADLESS=1)\n", SDL_GetError()); return NULL; }
        int zoom = getenv("DISKOS_PREVIEW_ZOOM") ? atoi(getenv("DISKOS_PREVIEW_ZOOM")) : 2;
        if(zoom < 1 || zoom > 6) zoom = 2;
        g_win = SDL_CreateWindow("diskOS preview", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, W * zoom, H * zoom,
                                 SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
        g_ren = g_win ? SDL_CreateRenderer(g_win, -1, 0) : NULL;
        if(!g_ren){ fprintf(stderr, "preview: SDL window: %s\n", SDL_GetError()); return NULL; }
        SDL_RenderSetLogicalSize(g_ren, W, H);   /* mouse coordinates arrive in 360x360 */
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
        g_tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, W, H);
        lv_timer_create(events_cb, 10, NULL);
    }
    lv_timer_create(scan_cb, 250, NULL);
    parse_input(getenv("DISKOS_PREVIEW_INPUT"));
    parse_shots(getenv("DISKOS_PREVIEW_SHOTS"));
    if(getenv("DISKOS_PREVIEW_SHOT")){
        int ms = getenv("DISKOS_PREVIEW_SHOT_MS") ? atoi(getenv("DISKOS_PREVIEW_SHOT_MS")) : 3500;
        lv_timer_t *s = lv_timer_create(shot_cb, ms > 0 ? ms : 3500, NULL); lv_timer_set_repeat_count(s, 1);
    }
    #define BAND_ROWS 60
    size_t bufsz = (size_t)W * BAND_ROWS * 4;
    uint8_t *b1 = aligned_alloc(64, bufsz), *b2 = aligned_alloc(64, bufsz);
    lv_display_t *d = lv_display_create(W, H);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_flush_cb(d, flush_cb);
    lv_display_set_buffers(d, b1, b2, bufsz, LV_DISPLAY_RENDER_MODE_PARTIAL);
    if((g_framelog = getenv("DISKOS_PREVIEW_FRAMELOG") != NULL)){
        lv_display_add_event_cb(d, frame_ev, LV_EVENT_RENDER_START, NULL);
        lv_display_add_event_cb(d, frame_ev, LV_EVENT_RENDER_READY, NULL);
    }
    return d;
}
void fbpan_set_rotation(int v){ (void)v; if(lv_display_get_default()) lv_obj_invalidate(lv_screen_active()); }
void fbpan_bind_touch(lv_indev_t *indev){ (void)indev; }
