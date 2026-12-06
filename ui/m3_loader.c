/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* The kit's shape loader (@beedywool/kit ShapeLoader.vue, design.md "Shape loader") for the Material theme: on a 700 ms
 * beat the indicator takes the next M3 shape (cookie 9, pentagon, pill, sunny, cookie 4, oval) and turns 140 degrees
 * further on the kit's 650 ms spring, (0.34, 1.56, 0.64, 1). The first turn comes 20 ms after it appears. Large: a 48 px
 * box with a 38 px shape; small: 20 px with 18 px. Plain: the shape in primary; contained: on a primary-container
 * circle in on-primary-container. With Animations off it stays on its first shape, still.
 *
 * Cost: one A8 image of the shape's size, filled again only while the turn moves (about 20 frames a beat; a 38 px
 * fill is a few hundred edge tests per row band) and the object's own area is all that is redrawn. While the screen
 * is off the beat stops. */
#include "m3_loader.h"
#include "screens.h"
#include "system.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "m3_loader_shapes.inc"
#include "m3_loader_geom.h"
#define NSHAPES ((int)(sizeof LOADER_PATHS / sizeof LOADER_PATHS[0]))
#define STEP_MS 700
#define TURN_DEG 140
#define SPRING_MS 650
#define SUB 4                                    /* sub-scanlines per pixel row */

/* the shapes flattened once, in the 100-unit box, each moved so its area centroid is the box's centre (50, 50): the
 * turn is about that point, so the shape's visual centre stays still at every angle (the pentagon's centroid is 3.7
 * units below its box centre: turned about the box centre it circled 1.4 px around the key's centre). g_reach is the
 * farthest point from the centre over all shapes (the oval's tips: 57.8 units), which sizes the image so no angle clips. */
static poly_t g_poly[NSHAPES];
static int g_poly_ok;
static float g_reach = 50.f;

int m3_loader_side(int glyph){ return m3g_side(g_reach, glyph); }
static int polys(void){
    if(!g_poly_ok){
        g_poly_ok = -1;
        for(int i = 0; i < NSHAPES; i++) if(!flatten(LOADER_PATHS[i], &g_poly[i], &g_reach)) return 0;
        g_poly_ok = 1;
    }
    return g_poly_ok == 1;
}

/* fill shape `s` turned by `deg` into the A8 buffer: SUB sub-scanlines a row, exact horizontal coverage at the ends */
static void raster(lv_draw_buf_t *buf, int glyph, int s, float deg){
    int w = buf->header.w, h = buf->header.h, stride = buf->header.stride;
    memset(buf->data, 0, (size_t)stride * h);
    const poly_t *pl = &g_poly[s];
    float a = deg * 3.14159265f / 180.0f, co = cosf(a), si = sinf(a), k = glyph / 100.0f;
    float ox = w / 2.0f, oy = h / 2.0f;
    float px[512], py[512];
    int n = pl->n < 512 ? pl->n : 512;
    for(int i = 0; i < n; i++){
        float x = pl->xy[i * 2] - 50, y = pl->xy[i * 2 + 1] - 50;
        px[i] = ox + (x * co - y * si) * k;
        py[i] = oy + (x * si + y * co) * k;
    }
    float acc[64], xs[64];
    if(w > 64) return;
    for(int row = 0; row < h; row++){
        memset(acc, 0, sizeof(float) * w);
        for(int sub = 0; sub < SUB; sub++){
            float y = row + (sub + 0.5f) / SUB;
            int m = 0;
            for(int i = 0, j = n - 1; i < n && m < 64; j = i++){
                float y0 = py[j], y1 = py[i];
                if((y0 <= y) == (y1 <= y)) continue;
                xs[m++] = px[j] + (y - y0) * (px[i] - px[j]) / (y1 - y0);
            }
            for(int i = 1; i < m; i++){ float v = xs[i]; int j = i - 1; while(j >= 0 && xs[j] > v){ xs[j + 1] = xs[j]; j--; } xs[j + 1] = v; }
            for(int i = 0; i + 1 < m; i += 2){
                float x0 = xs[i] < 0 ? 0 : xs[i], x1 = xs[i + 1] > w ? w : xs[i + 1];
                if(x1 <= x0) continue;
                int c0 = (int)x0, c1 = (int)x1;
                if(c0 == c1){ acc[c0] += (x1 - x0) / SUB; continue; }
                acc[c0] += (c0 + 1 - x0) / SUB;
                for(int c = c0 + 1; c < c1; c++) acc[c] += 1.0f / SUB;
                if(c1 < w) acc[c1] += (x1 - c1) / SUB;
            }
        }
        uint8_t *o = buf->data + row * stride;
        for(int c = 0; c < w; c++){ float v = acc[c] * 255.0f + 0.5f; o[c] = v >= 255 ? 255 : (uint8_t)v; }
    }
}

typedef struct {
    lv_obj_t *img;
    lv_draw_buf_t *buf;
    lv_timer_t *beat;
    int glyph, shape, drawn_shape;
    int32_t turn, from;                          /* degrees x 10 */
    int32_t drawn;
} loader_t;

static int32_t spring(const lv_anim_t *a){
    int32_t t = lv_map(a->act_time, 0, a->duration, 0, 1024);
    int32_t step = lv_cubic_bezier(t, 348, 1597, 655, 1024);
    return a->start_value + ((step * (a->end_value - a->start_value)) >> LV_BEZIER_VAL_SHIFT);
}
static void paint(loader_t *l, int32_t turn){
    if(turn == l->drawn && l->shape == l->drawn_shape) return;
    raster(l->buf, l->glyph, l->shape, turn / 10.0f);
    l->drawn = turn; l->drawn_shape = l->shape;
    lv_image_cache_drop(l->buf);
    lv_obj_invalidate(l->img);
}
static void turn_exec(void *var, int32_t v){ loader_t *l = lv_obj_get_user_data(var); if(l) paint(l, v); }
static void beat_cb(lv_timer_t *t){
    loader_t *l = lv_timer_get_user_data(t);
    lv_timer_set_period(t, STEP_MS);
    if(!ui_screen_backlight_on() || !screen_anim_on()) return;
    l->shape = (l->shape + 1) % NSHAPES;
    l->turn = (l->turn + TURN_DEG * 10) % 3600;  /* the spring runs from the last angle on to this one */
    l->from = l->turn - TURN_DEG * 10;
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a, l->img); lv_anim_set_exec_cb(&a, turn_exec);
    lv_anim_set_values(&a, l->from, l->turn); lv_anim_set_duration(&a, SPRING_MS);
    lv_anim_set_path_cb(&a, spring);
    lv_anim_start(&a);
}
static void loader_deleted(lv_event_t *e){
    lv_obj_t *img = lv_event_get_target(e);
    loader_t *l = lv_obj_get_user_data(img);
    if(!l) return;
    lv_anim_delete(img, turn_exec);
    if(l->beat) lv_timer_delete(l->beat);
    lv_obj_set_user_data(img, NULL);
    lv_image_cache_drop(l->buf);
    lv_draw_buf_destroy(l->buf);
    free(l);
}

lv_obj_t *m3_loader_create(lv_obj_t *parent, int small, int contained, lv_color_t fg, lv_color_t bg){
    if(!polys()) return NULL;
    int box = small ? 20 : 48, glyph = small ? 18 : 38, side = m3_loader_side(glyph);
    loader_t *l = calloc(1, sizeof *l);
    if(!l) return NULL;
    l->buf = lv_draw_buf_create(side, side, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO);
    if(!l->buf){ free(l); return NULL; }
    l->glyph = glyph; l->drawn = -1; l->drawn_shape = -1;
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, box, box);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_OVERFLOW_VISIBLE);          /* the oval's tips reach past a small box when turned */
    if(contained){
        lv_obj_set_style_radius(o, box / 2, 0);
        lv_obj_set_style_bg_color(o, bg, 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    }
    l->img = lv_image_create(o);
    lv_obj_remove_flag(l->img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(l->img, l);
    lv_obj_set_style_image_recolor(l->img, fg, 0);
    lv_obj_set_style_image_recolor_opa(l->img, LV_OPA_COVER, 0);
    lv_obj_center(l->img);
    paint(l, 0);
    lv_image_set_src(l->img, l->buf);
    lv_obj_add_event_cb(l->img, loader_deleted, LV_EVENT_DELETE, NULL);
    if(screen_anim_on()) l->beat = lv_timer_create(beat_cb, 20, l);   /* the first turn after 20 ms, then the beat */
    return o;
}

/* LV_ALIGN_CENTER centres in the parent's content box, which its padding moves: the Now Playing play key is a glyph
 * label whose top padding (17 px) centres the play icon, and the loader landed 8.5 px low and 2 px right in it. This
 * centres the loader on the parent's whole box instead (its own border box, the key's visual centre). */
void m3_loader_center(lv_obj_t *o){
    lv_obj_t *p = o ? lv_obj_get_parent(o) : NULL;
    if(!p) return;
    lv_obj_update_layout(p);
    int bw = lv_obj_get_style_border_width(p, LV_PART_MAIN);
    lv_obj_set_align(o, LV_ALIGN_TOP_LEFT);
    lv_obj_set_pos(o, m3g_center_offset(lv_obj_get_width(p), lv_obj_get_width(o), lv_obj_get_style_pad_left(p, LV_PART_MAIN), bw),
                      m3g_center_offset(lv_obj_get_height(p), lv_obj_get_height(o), lv_obj_get_style_pad_top(p, LV_PART_MAIN), bw));
}
