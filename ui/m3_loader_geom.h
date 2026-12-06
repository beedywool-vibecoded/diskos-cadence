/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* The shape loader's geometry, without LVGL (m3_loader.c and ui/tests/m3_loader_test.c): the kit's SVG paths flattened
 * to polygons and moved so each one's area centroid is the 100-unit box's centre, the image side that holds every
 * shape at any angle, and the offset that centres a child on its parent's whole box. */
#ifndef DISKOS_M3_LOADER_GEOM_H
#define DISKOS_M3_LOADER_GEOM_H
#include <math.h>
#include <stdlib.h>

#define FLAT 8                                   /* line segments per cubic */
typedef struct { float *xy; int n; } poly_t;

/* the area centroid of a closed polygon (x, y pairs) */
static inline void m3g_centroid(const float *xy, int n, float *cx, float *cy){
    double a = 0, sx = 0, sy = 0;
    for(int i = 0, j = n - 1; i < n; j = i++){
        double c = (double)xy[j * 2] * xy[i * 2 + 1] - (double)xy[i * 2] * xy[j * 2 + 1];
        a += c; sx += (xy[j * 2] + xy[i * 2]) * c; sy += (xy[j * 2 + 1] + xy[i * 2 + 1]) * c;
    }
    if(a == 0){ *cx = 50; *cy = 50; return; }
    *cx = (float)(sx / (3 * a)); *cy = (float)(sy / (3 * a));
}
/* the A8 image side for a shape drawn `glyph` px wide whose farthest point is `reach` units (of 100) from its centre:
 * + 1 px of antialiasing each side, even like the boxes so the centre falls on a pixel edge */
static inline int m3g_side(float reach, int glyph){
    int side = (int)ceilf(2.f * reach * glyph / 100.f) + 2;
    return side + (side & 1);
}
/* the x (or y) that centres a child of size `child` on a parent of size `outer` whose content box starts at pad +
 * border (LVGL places children from there; LV_ALIGN_CENTER centres in the content box, which padding moves) */
static inline int m3g_center_offset(int outer, int child, int pad, int border){ return (outer - child) / 2 - pad - border; }

/* an SVG path (absolute M, C and Z) to a polygon, its area centroid moved to (50, 50); *reach grows to the farthest
 * point from there. 0 if it failed. */
static inline const char *num(const char *p, float *out){
    while(*p == ' ' || *p == ',') p++;
    char *end; *out = strtof(p, &end);
    return end;
}
static inline int flatten(const char *d, poly_t *pl, float *reach){
    int cap = 16, n = 0;
    float *xy = malloc(sizeof(float) * 2 * cap), cx = 0, cy = 0;
    if(!xy) return 0;
    for(const char *p = d; *p; ){
        char c = *p;
        if(c == ' ' || c == ','){ p++; continue; }
        if(c == 'Z'){ p++; continue; }
        if(c == 'M'){ p = num(p + 1, &cx); p = num(p, &cy); xy[n * 2] = cx; xy[n * 2 + 1] = cy; n++; continue; }
        if(c == 'C' || c == '-' || c == '.' || (c >= '0' && c <= '9')){
            if(c == 'C') p++;
            float x1, y1, x2, y2, x, y;
            p = num(p, &x1); p = num(p, &y1); p = num(p, &x2); p = num(p, &y2); p = num(p, &x); p = num(p, &y);
            if(n + FLAT >= cap){
                cap = (n + FLAT) * 2;
                float *g = realloc(xy, sizeof(float) * 2 * cap);
                if(!g){ free(xy); return 0; }
                xy = g;
            }
            for(int k = 1; k <= FLAT; k++){
                float t = (float)k / FLAT, u = 1 - t;
                float b0 = u * u * u, b1 = 3 * u * u * t, b2 = 3 * u * t * t, b3 = t * t * t;
                xy[n * 2] = b0 * cx + b1 * x1 + b2 * x2 + b3 * x;
                xy[n * 2 + 1] = b0 * cy + b1 * y1 + b2 * y2 + b3 * y;
                n++;
            }
            cx = x; cy = y;
            continue;
        }
        p++;                                     /* anything else: skip */
    }
    pl->xy = xy; pl->n = n;
    if(n < 3) return 0;
    m3g_centroid(xy, n, &cx, &cy);
    for(int i = 0; i < n; i++){
        xy[i * 2] += 50 - cx; xy[i * 2 + 1] += 50 - cy;
        float dx = xy[i * 2] - 50, dy = xy[i * 2 + 1] - 50, r = sqrtf(dx * dx + dy * dy);
        if(r > *reach) *reach = r;
    }
    return 1;
}
#endif
