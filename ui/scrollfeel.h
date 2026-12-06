/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#ifndef SCROLLFEEL_H
#define SCROLLFEEL_H
#include "lvgl/lvgl.h"
/* Smooth list scrolling (scrollfeel.c), owner report on 1.0.3: "the scrolling isn't smooth at all".
 *
 * LVGL redraws and steps every animation once per LV_DEF_REFR_PERIOD (33 ms: 30 frames a second), and a fling's
 * momentum moves the list by a fixed step per animation tick, whatever time passed. While a list moves under the finger
 * or coasts after it, the display and the animations run every SF_FAST_MS instead (60 a second) and the fling's speed
 * is rescaled to the shorter tick, so it travels as far and as fast in time as before, with twice the frames. At rest
 * everything goes back to 33 ms (no extra work when nothing moves).
 *
 * With DISKOS_M3E_FRAMETIME=1 or Debug Mode, each scroll gesture logs one line:
 *   scroll: 52 frames in 1450 ms (35.9 fps), longest gap 48 ms; redraw 2.10 ms, 81795 px each; 140 loop passes
 *   (LVGL 0.90 ms, the rest of the loop 0.20 ms each); drag lag max 5 px, mean 0.2 px over 40 reads (caught up 11 px)
 * The drag lag is the finger's travel minus the content's, per read while pressed, away from the list's ends.
 *
 * 1.0.5: the list follows the finger 1:1 (scrollfeel.c: the travel before LVGL's scroll_limit is caught up, and a
 * press no longer focuses a half-visible row into view with an animation that fought the drag).
 */
#define SF_FAST_MS 16
#define SF_THROW   5          /* LVGL's per-tick momentum loss at 16 ms (10 % at 33 ms: 1 - 0.9^(16/33) = 5 %) */
#define SF_THROW_REST 10      /* LVGL's default (LV_INDEV_DEF_SCROLL_THROW) */
void scrollfeel_init(lv_indev_t *touch);
/* the main loop: at the top of a pass (pass_start), before the touch read (handler_start), between the read and
 * lv_timer_handler (after_read), after the handler (handler_done), at the end of the pass (pass_end) */
void scrollfeel_pass_start(void);
void scrollfeel_handler_start(void);
void scrollfeel_after_read(void);
void scrollfeel_handler_done(void);
void scrollfeel_pass_end(void);
#endif
