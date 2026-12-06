/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "playgate.h"
#include <stdlib.h>
#include <string.h>

/* the value after "key" and its colon, at a line start */
static const char *field(const char *t, const char *key){
    size_t k = strlen(key);
    for(const char *l = t; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL){
        if(strncmp(l, key, k)) continue;
        const char *p = l + k;
        while(*p == ' ' || *p == '\t') p++;
        if(*p != ':') continue;
        p++;
        while(*p == ' ' || *p == '\t') p++;
        return p;
    }
    return NULL;
}

int pg_parse_status(const char *text, pg_sub_t *out){
    out->running = 0; out->hw_ptr = out->appl_ptr = 0;
    if(!text) return 0;
    const char *s = field(text, "state");
    if(!s){ return 0; }
    out->running = !strncmp(s, "RUNNING", 7);
    const char *h = field(text, "hw_ptr"), *a = field(text, "appl_ptr");
    if(h) out->hw_ptr = strtoul(h, NULL, 10);
    if(a) out->appl_ptr = strtoul(a, NULL, 10);
    return 1;
}

pg_reason_t pg_decide(int ui_playing, int ui_paused, const pg_sub_t *before, int nbefore,
                      const pg_sub_t *after, int nafter, int *which){
    if(which) *which = -1;
    if(ui_playing) return PG_UI;
    if(ui_paused) return PG_IDLE;                         /* the UI's pause wins over a substream left RUNNING */
    if(!before || nbefore <= 0 || !after) return PG_IDLE;
    for(int i = 0; i < nafter; i++){
        if(!after[i].running) continue;
        for(int j = 0; j < nbefore; j++){
            if(strcmp(before[j].path, after[i].path) || !before[j].running) continue;
            if(before[j].hw_ptr != after[i].hw_ptr || before[j].appl_ptr != after[i].appl_ptr){
                if(which) *which = i;
                return PG_PCM;
            }
        }
    }
    return PG_IDLE;
}

const char *pg_reason_name(pg_reason_t r){ return r == PG_UI ? "ui" : r == PG_PCM ? "pcm" : "idle"; }
