/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Material 3 "tonal spot" dynamic colour scheme from one seed colour.
 * Algorithms ported from material-color-utilities 0.3.0 (Apache-2.0, Copyright Google LLC):
 * CAM16/HCT, HctSolver, TonalPalette and SchemeTonalSpot with MaterialDynamicColors at contrast 0.
 * Pure 0xRRGGBB values in and out: no LVGL, no allocation. Output equals the JS library's
 * new SchemeTonalSpot(Hct.fromInt(seed), dark, 0) roles (checked by tests/m3_color_test.c). */
#ifndef M3_COLOR_H
#define M3_COLOR_H

#include <stdint.h>

typedef struct {
    uint32_t surface, scc /*surfaceContainerLowest*/, scl, sc, sch, schh, on_surface, on_sv,
             primary, on_primary, pc, on_pc, secondary, on_secondary, secc, on_secc,
             tertiary, on_tertiary, tc, on_tc, error, on_error, ec, on_ec,
             outline, outline_v, inverse_surface, inverse_on_surface, inverse_primary, surface_variant;
} m3_scheme_t;

/* Fill every role for seed_rgb (0xRRGGBB, top byte ignored); dark != 0 for the dark scheme. Contrast level 0. */
void m3_scheme_tonal_spot(uint32_t seed_rgb, int dark, m3_scheme_t *out);

/* One tone (0..100) of a tonal-spot palette for seed_rgb, for extra roles. palette: 0 primary, 1 secondary,
 * 2 tertiary, 3 neutral, 4 neutral variant (anything else: error palette). Returns 0xRRGGBB. */
uint32_t m3_tone(uint32_t seed_rgb, int palette, int tone);

#endif
