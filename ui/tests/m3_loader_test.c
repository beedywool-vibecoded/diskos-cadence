/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* The shape loader's geometry (m3_loader_geom.h): every kit shape turns about its own area centroid, the image holds
 * every shape at any angle, and a loader is centred on its key's whole box whatever the key's padding. */
#include "m3_loader_shapes.inc"
#include "m3_loader_geom.h"
#include <stdio.h>

static int fails;
#define CHECK(c, ...) do{ if(!(c)){ fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } }while(0)

int main(void){
    int nshapes = (int)(sizeof LOADER_PATHS / sizeof LOADER_PATHS[0]);
    float reach = 50.f;
    for(int i = 0; i < nshapes; i++){
        poly_t pl;
        CHECK(flatten(LOADER_PATHS[i], &pl, &reach), "shape %d does not parse", i);
        float cx, cy;
        m3g_centroid(pl.xy, pl.n, &cx, &cy);
        CHECK(fabsf(cx - 50) < 0.01f && fabsf(cy - 50) < 0.01f, "shape %d centroid (%.3f, %.3f), not (50, 50)", i, cx, cy);
        /* any angle stays inside the image: every point's distance is within reach */
        for(int k = 0; k < pl.n; k++){
            float dx = pl.xy[k * 2] - 50, dy = pl.xy[k * 2 + 1] - 50;
            CHECK(sqrtf(dx * dx + dy * dy) <= reach + 1e-3f, "shape %d point %d beyond reach", i, k);
        }
        free(pl.xy);
    }
    /* the oval's tips (57.8 units) set the reach; the old 40 px image (glyph + 2) clipped them by 2 px when turned */
    CHECK(reach > 57.f && reach < 58.5f, "reach %.2f", reach);
    for(int glyph = 18; glyph <= 38; glyph += 20){
        int side = m3g_side(reach, glyph);
        CHECK(side % 2 == 0, "side %d odd", side);
        CHECK(side / 2.f >= reach * glyph / 100.f + 1, "glyph %d: side %d too small for reach %.1f", glyph, side, reach);
    }
    CHECK(m3g_side(reach, 38) <= 48, "the large image (%d) must fit the 48 px box", m3g_side(reach, 38));
    /* the Now Playing play key: a 76 px label padded 17 px at the top (its icon's centring) and 2 px at the left; the
     * 48 px loader must sit at 14 px from the key's top and left (centre on centre), i.e. -3 / +12 in the content box */
    CHECK(m3g_center_offset(76, 48, 17, 0) == -3, "y %d", m3g_center_offset(76, 48, 17, 0));
    CHECK(m3g_center_offset(76, 48, 2, 0) == 12, "x %d", m3g_center_offset(76, 48, 2, 0));
    CHECK(m3g_center_offset(48, 20, 0, 0) == 14, "Home %d", m3g_center_offset(48, 20, 0, 0));
    CHECK(m3g_center_offset(360, 20, 0, 0) == 170, "Cover only %d", m3g_center_offset(360, 20, 0, 0));
    CHECK(m3g_center_offset(60, 20, 4, 2) == 14, "border %d", m3g_center_offset(60, 20, 4, 2));
    if(fails){ printf("%d failed\n", fails); return 1; }
    printf("m3_loader geometry: all passed (%d shapes, reach %.1f, sides %d / %d)\n", nshapes, reach, m3g_side(reach, 18), m3g_side(reach, 38));
    return 0;
}
