/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* theme_kit_m3e.c - Expressive: a Material 3 Expressive look for the round screen (theme preset "expressive").
 *
 * - Dynamic colour: the album-art accent (ui.c apply_accent) is the seed of a small tonal palette (primary, primary /
 *   secondary / tertiary containers, a tinted canvas), recomputed on every accent change through the kit's `accent`
 *   hook. A grey cover gives grey containers: saturation follows the seed's.
 * - Expressive shapes: a scalloped "cookie" behind the round cover that morphs to a plain circle when paused; a
 *   play key that is a pill while paused and a rounded square while playing; pills that square their corners when
 *   pressed. The morphs are style transitions or short animations on an overshoot path (a spring), and they are
 *   instant when the Animations setting is off.
 * - A wavy progress indicator hugging the bezel: the played part is a sine wave along the ring, the rest a flat track
 *   with a stop dot. The wave flattens when paused. Only the arc between the old and new head is redrawn per tick,
 *   and segments outside the area being redrawn are skipped (no full-screen redraws, no blur).
 * - Large rounded type: Google Sans Flex (OFL 1.1, licenses/OFL-1.1-GoogleSansFlex.txt) at full roundness.
 * Seek handling, actions and the CORE/REACHABLE controls all stay in ui.c / home.c: this file only moves and paints. */
#include "theme.h"
#include "theme_kit.h"
#include "theme_fonts.h"
#include "screens.h"
#include <math.h>
#include <string.h>

#define M3E_ARC_ROT    127     /* ui.c: the seek ring starts at 127 degrees and sweeps 286 */
#define M3E_ARC_SWEEP  286
#define M3E_WAVE_R     163     /* centre line of the wave, px from the screen centre */
#define M3E_WAVE_AMP   35      /* amplitude while playing, tenths of a px */
#define M3E_WAVE_N     36      /* waves around a full circle */
#define M3E_WAVE_W     5       /* played stroke */
#define M3E_TRACK_W    4       /* unplayed track */
#define M3E_GAP        5       /* degrees between the head and the track */
#define M3E_STEP_10    13      /* wave segment, tenths of a degree */

/* ---- the tonal palette ---- */
typedef struct {
    lv_color_t primary, on_primary, pc, on_pc, sc, on_sc, tc, on_tc, canvas, track, clock;
} m3e_pal_t;
static m3e_pal_t g_pal;
static int g_pal_ok;

static lv_color_t hsv(float h, float s, float v){
    h = fmodf(h, 360.f); if(h < 0) h += 360.f;
    s = LV_CLAMP(0.f, s, 1.f);
    v = LV_CLAMP(0.f, v, 1.f);
    float c = v * s, x = c * (1 - fabsf(fmodf(h / 60.f, 2.f) - 1)), m = v - c, r = 0, g = 0, b = 0;
    if(h < 60){ r = c; g = x; } else if(h < 120){ r = x; g = c; } else if(h < 180){ g = c; b = x; }
    else if(h < 240){ g = x; b = c; } else if(h < 300){ r = x; b = c; } else { r = c; b = x; }
    uint32_t rgb = ((uint32_t)lroundf((r + m) * 255) << 16) | ((uint32_t)lroundf((g + m) * 255) << 8)
                 | (uint32_t)lroundf((b + m) * 255);
    return theme_color_from_rgb(rgb);
}
static void hsv_of(lv_color_t c, float *h, float *s, float *v){
    float r = c.red / 255.f, g = c.green / 255.f, b = c.blue / 255.f;
    float mx = fmaxf(r, fmaxf(g, b)), mn = fminf(r, fminf(g, b)), d = mx - mn;
    *v = mx; *s = mx > 0 ? d / mx : 0;
    if(d <= 0){ *h = 0; return; }
    if(mx == r) *h = 60.f * fmodf((g - b) / d, 6.f);
    else if(mx == g) *h = 60.f * ((b - r) / d + 2.f);
    else *h = 60.f * ((r - g) / d + 4.f);
    if(*h < 0) *h += 360.f;
}
static void pal_from(lv_color_t seed){
    float h, s, v; hsv_of(seed, &h, &s, &v);
    float k = s < 0.25f ? s / 0.25f : 1.f;            /* a grey seed keeps grey containers */
    g_pal.primary = seed;
    g_pal.on_primary = theme_on_color(seed);
    if(theme_variant() == 0){
        g_pal.pc = hsv(h, 0.55f * k, 0.36f);       g_pal.on_pc = hsv(h, 0.16f * k, 0.97f);
        g_pal.sc = hsv(h, 0.24f * k, 0.25f);       g_pal.on_sc = hsv(h, 0.10f * k, 0.93f);
        g_pal.tc = hsv(h + 60, 0.42f * k, 0.32f);  g_pal.on_tc = hsv(h + 60, 0.12f * k, 0.95f);
        g_pal.canvas = hsv(h, 0.35f * k, 0.055f);  g_pal.track = hsv(h, 0.22f * k, 0.30f);
        g_pal.clock = hsv(h, 0.28f * k, 0.98f);
    } else {
        g_pal.pc = hsv(h, 0.22f * k, 0.95f);       g_pal.on_pc = hsv(h, 0.70f * k, 0.28f);
        g_pal.sc = hsv(h, 0.10f * k, 0.92f);       g_pal.on_sc = hsv(h, 0.40f * k, 0.24f);
        g_pal.tc = hsv(h + 60, 0.18f * k, 0.94f);  g_pal.on_tc = hsv(h + 60, 0.60f * k, 0.28f);
        g_pal.canvas = hsv(h, 0.04f * k, 0.99f);   g_pal.track = hsv(h, 0.16f * k, 0.86f);
        g_pal.clock = hsv(h, 0.75f * k, 0.34f);
    }
    g_pal_ok = 1;
}
static const m3e_pal_t *pal(void){ if(!g_pal_ok) pal_from(ui_current_accent()); return &g_pal; }

/* objects this kit painted, forgotten when LVGL deletes them */
static lv_obj_t *g_home_root, *g_home_np, *g_home_pp, *g_home_pp_label, *g_home_title, *g_home_artist, *g_home_lib,
                *g_home_search, *g_home_clock, *g_np_root, *g_np_pp, *g_np_prev, *g_np_next, *g_np_cookie, *g_np_wave,
                *g_np_fav, *g_np_mode;
static void forget_cb(lv_event_t *e){ lv_obj_t **slot = lv_event_get_user_data(e); if(slot) *slot = NULL; }
static void track(lv_obj_t **slot, lv_obj_t *o){
    *slot = o;
    if(o) lv_obj_add_event_cb(o, forget_cb, LV_EVENT_DELETE, slot);
}
static int anim_ms(int ms){ return screen_anim_on() ? ms : 0; }

/* a spring for shape changes: radius and size follow an overshoot path */
static const lv_style_prop_t SHAPE_PROPS[] = { LV_STYLE_RADIUS, LV_STYLE_TRANSFORM_WIDTH, LV_STYLE_TRANSFORM_HEIGHT,
                                               LV_STYLE_BG_COLOR, 0 };
static lv_style_transition_dsc_t g_spring, g_still;
static void springs_init(void){
    static int done;
    if(done) return;
    lv_style_transition_dsc_init(&g_spring, SHAPE_PROPS, lv_anim_path_overshoot, 280, 0, NULL);
    lv_style_transition_dsc_init(&g_still, SHAPE_PROPS, lv_anim_path_linear, 0, 0, NULL);
    done = 1;
}
/* a tonal pill (radius = half its height) that squares to `pressed_r` and shrinks a little while pressed */
static void morph_pill(lv_obj_t *o, int h, int pressed_r, lv_color_t bg, lv_color_t bg_pressed){
    springs_init();
    kit_keep(o);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, bg, 0);
    lv_obj_set_style_bg_color(o, bg_pressed, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
    lv_obj_set_style_radius(o, h / 2, 0);
    lv_obj_set_style_radius(o, pressed_r, LV_STATE_PRESSED);
    lv_obj_set_style_transform_width(o, -2, LV_STATE_PRESSED);
    lv_obj_set_style_transform_height(o, -2, LV_STATE_PRESSED);
    const lv_style_transition_dsc_t *t = screen_anim_on() ? &g_spring : &g_still;
    lv_obj_set_style_transition(o, t, 0);
    lv_obj_set_style_transition(o, t, LV_STATE_PRESSED);
}
static lv_color_t pressed_of(lv_color_t bg, lv_color_t on){
    /* the M3 pressed state layer: the content colour over the container at 12 % */
    uint32_t r = (on.red * 31u + bg.red * 225u) / 256u, g = (on.green * 31u + bg.green * 225u) / 256u,
             b = (on.blue * 31u + bg.blue * 225u) / 256u;
    uint32_t rgb = (r << 16) | (g << 8) | b;
    return theme_color_from_rgb(rgb);
}
static void label_colors(lv_obj_t *o, lv_color_t c){
    for(uint32_t i = 0; i < lv_obj_get_child_count(o); i++){
        lv_obj_t *ch = lv_obj_get_child(o, (int32_t)i);
        if(lv_obj_check_type(ch, &lv_label_class)) lv_obj_set_style_text_color(ch, c, 0);
        else lv_obj_set_style_bg_color(ch, c, 0), lv_obj_set_style_border_color(ch, c, 0);
    }
}

/* ================================================================ Home */
/* the card's progress: a thin rounded line between the title's start and the play key */
static int g_home_progress = -1, g_home_have = 0;
static void home_line_area(lv_obj_t *card, lv_area_t *a){
    lv_area_t c; lv_obj_get_coords(card, &c);
    a->x1 = c.x1 + 70; a->x2 = c.x2 - 72; a->y1 = c.y2 - 12; a->y2 = c.y2 - 8;
}
static void home_card_draw(lv_event_t *e){
    lv_obj_t *card = lv_event_get_target(e);
    if(!g_home_have || g_home_progress < 0) return;
    lv_area_t a; home_line_area(card, &a);
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE; d.bg_color = pal()->on_pc; d.bg_opa = LV_OPA_20;
    lv_draw_rect(lv_event_get_layer(e), &d, &a);
    int w = (int)((a.x2 - a.x1) * g_home_progress / 1000);
    if(w < 4) w = 4;
    a.x2 = a.x1 + w;
    d.bg_color = pal()->primary; d.bg_opa = LV_OPA_COVER;
    lv_draw_rect(lv_event_get_layer(e), &d, &a);
}
static void m3e_home_progress(lv_obj_t *card, int progress, int have_track, lv_color_t accent){
    (void)accent;
    if(!card || card != g_home_np) return;
    progress = LV_CLAMP(0, progress, 1000);
    if(progress == g_home_progress && have_track == g_home_have) return;
    g_home_progress = progress; g_home_have = have_track;
    lv_area_t a; home_line_area(card, &a);
    lv_obj_invalidate_area(card, &a);
}
static void search_glyph(lv_obj_t *btn){
    for(uint32_t i = 0; i < lv_obj_get_child_count(btn); i++) lv_obj_add_flag(lv_obj_get_child(btn, (int32_t)i), LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *mg = lv_label_create(btn);
    lv_label_set_text(mg, "\xEF\x80\x82");                                   /* f002 search */
    lv_obj_set_style_text_font(mg, TF(ICON_20), 0);
    lv_obj_center(mg);
}
static void library_fit(lv_obj_t *btn){
    lv_obj_t *icon = NULL, *word = NULL;
    for(uint32_t i = 0; i < lv_obj_get_child_count(btn); i++){
        lv_obj_t *c = lv_obj_get_child(btn, (int32_t)i);
        if(!lv_obj_check_type(c, &lv_label_class)) continue;
        if(strlen(lv_label_get_text(c)) == 3) icon = c; else word = c;
    }
    if(icon) lv_obj_align(icon, LV_ALIGN_LEFT_MID, 20, 0);
    if(word){ lv_obj_set_style_text_font(word, TF(UI_20), 0); lv_obj_align(word, LV_ALIGN_LEFT_MID, 54, 0); }
}
static void home_paint(void){
    const m3e_pal_t *p = pal();
    if(g_home_root){ lv_obj_set_style_bg_color(g_home_root, p->canvas, 0); lv_obj_set_style_bg_opa(g_home_root, LV_OPA_COVER, 0); }
    if(g_home_clock) lv_obj_set_style_text_color(g_home_clock, p->clock, 0);
    if(g_home_np){
        lv_obj_set_style_bg_color(g_home_np, p->pc, 0);
        lv_obj_set_style_bg_color(g_home_np, pressed_of(p->pc, p->on_pc), LV_STATE_PRESSED);
        lv_obj_invalidate(g_home_np);
    }
    if(g_home_title) lv_obj_set_style_text_color(g_home_title, p->on_pc, 0);
    if(g_home_artist){ lv_obj_set_style_text_color(g_home_artist, p->on_pc, 0); lv_obj_set_style_text_opa(g_home_artist, LV_OPA_80, 0); }
    if(g_home_pp){
        lv_obj_set_style_bg_color(g_home_pp, p->primary, 0);
        lv_obj_set_style_bg_color(g_home_pp, pressed_of(p->primary, p->on_primary), LV_STATE_PRESSED);
    }
    if(g_home_pp_label) lv_obj_set_style_text_color(g_home_pp_label, p->on_primary, 0);
    if(g_home_lib){
        lv_obj_set_style_bg_color(g_home_lib, p->sc, 0);
        lv_obj_set_style_bg_color(g_home_lib, pressed_of(p->sc, p->on_sc), LV_STATE_PRESSED);
        label_colors(g_home_lib, p->on_sc);
    }
    if(g_home_search){
        lv_obj_set_style_bg_color(g_home_search, p->tc, 0);
        lv_obj_set_style_bg_color(g_home_search, pressed_of(p->tc, p->on_tc), LV_STATE_PRESSED);
        label_colors(g_home_search, p->on_tc);
    }
}
static void m3e_home(const home_parts_t *p){
    home_set_backdrop_enabled(0);
    track(&g_home_root, p->root);
    lv_obj_set_pos(p->status, 0, 16);
    /* the clock: big, round and tinted by the cover; the date under it */
    track(&g_home_clock, p->clock);
    lv_obj_set_style_text_font(p->clock, TF(CLOCK), 0);
    lv_obj_set_pos(p->clock, 0, 36);
    lv_obj_set_pos(p->date, 0, 128);
    lv_obj_set_style_text_color(p->date, TC(TEXT_SECONDARY), 0);
    lv_obj_set_pos(p->weather, 0, 150);
    lv_obj_add_flag(p->hint, LV_OBJ_FLAG_HIDDEN);                      /* DECORATIVE: the swipe chevron */
    /* Library (a wide pill) + Search (a circle), 56 tall, centred together (66..294) */
    lv_obj_set_pos(p->library, 66, 176); lv_obj_set_size(p->library, 164, 56);
    morph_pill(p->library, 56, 18, TC(SURFACE), TC(SURFACE_PRESSED));
    library_fit(p->library);
    track(&g_home_lib, p->library);
    lv_obj_set_pos(p->search, 238, 176); lv_obj_set_size(p->search, 56, 56);
    morph_pill(p->search, 56, 18, TC(SURFACE), TC(SURFACE_PRESSED));
    search_glyph(p->search);
    track(&g_home_search, p->search);
    /* the now-playing card: a primary-container pill following the bottom of the glass */
    lv_obj_set_pos(p->np, 50, 244); lv_obj_set_size(p->np, 260, 64);
    morph_pill(p->np, 64, 22, TC(SURFACE), TC(SURFACE_PRESSED));
    lv_obj_add_event_cb(p->np, home_card_draw, LV_EVENT_DRAW_MAIN_END, NULL);
    track(&g_home_np, p->np);
    lv_obj_set_pos(p->np_thumb, 8, 8); lv_obj_set_size(p->np_thumb, 48, 48);
    lv_obj_set_style_radius(p->np_thumb, LV_RADIUS_CIRCLE, 0);
    if(p->np_art){ lv_obj_set_size(p->np_art, 48, 48); lv_obj_center(p->np_art); }
    lv_obj_set_x(p->np_title, 66); lv_obj_set_x(p->np_artist, 66);
    lv_obj_set_style_text_font(p->np_title, TF(USER_16), 0);
    track(&g_home_title, p->np_title); track(&g_home_artist, p->np_artist);
    lv_obj_set_pos(p->pp, 260 - 8 - 48, 8); lv_obj_set_size(p->pp, 48, 48);
    morph_pill(p->pp, 48, 14, TC(ACCENT_PRIMARY), TC(ACCENT_PRIMARY));
    lv_obj_set_style_text_font(p->pp_label, TF(UI_20), 0);
    track(&g_home_pp, p->pp); track(&g_home_pp_label, p->pp_label);
    g_home_progress = -1;
    home_paint();
}

/* ================================================================ Now Playing */
static int g_np_value;            /* 0..1000 */
static int g_amp10 = M3E_WAVE_AMP; /* current wave amplitude, tenths of a px */
static int g_lobe = 13;           /* the cookie's lobe radius: 13 playing, 6 paused (a circle) */
static int g_playing = -1;

static void wave_point(int cx, int cy, int a10, int amp10, lv_point_precise_t *pt){
    float a = a10 * (float)M_PI / 1800.f;
    float rel = (a10 - M3E_ARC_ROT * 10) * (float)M_PI / 1800.f;
    float r = M3E_WAVE_R + amp10 / 10.f * sinf(M3E_WAVE_N * rel);
    pt->x = (lv_value_precise_t)lroundf(cx + r * cosf(a));
    pt->y = (lv_value_precise_t)lroundf(cy + r * sinf(a));
}
static int head10(int v){ return M3E_ARC_ROT * 10 + M3E_ARC_SWEEP * 10 * v / 1000; }
/* redraw only the part of the ring between two angles (tenths of a degree), the gap and the track's start included */
static void wave_invalidate(int from10, int to10){
    if(!g_np_wave) return;
    lv_area_t c; lv_obj_get_coords(g_np_wave, &c);
    int cx = c.x1 + 180, cy = c.y1 + 180, pad = M3E_WAVE_W + 5;
    lv_area_t a = { 32767, 32767, -32768, -32768 };
    if(from10 > to10){ int t = from10; from10 = to10; to10 = t; }
    for(int r = M3E_WAVE_R - 4; r <= M3E_WAVE_R + 4; r += 8)
        for(int a10 = from10;; a10 += 50){
            if(a10 > to10) a10 = to10;
            float ang = a10 * (float)M_PI / 1800.f;
            int x = cx + (int)lroundf(r * cosf(ang)), y = cy + (int)lroundf(r * sinf(ang));
            a.x1 = LV_MIN(a.x1, x); a.x2 = LV_MAX(a.x2, x);
            a.y1 = LV_MIN(a.y1, y); a.y2 = LV_MAX(a.y2, y);
            if(a10 == to10) break;
        }
    a.x1 -= pad; a.y1 -= pad; a.x2 += pad; a.y2 += pad;
    lv_obj_invalidate_area(g_np_wave, &a);
}
static void wave_draw(lv_event_t *e){
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t c; lv_obj_get_coords(o, &c);
    int cx = c.x1 + 180, cy = c.y1 + 180;
    int end10 = (M3E_ARC_ROT + M3E_ARC_SWEEP) * 10, head = head10(g_np_value);
    const m3e_pal_t *p = pal();
    /* the unplayed track, flat, and the stop dot at its end */
    int t0 = head + (g_np_value > 0 ? M3E_GAP * 10 : 0);
    if(t0 < end10 - 10){
        lv_draw_arc_dsc_t d; lv_draw_arc_dsc_init(&d);
        d.center.x = cx; d.center.y = cy; d.radius = M3E_WAVE_R + M3E_TRACK_W / 2; d.width = M3E_TRACK_W;
        d.start_angle = t0 / 10; d.end_angle = end10 / 10; d.color = p->track; d.opa = LV_OPA_COVER; d.rounded = 1;
        lv_draw_arc(layer, &d);
    }
    lv_draw_rect_dsc_t dot; lv_draw_rect_dsc_init(&dot);
    dot.radius = LV_RADIUS_CIRCLE; dot.bg_color = p->primary; dot.bg_opa = LV_OPA_COVER;
    lv_point_precise_t sp; wave_point(cx, cy, end10, 0, &sp);
    lv_area_t da = { (int32_t)sp.x - 2, (int32_t)sp.y - 2, (int32_t)sp.x + 2, (int32_t)sp.y + 2 };
    lv_draw_rect(layer, &dot, &da);
    if(g_np_value <= 0) return;
    /* the played part: a sine wave along the ring, as short round-capped segments; only those in the area */
    lv_draw_line_dsc_t l; lv_draw_line_dsc_init(&l);
    l.color = p->primary; l.width = M3E_WAVE_W; l.round_start = l.round_end = 1; l.opa = LV_OPA_COVER;
    const lv_area_t *clip = &layer->_clip_area;
    lv_point_precise_t a, b;
    int start10 = M3E_ARC_ROT * 10;
    wave_point(cx, cy, start10, g_amp10, &a);
    for(int a10 = start10; a10 < head;){
        int n10 = a10 + M3E_STEP_10; if(n10 > head) n10 = head;
        wave_point(cx, cy, n10, g_amp10, &b);
        lv_area_t box = { (int32_t)LV_MIN(a.x, b.x) - 4, (int32_t)LV_MIN(a.y, b.y) - 4,
                          (int32_t)LV_MAX(a.x, b.x) + 4, (int32_t)LV_MAX(a.y, b.y) + 4 };
        if(box.x2 >= clip->x1 && box.x1 <= clip->x2 && box.y2 >= clip->y1 && box.y1 <= clip->y2){
            l.p1 = a; l.p2 = b;
            lv_draw_line(layer, &l);
        }
        a = b; a10 = n10;
    }
}
static void m3e_np_progress(int value){
    value = LV_CLAMP(0, value, 1000);
    int old = head10(g_np_value), now = head10(value);
    if(old / 2 == now / 2 && (value > 0) == (g_np_value > 0)){ g_np_value = value; return; }   /* under 0.2 degree */
    g_np_value = value;
    wave_invalidate(LV_MIN(old, now) - 20, LV_MAX(old, now) + M3E_GAP * 10 + 20);
}
static void amp_exec(void *var, int32_t v){
    (void)var;
    g_amp10 = v;
    wave_invalidate(M3E_ARC_ROT * 10, head10(g_np_value) + 10);
}
static void lobe_exec(void *var, int32_t v){ g_lobe = v; if(var) lv_obj_invalidate(var); }
/* the cover's backing: a disc with twelve round lobes (a "cookie"); smaller lobes = a plain circle */
static void cookie_draw(lv_event_t *e){
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t c; lv_obj_get_coords(o, &c);
    int cx = (c.x1 + c.x2) / 2, cy = (c.y1 + c.y2) / 2;
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE; d.bg_color = pal()->pc; d.bg_opa = LV_OPA_COVER;
    lv_area_t a = { cx - 78, cy - 78, cx + 78, cy + 78 };
    lv_draw_rect(layer, &d, &a);
    float turn = (13 - g_lobe) * 2.f;       /* the lobes turn a little as they shrink: the morph reads as a twist */
    for(int i = 0; i < 12; i++){
        float ang = (i * 30.f + turn) * (float)M_PI / 180.f;
        int lx = cx + (int)lroundf(72 * cosf(ang)), ly = cy + (int)lroundf(72 * sinf(ang));
        lv_area_t la = { lx - g_lobe, ly - g_lobe, lx + g_lobe, ly + g_lobe };
        lv_draw_rect(layer, &d, &la);
    }
}
static void np_paint(void){
    const m3e_pal_t *p = pal();
    if(g_np_root){ lv_obj_set_style_bg_color(g_np_root, p->canvas, 0); lv_obj_set_style_bg_opa(g_np_root, LV_OPA_COVER, 0); }
    if(g_np_pp){
        lv_obj_set_style_text_color(g_np_pp, p->on_primary, 0);
        lv_obj_set_style_bg_color(g_np_pp, pressed_of(p->primary, p->on_primary), LV_STATE_PRESSED);
    }
    lv_obj_t *side[2] = { g_np_prev, g_np_next };
    for(int i = 0; i < 2; i++) if(side[i]){
        lv_obj_set_style_bg_color(side[i], p->sc, 0);
        lv_obj_set_style_bg_color(side[i], pressed_of(p->sc, p->on_sc), LV_STATE_PRESSED);
        lv_obj_set_style_text_color(side[i], p->on_sc, 0);
    }
    if(g_np_cookie) lv_obj_invalidate(g_np_cookie);
    if(g_np_wave) lv_obj_invalidate(g_np_wave);
}
/* a transport key: a label with a tonal fill, its glyph centred by padding */
static void np_key(lv_obj_t *k, int w, int h, int pad_top, int x, int y){
    lv_obj_set_size(k, w, h);
    lv_obj_set_style_text_align(k, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(k, pad_top, 0);
    lv_obj_align(k, LV_ALIGN_TOP_MID, x, y);
    lv_obj_set_ext_click_area(k, 6);
}
static void m3e_np(const np_parts_t *p){
    ui_np_backdrop_enabled(0);
    track(&g_np_root, p->root);
    /* the ring stays (ui.c's seek band follows it) but draws nothing: the wave below is the progress */
    lv_obj_set_style_arc_opa(p->ring, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(p->ring, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(p->ring, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_t *w = lv_obj_create(p->root);
    lv_obj_remove_style_all(w);
    lv_obj_set_size(w, 360, 360);
    lv_obj_set_pos(w, 0, 0);
    lv_obj_clear_flag(w, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(w, wave_draw, LV_EVENT_DRAW_MAIN, NULL);
    kit_isolate(w);
    lv_obj_move_to_index(w, lv_obj_get_index(p->ring) + 1);
    track(&g_np_wave, w);
    g_np_value = 0;
    /* the cover: round, on a scalloped primary-container cookie */
    lv_obj_align(p->cover, LV_ALIGN_TOP_MID, 0, 34);
    lv_obj_set_style_radius(p->cover, LV_RADIUS_CIRCLE, 0);
    lv_obj_t *ck = lv_obj_create(p->root);
    lv_obj_remove_style_all(ck);
    lv_obj_set_size(ck, 172, 172);
    lv_obj_align(ck, LV_ALIGN_TOP_MID, 0, 34 + 74 - 86);
    lv_obj_clear_flag(ck, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(ck, cookie_draw, LV_EVENT_DRAW_MAIN, NULL);
    kit_isolate(ck);
    lv_obj_move_to_index(ck, lv_obj_get_index(p->cover));
    track(&g_np_cookie, ck);
    /* text: a bold title, then artist and album */
    lv_obj_set_style_text_font(p->title, TF(UI_22), 0);
    lv_obj_align(p->title, LV_ALIGN_TOP_MID, 0, 192);
    lv_obj_align(p->artist, LV_ALIGN_TOP_MID, 0, 221);
    lv_obj_align(p->album, LV_ALIGN_TOP_MID, 0, 241);
    /* transport: a big primary play key between two tonal circles */
    springs_init();
    np_key(p->pp, 76, 52, 9, 0, 262);
    lv_obj_set_style_text_font(p->pp, TF(UI_28), 0);
    lv_obj_set_style_bg_opa(p->pp, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(p->pp, 26, 0);
    lv_obj_set_style_radius(p->pp, 12, LV_STATE_PRESSED);
    lv_obj_set_style_transform_width(p->pp, -3, LV_STATE_PRESSED);
    lv_obj_set_style_transform_height(p->pp, -2, LV_STATE_PRESSED);
    lv_obj_set_style_transition(p->pp, screen_anim_on() ? &g_spring : &g_still, 0);
    lv_obj_set_style_transition(p->pp, screen_anim_on() ? &g_spring : &g_still, LV_STATE_PRESSED);
    ui_np_pp_filled(1);                                      /* ui.c recolours the fill with the accent */
    lv_obj_set_style_bg_color(p->pp, pal()->primary, 0);
    track(&g_np_pp, p->pp);
    lv_obj_t *side[2] = { p->prev, p->next };
    for(int i = 0; i < 2; i++){
        np_key(side[i], 48, 48, 10, i ? 74 : -74, 264);
        lv_obj_set_style_text_font(side[i], TF(UI_24), 0);
        lv_obj_set_style_bg_opa(side[i], LV_OPA_COVER, 0);
        lv_obj_set_style_radius(side[i], 24, 0);
        lv_obj_set_style_radius(side[i], 12, LV_STATE_PRESSED);
        lv_obj_set_style_transition(side[i], screen_anim_on() ? &g_spring : &g_still, 0);
        lv_obj_set_style_transition(side[i], screen_anim_on() ? &g_spring : &g_still, LV_STATE_PRESSED);
    }
    track(&g_np_prev, p->prev); track(&g_np_next, p->next);
    /* play order, heart / moon at the owner's ring-theme spots; times under the transport, in the ring's gap */
    lv_obj_update_layout(p->root);
    lv_obj_t *k[3] = { p->mode, p->fav, p->sleep };
    for(int i = 0; i < 3; i++) lv_obj_set_y(k[i], 126);
    track(&g_np_fav, p->fav); track(&g_np_mode, p->mode);
    lv_obj_t *t[3] = { p->elapsed, p->sep, p->remain };
    for(int i = 0; i < 3; i++){ lv_obj_set_y(t[i], 320); lv_obj_set_style_text_font(t[i], TF(UI_12), 0); }
    g_playing = -1;
    np_paint();
}
static void m3e_np_state(int playing, int have_track){
    playing = playing && have_track;
    if(playing == g_playing) return;
    int first = g_playing < 0;
    g_playing = playing;
    int amp = playing ? M3E_WAVE_AMP : 0, lobe = playing ? 13 : 6;
    if(g_np_pp) lv_obj_set_style_radius(g_np_pp, playing ? 16 : 26, 0);   /* the transition springs between them */
    if(first || !screen_anim_on()){ amp_exec(NULL, amp); lobe_exec(g_np_cookie, lobe); return; }
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_exec_cb(&a, amp_exec);
    lv_anim_set_var(&a, &g_amp10);
    lv_anim_set_values(&a, g_amp10, amp);
    lv_anim_set_duration(&a, 320);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
    if(g_np_cookie){
        lv_anim_t b; lv_anim_init(&b);
        lv_anim_set_exec_cb(&b, lobe_exec);
        lv_anim_set_var(&b, g_np_cookie);
        lv_anim_set_values(&b, g_lobe, lobe);
        lv_anim_set_duration(&b, 420);
        lv_anim_set_path_cb(&b, lv_anim_path_overshoot);
        lv_anim_start(&b);
    }
}
static void m3e_cover(lv_obj_t *cover, lv_obj_t *note, int show, int loading){
    if(!cover || !note) return;
    lv_obj_set_style_bg_color(cover, pal()->sc, 0);
    lv_label_set_text(note, loading ? LV_SYMBOL_REFRESH : LV_SYMBOL_AUDIO);
    lv_obj_set_style_text_font(note, TF(UI_32), 0);
    lv_obj_set_style_text_color(note, pal()->on_sc, 0);
    if(show) lv_obj_center(note);
}

/* ================================================================ the styling pass (lists, Settings, popups) */
static void row_pill(lv_obj_t *o){
    int h = lv_obj_get_style_height(o, 0);
    int r = (h > 0 && h < 120) ? h / 2 : 24;
    springs_init();
    lv_obj_set_style_radius(o, r, 0);
    lv_obj_set_style_radius(o, 12, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(o, TC(SURFACE), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, TC(SURFACE_SELECTED), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_transition(o, screen_anim_on() ? &g_spring : &g_still, 0);
    lv_obj_set_style_transition(o, screen_anim_on() ? &g_spring : &g_still, LV_STATE_PRESSED);
}
/* big words and numbers set in Default's large faces: the bold face instead (glyph-only labels keep their face) */
static int is_large_text(lv_obj_t *o){
    const char *t = lv_label_get_text(o);
    if(!t || !*t || ((unsigned char)t[0] == 0xEF && strlen(t) == 3)) return 0;
    const lv_font_t *f = lv_obj_get_style_text_font(o, 0);
    return f == theme_font(THEME_FONT_UI_28) || f == theme_font(THEME_FONT_UI_32) || f == theme_font(THEME_FONT_UI_36)
        || f == theme_font(THEME_FONT_UI_40);
}
static void m3e_style(lv_obj_t *o, kit_role_t r){
    switch(r){
    case KIT_ROW:
        row_pill(o);
        break;
    case KIT_ROW_CHEVRON:
        lv_obj_set_style_text_color(o, TC(ACCENT_PRIMARY), 0);
        break;
    case KIT_TITLE:
        lv_obj_set_style_text_color(o, TC(TEXT_PRIMARY), 0);
        break;
    case KIT_SECTION:
        lv_obj_set_style_text_color(o, TC(ACCENT_PRIMARY), 0);
        break;
    case KIT_BUTTON: case KIT_ICON_BUTTON:
        if(lv_obj_get_style_bg_opa(o, 0) > LV_OPA_10){
            lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_radius(o, 12, LV_STATE_PRESSED);
            lv_obj_set_style_border_width(o, 0, 0);
            lv_obj_set_style_shadow_width(o, 0, 0);
        } else lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
        break;
    case KIT_CARD:
        if(lv_obj_get_style_bg_opa(o, 0) > LV_OPA_10) lv_obj_set_style_radius(o, 28, 0);
        break;
    case KIT_POPUP:
        lv_obj_set_style_radius(o, 32, 0);
        lv_obj_set_style_border_width(o, 0, 0);
        break;
    case KIT_SLIDER: case KIT_BAR:
        lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
        lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, LV_PART_KNOB);
        break;
    case KIT_ROLLER: case KIT_TEXTAREA:
        lv_obj_set_style_radius(o, 24, 0);
        lv_obj_set_style_radius(o, 16, LV_PART_SELECTED);
        break;
    case KIT_KEYBOARD:
        lv_obj_set_style_radius(o, 14, LV_PART_ITEMS);
        break;
    case KIT_TEXT:
        if(is_large_text(o)) lv_obj_set_style_text_font(o, &diskos_m3e_bold_32, 0);   /* the volume readout and the like */
        break;
    default: break;
    }
}
static void m3e_qs_tile(lv_obj_t *c, lv_obj_t *g, lv_obj_t *cap, int on, int toggle){
    (void)toggle;
    const m3e_pal_t *p = pal();
    lv_obj_set_style_radius(c, on ? 18 : LV_RADIUS_CIRCLE, 0);       /* lit tiles square up: the M3E shape for "on" */
    lv_obj_set_style_bg_color(c, on ? p->primary : p->sc, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(c, 0, 0);
    if(g) lv_obj_set_style_text_color(g, on ? p->on_primary : p->on_sc, 0);
    if(cap) lv_obj_set_style_text_color(cap, TC(TEXT_SECONDARY), 0);
}
static void m3e_accent(lv_color_t accent){
    pal_from(accent);
    home_paint();
    np_paint();
}

const theme_kit_t theme_kit_m3e = { .id = "m3e", .style = m3e_style, .home = m3e_home,
                                    .home_progress = m3e_home_progress, .nowplaying = m3e_np,
                                    .np_progress = m3e_np_progress, .np_state = m3e_np_state,
                                    .np_cover_state = m3e_cover, .qs_tile = m3e_qs_tile, .accent = m3e_accent };
