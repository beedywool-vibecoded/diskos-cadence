#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 diskOS contributors
"""A small stand-in for the Cadence server's linked-device API (/api/device/v1, the server's docs/linked-devices.md, protocol 1
revision 1), for developing and testing the Disc's Cadence app in the host preview before (and beside) the real server.

    python3 tools/cadence_mock.py [--port 8099] [--auto-approve] [--songs 22] [--secs 20] [--kbps 128] [--rate KB/s] [--token ld_x]

--rate throttles audio downloads (time to first audio over a slow Wi-Fi), --token pre-links a device for scripted runs.
The last two albums are a Japanese one and one whose covers are every odd shape (16:9, tall, 96 px, 1500 px, PNG,
progressive JPEGs).

Plain HTTP on 127.0.0.1 only. Songs are short stereo MP3 tones made once with ffmpeg (tagged, with CADENCE_KEY),
covers are generated JPEGs (Pillow). Everything is in memory; the control endpoints under /mock/ drive a test:

    POST /mock/approve            approve the pending link code (the web's "Link")
    POST /mock/command  {...}     send a live command to the Disc ({"kind":"pause"}, {"kind":"playSong","key":...})
    POST /mock/revoke             revoke the Disc's token (401 device_unlinked, SSE "unlinked")
    POST /mock/settings {...}     change the sync settings (sends a "sync" event)
    POST /mock/delete  {"key"}    remove a song from the library (tombstone, drops it from the manifest)
    POST /mock/throttle {"n", "retryAfter"}  answer the next n device calls 429 too_many (retryAfter: seconds or an HTTP date)
    GET  /mock/log                what the Disc sent: plays, states, acks, reports, covers, descriptions, throttled calls
"""
import argparse, base64, hashlib, io, json, os, queue, secrets, subprocess, sys, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs, unquote

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'ui', 'out', 'cadence-mock')
API = '/api/device/v1'
LOCK = threading.RLock()

ALBUMS = [
    ('Kessoku Band', 'Kessoku Band', 2022, 'Rock', ['Seishun Complex', 'Hitoribocchi Tokyo', 'Distortion!!', 'Guitar, Loneliness and Blue Planet', 'Karakara']),
    ('Lumen', 'Night Drive', 2021, 'Synthwave', ['Neon Avenue', 'Afterglow', 'Overpass', 'Tail Lights']),
    ('Aiko Tanaka', 'Paper Moons', 2019, 'Pop', ['Paper Moons', 'Small Hours', 'Letters', 'Tidewater', 'Goodnight, Station']),
    ('ヨルシカ', '月光の下で', 2023, 'J-Pop', ['夜に駆ける (Cover)', '花に亡霊', 'ただ君に晴れ']),
    ('MonochroMenace', 'Video Uploads', 2024, 'Electronic', ['16:9 Thumbnail', 'Tall Poster', 'Tiny Icon', 'Huge Scan', 'PNG Cover']),
]
# the shape of each album's cover: Cadence's art can be anything a source gave it (video thumbnails are 16:9)
ART_SHAPES = ['square', 'square', 'square', 'wide', 'wide']
KBPS = 128
RATE = [0]
COLORS = [(0x3B, 0x5B, 0xA9), (0xC0, 0x3A, 0x6B), (0x2E, 0x8B, 0x57), (0xD9, 0x8B, 0x2B)]


def now_ms():
    return int(time.time() * 1000)


class State:
    def __init__(self, n_songs, auto_approve, secs, extra=0):
        self.auto_approve = auto_approve
        self.extra = extra
        self.secs = secs
        self.seq = 0
        self.items = {}        # (kind, key) -> (seq, record dict or None for a tombstone)
        self.songs = {}        # key -> song record
        self.files = {}        # key -> (path on this PC, size, sha256 b64, sha hex)
        self.likes = []
        self.playlists = {}
        self.links = {}        # device_code -> {userCode, approved, expires, polls}
        self.tokens = {}       # token -> device id
        self.devices = {}      # id -> {name, settings}
        self.next_dev = 7
        self.live = {}         # device id -> list of queue.Queue
        self.log = {'plays': [], 'states': [], 'acks': [], 'reports': [], 'covers': [], 'prepares': [], 'audio': [],
                    'descriptions': [], 'throttled': []}
        self.throttle = 0          # the next n device calls answer 429
        self.retry_after = '5'
        self.cover_hashes = set()  # covers uploaded (7.4)
        self.settings = {'mode': 'liked', 'liked': True, 'playlists': ['pl:road'], 'picks': [], 'capBytes': 0,
                         'keepFreeBytes': 100000000, 'profile': 'sync', 'folder': 'Cadence', 'chargingOnly': False}
        self.remote = {'enabled': True, 'volumeMax': 90}
        self.audio = {'formats': ['mp3', 'flac'], 'lossless': True, 'target': 'mp3', 'kbps': 320}
        self.discord = {'show': False}
        self.manifest_rev = 1
        self.art_files = {}
        self.cmd_n = 0
        self.build(n_songs)

    def bump(self, kind, key, rec):
        self.seq += 1
        if rec is not None:
            rec = dict(rec, seq=self.seq)
        self.items[(kind, key)] = (self.seq, rec)

    def build(self, n_songs):
        os.makedirs(os.path.join(ROOT, 'audio'), exist_ok=True)
        os.makedirs(os.path.join(ROOT, 'art'), exist_ok=True)
        k = 0
        for ai, (artist, album, year, genre, titles) in enumerate(ALBUMS):
            akey = 'al:%04x' % (ai + 1)
            art = 'h:%032x' % (ai + 1)
            for ti, title in enumerate(titles):
                if k >= n_songs:
                    break
                key = 'added:mock%04d' % k
                dur = self.secs + 2 * ti
                rec = {'t': 'song', 'key': key, 'title': title, 'artist': artist, 'albumArtist': artist, 'album': album,
                       'albumKey': akey, 'artistKey': 'ar:%04x' % (ai + 1), 'track': ti + 1, 'disc': 1, 'year': year, 'genre': genre, 'dur': float(dur),
                       'art': art, 'liked': k % 3 == 0, 'added': 1790000000000 + k, 'plays': 20 - k}
                if rec['liked']:
                    rec['likedAt'] = 1795000000000 + k
                self.make_audio(key, rec, 220 + 40 * k)
                rec['size'] = self.files[key][1]
                self.songs[key] = rec
                self.bump('song', key, rec)
                k += 1
            self.make_art(art, COLORS[ai % len(COLORS)], album, ART_SHAPES[ai % len(ART_SHAPES)])
            if album == 'Video Uploads':   # one cover per song here: every odd shape (wide, tall, tiny, huge, PNG)
                for si, shape in enumerate(['wide', 'tall', 'tiny', 'huge', 'png']):
                    k2 = 'added:mock%04d' % (k - len(titles) + si)
                    if k2 in self.songs:
                        ref = 'h:%032x' % (0x100 + si)
                        self.songs[k2]['art'] = ref
                        self.make_art(ref, COLORS[si % len(COLORS)], shape, shape)
                        self.bump('song', k2, self.songs[k2])
            self.bump('album', akey, {'t': 'album', 'key': akey, 'name': album, 'artist': artist, 'year': year,
                                      'count': len([s for s in self.songs.values() if s['albumKey'] == akey]), 'art': art})
            self.bump('artist', 'ar:%04x' % (ai + 1), {'t': 'artist', 'key': 'ar:%04x' % (ai + 1), 'name': artist,
                                                       'count': len([s for s in self.songs.values() if s['artist'] == artist]), 'art': art})
        self.build_extra()
        self.likes = [s for s in self.songs if self.songs[s]['liked']]
        keys = list(self.songs)
        self.playlists['pl:road'] = {'t': 'playlist', 'key': 'pl:road', 'name': 'Road trip', 'count': 0, 'updated': now_ms(),
                                     'art': 'h:%032x' % 2, 'songs': keys[1::3]}
        self.playlists['pl:focus'] = {'t': 'playlist', 'key': 'pl:focus', 'name': 'Focus', 'count': 0, 'updated': now_ms(),
                                      'art': 'h:%032x' % 3, 'songs': keys[::4]}
        for p in self.playlists.values():
            self.bump_list(p)

    def build_extra(self):
        """--extra N: a large library for the long lists (N songs in albums of 12, Latin and Japanese names; they share
        one audio file, so only the first is made with ffmpeg)."""
        if not self.extra:
            return
        jp = ['夜に駆ける', '群青', '怪物', 'アイドル', '風になる', '星座になれたら', '残響散歌', '紅蓮華', 'ギターと孤独と蒼い惑星', '青春コンプレックス']
        shared = None
        for i in range(self.extra):
            ai, ti = i // 12, i % 12
            artist = 'Artist %03d' % (ai // 3) if ai % 2 else 'アーティスト %03d' % (ai // 3)
            album = ('Album %03d' % ai) if ai % 2 else ('アルバム %03d' % ai)
            akey, rkey, art = 'al:x%05x' % ai, 'ar:x%05x' % (ai // 3), 'h:%032x' % (1 + ai % 3)
            title = (jp[i % len(jp)] + ' %d' % i) if i % 3 == 0 else 'Song %05d' % i
            key = 'added:x%05d' % i
            rec = {'t': 'song', 'key': key, 'title': title, 'artist': artist, 'albumArtist': artist, 'album': album, 'albumKey': akey,
                   'artistKey': rkey, 'track': ti + 1, 'disc': 1, 'year': 2000 + ai % 25, 'genre': 'Pop', 'dur': float(self.secs),
                   'art': art, 'liked': i % 7 == 0, 'added': 1780000000000 + i, 'plays': i % 11}
            if rec['liked']:
                rec['likedAt'] = 1785000000000 + i
            if shared is None:
                self.make_audio(key, rec, 330)
                shared = self.files[key]
            self.files[key] = shared
            rec['size'] = shared[1]
            self.songs[key] = rec
            self.bump('song', key, rec)
            if ti == 11 or i == self.extra - 1:
                self.bump('album', akey, {'t': 'album', 'key': akey, 'name': album, 'artist': artist, 'year': rec['year'], 'count': ti + 1, 'art': art})
                self.bump('artist', rkey, {'t': 'artist', 'key': rkey, 'name': artist, 'count': 36, 'art': art})

    def bump_list(self, p):
        p['count'] = len(p['songs'])
        p['rev'] = 'p-' + hashlib.sha1(json.dumps(p['songs']).encode()).hexdigest()[:8]
        self.bump('playlist', p['key'], {k: v for k, v in p.items() if k != 'songs'})

    def make_audio(self, key, rec, freq):
        path = os.path.join(ROOT, 'audio', key.replace(':', '_') + '-%d-%dk.mp3' % (int(rec['dur']), KBPS))
        if not os.path.exists(path):
            tmp = path + '.tmp.mp3'
            subprocess.run(['ffmpeg', '-v', 'error', '-y', '-f', 'lavfi', '-i', 'sine=frequency=%d:duration=%d' % (freq, int(rec['dur'])),
                            '-ac', '2', '-ar', '44100', '-c:a', 'libmp3lame', '-b:a', '%dk' % KBPS,
                            '-metadata', 'title=' + rec['title'], '-metadata', 'artist=' + rec['artist'],
                            '-metadata', 'album=' + rec['album'], '-metadata', 'album_artist=' + rec['albumArtist'],
                            '-metadata', 'track=%d' % rec['track'], '-metadata', 'CADENCE_KEY=' + key, tmp], check=True)
            os.rename(tmp, path)
        data = open(path, 'rb').read()
        d = hashlib.sha256(data).digest()
        self.files[key] = (path, len(data), base64.b64encode(d).decode(), d.hex())

    def make_art(self, ref, rgb, text, shape='square'):
        path = os.path.join(ROOT, 'art', ref.replace(':', '_') + '-' + shape + '.img')
        self.art_files[ref] = path
        if os.path.exists(path):
            return
        try:
            from PIL import Image, ImageDraw
            w, h = {'square': (360, 360), 'wide': (1280, 720), 'tall': (600, 900), 'tiny': (96, 96), 'huge': (1500, 1500),
                    'png': (500, 400)}[shape]
            im = Image.new('RGB', (w, h), rgb)
            d = ImageDraw.Draw(im)
            cx, cy = w // 2, h // 2
            for i in range(0, max(w, h), max(4, min(w, h) // 15)):
                d.ellipse((cx - i, cy - i, cx + i, cy + i), outline=tuple(min(255, c + 40) for c in rgb), width=max(1, min(w, h) // 120))
            # a frame and a cross: stretching or a wrong crop shows at once
            d.rectangle((0, 0, w - 1, h - 1), outline=(255, 255, 255), width=max(2, min(w, h) // 40))
            d.line((cx, 0, cx, h), fill=(255, 220, 0), width=max(1, min(w, h) // 90))
            d.line((0, cy, w, cy), fill=(255, 220, 0), width=max(1, min(w, h) // 90))
            d.text((max(4, cx - 40), max(4, cy + 8)), text, fill=(255, 255, 255))
            if shape == 'png':
                im.save(path, 'PNG')
            else:
                im.save(path, 'JPEG', quality=85, progressive=shape in ('wide', 'huge'))
        except ImportError:
            open(path, 'wb').write(b'')

    # ---- manifest ----
    def wanted(self):
        st = self.settings
        order, why = [], {}
        if st.get('mode') == 'off':
            return [], [], {}, 0

        def add(k, w):
            if k in self.songs:
                if k not in why:
                    order.append(k)
                    why[k] = []
                why[k].append(w)
        mode = st.get('mode', 'liked')
        if mode == 'liked' and st.get('liked'):
            for k in self.likes:
                add(k, 'liked')
        if mode == 'liked':
            for pk in st.get('playlists', []):
                for k in self.playlists.get(pk, {}).get('songs', []):
                    add(k, pk)
        for k in st.get('picks', []):
            for sk in self.songs:
                if k in (sk, self.songs[sk]['albumKey'], self.songs[sk]['artistKey']):
                    add(sk, 'pick')
        if mode == 'everything':
            for k in sorted(self.songs, key=lambda k: -self.songs[k]['plays']):
                add(k, 'everything')
        cap = st.get('capBytes') or 0
        files, skips, total = [], [], 0
        for k in order:
            size = self.files[k][1]
            if cap and total + size > cap:
                skips.append(k)
                continue
            total += size
            files.append(k)
        return files, skips, why, total

    def path_for(self, key):
        s = self.songs[key]

        def clean(x):
            return ''.join('_' if c in '<>:"/\\|?*' else c for c in x).strip(' .')[:80] or '_'
        return '%s/%s/%s/%02d %s.mp3' % (self.settings.get('folder') or 'Cadence', clean(s['albumArtist']), clean(s['album']), s['track'], clean(s['title']))

    def folder_parts(self):
        return len((self.settings.get('folder') or 'Cadence').split('/'))

    def manifest_etag(self):
        files, skips, why, total = self.wanted()
        h = hashlib.sha1(json.dumps([files, skips, self.manifest_rev, sorted(self.settings.items(), key=str)], default=str).encode()).hexdigest()[:10]
        return '"m-%s"' % h

    def push(self, dev, event, data):
        data = dict(data, now=now_ms())
        for q in list(self.live.get(dev, [])):
            q.put((event, data))


S = None


class H(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, fmt, *args):
        if os.environ.get('MOCK_QUIET') != '1':
            sys.stderr.write('mock: %s %s\n' % (self.command, self.path))

    def send_json(self, code, obj, headers=None):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Connection', 'close')
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if self.command != 'HEAD':
            self.wfile.write(body)

    def err(self, code, c, detail):
        self.send_json(code, {'detail': detail, 'code': c})

    def body(self):
        n = int(self.headers.get('Content-Length') or 0)
        raw = self.rfile.read(n) if n else b''
        if self.headers.get('Content-Type', '').startswith('application/json'):
            try:
                return json.loads(raw or b'{}')
            except ValueError:
                return None
        return raw

    def device(self):
        auth = self.headers.get('Authorization', '')
        tok = auth[7:] if auth.startswith('Bearer ') else ''
        with LOCK:
            return S.tokens.get(tok)

    def ndjson(self, lines, etag=None):
        body = ''.join(json.dumps(l, separators=(',', ':')) + '\n' for l in lines).encode()
        self.send_response(200)
        self.send_header('Content-Type', 'application/x-ndjson')
        self.send_header('Content-Length', str(len(body)))
        if etag:
            self.send_header('ETag', etag)
        self.send_header('Connection', 'close')
        self.end_headers()
        self.wfile.write(body)

    def do_HEAD(self):
        self.do_GET()

    def do_DELETE(self):
        self.route('DELETE')

    def do_PUT(self):
        self.route('PUT')

    def do_POST(self):
        self.route('POST')

    def do_GET(self):
        self.route('GET')

    def route(self, m):
        u = urlparse(self.path)
        p, q = u.path, parse_qs(u.query)
        try:
            if p.startswith('/mock/'):
                return self.mock(m, p)
            if not p.startswith(API + '/'):
                return self.err(404, 'not_found', 'Not found.')
            p = p[len(API):]
            with LOCK:
                if S.throttle > 0 and p not in ('/live',):
                    S.throttle -= 1
                    S.log['throttled'].append(p)
                    return self.send_json(429, {'detail': 'Too many requests.', 'code': 'too_many'}, {'Retry-After': S.retry_after})
            if p == '/link/start' and m == 'POST':
                return self.link_start()
            if p == '/link/poll' and m == 'POST':
                return self.link_poll()
            dev = self.device()
            if dev is None:
                return self.send_json(401, {'detail': 'This device is not linked.', 'code': 'device_unlinked', 'server': 'cadence'})
            if p == '/hello':
                if m == 'POST':
                    b = self.body() or {}
                    with LOCK:
                        S.log['descriptions'].append(b)
                        S.devices[dev]['description'] = b
                return self.hello(dev)
            if p == '/token/rotate' and m == 'POST':
                return self.send_json(200, {'token': self.issue('x')['token'], 'now': now_ms()})
            if p.startswith('/lists/'):
                return self.lists(unquote(p[7:]))
            if p.startswith('/sync/playlists/'):
                return self.m3u8(unquote(p[16:]))
            if p == '/self' and m == 'DELETE':
                with LOCK:
                    for t in [t for t, d in S.tokens.items() if d == dev]:
                        del S.tokens[t]
                self.send_response(204); self.send_header('Content-Length', '0'); self.end_headers(); return
            if p == '/library/changes':
                return self.changes(q)
            if p.startswith('/art/'):
                return self.art(unquote(p[5:]))
            if p.startswith('/songs/') and p.endswith('/audio'):
                return self.audio(unquote(p[7:-6]), q, dev)
            if p == '/songs/prepare':
                with LOCK:
                    S.log['prepares'].append(self.body())
                return self.send_json(202, {'queued': 3})
            if p == '/sync/settings':
                if m == 'PUT':
                    b = self.body() or {}
                    with LOCK:
                        S.settings.update(b.get('sync') or {})
                return self.send_json(200, {'sync': S.settings, 'audio': S.audio, 'manifestEtag': S.manifest_etag()})
            if p == '/sync/picks' and m == 'POST':
                b = self.body() or {}
                with LOCK:
                    picks = [k for k in S.settings['picks'] if k not in (b.get('remove') or [])]
                    picks += [k for k in (b.get('add') or []) if k not in picks]
                    S.settings['picks'] = picks
                return self.send_json(200, {'picks': S.settings['picks'], 'manifestEtag': S.manifest_etag()})
            if p == '/sync/manifest':
                return self.manifest()
            if p == '/sync/report' and m == 'POST':
                with LOCK:
                    S.log['reports'].append(self.body())
                return self.no_content()
            if p == '/live':
                return self.live(dev)
            if p == '/state' and m == 'POST':
                b = self.body()
                with LOCK:
                    S.log['states'].append(b)
                if not S.live.get(dev):
                    return self.err(409, 'live_closed', 'The live stream is not connected.')
                st = (b or {}).get('state') or {}
                q = st.get('queue') or []
                cur = q[st.get('index') or 0] if 0 <= (st.get('index') or 0) < len(q) else {}
                ch = cur.get('coverHash')
                if S.discord.get('show') and ch and ch not in S.cover_hashes:
                    return self.send_json(200, {'coverMissing': ch})   # 7.3: the presence needs that cover
                return self.no_content()
            if p == '/ack' and m == 'POST':
                with LOCK:
                    S.log['acks'].append(self.body())
                return self.no_content()
            if p == '/plays' and m == 'POST':
                b = self.body() or {}
                plays = b.get('plays') or []
                with LOCK:
                    seen = {x['id'] for x in S.log['plays']}
                    for pl in plays:
                        if pl.get('id') not in seen:
                            S.log['plays'].append(pl)
                return self.send_json(200, {'saved': len(plays), 'now': now_ms()})
            if p == '/cover' and m == 'POST':
                raw = self.body()
                h = hashlib.sha256(raw if isinstance(raw, bytes) else b'').hexdigest()
                if not isinstance(raw, bytes) or not raw or len(raw) > 256 * 1024:
                    return self.err(413, 'too_big', 'The cover is too big.')
                with LOCK:
                    S.log['covers'].append(h)
                    S.cover_hashes.add(h)
                return self.send_json(200, {'hash': h})
            return self.err(404, 'not_found', 'Not found.')
        except (BrokenPipeError, ConnectionResetError):
            pass

    # ---- linking ----
    def link_start(self):
        b = self.body() or {}
        code = secrets.token_urlsafe(32)
        alpha = 'BCDFGHJKLMNPQRSTVWXZ23456789'
        uc = ''.join(secrets.choice(alpha) for _ in range(8))
        with LOCK:
            S.links[code] = {'userCode': uc, 'approved': False, 'expires': time.time() + 600, 'polls': 0,
                             'name': b.get('name') or 'My device', 'description': b}
            S.log['descriptions'].append(b)
        host = self.headers.get('Host', '127.0.0.1')
        self.send_json(200, {'deviceCode': code, 'userCode': uc[:4] + '-' + uc[4:], 'verifyUrl': 'http://%s/settings/devices?code=%s' % (host, uc),
                             'expiresIn': 600, 'interval': 2, 'now': now_ms()})

    def issue(self, name, description=None):
        tok = 'ld_' + secrets.token_urlsafe(32)
        with LOCK:
            dev = S.next_dev
            S.next_dev += 1
            S.tokens[tok] = dev
            S.devices[dev] = {'name': name, 'settings': {}, 'description': description or {}}
        return {'token': tok, 'device': {'id': dev, 'name': name}, 'account': {'name': 'Beedy', 'hash': '3f9a1c0e'}, 'now': now_ms()}

    def link_poll(self):
        b = self.body() or {}
        with LOCK:
            l = S.links.get(b.get('deviceCode'))
            if not l:
                return self.err(400, 'expired_token', 'This code expired.')
            l['polls'] += 1
            if S.auto_approve and l['polls'] >= 2:
                l['approved'] = True
            if not l['approved']:
                return self.err(400, 'authorization_pending', 'Waiting for approval.')
            del S.links[b.get('deviceCode')]
        self.send_json(200, self.issue(l['name'], l.get('description')))

    def no_content(self):
        self.send_response(204)
        self.send_header('Content-Length', '0')
        self.send_header('Connection', 'close')
        self.end_headers()

    def lists(self, key):
        with LOCK:
            l = {'name': 'Liked songs', 'songs': S.likes} if key == 'liked' else S.playlists.get(key)
            if not l:
                return self.err(404, 'list_missing', 'This playlist is not here.')
            lines = [{'t': 'head', 'key': key, 'name': l['name'], 'count': len(l['songs'])}]
            lines += [{'t': 'item', 'key': k} for k in l['songs']]
            lines.append({'t': 'end'})
        self.ndjson(lines)

    def m3u8(self, key):
        with LOCK:
            files = S.wanted()[0]
            l = {'name': 'Liked songs', 'songs': S.likes} if key == 'liked' else S.playlists.get(key)
            if not l:
                return self.err(404, 'list_missing', 'This playlist is not here.')
            out = '#EXTM3U\n'
            for k in l['songs']:
                if k in files:
                    s = S.songs[k]
                    out += '#EXTINF:%d,%s - %s\n../%s\n' % (s['dur'], s['artist'], s['title'], S.path_for(k).split('/', S.folder_parts())[-1])
        body = out.encode()
        self.send_response(200)
        self.send_header('Content-Type', 'audio/x-mpegurl; charset=utf-8')
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Connection', 'close')
        self.end_headers()
        self.wfile.write(body)

    def hello(self, dev):
        with LOCK:
            d = S.devices[dev]
            icon = (d.get('description') or {}).get('icon') or 'devices_other'
            self.send_json(200, {
                'api': 1, 'minClient': 1, 'now': now_ms(), 'server': {'name': 'Cadence', 'revision': 'mock'},
                'device': {'id': dev, 'name': d['name'], 'icon': icon}, 'account': {'name': 'Beedy', 'hash': '3f9a1c0e'},
                'settings': {'sync': S.settings, 'audio': S.audio, 'remote': S.remote, 'discord': S.discord},
                'libraryCursor': 'v1.%d' % S.seq, 'manifestEtag': S.manifest_etag(), 'rotate': False,
                'discordLinked': True, 'limits': {'playsBatch': 100, 'pageMax': 500}})

    def changes(self, q):
        cur = (q.get('cursor') or [''])[0]
        limit = max(1, min(500, int((q.get('limit') or ['500'])[0])))
        since = 0
        if cur:
            if not cur.startswith('v1.'):
                return self.err(410, 'cursor_expired', 'Start again.')
            since = int(cur[3:])
        with LOCK:
            recs = sorted(((seq, k, r) for k, (seq, r) in S.items.items() if seq > since), key=lambda x: x[0])
            more = len(recs) > limit
            recs = recs[:limit]
            lines = []
            for seq, (kind, key), r in recs:
                lines.append(r if r is not None else {'t': 'del', 'seq': seq, 'kind': kind, 'key': key})
            last = recs[-1][0] if recs else since
            lines.append({'t': 'page', 'cursor': 'v1.%d' % last, 'more': more, 'total': len(S.songs), 'now': now_ms()})
        self.ndjson(lines)

    def art(self, ref):
        path = S.art_files.get(ref)
        if not path or not os.path.exists(path):
            return self.err(404, 'not_found', 'No such cover.')
        data = open(path, 'rb').read()
        self.send_response(200)
        self.send_header('Content-Type', 'image/jpeg')
        self.send_header('Content-Length', str(len(data)))
        self.send_header('Cache-Control', 'private, max-age=31536000, immutable')
        self.send_header('Connection', 'close')
        self.end_headers()
        if self.command != 'HEAD':
            self.wfile.write(data)

    def audio(self, key, q, dev):
        with LOCK:
            f = S.files.get(key)
            S.log['audio'].append({'key': key, 'method': self.command, 'range': self.headers.get('Range'), 'profile': (q.get('profile') or [''])[0]})
        if not f:
            return self.err(404, 'song_gone', 'This song is no longer in Cadence.')
        path, size, digest, hexd = f
        etag = '"%s"' % hexd[:16]
        rng = self.headers.get('Range')
        ir = self.headers.get('If-Range')
        start, end, code = 0, size - 1, 200
        if rng and rng.startswith('bytes=') and (not ir or ir == etag):
            a, _, b = rng[6:].partition('-')
            start = int(a or 0)
            if b:
                end = min(int(b), size - 1)
            if start >= size:
                self.send_response(416)
                self.send_header('Content-Range', 'bytes */%d' % size)
                self.send_header('Content-Length', '0')
                self.send_header('Connection', 'close')
                self.end_headers()
                return
            code = 206
        self.send_response(code)
        self.send_header('Content-Type', 'audio/mpeg')
        self.send_header('Accept-Ranges', 'bytes')
        self.send_header('Content-Length', str(end - start + 1))
        if code == 206:
            self.send_header('Content-Range', 'bytes %d-%d/%d' % (start, end, size))
        self.send_header('ETag', etag)
        self.send_header('Repr-Digest', 'sha-256=:%s:' % digest)
        self.send_header('X-Cadence-Rev', 'r-%s' % hexd[:8])
        self.send_header('Connection', 'close')
        self.end_headers()
        if self.command == 'HEAD':
            return
        slow = float(os.environ.get('MOCK_SLOW', '0'))
        rate = RATE[0] * 1024          # --rate: bytes a second, like a slow Wi-Fi
        t0, sent = time.monotonic(), 0
        with open(path, 'rb') as fh:
            fh.seek(start)
            left = end - start + 1
            while left > 0:
                chunk = fh.read(min(16384, left))
                if not chunk:
                    break
                try:
                    self.wfile.write(chunk)
                except (BrokenPipeError, ConnectionResetError):
                    return
                left -= len(chunk)
                sent += len(chunk)
                if slow:
                    time.sleep(slow)
                if rate:
                    ahead = sent / rate - (time.monotonic() - t0)
                    if ahead > 0:
                        time.sleep(ahead)

    def manifest(self):
        with LOCK:
            et = S.manifest_etag()
            if self.headers.get('If-None-Match') == et:
                self.send_response(304)
                self.send_header('ETag', et)
                self.send_header('Content-Length', '0')
                self.send_header('Connection', 'close')
                self.end_headers()
                return
            files, skips, why, total = S.wanted()
            lines = [{'t': 'head', 'etag': et, 'mode': S.settings.get('mode', 'liked'), 'profile': 'sync',
                      'folder': S.settings.get('folder') or 'Cadence', 'count': len(files), 'bytes': total,
                      'capBytes': S.settings.get('capBytes') or 0, 'skipped': len(skips), 'now': now_ms()}]
            covers = {}
            for k in files:
                s = S.songs[k]
                path = S.path_for(k)
                cover = path.rsplit('/', 1)[0] + '/cover.jpg'
                covers[cover] = s['art']
                lines.append({'t': 'file', 'key': k, 'rev': 'r-%s' % S.files[k][3][:8], 'path': path, 'fmt': 'mp3',
                              'size': S.files[k][1], 'sizeExact': True, 'sha256': S.files[k][3],
                              'dur': s['dur'], 'cover': cover, 'why': why[k]})
            for cpath, art in covers.items():
                lines.append({'t': 'cover', 'path': cpath, 'art': art})
            kept = (['liked'] if S.settings.get('liked') else []) + S.settings.get('playlists', []) if S.settings.get('mode') == 'liked' else []
            for pk in kept:
                pl = {'name': 'Liked songs', 'songs': S.likes} if pk == 'liked' else S.playlists.get(pk)
                if pl:
                    lines.append({'t': 'playlist', 'key': pk, 'name': pl['name'], 'path': '%s/Playlists/%s.m3u8' % (S.settings.get('folder') or 'Cadence', pl['name']),
                                  'rev': 'p-x', 'count': len([k for k in pl['songs'] if k in files])})
            for k in skips:
                lines.append({'t': 'skip', 'key': k, 'reason': 'cap'})
            lines.append({'t': 'end', 'count': len(files)})
        self.ndjson(lines, et)

    def live(self, dev):
        q = queue.Queue()
        with LOCK:
            S.live.setdefault(dev, []).append(q)
        self.send_response(200)
        self.send_header('Content-Type', 'text/event-stream')
        self.send_header('Cache-Control', 'no-cache')
        self.send_header('Connection', 'close')
        self.end_headers()
        ping = float(os.environ.get('MOCK_PING', '25'))
        try:
            self.wfile.write(b'retry: 1000\n\n')
            self.wfile.write(('event: hello\ndata: %s\n\n' % json.dumps({'now': now_ms(), 'tab': 'device-%d' % dev, 'devices': []})).encode())
            self.wfile.flush()
            while True:
                try:
                    ev, data = q.get(timeout=ping)
                except queue.Empty:
                    self.wfile.write(b': ping\n\n')
                    self.wfile.flush()
                    continue
                self.wfile.write(('event: %s\ndata: %s\n\n' % (ev, json.dumps(data))).encode())
                self.wfile.flush()
                if ev == 'unlinked':
                    break
        except (BrokenPipeError, ConnectionResetError, OSError):
            pass
        finally:
            with LOCK:
                if q in S.live.get(dev, []):
                    S.live[dev].remove(q)
        self.close_connection = True

    # ---- control ----
    def mock(self, m, p):
        if p == '/mock/log':
            with LOCK:
                return self.send_json(200, dict(S.log, live=sum(len(v) for v in S.live.values()), devices=len(S.tokens),
                                                links=[l['userCode'] for l in S.links.values()]))
        b = self.body() if m == 'POST' else {}
        if p == '/mock/approve':
            with LOCK:
                for l in S.links.values():
                    l['approved'] = True
            return self.send_json(200, {'ok': True})
        if p == '/mock/command':
            with LOCK:
                S.cmd_n += 1
                cmd = dict(b or {}, id='c%d' % S.cmd_n, by='mock')
                for dev in list(S.live):
                    S.push(dev, 'command', cmd)
            return self.send_json(200, {'ok': True, 'id': cmd['id'], 'live': sum(len(v) for v in S.live.values())})
        if p == '/mock/revoke':
            with LOCK:
                for dev in list(S.live):
                    S.push(dev, 'unlinked', {})
                S.tokens.clear()
            return self.send_json(200, {'ok': True})
        if p == '/mock/settings':
            with LOCK:
                S.settings.update(b or {})
                for dev in list(S.live):
                    S.push(dev, 'sync', {'manifestEtag': S.manifest_etag()})
            return self.send_json(200, {'sync': S.settings})
        if p == '/mock/throttle':
            with LOCK:
                S.throttle = int((b or {}).get('n', 1))
                S.retry_after = str((b or {}).get('retryAfter', 5))
            return self.send_json(200, {'ok': True})
        if p == '/mock/discord':
            with LOCK:
                S.discord.update(b or {})
            return self.send_json(200, {'discord': S.discord})
        if p == '/mock/delete':
            with LOCK:
                key = (b or {}).get('key')
                if key in S.songs:
                    del S.songs[key]
                    S.likes = [k for k in S.likes if k != key]
                    S.bump('song', key, None)
                    for pl in S.playlists.values():
                        if key in pl['songs']:
                            pl['songs'] = [k for k in pl['songs'] if k != key]
                            S.bump_list(pl)
                    for dev in list(S.live):
                        S.push(dev, 'library', {'cursor': 'v1.%d' % S.seq})
            return self.send_json(200, {'ok': True})
        self.err(404, 'not_found', 'Not found.')


def main():
    global S
    ap = argparse.ArgumentParser()
    ap.add_argument('--port', type=int, default=8099)
    ap.add_argument('--auto-approve', action='store_true')
    ap.add_argument('--songs', type=int, default=14)
    ap.add_argument('--secs', type=int, default=20, help='length of each song')
    ap.add_argument('--extra', type=int, default=0, help='a large library: this many more songs, for the long lists')
    ap.add_argument('--kbps', type=int, default=128, help="the songs' MP3 bitrate")
    ap.add_argument('--rate', type=int, default=0, help='audio download speed in KB/s (0 = as fast as it goes)')
    ap.add_argument('--token', default='', help='a device token that is already linked (device 7), for scripted tests')
    a = ap.parse_args()
    global KBPS
    KBPS = a.kbps
    RATE[0] = a.rate
    S = State(a.songs, a.auto_approve, a.secs, a.extra)
    if a.token:
        S.tokens[a.token] = 7
        S.devices[7] = {'name': 'Snowsky Disc', 'settings': {}, 'description': {}}
        S.next_dev = 8
    srv = ThreadingHTTPServer(('127.0.0.1', a.port), H)
    srv.daemon_threads = True
    print('cadence mock on http://127.0.0.1:%d (%d songs)' % (a.port, len(S.songs)), flush=True)
    srv.serve_forever()


if __name__ == '__main__':
    main()
