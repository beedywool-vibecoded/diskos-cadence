#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 diskOS contributors
"""Make the host preview's sandbox: the files the diskOS UI expects on a Disc, with a small fake library.

    python3 mksandbox.py <root>

<root> becomes the UI's "/" (preview/host_shim.c). It gets:
  tmp/sdcard/Music/...   eight short silent songs (FLAC and MP3) with real tags and an embedded cover each,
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
    # title, artist, album, seconds, hue (0..1 for the generated cover), format
    ('Neon Tides', 'Aurora Fields', 'Lumen', 214, 0.03, 'flac'),
    ('Glass Harbour', 'Aurora Fields', 'Lumen', 187, 0.03, 'flac'),
    ('Slow Comet', 'Aurora Fields', 'Lumen', 243, 0.03, 'flac'),
    ('Paper Moons', 'The Quiet Arcs', 'Orbit Lines', 201, 0.52, 'mp3'),
    ('Satellite Hearts', 'The Quiet Arcs', 'Orbit Lines', 176, 0.52, 'mp3'),
    ('Velvet Static', 'Mira Sol', 'Saltwater Radio', 229, 0.78, 'flac'),
    ('Low Tide Lanterns', 'Mira Sol', 'Saltwater Radio', 192, 0.78, 'flac'),
    ('Fern & Ember', 'Kestrel Bloom', 'Greenhouse', 205, 0.30, 'mp3'),
]


def cover(path, hue, seed):
    from PIL import Image, ImageDraw, ImageFilter
    size = 600
    img = Image.new('RGB', (size, size))
    px = img.load()
    for y in range(size):
        for x in range(size):
            t = (x + y) / (2 * size)
            r, g, b = colorsys.hsv_to_rgb((hue + 0.08 * t) % 1.0, 0.75 - 0.25 * t, 0.95 - 0.55 * t)
            px[x, y] = (int(r * 255), int(g * 255), int(b * 255))
    d = ImageDraw.Draw(img, 'RGBA')
    import random
    rnd = random.Random(seed)
    for _ in range(7):
        cx, cy, rr = rnd.randint(0, size), rnd.randint(0, size), rnd.randint(40, 220)
        r, g, b = colorsys.hsv_to_rgb((hue + rnd.uniform(-0.12, 0.18)) % 1.0, rnd.uniform(0.4, 0.9), rnd.uniform(0.6, 1.0))
        d.ellipse((cx - rr, cy - rr, cx + rr, cy + rr), fill=(int(r * 255), int(g * 255), int(b * 255), rnd.randint(70, 160)))
    img = img.filter(ImageFilter.GaussianBlur(2))
    d = ImageDraw.Draw(img, 'RGBA')
    d.ellipse((size * 0.3, size * 0.3, size * 0.7, size * 0.7), outline=(255, 255, 255, 200), width=10)
    img.save(path, 'JPEG', quality=88)


def song_file(path, title, artist, album, track, seconds, art, fmt):
    cmd = ['ffmpeg', '-v', 'error', '-y', '-f', 'lavfi', '-t', str(seconds), '-i', 'anullsrc=r=44100:cl=stereo',
           '-i', art, '-map', '0:a', '-map', '1:v', '-disposition:v', 'attached_pic',
           '-metadata', 'title=' + title, '-metadata', 'artist=' + artist, '-metadata', 'album=' + album,
           '-metadata', 'album_artist=' + artist, '-metadata', 'track=%d' % track, '-metadata', 'genre=Preview']
    if fmt == 'mp3':
        cmd += ['-c:a', 'libmp3lame', '-b:a', '32k', '-c:v', 'copy', '-id3v2_version', '3']
    else:
        cmd += ['-c:a', 'flac', '-c:v', 'mjpeg']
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
    os.makedirs(work, exist_ok=True)
    for i, (title, artist, album, sec, hue, fmt) in enumerate(SONGS):
        track[album] = track.get(album, 0) + 1
        art = os.path.join(work, album.replace(' ', '_') + '.jpg')
        if not os.path.exists(art):
            cover(art, hue, album)
        d = os.path.join(music, artist, album)
        os.makedirs(d, exist_ok=True)
        name = '%02d %s.%s' % (track[album], title.replace('&', 'and'), fmt)
        f = os.path.join(d, name)
        if not os.path.exists(f):
            song_file(f, title, artist, album, track[album], sec, art, fmt)
        rows.append('\t'.join(['/tmp/sdcard/Music/%s/%s/%s' % (artist, album, name), title, artist, album,
                               str(sec * 1000), str(i + 1)]))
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
