/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "gesture.h"
#include <math.h>

static int iabs(int v){ return v < 0 ? -v : v; }
static int steep(int along, int across){ return along * 10 >= GS_RATIO_X10 * iabs(across); }

void gs_begin(gs_track_t *g, int x, int y, uint32_t t){
    g->sx = g->lx = x; g->sy = g->ly = y; g->t0 = t;
    g->dir = GS_DIR_NONE; g->jump = 0; g->scrolled = 0;
}

void gs_move(gs_track_t *g, int x, int y){
    if(iabs(x - g->lx) > GS_JUMP_PX || iabs(y - g->ly) > GS_JUMP_PX) g->jump = 1;
    g->lx = x; g->ly = y;
    if(g->dir != GS_DIR_NONE) return;
    int dx = x - g->sx, dy = y - g->sy;
    if(iabs(dx) < GS_DECIDE_PX && iabs(dy) < GS_DECIDE_PX) return;
    if(steep(iabs(dx), dy))      g->dir = dx > 0 ? GS_DIR_RIGHT : GS_DIR_LEFT;
    else if(steep(iabs(dy), dx)) g->dir = dy > 0 ? GS_DIR_DOWN : GS_DIR_UP;
    else                         g->dir = GS_DIR_DIAG;
}

void gs_note_scroll(gs_track_t *g){ g->scrolled = 1; }

int gs_edge_x(int y){
    double d = (double)y - 180.0;
    if(d < -180.0 || d > 180.0) return 180;
    return (int)lround(180.0 - sqrt(180.0 * 180.0 - d * d));
}

int gs_back_zone(int x, int y){
    int e = gs_edge_x(y);
    return x >= e - 8 && x < e + GS_EDGE_BAND;      /* a few px outside the glass still counts (the panel's border) */
}

int gs_is_back(const gs_track_t *g, int x, int y){
    int dx = x - g->sx, dy = y - g->sy;
    return gs_back_zone(g->sx, g->sy) && !g->jump && !g->scrolled && g->dir == GS_DIR_RIGHT &&
           dx >= GS_BACK_MIN_DX && steep(dx, dy);
}

int gs_is_home(const gs_track_t *g, int x, int y, int home_y, int min_dy){
    int dx = x - g->sx, dy = g->sy - y;
    return g->sy >= home_y && !g->jump && g->dir == GS_DIR_UP && dy >= min_dy && steep(dy, dx);
}

int gs_pull_ok(const gs_track_t *g, int x, int y){
    int dx = x - g->sx, dy = y - g->sy;
    if(g->sy >= GS_TOP_BAND || g->jump || g->scrolled) return 0;
    if(g->dir == GS_DIR_DOWN) return 1;
    return g->dir == GS_DIR_NONE && dy >= 12 && steep(dy, dx);
}
