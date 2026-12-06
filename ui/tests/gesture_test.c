/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* gesture.c: the edge swipes (Back, Home, Quick Settings pull) against recorded-style touch paths. Each path is the
 * points the main loop sees (one per loop pass, about 16-40 ms apart on the Disc), press first, release last. */
#include "gesture.h"
#include <stdio.h>

static int fails;
#define CHECK(c, name) do{ if(!(c)){ fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, name); fails++; } }while(0)

typedef struct { int x, y; } pt;
/* replays a path; scroll_at: the index from which LVGL scrolls a list (-1 never); returns the tracker at the release */
static gs_track_t run(const pt *p, int n, int scroll_at, int *back_mid){
    gs_track_t g;
    gs_begin(&g, p[0].x, p[0].y, 0);
    if(back_mid) *back_mid = 0;
    for(int i = 1; i < n; i++){
        gs_move(&g, p[i].x, p[i].y);
        if(scroll_at >= 0 && i >= scroll_at && !(back_mid && *back_mid)) gs_note_scroll(&g);
        if(back_mid && !*back_mid && gs_is_back(&g, p[i].x, p[i].y)) *back_mid = i;
    }
    return g;
}
#define N(a) (int)(sizeof a / sizeof a[0])

int main(void){
    /* the round edge */
    CHECK(gs_edge_x(180) == 0 && gs_edge_x(0) == 180 && gs_edge_x(360) == 180, "edge at the middle / poles");
    CHECK(gs_edge_x(60) == 46, "edge 120 px above the middle");
    CHECK(gs_back_zone(10, 180) && !gs_back_zone(40, 180) && gs_back_zone(60, 60) && !gs_back_zone(90, 60), "back zone follows the circle");

    /* 1. a real Back: from the edge at mid height, straight right, 200 px in ~180 ms */
    const pt back[] = {{6,182},{14,182},{30,183},{58,184},{96,185},{140,186},{180,186},{206,187}};
    int mid; gs_track_t g = run(back, N(back), -1, &mid);
    CHECK(gs_is_back(&g, 206, 187), "a straight edge swipe is Back");
    CHECK(mid > 0 && mid < N(back) - 1, "recognised before the release (the list lets go)");

    /* 2. a slower Back higher up the curve (the edge is at x 46 at y 60) with a little drift */
    const pt back2[] = {{52,70},{60,71},{76,74},{100,78},{126,82},{150,86}};
    g = run(back2, N(back2), -1, NULL);
    CHECK(gs_is_back(&g, 150, 86), "edge swipe on the upper curve, 16 px drift over 98 px");

    /* 3. the owner's log: a thumb scroll near the left edge, mostly down then pulled right at the end */
    const pt scroll1[] = {{11,140},{13,150},{16,166},{20,188},{28,212},{60,226},{140,232},{240,236},{329,240}};
    g = run(scroll1, N(scroll1), 3, NULL);
    CHECK(!gs_is_back(&g, 329, 240), "a vertical scroll from the edge ending sideways is not Back");
    CHECK(g.dir == GS_DIR_DOWN, "its early direction is down");

    /* 4. the same scroll even if LVGL never scrolled (a short list): the early direction alone refuses it */
    g = run(scroll1, N(scroll1), -1, NULL);
    CHECK(!gs_is_back(&g, 329, 240), "early direction refuses it without a scroll too");

    /* 5. "TAP x=0 y=155" then "dx=318 dy=0": the panel's first sample at the glass edge, the finger far right */
    const pt glitch[] = {{0,155},{318,155},{320,140},{321,120},{318,155}};
    g = run(glitch, N(glitch), -1, NULL);
    CHECK(g.jump && !gs_is_back(&g, 318, 155), "a teleport from the edge is a glitch, not Back");

    /* 6. a diagonal flick up-right from the edge (a scroll thrown sideways) */
    const pt diag[] = {{12,230},{24,218},{40,202},{64,180},{96,150},{130,120}};
    g = run(diag, N(diag), 2, NULL);
    CHECK(g.dir == GS_DIR_DIAG && !gs_is_back(&g, 130, 120), "a diagonal flick is not Back");

    /* 7. horizontal first, then vertical (a Back that turned into a scroll): refused at the release */
    const pt turn[] = {{8,180},{40,181},{70,182},{96,200},{100,260},{102,320}};
    g = run(turn, N(turn), -1, NULL);
    CHECK(g.dir == GS_DIR_RIGHT && !gs_is_back(&g, 102, 320), "the end must still be along the axis");

    /* 8. too short */
    const pt shortb[] = {{8,180},{30,180},{60,181},{84,182}};
    g = run(shortb, N(shortb), -1, NULL);
    CHECK(!gs_is_back(&g, 84, 182), "76 px is no Back (90 needed)");

    /* 9. a horizontal swipe from the middle of the screen */
    const pt middle[] = {{120,180},{150,180},{200,181},{260,182}};
    g = run(middle, N(middle), -1, NULL);
    CHECK(!gs_is_back(&g, 260, 182), "not from the edge band");

    /* 10. an edge swipe LVGL already scrolled with (a horizontal carousel took it) */
    g = run(back, N(back), 2, NULL);
    CHECK(!gs_is_back(&g, 206, 187), "a scroll owns the gesture");

    /* Home: from the bottom band, straight up */
    const pt home[] = {{180,336},{181,320},{182,296},{183,262},{184,230}};
    g = run(home, N(home), -1, NULL);
    CHECK(gs_is_home(&g, 184, 230, 320, 60), "a straight swipe up from the bottom is Home");
    const pt home_diag[] = {{150,334},{170,316},{196,292},{230,262},{262,236}};
    g = run(home_diag, N(home_diag), -1, NULL);
    CHECK(!gs_is_home(&g, 262, 236, 320, 60), "a diagonal from the bottom is not Home");
    const pt home_mid[] = {{180,250},{180,220},{180,180},{180,140}};
    g = run(home_mid, N(home_mid), -1, NULL);
    CHECK(!gs_is_home(&g, 180, 140, 320, 60), "a scroll up from the middle is not Home");

    /* Quick Settings pull: from the top band, steep down */
    const pt pull[] = {{180,18},{181,32},{182,50},{183,80}};
    gs_begin(&g, pull[0].x, pull[0].y, 0); gs_move(&g, pull[1].x, pull[1].y);
    CHECK(gs_pull_ok(&g, pull[1].x, pull[1].y), "a 14 px steep pull starts the drawer");
    const pt pull_side[] = {{180,20},{200,26},{226,34},{250,44}};
    g = run(pull_side, N(pull_side), -1, NULL);
    CHECK(!gs_pull_ok(&g, 250, 44), "a sideways slide along the top does not pull");
    const pt pull_low[] = {{180,60},{180,80},{180,110}};
    g = run(pull_low, N(pull_low), -1, NULL);
    CHECK(!gs_pull_ok(&g, 180, 110), "a pull must start in the top band");

    if(fails){ fprintf(stderr, "gesture: %d failure(s)\n", fails); return 1; }
    printf("gesture: all checks passed\n");
    return 0;
}
