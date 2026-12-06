/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#ifndef GESTURE_H
#define GESTURE_H
#include <stdint.h>
#include <stddef.h>
/* The edge gestures' rules (main.c's touch loop): Back from the left edge, Home from the bottom edge, Quick Settings
 * from the top edge, Now Playing's left / right page swipe. Pure logic, host-tested with recorded paths
 * (tests/gesture_test.c). main.c asks gs_decide() both while the finger moves (to let the list go once a Back or a
 * Home is certain) and at the release; nothing else in the touch loop decides a navigation.
 *
 * History: 1.0.3 took thumb scrolls near the left edge for Back (an end-point-only rule); 1.0.4 added the early
 * direction and the scroll check for Back, but Home kept the old shape: any upward slide from y >= 320 (a 40 px
 * full-width band, 36 px into the circle at x 205), no scroll check, so a thumb scroll pushed up from low on the screen
 * went Home ("TAP x=172 y=354 / HOME swipe" with a list scroll right after, owner's Disc, 1.0.4). Now every navigation
 * has to:
 *  - start in a narrow band along the round edge it belongs to (measured from the circle, not the square), Home and
 *    the pull also near the middle of that edge;
 *  - be clearly along its axis over its first GS_DECIDE_PX of travel (|along| >= 2.5 x |across|), over its first
 *    GS_E30_PX (|across| <= 0.6 x |along|), over the whole path (the summed sideways wandering <= 0.6 x the travel)
 *    and still at the end (2.5 x);
 *  - travel far enough;
 *  - never be a scroll: once anything moved content under the gesture (an LVGL list scroll, the cover flow), it is the
 *    content's, never a navigation;
 *  - not jump (a sample more than GS_JUMP_PX from the previous one is the panel's glitch, not a finger). */

#define GS_DECIDE_PX   24      /* the early direction is read over the first 24 px of travel */
#define GS_E30_PX      30      /* the first 30 px of travel: mostly along the axis */
#define GS_RATIO_X10   25      /* along >= 2.5 x across (early direction, end) */
#define GS_ACROSS_X10  6       /* across <= 0.6 x along (first 30 px, whole path) */
#define GS_EDGE_BAND   34      /* Back: start within 34 px of the round left edge */
#define GS_BACK_MIN_DX 90
#define GS_BACK_FAST_MS 700    /* a Back slower than this needs the slow-edge allowance (main.c: edge_back) */
#define GS_RIM_BAND    24      /* Home / pull: start within 24 px of the round bottom / top edge */
#define GS_HOME_X0     120     /* ... and between these x (the middle of the bottom / top edge) */
#define GS_HOME_X1     240
#define GS_HOME_MIN_DY 60
#define GS_HOME_MAX_MS 500     /* Home is a flick */
#define GS_HOME_SPEED_X100 25  /* at least 0.25 px/ms on average */
#define GS_TOP_BAND    GS_RIM_BAND
#define GS_NP_DIST     95      /* Now Playing page swipe */
#define GS_NP_FAST_MS  900
#define GS_JUMP_PX     140     /* one main-loop sample to the next: a finger at 2.5 px/ms over a slow 50 ms frame is 125 px */

enum { GS_DIR_NONE = 0, GS_DIR_RIGHT, GS_DIR_LEFT, GS_DIR_DOWN, GS_DIR_UP, GS_DIR_DIAG };
enum { GS_NONE = 0, GS_BACK, GS_HOME, GS_HUB };

typedef struct {
    int sx, sy, lx, ly;
    uint32_t t0;
    int dir;          /* the early direction (GS_DIR_*), NONE until GS_DECIDE_PX; never changes after */
    int e30, ex, ey;  /* the displacement when the travel first reached GS_E30_PX (e30 = it did) */
    long pathx, pathy;/* summed |step| on each axis: the whole path's wandering, not only the end points */
    int jump;         /* a glitch sample was seen */
    int scrolled;     /* something moved content under this gesture (LVGL list scroll, rim scroll, cover flow) */
} gs_track_t;

/* What the touch loop knows besides the path (main.c builds it the same way mid-gesture and at the release). */
typedef struct {
    int np;           /* the screen is Now Playing: its own left / right page swipe, no left-edge Back */
    int home_ok;      /* Home may apply (the press began where a Home swipe may: nav_swipe_ok, same screen) */
    int back_ok;      /* Back may apply (nothing else owns the gesture) */
    int slow_ok;      /* a slow left-edge Back is allowed (edge_back: no time limit) */
    int took;         /* the gesture was already taken as Back / Home mid-way (LVGL let go of the touch) */
    int min_dy;       /* the user's swipe distance setting (Home needs at least this, and GS_HOME_MIN_DY) */
} gs_ctx_t;

void gs_begin(gs_track_t *g, int x, int y, uint32_t t);
void gs_move(gs_track_t *g, int x, int y);
void gs_note_scroll(gs_track_t *g);                   /* something moved content under this gesture */

/* x of the round screen's left edge at row y (360 px circle) */
int gs_edge_x(int y);
/* the press may become a Back (in the left edge band) */
int gs_back_zone(int x, int y);
/* the press may become a Home (bottom band, middle) / a Quick Settings pull (top band, middle) */
int gs_home_zone(int x, int y);
int gs_top_zone(int x, int y);

/* The rules, each returning 0 when met, else a short reason (for the "refused" log lines). now = the sample's time. */
const char *gs_back_why(const gs_track_t *g, int x, int y, uint32_t now, int slow_ok);
const char *gs_home_why(const gs_track_t *g, int x, int y, uint32_t now, int min_dy, int took);
/* Now Playing: +1 right (Back), -1 left (the hub), 0 none */
int gs_np_nav(const gs_track_t *g, int x, int y, uint32_t now, int slow_ok);

/* THE decision: GS_NONE, GS_BACK, GS_HOME or GS_HUB for the gesture at (x, y, now). release = 0 while moving (only
 * Back and Home can be taken early; Now Playing decides at the release only). */
int gs_decide(const gs_track_t *g, const gs_ctx_t *c, int x, int y, uint32_t now, int release);

/* the Quick Settings pull may follow the finger now (top band, early direction down or not yet decided but steep) */
int gs_pull_ok(const gs_track_t *g, int x, int y);
/* the pull opens Quick Settings at the release (a flick down of at least min_dy, or a slow pull past 120 px) */
int gs_pull_open(const gs_track_t *g, int x, int y, uint32_t now, int min_dy, int drawer_live);
/* Quick Settings: a swipe up closes it (never after a scroll) */
int gs_qs_close(const gs_track_t *g, int x, int y, uint32_t now, int min_dy);
#endif
