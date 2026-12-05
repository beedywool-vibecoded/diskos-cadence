/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Material 3 tonal spot scheme. Algorithms ported from material-color-utilities 0.3.0 (Apache-2.0,
 * Copyright Google LLC): utils/color_utils, hct/cam16 (hue only), hct/viewing_conditions (default, precomputed),
 * hct/hct_solver, palettes/tonal_palette, scheme/scheme_tonal_spot and dynamiccolor/material_dynamic_colors.
 * Works on 0xRRGGBB integers only (no LVGL, no malloc). Double math mirrors the JS code step for step so the
 * rounded results match it. */
#include "m3_color.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define PI_D 3.141592653589793

/* ViewingConditions.DEFAULT, printed from the JS library (round-trip precision). */
#define VC_N      0.18418651851244416
#define VC_AW     29.980997194447333
#define VC_NBB    1.0169191804458755
#define VC_C      0.69
#define VC_NC     1.0
#define VC_FL     0.38848145378003529
#define VC_Z      1.9091695684836520
static const double VC_RGBD[3] = {1.0211777027575200, 0.98630772942801237, 0.93396050828022992};

static const double SCALED_DISCOUNT_FROM_LINRGB[9] = {
    0.001200833568784504, 0.002389694492170889, 0.0002795742885861124,
    0.0005891086651375999, 0.0029785502573438758, 0.0003270666104008398,
    0.00010146692491640572, 0.0005364214359186694, 0.0032979401770712076,
};
static const double LINRGB_FROM_SCALED_DISCOUNT[9] = {
    1373.2198709594231, -1100.4251190754821, -7.278681089101213,
    -271.815969077903, 559.6580465940733, -32.46047482791194,
    1.9622899599665666, -57.173814538844006, 308.7233197812385,
};
static const double Y_FROM_LINRGB[3] = {0.2126, 0.7152, 0.0722};

/* HctSolver.CRITICAL_PLANES */
static const double CRITICAL_PLANES[255] = {
    0.015176349177441876, 0.045529047532325624, 0.07588174588720938, 0.10623444424209313, 0.13658714259697685,
    0.16693984095186062, 0.19729253930674434, 0.2276452376616281, 0.2579979360165119, 0.28835063437139563,
    0.3188300904430532, 0.350925934958123, 0.3848314933096426, 0.42057480301049466, 0.458183274052838,
    0.4976837250274023, 0.5391024159806381, 0.5824650784040898, 0.6277969426914107, 0.6751227633498623,
    0.7244668422128921, 0.775853049866786, 0.829304845476233, 0.8848452951698498, 0.942497089126609,
    1.0022825574869039, 1.0642236851973577, 1.1283421258858297, 1.1946592148522128, 1.2631959812511864,
    1.3339731595349034, 1.407011200216447, 1.4823302800086415, 1.5599503113873272, 1.6398909516233677,
    1.7221716113234105, 1.8068114625156377, 1.8938294463134073, 1.9832442801866852, 2.075074464868551,
    2.1693382909216234, 2.2660538449872063, 2.36523901573795, 2.4669114995532007, 2.5710888059345764,
    2.6777882626779785, 2.7870270208169257, 2.898822059350997, 3.0131901897720907, 3.1301480604002863,
    3.2497121605402226, 3.3718988244681087, 3.4967242352587946, 3.624204428461639, 3.754355295633311,
    3.887192587735158, 4.022731918402185, 4.160988767090289, 4.301978482107941, 4.445716283538092, 4.592217266055746,
    4.741496401646282, 4.893568542229298, 5.048448422192488, 5.20615066083972, 5.3666897647573375, 5.5300801301023865,
    5.696336044816294, 5.865471690767354, 6.037501145825082, 6.212438385869475, 6.390297286737924, 6.571091626112461,
    6.7548350853498045, 6.941541251256611, 7.131223617812143, 7.323895587840543, 7.5195704746346665,
    7.7182615035334345, 7.919981813454504, 8.124744458384042, 8.332562408825165, 8.543448553206703, 8.757415699253682,
    8.974476575321063, 9.194643831691977, 9.417930041841839, 9.644347703669503, 9.873909240696694, 10.106627003236781,
    10.342513269534024, 10.58158024687427, 10.8238400726681, 11.069304815507364, 11.317986476196008,
    11.569896988756009, 11.825048221409341, 12.083451977536606, 12.345119996613247, 12.610063955123938,
    12.878295467455942, 13.149826086772048, 13.42466730586372, 13.702830557985108, 13.984327217668513,
    14.269168601521828, 14.55736596900856, 14.848930523210871, 15.143873411576273, 15.44220572664832,
    15.743938506781891, 16.04908273684337, 16.35764934889634, 16.66964922287304, 16.985093187232053,
    17.30399201960269, 17.62635644741625, 17.95219714852476, 18.281524751807332, 18.614349837764564,
    18.95068293910138, 19.290534541298456, 19.633915083172692, 19.98083495742689, 20.331304511189067,
    20.685334046541502, 21.042933821039977, 21.404114048223256, 21.76888489811322, 22.137256497705877,
    22.50923893145328, 22.884842241736916, 23.264076429332462, 23.6469514538663, 24.033477234264016,
    24.42366364919083, 24.817520537484558, 25.21505769858089, 25.61628489293138, 26.021211842414342,
    26.429848230738664, 26.842203703840827, 27.258287870275353, 27.678110301598522, 28.10168053274597,
    28.529008062403893, 28.96010235337422, 29.39497283293396, 29.83362889318845, 30.276079891419332,
    30.722335150426627, 31.172403958865512, 31.62629557157785, 32.08401920991837, 32.54558406207592,
    33.010999283389665, 33.4802739966603, 33.953417292456834, 34.430438229418264, 34.911345834551085,
    35.39614910352207, 35.88485700094671, 36.37747846067349, 36.87402238606382, 37.37449765026789, 37.87891309649659,
    38.38727753828926, 38.89959975977785, 39.41588851594697, 39.93615253289054, 40.460400508064545, 40.98864111053629,
    41.520882981230194, 42.05713473317016, 42.597404951718396, 43.141702194811224, 43.6900349931913,
    44.24241185063697, 44.798841244188324, 45.35933162437017, 45.92389141541209, 46.49252901546552,
    47.065252796817916, 47.64207110610409, 48.22299226451468, 48.808024568002054, 49.3971762874833, 49.9904556690408,
    50.587870934119984, 51.189430279724725, 51.79514187861014, 52.40501387947288, 53.0190544071392,
    53.637271562750364, 54.259673423945976, 54.88626804504493, 55.517063457223934, 56.15206766869424,
    56.79128866487574, 57.43473440856916, 58.08241284012621, 58.734331877617365, 59.39049941699807, 60.05092333227251,
    60.715611475655585, 61.38457167773311, 62.057811747619894, 62.7353394731159, 63.417162620860914,
    64.10328893648692, 64.79372614476921, 65.48848194977529, 66.18756403501224, 66.89098006357258, 67.59873767827808,
    68.31084450182222, 69.02730813691093, 69.74813616640164, 70.47333615344107, 71.20291564160104, 71.93688215501312,
    72.67524319850172, 73.41800625771542, 74.16517879925733, 74.9167682708136, 75.67278210128072, 76.43322770089146,
    77.1981124613393, 77.96744375590167, 78.74122893956174, 79.51947534912904, 80.30219030335869, 81.08938110306934,
    81.88105503125999, 82.67721935322541, 83.4778813166706, 84.28304815182372, 85.09272707154808, 85.90692527145302,
    86.72564993000343, 87.54890820862819, 88.3767072518277, 89.2090541872801, 90.04595612594655, 90.88742016217518,
    91.73345337380438, 92.58406282226491, 93.43925555268066, 94.29903859396902, 95.16341895893969, 96.03240364439274,
    96.9059996312159, 97.78421388448044, 98.6670533535366, 99.55452497210776,
};

/* ---- utils/color_utils, utils/math_utils ---- */

static double js_round(double x)   /* Math.round: halves go up */
{
    double r = floor(x);
    return (x - r >= 0.5) ? r + 1.0 : r;
}

static double linearized(int c)
{
    double n = c / 255.0;
    return n <= 0.040449936 ? n / 12.92 * 100.0 : pow((n + 0.055) / 1.055, 2.4) * 100.0;
}

static double true_delinearized(double c)
{
    double n = c / 100.0;
    return (n <= 0.0031308 ? n * 12.92 : 1.055 * pow(n, 1.0 / 2.4) - 0.055) * 255.0;
}

static uint32_t delinearized(double c)
{
    double r = js_round(true_delinearized(c));
    return r < 0 ? 0u : r > 255 ? 255u : (uint32_t)r;
}

static uint32_t rgb_from_linrgb(const double l[3])
{
    return delinearized(l[0]) << 16 | delinearized(l[1]) << 8 | delinearized(l[2]);
}

static double y_from_lstar(double lstar)
{
    const double e = 216.0 / 24389.0, kappa = 24389.0 / 27.0;
    double ft = (lstar + 16.0) / 116.0, ft3 = ft * ft * ft;
    return 100.0 * (ft3 > e ? ft3 : (116 * ft - 16) / kappa);
}

static double signum(double x) { return x < 0 ? -1.0 : x == 0 ? 0.0 : 1.0; }

static double sanitize_deg(double d)
{
    d = fmod(d, 360.0);
    return d < 0 ? d + 360.0 : d;
}

static void mat_mul(const double v[3], const double m[9], double o[3])
{
    o[0] = v[0] * m[0] + v[1] * m[1] + v[2] * m[2];
    o[1] = v[0] * m[3] + v[1] * m[4] + v[2] * m[5];
    o[2] = v[0] * m[6] + v[1] * m[7] + v[2] * m[8];
}

/* ---- hct/cam16: Cam16.fromInt(argb).hue ---- */

static double cam16_hue(uint32_t rgb)
{
    double r = linearized((int)(rgb >> 16 & 255)), g = linearized((int)(rgb >> 8 & 255)), b = linearized((int)(rgb & 255));
    double x = 0.41233895 * r + 0.35762064 * g + 0.18051042 * b;
    double y = 0.2126 * r + 0.7152 * g + 0.0722 * b;
    double z = 0.01932141 * r + 0.11916382 * g + 0.95034478 * b;
    double c[3] = {
        0.401288 * x + 0.650173 * y - 0.051461 * z,
        -0.250268 * x + 1.204414 * y + 0.045854 * z,
        -0.002079 * x + 0.048952 * y + 0.953127 * z,
    }, ad[3];
    for (int i = 0; i < 3; i++) {
        double d = VC_RGBD[i] * c[i];
        double af = pow((VC_FL * fabs(d)) / 100.0, 0.42);
        ad[i] = (signum(d) * 400.0 * af) / (af + 27.13);
    }
    double a = (11.0 * ad[0] + -12.0 * ad[1] + ad[2]) / 11.0;
    double bb = (ad[0] + ad[1] - 2.0 * ad[2]) / 9.0;
    double deg = (atan2(bb, a) * 180.0) / PI_D;
    return deg < 0 ? deg + 360.0 : deg >= 360 ? deg - 360.0 : deg;
}

/* ---- hct/hct_solver ---- */

static double sanitize_rad(double a) { return fmod(a + PI_D * 8, PI_D * 2); }

static double chromatic_adaptation(double c)
{
    double af = pow(fabs(c), 0.42);
    return signum(c) * 400.0 * af / (af + 27.13);
}

static double hue_of(const double lin[3])
{
    double sd[3];
    mat_mul(lin, SCALED_DISCOUNT_FROM_LINRGB, sd);
    double rA = chromatic_adaptation(sd[0]), gA = chromatic_adaptation(sd[1]), bA = chromatic_adaptation(sd[2]);
    return atan2((rA + gA - 2.0 * bA) / 9.0, (11.0 * rA + -12.0 * gA + bA) / 11.0);
}

static int cyclic(double a, double b, double c) { return sanitize_rad(b - a) < sanitize_rad(c - a); }

static int bounded(double x) { return 0.0 <= x && x <= 100.0; }

/* nthVertex: 0 when out of range (JS returns [-1,-1,-1]) */
static int nth_vertex(double y, int n, double o[3])
{
    double ca = n % 4 <= 1 ? 0.0 : 100.0, cb = n % 2 == 0 ? 0.0 : 100.0;
    if (n < 4) {
        o[1] = ca; o[2] = cb;
        o[0] = (y - ca * Y_FROM_LINRGB[1] - cb * Y_FROM_LINRGB[2]) / Y_FROM_LINRGB[0];
        return bounded(o[0]);
    } else if (n < 8) {
        o[2] = ca; o[0] = cb;
        o[1] = (y - cb * Y_FROM_LINRGB[0] - ca * Y_FROM_LINRGB[2]) / Y_FROM_LINRGB[1];
        return bounded(o[1]);
    }
    o[0] = ca; o[1] = cb;
    o[2] = (y - ca * Y_FROM_LINRGB[0] - cb * Y_FROM_LINRGB[1]) / Y_FROM_LINRGB[2];
    return bounded(o[2]);
}

static uint32_t bisect_to_limit(double y, double target)
{
    double left[3] = {-1, -1, -1}, right[3] = {-1, -1, -1}, mid[3], lh = 0, rh = 0;
    int init = 0, uncut = 1;
    for (int n = 0; n < 12; n++) {   /* bisectToSegment */
        if (!nth_vertex(y, n, mid)) continue;
        double mh = hue_of(mid);
        if (!init) {
            memcpy(left, mid, sizeof mid); memcpy(right, mid, sizeof mid);
            lh = rh = mh; init = 1;
            continue;
        }
        if (uncut || cyclic(lh, mh, rh)) {
            uncut = 0;
            if (cyclic(lh, target, mh)) { memcpy(right, mid, sizeof mid); rh = mh; }
            else { memcpy(left, mid, sizeof mid); lh = mh; }
        }
    }
    lh = hue_of(left);
    for (int ax = 0; ax < 3; ax++) {
        if (left[ax] == right[ax]) continue;
        int lp, rp;
        if (left[ax] < right[ax]) {
            lp = (int)floor(true_delinearized(left[ax]) - 0.5);
            rp = (int)ceil(true_delinearized(right[ax]) - 0.5);
        } else {
            lp = (int)ceil(true_delinearized(left[ax]) - 0.5);
            rp = (int)floor(true_delinearized(right[ax]) - 0.5);
        }
        for (int i = 0; i < 8 && abs(rp - lp) > 1; i++) {
            int mp = (int)floor((lp + rp) / 2.0);
            double t = (CRITICAL_PLANES[mp] - left[ax]) / (right[ax] - left[ax]);
            for (int k = 0; k < 3; k++) mid[k] = left[k] + (right[k] - left[k]) * t;
            double mh = hue_of(mid);
            if (cyclic(lh, target, mh)) { memcpy(right, mid, sizeof mid); rp = mp; }
            else { memcpy(left, mid, sizeof mid); lh = mh; lp = mp; }
        }
    }
    for (int k = 0; k < 3; k++) mid[k] = (left[k] + right[k]) / 2;
    return rgb_from_linrgb(mid);
}

static double inverse_chromatic_adaptation(double adapted)
{
    double aa = fabs(adapted), base = 27.13 * aa / (400.0 - aa);
    return signum(adapted) * pow(base < 0 ? 0 : base, 1.0 / 0.42);
}

/* findResultByJ: returns 0 with *ok = 0 when there is no exact answer (JS uses argb 0 as the marker, which
 * cannot clash with a real colour there because real ARGB values carry alpha 0xFF). */
static uint32_t find_result_by_j(double hr, double chroma, double y, int *ok)
{
    double j = sqrt(y) * 11.0;
    double t_inner = 1 / pow(1.64 - pow(0.29, VC_N), 0.73);
    double ehue = 0.25 * (cos(hr + 2.0) + 3.8);
    double p1 = ehue * (50000.0 / 13.0) * VC_NC * VC_NBB;
    double hs = sin(hr), hc = cos(hr);
    *ok = 0;
    for (int it = 0; it < 5; it++) {
        double jn = j / 100.0;
        double alpha = chroma == 0.0 || j == 0.0 ? 0.0 : chroma / sqrt(jn);
        double t = pow(alpha * t_inner, 1.0 / 0.9);
        double ac = VC_AW * pow(jn, 1.0 / VC_C / VC_Z);
        double p2 = ac / VC_NBB;
        double gamma = 23.0 * (p2 + 0.305) * t / (23.0 * p1 + 11 * t * hc + 108.0 * t * hs);
        double a = gamma * hc, b = gamma * hs;
        double sc[3] = {
            inverse_chromatic_adaptation((460.0 * p2 + 451.0 * a + 288.0 * b) / 1403.0),
            inverse_chromatic_adaptation((460.0 * p2 - 891.0 * a - 261.0 * b) / 1403.0),
            inverse_chromatic_adaptation((460.0 * p2 - 220.0 * a - 6300.0 * b) / 1403.0),
        }, lin[3];
        mat_mul(sc, LINRGB_FROM_SCALED_DISCOUNT, lin);
        if (lin[0] < 0 || lin[1] < 0 || lin[2] < 0) return 0;
        double fnj = Y_FROM_LINRGB[0] * lin[0] + Y_FROM_LINRGB[1] * lin[1] + Y_FROM_LINRGB[2] * lin[2];
        if (fnj <= 0) return 0;
        if (it == 4 || fabs(fnj - y) < 0.002) {
            if (lin[0] > 100.01 || lin[1] > 100.01 || lin[2] > 100.01) return 0;
            *ok = 1;
            return rgb_from_linrgb(lin);
        }
        j = j - (fnj - y) * j / (2 * fnj);
    }
    return 0;
}

/* HctSolver.solveToInt == Hct.from(hue, chroma, tone).toInt() == TonalPalette.tone() */
static uint32_t solve_to_rgb(double hue, double chroma, double lstar)
{
    if (chroma < 0.0001 || lstar < 0.0001 || lstar > 99.9999) {   /* argbFromLstar */
        uint32_t v = delinearized(y_from_lstar(lstar));
        return v << 16 | v << 8 | v;
    }
    double hr = sanitize_deg(hue) / 180 * PI_D, y = y_from_lstar(lstar);
    int ok;
    uint32_t exact = find_result_by_j(hr, chroma, y, &ok);
    return ok ? exact : bisect_to_limit(y, hr);
}

/* ---- scheme/scheme_tonal_spot + dynamic_scheme error palette ---- */

enum { PAL_P, PAL_S, PAL_T, PAL_N, PAL_NV, PAL_E };

static uint32_t pal_tone(double seed_hue, int pal, double tone)
{
    static const double chroma[6] = {36.0, 16.0, 24.0, 6.0, 8.0, 84.0};
    if (pal < PAL_P || pal > PAL_E) pal = PAL_E;
    double hue = pal == PAL_T ? sanitize_deg(seed_hue + 60.0) : pal == PAL_E ? 25.0 : seed_hue;
    return solve_to_rgb(hue, chroma[pal], tone);
}

uint32_t m3_tone(uint32_t seed_rgb, int palette, int tone)
{
    return pal_tone(cam16_hue(seed_rgb & 0xFFFFFFu), palette, tone < 0 ? 0 : tone > 100 ? 100 : tone);
}

/* ---- dynamiccolor/material_dynamic_colors at contrast 0 ----
 * For the TONAL_SPOT variant every role's tone, including the contrast-curve, tone-delta-pair and
 * background/foreground adjustments of DynamicColor.getTone(), depends only on isDark and the contrast level,
 * never on the seed (no fidelity/monochrome branches apply). At contrast 0 none of those adjustments move a
 * tone, so the resolved tones are the constants below (dumped from MaterialDynamicColors.*.getTone() of the
 * JS library and verified against it on every role for 50 seeds by tests/m3_color_test.c). */
#define R(field, pal, light, dark) {offsetof(m3_scheme_t, field), pal, light, dark}
static const struct { uint8_t off, pal, light, dark; } ROLES[] = {
    R(surface, PAL_N, 98, 6),          R(scc, PAL_N, 100, 4),          R(scl, PAL_N, 96, 10),
    R(sc, PAL_N, 94, 12),              R(sch, PAL_N, 92, 17),          R(schh, PAL_N, 90, 22),
    R(on_surface, PAL_N, 10, 90),      R(on_sv, PAL_NV, 30, 80),
    R(primary, PAL_P, 40, 80),         R(on_primary, PAL_P, 100, 20),  R(pc, PAL_P, 90, 30),
    R(on_pc, PAL_P, 30, 90),           R(secondary, PAL_S, 40, 80),    R(on_secondary, PAL_S, 100, 20),
    R(secc, PAL_S, 90, 30),            R(on_secc, PAL_S, 30, 90),      R(tertiary, PAL_T, 40, 80),
    R(on_tertiary, PAL_T, 100, 20),    R(tc, PAL_T, 90, 30),           R(on_tc, PAL_T, 30, 90),
    R(error, PAL_E, 40, 80),           R(on_error, PAL_E, 100, 20),    R(ec, PAL_E, 90, 30),
    R(on_ec, PAL_E, 30, 90),           R(outline, PAL_NV, 50, 60),     R(outline_v, PAL_NV, 80, 30),
    R(inverse_surface, PAL_N, 20, 90), R(inverse_on_surface, PAL_N, 95, 20),
    R(inverse_primary, PAL_P, 80, 40), R(surface_variant, PAL_NV, 90, 30),
};
#undef R

void m3_scheme_tonal_spot(uint32_t seed_rgb, int dark, m3_scheme_t *out)
{
    double hue = cam16_hue(seed_rgb & 0xFFFFFFu);
    for (size_t i = 0; i < sizeof ROLES / sizeof ROLES[0]; i++) {
        uint32_t v = pal_tone(hue, ROLES[i].pal, dark ? ROLES[i].dark : ROLES[i].light);
        memcpy((char *)out + ROLES[i].off, &v, sizeof v);
    }
}
