# Host preview

Runs the real diskOS UI (`main.c` and every screen, the same sources `mq_ui` is built from) on an x86-64 Linux PC,
in a 360 x 360 SDL2 window with the Disc's round glass, or headless to a PNG. Nothing here is part of the device
build: the device `Makefile` only gained three targets that call `preview/preview.mk`, and every output goes to
`ui/out/preview/`.

Needs: `gcc`, `g++`, `make`, `python3` with Pillow, `ffmpeg`, SDL2 and zlib development files.

```sh
make -C ui preview                         # build (first time: about 1 minute)
make -C ui preview-run                     # open the window at Home
make -C ui preview-run SCREEN=nowplaying   # or library, settings, quick, eq, lyrics, upnext...
make -C ui preview-shots SHOTS=/tmp/shots PREFIX=default SCREENS="home nowplaying"
DISKOS_PREVIEW_CONF="theme_preset=1" make -C ui preview-shots ...   # any diskos.conf key, e.g. the theme
```

The theme is the `theme_preset` key: 0 is the default (halo), 8 is Material (the owner's kit design rules,
`theme_kit_m3e.c`); add `theme_variant=1` for the light palette. Separate several keys with `;`
(`DISKOS_PREVIEW_CONF="theme_preset=8;m3_seed=10"`). Material's own keys: `m3_seed` (0 to 9 = the kit's seeds Violet,
Teal, Blue, Rose, Green, Orange, Red, Indigo, Olive, Slate; 2 = Blue, the default; 10 = from the cover). Cover only
is the chip at the top right of Now Playing (`DISKOS_PREVIEW_INPUT="3000 tap 257 80"`; a tap on the cover brings the
page back); `work_mode=0..4` sets the play order its chip shows (In order, Shuffle, Repeat One, Repeat All, Single). `DISKOS_M3E_FRAMETIME=1` (or Debug Mode on the Disc) shows a small cost chip: on Now Playing the area LVGL
repaints per redraw (px), its time and the backdrop's build time; in Cover only the rotation and redraw per frame. Both
are also logged every 3 s (`m3e np:` / `m3e cover-only:` in the boot log). Keys given this way stay in the sandbox's
`diskos.conf` until changed. `docs/assets/m3e/` has screenshots made this way (`DISKOS_PREVIEW_TRACK=8` is the long
title, `9` the song without a cover).

| Input | Disc |
|---|---|
| Mouse (left button) | Touch |
| Up / Down (or + / -) | Volume keys |
| Space or Enter | Play/pause key |
| Right / Left | Next / previous (the play key's double / triple press) |
| P | Power key (screen off and on) |
| Backspace or Esc, Home | Back, Home (preview extras) |
| F12 | Save the screen as `diskos-preview-<time>.png` in the current folder |

Environment: `DISKOS_PREVIEW_HEADLESS=1` (no window), `DISKOS_PREVIEW_SHOT=<png>` and `DISKOS_PREVIEW_SHOT_MS`
(write the screen after that many ms, default 3500, then exit), `DISKOS_PREVIEW_INPUT="2600 tap 180 300; 3000 drag
300 180 60 180; 4000 hold 180 330 800"` (scripted touches; hold = press for that many ms), `DISKOS_PREVIEW_ZOOM` (window scale, default 2), `DISKOS_PREVIEW_TRACK`,
`DISKOS_PREVIEW_POS_MS`, `DISKOS_PREVIEW_PAUSED=1` (the fake player's start state), `DISKOS_PREVIEW_QUIET=1`.
`DISKOS_PREVIEW_SHOTS="5000 a.png; 9000 b.png"` writes several screens in one run (it exits after the last), and
`DISKOS_PREVIEW_INPUT` also takes `hold X Y` (a long press) and `key C 0` (the fake player's key with that character code: 112 play/pause, 119 screen off/on, 110 next). The play/pause key also reaches the UI's own key reader, as on the Disc (the stock player and the UI both read
the button). `DISKOS_PREVIEW_START_MS` holds the position frames for that many ms after each play, next or previous
(the Disc's stock player takes about 2 s to decode a large embedded cover before `[START]`), and
`DISKOS_PREVIEW_0657_MS` makes a `0657` work-mode frame sent while a song is loaded take that long (about 1100 ms on
the Disc) (`DISKOS_PREVIEW_IDLE=1` starts the fake player with nothing loaded, as after a stop: a play then goes out after
the 0666/0657 preamble): with them the play button's loader and the `play: first audio X ms after the tap` log can be seen. `DISKOS_PREVIEW_NET=1` lets the UI open TCP connections
to 127.0.0.1 only (anything else stays blocked) and stands in for Wi-Fi, for Cadence against `tools/cadence_mock.py`
or a local Cadence server. A first argument opens a screen: `cadence`, or `cadence:` plus `link`, `sync`, `settings`,
`songs`, `albums`, `liked` or `playlists`.
The UI's log is `ui/out/preview/root/usr/data/diskos_boot.log`, as on the Disc.
`DISKOS_PREVIEW_HEADERS=1` logs where the page header sits (`[hdr]` Back and title boxes, the first row under them) with the screenshot;
`DISKOS_PREVIEW_FRAMELOG=1` logs every redraw (`[frame] t=<ms> render=<ms> px=<pixels flushed>`) to that log;
`DISKOS_PREVIEW_GLYPHS=1` logs, with each screenshot, every one-icon button's box (`[glyph] cp=E3A1 box=x1,y1,x2,y2
fg= bg= self=`): `tools/glyph_centre.py shot.png diskos_boot.log --crop-dir DIR --prefix NAME` then prints how far
each icon's ink sits from its button's centre (ink box centre and weighted centroid, px) and writes 8x crops with the
centre marked (`docs/assets/cadence/centring/`). A `drag` step takes a fifth number, its duration in ms (default 300):
`3000 drag 180 300 180 80 120` is a fling. With `DISKOS_M3E_FRAMETIME=1` each list scroll logs one `scroll:` line
(frames, fps, longest gap, redraw time and area, loop passes); `DISKOS_SCROLL_FAST=0` keeps the old 33 ms tick while a
list moves, for an A/B. The `scroll:` line ends with the drag's lag (finger travel minus content travel per read,
away from the list's ends: `drag lag max N px, mean M px over K reads (caught up C px)`); `DISKOS_SCROLL_FOLLOW=0`
turns off the catch-up of the travel LVGL drops before a scroll starts, for an A/B.
Bluetooth DAC without a phone: `DISKOS_PREVIEW_BTSINK=1` stands for the source switch, and `preview/fakedbus/`
replays a phone (build `gcc -O1 -o fakedbus preview/fakedbus/fakedbus.c`, copy it to
`out/preview/root/usr/bin/dbus-send` and `.../dbus-monitor`, run with `FAKEDBUS_DIR=$PWD/preview/fakedbus`): the
player paused on a song while the A2DP transport is active, then playing at 11 s. Now Playing shows the song paused,
"Phone audio" after 5 s, then the song again (`docs/assets/cadence/bluetooth-dac-*.png`); the calls the UI makes
(Pause, Next...) go to `preview/fakedbus/calls.log`.
`mq_ui-preview search:<text>` opens Search with that query's results; `mq_ui-preview ota` taps the Update diskOS row (with `usr/data/updates/pending/ready` and `etc/diskos-ota/*` in the sandbox: "Update ready" > Install), `mq_ui-preview about` opens Device Info; `mq_ui-preview beam:1` the Beam picker searching (`DISKOS_PREVIEW_BEAM_PHASE=1`: connecting to "Living Room"). Japanese, Chinese and Korean beyond the
built-in subset come from the Disc's stock `SourceHanSans-Regular.ttc` (four faces SC, TC, JP, KR, TrueType outlines;
the UI's FreeType has no CFF): to see them, put such a file at
`ui/out/preview/root/usr/project/config/fonts/SourceHanSans-Regular.ttc` (the `material-cjk-*` shots used Noto Sans
CJK's four faces, cut to the sample songs' characters and converted to TrueType outlines with fontTools).

## How it is put together

- `display.c` replaces `fb_pan.c`: same partial rendering into 60-row bands, copied into a 360 x 360 frame that is
  shown in the SDL window (outside the circle is masked) or written to a PNG (outside the circle is transparent).
  The window is a small SDL2 backend of its own rather than LVGL's SDL driver, so the frame, the round mask and the
  screenshots are exactly what the device flush produces.
- `fake_player.c` stands in for the stock `mq_player` on the same POSIX message queues (`/ui`, `/player`) and frame
  protocol (`docs/COMMAND_MAP.md`): a2 state and song JSON, a103 position, a714 volume, a607 mode; it answers play
  list, play/pause/next/previous, seek, love, volume. No audio plays.
- `host_shim.c` is linked with `-Wl,--wrap` so every absolute path lands in the sandbox (`ui/out/preview/root`), only
  files inside the sandbox can be executed, `system()`/`popen()` start nothing, sockets are refused (no Wi-Fi, weather,
  Cast or AirPlay traffic), `kill()` reaches only the preview's own children, and mount/reboot/clock changes are refused.
  The preview never touches `/dev`, `/sys`, `/usr/data` or USB devices on the PC.
- `mksandbox.py` makes the sandbox: a V2.57 Disc with the card mounted and forty-two short silent songs (FLAC and MP3; the edge cases: a long title, songs and albums without a cover, a fourteen-track album whose title and artist are too long for any line, Japanese, Chinese, Korean, mixed Latin/Japanese, Hebrew and Hindi tags)
  with generated covers, all made locally. The UI's own scanner indexes them into `song.db`, and the preview build of
  `diskos-artdec` decodes their covers, as on the Disc.
- `fake_sh.c` is the sandbox's `/bin/sh`: it runs nothing and only answers the boot check on the player's
  `sysconfig.db`, which the sandbox does not have.
