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
 * - Now Playing: the cover as the backdrop, scaled once per picture with the scrim baked in, the page over it.
 * - Cover only (a chip on Now Playing): the page put away, just the cover, round and full-bleed, turning slowly like a
 *   disc while playing and coasting to a stop on pause; a tap brings the page back. The rotation is a fixed-point
 *   bilinear loop into an opaque buffer (as the vinyl saver's), so LVGL only copies it.
 * Seek handling, actions and the CORE/REACHABLE controls stay in ui.c / home.c / main.c: this file moves and paints. */
#include "theme.h"
#include "theme_kit.h"
#include "rowpool.h"
#include "theme_fonts.h"
#include "screens.h"
#include "config.h"
#include "ui_dialog.h"
#include "m3_color.h"
#include "i18n.h"
#include "lvgl/src/display/lv_display_private.h"
#include "m3_loader.h"   /* the redraw readout counts the invalid areas */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* The kit's text faces are Latin-only subsets of Google Sans Flex: every one the kit sets directly goes through txt(),
 * a copy chained to the same international/CJK fallback the font roles have (Montserrat/Noto for accents and Cyrillic,
 * the stock Source Han Sans TTC at the face's size for Japanese, Chinese and Korean, then the built-in CJK subset;
 * Indic, Hebrew and Arabic shaped by indic.c). Without it a Japanese title showed as boxes. */
static const lv_font_t *txt(const lv_font_t *raw){
    static const struct { const lv_font_t *raw; uint8_t px; } FACES[] = {
        { &diskos_m3e_ui_12, 12 }, { &diskos_m3e_ui_14, 14 }, { &diskos_m3e_ui_16, 16 }, { &diskos_m3e_ui_18, 18 },
        { &diskos_m3e_ui_20, 20 }, { &diskos_m3e_ui_24, 24 }, { &diskos_m3e_title_22, 22 }, { &diskos_m3e_title_28, 28 },
        { &diskos_m3e_btn_14, 14 }, { &diskos_m3e_btn_16, 16 } };
    static lv_font_t tf[sizeof FACES / sizeof FACES[0]], ft[sizeof FACES / sizeof FACES[0]];
    for(unsigned i = 0; i < sizeof FACES / sizeof FACES[0]; i++)
        if(FACES[i].raw == raw){
            if(!tf[i].get_glyph_dsc) theme_face_chain(raw, FACES[i].px, &tf[i], &ft[i]);
            return &tf[i];
        }
    return raw;
}
#define TXT(name) txt(&diskos_m3e_##name)
static int is_face(const lv_font_t *f, const lv_font_t *raw){ return f && (f == raw || f == txt(raw)); }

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
    if(is_face(f, &diskos_m3e_ui_14) || is_face(f, &diskos_m3e_ui_12)) lv_obj_set_style_text_font(l, TXT(btn_14), 0);
    else if(is_face(f, &diskos_m3e_ui_16) || is_face(f, &diskos_m3e_ui_18)) lv_obj_set_style_text_font(l, TXT(btn_16), 0);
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
/* the gap to the neighbouring linked row above (dir -1) or below (+1); -1 = none (the group ends).
 * By place, not by child order: a pooled list (rowpool.c) reuses its rows in any order, and a list's own rows (an
 * album's "All Songs", the header) come before the pool's. A pooled row knows its neighbours from its index: it has one
 * above unless it is the first and one below unless it is the last of the whole list, bound or not (rows are bound a
 * window at a time, so the real ends get the 20 px corners and no row in between ever does). */
static int link_gap(lv_obj_t *o, int dir){
    lv_obj_t *p = lv_obj_get_parent(o);
    if(!p) return -1;
    row_slot_t *slot = row_pool_slot(o);
    int idx = slot ? row_slot_index(slot) : -1;
    if(idx >= 0 && ((dir > 0 && idx < slot->pool->count - 1) || (dir < 0 && idx > 0)))
        return slot->pool->pitch - slot->pool->height;
    lv_area_t a; lv_obj_get_coords(o, &a);
    int best = -1;
    for(uint32_t i = 0, n = lv_obj_get_child_count(p); i < n; i++){
        lv_obj_t *nb = lv_obj_get_child(p, (int32_t)i);
        if(nb == o || !is_linked(nb)) continue;
        lv_area_t b; lv_obj_get_coords(nb, &b);
        if(a.x1 != b.x1 || a.x2 != b.x2) continue;
        int gap = dir < 0 ? a.y1 - b.y2 - 1 : b.y1 - a.y2 - 1;
        if(gap >= 0 && gap <= 16 && (best < 0 || gap < best)) best = gap;
    }
    return best;
}
/* The row's whole shape (fill, state layer, key-focus ring) is drawn here with the row's own corners (6 px inside a
 * group, 20 px at its ends): LVGL's border and outline would use one radius for all four. A selected row is its
 * secondary-container fill; the accent ring a screen adds (Audio Source's current source) is not drawn. */
static void row_fill(lv_obj_t *o, lv_layer_t *layer, lv_color_t c){
    lv_area_t a; lv_obj_get_coords(o, &a);
    int up = link_gap(o, -1), dn = link_gap(o, 1);
    if(up > LINK_GAP) a.y1 -= (up - LINK_GAP) / 2;
    if(dn > LINK_GAP) a.y2 += (dn - LINK_GAP + 1) / 2;
    int rt = up >= 0 ? LINK_INNER : LINK_OUTER, rb = dn >= 0 ? LINK_INNER : LINK_OUTER;
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
    d.bg_color = c; d.bg_opa = LV_OPA_COVER;
    if(lv_obj_get_state(o) & LV_STATE_FOCUS_KEY){   /* key navigation: the primary ring just outside the shape */
        d.outline_width = 2; d.outline_pad = 2; d.outline_color = C(S()->primary); d.outline_opa = LV_OPA_COVER;
    }
    lv_area_t keep = layer->_clip_area, half;
    int mid = (a.y1 + a.y2) / 2;
    for(int k = 0; k < 2; k++){
        half = keep;
        if(k == 0){ if(half.y2 > mid) half.y2 = mid; d.radius = rt; }
        else { if(half.y1 < mid + 1) half.y1 = mid + 1; d.radius = rb; }
        if(d.outline_width){ if(k == 0) half.y1 = keep.y1; else half.y2 = keep.y2; }   /* the ring reaches past the row */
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
    /* A recycled list row (rowpool / kit_row_recycle) comes back with its styles removed but its draw callback kept:
     * its colour is styled again every time, or row_draw fills it with LVGL's default bg colour (white). */
    int again = is_linked(o);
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
    /* row_draw draws the focus outline itself with the row's corners; LVGL's border and outline stay invisible (a
     * screen may set a ring's width and colour later, as Audio Source does after a switch, never its opacity) */
    lv_obj_set_style_border_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(o, LV_OPA_TRANSP, LV_STATE_PRESSED);
    lv_obj_set_style_border_side(o, LV_BORDER_SIDE_NONE, 0);         /* nor does it move the row's text inwards */
    lv_obj_set_style_border_side(o, LV_BORDER_SIDE_NONE, LV_STATE_PRESSED);
    lv_obj_set_style_outline_opa(o, LV_OPA_TRANSP, LV_STATE_FOCUSED);
    lv_obj_set_style_outline_opa(o, LV_OPA_TRANSP, LV_STATE_FOCUS_KEY);
    lv_obj_set_style_outline_opa(o, LV_OPA_TRANSP, LV_STATE_FOCUS_KEY | LV_STATE_PRESSED);
    lv_obj_set_style_radius(o, LINK_INNER, 0);
    if(again){ lv_obj_invalidate(o); return; }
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
/* the lists round_list grew: each one's own end padding and the padding set here */
typedef struct { lv_obj_t *obj; int32_t base, applied; } round_pad_t;
static round_pad_t g_round_pad[16];
static void round_pad_gone(lv_event_t *e){
    lv_obj_t *o = lv_event_get_target_obj(e);
    for(unsigned i = 0; i < sizeof g_round_pad / sizeof g_round_pad[0]; i++)
        if(g_round_pad[i].obj == o) g_round_pad[i].obj = NULL;
}
static round_pad_t *round_pad_find(lv_obj_t *o){   /* o's entry, a new one, else NULL (table full: leave o alone) */
    round_pad_t *free_e = NULL;
    for(unsigned i = 0; i < sizeof g_round_pad / sizeof g_round_pad[0]; i++){
        if(g_round_pad[i].obj == o) return &g_round_pad[i];
        if(!g_round_pad[i].obj && !free_e) free_e = &g_round_pad[i];
    }
    if(free_e){ free_e->obj = NULL; lv_obj_add_event_cb(o, round_pad_gone, LV_EVENT_DELETE, NULL); }
    return free_e;
}
/* A screen's scrolling list ends on the glass, not on a straight line: the screens size their lists to stop above the
 * round bottom bezel (and pad the end so the last row scrolls clear of it), which leaves a square cut across the
 * circle. Here such a list runs on to the bottom of the screen, its end padding grown by as much, so rows slide under
 * the round edge and the glass itself clips them. Only full-screen pages' own lists (a dialog keeps its panel's edge);
 * idempotent (a list already reaching the bottom is left alone), so a restyle or the header fit can run again. */
static void round_list(lv_obj_t *o){
    if(lv_obj_check_type(o, &lv_label_class) || !lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE)) return;
    if(!(lv_obj_get_scroll_dir(o) & LV_DIR_BOTTOM) || under_top_layer(o)) return;
    lv_obj_t *p = lv_obj_get_parent(o);
    if(!p || lv_obj_get_width(p) != 360 || lv_obj_get_height(p) != 360) return;
    int32_t w = lv_obj_get_width(o), h = lv_obj_get_height(o);
    if(w < 200 || h < 120 || lv_obj_get_style_height(o, 0) == LV_SIZE_CONTENT) return;
    int32_t bottom = lv_obj_get_y(o) + lv_obj_get_style_translate_y(o, 0) + h;
    if(bottom <= 240 || bottom >= 360) return;
    /* nothing of the page's own below it (a button row under a list keeps the list's end) */
    int32_t x1 = lv_obj_get_x(o), x2 = x1 + w;
    for(uint32_t i = 0, n = lv_obj_get_child_count(p); i < n; i++){
        lv_obj_t *c = lv_obj_get_child(p, (int32_t)i);
        if(c == o || lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN) || lv_obj_has_flag(c, LV_OBJ_FLAG_FLOATING)) continue;
        int32_t cy = lv_obj_get_y(c) + lv_obj_get_style_translate_y(c, 0), cx = lv_obj_get_x(c), cw = lv_obj_get_width(c);
        if(cw >= 340 || lv_obj_get_height(c) >= 340) continue;          /* a full-screen layer, not part of the page */
        if(cw <= 64 && lv_obj_get_height(c) <= 16 && !lv_obj_get_event_count(c)) continue;   /* page dots */
        if(cy >= bottom - 4 && cy < 360 && cx < x2 && cx + cw > x1) return;
    }
    /* absolute, never added on top of itself: the end padding is the screen's own (remembered the first time, and
     * again whenever the screen sets a new one) plus the extra height. A list whose height the screen's layout holds
     * (it stays above the bottom) used to gain the same few px of padding before every redraw, so it scrolled on
     * and on past its last row. */
    int32_t extra = 360 - bottom, pad = lv_obj_get_style_pad_bottom(o, 0);
    round_pad_t *e = round_pad_find(o);
    if(!e) return;
    if(!e->obj || pad != e->applied){ e->obj = o; e->base = pad; }
    e->applied = e->base + extra;
    if(pad != e->applied) lv_obj_set_style_pad_bottom(o, e->applied, 0);
    lv_obj_set_height(o, h + extra);
    ui_headers_body_height(o, h + extra);
}
/* after every styling pass (before each redraw): the visible page's lists, also when a screen sized one again */
static void m3e_pass_end(void){
    lv_obj_t *root = screen_get_root(screen_current());
    if(!root) return;
    for(uint32_t i = 0, n = lv_obj_get_child_count(root); i < n; i++) round_list(lv_obj_get_child(root, (int32_t)i));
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
        lv_obj_set_style_text_font(o, TXT(btn_14), 0);
        lv_obj_set_style_text_color(o, C(s->on_sv), 0);
        break;
    case KIT_BUTTON: case KIT_ICON_BUTTON: {
        lv_obj_t *p = lv_obj_get_parent(o);
        if(p && ui_dialog_part_of(p) == UI_DLG_ACTIONS){ dialog_button(o); break; }
        lv_obj_set_style_border_width(o, 0, 0);
        lv_obj_set_style_shadow_width(o, 0, 0);
        lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
        /* a key of a full-screen picker drawn over a translucent veil (the Library's A-Z jump): the veil becomes the
         * surface, each key a container pill on it */
        static lv_obj_t *veil;
        if(p && !under_top_layer(o) && lv_obj_get_width(p) == 360 && lv_obj_get_height(p) == 360 && lv_obj_get_parent(p)
           && lv_obj_get_style_bg_opa(p, 0) > LV_OPA_10 && (p == veil || lv_obj_get_style_bg_opa(p, 0) < LV_OPA_COVER)
           && lv_obj_get_width(o) <= 64 && lv_obj_get_height(o) <= 64){
            if(p != veil) track(&veil, p);
            lv_obj_set_style_bg_color(p, C(s->surface), 0);
            lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
            fill_button(o, s->sch, s->on_surface);
            squish(o);
            break;
        }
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
            lv_obj_set_style_text_font(o, TXT(title_28), 0);     /* big words and numbers (the volume readout) */
        break;
    }
    default: break;
    }
}

/* A switch row's trailing edge: the switch ends where an action row's chevron ink ends (Settings draws the chevron
 * right-aligned to x 250 of its 268 px row, so its ink ends the glyph's right bearing short of that). The screens
 * place their switches for a 44 x 24 one; before the next frame each Material switch in a row is moved so its right
 * edge sits at that inset (vertical centring is the screens' own: Settings centres on the caption line). */
static lv_obj_t *g_sw_pending[16];
static int row_trail(void){
    static int trail = -1;
    if(trail < 0){
        lv_font_glyph_dsc_t g;
        int rb = lv_font_get_glyph_dsc(&diskos_m3e_icon_24, &g, 0xF054, 0) ? g.adv_w - g.ofs_x - g.box_w : 6;
        trail = 268 - 250 + (rb > 0 ? rb : 0);
    }
    return trail;
}
static void sw_fix_cb(lv_event_t *e){
    (void)e;
    for(int i = 0; i < (int)(sizeof g_sw_pending / sizeof g_sw_pending[0]); i++){
        lv_obj_t *sw = g_sw_pending[i];
        if(!sw) continue;
        g_sw_pending[i] = NULL;
        lv_obj_remove_event_cb_with_user_data(sw, forget_cb, &g_sw_pending[i]);
        lv_obj_t *row = lv_obj_get_parent(sw);
        if(!row || lv_obj_get_style_layout(row, 0) != LV_LAYOUT_NONE) continue;   /* a flex row places it itself */
        lv_obj_update_layout(row);
        lv_area_t r, a; lv_obj_get_coords(row, &r); lv_obj_get_coords(sw, &a);
        if(lv_area_get_width(&r) < 200) continue;
        int dx = (r.x2 - row_trail()) - a.x2;
        if(dx) lv_obj_set_x(sw, lv_obj_get_style_x(sw, 0) + dx);
    }
}
static void sw_pending_add(lv_obj_t *sw){
    static int hooked;
    if(!hooked && lv_display_get_default()){
        lv_display_add_event_cb(lv_display_get_default(), sw_fix_cb, LV_EVENT_REFR_START, NULL);
        hooked = 1;
    }
    for(int i = 0; i < (int)(sizeof g_sw_pending / sizeof g_sw_pending[0]); i++)
        if(!g_sw_pending[i]){ track(&g_sw_pending[i], sw); return; }
}

/* the shared Settings switch, M3: a 52 x 32 track (outlined when off), a 16 px knob that grows to 24 px when on */
static void m3e_toggle(lv_obj_t *sw){
    const m3_scheme_t *s = S();
    motion_init();
    kit_keep(sw);
    sw_pending_add(sw);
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
    lv_obj_set_style_text_font(label, TXT(ui_14), 0);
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

/* every page's header on one centre line (the kit's toolbars): ui_headers_fit leaves a one-line title's box at y 32,
 * whose capitals then sat 3 to 4 px under Back's arrow (centred in its 40 px target at y 24). The title moves by its own
 * face's cap height so the two centres meet; the box (and so the gap to the first row) stays where it was. Titles set
 * lower (two lines) and dialog headings are left alone. */
#define HDR_LINE_Y2 (2 * 24 + 40 - 1)      /* twice Back's centre: rows 24..63 */
static void m3e_title_placed(lv_obj_t *t){
    if(lv_obj_get_user_data(t) != (void *)&theme_title_tag) return;
    int ty = lv_obj_get_style_translate_y(t, 0);
    int y = lv_obj_get_y(t) - ty;
    const lv_font_t *f = lv_obj_get_style_text_font(t, 0);
    lv_font_glyph_dsc_t g;
    int lh = f ? lv_font_get_line_height(f) : 0;
    int want = 0;
    if(y == 32 && f && lv_obj_get_height(t) <= lh + 12 && lv_font_get_glyph_dsc(f, &g, 'H', 0) && g.box_h > 0){
        int top = y + lv_obj_get_style_pad_top(t, 0) + (lh - f->base_line) - g.ofs_y - g.box_h;   /* the capitals' first row */
        int cap2 = 2 * top + g.box_h - 1;                                                        /* twice their centre */
        want = (HDR_LINE_Y2 - cap2) / 2;
    }
    if(want != ty){ lv_obj_set_style_translate_y(t, want, 0); lv_obj_update_layout(t); }
}

/* the kit's shape loader (m3_loader.c) in this scheme's colours; the styling pass leaves it as made */
static lv_obj_t *m3e_loader(lv_obj_t *parent, int small, int contained){
    const m3_scheme_t *s = S();
    lv_obj_t *o = m3_loader_create(parent, small, contained, C(contained ? s->on_pc : s->primary), C(s->pc));
    if(o) kit_isolate(o);
    return o;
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
static void home_loading_apply(void), np_loading_apply(void), co_loading_apply(void);   /* the loader in the play keys (below) */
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
    lv_obj_set_style_text_font(p->date, TXT(ui_16), 0);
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
            lv_obj_set_style_text_font(c, TXT(btn_16), 0);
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
    lv_obj_set_style_text_font(p->np_title, TXT(ui_16), 0);
    lv_obj_set_style_text_color(p->np_title, C(s->on_surface), 0);
    lv_obj_set_pos(p->np_artist, 66, 32); lv_obj_set_width(p->np_artist, 128);
    lv_obj_set_style_text_font(p->np_artist, TXT(ui_14), 0);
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
    home_loading_apply();
    lv_obj_invalidate(np);
}

/* ================================================================ Now Playing */
/* The cover as backdrop: the album cover fills the round screen and the page sits on it. The picture is scaled once
 * per cover into an opaque 360 px buffer with the scrim baked in (the surface colour rising from the middle toward the
 * bottom, so the text and the keys below read on on_surface, and a soft band under the bezel's seek ring), so LVGL
 * only copies it, and a ring, time or title update repaints just its own small box. No cover: a primary-container
 * surface with a large music note in its place. The scrim and every control are the scheme's roles: the seed's
 * (Blue by default) or, only with "From the cover", the art's own scheme.
 * Over it: the title and artist just below the middle, roundbar's transport row (previous / next secondary-container
 * circles, the play key a primary-container circle that turns into a squircle while playing), the times under it,
 * and four small chips on an arc at the top (play order, favourite or the book's sleep timer, Beam, Cover only). */
#define NP_W        360
#define NP_PP       76                  /* the play key */
#define NP_SIDE     56                  /* previous / next */
#define NP_KEYS_Y   270                 /* the transport's centre line */
#define NP_KEY_GAP  14                  /* between the play key and its neighbours */
#define NP_TITLE_Y  172                 /* the title's top: its middle a little below the screen's */
#define NP_ARTIST_Y 201
#define NP_TIMES_Y  314
#define NP_CHIP     40                  /* the top chips (48 px targets), evenly on an arc concentric with the glass: */
#define NP_CHIP_R   126                 /* its radius (a target's outer edge 150 px out, inside the ring's 158) */
#define NP_CHIP_STEP 25.0               /* and the angle between neighbours (55 px apart), the row centred on the top */
#define NP_RING_D   340                 /* the seek ring (ui.c's seek band follows its size) */
/* the baked scrim: none above SCRIM_Y0, rising to SCRIM_MAX at SCRIM_Y1 (smoothstep), SCRIM_END at the bottom */
#define SCRIM_Y0    96
#define SCRIM_Y1    214
#define SCRIM_MAX   237                 /* 93 % */
#define SCRIM_END   247                 /* 97 % */
#define BAND_R0     146                 /* the band under the ring: from this radius ... */
#define BAND_R1     156                 /* ... to full strength here, to the glass */
#define BAND_A      120                 /* 47 % */
static lv_obj_t *g_np_root, *g_np_pp, *g_np_ppbg, *g_np_prev, *g_np_next, *g_np_ring, *g_np_bd, *g_np_co_btn;
static lv_obj_t *g_np_chips[4];         /* mode, fav, sleep, beam (ui.c's) */
static unsigned g_np_chip_mask = ~0u;    /* which of mode, fav, sleep, beam, Cover only were shown at the last layout */
static int g_np_playing = -1;

static void pp_state_cb(lv_event_t *e){   /* the play key's shape follows the label's press (squish + lighten) */
    if(!g_np_ppbg) return;
    lv_event_code_t c = lv_event_get_code(e);
    if(c == LV_EVENT_PRESSED) lv_obj_add_state(g_np_ppbg, LV_STATE_PRESSED);
    else lv_obj_remove_state(g_np_ppbg, LV_STATE_PRESSED);
}
static np_parts_t g_npp;               /* Now Playing's parts while it exists */

/* ---- the backdrop buffer ---- */
static uint32_t *g_bd_buf;
static lv_image_dsc_t g_bd_dsc;
static lv_timer_t *g_bd_timer;
static int g_bd_dirty = 1;
static const void *g_bd_src_data;      /* the pixels the buffer was made from (NULL = no cover) */
static uint32_t g_bd_surface, g_bd_pc;  /* and the scheme it was made with */
static double g_bd_ms;                  /* the last build's cost */

static int np_visible(void){ return g_np_root && screen_current() == SCR_NOWPLAYING; }
static double now_ms(void){ struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6; }
static inline uint32_t co_lerp(uint32_t a, uint32_t b, uint32_t w){   /* per channel, w in 0..256 */
    uint32_t rb = (((a & 0x00FF00FFu) * (256 - w) + (b & 0x00FF00FFu) * w) >> 8) & 0x00FF00FFu;
    uint32_t ag = ((((a >> 8) & 0x00FF00FFu) * (256 - w) + ((b >> 8) & 0x00FF00FFu) * w)) & 0xFF00FF00u;
    return rb | ag;
}
/* the picture Now Playing shows now: the sharp 360 px cover, else this track's 148 px RAM cover (ui.c's choice) */
static const lv_image_dsc_t *np_picture(void){
    const lv_image_dsc_t *s = sharp_cover_get();
    if(s && s->data && s->header.w >= 16 && s->header.h >= 16 &&
       (s->header.cf == LV_COLOR_FORMAT_ARGB8888 || s->header.cf == LV_COLOR_FORMAT_XRGB8888)) return s;
    if(!g_npp.cover_img) return NULL;
    const void *src = lv_image_get_src(g_npp.cover_img);
    if(!src || lv_image_src_get_type(src) != LV_IMAGE_SRC_VARIABLE) return NULL;
    const lv_image_dsc_t *d = src;
    if(d->data && d->header.w >= 16 && d->header.h >= 16 &&
       (d->header.cf == LV_COLOR_FORMAT_ARGB8888 || d->header.cf == LV_COLOR_FORMAT_XRGB8888)) return d;
    return NULL;
}
/* no cover: the music note (Material Symbols' filled music_note, 64 px), drawn once into the buffer between the chips
 * and the title */
#define NOTE_CY 128
static void bd_note(uint32_t ink){
    lv_font_glyph_dsc_t g;
    if(!lv_font_get_glyph_dsc(&diskos_m3e_note_64, &g, 0xF001, 0) || !g.box_w || !g.box_h) return;
    lv_draw_buf_t *mb = lv_draw_buf_create(g.box_w, g.box_h, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO);
    if(!mb) return;
    if(lv_font_get_glyph_bitmap(&g, mb)){                   /* (it fills and returns the draw buffer) */
        int stride = (int)mb->header.stride, x0 = NP_W / 2 - g.box_w / 2, y0 = NOTE_CY - g.box_h / 2;
        for(int y = 0; y < g.box_h; y++){
            const uint8_t *m = mb->data + y * stride;
            uint32_t *o = g_bd_buf + (y0 + y) * NP_W + x0;
            for(int x = 0; x < g.box_w; x++) if(m[x]) o[x] = co_lerp(o[x], ink, (uint32_t)(m[x] + (m[x] >> 7))) | 0xFF000000u;
        }
    }
    lv_draw_buf_destroy(mb);
}
/* one build: the cover scaled to cover the square (centred), or the tonal surface and the note; then the scrim */
__attribute__((optimize("O2")))
static void bd_render(void){
    if(!g_bd_buf) return;
    const m3_scheme_t *s = S();
    const lv_image_dsc_t *src = np_picture();
    double t0 = now_ms();
    uint32_t surf = s->surface | 0xFF000000u;
    static uint8_t row_a[NP_W];
    for(int y = 0; y < NP_W; y++){
        int a;
        if(y <= SCRIM_Y0) a = 0;
        else if(y < SCRIM_Y1){
            int t = (y - SCRIM_Y0) * 1024 / (SCRIM_Y1 - SCRIM_Y0);                 /* 0..1024 */
            int st = (int)(((int64_t)t * t * (3 * 1024 - 2 * t)) >> 20);          /* smoothstep, 0..1024 */
            a = SCRIM_MAX * st / 1024;
        } else a = SCRIM_MAX + (SCRIM_END - SCRIM_MAX) * (y - SCRIM_Y1) / (NP_W - 1 - SCRIM_Y1);
        row_a[y] = (uint8_t)a;
    }
    if(src){
        int sw = (int)src->header.w, sh = (int)src->header.h, sst = (int)src->header.stride / 4;
        const uint32_t *sp = (const uint32_t *)src->data;
        int side = sw < sh ? sw : sh;
        int32_t k = (int32_t)(((int64_t)side << 16) / NP_W);                     /* source px per screen px, 16.16 */
        int32_t ox = ((sw - side) << 16) / 2 + k / 2 - 32768, oy = ((sh - side) << 16) / 2 + k / 2 - 32768;
        for(int y = 0; y < NP_W; y++){
            uint32_t *o = g_bd_buf + y * NP_W;
            int32_t v = oy + y * k; if(v < 0) v = 0;
            int yi = v >> 16; uint32_t fy = (v >> 8) & 0xFF;
            if(yi >= sh - 1){ yi = sh - 2; fy = 255; }
            const uint32_t *r0 = sp + yi * sst, *r1 = r0 + sst;
            int32_t u = ox;
            for(int x = 0; x < NP_W; x++, u += k){
                int32_t uu = u < 0 ? 0 : u;
                int xi = uu >> 16; uint32_t fx = (uu >> 8) & 0xFF;
                if(xi >= sw - 1){ xi = sw - 2; fx = 255; }
                o[x] = co_lerp(co_lerp(r0[xi], r0[xi + 1], fx), co_lerp(r1[xi], r1[xi + 1], fx), fy);
            }
        }
    } else {
        uint32_t pc = s->pc | 0xFF000000u;
        for(int i = 0; i < NP_W * NP_W; i++) g_bd_buf[i] = pc;
    }
    /* the scrim, with the band under the ring folded in */
    const int r0 = BAND_R0 * BAND_R0, r1 = BAND_R1 * BAND_R1;
    for(int y = 0; y < NP_W; y++){
        uint32_t *o = g_bd_buf + y * NP_W;
        int ay = row_a[y], dy = y - NP_W / 2;
        for(int x = 0; x < NP_W; x++){
            int dx = x - NP_W / 2, d2 = dx * dx + dy * dy, a = ay;
            if(d2 > r0){
                int ab = d2 >= r1 ? BAND_A : BAND_A * (d2 - r0) / (r1 - r0);
                a = a + (255 - a) * ab / 255;
            }
            o[x] = (a ? co_lerp(o[x], surf, (uint32_t)(a + (a >> 7))) : o[x]) | 0xFF000000u;
        }
    }
    if(!src) bd_note(s->on_pc | 0xFF000000u);              /* over the scrim: the whole note in on_primary_container */
    g_bd_ms = now_ms() - t0;
    g_bd_src_data = src ? src->data : NULL;
    g_bd_surface = s->surface; g_bd_pc = s->pc;
    g_bd_dirty = 0;
    lv_image_cache_drop(&g_bd_dsc);
    if(g_np_bd) lv_obj_invalidate(g_np_bd);
    fprintf(stderr, "m3e np: backdrop built in %.1f ms (%s %dx%d)\n", g_bd_ms, src ? "cover" : "no cover",
            src ? (int)src->header.w : 0, src ? (int)src->header.h : 0);
}
static void chips_layout(void);
static void bd_tick(lv_timer_t *t){
    (void)t;
    if(!g_np_bd || !np_visible()) return;
    chips_layout();
    if(!sharp_cover_get()) sharp_cover_request();          /* coalesced: one request per picture */
    const lv_image_dsc_t *src = np_picture();
    const m3_scheme_t *s = S();
    if((src ? src->data : NULL) != g_bd_src_data || s->surface != g_bd_surface || s->pc != g_bd_pc) g_bd_dirty = 1;
    if(g_bd_dirty) bd_render();
}

/* ---- the redraw cost: the area LVGL repaints and the time it takes (preview or Debug Mode only) ---- */
static int dbg_on(void){
    static int on = -1;
    if(on < 0) on = getenv("DISKOS_M3E_FRAMETIME") != NULL || debug_mode_active();
    return on;
}
static lv_obj_t *g_np_dbg;
static struct { double t0, ms, since; long px; int n; } g_rc;
static int co_up(void);
static void rc_cb(lv_event_t *e){
    lv_event_code_t c = lv_event_get_code(e);
    if(!np_visible() || co_up()) { g_rc.t0 = 0; return; }
    if(c == LV_EVENT_REFR_START) g_rc.t0 = now_ms();
    else if(c == LV_EVENT_RENDER_START && g_rc.t0 > 0){
        lv_display_t *d = lv_event_get_target(e);
        for(uint32_t i = 0; i < d->inv_p; i++) if(!d->inv_area_joined[i]) g_rc.px += lv_area_get_size(&d->inv_areas[i]);
        g_rc.n++;
    } else if(c == LV_EVENT_REFR_READY && g_rc.t0 > 0){
        g_rc.ms += now_ms() - g_rc.t0; g_rc.t0 = 0;
        double now = now_ms();
        if(g_rc.since <= 0) g_rc.since = now;
        if(now - g_rc.since >= 3000 && g_rc.n){
            long px = g_rc.px / g_rc.n;
            fprintf(stderr, "m3e np: %d redraws in %.1f s, %ld px each (%.1f %% of the screen), %.2f ms each; backdrop "
                    "build %.1f ms\n", g_rc.n, (now - g_rc.since) / 1000, px, px * 100.0 / (NP_W * NP_W), g_rc.ms / g_rc.n,
                    g_bd_ms);
            if(g_np_dbg){
                char b[96]; snprintf(b, sizeof b, "%ld px  %.1f ms  bd %.0f ms", px, g_rc.ms / g_rc.n, g_bd_ms);
                lv_label_set_text(g_np_dbg, b);
            }
            g_rc.px = 0; g_rc.n = 0; g_rc.ms = 0; g_rc.since = now;
        }
    }
}
static double g_co_rot_ms, g_co_draw_ms; static int g_co_n;
static void co_refr_cb(lv_event_t *e);
static void display_hooks(void){
    static int done;
    lv_display_t *d = lv_display_get_default();
    if(done || !d || !dbg_on()) return;
    done = 1;
    lv_display_add_event_cb(d, rc_cb, LV_EVENT_REFR_START, NULL);
    lv_display_add_event_cb(d, rc_cb, LV_EVENT_RENDER_START, NULL);
    lv_display_add_event_cb(d, rc_cb, LV_EVENT_REFR_READY, NULL);
    lv_display_add_event_cb(d, co_refr_cb, LV_EVENT_REFR_START, NULL);
    lv_display_add_event_cb(d, co_refr_cb, LV_EVENT_REFR_READY, NULL);
}
static lv_obj_t *dbg_chip(lv_obj_t *parent, int y){   /* the cost readout: a small inverse chip */
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, "");
    lv_obj_set_style_text_font(l, TXT(ui_12), 0);
    lv_obj_set_style_text_color(l, C(S()->inverse_on_surface), 0);
    lv_obj_set_style_bg_color(l, C(S()->inverse_surface), 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(l, 10, 0);
    lv_obj_set_style_pad_hor(l, 8, 0);
    lv_obj_set_style_pad_ver(l, 3, 0);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y);
    lv_obj_clear_flag(l, LV_OBJ_FLAG_CLICKABLE);
    kit_keep(l);
    return l;
}

static void np_gone_cb(lv_event_t *e){
    (void)e;
    memset(&g_npp, 0, sizeof g_npp);
    if(g_bd_timer){ lv_timer_delete(g_bd_timer); g_bd_timer = NULL; }
    lv_image_cache_drop(&g_bd_dsc);
    free(g_bd_buf); g_bd_buf = NULL; g_bd_src_data = NULL; g_bd_dirty = 1;
}
static void chip_paint(lv_obj_t *o){
    const m3_scheme_t *s = S();
    lv_obj_set_style_bg_color(o, C(s->surface), 0);
    lv_obj_set_style_bg_opa(o, 166, 0);                                     /* 65 %: a scrim of its own */
    lv_obj_set_style_bg_color(o, pressed(s->surface, s->on_surface), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_PRESSED);
}
static void np_paint(void){
    const m3_scheme_t *s = S();
    if(g_np_root) lv_obj_set_style_bg_color(g_np_root, C(s->surface), 0);
    if(g_npp.root){
        lv_obj_set_style_text_color(g_npp.title, C(s->on_surface), 0);
        lv_obj_set_style_text_color(g_npp.artist, C(s->on_sv), 0);
        lv_obj_set_style_text_color(g_npp.album, C(s->on_sv), 0);
        lv_obj_set_style_text_color(g_npp.elapsed, C(s->on_sv), 0);
        lv_obj_set_style_text_color(g_npp.remain, C(s->on_sv), 0);
        if(g_npp.beam && lv_obj_get_child_count(g_npp.beam) > 0)
            lv_obj_set_style_text_color(lv_obj_get_child(g_npp.beam, 0), C(s->on_surface), 0);
        if(g_npp.mode_one) lv_obj_set_style_text_color(g_npp.mode_one, C(s->on_surface), 0);
    }
    for(int i = 0; i < 4; i++) if(g_np_chips[i]) chip_paint(g_np_chips[i]);
    if(g_np_co_btn){
        chip_paint(g_np_co_btn);
        if(lv_obj_get_child_count(g_np_co_btn)) lv_obj_set_style_text_color(lv_obj_get_child(g_np_co_btn, 0), C(s->on_surface), 0);
    }
    if(g_np_ppbg){
        lv_obj_set_style_image_recolor(g_np_ppbg, C(s->pc), 0);
        lv_obj_set_style_image_recolor(g_np_ppbg, pressed(s->pc, s->on_pc), LV_STATE_PRESSED);
    }
    if(g_np_pp){
        lv_obj_set_style_text_color(g_np_pp, C(s->on_pc), 0);
        lv_obj_set_style_bg_color(g_np_pp, C(s->pc), 0);                     /* (transparent: ui.c's accent fill) */
    }
    lv_obj_t *side[2] = { g_np_prev, g_np_next };
    for(int i = 0; i < 2; i++) if(side[i]){
        lv_obj_set_style_bg_color(side[i], C(s->secc), 0);
        lv_obj_set_style_bg_color(side[i], pressed(s->secc, s->on_secc), LV_STATE_PRESSED);
        lv_obj_set_style_text_color(side[i], C(s->on_secc), 0);
    }
    if(g_np_ring) lv_obj_invalidate(g_np_ring);                              /* ring_draw paints from the scheme */
    if(s->surface != g_bd_surface || s->pc != g_bd_pc) g_bd_dirty = 1;
}
/* a chip at its place on the arc at the top; deg = degrees off the top, clockwise */
static void chip_at(lv_obj_t *o, double deg){
    double a = deg * 3.14159265358979 / 180.0;
    int cx = NP_W / 2 + (int)lround(NP_CHIP_R * sin(a)), cy = NP_W / 2 - (int)lround(NP_CHIP_R * cos(a));
    lv_obj_set_pos(o, cx - NP_CHIP / 2, cy - NP_CHIP / 2);
}
static void chip_place(lv_obj_t *o){
    lv_obj_set_size(o, NP_CHIP, NP_CHIP);
    lv_obj_set_align(o, LV_ALIGN_TOP_LEFT);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_ext_click_area(o, 4);                                        /* a 48 px target */
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    squish(o);
    kit_keep(o);
}
/* the chips shown now, left to right (play order, favourite or the book's sleep timer, Beam, Cover only), spread
 * evenly and symmetrically about the top: four normally, three for a book (no play order). Again whenever one is
 * hidden or shown (bd_tick looks). */
static void chips_layout(void){
    lv_obj_t *o[5] = { g_np_chips[0], g_np_chips[1], g_np_chips[2], g_np_chips[3], g_np_co_btn };
    unsigned mask = 0; int n = 0;
    for(int i = 0; i < 5; i++) if(o[i] && !lv_obj_has_flag(o[i], LV_OBJ_FLAG_HIDDEN)){ mask |= 1u << i; n++; }
    if(mask == g_np_chip_mask) return;
    g_np_chip_mask = mask;
    for(int i = 0, k = 0; i < 5; i++) if(mask & (1u << i)) chip_at(o[i], (k++ - (n - 1) / 2.0) * NP_CHIP_STEP);
}
static void chip_icon(lv_obj_t *ic){
    if(!ic) return;
    lv_obj_set_style_text_font(ic, &diskos_m3e_icon_20, 0);   /* 20 px: its fallback has the Beam mark */
    lv_obj_center(ic);
    ui_glyph_center_ink(ic);
    kit_keep(ic);
}
/* the play-order chip: diskOS's five work modes as Material Symbols (ui.c mode_refresh, after its own glyphs).
 * In order: playlist_play, muted (the resting state); the other four in primary: shuffle, repeat_one, repeat, and
 * counter_1 for Single (one song, then stop). The glyphs are in the outlined icon faces at their own code points. */
static void m3e_np_mode(lv_obj_t *icon, lv_obj_t *one, int wm){
    static const char *const G[5] = {
        "\xEE\x81\x9F",          /* U+E05F playlist_play: Sequential */
        "\xEE\x81\x83",          /* U+E043 shuffle */
        "\xEE\x81\x81",          /* U+E041 repeat_one */
        "\xEE\x81\x80",          /* U+E040 repeat: Repeat All */
        "\xEF\x9E\x84",          /* U+F784 counter_1: Single */
    };
    if(!icon || wm < 0 || wm > 4) return;
    const m3_scheme_t *s = S();
    if(strcmp(lv_label_get_text(icon), G[wm])) lv_label_set_text(icon, G[wm]);
    lv_obj_set_style_text_color(icon, C(wm ? s->primary : s->on_sv), 0);
    if(one) lv_obj_add_flag(one, LV_OBJ_FLAG_HIDDEN);
    if(lv_obj_get_parent(icon) && lv_obj_get_style_text_font(icon, 0) == &diskos_m3e_icon_20) ui_glyph_center_ink(icon);
}
/* ---- the seek ring: the kit's slider (M3Slider: a thick track with round ends, the active part in primary, the rest
 * in secondary container, a 4 px pill handle with a gap either side) bent round the bezel. The track is RING_W thick
 * with round caps; the handle is a radial pill standing across it; each part stops RING_GAP px short of the handle.
 * A position change repaints two small boxes (the handle's old and new place, with their gaps and caps); lv_arc's
 * own value change adds the strip between them. ---- */
#define RING_W      10                  /* the track */
#define RING_GAP    3                   /* between the handle and each part's round end */
#define RING_HW     4                   /* the handle's width ... */
#define RING_HL     24                  /* ... and length, across the track */
#define RING_SWEEP  286                 /* ui.c ARC_SWEEP / ARC_ROT: the sweep and where it starts */
#define RING_ROT    127
static int g_ring_shown = -1;           /* the value the handle was last drawn at */
static double ring_mid(void){ return NP_RING_D / 2.0 - RING_W / 2.0; }
static double ring_angle(int v){ return RING_ROT + RING_SWEEP * (double)LV_CLAMP(0, v, 1000) / 1000.0; }
static void ring_box(int v, lv_area_t *a){   /* the screen box the handle, its gaps and the nearby caps cover */
    double r = ring_mid(), t = ring_angle(v) * M_PI / 180.0;
    int cx = NP_W / 2 + (int)lround(r * cos(t)), cy = NP_W / 2 + (int)lround(r * sin(t));
    int h = RING_HL / 2 + RING_GAP + RING_W + 4;
    a->x1 = cx - h; a->x2 = cx + h; a->y1 = cy - h; a->y2 = cy + h;
}
static void ring_arc(lv_layer_t *layer, uint32_t col, double a0, double a1){
    if(a1 - a0 < 0.5) return;
    lv_draw_arc_dsc_t d; lv_draw_arc_dsc_init(&d);
    d.color = C(col); d.width = RING_W; d.rounded = 1; d.opa = LV_OPA_COVER;
    d.center.x = NP_W / 2; d.center.y = NP_W / 2;
    d.radius = NP_RING_D / 2;
    d.start_angle = (lv_value_precise_t)a0; d.end_angle = (lv_value_precise_t)a1;
    lv_draw_arc(layer, &d);
}
static void ring_draw(lv_event_t *e){
    lv_obj_t *o = lv_event_get_target(e);
    if(lv_event_get_code(e) == LV_EVENT_REFR_EXT_DRAW_SIZE){ lv_event_set_ext_draw_size(e, RING_HL / 2 + 4); return; }
    if(lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
    const m3_scheme_t *s = S();
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t c; lv_obj_get_coords(o, &c);
    int v = lv_arc_get_value(o);
    double r = ring_mid(), at = ring_angle(v);
    /* the angle a part's round end must stop at: the handle's half width, the gap, the cap's radius */
    double off = (RING_HW / 2.0 + RING_GAP + RING_W / 2.0) / r * 180.0 / M_PI;
    double cap = (RING_W / 2.0) / r * 180.0 / M_PI;          /* a part's angles are its straight run, caps outside */
    ring_arc(layer, s->primary, RING_ROT + cap, at - off);
    ring_arc(layer, s->secc, at + off, RING_ROT + RING_SWEEP - cap);
    /* the handle: a pill across the track, pointing at the centre */
    double t = at * M_PI / 180.0, ct = cos(t), st = sin(t);
    lv_draw_line_dsc_t l; lv_draw_line_dsc_init(&l);
    l.color = C(s->primary); l.width = RING_HW; l.round_start = 1; l.round_end = 1; l.opa = LV_OPA_COVER;
    double r0 = r - RING_HL / 2.0 + RING_HW / 2.0, r1 = r + RING_HL / 2.0 - RING_HW / 2.0;
    int ox = (c.x1 + c.x2 + 1) / 2, oy = (c.y1 + c.y2 + 1) / 2;
    l.p1.x = (lv_value_precise_t)(ox + r0 * ct); l.p1.y = (lv_value_precise_t)(oy + r0 * st);
    l.p2.x = (lv_value_precise_t)(ox + r1 * ct); l.p2.y = (lv_value_precise_t)(oy + r1 * st);
    lv_draw_line(layer, &l);
    g_ring_shown = v;
}
static void m3e_np_progress(int v){
    if(!g_np_ring) return;
    lv_area_t a;
    if(g_ring_shown >= 0 && g_ring_shown != v){ ring_box(g_ring_shown, &a); lv_obj_invalidate_area(g_np_ring, &a); }
    ring_box(v, &a); lv_obj_invalidate_area(g_np_ring, &a);
}
static void co_btn_cb(lv_event_t *e);
static void m3e_np(const np_parts_t *p){
    const m3_scheme_t *s = S();
    track(&g_np_root, p->root);
    g_npp = *p;
    lv_obj_add_event_cb(p->root, np_gone_cb, LV_EVENT_DELETE, NULL);
    display_hooks();
    /* the backdrop: diskOS's blurred cover gives way to the cover itself, scrim baked in */
    ui_np_backdrop_enabled(0);
    if(p->backdrop) lv_obj_add_flag(p->backdrop, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *bd = lv_image_create(p->root);
    lv_obj_set_size(bd, NP_W, NP_W);
    lv_obj_set_pos(bd, 0, 0);
    lv_obj_clear_flag(bd, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_move_background(bd);
    kit_isolate(bd);
    track(&g_np_bd, bd);
    if(!g_bd_buf) g_bd_buf = malloc((size_t)NP_W * NP_W * 4);
    if(g_bd_buf){
        memset(&g_bd_dsc, 0, sizeof g_bd_dsc);
        g_bd_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        g_bd_dsc.header.cf = LV_COLOR_FORMAT_XRGB8888;     /* opaque: LVGL draws nothing under it */
        g_bd_dsc.header.w = g_bd_dsc.header.h = NP_W;
        g_bd_dsc.header.stride = NP_W * 4;
        g_bd_dsc.data = (const uint8_t *)g_bd_buf;
        g_bd_dsc.data_size = (uint32_t)NP_W * NP_W * 4;
        g_bd_dirty = 1;
        bd_render();                                       /* no cover yet: the tonal surface, never a blank frame */
        lv_image_set_src(bd, &g_bd_dsc);
    }
    if(!g_bd_timer) g_bd_timer = lv_timer_create(bd_tick, 100, NULL);
    /* the old round cover is not shown (DECORATIVE): the backdrop is the cover */
    lv_obj_add_flag(p->cover, LV_OBJ_FLAG_HIDDEN);
    kit_keep(p->cover);
    /* the seek ring at the bezel, the kit's slider bent round it (ring_draw): lv_arc keeps the value and the angles,
     * its own parts are not drawn */
    lv_obj_t *ring = p->ring;
    lv_obj_set_size(ring, NP_RING_D, NP_RING_D);
    lv_obj_center(ring);
    lv_obj_set_style_arc_width(ring, RING_W, LV_PART_MAIN);
    lv_obj_set_style_arc_width(ring, RING_W, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(ring, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(ring, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(ring, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_border_width(ring, 0, LV_PART_KNOB);
    lv_obj_set_style_shadow_width(ring, 0, LV_PART_KNOB);
    lv_obj_set_style_pad_all(ring, 0, LV_PART_KNOB);
    lv_obj_add_event_cb(ring, ring_draw, LV_EVENT_DRAW_MAIN_END, NULL);
    lv_obj_add_event_cb(ring, ring_draw, LV_EVENT_REFR_EXT_DRAW_SIZE, NULL);
    lv_obj_refresh_ext_draw_size(ring);
    g_ring_shown = -1;
    kit_keep(ring);
    track(&g_np_ring, ring);
    /* the chips: play order, favourite (or the book's sleep timer, in the same place), Beam, Cover only */
    lv_obj_t *chips[4] = { p->mode, p->fav, p->sleep, p->beam };
    for(int i = 0; i < 4; i++) if(chips[i]){ chip_place(chips[i]); track(&g_np_chips[i], chips[i]); }
    lv_obj_t *icons[3] = { p->mode_icon, p->fav_icon, p->sleep_icon };
    for(int i = 0; i < 3; i++) chip_icon(icons[i]);
    if(lv_obj_get_child_count(p->beam) > 0) chip_icon(lv_obj_get_child(p->beam, 0));
    if(p->mode_one){ lv_obj_add_flag(p->mode_one, LV_OBJ_FLAG_HIDDEN); kit_keep(p->mode_one); }   /* repeat_one has its own 1 */
    m3e_np_mode(p->mode_icon, p->mode_one, cfg_get_int("work_mode", 0));
    lv_obj_t *co = lv_button_create(p->root);
    lv_obj_remove_style_all(co);
    chip_place(co);
    lv_obj_t *cg = lv_label_create(co);
    lv_label_set_text(cg, "\xEE\x80\x99");                             /* U+E019 album: the cover alone, turning */
    chip_icon(cg);
    lv_obj_clear_flag(cg, LV_OBJ_FLAG_CLICKABLE);
    ui_on(co, co_btn_cb, LV_EVENT_CLICKED, NULL, "np.cover_only", UI_DECORATIVE);
    track(&g_np_co_btn, co);
    g_np_chip_mask = ~0u;
    chips_layout();
    /* text: the title, then the artist; the album line only while beaming (ui.c), in the artist's place */
    lv_obj_set_style_text_font(p->title, TXT(title_22), 0);
    lv_obj_set_width(p->title, 256);
    lv_obj_align(p->title, LV_ALIGN_TOP_MID, 0, NP_TITLE_Y);
    lv_obj_set_style_text_font(p->artist, TXT(ui_16), 0);
    lv_obj_set_width(p->artist, 236);
    lv_obj_align(p->artist, LV_ALIGN_TOP_MID, 0, NP_ARTIST_Y);
    lv_obj_set_style_text_font(p->album, TXT(ui_14), 0);
    lv_obj_set_width(p->album, 236);
    lv_obj_align(p->album, LV_ALIGN_TOP_MID, 0, NP_ARTIST_Y + 1);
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
    const int dx = NP_PP / 2 + NP_KEY_GAP + NP_SIDE / 2;
    for(int i = 0; i < 2; i++){
        glyph_box(side[i], &diskos_m3e_iconf_28, NP_SIDE);
        lv_obj_align(side[i], LV_ALIGN_TOP_MID, i ? dx : -dx, NP_KEYS_Y - NP_SIDE / 2);
        lv_obj_set_style_radius(side[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(side[i], LV_OPA_COVER, 0);
        lv_obj_set_ext_click_area(side[i], 6);
        squish(side[i]);
        kit_keep(side[i]);
    }
    track(&g_np_prev, p->prev); track(&g_np_next, p->next);
    /* the times under the transport, tabular, either side of the centre line (the separator is DECORATIVE) */
    lv_obj_t *t[2] = { p->elapsed, p->remain };
    for(int i = 0; i < 2; i++){
        lv_obj_set_style_text_font(t[i], TXT(ui_14), 0);
        lv_obj_set_width(t[i], 80);
        lv_obj_set_style_text_align(t[i], i ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_align(t[i], LV_ALIGN_TOP_MID, i ? 52 : -52, NP_TIMES_Y);
        kit_keep(t[i]);
    }
    lv_obj_add_flag(p->sep, LV_OBJ_FLAG_HIDDEN);
    kit_keep(p->sep);
    for(int i = 0; i < 2; i++) if(p->dots[i]) lv_obj_add_flag(p->dots[i], LV_OBJ_FLAG_HIDDEN);   /* DECORATIVE */
    if(dbg_on()) g_np_dbg = dbg_chip(p->root, 128);
    (void)s;
    g_np_playing = -1;
    np_paint();
    sharp_cover_request();
    np_loading_apply();                                     /* a song still loading when the page is built */
}
static void scale_exec(void *o, int32_t v){ lv_obj_set_style_transform_scale(o, v, 0); }
static void co_play_state(int playing);
static void m3e_np_state(int playing, int have_track){
    playing = playing && have_track;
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
    (void)show; (void)loading;
    if(!cover || !note) return;
    if(cover == g_npp.cover){                               /* Now Playing: the backdrop follows the picture */
        lv_obj_add_flag(note, LV_OBJ_FLAG_HIDDEN);
        g_bd_dirty = 1;
        if(np_visible()) bd_tick(NULL);
        co_source_changed();
        return;
    }
    const m3_scheme_t *s = S();
    lv_obj_set_style_bg_color(cover, C(s->schh), 0);
    lv_label_set_text(note, loading ? LV_SYMBOL_REFRESH : LV_SYMBOL_AUDIO);
    lv_obj_set_style_text_font(note, &diskos_m3e_icon_28, 0);
    lv_obj_set_style_text_color(note, C(s->on_sv), 0);
    if(show){ lv_obj_center(note); ui_glyph_center_ink(note); }
}

/* ================================================================ the Library's album header */
/* An album's song list leaves its title to the header line (one line, scrolling when long: title_one_line) and opens
 * with one compact block beside the cover, so the tracks start in the first screenful: the cover at 96 px (or a
 * primary-container tile with the album symbol), the artist on one scrolling line, the song count, and the three
 * actions as icon buttons (Play All filled primary, Shuffle and Add to playlist tonal). The block is 104 px tall,
 * against Default's 196 px cover card plus two 56 px button rows. */
#define AH_H     104
#define AH_COVER 96
#define AH_X     136                    /* the text column, list-local (the list sits at x 30) */
static lv_obj_t *ah_button(lv_obj_t *r, int x, const char *glyph, int filled, lv_event_cb_t cb, const char *action){
    const m3_scheme_t *s = S();
    lv_obj_t *b = lv_button_create(r);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, 44, 44);
    lv_obj_set_pos(b, x, 54);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_ext_click_area(b, 2);
    if(filled) fill_button(b, s->primary, s->on_primary); else fill_button(b, s->secc, s->on_secc);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, glyph);
    lv_obj_set_style_text_font(l, &diskos_m3e_icon_24, 0);
    lv_obj_set_style_text_color(l, C(filled ? s->on_primary : s->on_secc), 0);
    lv_obj_center(l);
    ui_glyph_center_ink(l);
    lv_obj_clear_flag(l, LV_OBJ_FLAG_CLICKABLE);
    ui_on(b, cb, LV_EVENT_CLICKED, NULL, action, UI_CORE);
    squish(b);
    kit_keep(b); kit_keep(l);
    return b;
}
/* the cached cover (a 148 px 24-bit BMP, artcache) read once and box-filtered to 96 px into an opaque buffer: LVGL's
 * BMP decoder reads line by line and cannot scale, and a plain copy is the cheapest thing to scroll */
static uint32_t g_ah_px[AH_COVER * AH_COVER];
static lv_image_dsc_t g_ah_dsc;
static int ah_cover_load(const char *src){
    const char *path = (src[0] && src[1] == ':') ? src + 2 : src;
    FILE *f = fopen(path, "rb");
    if(!f) return 0;
    uint8_t h[54];
    int ok = fread(h, 1, 54, f) == 54 && h[0] == 'B' && h[1] == 'M';
    uint32_t off = h[10] | h[11] << 8 | h[12] << 16 | (uint32_t)h[13] << 24;
    int w = h[18] | h[19] << 8, ht = (int16_t)(h[22] | h[23] << 8), bpp = h[28] | h[29] << 8;
    int down = ht > 0; if(ht < 0) ht = -ht;
    ok = ok && w >= AH_COVER && w <= 512 && ht >= AH_COVER && ht <= 512 && bpp == 24 && fseek(f, off, SEEK_SET) == 0;
    int stride = (w * 3 + 3) & ~3;
    uint8_t *img = ok ? malloc((size_t)stride * ht) : NULL;
    ok = img && fread(img, 1, (size_t)stride * ht, f) == (size_t)stride * ht;
    fclose(f);
    if(ok){
        for(int y = 0; y < AH_COVER; y++){
            int y0 = y * ht / AH_COVER, y1 = (y + 1) * ht / AH_COVER; if(y1 <= y0) y1 = y0 + 1;
            for(int x = 0; x < AH_COVER; x++){
                int x0 = x * w / AH_COVER, x1 = (x + 1) * w / AH_COVER; if(x1 <= x0) x1 = x0 + 1;
                uint32_t sb = 0, sg = 0, sr = 0, n = 0;
                for(int yy = y0; yy < y1; yy++){
                    const uint8_t *row = img + (size_t)(down ? ht - 1 - yy : yy) * stride;
                    for(int xx = x0; xx < x1; xx++){ sb += row[xx * 3]; sg += row[xx * 3 + 1]; sr += row[xx * 3 + 2]; n++; }
                }
                g_ah_px[y * AH_COVER + x] = 0xFF000000u | (sr / n) << 16 | (sg / n) << 8 | (sb / n);
            }
        }
        memset(&g_ah_dsc, 0, sizeof g_ah_dsc);
        g_ah_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        g_ah_dsc.header.cf = LV_COLOR_FORMAT_XRGB8888;
        g_ah_dsc.header.w = g_ah_dsc.header.h = AH_COVER;
        g_ah_dsc.header.stride = AH_COVER * 4;
        g_ah_dsc.data = (const uint8_t *)g_ah_px;
        g_ah_dsc.data_size = sizeof g_ah_px;
        lv_image_cache_drop(&g_ah_dsc);
    }
    free(img);
    return ok;
}
static lv_obj_t *m3e_album_header(lv_obj_t *list, const kit_album_t *a){
    const m3_scheme_t *s = S();
    lv_obj_t *r = lv_obj_create(list);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, 286, AH_H);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    kit_keep(r);
    /* the cover: the cached 148 px picture shown at 96 px (one scaled blit while the list moves), else the tile */
    lv_obj_t *tile = lv_obj_create(r);
    lv_obj_remove_style_all(tile);
    lv_obj_set_size(tile, AH_COVER, AH_COVER);
    lv_obj_set_pos(tile, AH_X - 12 - AH_COVER, 4);
    lv_obj_set_style_radius(tile, 16, 0);
    lv_obj_set_style_clip_corner(tile, 1, 0);
    lv_obj_set_style_bg_color(tile, C(s->pc), 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
    lv_obj_clear_flag(tile, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    kit_keep(tile);
    if(a->cover && a->cover[0] && ah_cover_load(a->cover)){
        lv_obj_t *img = lv_image_create(tile);
        lv_image_set_src(img, &g_ah_dsc);
        lv_obj_set_pos(img, 0, 0);
        kit_isolate(img);
    } else {
        lv_obj_t *g = lv_label_create(tile);
        lv_label_set_text(g, "\xEE\x80\x99");                              /* U+E019 album */
        lv_obj_set_style_text_font(g, &diskos_m3e_icon_28, 0);
        lv_obj_set_style_text_color(g, C(s->on_pc), 0);
        lv_obj_center(g);
        ui_glyph_center_ink(g);
        kit_keep(g);
    }
    /* the artist (one line, scrolling when long) and the count */
    lv_obj_t *ar = lv_label_create(r);
    lv_label_set_long_mode(ar, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_width(ar, 146);
    lv_label_set_text(ar, a->artist ? a->artist : "");
    lv_obj_set_style_text_font(ar, TXT(ui_16), 0);
    lv_obj_set_style_text_color(ar, C(s->on_surface), 0);
    lv_obj_set_pos(ar, AH_X, 6);
    kit_keep(ar);
    lv_obj_t *n = lv_label_create(r);
    char b[48]; lv_snprintf(b, sizeof b, a->songs == 1 ? tr("1 song") : "%d %s", a->songs, tr("songs"));
    lv_label_set_text(n, b);
    lv_obj_set_style_text_font(n, TXT(ui_14), 0);
    lv_obj_set_style_text_color(n, C(s->on_sv), 0);
    lv_obj_set_pos(n, AH_X, 29);
    kit_keep(n);
    ah_button(r, AH_X, "\xEF\x81\x8B", 1, a->play, "library.play_all");          /* F04B play_arrow (filled) */
    ah_button(r, AH_X + 50, "\xEE\x81\x83", 0, a->shuffle, "library.shuffle");  /* U+E043 shuffle */
    ah_button(r, AH_X + 100, "\xEE\x80\xBB", 0, a->playlist, "library.add_playlist");   /* U+E03B playlist_add */
    return r;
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

/* the drawer's player row: a full-width pill in the off tiles' surface (surface container high), the note in a primary
 * circle at the left end (the Home mini player's play key colours), title · artist in on-surface, the small play state
 * at the right end in on-surface-variant (graphic_eq while it plays, pause while paused); nothing loaded = dimmed */
static void m3e_qs_player(lv_obj_t *pill, lv_obj_t *icon, lv_obj_t *text, lv_obj_t *state, int loaded, int playing){
    const m3_scheme_t *s = S();
    kit_isolate(pill);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(pill, C(s->sch), 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(pill, pressed(s->sch, s->on_surface), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(pill, 0, 0);
    lv_obj_set_style_shadow_width(pill, 0, 0);
    lv_obj_set_style_opa(pill, loaded ? LV_OPA_COVER : LV_OPA_50, 0);
    squish(pill);
    if(icon){
        lv_label_set_text(icon, "\xEE\x8E\xA1");                     /* U+E3A1 audiotrack */
        lv_obj_set_style_text_font(icon, &diskos_m3e_iconf_20, 0);
        lv_obj_set_style_text_color(icon, C(s->on_primary), 0);
        lv_obj_set_size(icon, 32, 32);
        lv_obj_set_style_radius(icon, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(icon, C(s->primary), 0);
        lv_obj_set_style_bg_opa(icon, LV_OPA_COVER, 0);
        lv_obj_set_style_text_align(icon, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_pad_top(icon, 0, 0);
        lv_obj_align(icon, LV_ALIGN_LEFT_MID, 6, 0);
        ui_glyph_center_ink(icon);
    }
    if(text){
        lv_obj_set_style_text_font(text, TXT(ui_16), 0);
        lv_obj_set_style_text_color(text, C(s->on_surface), 0);
    }
    if(state){
        lv_label_set_text(state, !loaded ? "" : playing ? "\xEE\x86\xB8" : "\xEE\x80\xB4");   /* U+E1B8 graphic_eq, U+E034 pause */
        lv_obj_set_style_text_font(state, &diskos_m3e_icon_20, 0);
        lv_obj_set_style_text_color(state, C(s->on_sv), 0);
        lv_obj_align(state, LV_ALIGN_RIGHT_MID, -14, 0);
    }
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
    lv_obj_set_style_text_font(h, TXT(title_22), 0);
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
        linked_row(row);                                                /* one group: 2 px apart, 20 px at its ends */
        ui_on(row, pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i, "m3e.seed", UI_CORE);
        lv_obj_t *name = lv_label_create(row);
        lv_label_set_text(name, i < SEED_COUNT ? SEEDS[i].name : "From the cover");
        lv_obj_set_style_text_font(name, TXT(ui_16), 0);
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
/* The chip at the top right puts the whole page away and leaves the cover alone: a disc of art filling the glass that
 * turns while the music plays. A tap on it brings the page back, and the page stays. Both ways fade (the kit's
 * curves; instant with Animations off). The choice lasts until it is changed (not kept across restarts).
 * The picture is the shared sharp cover (360 px) or the 148 px RAM cover until it lands; each frame is rotated into an
 * opaque buffer by a fixed-point bilinear loop over the disc (saver.c's vinyl does the same and measured about 6 ms on
 * the Disc), so LVGL draws only that one opaque image. 15 frames a second; the speed eases to its target, so a pause
 * coasts to a stop and play winds back up. Static with Animations off. */
#define CO_W        360
#define CO_R        180                 /* the disc's radius: the whole glass, edge to edge (owner: no ring, no margin) */
#define CO_FPS_MS   66
#define CO_TURN_S   24                  /* one turn every 24 s while playing */
static lv_obj_t *g_co_img, *g_co_fps;
static uint32_t *g_co_buf;
static lv_image_dsc_t g_co_dsc;
static lv_timer_t *g_co_timer;
static float g_co_angle, g_co_speed, g_co_target;   /* degrees, degrees per frame */
static int g_co_shown;                  /* the cover view is up (the page put away) */
static const void *g_co_src;            /* the pixels the frame came from */
static int g_co_dirty = 1;

static int co_up(void){ return g_co_img && g_co_shown; }
static const lv_image_dsc_t *co_source(void){
    const lv_image_dsc_t *s = np_picture();
    return s && s->header.w == s->header.h ? s : NULL;
}
/* one frame: the source turned by `deg`, scaled onto the disc, the surface outside, the rim anti-aliased */
__attribute__((optimize("O2")))
static void co_render(float deg){
    if(!g_co_buf) return;
    uint32_t bgc = S()->surface | 0xFF000000u;
    const lv_image_dsc_t *src = co_source();
    g_co_src = src ? src->data : NULL;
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
        if(!sp){ for(int x = x0; x < x1; x++) o[x] = S()->pc | 0xFF000000u; continue; }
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
/* the cost, for the preview's debug screenshot and the log: rotation and LVGL's own redraw, per frame */
static double g_refr_t0;
static void co_refr_cb(lv_event_t *e){
    if(!co_up() || !g_co_timer) return;
    if(lv_event_get_code(e) == LV_EVENT_REFR_START) g_refr_t0 = now_ms();
    else if(g_refr_t0 > 0){ g_co_draw_ms += now_ms() - g_refr_t0; g_refr_t0 = 0; }
}
static void co_tick(lv_timer_t *t){
    (void)t;
    if(!co_up() || !np_visible()) return;
    if(!g_co_buf && !co_alloc()) return;
    const lv_image_dsc_t *src = co_source();
    if((src ? src->data : NULL) != g_co_src) g_co_dirty = 1;
    if(anim_on()){
        g_co_speed += (g_co_target - g_co_speed) * 0.2f;       /* ease toward the target: a coast (about 1 s), a wind-up */
        if(fabsf(g_co_speed - g_co_target) < 0.002f) g_co_speed = g_co_target;
    } else g_co_speed = 0;
    if(g_co_speed != 0){ g_co_angle = fmodf(g_co_angle + g_co_speed, 360.f); g_co_dirty = 1; }
    if(!g_co_dirty){
        if(g_co_speed == 0.f && g_co_target == 0.f){ lv_timer_pause(g_co_timer); fprintf(stderr, "m3e cover-only: still, frame timer paused\n"); }
        return;                                                /* still: no frames */
    }
    co_render(g_co_angle);
    if(++g_co_n >= 45){                                        /* every 3 s: the average frame cost */
        double rot = g_co_rot_ms / g_co_n, draw = g_co_draw_ms / g_co_n;
        fprintf(stderr, "m3e cover-only: rotate %.2f ms, redraw %.2f ms per frame\n", rot, draw);
        if(g_co_fps){ char b[64]; snprintf(b, sizeof b, "%.1f + %.1f ms", rot, draw); lv_label_set_text(g_co_fps, b); }
        g_co_rot_ms = g_co_draw_ms = 0; g_co_n = 0;
    }
}
static void co_delete_cb(lv_event_t *e){
    (void)e;
    lv_image_cache_drop(&g_co_dsc);
    free(g_co_buf); g_co_buf = NULL;
    g_co_img = NULL; g_co_fps = NULL; g_co_shown = 0;
    if(g_co_timer){ lv_timer_delete(g_co_timer); g_co_timer = NULL; }
}
static void co_gone_cb(lv_anim_t *a){   /* faded out: the view and its buffer go */
    (void)a;
    if(g_co_img && !g_co_shown) lv_obj_delete_async(g_co_img);
}
static void co_tap_cb(lv_event_t *e){
    (void)e;
    if(!co_up()) return;
    g_co_shown = 0;                                            /* the page comes back, and stays */
    lv_display_trigger_activity(NULL);
    lv_obj_remove_flag(g_co_img, LV_OBJ_FLAG_CLICKABLE);
    fade(g_co_img, 0, co_gone_cb);
}
static void co_open(void){
    if(!g_np_ring || g_co_img) return;
    /* in the page's own parent (ui.c moves the local page under one container for AirPlay receiving) */
    lv_obj_t *img = lv_image_create(lv_obj_get_parent(g_np_ring));
    lv_obj_set_size(img, CO_W, CO_W);
    lv_obj_set_align(img, LV_ALIGN_TOP_LEFT);
    lv_obj_set_pos(img, 0, 0);
    lv_obj_add_flag(img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(img, LV_OBJ_FLAG_SCROLLABLE);
    ui_on(img, co_tap_cb, LV_EVENT_CLICKED, NULL, "np.cover_only.tap", UI_DECORATIVE);
    lv_obj_add_event_cb(img, co_delete_cb, LV_EVENT_DELETE, NULL);
    kit_isolate(img);
    g_co_img = img;
    g_co_shown = 1;
    g_co_dirty = 1;
    g_co_speed = g_co_target;                                  /* already turning if the music plays */
    if(co_alloc()){ co_render(g_co_angle); lv_image_set_src(img, &g_co_dsc); }
    if(dbg_on()) g_co_fps = dbg_chip(img, 300);
    if(!g_co_timer) g_co_timer = lv_timer_create(co_tick, CO_FPS_MS, NULL);
    lv_obj_set_style_opa(img, anim_on() ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
    fade(img, 1, NULL);
    sharp_cover_request();
    co_loading_apply();
}
static void co_btn_cb(lv_event_t *e){ (void)e; co_open(); }
static void co_play_state(int playing){
    g_co_target = playing ? 360.f * CO_FPS_MS / (CO_TURN_S * 1000.f) : 0.f;
}
static void co_source_changed(void){ g_co_dirty = 1; if(g_co_timer) lv_timer_resume(g_co_timer); }
/* the one play state that drives the turning (main.c, every pass, from what the play key shows: local files, Cadence,
 * Cast and AirPlay, headset and remote pauses alike): a pause coasts to a stop, then the frame timer is paused so a
 * still cover costs nothing; play starts it again and winds up */
static void m3e_play_state(int playing){
    static int last = -1;
    co_play_state(playing);
    if(playing != last && co_up()) fprintf(stderr, "m3e cover-only: %s\n", playing ? "playing, turning" : "paused, coasting to a stop");
    last = playing;
    if(g_co_timer && co_up() && g_co_target != 0.f) lv_timer_resume(g_co_timer);
}
/* ================================================================ a song loading: the loader in the play keys
 * main.c calls this once a song has taken 300 ms from the tap to its first audio (and for 500 ms at least): the kit's
 * rule "a small shape loader in the button that was pressed". The play key's icon makes way for the ShapeLoader,
 * contained in the key's own colours, at the icon's size (Now Playing: the 44 px icon -> the 48 px loader; Home: the
 * 24 px icon -> the 20 px loader); then the icon comes back with the key's spring. Cover only: the small loader in the
 * middle of the disc, where a record's hole is. */
static int g_pp_load;
static lv_obj_t *g_np_ld, *g_home_ld, *g_co_ld;
static void ld_scale_back(lv_obj_t *o){
    if(!o || !anim_on()) return;
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a, o);
    lv_anim_set_exec_cb(&a, scale_exec);
    lv_anim_set_values(&a, 224, 256);
    lv_anim_set_duration(&a, 380);
    lv_anim_set_path_cb(&a, path_spring);
    lv_anim_start(&a);
}
static void ld_set(lv_obj_t **slot, lv_obj_t *key, lv_obj_t *glyph, lv_obj_t *spring, int small, uint32_t fg, uint32_t bg){
    if(g_pp_load){
        if(*slot || !key) return;
        lv_obj_t *o = m3_loader_create(key, small, 1, C(fg), C(bg));
        if(!o) return;
        kit_isolate(o);
        lv_obj_add_flag(o, LV_OBJ_FLAG_IGNORE_LAYOUT);
        m3_loader_center(o);                                    /* on the key's centre, whatever its padding */
        track(slot, o);
        if(glyph) lv_obj_set_style_text_opa(glyph, LV_OPA_TRANSP, 0);
    } else {
        if(*slot) lv_obj_delete(*slot);                         /* track(): the slot clears itself */
        if(glyph){ lv_obj_set_style_text_opa(glyph, LV_OPA_COVER, 0); ld_scale_back(spring); }
    }
}
static void np_loading_apply(void){
    const m3_scheme_t *s = S();
    ld_set(&g_np_ld, g_np_pp, g_np_pp, g_np_ppbg, 0, s->on_pc, s->pc);
}
static void home_loading_apply(void){
    const m3_scheme_t *s = S();
    ld_set(&g_home_ld, g_hp.pp, g_hp.pp_label, g_hp.pp, 1, s->on_primary, s->primary);
}
static void co_loading_apply(void){
    const m3_scheme_t *s = S();
    ld_set(&g_co_ld, co_up() ? g_co_img : NULL, NULL, NULL, 1, s->on_pc, s->pc);
}
static void m3e_pp_loading(int on){
    g_pp_load = on;
    np_loading_apply(); home_loading_apply(); co_loading_apply();
}
static int m3e_np_cover_hit(int x, int y){
    (void)x; (void)y;
    return co_up() && np_visible();
}
static int m3e_keep_sharp(void){ return g_np_root != NULL; }   /* the backdrop and the cover view show it */

/* ================================================================ the album colour */
/* diskOS's album accent reaches every theme (ui.c apply_accent paints the ring, the play key, the heart and the play
 * order with it). Here it only ever counts with "From the cover": then the whole scheme follows the art. With a seed
 * the accent ui.c hands over is already the seed's primary (theme_accent_from_rgb), and np_paint repaints every
 * Now Playing colour from the seed's scheme anyway, so no album colour can stay on screen. */
static void m3e_accent(lv_color_t accent){
    (void)accent;
    if(seed_idx() == SEED_COVER){
        uint32_t seed = g_cover_seed;
        theme_palette_follow(seed);
        scheme_refresh();
        if(cfg_get_int("m3_cover_last", -1) != (int)seed) cfg_set_int("m3_cover_last", (int)seed);
        home_paint();
    }
    np_paint();
    if(g_npp.fav_icon && g_npp.fav && !lv_obj_has_flag(g_npp.fav, LV_OBJ_FLAG_HIDDEN)){
        uint32_t c = lv_color_to_u32(lv_obj_get_style_text_color(g_npp.fav_icon, 0)) & 0xFFFFFFu;
        if(c == (lv_color_to_u32(accent) & 0xFFFFFFu)) lv_obj_set_style_text_color(g_npp.fav_icon, C(S()->primary), 0);
    }
    if(g_npp.mode_icon){
        uint32_t c = lv_color_to_u32(lv_obj_get_style_text_color(g_npp.mode_icon, 0)) & 0xFFFFFFu;
        if(c == (lv_color_to_u32(accent) & 0xFFFFFFu)) lv_obj_set_style_text_color(g_npp.mode_icon, C(S()->primary), 0);
    }
    g_co_dirty = 1;
    if(g_co_timer) lv_timer_resume(g_co_timer);
}

const theme_kit_t theme_kit_m3e = {
    .id = "m3e", .header = m3e_header, .style = m3e_style, .home = m3e_home, .home_progress = m3e_home_progress,
    .nowplaying = m3e_np, .np_state = m3e_np_state, .np_cover_state = m3e_cover, .qs_tile = m3e_qs_tile, .qs_player = m3e_qs_player,
    .accent = m3e_accent, .toggle = m3e_toggle, .toast = m3e_toast,
    .np_cover_hit = m3e_np_cover_hit, .accent_picker = m3e_accent_picker, .keep_sharp_cover = m3e_keep_sharp,
    .np_mode = m3e_np_mode, .album_header = m3e_album_header, .title_one_line = 1, .header_snap = 1,
    .title_placed = m3e_title_placed, .loader = m3e_loader,
    .np_progress = m3e_np_progress, .pass_end = m3e_pass_end, .play_state = m3e_play_state, .pp_loading = m3e_pp_loading,
};
