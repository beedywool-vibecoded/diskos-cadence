/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "gesture.h"
#include <math.h>

static int iabs(int v){ return v < 0 ? -v : v; }
static int steep(int along, int across){ return along * 10 >= GS_RATIO_X10 * iabs(across); }
static int mostly(long along, long across){ return along > 0 && (across < 0 ? -across : across) * 10 <= GS_ACROSS_X10 * along; }

void gs_begin(gs_track_t *g, int x, int y, uint32_t t){
    g->sx = g->lx = x; g->sy = g->ly = y; g->t0 = t;
    g->dir = GS_DIR_NONE; g->e30 = g->ex = g->ey = 0; g->pathx = g->pathy = 0;
    g->jump = 0; g->scrolled = 0;
}

void gs_move(gs_track_t *g, int x, int y){
    int sdx = x - g->lx, sdy = y - g->ly;
    if(iabs(sdx) > GS_JUMP_PX || iabs(sdy) > GS_JUMP_PX) g->jump = 1;
    g->pathx += iabs(sdx); g->pathy += iabs(sdy);
    g->lx = x; g->ly = y;
    int dx = x - g->sx, dy = y - g->sy;
    if(!g->e30 && (iabs(dx) >= GS_E30_PX || iabs(dy) >= GS_E30_PX)){ g->e30 = 1; g->ex = dx; g->ey = dy; }
    if(g->dir != GS_DIR_NONE) return;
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

static int rim_band(int x, int y){                   /* within GS_RIM_BAND of the circle (or a little outside it) */
    double dx = x - 180.0, dy = y - 180.0, r = sqrt(dx * dx + dy * dy);
    return r >= 180.0 - GS_RIM_BAND && r <= 192.0;
}
int gs_home_zone(int x, int y){ return y > 180 && x >= GS_HOME_X0 && x <= GS_HOME_X1 && rim_band(x, y); }
int gs_top_zone(int x, int y){ return y < 180 && x >= GS_HOME_X0 && x <= GS_HOME_X1 && rim_band(x, y); }

const char *gs_back_why(const gs_track_t *g, int x, int y, uint32_t now, int slow_ok){
    int dx = x - g->sx, dy = y - g->sy;
    if(!gs_back_zone(g->sx, g->sy)) return "start";
    if(g->jump) return "jump";
    if(g->scrolled) return "scrolled";
    if(g->dir != GS_DIR_RIGHT) return "early-dir";
    if(dx < GS_BACK_MIN_DX) return "short";
    if(!g->e30 || !mostly(g->ex, g->ey)) return "first-30";
    if(!steep(dx, dy)) return "end-dir";
    if(!mostly(dx, g->pathy)) return "path-vertical";
    if(now - g->t0 >= GS_BACK_FAST_MS && !slow_ok) return "slow";
    return 0;
}

const char *gs_home_why(const gs_track_t *g, int x, int y, uint32_t now, int min_dy, int took){
    int dx = x - g->sx, up = g->sy - y;
    uint32_t dt = now - g->t0;
    if(min_dy < GS_HOME_MIN_DY) min_dy = GS_HOME_MIN_DY;
    if(!gs_home_zone(g->sx, g->sy)) return "start";
    if(g->jump) return "jump";
    if(g->scrolled) return "scrolled";
    if(g->dir != GS_DIR_UP) return "early-dir";
    if(up < min_dy) return "short";
    if(!g->e30 || !mostly(-g->ey, g->ex)) return "first-30";
    if(!steep(up, dx)) return "end-dir";
    if(!mostly(up, g->pathx)) return "path-sideways";
    if(!took && (dt > GS_HOME_MAX_MS || (long)up * 100 < (long)GS_HOME_SPEED_X100 * (long)dt)) return "slow";
    return 0;
}

int gs_np_nav(const gs_track_t *g, int x, int y, uint32_t now, int slow_ok){
    int dx = x - g->sx, dy = y - g->sy, adx = iabs(dx);
    if(g->jump || g->scrolled || adx < GS_NP_DIST || adx <= 3 * iabs(dy)) return 0;
    if(g->dir != GS_DIR_LEFT && g->dir != GS_DIR_RIGHT) return 0;
    if(!g->e30 || !mostly(iabs(g->ex), g->ey) || !mostly(adx, g->pathy)) return 0;
    if(now - g->t0 >= GS_NP_FAST_MS && !(slow_ok && dx > 0)) return 0;
    return dx > 0 ? 1 : -1;
}

int gs_decide(const gs_track_t *g, const gs_ctx_t *c, int x, int y, uint32_t now, int release){
    if(c->home_ok && !gs_home_why(g, x, y, now, c->min_dy, c->took)) return GS_HOME;
    if(c->np){
        if(!release || !c->back_ok) return GS_NONE;
        int n = gs_np_nav(g, x, y, now, c->slow_ok);
        return n > 0 ? GS_BACK : n < 0 ? GS_HUB : GS_NONE;
    }
    if(c->back_ok && !gs_back_why(g, x, y, now, c->slow_ok || c->took)) return GS_BACK;
    return GS_NONE;
}

int gs_pull_ok(const gs_track_t *g, int x, int y){
    int dx = x - g->sx, dy = y - g->sy;
    if(!gs_top_zone(g->sx, g->sy) || g->jump || g->scrolled) return 0;
    if(g->dir == GS_DIR_DOWN) return mostly(dy, g->pathx);
    return g->dir == GS_DIR_NONE && dy >= 12 && steep(dy, dx);
}

int gs_pull_open(const gs_track_t *g, int x, int y, uint32_t now, int min_dy, int drawer_live){
    int dx = x - g->sx, dy = y - g->sy;
    if(!gs_top_zone(g->sx, g->sy) || g->jump || g->scrolled || g->dir != GS_DIR_DOWN) return 0;
    if(!steep(dy, dx) || !mostly(dy, g->pathx)) return 0;
    if(drawer_live && dy >= 120) return 1;                 /* a slow pull past a third of the screen */
    return dy >= min_dy && now - g->t0 < 700;
}

int gs_qs_close(const gs_track_t *g, int x, int y, uint32_t now, int min_dy){
    int dx = x - g->sx, up = g->sy - y;
    return !g->jump && !g->scrolled && g->dir == GS_DIR_UP && up >= min_dy && up > 2 * iabs(dx) &&
           now - g->t0 < 700;
}
