/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* theme_kit_m3e.c - Material: the owner's kit design rules (beedywool kit docs/design.md, the roundbar firmware) on
 * the round 360 px screen (theme preset "material").
 *
 * - Colour: a Material 3 tonal-spot scheme from one seed (m3_color.c). The seed is one of the kit's ten (cfg
 *   "m3_seed", Blue by default) or the album cover ("From the cover", m3_seed = 10). Every colour the theme paints is
 *   a scheme role; the only literals are the seeds and the kit's status colours.
 * - Type: Google Sans Flex 500 for text and titles, 600 for buttons, tabular figures for the clock and times; icons
 *   are Material Symbols Rounded, outlined, filled for the chosen / current thing and the transport keys.
 * - Shape: linked list rows (6 px inside a group, 20 px at its ends, 2 px apart), pill buttons, 28 px floating
 *   dialogs, 12 px snackbars, 52 x 32 switches. M3 shapes (A8 masks drawn once) only where the kit uses them: the
 *   play key, a circle while paused and a squircle while playing.
 * - Motion: the kit's curves as LVGL paths, press squish (scale 232/256) on a spring; all of it off with Animations.
 * - Cover only: Now Playing can be just the cover, round and full-bleed, turning slowly like a disc while playing and
 *   coasting to a stop on pause. Tap shows the controls for a few seconds. The rotation is a fixed-point bilinear
 *   loop into an opaque buffer (as the vinyl saver's), so LVGL only copies it.
 * Seek handling, actions and the CORE/REACHABLE controls stay in ui.c / home.c / main.c: this file moves and paints. */
#include "theme.h"
#include "theme_kit.h"
#include "theme_fonts.h"
#include "screens.h"
#include "config.h"
#include "ui_dialog.h"
#include "m3_color.h"
#include "i18n.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ================================================================ colour */
/* the kit's seeds (design.md, "Colour"), in its order */
static const struct { const char *name; uint32_t rgb; } SEEDS[] = {
    { "Violet", 0x6750A4 }, { "Teal", 0x006A6A },   { "Blue", 0x0061A4 },  { "Rose", 0x984061 },  { "Green", 0x386A20 },
    { "Orange", 0x8B5000 }, { "Red", 0xB3261E },    { "Indigo", 0x4355B9 }, { "Olive", 0x5B6300 }, { "Slate", 0x5B5F72 },
};
#define SEED_COUNT   10
#define SEED_COVER   10                 /* m3_seed: follow the album cover */
#define SEED_DEFAULT 2                  /* Blue */

static uint32_t mix_rgb(uint32_t top, uint32_t under, int pct){   /* top over under at pct % */
    uint32_t out = 0;
    for(int sh = 0; sh <= 16; sh += 8){
        int a = (int)(top >> sh & 255), b = (int)(under >> sh & 255);
        out |= (uint32_t)((a * pct + b * (100 - pct) + 50) / 100) << sh;
    }
    return out;
}
static int g_seed_idx = -1;             /* cfg m3_seed, read once */
static uint32_t g_cover_seed;           /* the album colour the scheme follows now (cover mode) */
static int seed_idx(void){
    if(g_seed_idx < 0){
        g_seed_idx = cfg_get_int("m3_seed", SEED_DEFAULT);
        if(g_seed_idx < 0 || g_seed_idx > SEED_COVER) g_seed_idx = SEED_DEFAULT;
    }
    return g_seed_idx;
}
/* theme_def_t.palette: the scheme's roles into diskOS's colour roles */
int m3e_palette(int variant, uint32_t seed, uint32_t pal[THEME_CLR_COUNT]){
    int follow = seed_idx() == SEED_COVER;
    if(seed == THEME_SEED_OWN){
        if(follow){
            seed = (uint32_t)cfg_get_int("m3_cover_last", (int)SEEDS[SEED_DEFAULT].rgb) & 0xFFFFFFu;
            g_cover_seed = seed;
        } else seed = SEEDS[seed_idx()].rgb;
    } else g_cover_seed = seed;
    m3_scheme_t s;
    m3_scheme_tonal_spot(seed, !variant, &s);
    uint32_t black = m3_tone(seed, 3, 0);
    /* the kit's status colours (design.md, "Status"): fixed, not from the seed */
    uint32_t ok = variant ? 0x2E7D32 : 0x8FD694, warn = variant ? 0x8A5A00 : 0xF6C177;
#define R(role, v) pal[THEME_CLR_##role] = (v)
    R(CANVAS, s.surface);             R(SCRIM, black);                  R(IMAGE_TINT, s.surface);
    R(SURFACE, s.sch);                R(SURFACE_RAISED, s.schh);        R(SURFACE_STRONG, s.schh);
    R(SURFACE_SELECTED, s.secc);      R(ART_PLACEHOLDER, s.schh);
    R(LIST_PRESSED, mix_rgb(s.on_surface, s.surface, 12));
    R(SURFACE_PRESSED, mix_rgb(s.on_surface, s.sch, 12));
    R(RAISED_PRESSED, mix_rgb(s.on_surface, s.schh, 12));
    R(BORDER, s.outline_v);           R(BORDER_STRONG, s.outline);      R(OUTLINE_BRIGHT, s.primary);
    R(CONNECTED_SURFACE, s.secc);
    R(CONTROL_TRACK, s.secc);         R(CONTROL_TRACK_STRONG, s.schh);  R(CONTROL_FILL, s.primary);
    R(CONTROL_KNOB, s.primary);       R(CONTROL_FILL_MUTED, s.outline); R(ON_CONTROL, s.on_primary);
    R(CONTROL_OFF, s.sch);            R(GRABBER, s.outline);
    R(PAGE_DOT_ACTIVE, s.on_surface); R(PAGE_DOT_INACTIVE, s.outline_v); R(PAGE_DOT_DIM, s.outline_v);
    R(KEY_SURFACE, s.schh);           R(KEY_SELECTED, s.secc);          R(KEY_TEXT, s.on_surface);
    R(KEY_PRESSED, mix_rgb(s.on_surface, s.schh, 12));
    R(SWITCH_OFF, s.schh);            R(SWITCH_ON, s.primary);          R(SWITCH_KNOB, s.on_primary);
    R(INPUT_CURSOR, s.primary);       R(INPUT_PLACEHOLDER, s.on_sv);
    R(ACTION_SURFACE, s.primary);     R(ON_ACTION, s.on_primary);       R(ACTION_SHADOW, black);
    R(WIDGET_PRIMARY, s.primary);     R(WIDGET_TRACK, s.secc);
    R(SIGNAL_ACTIVE, s.on_surface);   R(SIGNAL_INACTIVE, s.outline_v);
    R(ART_WALL_FRONT, s.schh);        R(ART_WALL_SIDE, s.sc);           R(DOT_GRID, s.surface);
    R(DECOR_1, s.tertiary);           R(DECOR_2, s.tc);
    R(TEXT_PRIMARY, s.on_surface);    R(TEXT_SECONDARY, s.on_sv);       R(TEXT_MUTED, s.on_sv);
    R(TEXT_DISABLED, mix_rgb(s.on_surface, s.surface, 38));
    R(TEXT_FOOTNOTE, s.on_sv);        R(TEXT_LYRICS, s.on_surface);     R(TEXT_SEPARATOR, s.outline);
    R(TEXT_HINT, s.outline);          R(ON_ACCENT, s.on_primary);
    R(ACCENT_PRIMARY, s.primary);     R(ACCENT_EMPHASIS, s.primary);    R(ACCENT_IDLE, s.primary);
    R(STATUS_INFO, s.primary);        R(STATUS_SUCCESS, ok);            R(STATUS_DANGER, s.error);
    R(STATUS_DANGER_STRONG, s.error); R(STATUS_WARNING, warn);          R(FOLDER_ICON, s.on_sv);
    R(DANGER_SURFACE, s.ec);          R(DANGER_SURFACE_PRESSED, mix_rgb(s.on_ec, s.ec, 12));
    R(DANGER_BUTTON_SURFACE, s.ec);   R(DANGER_PANEL_SURFACE, s.ec);
#undef R
    return follow;
}
/* the scheme roles the kit paints beyond diskOS's roles, for the current palette */
static m3_scheme_t g_s;
static int g_s_ok;
static void scheme_refresh(void){
    m3_scheme_tonal_spot(seed_idx() == SEED_COVER ? g_cover_seed : SEEDS[seed_idx()].rgb, !theme_variant(), &g_s);
    g_s_ok = 1;
}
static const m3_scheme_t *S(void){ if(!g_s_ok) scheme_refresh(); return &g_s; }
static lv_color_t C(uint32_t rgb){ return theme_color_from_rgb(rgb); }
/* the M3 state layer: the content colour over the container (12 % pressed) */
static lv_color_t pressed(uint32_t container, uint32_t content){ return C(mix_rgb(content, container, 12)); }

/* ================================================================ motion */
/* the kit's curves (design.md, "Motion") as LVGL paths: cubic-bezier control points in 1/1024 */
static int32_t bez(const lv_anim_t *a, int x1, int y1, int x2, int y2){
    int32_t t = lv_map(a->act_time, 0, a->duration, 0, LV_BEZIER_VAL_MAX);
    int32_t step = lv_cubic_bezier(t, x1, y1, x2, y2);
    return a->start_value + ((step * (a->end_value - a->start_value)) >> LV_BEZIER_VAL_SHIFT);
}
static int32_t path_standard(const lv_anim_t *a){ return bez(a, 205, 0, 0, 1024); }        /* (0.2, 0, 0, 1) */
static int32_t path_emph_decel(const lv_anim_t *a){ return bez(a, 51, 717, 102, 1024); }   /* (0.05, 0.7, 0.1, 1) */
static int32_t path_spring(const lv_anim_t *a){ return bez(a, 348, 1597, 655, 1024); }     /* (0.34, 1.56, 0.64, 1) */
static int32_t path_accel(const lv_anim_t *a){ return bez(a, 307, 0, 819, 154); }          /* (0.3, 0, 0.8, 0.15) */

static const lv_style_prop_t PRESS_PROPS[] = { LV_STYLE_TRANSFORM_SCALE_X, LV_STYLE_TRANSFORM_SCALE_Y, LV_STYLE_BG_COLOR,
                                               LV_STYLE_IMAGE_RECOLOR, LV_STYLE_TEXT_COLOR, 0 };
static const lv_style_prop_t SWITCH_PROPS[] = { LV_STYLE_PAD_TOP, LV_STYLE_PAD_BOTTOM, LV_STYLE_PAD_LEFT, LV_STYLE_PAD_RIGHT,
                                                LV_STYLE_BG_COLOR, 0 };
static lv_style_transition_dsc_t g_tr_press, g_tr_release, g_tr_switch;
static int anim_on(void){ return screen_anim_on(); }
static void motion_init(void){
    static int done = -1;
    int on = anim_on();
    if(done == on) return;
    done = on;
    lv_style_transition_dsc_init(&g_tr_press, PRESS_PROPS, path_standard, on ? 110 : 0, 0, NULL);
    lv_style_transition_dsc_init(&g_tr_release, PRESS_PROPS, path_spring, on ? 320 : 0, 0, NULL);
    lv_style_transition_dsc_init(&g_tr_switch, SWITCH_PROPS, path_spring, on ? 250 : 0, 0, NULL);
}
/* pressing squishes (and the caller's pressed colour lightens): the shape stays */
static void squish(lv_obj_t *o){
    motion_init();
    lv_obj_set_style_transform_pivot_x(o, LV_PCT(50), 0);
    lv_obj_set_style_transform_pivot_y(o, LV_PCT(50), 0);
    lv_obj_set_style_transform_scale(o, 232, LV_STATE_PRESSED);
    lv_obj_set_style_transition(o, &g_tr_release, 0);
    lv_obj_set_style_transition(o, &g_tr_press, LV_STATE_PRESSED);
}
static void fade(lv_obj_t *o, int in, lv_anim_completed_cb_t done);

/* ================================================================ shapes */
/* M3 shapes rasterised once into A8 masks, recoloured by the image style (roundbar's shape_mask) */
enum { SH_CIRCLE, SH_SQUIRCLE };
static struct { uint8_t shape; uint16_t size; lv_draw_buf_t *buf; } g_masks[6];
static int g_nmasks;
static const void *shape_mask(int shape, int size){
    for(int i = 0; i < g_nmasks; i++) if(g_masks[i].shape == shape && g_masks[i].size == size) return g_masks[i].buf;
    lv_draw_buf_t *buf = lv_draw_buf_create(size, size, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO);
    if(!buf) return NULL;
    const float c = size / 2.0f;
    for(int y = 0; y < size; y++){
        uint8_t *row = buf->data + y * buf->header.stride;
        for(int x = 0; x < size; x++){
            float fx = x + 0.5f - c, fy = y + 0.5f - c, d = sqrtf(fx * fx + fy * fy), r = c;
            if(shape == SH_SQUIRCLE && d > 0.001f){            /* |x|^4 + |y|^4 = r^4 */
                float co = fx / d, si = fy / d;
                r = c / sqrtf(sqrtf(co * co * co * co + si * si * si * si));
            }
            float cov = r - d + 0.5f;                          /* one pixel of analytic anti-aliasing */
            row[x] = cov <= 0 ? 0 : cov >= 1 ? 255 : (uint8_t)(cov * 255);
        }
    }
    if(g_nmasks < (int)(sizeof g_masks / sizeof g_masks[0])){
        g_masks[g_nmasks].shape = (uint8_t)shape; g_masks[g_nmasks].size = (uint16_t)size; g_masks[g_nmasks++].buf = buf;
    }
    return buf;
}

/* objects this kit painted, forgotten when LVGL deletes them */
static void forget_cb(lv_event_t *e){ lv_obj_t **slot = lv_event_get_user_data(e); if(slot) *slot = NULL; }
static void track(lv_obj_t **slot, lv_obj_t *o){
    *slot = o;
    if(o) lv_obj_add_event_cb(o, forget_cb, LV_EVENT_DELETE, slot);
}
static int under_top_layer(lv_obj_t *o){
    for(lv_obj_t *p = o; p; p = lv_obj_get_parent(p)) if(p == lv_layer_top() || p == lv_layer_sys()) return 1;
    return 0;
}
static int is_glyph_text(const char *t){ return t && (unsigned char)t[0] == 0xEF && strlen(t) == 3; }
static uint32_t glyph_cp(const char *t){
    const unsigned char *u = (const unsigned char *)t;
    return ((uint32_t)(u[0] & 0x0F) << 12) | ((uint32_t)(u[1] & 0x3F) << 6) | (u[2] & 0x3F);
}
/* a one-glyph label filling a fixed box: its ink centred by padding (the label is the button) */
static void glyph_box(lv_obj_t *l, const lv_font_t *f, int size){
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_size(l, size, size);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    const char *t = lv_label_get_text(l);
    int dy = is_glyph_text(t) ? ui_glyph_ink_dy(f, glyph_cp(t)) : 0;
    int pt = size / 2 - lv_font_get_line_height(f) / 2 + dy;
    lv_obj_set_style_pad_top(l, pt < 0 ? 0 : pt, 0);
}
/* the faces the kit uses for button text: 600 */
static void button_face(lv_obj_t *l){
    const lv_font_t *f = lv_obj_get_style_text_font(l, 0);
    if(f == &diskos_m3e_ui_14 || f == &diskos_m3e_ui_12) lv_obj_set_style_text_font(l, &diskos_m3e_btn_14, 0);
    else if(f == &diskos_m3e_ui_16 || f == &diskos_m3e_ui_18) lv_obj_set_style_text_font(l, &diskos_m3e_btn_16, 0);
}
static void children_text(lv_obj_t *o, lv_color_t c, int face){
    uint32_t n = lv_obj_get_child_count(o);
    for(uint32_t i = 0; i < n; i++){
        lv_obj_t *ch = lv_obj_get_child(o, (int32_t)i);
        if(!lv_obj_check_type(ch, &lv_label_class)) continue;
        lv_obj_set_style_text_color(ch, c, 0);
        if(face && !is_glyph_text(lv_label_get_text(ch))) button_face(ch);
    }
}

/* ================================================================ linked rows */
/* A group of list rows reads as one card cut into rows: 20 px on the group's outer corners, 6 px where two rows meet,
 * 2 px between them (design.md, "Lists"). The screens keep their own row spacing (the Library's A-Z jump depends on
 * it), so each row draws its own fill, stretched over half of the gap to its neighbours. */
#define LINK_GAP   2
#define LINK_OUTER 20
#define LINK_INNER 6
static void row_draw(lv_event_t *e);
static int is_linked(lv_obj_t *o){
    if(!o || lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return 0;
    uint32_t n = lv_obj_get_event_count(o);
    for(uint32_t i = 0; i < n; i++){
        lv_event_dsc_t *d = lv_obj_get_event_dsc(o, i);
        if(d && lv_event_dsc_get_cb(d) == row_draw) return 1;
    }
    return 0;
}
/* the gap to the neighbouring linked row above (dir -1) or below (+1); -1 = none (the group ends) */
static int link_gap(lv_obj_t *o, int dir){
    lv_obj_t *p = lv_obj_get_parent(o);
    if(!p) return -1;
    int32_t i = lv_obj_get_index(o) + dir, n = (int32_t)lv_obj_get_child_count(p);
    lv_obj_t *nb = NULL;
    for(; i >= 0 && i < n; i += dir){
        nb = lv_obj_get_child(p, i);
        if(!lv_obj_has_flag(nb, LV_OBJ_FLAG_HIDDEN)) break;
        nb = NULL;
    }
    if(!is_linked(nb)) return -1;
    lv_area_t a, b; lv_obj_get_coords(o, &a); lv_obj_get_coords(nb, &b);
    if(a.x1 != b.x1 || a.x2 != b.x2) return -1;
    int gap = dir < 0 ? a.y1 - b.y2 - 1 : b.y1 - a.y2 - 1;
    return (gap >= 0 && gap <= 16) ? gap : -1;
}
static void row_fill(lv_obj_t *o, lv_layer_t *layer, lv_color_t c){
    lv_area_t a; lv_obj_get_coords(o, &a);
    int up = link_gap(o, -1), dn = link_gap(o, 1);
    if(up > LINK_GAP) a.y1 -= (up - LINK_GAP) / 2;
    if(dn > LINK_GAP) a.y2 += (dn - LINK_GAP + 1) / 2;
    int rt = up >= 0 ? LINK_INNER : LINK_OUTER, rb = dn >= 0 ? LINK_INNER : LINK_OUTER;
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
    d.bg_color = c; d.bg_opa = LV_OPA_COVER;
    lv_area_t keep = layer->_clip_area, half;
    int mid = (a.y1 + a.y2) / 2;
    for(int k = 0; k < 2; k++){
        half = keep;
        if(k == 0){ if(half.y2 > mid) half.y2 = mid; d.radius = rt; }
        else { if(half.y1 < mid + 1) half.y1 = mid + 1; d.radius = rb; }
        if(half.y1 > half.y2) continue;
        layer->_clip_area = half;
        lv_draw_rect(layer, &d, &a);
    }
    layer->_clip_area = keep;
}
static void row_draw(lv_event_t *e){
    lv_obj_t *o = lv_event_get_target(e);
    if(lv_event_get_code(e) == LV_EVENT_REFR_EXT_DRAW_SIZE){ lv_event_set_ext_draw_size(e, 8); return; }
    /* the row's own colour, as its screen set it (the selected / connected row), in the M3 roles */
    lv_color_t c = lv_obj_get_style_bg_color(o, LV_PART_MAIN);
    uint32_t base = lv_color_to_u32(c) & 0xFFFFFFu;
    const m3_scheme_t *s = S();
    uint32_t content = base == s->secc ? s->on_secc : base == s->ec ? s->on_ec : s->on_surface;
    if(lv_obj_get_state(o) & LV_STATE_PRESSED) c = pressed(base, content);
    if(lv_obj_get_state(o) & LV_STATE_DISABLED) c = C(mix_rgb(base, s->surface, 38));
    row_fill(o, lv_event_get_layer(e), c);
}
static void linked_row(lv_obj_t *o){
    if(is_linked(o)) return;
    int top = under_top_layer(o);
    lv_color_t bg = lv_obj_get_style_bg_color(o, LV_PART_MAIN);
    uint32_t rgb = lv_color_to_u32(bg) & 0xFFFFFFu;
    /* keep a row's own meaning (selected, connected, danger); every plain row is the container on its surface */
    if(rgb != (lv_color_to_u32(TC(SURFACE_SELECTED)) & 0xFFFFFFu) && rgb != (lv_color_to_u32(TC(DANGER_SURFACE)) & 0xFFFFFFu))
        lv_obj_set_style_bg_color(o, top ? TC(SURFACE_RAISED) : TC(SURFACE), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_border_width(o, 0, LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(o, 0, 0);
    lv_obj_set_style_outline_width(o, 0, 0);
    lv_obj_set_style_radius(o, LINK_INNER, 0);
    lv_obj_add_event_cb(o, row_draw, LV_EVENT_DRAW_MAIN_BEGIN, NULL);
    lv_obj_add_event_cb(o, row_draw, LV_EVENT_REFR_EXT_DRAW_SIZE, NULL);
    lv_obj_refresh_ext_draw_size(o);
}

/* ================================================================ the styling pass */
static int is_accentish(lv_color_t c){
    uint32_t v = lv_color_to_u32(c) & 0xFFFFFFu;
    return v == (lv_color_to_u32(TC(ACCENT_PRIMARY)) & 0xFFFFFFu) || v == (lv_color_to_u32(TC(ACCENT_EMPHASIS)) & 0xFFFFFFu)
        || v == (lv_color_to_u32(TC(ACTION_SURFACE)) & 0xFFFFFFu) || v == (lv_color_to_u32(ui_current_accent()) & 0xFFFFFFu);
}
static void fill_button(lv_obj_t *o, uint32_t bg, uint32_t fg){
    lv_obj_set_style_bg_color(o, C(bg), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, pressed(bg, fg), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_PRESSED);
    children_text(o, C(fg), 1);
}
static void dialog_button(lv_obj_t *o){
    const m3_scheme_t *s = S();
    lv_obj_t *l = lv_obj_get_child(o, 0);
    lv_color_t was = l ? lv_obj_get_style_text_color(l, 0) : TC(TEXT_PRIMARY);
    uint32_t w = lv_color_to_u32(was) & 0xFFFFFFu;
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
    if(w == (lv_color_to_u32(TC(STATUS_DANGER)) & 0xFFFFFFu)) fill_button(o, s->error, s->on_error);
    else if(w == (lv_color_to_u32(TC(ACCENT_EMPHASIS)) & 0xFFFFFFu)) fill_button(o, s->primary, s->on_primary);
    else {                                                              /* the other choice: a text button */
        lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(o, pressed(s->sch, s->primary), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_PRESSED);
        children_text(o, C(s->primary), 1);
    }
    squish(o);
}
static void m3e_style(lv_obj_t *o, kit_role_t r){
    const m3_scheme_t *s = S();
    switch(r){
    case KIT_SCREEN:
        lv_obj_set_style_bg_color(o, TC(CANVAS), 0);
        break;
    case KIT_ROW:
        linked_row(o);
        break;
    case KIT_CARD: {
        int h = lv_obj_get_height(o), w = lv_obj_get_width(o);
        if(w >= 200 && h >= 34 && h <= 90) linked_row(o);                /* a settings row with a switch in it */
        else {
            lv_obj_set_style_radius(o, 20, 0);
            lv_obj_set_style_bg_color(o, under_top_layer(o) ? TC(SURFACE_RAISED) : TC(SURFACE), 0);
            lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(o, 0, 0);
            lv_obj_set_style_shadow_width(o, 0, 0);
        }
        break;
    }
    case KIT_ROW_TEXT:
        if(is_glyph_text(lv_label_get_text(o))) lv_obj_set_style_text_color(o, C(s->on_sv), 0);   /* a leading icon */
        else if((lv_color_to_u32(lv_obj_get_style_text_color(o, 0)) & 0xFFFFFFu) != (lv_color_to_u32(TC(STATUS_DANGER)) & 0xFFFFFFu))
            lv_obj_set_style_text_color(o, C(s->on_surface), 0);
        break;
    case KIT_ROW_SUB: {
        if(!strcmp(lv_label_get_text(o), LV_SYMBOL_RIGHT)){            /* an action row's chevron */
            lv_obj_set_style_text_font(o, &diskos_m3e_icon_24, 0);
            lv_obj_set_style_text_color(o, C(s->on_sv), 0);
            break;
        }
        uint32_t was = lv_color_to_u32(lv_obj_get_style_text_color(o, 0)) & 0xFFFFFFu;
        if(was != (lv_color_to_u32(TC(STATUS_DANGER)) & 0xFFFFFFu) && was != (lv_color_to_u32(TC(ACCENT_PRIMARY)) & 0xFFFFFFu)
           && was != (lv_color_to_u32(TC(STATUS_SUCCESS)) & 0xFFFFFFu))
            lv_obj_set_style_text_color(o, C(s->on_sv), 0);
        break;
    }
    case KIT_ROW_CHEVRON:
        lv_obj_set_style_text_font(o, &diskos_m3e_icon_24, 0);         /* chevron_right, 24 px */
        lv_obj_set_style_text_color(o, C(s->on_sv), 0);
        break;
    case KIT_TITLE:
        lv_obj_set_style_text_color(o, C(s->on_surface), 0);
        break;
    case KIT_SECTION:
        lv_obj_set_style_text_font(o, &diskos_m3e_btn_14, 0);
        lv_obj_set_style_text_color(o, C(s->on_sv), 0);
        break;
    case KIT_BUTTON: case KIT_ICON_BUTTON: {
        lv_obj_t *p = lv_obj_get_parent(o);
        if(p && ui_dialog_part_of(p) == UI_DLG_ACTIONS){ dialog_button(o); break; }
        lv_obj_set_style_border_width(o, 0, 0);
        lv_obj_set_style_shadow_width(o, 0, 0);
        lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
        if(lv_obj_get_style_bg_opa(o, 0) > LV_OPA_10){
            lv_color_t bg = lv_obj_get_style_bg_color(o, 0);
            uint32_t b = lv_color_to_u32(bg) & 0xFFFFFFu;
            if(is_accentish(bg)) fill_button(o, s->primary, s->on_primary);
            else if(b == (lv_color_to_u32(TC(STATUS_DANGER)) & 0xFFFFFFu) || b == (lv_color_to_u32(TC(DANGER_BUTTON_SURFACE)) & 0xFFFFFFu)
                    || b == (lv_color_to_u32(TC(DANGER_SURFACE)) & 0xFFFFFFu))
                fill_button(o, s->ec, s->on_ec);
            else fill_button(o, s->secc, s->on_secc);                    /* tonal */
        } else {
            lv_obj_set_style_bg_color(o, pressed(s->surface, s->on_surface), LV_STATE_PRESSED);
            lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_PRESSED);
            if(r == KIT_ICON_BUTTON) children_text(o, C(s->on_sv), 0);
        }
        squish(o);
        break;
    }
    case KIT_POPUP:
        lv_obj_set_style_radius(o, 28, 0);
        lv_obj_set_style_bg_color(o, C(s->sch), 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(o, 0, 0);
        lv_obj_set_style_shadow_width(o, 0, 0);
        break;
    case KIT_SCRIM:
        lv_obj_set_style_bg_color(o, TC(SCRIM), 0);
        lv_obj_set_style_bg_opa(o, 115, 0);                              /* 45 % */
        break;
    case KIT_TOGGLE:
        theme_kit()->toggle(o);
        break;
    case KIT_SLIDER:
        /* the Android brightness slider: a thick pill, the fill is the handle */
        lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(o, C(s->secc), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(o, C(s->primary), LV_PART_INDICATOR);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(o, C(s->primary), LV_PART_KNOB);
        lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(o, 0, LV_PART_KNOB);
        break;
    case KIT_BAR:
        lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(o, C(s->secc), LV_PART_MAIN);
        lv_obj_set_style_bg_color(o, C(s->primary), LV_PART_INDICATOR);
        break;
    case KIT_ARC:
        lv_obj_set_style_arc_rounded(o, 1, LV_PART_MAIN);
        lv_obj_set_style_arc_rounded(o, 1, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(o, C(s->secc), LV_PART_MAIN);
        lv_obj_set_style_arc_color(o, C(s->primary), LV_PART_INDICATOR);
        break;
    case KIT_ROLLER:
        lv_obj_set_style_radius(o, 20, 0);
        lv_obj_set_style_bg_color(o, C(s->sch), 0);
        lv_obj_set_style_border_width(o, 0, 0);
        lv_obj_set_style_text_color(o, C(s->on_sv), 0);
        lv_obj_set_style_radius(o, 12, LV_PART_SELECTED);
        lv_obj_set_style_bg_color(o, C(s->secc), LV_PART_SELECTED);
        lv_obj_set_style_text_color(o, C(s->on_secc), LV_PART_SELECTED);
        break;
    case KIT_TEXTAREA:
        lv_obj_set_style_radius(o, 12, 0);
        lv_obj_set_style_bg_color(o, C(s->schh), 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(o, 0, 0);
        lv_obj_set_style_text_color(o, C(s->on_surface), 0);
        break;
    case KIT_KEYBOARD:
        lv_obj_set_style_bg_color(o, C(s->surface), 0);
        lv_obj_set_style_radius(o, 12, LV_PART_ITEMS);
        lv_obj_set_style_bg_color(o, C(s->schh), LV_PART_ITEMS);
        lv_obj_set_style_text_color(o, C(s->on_surface), LV_PART_ITEMS);
        lv_obj_set_style_bg_color(o, C(s->secc), LV_PART_ITEMS | LV_STATE_CHECKED);
        lv_obj_set_style_text_color(o, C(s->on_secc), LV_PART_ITEMS | LV_STATE_CHECKED);
        lv_obj_set_style_bg_color(o, pressed(s->schh, s->on_surface), LV_PART_ITEMS | LV_STATE_PRESSED);
        break;
    case KIT_TEXT: {
        const lv_font_t *f = lv_obj_get_style_text_font(o, 0);
        const char *t = lv_label_get_text(o);
        if(t && !strcmp(t, LV_SYMBOL_RIGHT)){                          /* a drill-down chevron outside a row */
            lv_obj_set_style_text_font(o, &diskos_m3e_icon_24, 0);
            lv_obj_set_style_text_color(o, C(s->on_sv), 0);
            break;
        }
        if(!is_glyph_text(t) && (f == theme_font(THEME_FONT_UI_32) || f == theme_font(THEME_FONT_UI_36)
                                 || f == theme_font(THEME_FONT_UI_40)))
            lv_obj_set_style_text_font(o, &diskos_m3e_title_28, 0);     /* big words and numbers (the volume readout) */
        break;
    }
    default: break;
    }
}

/* the shared Settings switch, M3: a 52 x 32 track (outlined when off), a 16 px knob that grows to 24 px when on */
static void m3e_toggle(lv_obj_t *sw){
    const m3_scheme_t *s = S();
    motion_init();
    kit_keep(sw);
    lv_obj_set_size(sw, 52, 32);
    lv_obj_set_style_radius(sw, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(sw, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_radius(sw, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_bg_color(sw, C(s->schh), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(sw, C(s->outline), LV_PART_MAIN);
    lv_obj_set_style_border_width(sw, 2, LV_PART_MAIN);
    lv_obj_set_style_border_width(sw, 0, LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(sw, C(s->primary), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(sw, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sw, C(s->outline), LV_PART_KNOB);
    lv_obj_set_style_bg_color(sw, C(s->on_primary), LV_PART_KNOB | LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_shadow_width(sw, 0, LV_PART_KNOB);
    lv_obj_set_style_pad_all(sw, -8, LV_PART_KNOB);
    lv_obj_set_style_pad_all(sw, -4, LV_PART_KNOB | LV_STATE_CHECKED);
    lv_obj_set_style_pad_all(sw, -2, LV_PART_KNOB | LV_STATE_PRESSED);   /* the handle grows under the finger */
    lv_obj_set_style_transition(sw, &g_tr_switch, LV_PART_KNOB);
    lv_obj_set_style_transition(sw, &g_tr_switch, LV_PART_KNOB | LV_STATE_CHECKED);
    lv_obj_set_style_transition(sw, &g_tr_switch, LV_PART_KNOB | LV_STATE_PRESSED);
    lv_obj_set_style_opa(sw, LV_OPA_40, LV_STATE_DISABLED);
}

/* a snackbar: inverse colours, 12 px corners, one short line */
static void m3e_toast(lv_obj_t *box, lv_obj_t *label){
    const m3_scheme_t *s = S();
    kit_keep(box); kit_keep(label);
    lv_obj_set_style_bg_color(box, C(s->inverse_surface), 0);
    lv_obj_set_style_radius(box, 12, 0);
    lv_obj_set_style_pad_hor(box, 16, 0);
    lv_obj_set_style_pad_ver(box, 12, 0);
    lv_obj_set_style_border_width(box, 0, 0);
    lv_obj_set_style_shadow_width(box, 0, 0);
    lv_obj_set_style_text_color(label, C(s->inverse_on_surface), 0);
    lv_obj_set_style_text_font(label, &diskos_m3e_ui_14, 0);
    if(anim_on()){ lv_obj_set_style_opa(box, LV_OPA_TRANSP, 0); fade(box, 1, NULL); }
}

/* the header: Default's geometry, the Material back arrow */
lv_obj_t *kit_default_header(lv_obj_t *root, const char *title, lv_event_cb_t back_cb);   /* ui.c */
static lv_obj_t *m3e_header(lv_obj_t *root, const char *title, lv_event_cb_t back_cb){
    lv_obj_t *t = kit_default_header(root, title, back_cb);
    int32_t i = lv_obj_get_index(t);
    lv_obj_t *back = i > 0 ? lv_obj_get_child(root, i - 1) : NULL;
    if(back && lv_obj_get_child_count(back) > 0){
        const m3_scheme_t *s = S();
        lv_obj_t *ic = lv_obj_get_child(back, 0);
        lv_label_set_text(ic, "\xEF\x81\xA0");                           /* f060 -> arrow_back */
        lv_obj_set_style_text_font(ic, &diskos_m3e_icon_24, 0);
        lv_obj_set_style_text_color(ic, C(s->on_surface), 0);
        lv_obj_align(ic, LV_ALIGN_CENTER, 0, 0);
        ui_glyph_center_ink(ic);
        lv_obj_set_style_radius(back, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(back, pressed(s->surface, s->on_surface), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(back, LV_OPA_COVER, LV_STATE_PRESSED);
        squish(back);
        kit_keep(back); kit_keep(ic);
    }
    return t;
}

/* ================================================================ fades */
static void opa_exec(void *o, int32_t v){ lv_obj_set_style_opa(o, (lv_opa_t)v, 0); }
static void fade(lv_obj_t *o, int in, lv_anim_completed_cb_t done){
    lv_anim_delete(o, opa_exec);
    if(!anim_on()){
        lv_obj_set_style_opa(o, in ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        if(done){ lv_anim_t a; lv_anim_init(&a); lv_anim_set_var(&a, o); done(&a); }
        return;
    }
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a, o);
    lv_anim_set_exec_cb(&a, opa_exec);
    lv_anim_set_values(&a, lv_obj_get_style_opa(o, 0), in ? LV_OPA_COVER : LV_OPA_TRANSP);
    lv_anim_set_duration(&a, in ? 250 : 200);
    lv_anim_set_path_cb(&a, in ? path_emph_decel : path_accel);
    if(done) lv_anim_set_completed_cb(&a, done);
    lv_anim_start(&a);
}

/* ================================================================ Home */
static lv_obj_t *g_home_np;
static int g_home_progress = -1, g_home_have;
static void home_line_area(lv_obj_t *card, lv_area_t *a){
    lv_area_t c; lv_obj_get_coords(card, &c);
    a->x1 = c.x1 + 66; a->x2 = c.x2 - 66; a->y1 = c.y2 - 11; a->y2 = c.y2 - 8;
}
/* the card's progress: an M3 linear indicator (4 px, a 4 px gap, the track, a stop dot) */
static void home_card_draw(lv_event_t *e){
    lv_obj_t *card = lv_event_get_target(e);
    if(!g_home_have || g_home_progress < 0) return;
    const m3_scheme_t *s = S();
    lv_area_t a; home_line_area(card, &a);
    int w = a.x2 - a.x1, at = a.x1 + w * g_home_progress / 1000;
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE; d.bg_opa = LV_OPA_COVER;
    lv_area_t t = a; t.x1 = at + 4;
    if(t.x1 < t.x2){ d.bg_color = C(s->secc); lv_draw_rect(lv_event_get_layer(e), &d, &t); }
    lv_area_t f = a; f.x2 = at; if(f.x2 < f.x1 + 3) f.x2 = f.x1 + 3;
    d.bg_color = C(s->primary); lv_draw_rect(lv_event_get_layer(e), &d, &f);
    lv_area_t dot = { a.x2 - 3, a.y1, a.x2, a.y2 };
    lv_draw_rect(lv_event_get_layer(e), &d, &dot);
}
static void m3e_home_progress(lv_obj_t *card, int progress, int have_track, lv_color_t accent){
    (void)accent;
    if(!card || card != g_home_np) return;
    progress = LV_CLAMP(0, progress, 1000);
    if(progress == g_home_progress && have_track == g_home_have) return;
    g_home_progress = progress; g_home_have = have_track;
    lv_area_t a; home_line_area(card, &a);
    a.y1 -= 1; a.y2 += 1;
    lv_obj_invalidate_area(card, &a);
}
static home_parts_t g_hp;              /* Home's parts while Home exists (cleared with its root) */
static lv_obj_t *g_home_mg;             /* the Search glyph */
static void home_gone_cb(lv_event_t *e){ (void)e; memset(&g_hp, 0, sizeof g_hp); g_home_mg = NULL; }
/* every colour Home shows, from the scheme: run at build and again when the album colour moves the scheme */
static void home_paint(void){
    const m3_scheme_t *s = S();
    const home_parts_t *p = &g_hp;
    if(!p->root) return;
    lv_obj_set_style_bg_color(p->root, C(s->surface), 0);
    lv_obj_set_style_text_color(p->status, C(s->on_sv), 0);
    lv_obj_set_style_text_color(p->clock, C(s->on_surface), 0);
    lv_obj_set_style_text_color(p->date, C(s->on_sv), 0);
    lv_obj_set_style_text_color(p->weather, C(s->on_sv), 0);
    fill_button(p->library, s->primary, s->on_primary);
    fill_button(p->search, s->secc, s->on_secc);
    if(g_home_mg) lv_obj_set_style_text_color(g_home_mg, C(s->on_secc), 0);
    lv_obj_set_style_bg_color(p->np, C(s->sch), 0);
    lv_obj_set_style_bg_color(p->np, pressed(s->sch, s->on_surface), LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(p->np_thumb, C(s->secc), 0);
    if(p->np_glyph) lv_obj_set_style_text_color(p->np_glyph, C(s->on_secc), 0);
    lv_obj_set_style_text_color(p->np_title, C(s->on_surface), 0);
    lv_obj_set_style_text_color(p->np_artist, C(s->on_sv), 0);
    lv_obj_set_style_bg_color(p->pp, C(s->primary), 0);
    lv_obj_set_style_bg_color(p->pp, pressed(s->primary, s->on_primary), LV_STATE_PRESSED);
    lv_obj_set_style_text_color(p->pp_label, C(s->on_primary), 0);
}
static void m3e_home(const home_parts_t *p){
    const m3_scheme_t *s = S();
    g_hp = *p;
    lv_obj_add_event_cb(p->root, home_gone_cb, LV_EVENT_DELETE, NULL);
    home_set_backdrop_enabled(0);
    lv_obj_set_style_bg_color(p->root, C(s->surface), 0);
    lv_obj_set_style_bg_opa(p->root, LV_OPA_COVER, 0);
    lv_obj_set_pos(p->status, 0, 18);
    lv_obj_set_style_text_color(p->status, C(s->on_sv), 0);
    lv_obj_set_style_text_font(p->clock, &diskos_m3e_clk_72, 0);
    lv_obj_set_style_text_color(p->clock, C(s->on_surface), 0);
    lv_obj_set_pos(p->clock, 0, 40);
    lv_obj_set_style_text_font(p->date, &diskos_m3e_ui_16, 0);
    lv_obj_set_style_text_color(p->date, C(s->on_sv), 0);
    lv_obj_set_pos(p->date, 0, 124);
    lv_obj_set_style_text_color(p->weather, C(s->on_sv), 0);
    lv_obj_set_pos(p->weather, 0, 146);
    lv_obj_add_flag(p->hint, LV_OBJ_FLAG_HIDDEN);                      /* DECORATIVE: the swipe chevron */
    kit_keep(p->status); kit_keep(p->clock); kit_keep(p->date); kit_keep(p->weather);
    /* Library: the filled primary pill; Search: a tonal circle beside it (70..290, 48 tall) */
    lv_obj_t *lib = p->library;
    lv_obj_set_pos(lib, 70, 172); lv_obj_set_size(lib, 160, 48);
    lv_obj_set_style_radius(lib, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(lib, 0, 0);
    lv_obj_set_style_shadow_width(lib, 0, 0);
    fill_button(lib, s->primary, s->on_primary);
    for(uint32_t i = 0; i < lv_obj_get_child_count(lib); i++){
        lv_obj_t *c = lv_obj_get_child(lib, (int32_t)i);
        if(!lv_obj_check_type(c, &lv_label_class)) continue;
        if(is_glyph_text(lv_label_get_text(c))){
            lv_obj_set_style_text_font(c, &diskos_m3e_iconf_20, 0);
            lv_obj_align(c, LV_ALIGN_LEFT_MID, 24, 0);
            ui_glyph_center_ink(c);
        } else {
            lv_obj_set_style_text_font(c, &diskos_m3e_btn_16, 0);
            lv_obj_align(c, LV_ALIGN_LEFT_MID, 54, 0);
        }
        kit_keep(c);
    }
    squish(lib); kit_keep(lib);
    lv_obj_t *srch = p->search;
    lv_obj_set_pos(srch, 242, 172); lv_obj_set_size(srch, 48, 48);
    lv_obj_set_style_radius(srch, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(srch, 0, 0);
    fill_button(srch, s->secc, s->on_secc);
    for(uint32_t i = 0; i < lv_obj_get_child_count(srch); i++) lv_obj_add_flag(lv_obj_get_child(srch, (int32_t)i), LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *mg = lv_label_create(srch);
    lv_label_set_text(mg, "\xEF\x80\x82");                               /* f002 -> search */
    lv_obj_set_style_text_font(mg, &diskos_m3e_icon_24, 0);
    lv_obj_set_style_text_color(mg, C(s->on_secc), 0);
    lv_obj_center(mg);
    ui_glyph_center_ink(mg);
    lv_obj_clear_flag(mg, LV_OBJ_FLAG_CLICKABLE);
    kit_keep(mg); squish(srch); kit_keep(srch);
    g_home_mg = mg;
    /* the now-playing card: a container on the surface (28 px), a round thumb, the play key a primary circle */
    lv_obj_t *np = p->np;
    lv_obj_set_pos(np, 50, 238); lv_obj_set_size(np, 260, 64);
    lv_obj_set_style_radius(np, 28, 0);
    lv_obj_set_style_bg_color(np, C(s->sch), 0);
    lv_obj_set_style_bg_opa(np, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(np, pressed(s->sch, s->on_surface), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(np, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(np, 0, 0);
    lv_obj_add_event_cb(np, home_card_draw, LV_EVENT_DRAW_MAIN_END, NULL);
    kit_keep(np);
    track(&g_home_np, np);
    lv_obj_set_pos(p->np_thumb, 8, 8); lv_obj_set_size(p->np_thumb, 48, 48);
    lv_obj_set_style_radius(p->np_thumb, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(p->np_thumb, C(s->secc), 0);
    kit_keep(p->np_thumb);
    if(p->np_art){ lv_obj_set_size(p->np_art, 48, 48); lv_obj_center(p->np_art); kit_keep(p->np_art); }
    if(p->np_glyph){
        lv_obj_set_style_text_font(p->np_glyph, &diskos_m3e_icon_24, 0);
        lv_obj_set_style_text_color(p->np_glyph, C(s->on_secc), 0);
        lv_obj_center(p->np_glyph); ui_glyph_center_ink(p->np_glyph);
        kit_keep(p->np_glyph);
    }
    lv_obj_set_pos(p->np_title, 66, 12); lv_obj_set_width(p->np_title, 128);
    lv_obj_set_style_text_font(p->np_title, &diskos_m3e_ui_16, 0);
    lv_obj_set_style_text_color(p->np_title, C(s->on_surface), 0);
    lv_obj_set_pos(p->np_artist, 66, 32); lv_obj_set_width(p->np_artist, 128);
    lv_obj_set_style_text_font(p->np_artist, &diskos_m3e_ui_14, 0);
    lv_obj_set_style_text_color(p->np_artist, C(s->on_sv), 0);
    kit_keep(p->np_title); kit_keep(p->np_artist);
    lv_obj_set_pos(p->pp, 260 - 8 - 48, 8); lv_obj_set_size(p->pp, 48, 48);
    lv_obj_set_style_radius(p->pp, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(p->pp, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(p->pp, LV_OPA_COVER, LV_STATE_PRESSED);
    squish(p->pp); kit_keep(p->pp);
    lv_obj_set_style_text_font(p->pp_label, &diskos_m3e_iconf_24, 0);
    lv_obj_center(p->pp_label);
    kit_keep(p->pp_label);
    g_home_progress = -1;
    home_paint();
    lv_obj_invalidate(np);
}

/* ================================================================ Now Playing */
#define NP_PP     96                    /* the play key */
#define NP_SIDE   64                    /* previous / next */
#define NP_KEYS_Y 226                   /* the transport's centre line */
#define NP_COVER  96                    /* the round cover */
static lv_obj_t *g_np_root, *g_np_pp, *g_np_ppbg, *g_np_cover, *g_np_cover_img, *g_np_prev, *g_np_next, *g_np_ring;
static int g_np_playing = -1;

static void pp_state_cb(lv_event_t *e){   /* the play key's shape follows the label's press (squish + lighten) */
    if(!g_np_ppbg) return;
    lv_event_code_t c = lv_event_get_code(e);
    if(c == LV_EVENT_PRESSED) lv_obj_add_state(g_np_ppbg, LV_STATE_PRESSED);
    else lv_obj_remove_state(g_np_ppbg, LV_STATE_PRESSED);
}
static np_parts_t g_npp;               /* Now Playing's parts while it exists */
static void np_gone_cb(lv_event_t *e){ (void)e; memset(&g_npp, 0, sizeof g_npp); }
static void np_paint(void){
    const m3_scheme_t *s = S();
    if(g_np_root) lv_obj_set_style_bg_color(g_np_root, C(s->surface), 0);
    if(g_npp.root){
        if(g_npp.backdrop) lv_obj_set_style_image_recolor(g_npp.backdrop, C(s->surface), 0);
        lv_obj_set_style_text_color(g_npp.title, C(s->on_surface), 0);
        lv_obj_set_style_text_color(g_npp.artist, C(s->on_sv), 0);
        lv_obj_set_style_text_color(g_npp.album, C(s->on_sv), 0);
        lv_obj_set_style_text_color(g_npp.elapsed, C(s->on_sv), 0);
        lv_obj_set_style_text_color(g_npp.remain, C(s->on_sv), 0);
        lv_obj_set_style_text_color(g_npp.sep, C(s->outline), 0);
        lv_obj_set_style_bg_color(g_npp.cover, C(s->schh), 0);
        if(g_npp.beam && lv_obj_get_child_count(g_npp.beam) > 0)
            lv_obj_set_style_text_color(lv_obj_get_child(g_npp.beam, 0), C(s->on_sv), 0);
        lv_obj_t *keys[4] = { g_npp.mode, g_npp.fav, g_npp.sleep, g_npp.beam };
        for(int i = 0; i < 4; i++) if(keys[i]) lv_obj_set_style_bg_color(keys[i], pressed(s->surface, s->on_surface), LV_STATE_PRESSED);
    }
    if(g_np_ppbg){
        lv_obj_set_style_image_recolor(g_np_ppbg, C(s->pc), 0);
        lv_obj_set_style_image_recolor(g_np_ppbg, pressed(s->pc, s->on_pc), LV_STATE_PRESSED);
    }
    if(g_np_pp) lv_obj_set_style_text_color(g_np_pp, C(s->on_pc), 0);
    lv_obj_t *side[2] = { g_np_prev, g_np_next };
    for(int i = 0; i < 2; i++) if(side[i]){
        lv_obj_set_style_bg_color(side[i], C(s->secc), 0);
        lv_obj_set_style_bg_color(side[i], pressed(s->secc, s->on_secc), LV_STATE_PRESSED);
        lv_obj_set_style_text_color(side[i], C(s->on_secc), 0);
    }
    if(g_np_ring){
        lv_obj_set_style_arc_color(g_np_ring, C(s->secc), LV_PART_MAIN);
        lv_obj_set_style_arc_color(g_np_ring, C(s->primary), LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(g_np_ring, C(s->primary), LV_PART_KNOB);
        lv_obj_set_style_border_color(g_np_ring, C(s->surface), LV_PART_KNOB);
    }
}
static void cover_fit(void){
    if(!g_np_cover) return;
    lv_obj_set_style_radius(g_np_cover, LV_RADIUS_CIRCLE, 0);
    if(g_np_cover_img){
        int32_t w = lv_obj_get_style_width(g_np_cover_img, 0);
        if(w > 0) lv_image_set_scale(g_np_cover_img, (uint32_t)(256 * NP_COVER / w));
    }
}
static void co_np_built(lv_obj_t *root);
static void m3e_np(const np_parts_t *p){
    const m3_scheme_t *s = S();
    track(&g_np_root, p->root);
    g_npp = *p;
    lv_obj_add_event_cb(p->root, np_gone_cb, LV_EVENT_DELETE, NULL);
    /* the blurred cover stays, under the surface at 80 %: the page takes the art's colour, the text stays readable */
    if(p->backdrop) lv_obj_set_style_image_recolor_opa(p->backdrop, 204, 0);
    /* the seek ring at the bezel (ui.c's seek band follows the ring's size): a 10 px track, a round handle */
    lv_obj_t *ring = p->ring;
    lv_obj_set_size(ring, 340, 340);
    lv_obj_center(ring);
    lv_obj_set_style_arc_width(ring, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_width(ring, 8, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(ring, 1, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(ring, 1, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(ring, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_all(ring, 4, LV_PART_KNOB);
    lv_obj_set_style_border_width(ring, 3, LV_PART_KNOB);
    lv_obj_set_style_border_opa(ring, LV_OPA_COVER, LV_PART_KNOB);
    kit_keep(ring);
    track(&g_np_ring, ring);
    /* the cover: round, small, at the top */
    lv_obj_set_size(p->cover, NP_COVER, NP_COVER);
    lv_obj_align(p->cover, LV_ALIGN_TOP_MID, 0, 20);
    lv_obj_set_style_bg_color(p->cover, C(s->schh), 0);
    track(&g_np_cover, p->cover); track(&g_np_cover_img, p->cover_img);
    kit_keep(p->cover);
    cover_fit();
    /* play order and favourite (or the book's sleep timer) either side of it */
    lv_obj_align(p->mode, LV_ALIGN_TOP_MID, -82, 46);
    lv_obj_align(p->fav, LV_ALIGN_TOP_MID, 82, 46);
    lv_obj_align(p->sleep, LV_ALIGN_TOP_MID, 82, 46);
    lv_obj_t *icons[3] = { p->mode_icon, p->fav_icon, p->sleep_icon };
    for(int i = 0; i < 3; i++) if(icons[i]){
        lv_obj_set_style_text_font(icons[i], &diskos_m3e_icon_24, 0);
        lv_obj_center(icons[i]);
    }
    lv_obj_t *round_keys[4] = { p->mode, p->fav, p->sleep, p->beam };
    for(int i = 0; i < 4; i++) if(round_keys[i]){
        lv_obj_set_style_radius(round_keys[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(round_keys[i], pressed(s->surface, s->on_surface), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(round_keys[i], LV_OPA_COVER, LV_STATE_PRESSED);
        squish(round_keys[i]);
        kit_keep(round_keys[i]);
    }
    /* text: the title, then the artist; the album line only while beaming (ui.c) */
    lv_obj_set_style_text_font(p->title, &diskos_m3e_title_22, 0);
    lv_obj_set_style_text_color(p->title, C(s->on_surface), 0);
    lv_obj_set_width(p->title, 236);
    lv_obj_align(p->title, LV_ALIGN_TOP_MID, 0, 124);
    lv_obj_set_style_text_font(p->artist, &diskos_m3e_ui_16, 0);
    lv_obj_set_style_text_color(p->artist, C(s->on_sv), 0);
    lv_obj_set_width(p->artist, 220);
    lv_obj_align(p->artist, LV_ALIGN_TOP_MID, 0, 154);
    lv_obj_set_style_text_color(p->album, C(s->on_sv), 0);
    lv_obj_align(p->album, LV_ALIGN_TOP_MID, 0, 154);
    lv_obj_add_flag(p->album, LV_OBJ_FLAG_HIDDEN);
    kit_keep(p->title); kit_keep(p->artist); kit_keep(p->album);
    /* transport (roundbar's media page): the play key a primary-container shape, previous / next tonal circles */
    lv_obj_t *bg = lv_image_create(p->root);
    lv_image_set_src(bg, shape_mask(SH_CIRCLE, NP_PP));
    lv_obj_set_size(bg, NP_PP, NP_PP);
    lv_obj_align(bg, LV_ALIGN_TOP_MID, 0, NP_KEYS_Y - NP_PP / 2);
    lv_obj_set_style_image_recolor_opa(bg, LV_OPA_COVER, 0);
    lv_obj_clear_flag(bg, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    squish(bg);
    kit_isolate(bg);
    lv_obj_move_to_index(bg, lv_obj_get_index(p->pp));
    track(&g_np_ppbg, bg);
    ui_np_pp_filled(1);                                     /* ui.c then recolours the key's (transparent) fill */
    lv_obj_set_style_bg_opa(p->pp, LV_OPA_TRANSP, 0);
    glyph_box(p->pp, &diskos_m3e_iconf_44, NP_PP);
    lv_obj_align(p->pp, LV_ALIGN_TOP_MID, 0, NP_KEYS_Y - NP_PP / 2);
    lv_obj_set_ext_click_area(p->pp, 4);
    lv_obj_add_event_cb(p->pp, pp_state_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(p->pp, pp_state_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(p->pp, pp_state_cb, LV_EVENT_PRESS_LOST, NULL);
    kit_keep(p->pp);
    track(&g_np_pp, p->pp);
    lv_obj_t *side[2] = { p->prev, p->next };
    for(int i = 0; i < 2; i++){
        glyph_box(side[i], &diskos_m3e_iconf_32, NP_SIDE);
        lv_obj_align(side[i], LV_ALIGN_TOP_MID, i ? 98 : -98, NP_KEYS_Y - NP_SIDE / 2);
        lv_obj_set_style_radius(side[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(side[i], LV_OPA_COVER, 0);
        lv_obj_set_ext_click_area(side[i], 6);
        squish(side[i]);
        kit_keep(side[i]);
    }
    track(&g_np_prev, p->prev); track(&g_np_next, p->next);
    /* times in the ring's bottom gap, tabular; Beam under them, on the centre line */
    lv_obj_t *t[3] = { p->elapsed, p->sep, p->remain };
    for(int i = 0; i < 3; i++){
        lv_obj_set_style_text_font(t[i], &diskos_m3e_ui_14, 0);
        lv_obj_set_style_text_color(t[i], C(i == 1 ? s->outline : s->on_sv), 0);
        lv_obj_set_y(t[i], 280);
        kit_keep(t[i]);
    }
    lv_obj_align(p->beam, LV_ALIGN_TOP_MID, 0, 300);
    if(lv_obj_get_child_count(p->beam) > 0) lv_obj_set_style_text_color(lv_obj_get_child(p->beam, 0), C(s->on_sv), 0);
    for(int i = 0; i < 2; i++) if(p->dots[i]) lv_obj_add_flag(p->dots[i], LV_OBJ_FLAG_HIDDEN);   /* DECORATIVE */
    g_np_playing = -1;
    np_paint();
    co_np_built(p->root);
}
static void scale_exec(void *o, int32_t v){ lv_obj_set_style_transform_scale(o, v, 0); }
static void co_play_state(int playing);
static void m3e_np_state(int playing, int have_track){
    playing = playing && have_track;
    co_play_state(playing);
    if(playing == g_np_playing) return;
    int first = g_np_playing < 0;
    g_np_playing = playing;
    if(!g_np_ppbg) return;
    /* the morph: a circle while paused, a squircle while playing, with a spring in its size */
    lv_image_set_src(g_np_ppbg, shape_mask(playing ? SH_SQUIRCLE : SH_CIRCLE, NP_PP));
    if(first || !anim_on()) return;
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a, g_np_ppbg);
    lv_anim_set_exec_cb(&a, scale_exec);
    lv_anim_set_values(&a, 224, 256);
    lv_anim_set_duration(&a, 380);
    lv_anim_set_path_cb(&a, path_spring);
    lv_anim_start(&a);
}
static void co_source_changed(void);
static void m3e_cover(lv_obj_t *cover, lv_obj_t *note, int show, int loading){
    if(!cover || !note) return;
    const m3_scheme_t *s = S();
    lv_obj_set_style_bg_color(cover, C(s->schh), 0);
    lv_label_set_text(note, loading ? LV_SYMBOL_REFRESH : LV_SYMBOL_AUDIO);
    lv_obj_set_style_text_font(note, &diskos_m3e_icon_28, 0);
    lv_obj_set_style_text_color(note, C(s->on_sv), 0);
    if(show){ lv_obj_center(note); ui_glyph_center_ink(note); }
    if(cover == g_np_cover) cover_fit();
    co_source_changed();
}

/* ================================================================ Quick Settings */
static void m3e_qs_tile(lv_obj_t *c, lv_obj_t *g, lv_obj_t *cap, int on, int toggle){
    (void)toggle;
    const m3_scheme_t *s = S();
    uint32_t bg = on ? s->primary : s->sch, fg = on ? s->on_primary : s->on_sv;
    lv_obj_set_style_radius(c, on ? LV_RADIUS_CIRCLE : 20, 0);       /* lit tiles round up */
    lv_obj_set_style_bg_color(c, C(bg), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(c, pressed(bg, fg), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(c, 0, 0);
    lv_obj_set_style_shadow_width(c, 0, 0);
    squish(c);
    if(g){
        const char *t = lv_label_get_text(g);
        const lv_font_t *f = on ? &diskos_m3e_iconf_24 : &diskos_m3e_icon_24;
        lv_font_glyph_dsc_t gd;
        if(is_glyph_text(t) && lv_font_get_glyph_dsc(f, &gd, glyph_cp(t), 0) && !gd.resolved_font->fallback)
            lv_obj_set_style_text_font(g, f, 0);
        lv_obj_set_style_text_color(g, C(fg), 0);
    }
    if(cap) lv_obj_set_style_text_color(cap, C(s->on_sv), 0);
}

/* ================================================================ the seed picker (Settings > Accent Colour) */
static lv_obj_t *g_pick_scrim;
static void pick_close(void){ if(g_pick_scrim){ lv_obj_delete_async(g_pick_scrim); g_pick_scrim = NULL; } }
static void pick_cb(lv_event_t *e){
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    int prev = seed_idx();
    pick_close();
    if(idx == prev) return;
    cfg_set_int("m3_seed", idx);
    if(ui_theme_reload_setting("settings", "m3_seed", prev) != 0) cfg_set_int("m3_seed", prev);   /* refused (a scan) */
}
static void pick_dismiss_cb(lv_event_t *e){ if(lv_event_get_target(e) == lv_event_get_current_target(e)) pick_close(); }
static void m3e_accent_picker(void){
    pick_close();
    const m3_scheme_t *cur = S();
    ui_dialog_cfg_t cfg = { .width = 248, .margin = 8, .scrim = 1, .actions = 0 };
    ui_dialog_t d = ui_dialog_create(lv_layer_top(), &cfg);
    g_pick_scrim = d.scrim;
    lv_obj_add_flag(d.scrim, LV_OBJ_FLAG_CLICKABLE);
    ui_on(d.scrim, pick_dismiss_cb, LV_EVENT_CLICKED, NULL, "m3e.seed.close", UI_REACHABLE);
    lv_obj_set_style_pad_all(d.panel, 16, 0);
    lv_obj_set_style_pad_row(d.content, 2, 0);
    lv_obj_t *h = ui_dialog_label(&d, "Colour");
    lv_obj_set_style_text_font(h, &diskos_m3e_title_22, 0);
    lv_obj_set_style_text_color(h, C(cur->on_surface), 0);
    lv_obj_set_style_pad_bottom(h, 10, 0);
    kit_keep(h);
    for(int i = 0; i <= SEED_COUNT; i++){
        lv_obj_t *row = lv_button_create(d.content);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_PCT(100), 48);
        lv_obj_set_style_bg_color(row, i == seed_idx() ? TC(SURFACE_SELECTED) : TC(SURFACE_RAISED), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        ui_on(row, pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i, "m3e.seed", UI_CORE);
        lv_obj_t *name = lv_label_create(row);
        lv_label_set_text(name, i < SEED_COUNT ? SEEDS[i].name : "From the cover");
        lv_obj_set_style_text_font(name, &diskos_m3e_ui_16, 0);
        lv_obj_set_style_text_color(name, i == seed_idx() ? C(cur->on_secc) : C(cur->on_surface), 0);
        lv_obj_align(name, LV_ALIGN_LEFT_MID, 50, 0);
        lv_obj_t *sw = lv_obj_create(row);
        lv_obj_remove_style_all(sw);
        lv_obj_set_size(sw, 24, 24);
        lv_obj_align(sw, LV_ALIGN_LEFT_MID, 14, 0);
        lv_obj_set_style_radius(sw, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);
        lv_obj_clear_flag(sw, LV_OBJ_FLAG_CLICKABLE);
        if(i < SEED_COUNT){
            m3_scheme_t sc; m3_scheme_tonal_spot(SEEDS[i].rgb, !theme_variant(), &sc);
            lv_obj_set_style_bg_color(sw, C(sc.primary), 0);
        } else {                                                        /* the cover: a picture glyph */
            lv_obj_set_style_bg_opa(sw, LV_OPA_TRANSP, 0);
            lv_obj_t *g = lv_label_create(sw);
            lv_label_set_text(g, "\xEF\x80\x81");                       /* f001 -> music_note */
            lv_obj_set_style_text_font(g, &diskos_m3e_icon_20, 0);
            lv_obj_set_style_text_color(g, C(cur->on_sv), 0);
            lv_obj_center(g);
        }
        if(i == seed_idx()){
            lv_obj_t *ck = lv_label_create(row);
            lv_label_set_text(ck, "\xEF\x80\x8C");                      /* f00c -> check */
            lv_obj_set_style_text_font(ck, &diskos_m3e_icon_20, 0);
            lv_obj_set_style_text_color(ck, C(cur->on_secc), 0);
            lv_obj_align(ck, LV_ALIGN_RIGHT_MID, -14, 0);
        }
    }
    ui_dialog_finalize(&d);
    if(anim_on()){ lv_obj_set_style_opa(d.scrim, LV_OPA_TRANSP, 0); fade(d.scrim, 1, NULL); }
}

/* ================================================================ Cover only */
/* Now Playing as the cover alone: a disc of art that turns while the music plays. The picture is the shared sharp
 * cover (360 px) or the 148 px RAM cover until it lands; each frame is rotated into an opaque buffer by a fixed-point
 * bilinear loop over the disc (saver.c's vinyl does the same and measured about 6 ms on the Disc), so LVGL draws only
 * that one opaque image. 15 frames a second; the speed eases to its target, so a pause coasts to a stop and play
 * winds back up. Static with Animations off. A tap shows the controls; they fade back out after a few idle seconds. */
#define CO_W        360
#define CO_R        172                 /* the disc's radius: nearly full-bleed, the bezel keeps a sliver */
#define CO_FPS_MS   66
#define CO_TURN_S   24                  /* one turn every 24 s while playing */
#define CO_IDLE_MS  4000
static int g_co_on = -1;                /* cfg m3_cover_only */
static lv_obj_t *g_co_img, *g_co_fps;
static uint32_t *g_co_buf;
static lv_image_dsc_t g_co_dsc;
static lv_timer_t *g_co_timer;
static float g_co_angle, g_co_speed, g_co_target;   /* degrees, degrees per frame */
static int g_co_shown;                  /* the cover view is up (controls hidden) */
static const lv_image_dsc_t *g_co_src;  /* the picture the frame came from */
static int g_co_dirty = 1;
static double g_co_rot_ms, g_co_draw_ms; static int g_co_n;

static int co_enabled(void){ if(g_co_on < 0) g_co_on = cfg_get_int("m3_cover_only", 0) ? 1 : 0; return g_co_on; }
static int co_np_visible(void){ return g_np_root && screen_current() == SCR_NOWPLAYING; }
static double now_ms(void){ struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6; }
static const lv_image_dsc_t *co_source(void){
    const lv_image_dsc_t *s = sharp_cover_get();
    if(s && s->data && s->header.w == s->header.h && s->header.cf == LV_COLOR_FORMAT_ARGB8888) return s;
    const lv_image_dsc_t *small = ui_current_cover_dsc();
    if(small && small->data && small->header.w == small->header.h && small->header.cf == LV_COLOR_FORMAT_ARGB8888) return small;
    return NULL;
}
static inline uint32_t co_lerp(uint32_t a, uint32_t b, uint32_t w){   /* per channel, w in 0..256 */
    uint32_t rb = (((a & 0x00FF00FFu) * (256 - w) + (b & 0x00FF00FFu) * w) >> 8) & 0x00FF00FFu;
    uint32_t ag = ((((a >> 8) & 0x00FF00FFu) * (256 - w) + ((b >> 8) & 0x00FF00FFu) * w)) & 0xFF00FF00u;
    return rb | ag;
}
/* one frame: the source turned by `deg`, scaled onto the disc, the surface outside, the rim anti-aliased */
__attribute__((optimize("O2")))
static void co_render(float deg){
    if(!g_co_buf) return;
    uint32_t bgc = S()->surface | 0xFF000000u;
    const lv_image_dsc_t *src = co_source();
    g_co_src = src;
    static struct { int16_t x0, x1; uint8_t a0, a1; } rows[CO_W];
    static int ready;
    if(!ready){
        for(int y = 0; y < CO_W; y++){
            float dy = y + 0.5f - CO_W / 2.f, h2 = (float)CO_R * CO_R - dy * dy;
            if(h2 <= 0){ rows[y].x0 = rows[y].x1 = 0; continue; }
            float hw = sqrtf(h2), l = CO_W / 2.f - hw, r = CO_W / 2.f + hw;
            int x0 = (int)ceilf(l), x1 = (int)floorf(r);
            rows[y].x0 = (int16_t)LV_CLAMP(0, x0, CO_W); rows[y].x1 = (int16_t)LV_CLAMP(0, x1, CO_W);
            rows[y].a0 = (uint8_t)((x0 - l) * 255); rows[y].a1 = (uint8_t)((r - x1) * 255);
        }
        ready = 1;
    }
    double t0 = now_ms();
    int sw = src ? (int)src->header.w : 0, sst = src ? (int)src->header.stride / 4 : 0;
    const uint32_t *sp = src ? (const uint32_t *)src->data : NULL;
    double a = deg * 3.14159265358979 / 180.0, k = src ? (double)sw / (2.0 * CO_R) : 0;
    int32_t c = (int32_t)lround(cos(a) * k * 65536.0), sn = (int32_t)lround(sin(a) * k * 65536.0);
    int32_t half = CO_W / 2, sh = (sw << 16) / 2;
    for(int y = 0; y < CO_W; y++){
        uint32_t *o = g_co_buf + y * CO_W;
        int x0 = rows[y].x0, x1 = rows[y].x1;
        if(x1 <= x0){ for(int x = 0; x < CO_W; x++) o[x] = bgc; continue; }
        for(int x = 0; x < x0; x++) o[x] = bgc;
        for(int x = x1; x < CO_W; x++) o[x] = bgc;
        if(!sp){ for(int x = x0; x < x1; x++) o[x] = S()->schh | 0xFF000000u; continue; }
        int32_t dy = y - half;
        int32_t u = (x0 - half) * c + dy * sn + sh, v = -(x0 - half) * sn + dy * c + sh;
        for(int x = x0; x < x1; x++, u += c, v -= sn){
            int xi = u >> 16, yi = v >> 16;
            uint32_t fx = (u >> 8) & 0xFF, fy = (v >> 8) & 0xFF;
            if((unsigned)xi >= (unsigned)(sw - 1) || (unsigned)yi >= (unsigned)(sw - 1)){   /* the picture's edge */
                if(xi < 0) xi = 0, fx = 0;
                if(yi < 0) yi = 0, fy = 0;
                if(xi >= sw - 1) xi = sw - 2, fx = 255;
                if(yi >= sw - 1) yi = sw - 2, fy = 255;
            }
            const uint32_t *q = sp + yi * sst + xi;
            o[x] = co_lerp(co_lerp(q[0], q[1], fx), co_lerp(q[sst], q[sst + 1], fx), fy) | 0xFF000000u;
        }
        /* the rim: the disc's edge pixels blended into the surface by coverage */
        if(x0 > 0) o[x0 - 1] = co_lerp(bgc, o[x0], rows[y].a0) | 0xFF000000u;
        if(x1 < CO_W) o[x1] = co_lerp(bgc, o[x1 - 1], rows[y].a1) | 0xFF000000u;
    }
    double t1 = now_ms();
    g_co_rot_ms += t1 - t0;
    lv_image_cache_drop(&g_co_dsc);
    if(g_co_img) lv_obj_invalidate(g_co_img);
    g_co_dirty = 0;
}
static void co_free(void){
    if(g_co_img) lv_image_set_src(g_co_img, NULL);
    lv_image_cache_drop(&g_co_dsc);
    free(g_co_buf); g_co_buf = NULL;
}
static int co_alloc(void){
    if(g_co_buf) return 1;
    g_co_buf = malloc((size_t)CO_W * CO_W * 4);
    if(!g_co_buf) return 0;
    memset(&g_co_dsc, 0, sizeof g_co_dsc);
    g_co_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    g_co_dsc.header.cf = LV_COLOR_FORMAT_XRGB8888;     /* opaque: LVGL draws nothing under it */
    g_co_dsc.header.w = g_co_dsc.header.h = CO_W;
    g_co_dsc.header.stride = CO_W * 4;
    g_co_dsc.data = (const uint8_t *)g_co_buf;
    g_co_dsc.data_size = (uint32_t)CO_W * CO_W * 4;
    g_co_dirty = 1;
    return 1;
}
/* the cost, for the preview's screenshots and the log: rotation and LVGL's own redraw, per frame */
static double g_refr_t0;
static void co_refr_cb(lv_event_t *e){
    if(!g_co_shown || !g_co_timer) return;
    if(lv_event_get_code(e) == LV_EVENT_REFR_START) g_refr_t0 = now_ms();
    else if(g_refr_t0 > 0){ g_co_draw_ms += now_ms() - g_refr_t0; g_refr_t0 = 0; }
}
static void co_tick(lv_timer_t *t){
    (void)t;
    if(!g_co_img || !g_co_shown || !co_np_visible()){ return; }
    if(!g_co_buf && !co_alloc()) return;
    if(co_source() != g_co_src) g_co_dirty = 1;
    if(anim_on()){
        g_co_speed += (g_co_target - g_co_speed) * 0.1f;       /* ease toward the target: a coast, a wind-up */
        if(fabsf(g_co_speed - g_co_target) < 0.002f) g_co_speed = g_co_target;
    } else g_co_speed = 0;
    if(g_co_speed != 0){ g_co_angle = fmodf(g_co_angle + g_co_speed, 360.f); g_co_dirty = 1; }
    if(!g_co_dirty) return;
    co_render(g_co_angle);
    if(++g_co_n >= 45){                                        /* every 3 s: the average frame cost */
        double rot = g_co_rot_ms / g_co_n, draw = g_co_draw_ms / g_co_n;
        fprintf(stderr, "m3e cover-only: rotate %.2f ms, redraw %.2f ms per frame\n", rot, draw);
        if(g_co_fps){ char b[64]; snprintf(b, sizeof b, "%.1f + %.1f ms", rot, draw); lv_label_set_text(g_co_fps, b); }
        g_co_rot_ms = g_co_draw_ms = 0; g_co_n = 0;
    }
}
static void co_idle_tick(lv_timer_t *t){
    (void)t;
    if(!g_co_img || g_co_shown || !co_enabled() || !co_np_visible()) return;
    if(lv_display_get_inactive_time(NULL) < CO_IDLE_MS || ui_np_overlay_active()) return;
    g_co_shown = 1;                                            /* the controls fade back under the cover */
    lv_obj_remove_flag(g_co_img, LV_OBJ_FLAG_HIDDEN);
    g_co_dirty = 1; co_tick(NULL);
    fade(g_co_img, 1, NULL);
}
static void co_hidden_cb(lv_anim_t *a){
    if(a && a->var == g_co_img && !g_co_shown && g_co_img) lv_obj_add_flag(g_co_img, LV_OBJ_FLAG_HIDDEN);
    else if(!a && g_co_img && !g_co_shown) lv_obj_add_flag(g_co_img, LV_OBJ_FLAG_HIDDEN);
}
static void co_tap_cb(lv_event_t *e){
    (void)e;
    if(!g_co_img || !g_co_shown) return;
    g_co_shown = 0;                                            /* show the controls */
    lv_display_trigger_activity(NULL);
    fade(g_co_img, 0, co_hidden_cb);
}
static void co_delete_cb(lv_event_t *e){
    (void)e;
    co_free();
    g_co_img = NULL; g_co_fps = NULL; g_co_shown = 0;
    if(g_co_timer){ lv_timer_delete(g_co_timer); g_co_timer = NULL; }
}
static void co_np_built(lv_obj_t *root){
    if(!co_enabled()) return;
    static int refr_hooked;
    if(!refr_hooked && lv_display_get_default()){
        lv_display_add_event_cb(lv_display_get_default(), co_refr_cb, LV_EVENT_REFR_START, NULL);
        lv_display_add_event_cb(lv_display_get_default(), co_refr_cb, LV_EVENT_REFR_READY, NULL);
        refr_hooked = 1;
    }
    lv_obj_t *img = lv_image_create(root);
    lv_obj_set_size(img, CO_W, CO_W);
    lv_obj_set_pos(img, 0, 0);
    lv_obj_add_flag(img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(img, LV_OBJ_FLAG_SCROLLABLE);
    ui_on(img, co_tap_cb, LV_EVENT_CLICKED, NULL, "np.cover_only.tap", UI_DECORATIVE);
    lv_obj_add_event_cb(img, co_delete_cb, LV_EVENT_DELETE, NULL);
    kit_isolate(img);
    g_co_img = img;
    if(co_alloc()) lv_image_set_src(img, &g_co_dsc);
    if(getenv("DISKOS_M3E_FRAMETIME")){                        /* the preview's cost readout, on the screenshot */
        g_co_fps = lv_label_create(img);
        lv_label_set_text(g_co_fps, "");
        lv_obj_set_style_text_font(g_co_fps, &diskos_m3e_ui_14, 0);
        lv_obj_set_style_text_color(g_co_fps, C(S()->inverse_on_surface), 0);
        lv_obj_set_style_bg_color(g_co_fps, C(S()->inverse_surface), 0);
        lv_obj_set_style_bg_opa(g_co_fps, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(g_co_fps, 12, 0);
        lv_obj_set_style_pad_hor(g_co_fps, 10, 0);
        lv_obj_set_style_pad_ver(g_co_fps, 4, 0);
        lv_obj_align(g_co_fps, LV_ALIGN_BOTTOM_MID, 0, -28);
    }
    g_co_shown = 1;
    g_co_dirty = 1;
    if(!g_co_timer){
        g_co_timer = lv_timer_create(co_tick, CO_FPS_MS, NULL);
        lv_timer_t *idle = lv_timer_create(co_idle_tick, 500, NULL);
        (void)idle;
    }
    sharp_cover_request();
}
static void co_play_state(int playing){
    g_co_target = playing ? 360.f * CO_FPS_MS / (CO_TURN_S * 1000.f) : 0.f;
}
static void co_source_changed(void){
    g_co_dirty = 1;
    if(co_enabled()) sharp_cover_request();
}
static int m3e_np_cover_hit(int x, int y){
    (void)x; (void)y;
    return g_co_img && g_co_shown && !lv_obj_has_flag(g_co_img, LV_OBJ_FLAG_HIDDEN) && co_np_visible();
}
static int m3e_keep_sharp(void){ return co_enabled() && g_co_img != NULL; }

/* the Options row: "Cover only", a switch; the choice is remembered */
static void co_row_cb(lv_event_t *e){
    lv_obj_t *row = lv_event_get_current_target(e);
    int on = !co_enabled();
    cfg_set_int("m3_cover_only", on);
    g_co_on = on;
    lv_obj_t *sw = lv_obj_get_child(row, 1);
    if(sw){ if(on) lv_obj_add_state(sw, LV_STATE_CHECKED); else lv_obj_remove_state(sw, LV_STATE_CHECKED); }
    if(g_np_root){
        if(on && !g_co_img) co_np_built(g_np_root);
        else if(!on && g_co_img){ lv_obj_delete(g_co_img); }
    }
    screen_back();                                             /* back to Now Playing, which shows the change */
}
static void m3e_np_menu(lv_obj_t *list){
    if(!list || ui_receiver_active()) return;
    lv_obj_t *row = lv_button_create(list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, 268, 52);
    lv_obj_set_style_bg_color(row, TC(SURFACE), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    ui_on(row, co_row_cb, LV_EVENT_CLICKED, NULL, "np.cover_only", UI_DECORATIVE);
    lv_obj_t *l = lv_label_create(row);
    lv_label_set_text(l, "Cover only");
    lv_obj_set_pos(l, 16, 16);
    lv_obj_set_style_text_font(l, TF(USER_16), 0);
    lv_obj_set_style_text_color(l, TC(TEXT_PRIMARY), 0);
    lv_obj_t *sw = lv_switch_create(row);
    theme_settings_switch(sw);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, -12, 0);
    lv_obj_clear_flag(sw, LV_OBJ_FLAG_CLICKABLE);              /* the row is the target */
    if(co_enabled()) lv_obj_add_state(sw, LV_STATE_CHECKED);
    /* after "Full-screen Art", its sibling */
    for(uint32_t i = 0; i < lv_obj_get_child_count(list); i++){
        lv_obj_t *r = lv_obj_get_child(list, (int32_t)i), *t = lv_obj_get_child_count(r) ? lv_obj_get_child(r, 0) : NULL;
        if(t && lv_obj_check_type(t, &lv_label_class) && !strcmp(lv_label_get_text(t), tr("Full-screen Art"))){
            lv_obj_move_to_index(row, (int32_t)i + 1);
            break;
        }
    }
}

/* ================================================================ the album colour */
static void m3e_accent(lv_color_t accent){
    (void)accent;
    if(seed_idx() != SEED_COVER) return;
    uint32_t seed = g_cover_seed;
    theme_palette_follow(seed);
    scheme_refresh();
    if(cfg_get_int("m3_cover_last", -1) != (int)seed) cfg_set_int("m3_cover_last", (int)seed);
    home_paint();
    np_paint();
    g_co_dirty = 1;
}

const theme_kit_t theme_kit_m3e = {
    .id = "m3e", .header = m3e_header, .style = m3e_style, .home = m3e_home, .home_progress = m3e_home_progress,
    .nowplaying = m3e_np, .np_state = m3e_np_state, .np_cover_state = m3e_cover, .qs_tile = m3e_qs_tile,
    .accent = m3e_accent, .toggle = m3e_toggle, .toast = m3e_toast, .np_menu = m3e_np_menu,
    .np_cover_hit = m3e_np_cover_hit, .accent_picker = m3e_accent_picker, .keep_sharp_cover = m3e_keep_sharp,
};
