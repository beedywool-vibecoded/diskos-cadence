/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Cadence on the Disc: the screens (Apps > Cadence).
 *
 *   SCR_CADENCE   the hub: link state, the library's lists, search, Sync and Settings rows
 *   SCR_CADLIST   one list at a time (songs, albums, artists, playlists, liked, an album, a search) with its own
 *                 back stack, so Album > songs > Back returns to Albums at the same place
 *   SCR_CADSET    Link, Sync or Settings (one screen, three pages)
 *
 * Rows are the diskOS list rows (268 px wide, title + subtitle, chevron to drill down, switches inside the row), so
 * every theme draws them its own way; the Material theme's styling pass makes them linked rows, its round_list runs the
 * lists under the round edge. Sentence case, short words, the kit's toast wording. Nothing here blocks: the lists are
 * read from the catalog on the card (a few ms), everything else is asked of cadence.c. */
#include "screens.h"
#include "theme.h"
#include "theme_kit.h"
#include "cadence.h"
#include "cadence_store.h"
#include "indic.h"
#include "rowpool.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ROW_W 268

static lv_obj_t *g_hub, *g_list_root, *g_set_root;
static lv_timer_t *g_timer;

int ui_cadence_screen_open(void){
    int s = screen_current();
    return s == SCR_CADENCE || s == SCR_CADLIST || s == SCR_CADSET;
}

/* ================================================================ building blocks */
static lv_obj_t *make_list(lv_obj_t *root){
    lv_obj_t *list = lv_obj_create(root);
    lv_obj_remove_style_all(list);
    lv_obj_set_pos(list, 30, 70);
    lv_obj_set_size(list, 300, 250);
    lv_obj_set_style_pad_row(list, 8, 0);
    lv_obj_set_style_pad_bottom(list, 44, 0);   /* the last row scrolls clear of the round bezel */
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLL_MOMENTUM);
    return list;
}
static lv_obj_t *card(lv_obj_t *list, int h){
    lv_obj_t *row = lv_button_create(list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, ROW_W, h);
    lv_obj_set_style_radius(row, 12, 0);
    lv_obj_set_style_bg_color(row, TC(SURFACE), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_70, 0);
    lv_obj_set_style_bg_color(row, TC(SURFACE_PRESSED), LV_STATE_PRESSED);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    return row;
}
static lv_obj_t *label_in(lv_obj_t *row, const char *t, int y, int w, const lv_font_t *f, lv_color_t c){
    lv_obj_t *l = lv_label_create(row);
    lv_label_set_text(l, t);
    lv_obj_set_pos(l, 18, y); lv_obj_set_size(l, w, y <= 6 ? 20 : 18);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, c, 0);
    return l;
}
/* a row: title, optional subtitle, chevron when it opens something; cb NULL = information only */
static lv_obj_t *row(lv_obj_t *list, const char *title, const char *sub, lv_event_cb_t cb, void *ud, const char *id, int chevron){
    lv_obj_t *r = card(list, sub && *sub ? 50 : 44);
    if(cb) ui_on(r, cb, LV_EVENT_CLICKED, ud, id, UI_CORE); else lv_obj_remove_flag(r, LV_OBJ_FLAG_CLICKABLE);
    int w = chevron ? 214 : 232;
    if(sub && *sub){
        label_in(r, title, 6, w, TF(UI_16), TC(TEXT_PRIMARY));
        label_in(r, sub, 27, w, TF(UI_14), TC(TEXT_SECONDARY));
    } else {
        lv_obj_t *l = label_in(r, title, 12, w, TF(UI_16), TC(TEXT_PRIMARY));
        lv_obj_set_height(l, 20);
    }
    if(chevron){
        lv_obj_t *ch = lv_label_create(r);
        lv_label_set_text(ch, LV_SYMBOL_RIGHT);
        lv_obj_align(ch, LV_ALIGN_RIGHT_MID, -14, 0);
        lv_obj_set_style_text_color(ch, TC(TEXT_SECONDARY), 0);
    }
    theme_list_row(r);
    return r;
}
static lv_obj_t *switch_row(lv_obj_t *list, const char *title, const char *sub, int on, lv_event_cb_t cb, const char *id){
    lv_obj_t *r = card(list, sub && *sub ? 50 : 44);
    ui_on(r, cb, LV_EVENT_CLICKED, NULL, id, UI_CORE);
    if(sub && *sub){ label_in(r, title, 6, 180, TF(UI_16), TC(TEXT_PRIMARY)); label_in(r, sub, 27, 180, TF(UI_14), TC(TEXT_SECONDARY)); }
    else label_in(r, title, 12, 180, TF(UI_16), TC(TEXT_PRIMARY));
    lv_obj_t *sw = lv_switch_create(r);
    lv_obj_clear_flag(sw, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(sw, 52, 28);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, -14, 0);
    lv_obj_set_style_bg_color(sw, ui_current_accent(), LV_PART_INDICATOR | LV_STATE_CHECKED);
    if(on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    theme_list_row(r);
    return r;
}
/* a choice row: the chosen one is the selected surface with a check */
static lv_obj_t *choice_row(lv_obj_t *list, const char *title, const char *sub, int chosen, lv_event_cb_t cb, void *ud, const char *id){
    lv_obj_t *r = row(list, title, sub, cb, ud, id, 0);
    if(chosen){
        lv_obj_set_style_bg_color(r, TC(SURFACE_SELECTED), 0);
        lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
        lv_obj_t *ck = lv_label_create(r);
        lv_label_set_text(ck, LV_SYMBOL_OK);
        lv_obj_align(ck, LV_ALIGN_RIGHT_MID, -16, 0);
        lv_obj_set_style_text_color(ck, ui_current_accent(), 0);
    }
    return r;
}
static void section(lv_obj_t *list, const char *t){
    lv_obj_t *l = lv_label_create(list);
    lv_label_set_text(l, t);
    lv_obj_set_width(l, ROW_W - 16);
    lv_obj_set_style_pad_top(l, 6, 0);
    lv_obj_set_style_text_font(l, TF(UI_14), 0);
    lv_obj_set_style_text_color(l, TC(TEXT_SECONDARY), 0);
    kit_section(l);
}
static lv_obj_t *note(lv_obj_t *list, const char *t, const lv_font_t *f, lv_color_t c){
    lv_obj_t *l = lv_label_create(list);
    lv_label_set_text(l, t);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, 248);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, c, 0);
    return l;
}
static lv_obj_t *button(lv_obj_t *list, const char *t, lv_event_cb_t cb, const char *id){
    lv_obj_t *b = lv_button_create(list);
    lv_obj_set_size(b, 190, 44);
    lv_obj_set_style_radius(b, 22, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, ui_current_accent(), 0);
    lv_obj_set_ext_click_area(b, 6);
    ui_on(b, cb, LV_EVENT_CLICKED, NULL, id, UI_CORE);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, t);
    lv_obj_set_style_text_font(l, TF(UI_18), 0);
    lv_obj_set_style_text_color(l, theme_on_color(ui_current_accent()), 0);
    lv_obj_center(l);
    kit_button(b);
    return b;
}
static void fmt_bytes(int64_t b, char *out, size_t cap){
    if(b >= 1000000000LL) snprintf(out, cap, "%.1f GB", b / 1e9);
    else snprintf(out, cap, "%d MB", (int)(b / 1000000));
}
static void restyle(lv_obj_t *root){ kit_restyle(root); ui_headers_fit(root); }

/* ================================================================ the hub */
static int g_hub_sig = -1;
static void open_list(int kind, const char *arg, const char *title);
static void open_set(int page);
enum { PG_LINK = 0, PG_SYNC, PG_SETTINGS };
static void hub_list_cb(lv_event_t *e){
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    static const char *const T[] = { "Songs", "Albums", "Artists", "Playlists", "Liked songs" };
    open_list(k, "", T[k]);
}
static void search_done(const char *text){
    if(!text || !*text) return;
    open_list(CL_SEARCH, text, text);
}
static void hub_search_cb(lv_event_t *e){ (void)e; kbinput_open("Search Cadence", "", search_done); }
static void hub_link_cb(lv_event_t *e){ (void)e; open_set(PG_LINK); }
static void hub_sync_cb(lv_event_t *e){ (void)e; open_set(PG_SYNC); }
static void hub_settings_cb(lv_event_t *e){ (void)e; open_set(PG_SETTINGS); }
static int hub_sig(void){
    cadence_status s; cadence_status_get(&s);
    return s.linked + 2 * s.online + 4 * s.wifi + 8 * s.library_busy + 16 * (s.library_songs > 0) + 32 * s.sync_state
         + 256 * (s.library_songs % 997) + 300000 * s.card;
}
static void hub_build(void){
    lv_obj_clean(g_hub);
    ui_header(g_hub, "Cadence");
    lv_obj_t *list = make_list(g_hub);
    cadence_status s; cadence_status_get(&s);
    if(!s.linked){
        note(list, "Play your Cadence library on this Disc.", TF(UI_18), TC(TEXT_PRIMARY));
        button(list, "Link", hub_link_cb, "cadence.hub.link");
        if(s.link_error[0]) note(list, s.link_error, TF(UI_14), TC(TEXT_MUTED));
        restyle(g_hub);
        return;
    }
    char sub[96];
    if(!s.wifi) snprintf(sub, sizeof sub, "Wi-Fi off: synced songs only");
    else if(!s.online) snprintf(sub, sizeof sub, "Can't reach Cadence");
    else if(s.library_busy) snprintf(sub, sizeof sub, "Updating the library");
    else snprintf(sub, sizeof sub, "%s", s.account_name[0] ? s.account_name : "Connected");
    note(list, sub, TF(UI_14), TC(TEXT_SECONDARY));
    if(!s.card){ note(list, "No microSD card.", TF(UI_16), TC(TEXT_PRIMARY)); restyle(g_hub); return; }
    row(list, "Search", NULL, hub_search_cb, NULL, "cadence.hub.search", 1);
    row(list, "Liked songs", NULL, hub_list_cb, (void *)(intptr_t)CL_LIKED, "cadence.hub.liked", 1);
    row(list, "Playlists", NULL, hub_list_cb, (void *)(intptr_t)CL_PLAYLISTS, "cadence.hub.playlists", 1);
    row(list, "Albums", NULL, hub_list_cb, (void *)(intptr_t)CL_ALBUMS, "cadence.hub.albums", 1);
    row(list, "Artists", NULL, hub_list_cb, (void *)(intptr_t)CL_ARTISTS, "cadence.hub.artists", 1);
    char n[48]; snprintf(n, sizeof n, "%d", s.library_songs);
    row(list, "Songs", s.library_songs ? n : NULL, hub_list_cb, (void *)(intptr_t)CL_SONGS, "cadence.hub.songs", 1);
    section(list, "On this Disc");
    char ss[96];
    if(s.sync_state == CAD_SYNC_RUNNING) snprintf(ss, sizeof ss, "%s", s.sync_note);
    else if(s.sync_have) snprintf(ss, sizeof ss, "%d song%s on the card", s.sync_have, s.sync_have == 1 ? "" : "s");
    else snprintf(ss, sizeof ss, "%s", s.sync_note[0] ? s.sync_note : "Nothing synced yet");
    row(list, "Sync", ss, hub_sync_cb, NULL, "cadence.hub.sync", 1);
    row(list, "Settings", NULL, hub_settings_cb, NULL, "cadence.hub.settings", 1);
    restyle(g_hub);
}
void cadence_ui_hub_create(lv_obj_t *root){ g_hub = root; }
void cadence_open(void){
    cadence_refresh();
    screen_show(SCR_CADENCE);
}
void cadence_ui_hub_enter(void){ g_hub_sig = hub_sig(); hub_build(); }

/* ================================================================ lists
 * A list is virtual (rowpool.c, as the Library): only the rows on screen exist, bound from a window of the catalog read
 * on demand (WIN rows around what shows), so a whole library of any size scrolls. A search is read whole (at most
 * SEARCH_MAX rows). Play all / Download to Disc are ordinary rows above the pooled ones. */
#define WIN 120
#define SEARCH_MAX 600
#define LROW_H 50
#define LGAP 8
typedef struct { int kind; char arg[CAD_KEY_MAX]; char title[CAD_TXT]; int32_t scroll; } level;
static level g_stack[6]; static int g_depth;
static cst_list g_cur;                  /* rows [g_win, g_win + g_cur.n) of the list */
static int g_win, g_total, g_nhdr;
static row_pool_t g_rows;
static lv_obj_t *g_list_obj;
static int64_t g_list_lib;
static int g_list_closed;               /* built before the catalog was open */
static void list_build(void);
static void list_back_cb(lv_event_t *e){
    if(lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    if(g_depth > 1){ g_depth--; list_build(); return; }
    g_depth = 0;
    screen_back();
}
static void push(int kind, const char *arg, const char *title){
    if(g_depth > 0 && g_list_obj) g_stack[g_depth - 1].scroll = lv_obj_get_scroll_y(g_list_obj);
    if(g_depth >= (int)(sizeof g_stack / sizeof g_stack[0])) g_depth--;
    level *l = &g_stack[g_depth++];
    l->kind = kind; l->scroll = 0;
    snprintf(l->arg, sizeof l->arg, "%s", arg ? arg : "");
    snprintf(l->title, sizeof l->title, "%s", title ? title : "");
}
static void open_list(int kind, const char *arg, const char *title){
    if(screen_current() != SCR_CADLIST) g_depth = 0;
    push(kind, arg, title);
    if(screen_current() == SCR_CADLIST) list_build();
    else screen_show(SCR_CADLIST);
}
static level *top(void){ return g_depth > 0 ? &g_stack[g_depth - 1] : NULL; }
/* row i of the list in the window (read again around i when it is outside); 0 = not available */
static int row_at(int i){
    level *l = top();
    if(!l || i < 0 || i >= g_total) return 0;
    if(i >= g_win && i < g_win + g_cur.n) return 1;
    if(l->kind == CL_SEARCH) return 0;
    int from = i - WIN / 3; if(from < 0) from = 0;
    cst_list nl;
    if(cst_query_page((cst_kind)l->kind, l->arg, from, WIN, &nl) < 0) return 0;
    cst_list_free(&g_cur); g_cur = nl; g_win = from;
    return i >= g_win && i < g_win + g_cur.n;
}
static char row_type(int i){ return row_at(i) ? g_cur.type[i - g_win] : 0; }
/* play the list's songs from row i: a queue window around it (cadence_play keeps 100) */
static void play_from(int i){
    level *l = top();
    if(!l) return;
    int from = i - CAD_QUEUE_MAX / 4; if(from < 0) from = 0;
    cst_list q; int n;
    if(l->kind == CL_SEARCH){ q = g_cur; from = 0; n = q.n; }
    else if((n = cst_query_page((cst_kind)l->kind, l->arg, from, CAD_QUEUE_MAX, &q)) <= 0) return;
    const char *keys[CAD_QUEUE_MAX]; int k = 0, start = 0;
    for(int j = 0; j < q.n && k < CAD_QUEUE_MAX; j++){
        if(q.type[j] != 's') continue;
        if(from + j == i) start = k;
        keys[k++] = cst_key(&q, j);
    }
    int ok = k && cadence_play_keys(keys, k, start, 0, 1);
    if(l->kind != CL_SEARCH) cst_list_free(&q);
    if(ok) screen_show(SCR_NOWPLAYING);
}
static void item_open(int i){
    char t = row_type(i);
    if(!t) return;
    if(t == 's'){ play_from(i); return; }
    int kind = t == 'a' ? CL_ALBUM_SONGS : t == 'r' ? CL_ARTIST_SONGS : CL_PLAYLIST_SONGS;
    char key[CAD_KEY_MAX], title[CAD_TXT];
    snprintf(key, sizeof key, "%s", cst_key(&g_cur, i - g_win)); snprintf(title, sizeof title, "%s", cst_title(&g_cur, i - g_win));
    open_list(kind, key, title);
}
static void item_cb(lv_event_t *e){
    if(lv_event_get_code(e) != LV_EVENT_SHORT_CLICKED) return;
    int i = row_slot_index(lv_event_get_user_data(e));
    if(i >= 0) item_open(i);
}
/* a long press on a song: Download to Disc / Remove from Disc */
static void item_long_cb(lv_event_t *e){
    if(lv_event_get_code(e) != LV_EVENT_LONG_PRESSED) return;
    int i = row_slot_index(lv_event_get_user_data(e));
    if(row_type(i) != 's') return;
    const char *k = cst_key(&g_cur, i - g_win);
    int on = !cadence_picked(k);
    cadence_pick(k, on);
    ui_toast(on ? "Added to the Disc. It syncs on Wi-Fi." : "Removed from the Disc.");
}
static void play_all_cb(lv_event_t *e){ (void)e; for(int i = 0; i < g_total && i < 2000; i++) if(row_type(i) == 's'){ play_from(i); return; } }
static int g_pick_shown;
static void pick_cb(lv_event_t *e){
    (void)e;
    level *l = top();
    if(!l) return;
    int on = !g_pick_shown;
    cadence_pick(l->arg, on);
    g_pick_shown = on;
    ui_toast(on ? "Added to the Disc. It syncs on Wi-Fi." : "Removed from the Disc.");
    lv_obj_t *r = lv_event_get_target(e);
    lv_obj_t *t = lv_obj_get_child(r, 0);
    if(t) lv_label_set_text(t, on ? "Remove from Disc" : "Download to Disc");
}
static void bind_row(row_slot_t *s, int fresh){
    if(fresh){
        s->row = lv_button_create(g_list_obj);
        lv_obj_clear_flag(s->row, LV_OBJ_FLAG_SCROLLABLE);
        ui_on(s->row, item_cb, LV_EVENT_SHORT_CLICKED, s, "cadence.list.item", UI_CORE);
        ui_on(s->row, item_long_cb, LV_EVENT_LONG_PRESSED, s, "cadence.list.pick_song", UI_REACHABLE);
        for(int j = 0; j < 3; j++) s->label[j] = indic_label_create(s->row);
    }
    row_slot_reset(s);
    lv_obj_t *r = s->row, *t = s->label[0], *a = s->label[1], *c = s->label[2];
    lv_obj_set_size(r, ROW_W, LROW_H);
    lv_obj_set_style_radius(r, 12, 0);
    lv_obj_set_style_bg_color(r, TC(LIST_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(r, LV_OPA_70, LV_STATE_PRESSED);
    int i = s->index, ok = row_at(i);
    char ty = ok ? g_cur.type[i - g_win] : 0;
    const char *title = ok ? cst_title(&g_cur, i - g_win) : "", *sb = ok ? cst_sub(&g_cur, i - g_win) : "";
    char sub[CAD_TXT * 2 + 16], path[CAD_PATH_MAX];
    if(ty == 's' && cadence_synced_path(cst_key(&g_cur, i - g_win), path, sizeof path))
        snprintf(sub, sizeof sub, "%s%s%s", sb, sb[0] ? " \xC2\xB7 " : "", "On Disc");
    else snprintf(sub, sizeof sub, "%s", sb);
    int chev = ty && ty != 's', w = chev ? 214 : 232;
    lv_label_set_text(t, title); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(t, 18, sub[0] ? 6 : 15); lv_obj_set_size(t, w, 21);
    lv_obj_set_style_text_font(t, TF(USER_16), 0); lv_obj_set_style_text_color(t, TC(TEXT_PRIMARY), 0);
    lv_label_set_text(a, sub); lv_label_set_long_mode(a, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(a, 18, 28); lv_obj_set_size(a, w, 18);
    lv_obj_set_style_text_font(a, TF(USER_14), 0); lv_obj_set_style_text_color(a, TC(TEXT_SECONDARY), 0);
    if(!sub[0]) lv_obj_add_flag(a, LV_OBJ_FLAG_HIDDEN);
    indic_row_fit(r, t, sub[0] ? a : NULL);
    lv_label_set_text(c, chev ? LV_SYMBOL_RIGHT : "");
    lv_obj_align(c, LV_ALIGN_RIGHT_MID, -14, 0);
    lv_obj_set_style_text_color(c, TC(TEXT_SECONDARY), 0);
    if(!chev) lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
    theme_list_row(r);
}
static void list_build(void){
    row_pool_clear(&g_rows);
    cst_list_free(&g_cur); g_win = 0; g_total = 0; g_nhdr = 0;
    /* the list object stays for the screen's life (the row pool watches its scrolling); the header is made again */
    for(int c = (int)lv_obj_get_child_count(g_list_root) - 1; c >= 0; c--){
        lv_obj_t *o = lv_obj_get_child(g_list_root, c);
        if(o != g_list_obj) lv_obj_delete(o);
    }
    if(g_list_obj){ lv_obj_clean(g_list_obj); lv_obj_scroll_to_y(g_list_obj, 0, LV_ANIM_OFF); }
    level *l = top();
    if(!l) return;
    ui_header_cb(g_list_root, l->title, list_back_cb);
    if(!g_list_obj) g_list_obj = make_list(g_list_root);
    lv_obj_t *list = g_list_obj;
    cadence_status s; cadence_status_get(&s);
    g_list_lib = s.library_updated;
    int n;
    if(l->kind == CL_SEARCH) n = cst_query(CL_SEARCH, l->arg, &g_cur, SEARCH_MAX);
    else { n = cst_count((cst_kind)l->kind, l->arg); if(n > 0 && cst_query_page((cst_kind)l->kind, l->arg, 0, WIN, &g_cur) < 0) n = -1; }
    g_list_closed = n < 0;
    g_total = n > 0 ? n : 0;
    int songs_list = l->kind == CL_ALBUM_SONGS || l->kind == CL_ARTIST_SONGS || l->kind == CL_PLAYLIST_SONGS || l->kind == CL_LIKED;
    if(songs_list){
        if(g_total){ lv_obj_set_height(row(list, "Play all", NULL, play_all_cb, NULL, "cadence.list.playall", 0), LROW_H); g_nhdr++; }
        if(l->kind == CL_ALBUM_SONGS || l->kind == CL_ARTIST_SONGS){
            g_pick_shown = cadence_picked(l->arg);
            lv_obj_set_height(row(list, g_pick_shown ? "Remove from Disc" : "Download to Disc", NULL, pick_cb, NULL, "cadence.list.pick", 0), LROW_H);
            g_nhdr++;
        }
    }
    if(n <= 0){
        if(s.library_busy) ui_loader(list, 0, 0);       /* the library is on its way: the theme's loader (Material: the kit's shapes) */
        note(list, n < 0 ? "The library isn't ready yet." : s.library_busy ? "Updating the library." : "Nothing here yet.",
             TF(UI_16), TC(TEXT_SECONDARY));
    }
    restyle(g_list_root);
    lv_obj_update_layout(list);
    if(g_total && !row_pool_start(&g_rows, list, g_total, LROW_H, LGAP, g_nhdr * (LROW_H + LGAP), (lv_obj_get_content_width(list) - ROW_W) / 2,
                                  g_nhdr, g_nhdr, 1, bind_row))
        ui_toast("Out of memory");
    if(l->scroll){ lv_obj_scroll_to_y(list, l->scroll, LV_ANIM_OFF); row_pool_update(&g_rows); }
}
void cadence_ui_list_create(lv_obj_t *root){ g_list_root = root; }
void cadence_ui_list_enter(void){ if(g_depth < 1) push(CL_SONGS, "", "Songs"); list_build(); }

/* ================================================================ Link, Sync, Settings */
static int g_page, g_set_sig = -1;
static lv_obj_t *g_prog_lbl, *g_prog_bar;
static char g_server_typed[200];
static void set_build(void);
static void set_back_cb(lv_event_t *e){ if(lv_event_get_code(e) == LV_EVENT_CLICKED){ if(g_page == PG_LINK) cadence_link_cancel(); screen_back(); } }
static void open_set(int page){ g_page = page; g_set_sig = -1; if(screen_current() == SCR_CADSET) set_build(); else screen_show(SCR_CADSET); }
static void server_done(const char *text){
    if(!text) return;
    snprintf(g_server_typed, sizeof g_server_typed, "%s", text);
    g_set_sig = -1; set_build();
}
static void server_cb(lv_event_t *e){ (void)e; kbinput_open("Server address", g_server_typed, server_done); }
static void http_cb(lv_event_t *e){ (void)e; cadence_status s; cadence_status_get(&s); cadence_set_allow_http(!s.allow_http); g_set_sig = -1; set_build(); }
static void code_cb(lv_event_t *e){
    (void)e;
    if(!g_server_typed[0]){ ui_toast("Type the server address first."); return; }
    cadence_link_begin(g_server_typed);
    g_set_sig = -1; set_build();
}
static void cancel_cb(lv_event_t *e){ (void)e; cadence_link_cancel(); g_set_sig = -1; set_build(); }
static void sync_now_cb(lv_event_t *e){
    (void)e;
    cadence_status s; cadence_status_get(&s);
    if(!s.wifi){ ui_toast("Connect to Wi-Fi to sync."); return; }
    cadence_sync_now();
    ui_toast("Sync started.");
}
static void mode_cb(lv_event_t *e){
    int m = (int)(intptr_t)lv_event_get_user_data(e);
    cadence_status s; cadence_status_get(&s);
    cadence_set_sync_mode(m, s.sync_cap);
    g_set_sig = -1; set_build();
}
static void cap_cb(lv_event_t *e){
    (void)e;
    static const int64_t CAPS[] = { 0, 4000000000LL, 8000000000LL, 16000000000LL, 32000000000LL, 64000000000LL };
    cadence_status s; cadence_status_get(&s);
    int i = 0;
    while(i < 6 && CAPS[i] != s.sync_cap) i++;
    cadence_set_sync_mode(s.sync_mode, CAPS[(i + 1) % 6]);
    g_set_sig = -1; set_build();
}
static void adopt_cb(lv_event_t *e){ (void)e; cadence_sync_adopt(); ui_toast("This card is used for this account now."); }
static void report_cb(lv_event_t *e){ (void)e; cadence_status s; cadence_status_get(&s); cadence_set_report_local(!s.report_local); g_set_sig = -1; set_build(); }
static void other_send_cb(lv_event_t *e){ (void)e; cadence_plays_other(1); ui_toast("Sending them to this account."); g_set_sig = -1; set_build(); }
static void other_drop_cb(lv_event_t *e){ (void)e; cadence_plays_other(0); ui_toast("Deleted."); g_set_sig = -1; set_build(); }
static uint32_t g_unlink_armed;
static void unlink_cb(lv_event_t *e){
    if(!g_unlink_armed || lv_tick_get() - g_unlink_armed > 4000){
        g_unlink_armed = lv_tick_get();
        lv_obj_t *t = lv_obj_get_child(lv_event_get_target(e), 0);
        if(t) lv_label_set_text(t, "Tap again to unlink");
        return;
    }
    g_unlink_armed = 0;
    cadence_unlink();
    ui_toast("Unlinked. Synced songs stay on the card.");
    screen_back();
}
static int set_sig(void){
    cadence_status s; cadence_status_get(&s);
    int sig = g_page * 1000003 + s.linked * 7 + s.link_phase * 31 + s.sync_state * 131 + s.sync_mode * 521 + s.allow_http * 2111
            + s.report_local * 4099 + s.plays_other * 3 + s.sync_other_account * 9001 + s.wifi * 12007 + s.online * 24001
            + (int)(s.sync_cap / 1000000000LL) * 48017 + s.sync_have * 17;
    for(const char *c = s.link_error; *c; c++) sig = sig * 31 + *c;
    for(const char *c = s.user_code; *c; c++) sig = sig * 31 + *c;
    for(const char *c = s.sync_note; *c; c++) sig = sig * 31 + *c;
    if(s.sync_state == CAD_SYNC_RUNNING) sig -= s.sync_done * 0;   /* progress is painted in place */
    return sig;
}
static void progress_paint(void){
    if(!g_prog_lbl || !g_prog_bar) return;
    cadence_status s; cadence_status_get(&s);
    char t[96], a[24], b[24];
    fmt_bytes(s.sync_bytes_done, a, sizeof a); fmt_bytes(s.sync_bytes_total, b, sizeof b);
    snprintf(t, sizeof t, "%d of %d \xC2\xB7 %s of %s", s.sync_done, s.sync_total, a, b);
    lv_label_set_text(g_prog_lbl, t);
    int pct = s.sync_bytes_total > 0 ? (int)(s.sync_bytes_done * 100 / s.sync_bytes_total) : 0;
    lv_bar_set_value(g_prog_bar, pct > 100 ? 100 : pct, LV_ANIM_OFF);
}
static void build_link(lv_obj_t *list, const cadence_status *s){
    if(s->linked){
        note(list, "This Disc is linked.", TF(UI_18), TC(TEXT_PRIMARY));
        return;
    }
    if(s->link_phase == CAD_LINK_CODE && s->user_code[0]){
        /* everything on one screen, no scrolling, inside the round glass: the last control ends about 120 px below
         * the centre, where the circle is still 270 px wide */
        lv_obj_set_style_pad_row(list, 6, 0);
        lv_obj_set_style_pad_bottom(list, 0, 0);
        lv_obj_remove_flag(list, LV_OBJ_FLAG_SCROLLABLE);
        note(list, "In Cadence, open Settings, Linked devices, and type", TF(UI_14), TC(TEXT_SECONDARY));
        lv_obj_t *code = note(list, s->user_code, TF(UI_24), TC(TEXT_PRIMARY));
        lv_obj_set_style_text_letter_space(code, 2, 0);
        if(s->verify_url[0]){
            lv_obj_t *qr = lv_qrcode_create(list);
            lv_qrcode_set_size(qr, 100);
            lv_qrcode_set_dark_color(qr, TC(FIXED_QR_DARK));
            lv_qrcode_set_light_color(qr, TC(FIXED_QR_LIGHT));
            lv_qrcode_update(qr, s->verify_url, (uint32_t)strlen(s->verify_url));
            lv_obj_set_style_border_width(qr, 4, 0);
            lv_obj_set_style_border_color(qr, TC(FIXED_QR_LIGHT), 0);
        }
        lv_obj_t *b = button(list, "Cancel", cancel_cb, "cadence.link.cancel");
        lv_obj_set_size(b, 150, 40);
        return;
    }
    if(s->link_phase == CAD_LINK_CHECKING){
        ui_loader(list, 0, 0);                          /* the theme's loader, if it has one */
        note(list, "Checking the server...", TF(UI_18), TC(TEXT_PRIMARY));
        return;
    }
    row(list, "Server", g_server_typed[0] ? g_server_typed : "Tap to type it", server_cb, NULL, "cadence.link.server", 1);
    switch_row(list, "Allow unencrypted", "LAN servers only", s->allow_http, http_cb, "cadence.link.http");
    if(s->link_phase == CAD_LINK_FAILED && s->link_error[0]) note(list, s->link_error, TF(UI_14), TC(STATUS_DANGER));
    if(!s->wifi) note(list, "Connect to Wi-Fi first.", TF(UI_14), TC(TEXT_MUTED));
    button(list, "Get a code", code_cb, "cadence.link.code");
}
static void build_sync(lv_obj_t *list, const cadence_status *s){
    char t[160];
    if(s->sync_other_account){
        note(list, "This card has music from another Cadence account.", TF(UI_16), TC(TEXT_PRIMARY));
        row(list, "Use this card", "Its Cadence songs may be replaced", adopt_cb, NULL, "cadence.sync.adopt", 0);
    }
    if(s->sync_have) snprintf(t, sizeof t, "%d song%s on the card", s->sync_have, s->sync_have == 1 ? "" : "s");
    else snprintf(t, sizeof t, "Nothing synced yet");
    note(list, t, TF(UI_18), TC(TEXT_PRIMARY));
    if(s->sync_note[0]) note(list, s->sync_note, TF(UI_14), TC(TEXT_SECONDARY));
    g_prog_lbl = g_prog_bar = NULL;
    if(s->sync_state == CAD_SYNC_RUNNING && s->sync_total){
        g_prog_bar = lv_bar_create(list);
        lv_obj_set_size(g_prog_bar, 220, 8);
        lv_bar_set_range(g_prog_bar, 0, 100);
        lv_obj_set_style_bg_color(g_prog_bar, ui_current_accent(), LV_PART_INDICATOR);
        g_prog_lbl = note(list, "", TF(UI_14), TC(TEXT_SECONDARY));
        progress_paint();
    }
    button(list, "Sync now", sync_now_cb, "cadence.sync.now");
    section(list, "What goes on the card");
    choice_row(list, "Liked and kept", "Liked songs, kept playlists, picks", s->sync_mode == CAD_MODE_LIKED, mode_cb, (void *)(intptr_t)CAD_MODE_LIKED, "cadence.sync.liked");
    choice_row(list, "Whole library", "Best first, as much as fits", s->sync_mode == CAD_MODE_EVERYTHING, mode_cb, (void *)(intptr_t)CAD_MODE_EVERYTHING, "cadence.sync.all");
    choice_row(list, "Picked by hand", "Download to device in Cadence", s->sync_mode == CAD_MODE_PICKED, mode_cb, (void *)(intptr_t)CAD_MODE_PICKED, "cadence.sync.picks");
    choice_row(list, "Off", "Nothing added or removed", s->sync_mode == CAD_MODE_OFF, mode_cb, (void *)(intptr_t)CAD_MODE_OFF, "cadence.sync.off");
    char cap[32];
    if(s->sync_cap > 0) fmt_bytes(s->sync_cap, cap, sizeof cap); else snprintf(cap, sizeof cap, "No limit");
    row(list, "Size limit", cap, cap_cb, NULL, "cadence.sync.cap", 0);
    char fold[110]; snprintf(fold, sizeof fold, "%s/ on the card", s->sync_folder[0] ? s->sync_folder : "Cadence");
    row(list, "Folder", fold, NULL, NULL, "cadence.sync.folder", 0);
    note(list, "Syncs on Wi-Fi only.", TF(UI_14), TC(TEXT_MUTED));
}
static void build_settings(lv_obj_t *list, const cadence_status *s){
    char t[200];
    section(list, "Account");
    snprintf(t, sizeof t, "%s", s->server);
    row(list, s->account_name[0] ? s->account_name : "Cadence", t, NULL, NULL, "cadence.set.account", 0);
    row(list, "Disc name", s->device_name, NULL, NULL, "cadence.set.name", 0);
    section(list, "Set in Cadence");
    row(list, "Show on Discord", !s->discord_linked ? "Discord isn't linked in Cadence" : s->discord_show ? "On" : "Off", NULL, NULL, "cadence.set.discord", 0);
    snprintf(t, sizeof t, s->remote_on ? "On, volume up to %d" : "Off", s->remote_volume_max);
    row(list, "Remote control", t, NULL, NULL, "cadence.set.remote", 0);
    section(list, "History");
    switch_row(list, "Report my own files", "Plays of songs not from Cadence", s->report_local, report_cb, "cadence.set.local");
    if(s->plays_queued){ snprintf(t, sizeof t, "%d play%s waiting to be sent", s->plays_queued, s->plays_queued == 1 ? "" : "s"); note(list, t, TF(UI_14), TC(TEXT_MUTED)); }
    if(s->plays_other){
        snprintf(t, sizeof t, "%d play%s from another account", s->plays_other, s->plays_other == 1 ? "" : "s");
        note(list, t, TF(UI_14), TC(TEXT_SECONDARY));
        row(list, "Send them to this account", NULL, other_send_cb, NULL, "cadence.set.other_send", 0);
        row(list, "Delete them", NULL, other_drop_cb, NULL, "cadence.set.other_drop", 0);
    }
    section(list, "This Disc");
    lv_obj_t *u = row(list, "Unlink", "Synced songs stay on the card", unlink_cb, NULL, "cadence.set.unlink", 0);
    lv_obj_set_style_text_color(lv_obj_get_child(u, 0), TC(STATUS_DANGER), 0);
}
static void set_build(void){
    lv_obj_clean(g_set_root);
    g_prog_lbl = g_prog_bar = NULL;
    static const char *const T[] = { "Link", "Sync", "Settings" };
    ui_header_cb(g_set_root, T[g_page], set_back_cb);
    lv_obj_t *list = make_list(g_set_root);
    cadence_status s; cadence_status_get(&s);
    if(!g_server_typed[0] && s.server[0]) snprintf(g_server_typed, sizeof g_server_typed, "%s", s.server);
    if(g_page == PG_LINK) build_link(list, &s);
    else if(g_page == PG_SYNC) build_sync(list, &s);
    else build_settings(list, &s);
    restyle(g_set_root);
}
void cadence_ui_set_create(lv_obj_t *root){ g_set_root = root; }
void cadence_ui_set_enter(void){ g_set_sig = set_sig(); set_build(); }

/* ================================================================ refresh: rebuild a page only when what it shows changed */
static void tick_cb(lv_timer_t *t){
    (void)t;
    int cur = screen_current();
    if(cur == SCR_CADENCE){ int s = hub_sig(); if(s != g_hub_sig){ g_hub_sig = s; hub_build(); } }
    else if(cur == SCR_CADSET){
        cadence_status s; cadence_status_get(&s);
        if(g_page == PG_LINK && s.linked && s.link_phase == CAD_LINK_DONE){ ui_toast("Linked to Cadence."); cadence_link_cancel(); screen_back(); return; }
        int sg = set_sig(); if(sg != g_set_sig){ g_set_sig = sg; set_build(); } else progress_paint();
    } else if(cur == SCR_CADLIST){
        cadence_status s; cadence_status_get(&s);
        if(g_depth > 0 && g_total == 0 && (s.library_updated != g_list_lib || (g_list_closed && cst_is_open()))) list_build();   /* the first library pages arrived */
    }
}
void cadence_ui_open_page(const char *name){
    if(!strcmp(name, "sync")) open_set(PG_SYNC);
    else if(!strcmp(name, "settings")) open_set(PG_SETTINGS);
    else if(!strcmp(name, "link")) open_set(PG_LINK);
    else if(!strcmp(name, "songs")) open_list(CL_SONGS, "", "Songs");
    else if(!strcmp(name, "albums")) open_list(CL_ALBUMS, "", "Albums");
    else if(!strcmp(name, "liked")) open_list(CL_LIKED, "", "Liked songs");
    else if(!strcmp(name, "playlists")) open_list(CL_PLAYLISTS, "", "Playlists");
}
void cadence_ui_init(void){ if(!g_timer) g_timer = lv_timer_create(tick_cb, 500, NULL); }
