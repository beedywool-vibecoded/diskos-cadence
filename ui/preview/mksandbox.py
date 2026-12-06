#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 diskOS contributors
"""Make the host preview's sandbox: the files the diskOS UI expects on a Disc, with a small fake library.

    python3 mksandbox.py <root>

<root> becomes the UI's "/" (preview/host_shim.c). It gets:
  tmp/sdcard/Music/...   forty-two short silent songs (FLAC and MP3) with real tags and an embedded cover (most of them),
                         generated here (ffmpeg for the audio, Pillow for the covers): no copyrighted material
  preview/songs.tsv      the same songs for preview/fake_player.c (path, title, artist, album, ms, id)
  etc/product_version/version.in, proc/mounts, proc/asound/..., sys/class/... : a V2.57 Disc with the card mounted
  usr/data/diskos.conf   only if missing; keys from DISKOS_PREVIEW_CONF="k=v;k=v" are merged in
Needs ffmpeg and python3-pillow. Songs are made once; the device files are rewritten every run.
"""
import colorsys
import os
import shutil
import subprocess
import sys

SONGS = [
    # title, artist, album, seconds, cover style (None = no cover), format
    ('Neon Tides', 'Aurora Fields', 'Lumen', 214, 'sunset', 'flac'),
    ('Glass Harbour', 'Aurora Fields', 'Lumen', 187, 'sunset', 'flac'),
    ('Slow Comet', 'Aurora Fields', 'Lumen', 243, 'sunset', 'flac'),
    ('Paper Moons', 'The Quiet Arcs', 'Orbit Lines', 201, 'bands', 'mp3'),
    ('Satellite Hearts', 'The Quiet Arcs', 'Orbit Lines', 176, 'bands', 'mp3'),
    ('Velvet Static', 'Mira Sol', 'Saltwater Radio', 229, 'waves', 'flac'),
    ('Low Tide Lanterns', 'Mira Sol', 'Saltwater Radio', 192, 'waves', 'flac'),
    ('Fern & Ember', 'Kestrel Bloom', 'Greenhouse', 205, 'tiles', 'mp3'),
    # the screenshots' edge cases: a title too long for one line, and a song without a cover
    ('Somewhere Between the Lighthouse and the Long Way Home', 'Kestrel Bloom', 'Greenhouse', 262, 'tiles', 'mp3'),
    ('Untitled Demo', 'Mira Sol', 'Tape Sketches', 158, None, 'flac'),
]
# The Library's edge cases (after the ten above, so DISKOS_PREVIEW_TRACK numbers stay): an album and an artist too long
# for any line, with fourteen tracks and long titles, and albums without a cover. Short songs: only the tags matter.
LONG_ARTIST = 'The Extraordinary Northern Lights Philharmonic Orchestra and Friends'
LONG_ALBUM = 'Songs From the Very Long Road Between Two Quiet Cities (Deluxe Anniversary Edition)'
SONGS += [(t, LONG_ARTIST, LONG_ALBUM, 20 + 3 * i, None if i % 5 == 4 else 'bands', 'flac') for i, t in enumerate((
    'Overture for the Morning Train Leaving the Station Before Dawn', 'Second Movement', 'A Letter Never Sent',
    'The Waltz of the Lamplighters on the Old Bridge in Winter', 'Interlude', 'Harbour Lights',
    'Everything We Said on the Way Home When the Radio Stopped Working', 'Small Hours', 'Northbound',
    'Reprise: The Long Road', 'Coda', 'Bonus Track (Live at the Town Hall, Recorded in One Take)', 'Outro',
    'Hidden Track'))]
SONGS += [(t, a, al, 25, None, 'mp3') for t, a, al in (
    ('Rain on Tin', 'Harbour Choir', 'Field Recordings Vol. 2', ), ('Wind Chimes', 'Harbour Choir', 'Field Recordings Vol. 2'),
    ('Kettle', 'Oslo Basement Tapes', 'Kitchen Demos'), ('Zebra Crossing', 'Zed Avenue', 'Zigzag'),
    ('Anthem', 'Bright Signal', 'Antenna'), ('Quiet', 'Bright Signal', 'Quartz Hours'))]
# Japanese, Chinese, Korean and mixed Latin/Japanese tags (after the thirty above, so the numbers stay): CJK titles,
# artists and albums in every list, a Japanese album title too long for the album header, and a Hebrew and a Hindi
# song for the shaped scripts. DISKOS_PREVIEW_TRACK=30 is the long Japanese title.
JA_ARTIST = '星野みなと'
JA_LONG_ALBUM = '真夜中のラジオと忘れられた街の灯りについての長い物語（デラックス版）'
SONGS += [(t, a, al, 30, st, f) for t, a, al, st, f in (
    ('終電を逃した夜に君と歩いた長い長い帰り道のこと', JA_ARTIST, JA_LONG_ALBUM, 'waves', 'flac'),
    ('青い夜の向こうへ', JA_ARTIST, JA_LONG_ALBUM, 'waves', 'flac'),
    ('月とサイダー', JA_ARTIST, JA_LONG_ALBUM, 'waves', 'flac'),
    ('雨上がりの交差点', JA_ARTIST, '夏の終わり', 'sunset', 'mp3'),
    ('雨后的街道', '林晓雨', '城市的雨季', 'tiles', 'flac'),
    ('旧时光', '林晓雨', '城市的雨季', 'tiles', 'flac'),
    ('바다로 가는 길', '하늘빛 소년', '여름의 끝', 'bands', 'mp3'),
    ('별이 빛나는 밤', '하늘빛 소년', '여름의 끝', 'bands', 'mp3'),
    ('Midnight 東京 Express', 'Neko Lights ネコライツ', 'Tokyo Drift 東京ドリフト', 'sunset', 'flac'),
    ('Love Letter ラブレター (Remix)', 'Neko Lights ネコライツ', 'Tokyo Drift 東京ドリフト', 'sunset', 'flac'),
    ('שיר לילה', 'Noa Levi', 'Night Songs', None, 'mp3'),
    ('नीली रात', 'Asha Varma', 'Monsoon', None, 'mp3'))]
COVERS = 5   # the sandbox's version: a sandbox made with older covers or fewer songs is remade (songs, covers, database)


def cover(path, style):
    """A generated album cover, one of a few looks (no text, no rings that read as a UI element)"""
    from PIL import Image, ImageDraw, ImageFilter
    size = 600
    img = Image.new('RGB', (size, size))
    d = ImageDraw.Draw(img, 'RGBA')
    def hsv(h, s, v, a=255):
        r, g, b = colorsys.hsv_to_rgb(h % 1.0, s, v)
        return (int(r * 255), int(g * 255), int(b * 255), a)
    if style == 'sunset':      # warm orange sky over dark hills: an orange cover with a bright top and a dark foot
        for y in range(size):
            t = y / size
            d.line([(0, y), (size, y)], fill=hsv(0.07 - 0.05 * t, 0.65 + 0.3 * t, 1.0 - 0.35 * t))
        d.ellipse((330, 170, 470, 310), fill=hsv(0.13, 0.35, 1.0))
        for i, (h, v) in enumerate(((0.98, 0.45), (0.96, 0.32), (0.94, 0.2))):
            base = 360 + i * 70
            pts = [(0, size)] + [(x, base + 40 * ((x * (3 + i) // 97) % 2) - 25 * ((x // (61 + 13 * i)) % 3)) for x in range(0, size + 1, 30)] + [(size, size)]
            d.polygon(pts, fill=hsv(h, 0.7, v))
        img = img.filter(ImageFilter.GaussianBlur(3))
    elif style == 'bands':     # teal and sand diagonal bands
        cols = [hsv(0.50, 0.75, 0.55), hsv(0.12, 0.35, 0.95), hsv(0.53, 0.55, 0.8), hsv(0.02, 0.6, 0.85), hsv(0.55, 0.8, 0.35)]
        w = 130
        for i in range(-6, 12):
            x = i * w
            d.polygon([(x, 0), (x + w, 0), (x + w - size, size), (x - size, size)], fill=cols[i % len(cols)])
        img = img.filter(ImageFilter.GaussianBlur(1))
    elif style == 'waves':     # violet night with soft wave lines
        for y in range(size):
            t = y / size
            d.line([(0, y), (size, y)], fill=hsv(0.75 - 0.08 * t, 0.6, 0.25 + 0.45 * t))
        import math
        for k in range(9):
            pts = [(x, 120 + k * 52 + 22 * math.sin(x / 70.0 + k)) for x in range(0, size + 1, 10)]
            d.line(pts, fill=hsv(0.85 + 0.02 * k, 0.4, 1.0, 120), width=6)
        img = img.filter(ImageFilter.GaussianBlur(2))
    else:                      # green tiles of leaves
        import random
        rnd = random.Random(7)
        n = 6
        c = size // n
        for gy in range(n):
            for gx in range(n):
                d.rectangle((gx * c, gy * c, gx * c + c, gy * c + c), fill=hsv(0.25 + rnd.uniform(-0.05, 0.08), rnd.uniform(0.4, 0.8), rnd.uniform(0.35, 0.85)))
                if rnd.random() < 0.5:
                    d.ellipse((gx * c + 12, gy * c + 12, gx * c + c - 12, gy * c + c - 12), fill=hsv(0.12, 0.5, 0.95, 90))
        img = img.filter(ImageFilter.GaussianBlur(1))
    img.save(path, 'JPEG', quality=88)


def song_file(path, title, artist, album, track, seconds, art, fmt):
    cmd = ['ffmpeg', '-v', 'error', '-y', '-f', 'lavfi', '-t', str(seconds), '-i', 'anullsrc=r=44100:cl=stereo']
    if art:
        cmd += ['-i', art, '-map', '0:a', '-map', '1:v', '-disposition:v', 'attached_pic']
    cmd += ['-metadata', 'title=' + title, '-metadata', 'artist=' + artist, '-metadata', 'album=' + album,
           '-metadata', 'album_artist=' + artist, '-metadata', 'track=%d' % track, '-metadata', 'genre=Preview']
    if fmt == 'mp3':
        cmd += ['-c:a', 'libmp3lame', '-b:a', '32k', '-id3v2_version', '3'] + (['-c:v', 'copy'] if art else [])
    else:
        cmd += ['-c:a', 'flac'] + (['-c:v', 'mjpeg'] if art else [])
    subprocess.run(cmd + [path], check=True)


def write(root, rel, text):
    p = os.path.join(root, rel)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'w') as f:
        f.write(text)


def main():
    if len(sys.argv) != 2 or not os.path.isabs(sys.argv[1]):
        sys.exit('usage: mksandbox.py <absolute sandbox root>')
    root = sys.argv[1]
    if not shutil.which('ffmpeg'):
        sys.exit('mksandbox: ffmpeg is needed to make the sample songs')
    card = os.path.join(root, 'tmp/sdcard')
    music = os.path.join(card, 'Music')
    rows, track = [], {}
    work = os.path.join(root, 'preview/covers')
    stamp = os.path.join(work, 'version')
    if not os.path.exists(stamp) or open(stamp).read().strip() != str(COVERS):
        for d in (work, music):
            shutil.rmtree(d, ignore_errors=True)
        db = os.path.join(root, 'usr/data/fiio/db/song.db')
        if os.path.exists(db):
            os.remove(db)
    os.makedirs(work, exist_ok=True)
    write(root, 'preview/covers/version', '%d\n' % COVERS)
    for i, (title, artist, album, sec, style, fmt) in enumerate(SONGS):
        track[album] = track.get(album, 0) + 1
        art = os.path.join(work, album.replace(' ', '_') + '.jpg') if style else None
        if art and not os.path.exists(art):
            cover(art, style)
        d = os.path.join(music, artist, album)
        os.makedirs(d, exist_ok=True)
        name = '%02d %s.%s' % (track[album], title.replace('&', 'and').replace(':', ''), fmt)
        f = os.path.join(d, name)
        if not os.path.exists(f):
            song_file(f, title, artist, album, track[album], sec, art, fmt)
        rows.append('\t'.join(['/tmp/sdcard/Music/%s/%s/%s' % (artist, album, name), title, artist, album,
                               str(sec * 1000), str(i + 1)]))
    # Files with no tags at all: the title falls back to the file name, which is shown without its extension (owner
    # rule); the fake player reports the file name as the title, as the stock one does for an untagged file. Plus what
    # must never be a song: a playlist file and a corrupt, a truncated and an empty "MP3".
    loose = os.path.join(music, 'Loose Files')
    os.makedirs(loose, exist_ok=True)
    n0 = len(SONGS)
    for k, (name, sec) in enumerate((('Morning Walk.mp3', 21), ('field recording 03.FLAC', 17), ('v2.0 final mix.opus', 19))):
        f = os.path.join(loose, name)
        if not os.path.exists(f):
            ext = name.rsplit('.', 1)[1].lower()
            codec = {'mp3': ['-c:a', 'libmp3lame', '-b:a', '32k'], 'flac': ['-c:a', 'flac'], 'opus': ['-c:a', 'libopus', '-b:a', '32k']}[ext]
            subprocess.run(['ffmpeg', '-v', 'error', '-y', '-f', 'lavfi', '-t', str(sec), '-i', 'anullsrc=r=48000:cl=stereo',
                            '-map_metadata', '-1'] + codec + ['-f', {'mp3': 'mp3', 'flac': 'flac', 'opus': 'ogg'}[ext], f], check=True)
        rows.append('\t'.join(['/tmp/sdcard/Music/Loose Files/' + name, name, '', '', str(sec * 1000), str(n0 + k + 1)]))
    write(root, 'tmp/sdcard/Music/Loose Files/Road Mix.m3u', '#EXTM3U\nMorning Walk.mp3\nfield recording 03.FLAC\n')
    with open(os.path.join(loose, 'Broken.mp3'), 'wb') as f:
        f.write(bytes((i * 37 + 11) & 0xFF for i in range(4096)))     # not audio at all
    good = os.path.join(loose, 'Morning Walk.mp3')
    with open(good, 'rb') as g, open(os.path.join(loose, 'Cut Short.mp3'), 'wb') as f:
        f.write(g.read()[:3000])                                       # a download that stopped
    open(os.path.join(loose, 'Empty.mp3'), 'wb').close()
    write(root, 'preview/songs.tsv', '\n'.join(rows) + '\n')

    # A V2.57 Disc: firmware version, the card mounted, battery, backlight, no audio running yet.
    write(root, 'etc/product_version/version.in', 'PRODUCT=SNOWSKY_DISC\nMAIN_OS_VER=257\nRECOVERY_OS_VER=18\n'
          'OS_TYPE=MAIN_OS\nBUILD_TYPE=user\n')
    mounts = ('rootfs / rootfs rw 0 0\n/dev/mtdblock7 /usr/data ubifs rw,relatime 0 0\n'
              '/dev/mmcblk0p1 /tmp/sdcard vfat rw,relatime,fmask=0022,dmask=0022 0 0\n')
    write(root, 'tmp/.diskos_boot_select', 'diskos\n')   # the boot selector chose diskOS (main.c)
    write(root, 'proc/mounts', mounts)
    write(root, 'proc/self/mounts', mounts)
    write(root, 'proc/asound/card0/pcm0p/sub0/status', 'closed\n')
    bat = 'sys/class/power_supply/cw221X-bat/'
    write(root, bat + 'capacity', '78\n')
    write(root, bat + 'status', 'Discharging\n')
    write(root, bat + 'voltage_now', '3960000\n')
    write(root, 'sys/class/backlight/backlight/brightness', '180\n')
    write(root, 'sys/class/backlight/backlight/max_brightness', '255\n')
    write(root, 'sys/class/input/event0/device/name', 'x2000_key\n')
    for d in ('usr/data/fiio/db', 'tmp', 'opt/diskos/bin', 'dev/input', 'var/run'):
        os.makedirs(os.path.join(root, d), exist_ok=True)

    # Configuration: create once (the UI keeps its own changes); DISKOS_PREVIEW_CONF keys always win.
    conf = os.path.join(root, 'usr/data/diskos.conf')
    keys = {}
    if os.path.exists(conf):
        for line in open(conf):
            if '=' in line:
                k, v = line.rstrip('\n').split('=', 1)
                keys[k] = v
    else:
        keys.update({'weather_on': '0', 'wifi_on': '0', 'bt_on': '0', 'anim': '1'})
    for kv in os.environ.get('DISKOS_PREVIEW_CONF', '').split(';'):
        if '=' in kv:
            k, v = kv.strip().split('=', 1)
            keys[k] = v
    write(root, 'usr/data/diskos.conf', ''.join('%s=%s\n' % kv for kv in keys.items()))
    print('sandbox ready: %s (%d songs)' % (root, len(rows)))


if __name__ == '__main__':
    main()
