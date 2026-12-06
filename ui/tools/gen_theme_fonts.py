#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 diskOS contributors
"""Generate the fonts of the unique themes (font_<theme>_<face>_<px>.c) from the SIL OFL sources.

Variable fonts are first cut to one fixed weight (fontTools instancer), then converted with lv_font_conv 1.5.3
(../node_modules). Every font is renamed diskos_<theme>_<face>_<px>: no Reserved Font Name (DSEG, Plex) is used.
Text faces carry Latin-1 plus typographic quotes/ellipsis/bullet; clock faces carry only what a clock shows.
Characters a face lacks (symbols, CJK) fall back at runtime to the international chains (theme.c).

The Material theme ('m3e', the owner's kit design rules) is built by m3e_fonts() below: Google Sans Flex (OFL 1.1)
at the kit's weights with tabular digits frozen in, and Material Symbols Rounded (Apache-2.0) glyphs placed at the
FontAwesome / LVGL symbol code points the UI already uses, so every icon on screen becomes a Material Symbol.
Inputs: --src m3e/GoogleSansFlex.ttf (the variable font) and m3e/MaterialSymbolsRounded.ttf (variable, FILL axis).

Usage: python3 tools/gen_theme_fonts.py --src DIR [--converter lv_font_conv.js] [--only THEME]
"""
import argparse, subprocess, sys, tempfile
from pathlib import Path

APP = Path(__file__).resolve().parent.parent
TEXT = '0x20-0x7E,0xA0-0xFF,0x2018-0x201D,0x2026,0x2022'
CLOCK = '0x20,0x2D,0x30-0x3A,0x41,0x4D,0x50'          # space - 0-9 : A M P
GLITCH = '0x20-0x7E,0xA0-0xFF,0x400-0x45F'
DOT = '0x20-0x7E,0xA0-0xFF'

# theme -> [(face, source file, {axis: value} or None, sizes, range)]
FONTS = {
    'dot': [('', 'something/Doto-w700.ttf', None, (18, 28), DOT)],
    'hifi': [('ui', 'concepts/Inter-VF.ttf', {'wght': 600}, (12, 14, 16, 18, 20, 24), TEXT),
             ('seg', 'concepts/DSEG7Classic-Bold.ttf', None, (20, 64), CLOCK)],
    'term': [('ui', 'concepts/JetBrainsMono-VF.ttf', {'wght': 500}, (12, 14, 16, 18, 20, 24), TEXT),
             ('clk', 'concepts/JetBrainsMono-VF.ttf', {'wght': 800}, (72,), CLOCK)],
    'bauh': [('ui', 'concepts/SpaceGrotesk-VF.ttf', {'wght': 500}, (12, 14, 16, 18, 20, 24), TEXT),
             ('bold', 'concepts/SpaceGrotesk-VF.ttf', {'wght': 700}, (22, 32), TEXT),
             ('clk', 'concepts/SpaceGrotesk-VF.ttf', {'wght': 700}, (96, 140), CLOCK)],
    'blue': [('sans', 'concepts/IBMPlexSans-VF.ttf', {'wght': 500}, (14, 16, 18, 20), TEXT),
             ('clk', 'something/IBMPlexMono-Regular.ttf', None, (56,), CLOCK)],
    'stone': [('ui', 'concepts/Nunito-VF.ttf', {'wght': 700}, (12, 14, 16, 18, 20, 24), TEXT),
              ('clk', 'concepts/Nunito-VF.ttf', {'wght': 800}, (64,), CLOCK)],
    'zine': [('ui', 'concepts/CourierPrime-Regular.ttf', None, (12, 14, 16, 18, 20, 24), TEXT),
             ('bold', 'concepts/CourierPrime-Bold.ttf', None, (16, 20), TEXT),
             ('glitch', 'concepts/RubikGlitch-Regular.ttf', None, (26,), GLITCH),
             ('clk', 'concepts/CourierPrime-Bold.ttf', None, (50,), CLOCK)],
    # the boot splash wordmark: a light "disk" and a bold "OS", only those letters
    'splash': [('light', 'concepts/Inter-VF.ttf', {'wght': 300}, (26,), '0x64,0x69,0x6B,0x73'),
               ('bold', 'concepts/Inter-VF.ttf', {'wght': 700}, (26,), '0x4F,0x53')],
}


def instance(src, axes, tmp):
    if not axes:
        return src
    from fontTools.ttLib import TTFont
    from fontTools.varLib import instancer
    out = Path(tmp) / (src.stem + '-' + '-'.join('%s%d' % kv for kv in sorted(axes.items())) + '.ttf')
    if not out.exists():
        f = instancer.instantiateVariableFont(TTFont(src), axes)
        f.save(out)
    return out


# ---- the Material theme ('m3e') ------------------------------------------------------------------------------------
# FontAwesome / LVGL symbol code point -> Material Symbols Rounded name. The UI keeps its code points; the m3e faces
# draw the Material glyph there. (Brand marks - Last.fm, Beam - are not Material symbols: the icon faces fall back
# to the original icon fonts for them.)
M3E_MAP = {
    0xF001: 'music_note', 0xF002: 'search', 0xF004: 'favorite', 0xF008: 'movie', 0xF00B: 'list', 0xF00C: 'check',
    0xF00D: 'close', 0xF011: 'power_settings_new', 0xF013: 'settings', 0xF015: 'home', 0xF017: 'bedtime',
    0xF019: 'download', 0xF01C: 'hard_drive', 0xF021: 'refresh', 0xF025: 'headphones', 0xF026: 'volume_off',
    0xF027: 'volume_down', 0xF028: 'volume_up', 0xF03E: 'image', 0xF043: 'palette', 0xF048: 'skip_previous',
    0xF04B: 'play_arrow', 0xF04C: 'pause', 0xF04D: 'stop', 0xF051: 'skip_next', 0xF052: 'eject',
    0xF053: 'chevron_left', 0xF054: 'chevron_right', 0xF060: 'arrow_back', 0xF067: 'add', 0xF068: 'remove',
    0xF06E: 'visibility', 0xF070: 'visibility_off', 0xF071: 'warning', 0xF074: 'shuffle', 0xF077: 'expand_less',
    0xF078: 'expand_more', 0xF079: 'repeat', 0xF07B: 'folder', 0xF08A: 'favorite', 0xF093: 'upload', 0xF095: 'call',
    0xF0C1: 'link', 0xF0C4: 'content_cut', 0xF0C5: 'content_copy', 0xF0C7: 'save', 0xF0C9: 'menu', 0xF0E0: 'mail',
    0xF0E7: 'bolt', 0xF0EA: 'content_paste', 0xF0F3: 'notifications', 0xF11C: 'keyboard', 0xF124: 'near_me',
    0xF130: 'lyrics', 0xF158: 'description', 0xF15B: 'description', 0xF178: 'arrow_right_alt', 0xF185: 'light_mode',
    0xF186: 'bedtime', 0xF1DE: 'equalizer', 0xF1EB: 'wifi', 0xF240: 'battery_full', 0xF241: 'battery_5_bar',
    0xF242: 'battery_3_bar', 0xF243: 'battery_1_bar', 0xF244: 'battery_0_bar', 0xF287: 'usb', 0xF293: 'bluetooth',
    0xF2ED: 'delete', 0xF304: 'edit', 0xF55A: 'backspace', 0xF7C2: 'sd_card', 0xF8A2: 'keyboard_return',
}
# glyphs the m3e kit itself draws, at their own Material code points
M3E_OWN = ['more_vert', 'library_music', 'album', 'queue_music', 'person', 'palette', 'repeat_one', 'shuffle',
           'chevron_right', 'check', 'close', 'search', 'play_arrow', 'pause', 'skip_previous', 'skip_next',
           'favorite', 'music_note', 'bedtime', 'equalizer', 'lyrics', 'arrow_back', 'image', 'radio_button_checked',
           'radio_button_unchecked', 'check_circle', 'timer', 'info', 'lock', 'cast', 'graphic_eq', 'repeat',
           'arrow_right_alt', 'light_mode', 'dark_mode', 'refresh', 'library_add', 'playlist_add', 'folder',
           'playlist_play', 'counter_1']
M3E_TEXT = TEXT + ',0x2212,0x00B7'
# drawn FILLED in every face: the solid heart (the UI's "loved" glyph) and the transport keys (Material's media style)
M3E_FILLED = {0xF004, 0xF048, 0xF04B, 0xF04C, 0xF04D, 0xF051}


def m3e_symbol_cps(font):
    """name -> code point, read from the ligature table of the Material Symbols font"""
    cm = font.getBestCmap()
    rev, ch, lig = {}, {}, {}
    for cp, g in cm.items():
        if cp >= 0xE000:
            rev.setdefault(g, cp)
        elif cp < 0x80:
            ch[g] = chr(cp)
    for lk in font['GSUB'].table.LookupList.Lookup:
        for st in lk.SubTable:
            if lk.LookupType == 7:
                st = st.ExtSubTable
            if getattr(st, 'LookupType', None) != 4:
                continue
            for first, ligs in st.ligatures.items():
                for L in ligs:
                    lig.setdefault(ch.get(first, '?') + ''.join(ch.get(c, '?') for c in L.Component), L.LigGlyph)
    return {n: rev[g] for n, g in lig.items() if g in rev}


def freeze_tnum(path):
    """digits -> their tabular forms (clock and times line up: the kit's tabular-nums)"""
    from fontTools.ttLib import TTFont
    f = TTFont(path)
    sub = {}
    for fr in f['GSUB'].table.FeatureList.FeatureRecord:
        if fr.FeatureTag != 'tnum':
            continue
        for li in fr.Feature.LookupListIndex:
            lk = f['GSUB'].table.LookupList.Lookup[li]
            for st in lk.SubTable:
                if lk.LookupType == 7:
                    st = st.ExtSubTable
                if getattr(st, 'mapping', None):
                    sub.update(st.mapping)
    for t in f['cmap'].tables:
        for cp in list(t.cmap):
            if 0x30 <= cp <= 0x39 and t.cmap[cp] in sub:
                t.cmap[cp] = sub[t.cmap[cp]]
    f.save(path)


def m3e_fonts(src, conv, tmp):
    from fontTools.ttLib import TTFont
    gsf, sym = src / 'm3e/GoogleSansFlex.ttf', src / 'm3e/MaterialSymbolsRounded.ttf'
    cps = m3e_symbol_cps(TTFont(sym))
    remap = ','.join('0x%X=>0x%X' % (cps[n], fa) for fa, n in sorted(M3E_MAP.items()) if fa not in M3E_FILLED)
    remap_f = ','.join('0x%X=>0x%X' % (cps[M3E_MAP[fa]], fa) for fa in sorted(M3E_FILLED))
    own = ','.join(sorted({'0x%X' % cps[n] for n in M3E_OWN}))
    def text_face(wght, px, digits_only=False):
        ttf = instance(gsf, {'wght': wght, 'opsz': max(6, min(px, 144)), 'ROND': 0, 'GRAD': 0, 'wdth': 100,
                             'slnt': 0}, tmp)
        frozen = Path(tmp) / ('%s-tnum.ttf' % ttf.stem)
        if not frozen.exists():
            frozen.write_bytes(ttf.read_bytes())
            freeze_tnum(frozen)
        return frozen
    def symbols(fill, px):
        return instance(sym, {'FILL': fill, 'wght': 400, 'GRAD': 0, 'opsz': max(20, min(px, 48))}, tmp)
    jobs = []   # (stem, [(ttf, range)], px, fallback)
    for px in (12, 14, 16, 18, 20, 24):         # body / list text: 500, with the outlined symbols at text size
        jobs.append(('m3e_ui_%d' % px, [(text_face(500, px), M3E_TEXT), (symbols(0, px), remap), (symbols(1, px), remap_f)], px, None))
    for px in (22, 28):                         # titles: 500 (the kit's page, card and dialog titles)
        jobs.append(('m3e_title_%d' % px, [(text_face(500, px), M3E_TEXT), (symbols(0, px), remap), (symbols(1, px), remap_f)], px, None))
    for px in (14, 16):                         # buttons: 600
        jobs.append(('m3e_btn_%d' % px, [(text_face(600, px), M3E_TEXT), (symbols(0, px), remap), (symbols(1, px), remap_f)], px, None))
    jobs.append(('m3e_clk_72', [(text_face(500, 72), CLOCK)], 72, None))
    for px, fb in ((20, 'font_icons_20'), (24, None), (28, 'font_icons_28')):   # outlined icons
        jobs.append(('m3e_icon_%d' % px, [(symbols(0, px), remap + ',' + own), (symbols(1, px), remap_f)], px, fb))
    for px in (20, 24, 28, 32, 44):             # filled: chosen / current / transport
        jobs.append(('m3e_iconf_%d' % px, [(symbols(1, px), remap + ',' + remap_f + ',' + own)], px, None))
    # Now Playing without a cover: one large filled music note (drawn into the backdrop once)
    jobs.append(('m3e_note_64', [(symbols(1, 64), '0x%X=>0xF001' % cps['music_note'])], 64, None))
    made = []
    for stem, parts, px, fb in jobs:
        name, out = 'diskos_' + stem, APP / ('font_' + stem + '.c')
        cmd = ['node', str(conv)]
        for ttf, rng in parts:
            cmd += ['--font', str(ttf), '--range', rng]
        cmd += ['--size', str(px), '--bpp', '4', '--format', 'lvgl', '--no-compress', '--force-fast-kern-format',
                '--lv-font-name', name, '-o', str(out)]
        subprocess.run(cmd, check=True)
        t = out.read_text().replace(str(out), out.name)
        for ttf, _ in parts:
            t = t.replace(str(ttf), ttf.name)
        if fb:   # brand glyphs (Last.fm, Beam) come from the original icon face
            t = t.replace('#if LV_VERSION_CHECK(8, 2, 0) || LVGL_VERSION_MAJOR >= 9\n    .fallback = NULL,',
                          '#if LV_VERSION_CHECK(8, 2, 0) || LVGL_VERSION_MAJOR >= 9\n    .fallback = &%s,' % fb)
            t = t.replace('\nconst lv_font_t %s = {' % name, '\nextern const lv_font_t %s;\nconst lv_font_t %s = {' % (fb, name))
        lic = []
        if any('GoogleSansFlex' in str(ttf) for ttf, _ in parts):
            lic.append('Google Sans Flex (SIL OFL 1.1, licenses/OFL-1.1-GoogleSansFlex.txt)')
        if any('MaterialSymbols' in str(ttf) for ttf, _ in parts):
            lic.append('Material Symbols Rounded (Apache-2.0, licenses/Apache-2.0-MaterialSymbols.txt)')
        spdx = ' AND '.join(x for x, k in (('OFL-1.1', 'OFL'), ('Apache-2.0', 'Apache')) if any(k in l for l in lic))
        t = '/* SPDX-License-Identifier: %s */\n/* Glyph data converted from %s. GENERATED by tools/gen_theme_fonts.py */\n' % (
            spdx, ' and '.join(lic)) + t
        out.write_text(t)
        made.append(out.name)
    return made


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--src', type=Path, required=True,
                   help='Font input directory containing the concepts/ and something/ files listed in FONTS')
    p.add_argument('--converter', type=Path, default=APP.parent / 'node_modules/lv_font_conv/lv_font_conv.js')
    p.add_argument('--only')
    a = p.parse_args()
    made = []
    with tempfile.TemporaryDirectory() as tmp:
        if not a.only or a.only == 'm3e':
            made += m3e_fonts(a.src, a.converter, tmp)
        for theme, faces in FONTS.items():
            if a.only and theme != a.only:
                continue
            for face, src, axes, sizes, rng in faces:
                ttf = instance(a.src / src, axes, tmp)
                for px in sizes:
                    stem = '_'.join(str(v) for v in (theme, face, px) if v != '')
                    name = 'diskos_' + stem
                    out = APP / ('font_' + stem + '.c')
                    subprocess.run(['node', str(a.converter), '--font', str(ttf), '--size', str(px), '--bpp', '4',
                                    '--format', 'lvgl', '--range', rng, '--no-compress', '--force-fast-kern-format',
                                    '--lv-font-name', name, '-o', str(out)], check=True)
                    # the Opts line records the temp path of an instanced font: keep only its file name
                    t = out.read_text().replace(str(ttf), ttf.name).replace(str(out), out.name)
                    out.write_text(t)
                    made.append(out.name)
    if not a.only:   # the declarations every theme definition uses
        hdr = ['/* SPDX-License-Identifier: GPL-3.0-or-later */', '/* Copyright (C) 2026 diskOS contributors */', '/* GENERATED by tools/gen_theme_fonts.py: the unique themes\' fonts. */', '#ifndef THEME_FONTS_H',
               '#define THEME_FONTS_H', '#include "lvgl/lvgl.h"']
        hdr += ['LV_FONT_DECLARE(%s)' % Path(m).stem.replace('font_', 'diskos_', 1) for m in made]
        (APP / 'theme_fonts.h').write_text('\n'.join(hdr + ['#endif', '']))
    print('\n'.join(made))


if __name__ == '__main__':
    main()
