/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Smooth list scrolling: a faster refresh while a list moves, a fling rescaled to it, and a per-gesture cost line
 * (scrollfeel.h). UI thread only. */
#include "scrollfeel.h"
#include "lvgl/src/indev/lv_indev_private.h"
#include "lvgl/src/display/lv_display_private.h"
#include "lvgl/src/misc/lv_timer_private.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

int debug_mode_active(void);

static lv_indev_t *g_in;
static int g_fast, g_scaled, g_log = -1;
static double g_read_t, g_read_dt;     /* the drag's reads: the last one, the mean time between them (ms) */
static double g_pass_t0, g_handler_t1, g_handler_t2;
static struct {
    int on, frames, passes, painted;
    double t0, last_frame, gap_max, refr_t0, redraw_ms, handler_ms, body_ms;
    long px;
} g_st;

static int follow_allowed(void);
/* The drag under the finger. LVGL starts a scroll only once the finger has moved scroll_limit px (a tap's wobble is
 * not a scroll), and from then on moves the list by each read's step: the travel before the start is never applied,
 * so the list sat scroll_limit px (18 on the Disc) behind the finger for the whole drag, the owner's "the scroll
 * doesn't follow the finger". When the scroll starts, the list now catches up with the finger over the next reads
 * (at most half the gap and at least 6 px per read), so it stays glued 1:1 under it. The lag (finger travel minus
 * content travel, away from the list's ends) is measured on every read for the scroll: line. */
static struct {
    int pressed, on, dir, pending, caught;
    lv_point_t pre, a0;             /* LVGL's step sum before the scroll; the finger when it started */
    int32_t f0, s0;                 /* the finger's travel when it started; the content's position at the press */                     /* the content's scroll position at the press (y, or x for a sideways scroll) */
    lv_obj_t *obj;
    int lag_max, lag_n; double lag_sum;
} g_drag;

static double now_ms(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }
static int log_on(void){
    if(g_log < 0) g_log = getenv("DISKOS_M3E_FRAMETIME") != NULL;
    return g_log || debug_mode_active();
}

static void refr_cb(lv_event_t *e){
    if(!g_st.on) return;
    lv_event_code_t c = lv_event_get_code(e);
    if(c == LV_EVENT_REFR_START) g_st.refr_t0 = now_ms();
    else if(c == LV_EVENT_RENDER_START){
        lv_display_t *d = lv_event_get_target(e);
        for(uint32_t i = 0; i < d->inv_p; i++) if(!d->inv_area_joined[i]) g_st.px += lv_area_get_size(&d->inv_areas[i]);
        g_st.painted = 1;
    } else if(c == LV_EVENT_REFR_READY && g_st.refr_t0 > 0){
        double n = now_ms();
        if(g_st.painted){                                      /* a redraw that painted something */
            g_st.painted = 0;
            g_st.redraw_ms += n - g_st.refr_t0;
            if(g_st.last_frame > 0 && n - g_st.last_frame > g_st.gap_max) g_st.gap_max = n - g_st.last_frame;
            g_st.last_frame = n; g_st.frames++;
        }
        g_st.refr_t0 = 0;
    }
}

/* LVGL focuses the object a press lands on (no group: LV_EVENT_FOCUSED all the same), and a button (every list row)
 * carries LV_OBJ_FLAG_SCROLL_ON_FOCUS, so a press on a row the list's edge cuts started an animated scroll that
 * pulled the row into view while the finger dragged the other way: the content moved at about half the finger's speed
 * for a quarter of a second (measured in the preview: 0.6x, a scroll_y_anim on the list during the drag), and a plain
 * tap on such a row jumped the list. The Disc has no keypad or encoder focus to keep in view: the press clears the
 * flag on the object and its parents before LVGL focuses it (the indev's PRESSED comes first). */
static void press_cb(lv_event_t *e){
    (void)e;
    for(lv_obj_t *o = lv_indev_get_active_obj(); o; o = lv_obj_get_parent(o))
        if(lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLL_ON_FOCUS)) lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
}

void scrollfeel_init(lv_indev_t *touch){
    g_in = touch;
    if(touch) lv_indev_add_event_cb(touch, press_cb, LV_EVENT_PRESSED, NULL);
    lv_display_t *d = lv_display_get_default();
    if(!d) return;
    lv_display_add_event_cb(d, refr_cb, LV_EVENT_REFR_START, NULL);
    lv_display_add_event_cb(d, refr_cb, LV_EVENT_RENDER_START, NULL);
    lv_display_add_event_cb(d, refr_cb, LV_EVENT_REFR_READY, NULL);
}

static int fast_allowed(void){   /* DISKOS_SCROLL_FAST=0: the old 33 ms tick, for an A/B (the cost line still logs) */
    static int on = -1;
    if(on < 0){ const char *e = getenv("DISKOS_SCROLL_FAST"); on = !(e && e[0] == '0'); }
    return on;
}
static void set_fast(int fast){
    if(fast && !fast_allowed()) return;
    if(fast == g_fast) return;
    g_fast = fast;
    lv_display_t *d = lv_display_get_default();
    lv_timer_t *rt = d ? lv_display_get_refr_timer(d) : NULL;
    if(rt) lv_timer_set_period(rt, fast ? SF_FAST_MS : LV_DEF_REFR_PERIOD);
    lv_timer_t *at = lv_anim_get_timer();
    if(at) lv_timer_set_period(at, fast ? SF_FAST_MS : LV_DEF_REFR_PERIOD);
    if(g_in){
        lv_indev_set_scroll_throw(g_in, fast ? SF_THROW : SF_THROW_REST);
        lv_timer_t *it = lv_indev_get_read_timer(g_in);              /* a polled touch (the preview's): read as often */
        if(it) lv_timer_set_period(it, fast ? SF_FAST_MS : LV_DEF_REFR_PERIOD);
    }
}

void scrollfeel_pass_start(void){ g_pass_t0 = now_ms(); }
void scrollfeel_handler_start(void){ g_handler_t1 = now_ms(); }

/* After the touch read: the press, the drag and the release are processed here. A list that moves (under the finger or
 * coasting) switches to the fast tick. LVGL measures a drag's speed per read and coasts per animation tick: on the Disc
 * the touch is read on every loop pass (as the panel reports, not on a timer), so a fling that just started has its
 * speed rescaled from "px per read" (the mean time between the drag's reads) to "px per 16 ms tick": it leaves the
 * finger at the finger's own speed. */
static int32_t spos(lv_obj_t *o, int dir){ return dir == LV_DIR_HOR ? lv_obj_get_scroll_x(o) : lv_obj_get_scroll_y(o); }
static void drag_follow(lv_obj_t *so, int pressed){
    if(!pressed){ g_drag.pressed = 0; g_drag.on = 0; g_drag.obj = NULL; return; }
    if(!g_drag.pressed){                                   /* a new press */
        g_drag.pressed = 1; g_drag.on = 0; g_drag.obj = NULL; g_drag.pre.x = g_drag.pre.y = 0;
        g_drag.lag_max = g_drag.lag_n = 0; g_drag.lag_sum = 0; g_drag.caught = 0;
    }
    if(!so){                                               /* before the scroll: LVGL sums every read's step here */
        if(!g_drag.on) g_drag.pre = g_in->pointer.scroll_sum;
        return;
    }
    int hor = g_in->pointer.scroll_dir == LV_DIR_HOR;
    if(!g_drag.on){                                        /* the scroll just started (LVGL restarted scroll_sum at its start) */
        int32_t finger = hor ? g_drag.pre.x + g_in->pointer.vect.x : g_drag.pre.y + g_in->pointer.vect.y;
        int32_t applied = hor ? g_in->pointer.scroll_sum.x : g_in->pointer.scroll_sum.y;
        int32_t lost = finger - applied;
        if(lost > 40) lost = 40;
        if(lost < -40) lost = -40;
        g_drag.on = 1; g_drag.obj = so; g_drag.dir = hor ? LV_DIR_HOR : LV_DIR_VER;
        g_drag.pending = follow_allowed() ? lost : 0;
        g_drag.a0 = g_in->pointer.act_point; g_drag.f0 = finger;
        g_drag.s0 = spos(so, g_drag.dir) + applied;        /* where the content was at the press: scroll_by(d) moves it by -d */
    }
    int32_t f = g_drag.f0 + (hor ? g_in->pointer.act_point.x - g_drag.a0.x : g_in->pointer.act_point.y - g_drag.a0.y);
    if(so != g_drag.obj) return;
    if(g_drag.pending){
        int step = g_drag.pending / 2;
        if(step > -6 && step < 6) step = g_drag.pending > 0 ? (g_drag.pending < 6 ? g_drag.pending : 6)
                                                            : (g_drag.pending > -6 ? g_drag.pending : -6);
        /* only inside the list's range: past an end the elastic pull is LVGL's */
        int32_t room = hor ? (step > 0 ? lv_obj_get_scroll_left(so) : lv_obj_get_scroll_right(so))
                           : (step > 0 ? lv_obj_get_scroll_top(so) : lv_obj_get_scroll_bottom(so));
        if(room < 0) room = 0;
        if(step > room) step = room;
        if(-step > room) step = -room;
        if(step){
            if(hor) lv_obj_scroll_by(so, step, 0, LV_ANIM_OFF); else lv_obj_scroll_by(so, 0, step, LV_ANIM_OFF);
            g_drag.caught += step;
        }
        g_drag.pending = step ? g_drag.pending - step : 0;
    }
    int32_t top = hor ? lv_obj_get_scroll_left(so) : lv_obj_get_scroll_top(so);
    int32_t bot = hor ? lv_obj_get_scroll_right(so) : lv_obj_get_scroll_bottom(so);
    if(top > 0 && bot > 0){                                /* away from the ends: the content should be where the finger is */
        int32_t lag = f - (g_drag.s0 - spos(so, g_drag.dir));
        if(lag < 0) lag = -lag;
        if(lag > g_drag.lag_max) g_drag.lag_max = lag;
        g_drag.lag_sum += lag; g_drag.lag_n++;
    }
}

void scrollfeel_after_read(void){
    if(!g_in) return;
    lv_obj_t *so = lv_indev_get_scroll_obj(g_in);
    int pressed = lv_indev_get_state(g_in) == LV_INDEV_STATE_PRESSED;
    drag_follow(so, pressed);
    int moving = so != NULL;
    double n = now_ms();
    if(pressed){
        g_scaled = 0;
        lv_timer_t *it = lv_indev_get_read_timer(g_in);
        if(it && !it->paused) g_read_dt = it->period;   /* polled: its period */
        else if(g_read_t > 0 && moving){
            double dt = n - g_read_t;
            if(dt > 0 && dt < 200) g_read_dt = g_read_dt > 0 ? g_read_dt * 0.7 + dt * 0.3 : dt;
        }
        g_read_t = n;
    } else g_read_t = 0;
    if(moving && !g_fast) set_fast(1);
    if(moving && !pressed && !g_scaled && g_in->scroll_throw_anim && g_fast){
        g_scaled = 1;
        double k = g_read_dt > 0 ? SF_FAST_MS / g_read_dt : 1.0;
        if(k < 0.25) k = 0.25;
        if(k > 2.0) k = 2.0;
        lv_point_t *v = &g_in->pointer.scroll_throw_vect, *o = &g_in->pointer.scroll_throw_vect_ori;
        v->x = (int32_t)(v->x * k); v->y = (int32_t)(v->y * k);
        o->x = (int32_t)(o->x * k); o->y = (int32_t)(o->y * k);
        g_read_dt = 0;
    }
    if(moving && !g_st.on){
        g_st.on = 1; g_st.frames = g_st.passes = 0; g_st.t0 = now_ms(); g_st.last_frame = 0; g_st.gap_max = 0;
        g_st.redraw_ms = g_st.handler_ms = g_st.body_ms = 0; g_st.px = 0; g_st.painted = 0;
    }
}

void scrollfeel_handler_done(void){ g_handler_t2 = now_ms(); }

void scrollfeel_pass_end(void){
    if(!g_in) return;
    double n = now_ms();
    int moving = lv_indev_get_scroll_obj(g_in) != NULL;
    if(g_st.on){
        g_st.passes++;
        if(g_handler_t1 >= g_pass_t0 && g_handler_t2 >= g_handler_t1){
            g_st.handler_ms += g_handler_t2 - g_handler_t1;
            g_st.body_ms += (g_handler_t1 - g_pass_t0) + (n - g_handler_t2);
        }
    }
    if(moving || lv_indev_get_state(g_in) == LV_INDEV_STATE_PRESSED) return;
    set_fast(0);
    if(!g_st.on) return;
    g_st.on = 0;
    double span = n - g_st.t0;
    if(log_on() && g_st.frames > 1 && span > 0){
        fprintf(stderr, "scroll: %d frames in %.0f ms (%.1f fps), longest gap %.0f ms; redraw %.2f ms, %ld px each; %d loop "
                "passes (LVGL %.2f ms, the rest of the loop %.2f ms each); drag lag max %d px, mean %.1f px over %d reads "
                "(caught up %d px)\n", g_st.frames, span, g_st.frames * 1000.0 / span,
                g_st.gap_max, g_st.redraw_ms / g_st.frames, g_st.px / g_st.frames, g_st.passes,
                g_st.passes ? g_st.handler_ms / g_st.passes : 0, g_st.passes ? g_st.body_ms / g_st.passes : 0,
                g_drag.lag_max, g_drag.lag_n ? g_drag.lag_sum / g_drag.lag_n : 0.0, g_drag.lag_n, g_drag.caught);
        fflush(stderr);
    }
}

/* DISKOS_SCROLL_FOLLOW=0: no catch-up (the 1.0.4 behaviour), for an A/B of the lag figure */
static int follow_allowed(void){
    static int on = -1;
    if(on < 0){ const char *e = getenv("DISKOS_SCROLL_FOLLOW"); on = !(e && e[0] == '0'); }
    return on;
}
