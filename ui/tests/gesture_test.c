/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* gesture.c: the edge swipes (Back, Home, Quick Settings pull and close, Now Playing's page swipe) against
 * recorded-style touch paths. Each path is the points the main loop sees (one per loop pass, 8-40 ms apart on the
 * Disc), press first, release last. replay() drives gesture.c exactly as main.c's touch loop does: gs_move on every
 * sample, the scroll note while nothing was taken, gs_decide mid-gesture (the take that lets the list go), then
 * gs_decide at the release with the take known. */
#include "gesture.h"
#include <math.h>
#include <stdio.h>

static int fails, checks;
#define CHECK(c, name) do{ checks++; if(!(c)){ fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, name); fails++; } }while(0)

typedef struct { int x, y; } pt;
typedef struct { int action, took, took_at; gs_track_t g; } result;

/* scroll_at: the sample index from which something scrolls under the finger (-1 never); step_ms: time per sample;
 * np: Now Playing; home_ok / edge: the press began where Home / a slow edge Back may apply (main.c's nav_press_ok and
 * edge_back, which the press sets from gs_back_zone) */
static result replay_ex(const pt *p, int n, int scroll_at, int step_ms, int np, int home_ok){
    result r = { 0 };
    gs_begin(&r.g, p[0].x, p[0].y, 1000);
    int edge = gs_back_zone(p[0].x, p[0].y);
    uint32_t t = 1000;
    for(int i = 1; i < n; i++){
        t += step_ms;
        gs_move(&r.g, p[i].x, p[i].y);
        if(!r.took && scroll_at >= 0 && i >= scroll_at) gs_note_scroll(&r.g);
        if(r.g.scrolled || r.g.jump || (r.g.dir != GS_DIR_NONE && r.g.dir != GS_DIR_RIGHT)) edge = 0;   /* main.c clears edge_back */
        if(!r.took && !np && i < n - 1){
            gs_ctx_t c = { .np = 0, .home_ok = home_ok, .back_ok = edge, .slow_ok = edge, .took = 0, .min_dy = 60 };
            int a = gs_decide(&r.g, &c, p[i].x, p[i].y, t, 0);
            if(a == GS_BACK || a == GS_HOME){ r.took = a; r.took_at = i; }
        }
    }
    gs_ctx_t c = { .np = np, .home_ok = home_ok, .back_ok = 1, .slow_ok = edge, .took = r.took != 0, .min_dy = 60 };
    r.action = gs_decide(&r.g, &c, p[n - 1].x, p[n - 1].y, t, 1);
    return r;
}
static result replay(const pt *p, int n, int scroll_at, int step_ms){ return replay_ex(p, n, scroll_at, step_ms, 0, 1); }
#define N(a) (int)(sizeof a / sizeof a[0])

/* A thumb following the round left edge between two rows: x = the edge + off (+ a curl to the right that grows to
 * curl px at the end), sampled every px_step px of y. */
static int rim_path(pt *out, int y0, int y1, int off, int curl, int px_step){
    int n = 0, dir = y1 > y0 ? 1 : -1, len = dir * (y1 - y0);
    for(int d = 0; d <= len && n < 400; d += px_step){
        int y = y0 + dir * d;
        out[n].x = gs_edge_x(y) + off + curl * d / (len ? len : 1);
        out[n].y = y; n++;
    }
    if(out[n - 1].y != y1){ out[n].x = gs_edge_x(y1) + off + curl; out[n].y = y1; n++; }
    return n;
}

int main(void){
    /* the round edge */
    CHECK(gs_edge_x(180) == 0 && gs_edge_x(0) == 180 && gs_edge_x(360) == 180, "edge at the middle / poles");
    CHECK(gs_edge_x(60) == 46, "edge 120 px above the middle");
    CHECK(gs_back_zone(10, 180) && !gs_back_zone(40, 180) && gs_back_zone(60, 60) && !gs_back_zone(90, 60), "back zone follows the circle");
    CHECK(gs_home_zone(180, 350) && gs_home_zone(172, 354) && !gs_home_zone(205, 322) && !gs_home_zone(100, 340) &&
          !gs_home_zone(180, 330), "home zone: 24 px from the bottom rim, x 120..240");
    CHECK(gs_top_zone(180, 10) && !gs_top_zone(180, 30) && !gs_top_zone(80, 30), "top zone: 24 px from the top rim, middle");

    /* 1. a real Back: from the edge at mid height, straight right, 200 px in ~180 ms */
    const pt back[] = {{6,182},{14,182},{30,183},{58,184},{96,185},{140,186},{180,186},{206,187}};
    result r = replay(back, N(back), -1, 25);
    CHECK(r.action == GS_BACK, "a straight edge swipe is Back");
    CHECK(r.took == GS_BACK && r.took_at < N(back) - 1, "recognised before the release (the list lets go)");

    /* 2. a slower Back higher up the curve (the edge is at x 46 at y 60) with a little drift */
    const pt back2[] = {{52,70},{60,71},{76,74},{100,78},{126,82},{150,86}};
    r = replay(back2, N(back2), -1, 40);
    CHECK(r.action == GS_BACK, "edge swipe on the upper curve, 16 px drift over 98 px");

    /* 3. the 1.0.3 log: a thumb scroll near the left edge, mostly down then pulled right at the end */
    const pt scroll1[] = {{11,140},{13,150},{16,166},{20,188},{28,212},{60,226},{140,232},{240,236},{329,240}};
    r = replay(scroll1, N(scroll1), 3, 20);
    CHECK(r.action == GS_NONE && r.g.dir == GS_DIR_DOWN, "a vertical scroll from the edge ending sideways is not Back");
    r = replay(scroll1, N(scroll1), -1, 20);
    CHECK(r.action == GS_NONE, "early direction refuses it without a scroll too");

    /* 4. "TAP x=0 y=155" then "dx=318 dy=0": the panel's first sample at the glass edge, the finger far right */
    const pt glitch[] = {{0,155},{318,155},{320,140},{321,120},{318,155}};
    r = replay(glitch, N(glitch), -1, 25);
    CHECK(r.g.jump && r.action == GS_NONE, "a teleport from the edge is a glitch, not Back");

    /* 5. a diagonal flick up-right from the edge (a scroll thrown sideways) */
    const pt diag[] = {{12,230},{24,218},{40,202},{64,180},{96,150},{130,120}};
    r = replay(diag, N(diag), 2, 20);
    CHECK(r.g.dir == GS_DIR_DIAG && r.action == GS_NONE, "a diagonal flick is not Back");

    /* 6. horizontal first, then vertical (a Back that turned into a scroll): refused (the take waits for 90 px) */
    const pt turn[] = {{8,180},{40,181},{70,182},{80,200},{84,260},{86,320}};
    r = replay(turn, N(turn), -1, 25);
    CHECK(r.action == GS_NONE, "the end must still be along the axis");

    /* 7. too short; 8. not from the edge band; 9. a scroll took it first */
    const pt shortb[] = {{8,180},{30,180},{60,181},{84,182}};
    r = replay(shortb, N(shortb), -1, 25);
    CHECK(r.action == GS_NONE, "76 px is no Back (90 needed)");
    const pt middle[] = {{120,180},{150,180},{200,181},{260,182}};
    r = replay(middle, N(middle), -1, 25);
    CHECK(r.action == GS_NONE, "not from the edge band");
    r = replay(back, N(back), 2, 25);
    CHECK(r.action == GS_NONE, "a scroll owns the gesture");

    /* 10. a right swipe whose first 30 px were a third vertical, then flattened: refused by the first-30 rule */
    const pt bent[] = {{10,170},{22,179},{34,187},{70,189},{120,190},{180,191}};
    r = replay(bent, N(bent), -1, 25);
    CHECK(r.action == GS_NONE, "first 30 px not horizontal enough");

    /* 11. down 70 px, back up 70 px, then right: the end points look horizontal, the path is not */
    const pt zig[] = {{8,180},{40,184},{50,220},{56,250},{60,220},{70,184},{120,182},{200,181}};
    r = replay(zig, N(zig), -1, 25);
    CHECK(r.action == GS_NONE, "a path that wandered vertically is not Back");

    /* 12. the owner's report on 1.0.4: scrolling UP the list (the finger moves DOWN the screen) near the left edge.
     * Below the middle the circle's edge curves right, so a thumb following it drifts right. Every offset into the
     * band, every curl at the end, every speed (8 to 40 ms a sample, 4 to 30 px a sample), with and without a list
     * scroll: never Back, never Home. */
    {
        static const int offs[] = { 0, 4, 10, 20, 30 }, curls[] = { 0, 40, 120, 220 }, steps[] = { 4, 8, 15, 30 },
                         ms[] = { 8, 16, 33, 40 };
        int bad = 0, cases = 0;
        for(unsigned a = 0; a < 5; a++) for(unsigned b = 0; b < 4; b++) for(unsigned c = 0; c < 4; c++)
            for(unsigned d = 0; d < 4; d++) for(int sc = -1; sc <= 2; sc += 3){
                pt path[420];
                int n = rim_path(path, 120, 300, offs[a], curls[b], steps[c]);
                result rr = replay(path, n, sc, ms[d]);
                cases++;
                if(rr.action != GS_NONE || rr.took){ bad++; if(bad < 5) fprintf(stderr, "  down off=%d curl=%d step=%d ms=%d scroll=%d -> %d\n", offs[a], curls[b], steps[c], ms[d], sc, rr.action); }
                n = rim_path(path, 300, 120, offs[a], curls[b], steps[c]);   /* and scrolling DOWN the list */
                rr = replay(path, n, sc, ms[d]);
                cases++;
                if(rr.action != GS_NONE || rr.took){ bad++; if(bad < 5) fprintf(stderr, "  up off=%d curl=%d step=%d ms=%d scroll=%d -> %d\n", offs[a], curls[b], steps[c], ms[d], sc, rr.action); }
            }
        CHECK(bad == 0, "left-rim drags (y 120 <-> 300, 640 variants) are never a navigation");
        CHECK(cases == 1280, "all rim variants ran");
    }
    /* 13. a short thumb scroll from the lower left edge that curls hard right at the end (the shape a thumb's arc
     * makes): down 60, then 140 right */
    const pt curl[] = {{20,230},{22,250},{26,270},{36,285},{70,292},{120,296},{170,298}};
    r = replay(curl, N(curl), -1, 16);
    CHECK(r.action == GS_NONE, "a thumb arc down then right is not Back");
    r = replay(curl, N(curl), 2, 16);
    CHECK(r.action == GS_NONE, "... nor with the list scrolling");

    /* Home: from the bottom band (24 px from the rim, middle), a fast straight flick up, nothing scrolled */
    const pt home[] = {{180,350},{181,334},{182,310},{183,276},{184,240}};
    r = replay(home, N(home), -1, 25);
    CHECK(r.action == GS_HOME, "a straight flick up from the bottom rim is Home");
    r = replay(home, N(home), -1, 160);
    CHECK(r.action == GS_NONE, "the same, slow (640 ms): not Home");
    r = replay(home, N(home), 2, 25);
    CHECK(r.action == GS_NONE, "a list scrolled under it: not Home");
    /* the owner's two Home misfires on 1.0.4 (disc-boot3.log): a thumb scroll pushed up from low on the screen, the list
     * scrolling ("scroll:" right after each) */
    const pt own1[] = {{172,354},{172,346},{173,334},{174,316},{176,292},{178,262},{180,230}};
    r = replay(own1, N(own1), 2, 30);
    CHECK(r.action == GS_NONE && !r.took, "TAP 172,354 pushed up while the list scrolls: no Home");
    const pt own2[] = {{205,322},{205,312},{206,298},{208,276},{210,248},{212,214}};
    r = replay(own2, N(own2), 2, 30);
    CHECK(r.action == GS_NONE && !r.took, "TAP 205,322 pushed up while the list scrolls: no Home");
    r = replay(own2, N(own2), -1, 30);
    CHECK(r.action == GS_NONE && !r.took, "TAP 205,322: outside the Home band even with nothing scrolling");
    /* LVGL starts its scroll at 14 px, before the Home rule could take (60 px): the scroll always wins */
    r = replay(own1, N(own1), 1, 16);
    CHECK(r.action == GS_NONE, "a scroll noticed at the first sample wins over Home");
    const pt home_diag[] = {{150,352},{170,334},{196,310},{230,280},{262,254}};
    r = replay(home_diag, N(home_diag), -1, 25);
    CHECK(r.action == GS_NONE, "a diagonal from the bottom is not Home");
    const pt home_mid[] = {{180,250},{180,220},{180,180},{180,140}};
    r = replay(home_mid, N(home_mid), -1, 25);
    CHECK(r.action == GS_NONE, "a scroll up from the middle is not Home");
    const pt home_side[] = {{100,340},{100,320},{101,290},{102,250}};
    r = replay(home_side, N(home_side), -1, 25);
    CHECK(r.action == GS_NONE, "from the lower left curve is not Home");
    r = replay_ex(home, N(home), -1, 25, 0, 0);
    CHECK(r.action == GS_NONE, "Home only where the screen allows it");

    /* Now Playing: a long straight slide; right = Back, left = the hub; never after a scroll */
    const pt npr[] = {{60,200},{90,201},{130,202},{180,204},{230,205}};
    r = replay_ex(npr, N(npr), -1, 30, 1, 1);
    CHECK(r.action == GS_BACK, "Now Playing: right slide is Back");
    const pt npl[] = {{300,200},{270,201},{230,202},{180,204},{130,205}};
    r = replay_ex(npl, N(npl), -1, 30, 1, 1);
    CHECK(r.action == GS_HUB, "Now Playing: left slide opens the hub");
    const pt npcurve[] = {{60,200},{80,230},{110,260},{150,280},{200,286}};
    r = replay_ex(npcurve, N(npcurve), -1, 30, 1, 1);
    CHECK(r.action == GS_NONE, "Now Playing: a seek along the ring is no page swipe");

    /* Quick Settings pull: from the top band, steep down */
    gs_track_t g;
    const pt pull[] = {{180,12},{181,26},{182,50},{183,80}};
    gs_begin(&g, pull[0].x, pull[0].y, 0); gs_move(&g, pull[1].x, pull[1].y);
    CHECK(gs_pull_ok(&g, pull[1].x, pull[1].y), "a 14 px steep pull starts the drawer");
    gs_move(&g, pull[2].x, pull[2].y); gs_move(&g, pull[3].x, pull[3].y);
    CHECK(gs_pull_open(&g, 183, 80, 200, 60, 1), "a quick 68 px pull opens it");
    gs_note_scroll(&g);
    CHECK(!gs_pull_open(&g, 183, 80, 200, 60, 1) && !gs_pull_ok(&g, 183, 80), "never after a scroll");
    const pt pull_side[] = {{180,12},{200,18},{226,26},{250,36}};
    result rs = replay(pull_side, N(pull_side), -1, 25);
    CHECK(!gs_pull_ok(&rs.g, 250, 36), "a sideways slide along the top does not pull");
    const pt pull_low[] = {{180,36},{180,60},{180,110}};
    rs = replay(pull_low, N(pull_low), -1, 25);
    CHECK(!gs_pull_ok(&rs.g, 180, 110) && !gs_pull_open(&rs.g, 180, 110, 1050, 60, 0), "a pull must start within 24 px of the top rim");
    const pt pull_corner[] = {{90,30},{92,50},{94,80},{96,120}};
    rs = replay(pull_corner, N(pull_corner), -1, 25);
    CHECK(!gs_pull_ok(&rs.g, 96, 120), "not from the upper left curve");

    /* Quick Settings close: a swipe up, not after a scroll */
    const pt qsc[] = {{180,250},{180,230},{181,200},{182,160}};
    rs = replay_ex(qsc, N(qsc), -1, 25, 0, 0);
    CHECK(gs_qs_close(&rs.g, 182, 160, 1075, 60), "a swipe up closes Quick Settings");
    rs = replay_ex(qsc, N(qsc), 1, 25, 0, 0);
    CHECK(!gs_qs_close(&rs.g, 182, 160, 1075, 60), "a scroll inside it does not");

    if(fails){ fprintf(stderr, "gesture: %d of %d checks failed\n", fails, checks); return 1; }
    printf("gesture: all %d checks passed\n", checks);
    return 0;
}
