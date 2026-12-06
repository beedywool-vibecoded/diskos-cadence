/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* playgate.c: is sound really playing (the update Install gate and the automatic download gate)? */
#include "playgate.h"
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c) do{ if(!(c)){ fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } }while(0)

static const char *RUN_A =
    "state: RUNNING\nowner_pid   : 812\ntrigger_time: 1234.567\ntstamp      : 1240.1\ndelay       : 4096\n"
    "avail       : 0\navail_max   : 2048\n-----\nhw_ptr      : 1048576\nappl_ptr    : 1052672\n";
static const char *RUN_B =       /* 200 ms later at 44.1 kHz: both pointers moved */
    "state: RUNNING\nowner_pid   : 812\ntrigger_time: 1234.567\ntstamp      : 1240.3\ndelay       : 4096\n"
    "avail       : 0\navail_max   : 2048\n-----\nhw_ptr      : 1057396\nappl_ptr    : 1061492\n";
static const char *PAUSED = "state: PAUSED\nowner_pid   : 812\n-----\nhw_ptr      : 1048576\nappl_ptr    : 1052672\n";
static const char *CLOSED = "closed\n";

static pg_sub_t sub(const char *path, const char *text){
    pg_sub_t s; memset(&s, 0, sizeof s);
    snprintf(s.path, sizeof s.path, "%s", path);
    pg_parse_status(text, &s);
    return s;
}

int main(void){
    const char *P0 = "/proc/asound/card0/pcm0p/sub0/status", *P1 = "/proc/asound/card1/pcm0p/sub0/status";
    pg_sub_t s;
    /* parsing */
    CHECK(pg_parse_status(RUN_A, &s) == 1 && s.running == 1 && s.hw_ptr == 1048576 && s.appl_ptr == 1052672);
    CHECK(pg_parse_status(PAUSED, &s) == 1 && s.running == 0 && s.hw_ptr == 1048576);
    CHECK(pg_parse_status(CLOSED, &s) == 0 && s.running == 0);
    CHECK(pg_parse_status("", &s) == 0);
    CHECK(pg_parse_status("owner_state: RUNNING\n", &s) == 0);          /* only the "state" key */

    pg_sub_t a0 = sub(P0, RUN_A), b0 = sub(P0, RUN_B), a0same = sub(P0, RUN_A), c1 = sub(P1, CLOSED), p0 = sub(P0, PAUSED);
    int w = 99;

    /* the UI says playing: playing, whatever ALSA says */
    CHECK(pg_decide(1, 0, NULL, 0, NULL, 0, &w) == PG_UI && w == -1);
    CHECK(pg_decide(1, 0, &a0, 1, &a0same, 1, &w) == PG_UI);

    /* the Disc's 1.0.3 bug: paused in the UI, the substream left RUNNING (moving or not): not playing */
    CHECK(pg_decide(0, 1, &a0, 1, &a0same, 1, &w) == PG_IDLE);
    CHECK(pg_decide(0, 1, &a0, 1, &b0, 1, &w) == PG_IDLE);              /* a paused player streaming silence */

    /* nothing loaded in the UI: a RUNNING substream counts only when it moves */
    CHECK(pg_decide(0, 0, &a0, 1, &a0same, 1, &w) == PG_IDLE && w == -1);   /* RUNNING but frozen */
    CHECK(pg_decide(0, 0, &a0, 1, &b0, 1, &w) == PG_PCM && w == 0);
    CHECK(pg_decide(0, 0, NULL, 0, &b0, 1, &w) == PG_IDLE);              /* one read: no evidence */
    CHECK(pg_decide(0, 0, &p0, 1, &b0, 1, &w) == PG_IDLE);               /* it was PAUSED before */
    CHECK(pg_decide(0, 0, &a0, 1, &p0, 1, &w) == PG_IDLE);               /* now PAUSED */

    /* several substreams: the moving one is named; matched by path, not by position */
    pg_sub_t before[2] = { c1, a0 }, after[2] = { b0, c1 };
    CHECK(pg_decide(0, 0, before, 2, after, 2, &w) == PG_PCM && w == 0);
    pg_sub_t other = sub(P1, RUN_A), after2[1] = { sub(P1, RUN_B) };
    pg_sub_t before2[1] = { a0 };
    CHECK(pg_decide(0, 0, before2, 1, after2, 1, &w) == PG_IDLE);        /* a different substream: no pair */
    (void)other;

    CHECK(!strcmp(pg_reason_name(PG_UI), "ui") && !strcmp(pg_reason_name(PG_PCM), "pcm") && !strcmp(pg_reason_name(PG_IDLE), "idle"));

    if(fails){ fprintf(stderr, "playgate: %d failure(s)\n", fails); return 1; }
    printf("playgate: all checks passed\n");
    return 0;
}
