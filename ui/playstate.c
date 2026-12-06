/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "playstate.h"
#include <stdio.h>

void playstate_reset(playstate_t *ps){ ps->last_pos_ms = -1; ps->change_tick = 0; }

int playstate_playing(playstate_t *ps, int have_track, long position_ms,
                      unsigned now_tick, unsigned grace_ms, unsigned max_adv_ms){
    if(!have_track){ ps->last_pos_ms = -1; return 0; }
    if(ps->last_pos_ms < 0){
        /* First observation: seed the baseline as FRESH (matches the original heuristic - a track
         * present at pos>0 reads playing within the grace window, self-correcting to paused if it
         * never advances). We deliberately do NOT report a startup "paused" here: g_playing feeds
         * autorouting, and a false-paused makes it skip the pause/resume and latch the route without
         * retry - worse than the transient boot-paused false-positive. Distinguishing a true UNKNOWN
         * belongs with the routing rework (a 3-state model), not here. */
        ps->last_pos_ms = position_ms;
        ps->change_tick = now_tick;
    } else if(position_ms != ps->last_pos_ms){
        long delta = position_ms - ps->last_pos_ms;
        ps->last_pos_ms = position_ms;
        /* Only a FORWARD advance consistent with playback refreshes the "advancing" timestamp. A
         * backward jump (rewind/restart) never does (an improvement over the original, which refreshed
         * on ANY change); and when max_adv_ms is set, a large forward jump (a paused seek/scrub) is a
         * SEEK, not playback. max_adv_ms==0 disables the upper bound (any positive change counts - the
         * original behavior; the bound is device-tunable). */
        if(delta > 0 && (max_adv_ms == 0 || (unsigned long)delta <= max_adv_ms))
            ps->change_tick = now_tick;
    }
    return (position_ms > 0 && (unsigned)(now_tick - ps->change_tick) < grace_ms);
}

void playstate_seek_sent(playstate_seek_t *s, unsigned now, unsigned pos_seq,
                         int was_playing){
    *s = (playstate_seek_t){ .active = !!was_playing,
                            .sent_tick = now, .pos_seq = pos_seq };
}

int playstate_seek_playing(playstate_t *ps, playstate_seek_t *s,
                           int have_track, long position_ms, unsigned pos_seq,
                           unsigned now, unsigned grace_ms, unsigned max_adv_ms){
    if(!have_track || (unsigned)(now - s->sent_tick) >= 4000 ||
       (s->landed && (unsigned)(now - s->landing_tick) >= 2500))
        s->active = 0;
    if(s->active && pos_seq != s->pos_seq){
        s->pos_seq = pos_seq;
        if(!s->landed){
            s->landed = 1;
            s->landing_tick = now;
            ps->last_pos_ms = position_ms;
        } else {
            s->active = 0;
        }
    }
    int playing = playstate_playing(ps, have_track, position_ms, now,
                                    grace_ms, max_adv_ms);
    return s->active ? 1 : playing;
}

/* ---- what the play key shows ---- */
void ppt_init(pptruth_t *t){
    t->hint = t->rep = -1;
    t->hint_at = t->serial = t->rep_until = t->rep_serial = 0;
}
void ppt_toggle(pptruth_t *t, int shown, unsigned now, unsigned a2_serial){
    t->hint = !shown; t->hint_at = now; t->serial = a2_serial; t->rep = -1;
}
int ppt_effective(pptruth_t *t, int inferred, unsigned now, int a2_valid, unsigned a2_serial, int a2_state){
    int known = a2_valid && a2_state >= 0 && a2_state <= 2, said = a2_state == 0;
    if(t->hint >= 0){
        if(known && a2_serial != t->serial){
            if(said == t->hint || now - t->hint_at >= PPT_DISAGREE_MS){
                /* the player's word: a confirmation at once, a contradiction once it had time to act */
                t->rep = said; t->rep_serial = a2_serial; t->rep_until = now + PPT_REPORT_MS; t->hint = -1;
            } else t->serial = a2_serial;   /* too early to contradict: sent before the player acted; only a newer one counts */
        }
        if(t->hint >= 0){
            if(now - t->hint_at < PPT_HINT_MS) return t->hint;
            t->hint = -1;
        }
    }
    if(t->rep >= 0){
        if(known && a2_serial != t->rep_serial){ t->rep = said; t->rep_serial = a2_serial; t->rep_until = now + PPT_REPORT_MS; }
        if(inferred == t->rep || (int)(now - t->rep_until) >= 0) t->rep = -1;
        else return t->rep;
    }
    return inferred;
}

/* ---- a song that is loading ---- */
int loadvis_step(loadvis_t *v, int pending, unsigned now){
    if(pending && !v->pending) v->since = now;
    v->pending = pending;
    if(!v->shown){
        if(pending && now - v->since >= LOAD_DELAY_MS){ v->shown = 1; v->shown_at = now; }
    } else if(!pending && now - v->shown_at >= LOAD_MIN_MS) v->shown = 0;
    return v->shown;
}
void fa_begin(firstaudio_t *f, const fa_obs *pre, int was_playing){
    f->active = 1;
    f->token0 = pre->token;
    f->pos0 = pre->have_track ? pre->pos_ms : -1;
    f->moved = !pre->have_track || !was_playing;   /* nothing was coming out: any audio now is the new song's */
    f->have_last = 0;
    f->last_seq = pre->pos_seq;
    f->last_pos = 0;
    f->song_new = 0; f->song_seen = 0;
}
int fa_step(firstaudio_t *f, const fa_obs *o){
    if(!f->active || !o->have_track) return 0;
    if(o->token != f->token0){                                                           /* another track (or the same, loaded again) */
        f->token0 = o->token; f->moved = 1; f->have_last = 0;
        if(!f->song_seen){ f->song_seen = 1; f->song_new = 1; }
    }
    if(o->pos_seq == f->last_seq) return 0;                                              /* no fresh position frame */
    f->last_seq = o->pos_seq;
    long p = o->pos_ms;
    if(!f->moved && f->pos0 >= 0 && p < f->pos0 - 1500){ f->moved = 1; f->have_last = 0; }   /* the song started again */
    if(f->moved && (f->have_last ? (p > f->last_pos && p - f->last_pos <= 3000) : (p > 0 && p <= 3000))){
        f->active = 0;
        return 1;
    }
    f->last_pos = p; f->have_last = 1;
    return 0;
}

int play_split_line(char *buf, unsigned cap, const char *kind, const play_split_t *s){
    if(!buf || !cap) return 0;
    char song[48] = "song report not seen", cover[48] = "", audio[48] = "no audio yet";
    if(s->song) snprintf(song, sizeof song, "song reported %u ms (+%u)", s->song, s->sent && s->song >= s->sent ? s->song - s->sent : s->song);
    if(s->cover) snprintf(cover, sizeof cover, ", cover asked %u ms", s->cover);
    if(s->audio) snprintf(audio, sizeof audio, "first audio %u ms (+%u)", s->audio,
                          s->song && s->audio >= s->song ? s->audio - s->song : s->sent && s->audio >= s->sent ? s->audio - s->sent : s->audio);
    int n = snprintf(buf, cap, "play: split (%s): tap 0, sent %u ms%s, %s%s, %s", kind && kind[0] ? kind : "play", s->sent,
                     s->preamble ? " (after 0666/0657)" : "", song, cover, audio);
    return n < 0 ? 0 : (unsigned)n >= cap ? (int)cap - 1 : n;
}
