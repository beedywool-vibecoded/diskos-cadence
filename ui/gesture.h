/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#ifndef GESTURE_H
#define GESTURE_H
#include <stdint.h>
/* The edge gestures' rules (main.c's touch loop): Back from the left edge, Home from the bottom edge, Quick Settings
 * from the top edge. Pure logic, host-tested with recorded paths (tests/gesture_test.c).
 *
 * The owner's Disc took thumb scrolls for Back ("BACK swipe sx=11 dx=318 dy=0" after "TAP x=0 y=155"): a list scroll
 * on a round screen easily starts near the left edge, the old rule looked only at the end points, and the panel can
 * report a first sample at the glass's edge before the real one. A navigation swipe now has to:
 *  - start in a narrow band along the round edge it belongs to (measured from the circle, not the square);
 *  - be clearly along its axis over its first GS_DECIDE_PX of travel (|along| >= 2.5 x |across|), and still at the end;
 *  - travel far enough (Back GS_BACK_MIN_DX);
 *  - not be a list scroll (once LVGL scrolls a list, the gesture is the list's) and not jump (a sample more than
 *    GS_JUMP_PX from the previous one is the panel's glitch, not a finger). */

#define GS_DECIDE_PX   24      /* the direction is read over the first 24 px of travel */
#define GS_RATIO_X10   25      /* along >= 2.5 x across */
#define GS_EDGE_BAND   34      /* Back: start within 34 px of the round left edge */
#define GS_BACK_MIN_DX 90
#define GS_TOP_BAND    40      /* Quick Settings pull: start in the top 40 px */
#define GS_JUMP_PX     140     /* one main-loop sample to the next: a finger at 2.5 px/ms over a slow 50 ms frame is 125 px */

enum { GS_DIR_NONE = 0, GS_DIR_RIGHT, GS_DIR_LEFT, GS_DIR_DOWN, GS_DIR_UP, GS_DIR_DIAG };

typedef struct {
    int sx, sy, lx, ly;
    uint32_t t0;
    int dir;          /* the early direction (GS_DIR_*), NONE until GS_DECIDE_PX */
    int jump;         /* a glitch sample was seen */
    int scrolled;     /* LVGL scrolled something with this gesture */
} gs_track_t;

void gs_begin(gs_track_t *g, int x, int y, uint32_t t);
void gs_move(gs_track_t *g, int x, int y);
void gs_note_scroll(gs_track_t *g);                   /* LVGL started scrolling an object under this gesture */

/* x of the round screen's left edge at row y (360 px circle) */
int gs_edge_x(int y);
/* the press may become a Back (in the edge band) */
int gs_back_zone(int x, int y);
/* Back recognised now (moving, or at the release with x, y the last point) */
int gs_is_back(const gs_track_t *g, int x, int y);
/* Home: from y >= home_y, early direction up, at least min_dy up */
int gs_is_home(const gs_track_t *g, int x, int y, int home_y, int min_dy);
/* the Quick Settings pull may follow the finger now (top band, early direction down or not yet decided but steep) */
int gs_pull_ok(const gs_track_t *g, int x, int y);
#endif
