/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#ifndef DISKOS_M3_LOADER_H
#define DISKOS_M3_LOADER_H
#include "lvgl/lvgl.h"
/* The kit's shape loader (m3_loader.c): a 48 px (small: 20 px) object; fg = the shape's colour, bg = the circle behind
 * it when contained. NULL if it could not be made. Screens use ui_loader() (screens.h), which asks the theme. */
lv_obj_t *m3_loader_create(lv_obj_t *parent, int small, int contained, lv_color_t fg, lv_color_t bg);
#endif
