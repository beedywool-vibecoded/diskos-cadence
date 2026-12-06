/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#ifndef DISKOS_M3_LOADER_H
#define DISKOS_M3_LOADER_H
#include "lvgl/lvgl.h"
/* The kit's shape loader (m3_loader.c): a 48 px (small: 20 px) object; fg = the shape's colour, bg = the circle behind
 * it when contained. NULL if it could not be made. Screens use ui_loader() (screens.h), which asks the theme. */
lv_obj_t *m3_loader_create(lv_obj_t *parent, int small, int contained, lv_color_t fg, lv_color_t bg);
/* Centre o on its parent's whole box (not on the content box its padding leaves, as LV_ALIGN_CENTER does). */
void m3_loader_center(lv_obj_t *o);
/* the image side that holds every shape at any angle, for a glyph that wide */
int  m3_loader_side(int glyph);
#endif
