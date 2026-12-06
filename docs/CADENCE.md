# Cadence on the Disc: protocol spec (draft 1)

> **Status.** This draft is superseded: the protocol's source of truth is Cadence's `docs/linked-devices.md`
> (protocol 1, the generic linked-device API under `/api/device/v1`, which replaced the Disc-only `/api/disc/v1` of
> `docs/disc.md`; its section 14 lists the Disc's own choices). The client is built on the `cadence-app` branch: see
> [Built](#built-the-disc-client) at the end for what it does and how it was tested. Where this draft and
> linked-devices.md differ (paths, `ld_` tokens, no PIN, `mode: "off"`, the index columns, and others),
> linked-devices.md wins.

This document specifies how a FiiO Snowsky Disc running diskOS (`mq_ui`, C/LVGL in `ui/`, driving
the stock `mq_player` over POSIX mqueue IPC) talks to **Cadence**, the owner's self-hosted music
server (Express 5 + Vue 3, TypeScript; songs from Google Drive, Telegram, Nextcloud, Navidrome and
songs added in the app).

It is a spec only: no code exists yet on either side. Every endpoint below is marked **REUSED**
(exists in Cadence today, path and file cited), **EXTENDED** (exists, needs a small change) or
**NEW** (must be added to Cadence later). Facts not checked against source are marked
**unverified**.

Paths starting with `server/` or `web/` or `docs/` in Cadence context refer to the Cadence repo
(`/home/beedy/Documents/Projects/cadence`). Paths starting with `ui/` refer to this repo.

---

## 1. Requirements (owner decisions)

| # | Requirement |
|---|---|
| R1 | The Disc talks **only** to Cadence. Cadence reads the sources (Drive, Telegram, Navidrome, Nextcloud) and transcodes with ffmpeg on the server. |
| R2 | **Stream** songs from Cadence. |
| R3 | **Sync** songs to the microSD card for offline listening, in a mode the user picks: (a) liked songs + playlists marked "Keep on Disc", (b) the whole library under a size cap, (c) songs picked by hand. |
| R4 | **Remote control**: the Cadence web app sees the Disc as a device and can send play, pause, next, previous, seek, volume and "play this". |
| R5 | **Play reporting**: plays on the Disc go into Cadence's own play history (`/api/history`). Cadence has no Last.fm scrobbling any more; "scrobble" here means Cadence's history only. |
| R6 | Fit the hardware: 2.4 GHz-only Wi-Fi (BCM43438), Ingenic X2000 MIPS32 CPU, Linux 4.4, 117.5 MiB RAM (`docs/HARDWARE.md`), 360x360 round screen, Wi-Fi often off, RTC clock possibly wrong after battery drain. |
| R7 | **Discord Rich Presence** from the Disc, through Cadence only: the Disc never talks to Discord. It sends its now-playing state to Cadence on the same live channel as remote control, and Cadence drives the presence exactly as it does for the web app. A per-Disc "Show on Discord" switch. Offline means no presence (plays still queue). |

---

## 2. What exists today

### 2.1 Cadence (read from source)

| Topic | What Cadence does today | Where |
|---|---|---|
| Accounts | BlackLight SSO, session cookie; `AUTH=none` for local dev. Kit error answers are `{ detail, code? }`. | `server/src/index.ts`, `README.md` |
| Device tokens | The Android bridge: the web makes a one-time code (24 random bytes, 5 min, single use, in memory), the app trades it at `POST /api/android/link` for a long-lived bearer token `cd_<32 bytes base64url>`. Only the token's SHA-256 is stored (`android_devices`: id, sub, token_hash, name, created, last_used). `requireDevice` checks `Authorization: Bearer`, re-checks the account allowlist, bumps `last_used` at most once a minute, answers 401 `{ code: "device_unlinked" }`. Unlink = row deleted. No rotation. | `server/src/android/devices.ts`, `android/routes.ts` |
| Personal API tokens | Kit tokens with scopes; only `playlists:read` exists (Beacon). | `server/src/index.ts` (`tokens`, `scoped`) |
| Song identity | `"<source>:<id>"` everywhere (likes key, history key, live queue). Sources: `added` (id = 12-char base64url, `randomBytes(9)`), `drive` (Drive file id), `telegram` (message id), `nextcloud` (base64url of the path), `navidrome` (Subsonic id), `device` / `local` (only on one browser). | `routes/likes.ts` (`likeKey`), `songs/store.ts`, `web/src/lib/homeData.ts` (`stableKey`) |
| Library | There is **no server-side merged library**. The browser merges `/api/songs`, `/api/drive/tracks`, `/api/telegram/tracks`, `/api/files/tracks`, `/api/navidrome/songs` and dedupes (same id, or same title, artist and length). Lists are cached server-side (`sources/listCache.ts`) and ETag'd. Telegram lists 200 files at most, Navidrome 5000 at most. Drive files are listed with `artist: "On Google Drive"`, `duration: 0` (no tags server-side). | `docs/library.md`, `sources/*.ts`, `storage/savedMusic.ts` |
| Streaming | Per-source proxies, Range passed through, **no transcoding**: `/api/songs/stream/:id`, `/api/drive/stream/:id`, `/api/telegram/stream/:id`, `/api/files/stream/:id`, `/api/navidrome/stream/:id`. One dispatcher by `(source, id)`: `streamShared()`. Drive/Telegram read ahead into memory: `POST /api/stream/ahead { tracks }` (3 max). | `routes/songs.ts`, `routes/shared.ts`, `routes/ahead.ts` |
| ffmpeg | Present in the server image. Used for cover thumbnails (`mjpeg`, so baseline JPEG), yt-dlp, sound analysis. Not used for audio transcoding. | `songs/art.ts`, `recs/decode.ts` |
| Covers | Kept once per picture hash: `GET /api/songs/art/:hash?s=128|256|512|768` (immutable cache). Navidrome covers via `/api/navidrome/cover/:id`. Collection covers `/api/covers/:kind/:key/art`. | `songs/art.ts`, `routes/songs.ts`, `routes/covers.ts` |
| Likes | `GET /api/likes`, `PUT /api/likes { track }`, `DELETE /api/likes/:key`. Whole track record kept. | `routes/likes.ts` |
| Playlists | Per account, self-contained track records, 2000 tracks max, `updated` timestamp. `GET /api/playlists`, `GET /api/playlists/:id`, edits. Smart playlists are rules evaluated **in the browser** only. | `routes/playlists.ts`, `smart/rules.ts` |
| Play history | `POST /api/history { plays, device }` (500 max per batch, idempotent by play id, a play only grows). Android: `POST /api/android/app/plays { plays }` with the device token, `device: "android"`. Play: `{ id, at, kind, key, track, listened, length }`; `id` matches `^[\w.:-]{6,80}$`; `at` in ms, refused if before 2020-01-01 or more than a day ahead; `listened`/`length` in seconds. `counted` is computed server-side (> 30 s long, heard half or 4 min). Allowed devices: `web`, `phone`, `android`. | `routes/history.ts`, `history/plays.ts`, `history/rule.ts`, `docs/history.md` |
| Live channel | **Server-Sent Events**, not WebSocket: `GET /api/live/stream?tab=&name=&kind=` (`retry: 1000`, comment ping every 25 s, every event carries the server's `now`). `POST /api/live/state`, `/take`, `/send`; `GET /api/live/time` -> `{ now }`. In memory only. Tab kinds: `phone`, `computer`. Commands sent to a tab today: `pause` and `play { state }`. | `routes/live.ts`, `live/hub.ts`, `live/devices.ts`, `docs/devices.md` |
| Cast | Signed, 3-hour sealed addresses `/pub/cast/<token>` for one song, Range passed through. | `routes/cast.ts` |
| Offline (web) | Per-browser "Keep saved": liked songs + chosen playlists, Wi-Fi only, size counted at length x 320 kbps (8 MB unknown), 200 MB kept free, drop only songs it fetched itself, never drop when a list could not be read. | `docs/offline.md` |
| Discord presence | Set **server-side** through Discord headless sessions after a one-time OAuth link (Settings > Discord). The browser posts what plays: `POST /api/discord/presence { title, artist, album, art, coverHash, duration, position, paused }` or `{ clear: true }` -> `{ ok, cover, coverMissing }`. Covers go to Discord as sealed public `/pub/art/<token>` links (`sources/presenceArt.ts`); a cover the server has no copy of is uploaded once with `POST /api/discord/cover` (raw JPEG/PNG/WebP, 256 KB max) -> `{ hash }` (SHA-256 hex, kept in memory a day; `coverMissing: true` asks for it again). The **browser** drives the timing: "Show on Discord" is per browser (localStorage), a 5-minute refresh while playing (sessions last about 20 min), and a clear after a pause grace. `docs/discord.md` says 30 s; `web/src/lib/discord.ts` has `PAUSE_GRACE = 3 * 60_000` (3 min). No presence when Cadence has no public https address (text only). | `docs/discord.md`, `routes/discord.ts`, `sources/discord.ts`, `sources/presenceArt.ts`, `web/src/lib/discord.ts` |
| Body limit | JSON bodies are capped at about 100 kB by the kit (except a few routes). | `server/src/index.ts` (`ownBody` comment) |
| File fingerprint | SHA-256 over size (8 bytes BE) + first MiB + last MiB. | `songs/store.ts` (`hashFile`) |

### 2.2 diskOS (read from source)

| Topic | Fact | Where |
|---|---|---|
| SD card root | `/tmp/sdcard` (mount point checked in `/proc/mounts`) | `ui/system.c`, `ui/system.h` |
| Internal data | `/usr/data` (config `/usr/data/diskos.conf`, Last.fm queue `/usr/data/lastfm.queue`) | `ui/config.c`, `ui/lastfm.c` |
| Library DB | `/usr/data/fiio/db/song.db` (SQLite; `SONG`, `CUSTOM_PLAYLIST`, `PLAYLIST_INFO`, `MY_LOVE`, `MEMORY_PLAY`, diskOS tables). Playlists and favourites are keyed by PATH and survive a rescan. | `ui/scanner.c`, `ui/musicdb.c` |
| Scanner | diskOS's own (`scanner_start()`, worker thread, full walk that rebuilds `SONG`). Stock 0622 scan is a no-op. Dot-directories are not indexed; root `.diskos` is diskOS's cache. | `ui/scanner.h`, `ui/scanner.c` (around line 2166) |
| Indexed formats | mp3, flac, wav, m4a, aac, ogg, opus, oga, ape, aif/aiff, wma, dsf, dff, dts (+ m4b books, cue, SACD iso) | `ui/scanner.c` `is_audio()` |
| Decoder | `mq_player` decodes with libavcodec 58 (ffmpeg). Known issue: some **mono** FLAC, MP3 and Opus files play slowed down; mono Opus to mono Opus can keep the old Now Playing. | `docs/HARDWARE.md` 4.4, `README.md` |
| Playing a path | Play-by-list (`0100`) over song.db lists. A single path is played through the reserved list slot (`mdb_reserved_slot_set(path)`, `LIST_ID -1000`); a path that is **not** in `SONG` gets a bare-path row ("the player only needs PATH to decode"), proven for audiobooks. Seek `0103` (ms), play/pause `0201`, volume `0715` (0..120). | `ui/musicdb.h`, `ui/musicdb.c` (~2007-2030), `docs/COMMAND_MAP.md`, `ui/ipc.h` |
| Playing an HTTP URL | **Unverified and not assumed.** The stock player has DLNA/AirPlay receiver modes (`0657` 0A..0C) that fetch over the network, but those are separate work modes outside diskOS's library UI. No local-mode "play this URL" command is known. | `docs/COMMAND_MAP.md` |
| Playlists | `mdb_playlist_create/add_song/remove_at/rename/delete`; `.m3u/.m3u8` import from the card skips names that already exist; export writes `/tmp/sdcard/<name>.m3u`. | `ui/musicdb.h` |
| Covers | `diskos-artdec` (stb_image): embedded picture from MP3, FLAC, MP4/M4A, WAV, or a sibling `cover.jpg`/`folder.jpg`/...; makes 148 px cover, 42 px thumb, 360 px blurred backdrop. Picture limits: 8 MiB, 4096 px a side. **Ogg/Opus embedded pictures are not read** (not in its input list). | `ui/tools/diskos_artdec.c`, `ui/art.c` |
| TLS | mbedTLS 3.6.7 built in, TLS 1.2 + 1.3 client, X.509 parsing, SNI, ECDHE, AES-GCM, ChaCha20. `MBEDTLS_HAVE_TIME_DATE` is **not** defined, so certificate validity dates are not checked (a wrong clock does not break TLS). `remote_tls.c` uses `VERIFY_NONE` and says "Not for HTTPS". No CA bundle found in the repo. | `ui/third_party/mbedconfig/diskos_mbedtls_config.h`, `ui/remote_tls.c` |
| HTTP today | `wget` child processes (weather, netart, OTA). JSON parsing with `jsmn.h`. | `ui/weather.c`, `ui/netart.c`, `ui/ota.c`, `ui/jsmn.h` |
| Offline queue pattern | Last.fm: one record per line in `/usr/data/lastfm.queue`, rewrite-to-tmp + fsync + rename to pop, 30-60 s backoff, scrobble rule = Cadence's rule (> 30 s, half or 4 min). | `ui/lastfm.c` |
| QR + LAN setup page | Last.fm shows a QR, and can run a transient LAN web page to paste credentials from a phone. | `ui/lastfm.h` |
| Charging | Player reports charging via `aa1f`; battery under `/sys/class/power_supply/cw221X-bat`. | `ui/ipc.h`, `ui/system.c` |
| Clock | Set by hand (Settings > Date & Time, `hwclock -w`); stock V2.57 player may sync time over the network when Automatic Time is on. No NTP in diskOS code. | `ui/datetime.c`, `docs/PRIVACY.md` |

---

## 3. Architecture

```
                         Internet / LAN
  +-----------------------------+            +-------------------------------------------+
  | Snowsky Disc (diskOS)       |   HTTPS    | Cadence server (Express 5, Node 24)       |
  |                             | <--------> |                                           |
  |  mq_ui                      |            |  /api/disc/v1/*   (NEW, bearer token)     |
  |   cadence_net  (mbedTLS     |  REST+SSE  |    link, hello, library, art, audio,      |
  |     HTTP/1.1 client)        |            |    sync, live (SSE), state, plays         |
  |   cadence_sync (worker)     |            |        |            |           |         |
  |   cadence_live (SSE)        |            |        v            v           v         |
  |   cadence_plays (queue)     |            |  live/hub.ts   history/plays  transcode   |
  |   catalog.db (on card)      |            |  (REUSED)      (REUSED)       cache (NEW) |
  |        |                    |            |        |                        |         |
  |        v  mqueue IPC        |            |        v                        v         |
  |  mq_player (stock, ffmpeg)  |            |  web app (Devices dialog,  sources: Drive,|
  |        |                    |            |   Settings > Discs)        Telegram,      |
  |  /tmp/sdcard/Cadence/...    |            |                            Navidrome,     |
  |  /usr/data/cadence/...      |            |                            Nextcloud,     |
  +-----------------------------+            |                            added songs    |
                                             +-------------------------------------------+
```

- The Disc never talks to Drive, Telegram or Navidrome. It sees one API under `/api/disc/v1`.
- All Disc network work runs on worker threads at low priority (like `netart.c`), never on the
  LVGL thread and never inside `mq_player`.
- Audio always reaches `mq_player` as a **local file**: either a synced file under
  `/tmp/sdcard/Cadence/` or a stream cache file under `/tmp/sdcard/.diskos/cadence/stream/`.

### 3.1 Versioning

- Prefix: `/api/disc/v1`. Within v1, changes are additive only (new optional fields, new event
  types, new endpoints). The Disc ignores unknown fields and unknown SSE events.
- `GET /api/disc/v1/hello` returns `api: 1` and `minClient` (lowest diskOS-Cadence client version the
  server still serves). A Disc below `minClient` shows "Update diskOS to use Cadence" and stops.
- Breaking changes get `/api/disc/v2`; the server keeps v1 for at least one diskOS release cycle.
- The Disc sends `User-Agent: diskOS-Cadence/<client version> (diskOS <version>; FW <stock fw>)`.

### 3.2 Transport

- **HTTPS required** for any non-private address. TLS 1.2 or 1.3 through the built-in mbedTLS.
- **Plain HTTP allowed only** when the user turns on "Allow unencrypted (LAN only)" **and** the server
  address resolves to an RFC 1918 / link-local / loopback address. Off by default. The server can
  refuse it too (`DISC_ALLOW_HTTP=0`, default).
- Certificate check: the Disc ships a small CA set (ISRG Root X1 and X2 cover Let's Encrypt; more can
  be added) in `/opt/diskos/share/cadence-ca.pem` (NEW, Disc side). Optional extra CA or a pinned
  SPKI SHA-256 for a self-signed LAN server, entered through the LAN setup page (section 4.3).
  Because `MBEDTLS_HAVE_TIME_DATE` is off, validity dates are not checked: a Disc with a wrong
  clock still connects. Trade-off: an expired certificate is also accepted. Accepted for v1.
- HTTP/1.1, keep-alive, one connection for REST and one for the SSE stream. No HTTP/2.
- Use an in-process HTTP client on mbedTLS (NEW module, Disc side), not `wget`: the protocol needs
  request headers (Authorization, Range, If-None-Match), response headers (Date, ETag,
  Content-Range, Repr-Digest) and hashing while writing to disk.
- JSON bodies are UTF-8. Bulk lists are **NDJSON** (one JSON object per line,
  `Content-Type: application/x-ndjson`) so the Disc parses line by line with `jsmn` in a fixed buffer
  instead of holding megabytes in RAM. Max line length: 4096 bytes (the server truncates fields to
  fit).
- Compression: the Disc sends `Accept-Encoding: identity` unless its build has an inflater (stb's
  zlib could do it; unverified). The server's `gzipJson` already only compresses when asked.
- Timeouts (Disc): connect 8 s, TLS handshake 10 s, idle read 30 s for REST, 60 s for SSE.

### 3.3 Errors

Every error answer is the kit's shape:

```json
{ "detail": "This song is no longer on Google Drive.", "code": "song_gone" }
```

| Status | When | Disc reaction |
|---|---|---|
| 400 | Malformed request | Log, do not retry the same request |
| 401 `device_unlinked` | Token unknown, revoked, or account no longer allowed | Forget the token, keep synced files and the play queue (section 9.6), show "Link again" |
| 403 `disc_disabled` | The account turned off Disc access or this feature | Show the detail text, stop that feature |
| 404 `song_gone` / `song_missing` | The song left its source | Skip; sync marks it failed, manifest will drop it |
| 409 `link_pending` etc. | State conflict | See each endpoint |
| 410 `cursor_expired` | Library cursor too old | Full resync from `cursor=` empty |
| 413 | Batch too large | Halve the batch and retry |
| 416 | Range beyond the file | Drop the `.part`, restart from 0 |
| 426 `client_too_old` | Below `minClient` | Stop, ask for a diskOS update |
| 429 `too_many` | Rate limit | Wait `Retry-After` seconds (default 30) |
| 502 `source_error` | Drive/Telegram/Navidrome failed | Back off (section 3.4) |
| 503 `transcoding` | Transcode not ready for a Range request | Wait `Retry-After`, then retry |
| 5xx other | Server trouble | Back off |

### 3.4 Retry and backoff (all Disc requests)

Exponential backoff with full jitter: `delay = random(0, min(cap, base * 2^n))`, base 2 s, cap
5 min for REST, cap 60 s for the SSE stream while the Disc is in use. Reset on any 2xx. A Wi-Fi
connect event resets all backoff timers.

### 3.5 Clock handling

The Disc clock can be wrong (RTC lost after battery drain, or never set). The protocol never trusts
it for anything stored on the server without a correction.

1. **Offset measurement.** On every response the Disc records `offset = server_ms - local_ms`, where
   `server_ms` is the JSON `now` field when present (`hello`, SSE events, `plays` answer) else the
   `Date` header (1 s resolution), and `local_ms` is the wall clock at the midpoint of the request
   (taken from `CLOCK_MONOTONIC` start/end, converted). Samples with a round trip over 2 s are
   ignored; the lowest-RTT sample of the last 10 wins.
2. **Boot epoch.** The Disc reads `/proc/sys/kernel/random/boot_id` at start. Each play records the
   boot id and the monotonic ms at its start. A play whose boot has a measured offset gets an exact
   server-time `at` (`at = wall_at_mono_ref + offset + (mono_start - mono_ref)`).
3. **No offset in that boot** (Disc played offline, then rebooted before reaching Cadence): use the
   device wall clock if it is plausible (year >= 2025 and not earlier than the last server time the
   Disc saw, stored in `/usr/data/cadence/clock.json`). Mark the play `clock: "device"`.
4. **Implausible clock**: mark `clock: "estimated"` and set `at` to the last known server time plus
   the play's order (1 ms apart), so the order is kept and the server's "not before 2020" check
   passes. The server may later show these plays as "time unknown" (NEW column, optional).
5. The Disc **may** set its system clock from the measured offset when it differs by more than 2
   minutes and Automatic Time is on (`settimeofday` + `hwclock -w`, the path `ui/datetime.c` uses).
   Off by default in v1 (open question Q7).

---

## 4. Device linking

### 4.1 Model

A linked Disc is a **device record** on the server, owned by one account, with a long-lived bearer
token. It follows the Android bridge pattern (`server/src/android/devices.ts`): only the token's
SHA-256 is stored, the account allowlist is checked on every request, unlinking deletes the row.

NEW table (Cadence):

```sql
CREATE TABLE IF NOT EXISTS disc_devices (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  sub TEXT NOT NULL,
  token_hash TEXT NOT NULL UNIQUE,
  prev_token_hash TEXT,            -- old token during a rotation grace window
  prev_valid_until INTEGER,
  name TEXT NOT NULL,              -- "Snowsky Disc", user-editable
  model TEXT NOT NULL,             -- "FiiO Snowsky Disc"
  firmware TEXT NOT NULL,          -- "V2.57"
  client TEXT NOT NULL,            -- "diskOS 1.2.2 / cadence 1"
  caps TEXT NOT NULL,              -- JSON, see 4.4
  settings TEXT NOT NULL DEFAULT '{}',  -- sync and remote settings, see 7.2 and 8.6
  created INTEGER NOT NULL,
  last_used INTEGER NOT NULL,
  last_ip TEXT
);
```

Token format: `dk_<32 random bytes base64url>` (distinct prefix from Android's `cd_` so a leaked
token says what it is). A separate table, not `android_devices`, because the Disc needs extra
columns and must not open the Android upload routes. (Merging both into one `devices` table with a
`kind` column is a reasonable later cleanup.)

### 4.2 Flow A (primary): the Disc shows a code

This is the OAuth 2.0 Device Authorization Grant shape (RFC 8628), adapted. Nothing is typed on the
Disc except the server address (once).

```
Disc                                   Cadence                         Web (signed in)
 | POST /api/disc/v1/link/start  ----->  |                                 |
 |   { name, model, firmware, caps }     |                                 |
 | <----- 200 { deviceCode, userCode,    |                                 |
 |        verifyUrl, expiresIn, interval}|                                 |
 | shows "K7QM-4XPD" + QR of verifyUrl   |                                 |
 |                                       | <---- GET /link-disc?code=...   | (opens from QR)
 |                                       | <---- POST /api/discs/approve   | user taps Link
 |                                       |        { userCode }             |
 | POST /api/disc/v1/link/poll   ----->  |                                 |
 |   { deviceCode }  (every interval s)  |                                 |
 | <----- 200 { token, device, account } |                                 |
```

`POST /api/disc/v1/link/start` (NEW, public, rate-limited 10/min per IP)

```json
{
  "name": "Snowsky Disc",
  "model": "FiiO Snowsky Disc",
  "firmware": "V2.57",
  "client": "diskOS 1.2.2 / cadence 1",
  "caps": { "formats": ["mp3","flac","m4a","ogg","opus"], "maxRate": 192000, "maxBits": 24,
            "volumeMax": 120, "remote": true, "sync": true, "stream": true }
}
```

200:

```json
{
  "deviceCode": "Gx7...43 chars base64url...",
  "userCode": "K7QM-4XPD",
  "verifyUrl": "https://cadence.example/link-disc?code=K7QM4XPD",
  "expiresIn": 600,
  "interval": 5,
  "now": 1796467200000
}
```

- `userCode`: 8 characters from `BCDFGHJKLMNPQRSTVWXZ23456789` (no vowels, no 0/O/1/I), shown as
  two groups of 4. About 40 bits; brute force is bounded by the approve rate limit.
- `deviceCode`: 32 random bytes, the secret only the Disc knows. Kept in memory on the server like
  the Android codes (a server restart cancels pending links; the Disc just starts again).
- The Disc draws the QR (it already draws QR codes for Last.fm) and the code in large type.

`POST /api/disc/v1/link/poll` (NEW, public) `{ "deviceCode": "..." }`

| Answer | Meaning |
|---|---|
| 400 `{ code: "authorization_pending" }` | Not approved yet. Poll again after `interval`. |
| 400 `{ code: "slow_down" }` | Polled too fast. Add 5 s to the interval. |
| 400 `{ code: "expired_token" }` | 10 minutes passed. Start again. |
| 400 `{ code: "access_denied" }` | The user tapped Cancel in the web. |
| 200 | Linked, body below. The device code is now used up. |

```json
{
  "token": "dk_q3V...",
  "device": { "id": 7, "name": "Snowsky Disc" },
  "account": { "name": "Beedy", "hash": "3f9a1c0e" },
  "now": 1796467260000
}
```

`account.hash` is the first 8 hex of SHA-256 of the account `sub` + server id: the Disc uses it to
know whether a relink is the same account (section 9.6) without storing the email.

Web side (NEW, cookie session):

| Method, path | Body | Answer |
|---|---|---|
| `GET /link-disc?code=` | | The web page: shows the Disc's name, model and code, Link and Cancel (page route in the PWA) |
| `POST /api/discs/approve` | `{ userCode, name? }` | `{ device }`; 404 `link_expired` for an unknown or expired code; rate limit 5/min per account |
| `POST /api/discs/deny` | `{ userCode }` | `{ ok: true }` |

### 4.3 Getting the server address onto the Disc

Typing a URL on a 360 px round screen is the hard part, so two ways:

1. **Type it** with the existing on-screen keyboard (`ui/kbinput.c`): `cadence.example` (https://
   implied). The Disc calls `GET /api/disc/v1/hello` without a token; a 401 with
   `{ code: "device_unlinked", server: "cadence" }` proves it is a Cadence server.
2. **LAN setup page** (same pattern as Last.fm's `lastfm_setup_start`): the Disc runs a transient
   page on its Wi-Fi address and shows its QR; the phone opens it and pastes the server address and,
   optionally, a pinned SPKI hash or a CA in PEM. Single-use path token, closes after use or 5 min.

### 4.4 Flow B (fallback): the web shows a PIN

For a Disc whose screen flow is interrupted, or for scripting:

- Web: `POST /api/discs/pin` (NEW) -> `{ pin: "482913", expires }`: 6 digits, 5 minutes, one per
  account (a new one replaces the old).
- Disc: `POST /api/disc/v1/link/pin` (NEW, public) `{ pin, name, model, firmware, client, caps }` ->
  same 200 as `link/poll`. Rate limit: 5 tries per minute per IP and 30 per minute server-wide;
  after 5 wrong PINs for an account's live PIN, that PIN is burned.

### 4.5 Capabilities

`caps` is sent at link time and refreshed on every `hello` (a diskOS update can change it):

| Field | Type | Meaning |
|---|---|---|
| `formats` | string[] | Containers the Disc accepts for sync and stream (`mp3`, `flac`, `m4a`, `ogg`, `opus`, `wav`) |
| `maxRate`, `maxBits` | int | Highest PCM rate and depth to send untouched (above it the server resamples) |
| `mono` | bool | false: the server always sends stereo (works around the mono slow-down bug) |
| `volumeMax` | int | 120 for the Disc (`VOL_MAX` in `ui/ipc.h`) |
| `remote`, `sync`, `stream` | bool | Features this build has |
| `artSize` | int | 360 |

### 4.6 Device token use, rotation, revocation

- Every Disc request: `Authorization: Bearer dk_...`. Middleware `requireDisc` (NEW, copy of
  `requireDevice`): checks hash or prev hash within its grace window, the account allowlist, sets
  `req.user` and `req.disc`, updates `last_used` and `last_ip` at most once a minute.
- **Rotation** `POST /api/disc/v1/token/rotate` (NEW) -> `{ token }`. The server keeps the old hash
  valid for 10 minutes (`prev_valid_until`) so a lost answer does not strand the Disc. The Disc
  writes the new token with write-tmp + fsync + rename before using it. Rotation is done by the Disc
  every 30 days (on a `hello`), and the web can force it (`POST /api/discs/:id/rotate` makes the
  next `hello` answer `rotate: true`).
- **Revocation** from the web: `DELETE /api/discs/:id` (NEW). The next Disc request gets 401
  `device_unlinked`; an open SSE stream of that device is closed at once.
- **Unlink from the Disc**: `DELETE /api/disc/v1/self` (NEW) then the Disc deletes its token file.
- Web list: `GET /api/discs` (NEW) -> `{ devices: [{ id, name, model, firmware, client, created,
  lastUsed, online, sync: { state, have, bytes, total, updated } }] }`; `PATCH /api/discs/:id`
  `{ name?, settings? }`.

### 4.7 Hello

`GET /api/disc/v1/hello` (NEW, bearer). Called on every Wi-Fi connect and when a Cadence screen
opens.

```json
{
  "api": 1,
  "minClient": 1,
  "now": 1796467300000,
  "server": { "name": "Cadence", "revision": "a1b2c3d" },
  "device": { "id": 7, "name": "Snowsky Disc" },
  "account": { "name": "Beedy", "hash": "3f9a1c0e" },
  "settings": { "sync": { "...": "see 7.2" }, "remote": { "...": "see 8.6" } },
  "libraryCursor": "v1.48213",
  "manifestEtag": "\"m-9c1e\"",
  "rotate": false,
  "discordLinked": true,
  "limits": { "playsBatch": 100, "pageMax": 500 }
}
```

The Disc compares `libraryCursor` and `manifestEtag` with its own to decide whether a library
delta or a sync pass is needed, without downloading anything else.

---

## 5. Library

### 5.1 Why a new endpoint

Cadence merges the library in the browser (section 2.1). The Disc cannot do that work (five
sources, dedupe, tag reading). So the server gets a **server-side merged catalog** (NEW) built from
the same cached lists the web uses (`listSongs`, `cachedList` for Drive/Telegram/Nextcloud,
Navidrome `allSongs`), deduped with the web's rule (same key, or same title + artist + length
within 3 s), plus likes and playlists.

Drive, Telegram and Nextcloud files carry poor tags in their listings (Drive: `"On Google Drive"`,
length 0). The catalog fills real tags with a server-side **tag probe cache** (NEW): `ffprobe` on
the first and last bytes through the existing stream functions, once per `(source, id, etag)`, two
at a time, in the background. Until probed, a song is listed with what is known and
`probed: false`; its later probe is a normal change in the delta feed.

### 5.2 Change cursor

NEW table per account: `disc_catalog(owner, kind, key, hash, seq, deleted, data)`. A rebuild
(triggered when the Disc asks and the catalog is older than 60 s, or by the web's list refreshes)
computes each item, compares its hash with the stored one and gives changed items the next `seq`.
Items that disappeared become tombstones (`deleted = 1`, new `seq`), kept 90 days. The cursor is
`v1.<seq>`. This needs no change to any existing write path.

`GET /api/disc/v1/library/changes?cursor=v1.48000&limit=500` (NEW, NDJSON)

- `cursor` empty: everything, from the start.
- Lines are ordered by `seq`. The last line is always a `page` record.
- 410 `cursor_expired` when the cursor is older than the oldest kept tombstone: start from empty and
  replace the local catalog.

```
{"t":"song","seq":48001,"key":"added:Xk2mP0a9QeLw","title":"Kessoku","artist":"Kessoku Band","albumArtist":"Kessoku Band","album":"Kessoku Band","albumKey":"al:7d1f","track":3,"disc":1,"year":2022,"genre":"Rock","dur":233.4,"size":9338210,"fmt":"flac","rate":44100,"bits":16,"ch":2,"art":"h:9f2c41d0a7b6c3e1f0a9b8c7d6e5f4a3","liked":true,"added":1790000000000,"plays":12,"probed":true}
{"t":"song","seq":48002,"key":"drive:1AbCdEfGhIjKlMnOpQrStUvWxYz012345","title":"Song","artist":"Artist","album":"","dur":0,"fmt":"mp3","art":null,"liked":false,"probed":false}
{"t":"album","seq":48003,"key":"al:7d1f","name":"Kessoku Band","artist":"Kessoku Band","year":2022,"count":14,"art":"h:9f2c41d0a7b6c3e1f0a9b8c7d6e5f4a3"}
{"t":"artist","seq":48004,"key":"ar:51c2","name":"Kessoku Band","count":14,"art":"h:9f2c41d0a7b6c3e1f0a9b8c7d6e5f4a3"}
{"t":"playlist","seq":48005,"key":"pl:Qw3rTy","name":"Road","count":42,"updated":1796400000000,"art":"h:...","keep":true,"songs":["added:Xk2mP0a9QeLw","navidrome:4f2a"]}
{"t":"likes","seq":48006,"songs":["added:Xk2mP0a9QeLw","navidrome:4f2a"]}
{"t":"del","seq":48007,"kind":"song","key":"telegram:88123"}
{"t":"page","cursor":"v1.48007","more":false,"total":3120,"now":1796467300000}
```

Field notes:

| Field | Notes |
|---|---|
| `key` | Cadence's identity `"<source>:<id>"`, at most 300 bytes. The Disc's primary key for everything. |
| `albumKey`, `ar:` keys | Stable short keys made by the server (hash of album artist + album, like `web/src/lib/homeData.ts` stable ids) |
| `dur` | Seconds, 0 when unknown |
| `size`, `fmt`, `rate`, `bits`, `ch` | Of the **source** file, when known. The Disc does not need them to play; they inform the sync size estimate. |
| `art` | Opaque art reference for `GET /art/:ref` (section 5.3), or null |
| `plays` | Count from `/api/history/summary`, used for the size-cap ranking and on-device sorting |
| `playlist.songs` | Full ordered key list (2000 max). Sent again whole when the playlist changes. |
| `likes` | The full liked key list, newest first, sent again whole on change (10000 max; about 300 KB at worst, one line; the 4096-byte line limit does not apply to this record type, which the Disc parses in chunks; alternative in Q9) |
| `keep` | The playlist is marked "Keep on Disc" for this device |

Songs from the `device` and `local` sources (kept in one browser) are never listed: the Disc can't
play them.

`limit`: 1..500, default 500. The Disc stores the catalog in `/tmp/sdcard/.diskos/cadence/catalog.db`
(SQLite, rebuildable cache, on the card because `/usr/data` is small; free space there is
unverified), committing after each page so an interrupted download resumes from the last committed
cursor.

### 5.3 Art

`GET /api/disc/v1/art/:ref?s=360` (NEW, bearer)

- `ref`: `h:<hash>` (a library picture, `songs/art.ts`), `nd:<coverId>` (Navidrome, proxied),
  `c:<kind>:<key>:<changedAt>` (a chosen collection cover, `songs/collectionArt.ts`).
- `s`: `360` (default) or `128`. Answer: **baseline JPEG** (ffmpeg `mjpeg` makes baseline),
  quality `-q:v 4`, square-padded is not done (artdec stretches to square itself), at most `s` px a
  side. `Cache-Control: private, max-age=31536000, immutable` for `h:` and `c:` refs.
- EXTENDED: `THUMB_SIZES` in `server/src/songs/art.ts` gets `360` (today 128/256/512/768).
- Why 360: diskOS makes a 360 px blurred backdrop and a 148 px cover (`ui/tools/diskos_artdec.c`);
  360 covers both with no upscaling and stays around 30-60 KB.

---

## 6. Streaming

### 6.1 How the Disc plays a streamed song

Playing an HTTP URL directly through `mq_player` is **unverified** (section 2.2), so v1 is
**file-backed**:

1. The Disc picks a profile (6.2) and downloads the audio to
   `/tmp/sdcard/.diskos/cadence/stream/<sha1(key+profile)>.<ext>.part` (the root `.diskos` directory
   is never indexed by the scanner).
2. When the whole file is in and its digest matches (6.4), it is renamed to drop `.part`.
3. diskOS puts that path in the reserved list slot (`mdb_reserved_slot_set`, a bare-path row works
   for a file not in `SONG`) and starts it with play-by-list. Seeking is then local and instant.
4. A diskOS-side queue owner (like `ui/cast_queue.c` for Cast) moves to the next song when the player
   reports the end of the current one.

At 320 kbps a 4-minute song is about 9.6 MB. Over 2.4 GHz Wi-Fi at a realistic 5-15 Mbit/s that is
5-15 s before the first song starts (estimate, unverified on the device). Prefetch (6.5) makes every
following song start at once.

**Experiment E1 (later, unverified): progressive play.** Start the player on the `.part` file once
the download rate is at least 1.5x the bitrate and 20 s of audio is on disk. Risks: the player may
read the file size at open (duration, seek bar), or reach the end of the partial file and treat it
as the end of the song. Only adopt E1 after device tests prove neither happens. MP3 CBR is the best
candidate because a frame stream has no index to read at the end of the file.

### 6.2 Profiles

The server decides the bytes; the Disc asks for a profile.

| Profile | Use | Output |
|---|---|---|
| `stream` (default for streaming) | Over Wi-Fi | MP3 320 kbps CBR, stereo, 44.1/48 kHz (source rate kept when 44.1 or 48, else 44.1). Lossy sources at or under 192 kbps: `stream-same` (below). |
| `stream-low` | Weak Wi-Fi (user setting or automatic after 2 slow downloads) | MP3 192 kbps CBR, stereo |
| `sync` (default for sync) | Files kept on the card | **Passthrough** when the source is MP3, AAC in M4A, Ogg Vorbis, Opus or FLAC, stereo, rate <= `caps.maxRate`, bits <= `caps.maxBits`: only the tags and cover are rewritten (remux with `-c:a copy`). Lossless sources the Disc should not get as is (ALAC, WAV, AIFF, APE, WavPack, FLAC above the caps, any mono lossless) -> **FLAC** 16 or 24 bit, stereo, resampled down to `maxRate` when above. Other lossy sources (WMA, mono MP3/AAC/Opus) -> MP3 320 CBR stereo. |
| `original` | Debugging, or a user who wants the exact source bytes | The source file as is (no tag rewrite). Mono files and odd formats may misplay on the Disc. |

Why MP3 for streaming: the cheapest decode on the MIPS CPU (unverified measurement, but MP3 decode
cost is well below AAC/Opus on comparable CPUs), CBR makes byte offsets proportional to time, and
every player decodes it. Why passthrough for sync: no generation loss, and Opus downloads from
YouTube (Cadence's default download format, `docs/downloads.md`) stay small. Why always stereo: the
mono slow-down bug (`README.md`, `docs/TOUR.md`).

Opus on the Disc: indexed with tags (`ui/scanner.c`) and decoded by libavcodec; covers must come
from a sibling `cover.jpg` because artdec does not read Ogg embedded pictures. If Opus playback
turns out unreliable on a firmware, the Disc drops `opus` from `caps.formats` and the server
transcodes it to MP3 320 on the next sync.

### 6.3 Audio endpoint

`GET /api/disc/v1/songs/:key/audio?profile=stream` (NEW, bearer). `:key` is URL-encoded
(`added%3AXk2mP0a9QeLw`). `HEAD` is the same without the body.

Server behaviour:

- `original`: dispatch through `streamShared()` (`routes/shared.ts`), Range passed through. REUSED
  logic, new route.
- Any other profile: the server makes the output once into a **transcode cache** (NEW,
  `DATA_DIR/disc-cache/<sha1(key, profile, sourceEtag, tagsHash, artHash)>.<ext>`, LRU, default cap
  20 GB, `DISC_CACHE_GB`), with ffmpeg reading the source through the same stream functions. Two
  transcodes at a time (like `songs/art.ts` limits thumbnails), more queued.
- While the cache file is being made, a request **without** Range gets `200` with
  `Transfer-Encoding: chunked` and the bytes as ffmpeg writes them (`X-Cadence-Live: 1`, no
  Content-Length, no digest). A request **with** Range during that time gets
  `503 { code: "transcoding" }` + `Retry-After: 2`.
- Once cached: `200` or `206`, `Accept-Ranges: bytes`, exact `Content-Length`, `ETag` (strong, the
  cache file name), `Repr-Digest: sha-256=:<base64>:` (RFC 9530; computed once when the file is
  made), `Content-Type` (`audio/mpeg`, `audio/flac`, `audio/mp4`, `audio/ogg`).
- `X-Cadence-Rev: <rev>` on every answer: the item revision used by the sync manifest (7.3).

Answers: 200, 206, 304 (If-None-Match), 404 `song_gone`, 416, 502 `source_error`, 503 `transcoding`.

### 6.4 Integrity

- Live (chunked) downloads have no digest: the Disc keeps them for **this play only** (stream cache)
  and never moves them into the synced library.
- Cached downloads: the Disc hashes the bytes with SHA-256 **while writing** them (no second read of
  the card) and compares with `Repr-Digest`. On a resumed download it hashes the existing `.part`
  first (one read) and continues. A mismatch deletes the `.part` and retries once from 0.

### 6.5 Prefetch

- When a song starts, the Disc sends `POST /api/disc/v1/songs/prepare` (NEW) with the next 3 keys:

  ```json
  { "keys": ["drive:1AbC...", "added:Xk2m...", "navidrome:4f2a"], "profile": "stream" }
  ```

  -> `202 { "queued": 3 }`. The server warms its transcode cache and, for Drive and Telegram, the
  in-memory read-ahead (EXTENDED: reuses `readerFor` from `routes/ahead.ts`).
- The Disc then downloads the **next** song in full in the background (two when charging), so a
  skip is instant. Stream cache cap: 300 MB by default, LRU, never more than 10% of the card's free
  space; the current and next songs are never evicted.

---

## 7. Sync to the card

### 7.1 Where files go

```
/tmp/sdcard/Cadence/
  <Album Artist>/<Album>/<dd> <Title>.<ext>       one song (dd = track, 2 digits; "1-03" with discs)
  <Album Artist>/<Album>/cover.jpg                360 px baseline JPEG, for Opus/Ogg and the album wall
  _Singles/<Artist> - <Title>.<ext>               songs with no album
  Playlists/<Name>.m3u8                           synced playlists, relative paths (7.7)
  .cadence/index.tsv                              what Cadence wrote here (7.5); dot dir: not indexed
/tmp/sdcard/.diskos/cadence/
  incoming/<id>.part                              downloads in progress (same filesystem: rename is atomic)
  stream/                                         stream cache (6.1)
  catalog.db                                      library cache (5.2)
```

Only `/tmp/sdcard/Cadence/` and `/tmp/sdcard/.diskos/cadence/` are ever written or deleted by sync.
The user's own music elsewhere on the card is never touched.

**Path rules** (the server computes `path`; the Disc re-checks and refuses anything that breaks
them):

| Rule | Value |
|---|---|
| Forbidden characters (FAT32/exFAT) | `< > : " / \ | ? *` and U+0000..U+001F, replaced by `_` |
| Trailing dots and spaces | Removed from each component |
| Reserved names | `CON PRN AUX NUL COM1..COM9 LPT1..LPT9` (any case, any extension) get a `_` suffix |
| Component length | At most 80 bytes of UTF-8, cut at a character boundary, before the extension |
| Whole path | At most 240 bytes under `/tmp/sdcard/` (well under `TRACK_PATH_MAX` 1024 and FAT's 255 UTF-16 units per name) |
| Unicode | NFC normalized |
| Collisions | Case-insensitive compare (FAT is case-insensitive); the later song gets ` [<6 chars of its key hash>]` before the extension |
| Safety | Relative, no `..`, no leading `/`, must start with `Cadence/`; the Disc rejects the whole manifest entry otherwise |
| Size | A single file over 4 GiB - 1 is refused (FAT32 limit); the server transcodes such a file to FLAC 16/44.1 or skips it with `reason: "too_big"` |

### 7.2 Sync settings (per device, stored on the server)

Stored in `disc_devices.settings`, edited from the web (Settings > Discs) or from the Disc.

```json
{
  "sync": {
    "liked": true,
    "playlists": ["pl:Qw3rTy", "smart:Zx81"],
    "everything": false,
    "picks": ["added:Xk2mP0a9QeLw", "al:7d1f"],
    "capBytes": 64000000000,
    "keepFreeBytes": 1000000000,
    "profile": "sync",
    "wifiOnly": true,
    "chargingOnly": false
  }
}
```

The owner's three modes are presets over these fields:

| Mode | Fields |
|---|---|
| (a) Liked + Keep on Disc playlists | `liked: true`, `playlists: [...]`, `everything: false` |
| (b) Whole library with a cap | `everything: true`, `capBytes: N` |
| (c) Picked by hand | `liked: false`, `playlists: []`, `everything: false`, `picks: [...]` (songs, albums `al:`, artists `ar:`) |

Picks also add to (a) and (b), so "my liked songs plus these two albums" works.

Endpoints (NEW, bearer):

| Method, path | Body / answer |
|---|---|
| `GET /api/disc/v1/sync/settings` | `{ sync }` |
| `PUT /api/disc/v1/sync/settings` | `{ sync }` -> `{ sync, manifestEtag }` |
| `POST /api/disc/v1/sync/picks` | `{ add: [keys], remove: [keys] }` -> `{ picks, manifestEtag }` (lets the Disc's own browse screen mark songs) |

Web (NEW, cookie): `PATCH /api/discs/:id { settings }`, and a "Keep on Disc" toggle on playlist,
album and song menus, which edit the same fields.

Smart playlists: their songs are worked out in the browser today (`server/src/smart/rules.ts`). To
keep one on the Disc the server must evaluate its rules (NEW: port `web/src/lib/smartRules.ts` to the
server, or have the web upload the resolved key list when the toggle is set and on each change).
See Q4.

### 7.3 Manifest

`GET /api/disc/v1/sync/manifest` (NEW, bearer, NDJSON, `ETag`, honours `If-None-Match` -> 304).

Query: `free=<bytes>` (free space the Disc sees on the card now), `have=<bytes>` (size of what it
already holds under `Cadence/`). The server uses them for the cap.

```
{"t":"head","etag":"\"m-9c1e\"","profile":"sync","count":812,"bytes":7811230000,"capBytes":64000000000,"skipped":0,"now":1796467300000}
{"t":"file","key":"added:Xk2mP0a9QeLw","rev":"r-5e1d0a","path":"Cadence/Kessoku Band/Kessoku Band/03 Kessoku.flac","fmt":"flac","size":9338210,"sizeExact":true,"sha256":"b1946ac92492d2347c6235b4d2611184...","fp":"4c9e...","dur":233.4,"cover":"Cadence/Kessoku Band/Kessoku Band/cover.jpg","why":["liked","pl:Qw3rTy"]}
{"t":"file","key":"drive:1AbC...","rev":"r-77aa01","path":"Cadence/_Singles/Artist - Song.mp3","fmt":"mp3","size":9600000,"sizeExact":false,"sha256":null,"fp":null,"dur":240.0,"cover":null,"why":["pick"]}
{"t":"cover","path":"Cadence/Kessoku Band/Kessoku Band/cover.jpg","art":"h:9f2c41d0...","size":41230,"sha256":"..."}
{"t":"playlist","key":"pl:Qw3rTy","name":"Road","path":"Cadence/Playlists/Road.m3u8","songs":["added:Xk2mP0a9QeLw","drive:1AbC..."]}
{"t":"skip","key":"telegram:88123","reason":"cap"}
{"t":"end","count":812}
```

| Field | Notes |
|---|---|
| `rev` | Revision of what this file should contain: hash of (source etag or size+mtime, profile, the tags written, cover hash). **The Disc re-downloads a file only when `rev` changes**, never because a SHA-256 changed: a transcode made again after a cache eviction may differ in bytes but not in content. |
| `size`, `sizeExact` | Exact when the output is cached or a passthrough of known size; else an estimate (`dur` x bitrate, or 8 MB when unknown, as the web does) |
| `sha256` | SHA-256 of the output when cached, else null. The download's `Repr-Digest` is the authority. |
| `fp` | Cadence's cheap fingerprint (`songs/store.ts` `hashFile`: size + first MiB + last MiB) of the output, when cached. Used by the Disc's periodic audit (7.6), 2 MiB read per file instead of the whole file. |
| `why` | Which rule put it there; shown in the Disc's sync screen and in the web |
| `skip.reason` | `cap`, `too_big`, `no_source` (source disconnected), `format` |
| `end` | Present only when the whole manifest was sent. A manifest without `end` is incomplete: **the Disc deletes nothing** based on it. |

**Cap ranking** (mode b, or any mode over the cap): liked songs first, then songs of kept playlists
in playlist order, then picks, then the rest by plays (from the history summary) then by date added,
until `min(capBytes, have + free - keepFreeBytes)` is reached. Everything past the line is a `skip`
with `reason: "cap"`. A ranking change that would swap many files is damped: a file already on the
Disc stays while it is within 105% of the cap line (hysteresis), so the card does not churn.

Tags the server writes into each synced file: title, artist, album artist, album, track/total,
disc/total, year, genre, plus `CADENCE_KEY=<key>` and `CADENCE_REV=<rev>` (Vorbis comment, ID3v2
`TXXX`, MP4 freeform `----:cadence:key`). The embedded cover is the 360 px baseline JPEG (not for
Ogg/Opus; those rely on `cover.jpg`).

`POST /api/disc/v1/sync/report` (NEW): after each pass the Disc sends
`{ state: "done"|"partial"|"failed", have: 805, bytes: 7790000000, failed: [{ key, code }], free }`;
the web's Discs card shows it ("805 of 812 on the Disc, 7 failed").

### 7.4 The sync pass (Disc side)

```
start conditions OK?  (7.8)
  -> GET hello; GET manifest (If-None-Match); stream it into a temp table
  -> diff against index.tsv:
       add      = manifest files not on the card, or with a different rev
       remove   = index entries whose key is no longer in a COMPLETE manifest
       keep     = same key, same rev, file present with the indexed size
  -> free space check: sum(size of add) - sum(size of remove) <= free - keepFreeBytes,
     else trim "add" from the end of the manifest order (it is ranked)
  -> removals first (frees space), then downloads in manifest order, one at a time
  -> covers and playlists
  -> if anything was added or removed: one library rescan, then playlists into song.db (7.7)
  -> POST sync/report
```

Download of one file:

1. `HEAD .../audio?profile=sync`: get `Content-Length`, `ETag`, `Repr-Digest`, `X-Cadence-Rev`. A
   503 `transcoding` means come back to this file later in the pass (the server has queued it).
2. `GET` with `Range: bytes=<part size>-` and `If-Range: <ETag>` into
   `/tmp/sdcard/.diskos/cadence/incoming/<sha1(key)>.part`. A 200 instead of 206 (the ETag changed)
   truncates the part first. Hash while writing.
3. Verify size and SHA-256. `fsync` the file.
4. `rename()` to the final path (same filesystem), make parent directories first. If a file not in
   `index.tsv` already sits at that path (the user put it there), do not overwrite: use the
   collision suffix and report `code: "path_taken"`.
5. Append the entry to `index.tsv` (7.5) and `fsync`.

One download at a time: the card and the CPU are slow, and SD writes compete with playback reads.
Throttle to 2 MB/s while music is playing (unverified that this is needed; measure).

### 7.5 What the Disc keeps: `Cadence/.cadence/index.tsv`

One line per file Cadence wrote, tab-separated, on the card next to the files (so the card can be
moved between Discs, or browsed on a computer, and the mapping goes with it):

```
# cadence-index 1	server=cadence.example	account=3f9a1c0e
added:Xk2mP0a9QeLw	r-5e1d0a	Cadence/Kessoku Band/Kessoku Band/03 Kessoku.flac	9338210	4c9e...	1796467300
```

Fields: key, rev, path, size, fp, unix time written. Rewritten with tmp + fsync + rename. If the
file is lost, the Disc rebuilds it by reading `CADENCE_KEY`/`CADENCE_REV` from the tags of files
under `Cadence/` (slow, done once). Files under `Cadence/` without a Cadence tag are the user's and
are never deleted.

If the header's `account` differs from the linked account's hash, the Disc does not delete anything
and asks: "This card has music from another Cadence account. Replace it / Keep it / Cancel".

### 7.6 Deletion and audit rules

- Delete only files listed in `index.tsv`, only after a manifest that ended with `end`, and only when
  the file's size still matches the index (a file the user replaced is left alone and removed from
  the index).
- Never delete when the manifest failed, was partial, or the server reported a source error for the
  account (`head.skipped` with `no_source` for a whole source means "that source is disconnected",
  not "the user removed those songs": the server sends those files as `keep` lines instead,
  `{"t":"keep","key":...}`, so a Drive outage never empties the card).
- Audit (weekly, while charging): for each indexed file check existence and size; check `fp` for 50
  random files per run. A mismatch queues a re-download.

### 7.7 Playlists on the Disc

> Since 1.0.1 (owner's decision) the Disc no longer does steps 1 to 3: Cadence songs stay out of the Library, so
> kept playlists are only the `.m3u8` files of step 4 and Cadence's own Playlists screen.

diskOS playlists live in song.db (`PLAYLIST_INFO`, `CUSTOM_PLAYLIST`), keyed by path, and survive
rescans (`ui/scanner.c` header). After the rescan, the Disc:

1. For each manifest `playlist` record: find the diskOS playlist it made before (map kept in
   `/usr/data/cadence/playlists.tsv`: Cadence key -> diskOS PID), or create one named after it
   (`mdb_playlist_create`). Name clash with a user playlist: add " (Cadence)".
2. Rebuild its members in order with `mdb_playlist_add_song` from the synced paths (songs not on the
   card are left out).
3. Delete diskOS playlists whose Cadence playlist left the manifest (only those in the map).
4. Also write `Cadence/Playlists/<Name>.m3u8` with relative paths (`../Artist/Album/03 Title.flac`),
   so the card carries its playlists to a computer or another player. The Disc's own "Import
   playlists" skips names that already exist, so it will not duplicate them.

Liked songs on the Disc: Cadence likes are a playlist named "Liked songs (Cadence)" built the same
way. Mapping Cadence likes onto diskOS Favourites (`MY_LOVE`) both ways is a later option (Q5).

### 7.8 When sync runs

| Condition | Rule |
|---|---|
| Wi-Fi | Connected (and `wifiOnly`; the Disc has no other network anyway) |
| Card | Mounted at `/tmp/sdcard` and not exported over USB Storage; not during a scan (`scanner_active()`) |
| Battery | Charging (`aa1f` = 1), or battery >= 40% and the pass needs < 500 MB. Stop at 20%. `chargingOnly` makes charging mandatory. |
| Triggers | Wi-Fi connect; the user opens Cadence > Sync; a `sync` event on the live stream (8.3); every 6 h while charging with Wi-Fi on |
| Playback | Allowed while playing (throttled, 7.4). No rescan after sync (since 1.0.1: synced songs are not in the Library). |
| Screen off | Allowed while charging; otherwise the pass finishes the current file and stops (no wake locks on battery) |

---

## 8. Remote control

### 8.1 Choice: SSE, reusing the live hub

Cadence already has a live channel built on **Server-Sent Events** (`routes/live.ts`, `live/hub.ts`),
with a 25 s ping, a server clock on every event, and the Devices dialog in the web. No WebSocket
library is in the server. For the Disc, SSE is also the better fit:

| | SSE (chosen) | WebSocket | Long-poll |
|---|---|---|---|
| Disc code | A line parser on the TLS stream; no framing, no masking | Handshake, framing, masking, ping/pong | Simple, but a new request per event |
| Flaky Wi-Fi | Reconnect = a new GET; state is re-sent on connect (already the hub's model) | Same, plus close codes | Many TLS handshakes (each costly on MIPS) |
| Server | Reuses hub, devices, ping | New dependency and code | New code |
| Disc -> server | Plain POSTs (rare: state every 15 s at most) | Same socket | POSTs |

The Disc becomes a hub `Tab` with `kind: "disc"`, so every open web tab sees it in the Devices
dialog with no change to the hub's model. EXTENDED: `Tab.kind` gains `"disc"` (`live/hub.ts`), and
the web's Devices dialog and RemoteBar learn the extra commands (8.3).

### 8.2 Stream

`GET /api/disc/v1/live` (NEW route, bearer; it calls the same `connect()`/`disconnect()` as
`/api/live/stream`). The tab id is `disc-<deviceId>`, the name is the device name.

Events (SSE `event:` + `data:` JSON; every `data` has `now`, as in `routes/live.ts`):

| Event | Data | Notes |
|---|---|---|
| `hello` | `{ now, tab, devices, together }` | REUSED shape |
| `devices` | `{ now, devices }` | REUSED; the Disc may ignore it |
| `command` | `{ now, id, kind, ..., by }` | See 8.3. `id` is a NEW field so the Disc can ack. |
| `sync` | `{ now, manifestEtag }` | NEW: settings changed, run a sync pass when the rules of 7.8 allow |
| `library` | `{ now, cursor }` | NEW: library changed; fetch the delta when a Cadence screen is open |
| `unlinked` | `{ now }` | NEW: sent just before the server closes the stream on revocation |

Comment pings (`: ping`) every 25 s (REUSED). The Disc treats 60 s without any byte as a dead stream.

### 8.3 Commands (Cadence -> Disc)

The web sends them through NEW `POST /api/live/command { to, kind, ...args }` (cookie session; `to`
is the tab id), which checks the target exists and forwards `command` to it with a fresh `id`. The
existing `POST /api/live/send` ("Play on <device>") keeps working: it sends `{ kind: "play", state }`.

| `kind` | Args | Disc action |
|---|---|---|
| `pause` | | Pause (REUSED kind) |
| `resume` | | Play if paused |
| `toggle` | | `0201` play/pause |
| `next`, `prev` | | The frames diskOS already sends for its Next/Previous controls; in a streamed queue, the queue owner moves |
| `seek` | `{ position: 81.5 }` seconds | `0103` with ms |
| `volume` | `{ level: 64 }` 0..`volumeMax`, or `{ step: +4 }` | `0715`; clamped to `remote.volumeMax` (8.6) |
| `play` | `{ state: PlayState }` | REUSED shape from `live/devices.ts`: `queue` (100 max), `index`, `position`, `playing`. Each song is played from the card when synced (index lookup by key), else streamed (section 6). Songs from the `device` source are skipped, as in the web. |
| `playSong` | `{ key, position? }` | Shortcut for a one-song queue |
| `playList` | `{ list: "pl:Qw3rTy" or "al:7d1f" or "liked", index?, shuffle? }` | If synced, play the diskOS playlist (`mdb_reserved_slot_set_playlist`), else stream the list |
| `queue` | `{ keys: [...], mode: "next" or "end" }` | Append to the Disc's Cadence queue (streamed queue only in v1; local-library queue editing is unverified) |
| `mode` | `{ mode: 0..4 }` | `0102` play mode |

Ack (NEW): `POST /api/disc/v1/ack { id, ok, code? }` -> 204. `code` on failure: `not_found`
(song neither synced nor streamable), `offline_source`, `busy` (a mode like USB DAC or Bluetooth
sink is active), `remote_off`. The server forwards it to the web tab that sent the command as an
`ack` event (NEW), so the web can say "The Disc couldn't play that".

### 8.4 State (Disc -> Cadence)

`POST /api/disc/v1/state` (NEW route over REUSED `report()` in `live/devices.ts`) -> 204.

```json
{
  "state": {
    "queue": [
      { "id": "Xk2mP0a9QeLw", "source": "added", "title": "Kessoku", "artist": "Kessoku Band",
        "album": "Kessoku Band", "duration": 233.4, "art": "/api/songs/art/9f2c41d0..." },
      { "id": "disc-7:a91f2c", "source": "device", "deviceId": "disc-7", "deviceName": "Snowsky Disc",
        "title": "My own rip", "artist": "Someone", "album": "Demos", "duration": 201.0,
        "coverHash": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" }
    ],
    "index": 0,
    "position": 81.5,
    "playing": true,
    "rate": 1
  },
  "disc": {
    "volume": 64,
    "battery": 78,
    "charging": false,
    "output": "headphones",
    "storage": { "free": 21474836480, "total": 63864569856, "cadence": 7790000000 },
    "sync": { "state": "idle", "have": 805, "total": 812 }
  }
}
```

- `state` is exactly the hub's `PlayState` (`live/devices.ts` `cleanState`): queue items need `id`
  and `source`. Songs that come from Cadence use their own key split back into source and id. The
  Disc's own files (not from Cadence) are sent as `source: "device"` with `deviceId`, which the web
  already treats as "only on that device" (`docs/devices.md`).
- `disc` is NEW and optional; the server keeps the latest per tab in memory and adds it to the
  `devices` event for the web's Disc panel (battery, volume, storage).
- When: on every change (song, play/pause, seek, volume), debounced 500 ms, and every 15 s while
  playing (the web does 5 s; the server carries the position forward with `positionNow()`).
  `state: null` when nothing plays.
- A 409 `live_closed` means the SSE stream is not connected: reconnect first.
- The answer is `204`, or `200 { "coverMissing": "<hash>" }` when the Discord presence (8.7) needs a
  cover the server does not hold.
- `state.position` with the server's `at` is what drives seek and progress everywhere (the web's
  device list and the Discord bar), so a seek on the Disc is reported at once (debounce skipped).

### 8.5 When the channel is open

- Opened when Wi-Fi is up **and** remote control is on **and** one of: a Cadence screen is open, the
  Disc is playing anything, or it is charging.
- Closed after 10 minutes paused with the screen off on battery (the radio can then sleep). The Disc
  then disappears from the web's device list, which is honest: it cannot be reached.
- Reconnect: backoff from 1 s doubling to 60 s with jitter while in use; on reconnect the Disc posts
  its state again (the hub forgets on restart, `docs/devices.md`).

### 8.6 Remote settings and safety

```json
{ "remote": { "enabled": true, "volumeMax": 90, "allowPlay": true } }
```

- `enabled` false: the Disc does not open the stream; commands get `remote_off`.
- `volumeMax`: hearing safety for a device usually on headphones. A remote `volume` above it is
  clamped; a `step` is limited to +8 per command. Default 90 of 120 (unverified as a sensible level;
  Q8).
- Only tabs of the **same account** can command the Disc (the hub is per account by design).
- Listen together: the Disc does not join sessions in v1; `play` commands that carry a `together`
  song are refused with `code: "together"`.

### 8.7 Discord Rich Presence

The Disc never talks to Discord. It is one more input to the presence Cadence already sets through
Discord headless sessions (`server/src/sources/discord.ts`). **No separate channel**: the presence is
derived on the server from the same `POST /api/disc/v1/state` reports (8.4) and the same live
stream's lifetime (8.2).

**What the Disc sends** (all inside the normal state report):

| Song | Fields used for the presence |
|---|---|
| From Cadence (synced or streamed) | The queue item's `id` + `source` (its Cadence key) and `art` (the Cadence art path, e.g. `/api/songs/art/<hash>` or `/api/navidrome/cover/<id>`, taken from the catalog). The server signs the cover itself with the existing `coverFor()` (`routes/discord.ts`). |
| The user's own file on the card | `source: "device"`, `title`, `artist`, `album`, `duration`, and `coverHash`: the SHA-256 (hex) of a cover image the Disc can upload |
| Both | `index`, `position`, `playing`, reported on play, pause, resume, seek and song change (8.4) |

**Cover upload for the Disc's own files** (NEW route over the REUSED `putCover()` in
`sources/presenceArt.ts`): `POST /api/disc/v1/cover` with the raw image (`Content-Type: image/jpeg`,
256 KB max) -> `{ "hash": "<sha256 hex>" }`. The Disc uploads a cover once per hash: when the state
answer says `coverMissing` (the server keeps uploads in memory for a day and forgets them on a
restart), it uploads and reports again. The image is the embedded JPEG or the folder's `cover.jpg`
bytes as they are when they are a JPEG of at most 256 KB; otherwise no cover is sent (the presence
then shows Cadence's logo). diskOS's artdec makes BMPs only, so re-encoding a large cover to JPEG on
the Disc is out of scope for v1 (Q15). The Disc remembers uploaded hashes for the day in memory.

**What Cadence does** (NEW: a server-side presence driver for Disc tabs, the logic that lives in
`web/src/lib/discord.ts` for browsers, moved next to `live/devices.ts`):

| Event | Presence |
|---|---|
| A state report with a song and `playing: true` | `discordSetPresence(owner, { title, artist, album, duration, position, paused: false }, { cover, logo })`: "Listening to _artist_", title, album on hover, cover, progress bar. Same texts and cover rules as the web (`coverFor()`, `/pub/art` links) |
| Seek or song change | Sent again at once with the new position (the server already skips identical updates) |
| `playing: false` | Sent with `paused: true` (bar stops, badge says Paused); a grace timer starts |
| Pause longer than the grace | Cleared (`discordSetPresence(owner, null)`). Grace: the owner asked for 30 s, matching `docs/discord.md`; note that the web code uses 3 minutes today (2.1). The Disc driver uses one shared constant with the web so both behave the same (Q16) |
| Playing for 5 minutes with no change | Refreshed (headless sessions last about 20 minutes), like the web's heartbeat |
| `state: null`, the live stream closes, or the Disc goes offline | Cleared after the same grace (a short Wi-Fi drop does not flicker the presence) |
| "Show on Discord" off for this Disc | Never set; cleared at once if this Disc had set it |
| Account not linked to Discord, or Cadence not on public https | Nothing, or text only, exactly as for the web |

**Setting**: "Show on Discord", per Disc, mirroring the web's per-browser switch. Stored on the
server in the device's settings (the Disc has no account-wide Discord state of its own), shown in
the Disc's Cadence settings screen and in the web's Discs card:

```json
{ "discord": { "show": true } }
```

`hello` (4.7) also returns `discordLinked: true|false` so the Disc can grey the switch out with
"Link Discord in Cadence first". Default: off until the user turns it on (like a new browser).

**Offline**: no live channel means no presence; the Disc does not queue presence updates (they are
only meaningful live). Plays still go to the offline queue (section 9).

**Several devices playing**: the presence is one per account. The last device whose report changed
wins (a web tab and the Disc playing at once overwrite each other, as two web tabs do today). A
clear from the Disc only clears when the Disc was the last to set it (NEW: remember the owner tab of
the current presence).

---

## 9. Play reporting

### 9.1 What counts

Same rule on both sides: a song longer than 30 s heard for half its length or 4 minutes
(`server/src/history/rule.ts`, and diskOS's Last.fm rule in `ui/lastfm.c`). The Disc still reports
every start (Cadence's Home counts starts); the server computes `counted`.

`listened` grows only while the position moves forward during playback; a seek adds nothing (same
as `web/src/lib/history.ts`).

### 9.2 Endpoint

`POST /api/disc/v1/plays` (NEW route; same logic as `POST /api/android/app/plays`, which calls
`savePlays(sub, takeBatch(req, 'android'))`). EXTENDED: `DEVICES` in `history/plays.ts` gains
`"disc"`, and `docs/history.md`'s device list with it.

```json
{
  "plays": [
    {
      "id": "dk7-4b1e9a-000123",
      "at": 1796460000000,
      "kind": "track",
      "key": "added:Xk2mP0a9QeLw",
      "track": { "id": "Xk2mP0a9QeLw", "source": "added", "title": "Kessoku",
                 "artist": "Kessoku Band", "album": "Kessoku Band", "duration": 233.4,
                 "art": "/api/songs/art/9f2c41d0a7b6c3e1f0a9b8c7d6e5f4a3" },
      "listened": 228.7,
      "length": 233.4,
      "end": "finished",
      "via": "card",
      "clock": "server"
    }
  ]
}
```

| Field | Status | Notes |
|---|---|---|
| `id` | REUSED rule | `^[\w.:-]{6,80}$`. Disc format: `dk<deviceId>-<6 hex random per boot>-<6 digit counter>`, made at play start and stored with the play, so a resend is the same play |
| `at` | REUSED | Server-time ms of the start, corrected per 3.5 |
| `key`, `track` | REUSED | Cadence key and track record from the catalog. Unknown to Cadence (the user's own files): `source: "local"`, key `local:<artist>|<album>|<title>` normalized like `stableKey` in `web/src/lib/homeData.ts` (Q3) |
| `listened`, `length` | REUSED | **Seconds** (decimals allowed). The Disc measures in ms and divides. |
| `end` | NEW, optional | `finished`, `skipped` (next/prev before the end), `stopped` (paused and abandoned, or power off). Ignored by today's server; stored when the column exists |
| `via` | NEW, optional | `card` (synced or the user's own file) or `stream` |
| `clock` | NEW, optional | `server`, `device`, `estimated` (3.5) |

Answer `200 { "saved": 98, "now": 1796467300000 }`. Bad plays inside a batch are skipped by the
server, not refused (`cleanPlay`), so a 200 means the whole batch is done. Batch size: **100 at
most** (the server takes 500, but the kit's ~100 kB JSON body cap is the real limit with track
records).

### 9.3 Detecting plays on the Disc

The play tracker follows the same player state the Last.fm watcher follows (`lastfm_watch_view` in
`ui/lastfm.c`): track identity by path (`track_state_t.path`), play state, position.

Mapping a path to a Cadence key:

| Path | Key |
|---|---|
| Under `/tmp/sdcard/Cadence/` | Look up `index.tsv` (kept in memory as a hash map path -> key) |
| Under `/tmp/sdcard/.diskos/cadence/stream/` | The stream cache's own map (file name is a hash of key + profile) |
| Anything else | The user's own file: `local:` key from the song.db tags, if Q3 says yes; else not reported |

A play opens when a new track starts (or the same one again with repeat one), and closes on track
change, stop, a pause longer than 30 minutes, or shutdown. While open it is checkpointed every 30 s
to `/usr/data/cadence/open_play.json` so a crash or a battery cut loses at most 30 s of listening.

### 9.4 Offline queue

File: `/usr/data/cadence/plays.jsonl` (append-only JSON Lines, one closed play per line, in the
request shape above plus `boot` and `mono` for clock correction).

Why `/usr/data` and not the card: the card can be unmounted (USB Storage mode, removal) while plays
happen, and the Last.fm queue already lives there (`ui/lastfm.c`). The file is small: about 400
bytes a play, capped at 5000 plays (2 MB); past the cap the oldest are dropped and a counter says how
many. (If `/usr/data` space proves too tight, move it to `/tmp/sdcard/.diskos/cadence/` with the
same format; open question Q6.)

Rules:

- Append with `O_APPEND` and `fsync` after each line. A torn last line (power cut) is detected on
  read (no closing brace) and dropped.
- Upload: when Wi-Fi is up and the token valid, read up to 100 lines, POST, and on 200 remove them
  (rewrite the rest to `plays.jsonl.tmp`, `fsync`, rename, `fsync` the directory, the exact pattern of
  `lfm_queue_pop`).
- Dedupe: ids are stable, and the server keeps the max of `listened`/`length` per id. Sending the
  same play twice is harmless, so a crash between POST and rewrite only causes a resend.
- Retry: 401 -> stop (9.6). 413 -> halve the batch. 429/5xx/network -> backoff (3.4). 400 for the
  whole batch -> drop the oldest line only and retry (proven-bad record, like Last.fm's rule).
- A play that is still open is sent once it counts (so the web's Home sees it soon) and again when
  it closes; both have the same id.

### 9.5 Clock correction at upload

Before a batch goes, each line whose `clock` is not `server` is corrected if its `boot` matches a
boot with a measured offset (the current one, or an earlier one whose offset was saved in
`/usr/data/cadence/clock.json`). Otherwise it goes as `device` or `estimated` (3.5).

### 9.6 Account changes

- 401 `device_unlinked`: uploads stop, the queue is kept.
- Relinked to the **same** account (`account.hash` equal): the queue is sent.
- Linked to a **different** account: the queue is deleted after the user confirms ("Drop 37 plays
  from the previous account?"), as the web never sends a play to an account signed in later
  (`docs/history.md`).

---

## 10. Security and privacy

| Topic | Rule |
|---|---|
| Secrets on the Disc | Only the device token and server address, in `/usr/data/cadence/device.json`, mode 0600, written tmp + fsync + rename. Never on the card (removable). No password, no SSO cookie, no email ever stored or sent by the Disc. |
| Secrets on the server | Only the token's SHA-256 (as Android). Device codes and PINs in memory, single use, short-lived. |
| Transport | HTTPS with CA check by default; plain HTTP only by explicit opt-in to a private address (3.2). |
| Scope | A Disc token opens `/api/disc/v1/*` only: never the web's cookie routes, never the Android upload routes, never admin. |
| Account checks | Every request re-checks that the account is still allowed (as `requireDevice`). |
| Rate limits | Link start 10/min/IP, link poll per `interval`, PIN 5/min/IP, approve 5/min/account, audio 600/min/device, plays 30/min/device. |
| Remote safety | Same-account only, `remote.enabled`, `volumeMax` clamp (8.6). |
| Discord | The Disc holds no Discord token or account data; Cadence keeps the OAuth token server-side as today. Presence is off per Disc until turned on. Covers reach Discord only as sealed, expiring `/pub/art` links. |
| Logging | The server logs device id, never the token. The Disc logs nothing that contains the token. |
| Privacy doc | diskOS `docs/PRIVACY.md` must list the new destination (the user's own Cadence server, HTTPS, what is sent: device name, model, firmware, play events, player state, battery and storage figures). Disc side, later. |
| Lost Disc | Revoke from the web (Settings > Discs > Unlink). The synced files stay on the card (they are plain music files). |

---

## 11. Failure modes

| Failure | Behaviour |
|---|---|
| Wi-Fi drops during a download | `.part` stays; the next pass resumes with `Range` + `If-Range` |
| Wi-Fi drops while streaming | The current song plays to its end from the cache file; the next one plays if prefetched, else the queue pauses with "Waiting for Wi-Fi" |
| Server restart | In-memory hub and link codes are lost; SSE reconnects and re-posts state; a pending link starts again |
| Source down (Drive quota, Telegram logout, Navidrome off) | 502 on audio; manifest marks those files `keep` (7.6); nothing is deleted |
| Song removed in Cadence | Tombstone in the library delta; next complete manifest drops it; the file is deleted on the card |
| Card full | Free-space check before each file; the pass stops with `partial` and the report says why |
| Card swapped | `index.tsv` belongs to the card; a card without one starts empty; one from another account asks first (7.5) |
| Card in USB Storage mode | Sync and streaming stop; plays still queue to `/usr/data` |
| Transcode mismatch (digest) | Delete `.part`, retry once, then report `code: "digest"` and skip |
| Clock wrong | TLS unaffected (no date check); plays corrected per 3.5 |
| Token rotated but answer lost | Old token valid 10 more minutes; the Disc retries the rotate with the old token |
| Rescan fails or is cancelled | Files are on the card anyway; the next pass rescans again (flag in `/usr/data/cadence/state.json`) |
| Stock player in another mode (USB DAC, BT sink, AirPlay) | Remote `play`-like commands ack `busy`; the state report says the mode |

---

## 12. Endpoint summary

### 12.1 Reused as is (behaviour or code, no change)

| Existing | Used for |
|---|---|
| `live/hub.ts` `connect`/`disconnect`/`sendTo` | Disc as a live tab |
| `live/devices.ts` `report`, `cleanState`, `positionNow`, `devicesOf` | Disc state, the web's device list |
| `POST /api/live/send` | "Play on the Disc" from the web |
| `GET /api/live/time` | (optional) clock sample |
| `history/plays.ts` `cleanPlay`, `savePlays`; `routes/history.ts` `takeBatch` | Disc plays |
| `history/rule.ts` | Counting rule (same as diskOS's) |
| `routes/shared.ts` `streamShared` | `original` profile, transcode input |
| `routes/ahead.ts` reader logic | Prefetch warm-up |
| `songs/art.ts` `artAt` + ffmpeg `mjpeg` | Covers (baseline JPEG) |
| `songs/store.ts` `hashFile` | `fp` fingerprint |
| `sources/discord.ts` `discordSetPresence`, `routes/discord.ts` `coverFor`, `sources/presenceArt.ts` `putCover`/`getCover`, `/pub/art/<token>` | Discord presence for the Disc (8.7) |
| `sources/listCache.ts`, `listSongs`, Navidrome `allSongs`, likes and playlists tables | Catalog input |
| Android bridge token design (`android/devices.ts`) | Model for Disc tokens |

### 12.2 Extended (small changes to existing code)

| Change | Where |
|---|---|
| `Tab.kind` gains `"disc"` | `server/src/live/hub.ts`, `routes/live.ts` |
| Optional `disc` status kept per tab and added to `devices` events | `server/src/live/devices.ts` |
| Command `id` field; new command kinds (8.3); `ack` event | `live/devices.ts`, web `lib/devices.ts`, `DevicesDialog.vue`, `RemoteBar.vue` |
| `DEVICES` gains `"disc"`; optional `end`, `via`, `clock` columns on `plays` | `server/src/history/plays.ts`, `docs/history.md` |
| `THUMB_SIZES` gains `360` | `server/src/songs/art.ts` |
| Discord presence driven from Disc state reports (server-side driver, pause grace, 5-minute refresh, last-setter rule) | NEW module beside `server/src/live/devices.ts`, calling REUSED `discordSetPresence` (`sources/discord.ts`) and `coverFor` (`routes/discord.ts`) |
| "Keep on Disc" toggles on playlist/album/song menus | web `lib/songMenu.ts` and collection hero |

### 12.3 New on the Cadence side

| Method | Path | Auth | Section |
|---|---|---|---|
| POST | `/api/disc/v1/link/start` | public | 4.2 |
| POST | `/api/disc/v1/link/poll` | public | 4.2 |
| POST | `/api/disc/v1/link/pin` | public | 4.4 |
| GET | `/api/disc/v1/hello` | bearer | 4.7 |
| POST | `/api/disc/v1/token/rotate` | bearer | 4.6 |
| DELETE | `/api/disc/v1/self` | bearer | 4.6 |
| GET | `/api/disc/v1/library/changes` | bearer | 5.2 |
| GET | `/api/disc/v1/art/:ref` | bearer | 5.3 |
| GET, HEAD | `/api/disc/v1/songs/:key/audio` | bearer | 6.3 |
| POST | `/api/disc/v1/songs/prepare` | bearer | 6.5 |
| GET, PUT | `/api/disc/v1/sync/settings` | bearer | 7.2 |
| POST | `/api/disc/v1/sync/picks` | bearer | 7.2 |
| GET | `/api/disc/v1/sync/manifest` | bearer | 7.3 |
| POST | `/api/disc/v1/sync/report` | bearer | 7.3 |
| GET | `/api/disc/v1/live` | bearer | 8.2 |
| POST | `/api/disc/v1/state` | bearer | 8.4 |
| POST | `/api/disc/v1/ack` | bearer | 8.3 |
| POST | `/api/disc/v1/plays` | bearer | 9.2 |
| POST | `/api/disc/v1/cover` | bearer | 8.7 |
| POST | `/api/live/command` | cookie | 8.3 |
| GET | `/link-disc` (PWA page) | cookie | 4.2 |
| POST | `/api/discs/approve`, `/api/discs/deny`, `/api/discs/pin` | cookie | 4.2, 4.4 |
| GET, PATCH, DELETE | `/api/discs`, `/api/discs/:id` | cookie | 4.6 |
| POST | `/api/discs/:id/rotate` | cookie | 4.6 |

Plus NEW server pieces: `disc_devices` table, `requireDisc` middleware, server-side merged catalog
with `disc_catalog` change log, tag probe cache (ffprobe), transcode cache with digests, manifest
builder with cap ranking, server-side smart playlist evaluation (or uploaded key lists, Q4).

---

## 13. Implementation plan

Each phase is usable on its own. Cadence and Disc work in a phase can go in parallel once the phase's
endpoints are agreed.

### Phase 1: link and report plays

Cadence side (later):
1. `disc_devices`, `requireDisc`, link start/poll/pin, `hello`, rotate, self-unlink.
2. Web: Settings > Discs card (list, rename, unlink), `/link-disc` approve page.
3. `POST /api/disc/v1/plays`; `DEVICES` gains `disc`; History shows "Disc".
4. Tests with the kit's testing helpers, like the Android bridge's.

Disc side (later):
1. mbedTLS HTTP/1.1 client module with CA set, Range, header access, hash-while-writing.
2. Settings > Cadence: server address (keyboard or LAN setup page), link screen with code + QR,
   unlink.
3. Play tracker beside the Last.fm watcher; `/usr/data/cadence/plays.jsonl` queue; clock offset.
4. `docs/PRIVACY.md` entry.

### Phase 2: sync

Cadence side:
1. Server-side catalog + change log + tag probe cache; `library/changes`; `art` with 360.
2. Transcode cache with `Repr-Digest`; `songs/:key/audio` with profiles.
3. Sync settings, picks, manifest with cap ranking, report; "Keep on Disc" in the web.

Disc side:
1. `catalog.db` and delta fetch.
2. Sync worker: manifest diff, `.part` downloads, verify, rename, `index.tsv`, deletion rules,
   charging/battery/card rules, one rescan per pass, playlists into song.db + `.m3u8`.
3. Cadence > Sync screen: mode presets, cap, progress, last report.

### Phase 3: streaming

Cadence side: `songs/prepare` (warm transcode + read-ahead).

Disc side: Cadence browse screens on the round display (Liked, Playlists, Albums, Artists, Search over
`catalog.db`); stream cache; streamed queue owner; next-song prefetch; play from card when synced.
Experiment E1 (progressive play) on a test device.

### Phase 4: remote control

Cadence side: hub `kind: "disc"`, `/api/disc/v1/live`, `state`, `ack`, `POST /api/live/command`, Disc
panel in the Devices dialog (play/pause, next, prev, seek bar, volume, battery, storage), "Play on
Snowsky Disc". Discord presence driver for Disc tabs, `POST /api/disc/v1/cover`, "Show on Discord" in
the Discs card and in `hello`.

Disc side: SSE client, command dispatcher to IPC frames, state reporter, remote settings and volume
clamp, open/close rules of 8.5. "Show on Discord" switch, cover hash + one-time upload for the
Disc's own files (8.7).

### Phase 5 (optional)

Likes from the Disc (favourite toggle on a Cadence song -> `PUT /api/likes` through a NEW Disc route),
Cadence likes <-> diskOS Favourites, Listen together on the Disc, progressive streaming if E1 passes.

---

## 14. Open questions for the owner

| # | Question | Default proposed here |
|---|---|---|
| Q1 | Is the Cadence server reached over the internet (HTTPS on the VPS) or also on the home LAN? Should plain HTTP on a LAN ever be allowed? | HTTPS only; LAN HTTP behind an explicit switch, off |
| Q2 | Default sync format: keep originals (passthrough, FLAC/Opus as they are), or always MP3 320 to save space? | Passthrough with safe transcodes (6.2) |
| Q3 | Should plays of the user's own files on the card (not from Cadence) go into Cadence's history (as `local:` songs)? | Yes, with a switch on the Disc |
| Q4 | Smart playlists on the Disc: evaluate rules on the server (more server work, always fresh) or have the web upload the song list when it changes (simpler, stale until the web opens)? | Web uploads the list, server evaluation later |
| Q5 | Should liking a song on the Disc like it in Cadence, and should Cadence likes become diskOS Favourites? | Phase 5 |
| Q6 | Plays queue on internal storage (`/usr/data`, survives card removal) or on the card? | `/usr/data`, capped at 2 MB |
| Q7 | May the Disc set its own clock from Cadence's time when it is clearly wrong? | Off in v1 |
| Q8 | Remote volume cap: what level is safe on your headphones (0..120 scale)? | 90 |
| Q9 | Liked songs list as one big NDJSON line, or paged like the other records? | One line, parsed in chunks; page it if over 1000 likes |
| Q10 | Size cap mode ranking: liked > kept playlists > picks > most played > newest. Right order? | As stated |
| Q11 | Stream quality default: MP3 320 or 192 (faster start on 2.4 GHz)? | 320, auto-drop to 192 after slow downloads |
| Q12 | Should the Disc keep the remote channel open while paused on battery (reachable but more drain), or close after 10 minutes? | Close after 10 minutes |
| Q13 | One Disc per account, or several (a second Disc, a friend's)? | Several; each has its own settings |
| Q14 | Telegram lists only 200 files and Navidrome 5000 today. Raise those limits for the Disc's whole-library mode? | Leave as is in v1, note in the sync screen |
| Q15 | Discord covers for your own files on the card: only send covers that are already a JPEG under 256 KB, or add a JPEG encoder to diskOS-artdec so every cover can go? | Only ready JPEGs in v1 |
| Q16 | Discord pause grace: 30 s (what you asked, and `docs/discord.md`) or 3 min (what the web code does today)? One value for both | 30 s, and fix the web to match |

---

## 15. Unverified items to test on a device

| Item | Why it matters |
|---|---|
| `mq_player` playing an `http://` path in local mode | Would allow true streaming without a cache file |
| Progressive play of a growing file (E1) | Adopted in 1.0.1; confirm mq_player stops (not skips) at the end of a part, and the stall restart |
| Opus stereo playback reliability on V2.57 | Passthrough of YouTube-downloaded songs |
| Rescan time for a card with a few thousand files, and its effect on the playing queue | When sync may rescan |
| MP3 vs AAC vs Opus decode CPU on the X2000 | Stream format choice |
| Real Wi-Fi throughput of the BCM43438 at home | Stream start time, prefetch depth |
| Free space and write endurance of `/usr/data` | Plays queue location |
| SHA-256 speed with mbedTLS on the X2000 | Hash-while-writing cost |
| Whether stock's Automatic Time sync runs on every Wi-Fi connect | How often the clock is already right |
| Next/previous IPC frames in a reserved-slot queue | Remote next/prev on streamed songs |

---

## Built: the Disc client

Protocol: Cadence's `docs/linked-devices.md`, protocol 1 (revision 2; revision 2 changed the server's Opus output
only). Requests go to `/api/device/v1/*` with `Authorization: Bearer ld_…` and `X-Device-Client: 1`.

Files: `ui/cadence_proto.c` (parsers and JSON writers, no I/O; `ui/tests/cadence_test.c`), `cadence_http.c` (HTTP/1.1
over `remote_tls.c`'s mbedTLS, plain HTTP only with **Allow unencrypted** and only to private addresses),
`cadence_store.c` (the catalog: SQLite on the card, `.diskos/cadence/catalog.db`), `cadence.c` (the service: worker
threads, link, hello, library deltas, sync, plays, live stream, covers), `cadence_play.c` (UI thread: the Cadence play
queue, play tracker, state reports, remote commands, Bluetooth next/previous), `cadence_ui.c` (the screens).
`tools/cadence_mock.py` is a small linked-devices server for tests (`--extra N` for a large library, `/mock/throttle`
for 429s, `coverMissing` when Show on Discord is on).

- **Description** (3.6, the Disc's choices of section 14): name "Snowsky Disc", model "FiiO Snowsky Disc", the
  firmware (`V2.57`), client `diskOS <version> / cadence 1`, icon `album`, formats mp3 flac m4a ogg opus, 192 kHz /
  24 bit, `mono: false`, `artSize: 360`, `playlist: "m3u8"`, `folder: "Cadence"`, the microSD's total and free bytes,
  `volumeMax: 120`, stream, sync, remote, plays and presence on. Sent with `link/start`, and with `POST hello` after an
  update (a description revision) and when the card's free space moved by 1 GB or more.
- **Threads.** net (REST), live (SSE, backoff 1 to 60 s), dl (stream downloads) and sync, all at the lowest CPU and
  disk priority. They publish into mutex-guarded mailboxes and wake the UI (`UI_WAKE_CADENCE`); every player command
  is sent from the UI thread (`cadence_tick`, 250 ms).
- **429.** `too_many` holds every REST call, the sync pass and the live stream's reconnect for `Retry-After` (seconds
  or an HTTP date, worked out against the answer's `Date`; 30 s when absent, at most an hour). A manifest answered 429
  leaves the pass waiting and asks again after the hold. Audio downloads keep their own Retry-After.
- **Streaming (progressive, since 1.0.1).** mq_player only plays files, and diskOS has no DAC path of its own
  (`audio_decode`/`audio_feed` only send to AirPlay speakers), so the Disc plays the file while it is still being
  written (experiment E1, adopted). The download goes into `/tmp/sdcard/.diskos/cadence/stream/` under a readable name,
  `Title - Artist [8 hex of the key].<real ext>` (FAT-safe, cut at 100 bytes; `cad_stream_name`), never shown: the
  title, artist, album and duration on Now Playing, Home, Up Next, toasts, state and Discord come from the catalog
  (`ipc_set_track_override`, applied to every player frame for that path). The player starts once
  `cad_stream_need()` bytes are held: 3 s of audio when the download is faster than 1.25x the bitrate, more when it is
  slower, so the end of the part is never reached at the measured rate (first audio in about 0.5 s at 300 KB/s,
  against about 31 s for the whole 9.6 MB file before). Byte ranges held are tracked (`cad_ranges`) and saved in
  `stream/index.tsv` (`file key part prefix etag`), so a part resumes after a restart with `Range` + `If-Range`. A
  seek beyond the held bytes waits (the Loading pill) while the download jumps there with a new `Range` request,
  then seeks. A stall (the player stopped before the end, the held bytes at its position) shows the pill and starts
  the song again where it stopped once 4 s more are held. Network errors: 4 quick tries for a song not started; a
  part already playing waits about 40 s (8 tries, backoff to 8 s) for Wi-Fi to come back. The whole file is checked
  against `Repr-Digest` at the end (one fresh download on a mismatch). The next song is fetched as soon as the current
  one is complete and warmed with `songs/prepare`; 503 + `Retry-After` is waited out. The cache keeps 300 MB or 10 %
  of the free space, oldest first, never the current, next or downloading file. Two slow downloads in a row switch
  to the low profile. A song on the card plays from the card. The log says `play i/n after X ms (part|whole file)`,
  `first audio X ms after the tap`, `stall at …`, `seek to … asking for it`, `stream ready: … (N bytes in M ms)`.
- **The end of a song.** In Single mode V2.57's player may report position 0 once it stops, so the last position is
  not enough. `cad_end_check` (tested in `cadence_test`) takes the highest position reached, the position now, idle
  time, play time and whether the user paused: `position at the end`, `stopped after the end` (back to 0 after
  reaching the last 8 s), `track gone`, `time played` (no position frames at all). `cadence_tick` runs every 250 ms
  from the main loop's timers, screen on or off. Each end logs `queue: song i of n ended (<signal>)`; the next song is
  usually already whole, so it starts in under 100 ms.
- **Covers on Now Playing.** A Cadence song (streamed, or synced without a picture of its own) gets its catalog cover
  from `GET art/:ref?s=360`, kept under `.diskos/cadence/art/<sha1 of the ref>.jpg`; the art worker (`ui.c`) tries it
  first, and reads the file's own picture only once the file is whole (never a growing part), so the cover, the
  thumbnail and Material's backdrop come from it. Cadence scales covers keeping their shape (a 16:9 video thumbnail
  stays 16:9): `diskos_artdec` centre-crops every picture to a square before resampling (EXIF orientation after;
  a centre crop does not depend on it), once, into the art cache. Checked with wide, tall, tiny, huge, PNG and
  progressive JPEG covers (`tools/cadence_mock.py`'s "Video Uploads"). It is not tied to Online Album Art.
- **Cadence songs are not in the Library.** Synced and streamed songs belong to Cadence's screens only: the scanner
  leaves out `Cadence/` (any folder holding `.cadence/`, and every folder the Disc synced into, listed in
  `/usr/data/cadence/scan_exclude.txt`) and `.diskos/`, and removes their rows (and any playlist or sheet file row:
  `.m3u .m3u8 .pls .cue`) on the next scan. Sync never asks for a rescan and no longer makes diskOS playlists from
  `.m3u8` files (the ones it made before are deleted once). A check 15 s after start counts such rows and runs one
  cleaning scan when playback is paused or the screen is off (`library: N row(s) are not the Library's`, then
  `scanner: removed N row(s) …`). Favourites and playlists of the user's own songs are kept (the scan keeps rows by
  path). This was the cause of "every song twice": the rescan after each sync indexed `Cadence/` copies. Synced files
  still play by path from Cadence's screens.
- **Names without extensions.** `ui/dispname.c` strips known audio and playlist extensions (mp3 flac wav ogg opus
  m4a aac alac ape dsf dff wma aiff m3u m3u8 pls cue and a few more, any case) wherever a title falls back to a file
  name: the database's titles, the player's frames, the folder browser, Up Next, the catalog. Sorting and file-type
  icons still use the real name. A tap on a playlist file, a missing or empty file answers "Can't play this file."
  (`ui: refused to play …`) instead of sending it to the player.
- **Cover only.** Full-bleed (the 360 px circle, no ring or margin; 360x360x4 = 518 KB buffer, about 0.6 ms to
  rotate and 0.5 ms to redraw a frame in the preview). It turns from one play state, the one the play key shows
  (local, Cadence, Cast/AirPlay, headset, remote), coasts to a stop on pause and then pauses its frame timer.
- **Link to an old Cadence.** A 404 on `link/start` is checked: an old `/api/disc/v1` or a web page titled Cadence
  says "Cadence on this server needs updating."; anything else "No server at this address."

- **Next and previous.** In Single mode the stock player's next/previous have nowhere to go. While the Cadence queue
  plays, the Disc's volume keys set to "track" (Settings, Controls: press, double press or long press; read from the
  x2000_key events on V2.57) and Bluetooth headphones' next/previous (BlueZ calls the player's MPRIS `Next` /
  `Previous`, watched with `dbus-monitor --system` while the queue plays) move the Cadence queue.
- **Sync** (6.6): Wi-Fi only, battery rules, `If-None-Match` with the last complete pass's ETag (kept on the card in
  `Cadence/.cadence/manifest.etag`, so a reboot does not diff the whole manifest again), mode `off` never diffed, a
  card from another account untouched until **Use this card**, removals only when the size matches the index and the
  manifest ended, downloads through `incoming/*.part` + rename (safe on power loss), journaled `index.tsv`, covers,
  kept playlists as `.m3u8` (for a computer; not imported as diskOS playlists since 1.0.1, and no rescan), a report at the end. `sync.folder` (1 to 3
  parts) is followed: manifest paths must be under it; files already synced under an earlier folder are moved by the
  next pass. The index stays in `Cadence/.cadence/`.
- **Plays.** `/usr/data/cadence/plays.jsonl` (append + fsync, 5000 kept), sent once a play counts and at its end,
  100 per call, with the server's clock when known. Ids `d<device>-<boot>-<counter>`, the counter following the uptime
  so a UI restart never repeats one; `via` is `storage` or `stream`.
- **Remote and Discord.** Commands come over the live stream (tab `device-<id>`) and are acked (`busy`, `not_found`,
  `offline_source`); the volume is clamped to the Disc's remote limit again. State reports (`state` and `device`)
  drive the Devices dialog and the server's Discord presence. For the Disc's own files the state carries `coverHash`
  (the SHA-256 of a JPEG of at most 256 KB beside the song: `cover.jpg`, `folder.jpg`, `front.jpg`, `album.jpg`...);
  a `coverMissing` answer uploads it (`POST cover`) and sends the state again, once per picture. Show on Discord and
  remote control are set in Cadence; the Disc shows them.
- **Lists.** Songs, albums, artists, playlists and their pages are virtual lists (`rowpool.c`): the catalog is read a
  window of 120 rows at a time, so a library of any size scrolls to its end (search shows its first 600 matches). The
  rows are Material's linked rows, the list ends inside the circle, and CJK titles go through the theme's font chain.

Tested in the host preview (`DISKOS_PREVIEW_NET=1`) against the mock (914 songs with Japanese titles, 429 with
`Retry-After`, `coverMissing`, a fake `dbus-monitor` sending `Next` and `Previous`) and against the real Cadence server
(`linked-devices` branch, run unmodified from its test helpers with songs served from memory): link by code with the
description, library, browse, stream and play to the next song, sync into the sandbox card (whole library, picks,
`sync.folder` set to `Music/Cadence` and back), remote `playSong` and `volume` (clamped to 90) with acks, state
reports in the Devices dialog, plays in the history with the Disc's name and icon. Screenshots: `docs/assets/cadence/`
(Material, and Halo for a plain theme).

1.0.1 was checked in the preview against the mock (`--kbps 320 --rate 300` for a throttled server, `--secs 12`
for a three-song queue played to its end with the screen off) and against the real Cadence (main, from its test
helpers): see the screenshots `stream-*.png`, `no-extensions*.png`, `cant-play-file.png`, `cover-only-full-bleed.png`,
`link-needs-updating.png`, `real-server-queue.png`. The preview's fake player does not starve on a part, so the stall
path is proven by its logic and the Wi-Fi drop test (download resumed by `Range` after 12 s off) only.

Bluetooth DAC (not Cadence, same release): `ui/btsink.c` + `btsink_proto.c` (`ui/tests/btsink_test.c`). In the
Bluetooth DAC source the stock player is an A2DP sink and `bluetoothd --plugin=a2dp,avrcp` runs (RE_CATALOGUE
"Bluetooth"; the V2.57 `libbluealsa_play.so` has the SBC/AAC/LDAC sink decoders). BlueZ's AVRCP controller publishes the
phone's player as `org.bluez.MediaPlayer1`; a `dbus-monitor` child (PropertiesChanged, arg0 MediaPlayer1) and one
`dbus-send` GetManagedObjects/GetAll read Track, Status and Position, published as the playback facade's
`PB_SRC_BTSINK` view (Now Playing, Home, saver, Cover only's turning). Play/pause, next and previous call the phone's
Play, Pause, Next, Previous; seek is refused (AVRCP has none), the volume stays the Disc's. Log: `btsink: on`,
`player /org/bluez/hci0/dev_…/playerN`, `playing: "<title>" by …`, `Pause`/`Next`. Preview:
`DISKOS_PREVIEW_BTSINK=1` with fake `usr/bin/dbus-monitor`/`dbus-send` in the sandbox
(`bluetooth-dac-now-playing.png`). Hardware only: that V2.57's bluetoothd in sink mode creates `MediaPlayer1` for the
phone (the avrcp plugin is loaded; the D-Bus policy must let root watch org.bluez signals), the phone's metadata
(Android sends it over AVRCP 1.3+), Next/Previous reaching the phone, and whether the stock player also sends title
frames in this mode (then they agree). No cover: BIP needs obexd, absent on V2.57.

1.0.2 (epoch 3), from the owner's Disc log:

- **The play key in Cover only.** The stock player reads the x2000_key buttons itself (`/dev/input/event0`, not
  grabbed) and toggles at once; the UI only saw it later, when the position frames stopped (up to 1.6 s grace), and
  then Cover only coasted for about 4 s, so the owner pressed again and it turned on. Now the UI's key reader treats
  the play key (code 250) as a toggle of what the screen shows, asks the player for its state 350 ms later (`0202`)
  and follows that report (`ui/playstate.c` `pptruth_t`: the press shows at once, a report agrees at once or
  overrules it after 300 ms, the press is forgotten after 2.2 s). The coast is twice as fast. Log:
  `key: play/pause (code 250, value 1): the stock player toggles, the play key shows it at once`; other keys only in
  Debug Mode (`key: volume up (code 251) …`).
- **Slow local starts.** From the player's own log (`fiio_player.log`, ms stamps) a Library tap spent about 1.1 s in
  our `0666`/`0657` preamble (close and reopen the output, set LOCALPLAYER again) and about 2.1 s in the stock player
  decoding the song's embedded 2000 x 2000 PNG cover before `[START]`. The preamble is now skipped when the player
  already has a local song loaded in LOCALPLAYER (`play: no 0666/0657 preamble …`; it is still sent from idle or
  after another source, where V2.40 needs it). The cover decode is stock: smaller embedded covers (or JPEG) start
  faster. Each play now logs `play: sent X ms after the tap (Library|Up Next|next|previous|Cadence)` and
  `play: first audio X ms after the tap (…)`.
- **Loading shown.** While a song is starting the play button's icon becomes the kit's shape loader (after 300 ms,
  for at least 500 ms, then the icon springs back): Now Playing (large), Home's mini player (small) and, in Cover
  only, a small loader in the middle of the cover (`loader-now-playing.png`, `loader-home.png`,
  `loader-cover-only.png`). Preview: `DISKOS_PREVIEW_START_MS` and `DISKOS_PREVIEW_0657_MS` make the fake player as
  slow as the Disc (`ui/preview/README.md`). With 1100 ms for `0657` and 2100 ms to start, a Library tap while paused
  went from first audio at 3320 ms (preamble sent) to 2220 ms.
- **Cadence synced songs.** `play 4/4 after 126 ms (whole file)` is the file handed over; the rest up to `first
  audio 1623 ms` was the same `0657` (1.1 s) and the stock cover decode, so it gains the same.
- **Log findings, no change needed.** `verify /usr/data/mq_ui: size … != … -> quarantined -> installed verified
  mq_ui from embedded … build trial` is the OTA's normal path when the running file is the previous build; the trial
  is promoted on the next start that runs it healthy (`ota: PROMOTED …` in `/usr/data/diskos_install.log`).
  `mq_open /player fail` and `Failed to kill daemon` at boot come from `wifi_up.sh` and the player starting after
  the UI (now logged as `ipc: /player is not there yet …`). Bluetooth DAC: a phone's first report with "Not
  Provided" or an empty title now shows the player's name (or "Phone"), never "Not Provided".

1.0.3 (epoch 4), from the owner's report on 1.0.2 ("still long when starting a song, the spinner is not centred on
the button"):

- **The loader off centre (Now Playing).** The loader is a child of the play key, and the Now Playing play key is a
  76 px glyph label whose padding centres its icon (`glyph_box`: 17 px on top, 2 px on the left, -2 px on the right).
  LVGL 9 centres a child in its parent's content box, which that padding moves, so the shape sat 8 px low and 2 px
  right (measured in the preview: centroid offset +1.0..+2.0 x, +6.8..+8.0 y over 16 frames). `m3_loader_center()`
  now places it on the key's whole box (`m3g_center_offset`). Second, smaller cause: each shape turned about its 100-unit
  box centre, not its own centre (the pentagon's area centroid is 3.7 units low, so it circled 1.4 px), and the oval's
  tips (57.8 units from the centre) were clipped by the 40 px image when turned. The shapes are now moved so their area
  centroid is the centre they turn about, and the image is sized to the farthest point (46 px large, 24 px small,
  `m3_loader_geom.h`, `ui/tests/m3_loader_test.c`). After: Now Playing 0.0 / 0.0 px, Home +0.0 x / +0.3 y, Cover only
  +0.0..+0.1 px (Home and Cover only were already within 0.6 px; no padding there). Crops with the key's centre
  marked, eight frames each: `loader-centre-{now-playing,home,cover-only}-{before,after}.png`.
- **Start time.** How much is the cover: of a Library tap measured on the Disc for 1.0.2 (paused, a 2000 x 2000 PNG
  embedded cover), about 2.1 s of the 2.2 s to first audio is the stock player decoding that cover before `[START]`;
  the owner chose to leave it (no shim, no player setting, no file changes). What is ours, looked at again:
  - the preamble is already skipped under a loaded song; from idle (nothing loaded, or after another source) it stays
    (V2.40 and V2.57 need 0666/0657 there, or the play can hang trying a Bluetooth output).
  - fixed: a type-5 play (a playlist, an album or artist plan, a Cadence song) from idle on V2.40 / V2.57 sent
    0657, then the whole 0666 + 0657 preamble: two work-mode inits in a row. The first one is now left out when the
    preamble follows (`type5_workmode`, log `play: one 0657 (the 0666/0657 preamble follows)`).
  - DB work before the send, the play frame and the loader cost 20 ms on the PC from the release of the finger (66 ms
    after the touch-down with the preview's 80 ms tap); the Disc's numbers come with the new log line.
  - our cover decode (diskos-artdec) is asked when the player reports the new song and is cached once per file
    (`artcache`); the next songs' covers are made ahead at nice 15. Cadence already fetches the next song ahead.
  - a new line per play splits the time: `play: split (Library): tap 0, sent 66 ms, song reported 1167 ms (+1101),
    cover asked 1167 ms, first audio 3305 ms (+2138)` (from idle in the preview with `DISKOS_PREVIEW_0657_MS=1100`,
    `DISKOS_PREVIEW_START_MS=2100`; `(after 0666/0657)` when the preamble went out). The song report is the nearest the
    UI sees to the stock `[START]`: on the Disc, a large gap between it and first audio is the cover decode; a gap
    between sent and the report is the preamble or the list build.
- **Quick Settings: the player.** A full-width pill above the brightness bar: the note in a primary circle, title ·
  artist on one line (scrolling when long, cut with "..." when Animations are off), the small play state at the right
  end (graphic_eq while it plays, pause while paused). A tap closes the drawer with its own animation onto Now Playing,
  which takes the drawer's place in the history (Back goes where the drawer was pulled from). Nothing loaded: it stays,
  dimmed, "Nothing playing", and a tap does nothing, so the layout never moves with the music. It is shown whenever the
  stack still clears the round top edge with it: always with the default layout; with the transport row on only up to
  three tiles (with the transport row and four to five tiles there is no room). Terminal lays the drawer out itself and
  has no pill. Screenshots: `qs-player.png`, `qs-player-paused.png`, `qs-player-nothing-loaded.png`, `qs-player-tap.png`
  (tap, the drawer going up, Now Playing, Back to Home). Preview: `DISKOS_PREVIEW_IDLE=1` starts the fake player with
  nothing loaded.

1.0.4 (epoch 5), from the owner's report on 1.0.3 (the Quick Settings pill, "Pause the music first" while paused,
scrolling not smooth, scrolls taken for Back, the Bluetooth DAC showing an old song):

- **Quick Settings: the player tab.** The full-width pill is gone. A small tab (64 x 32, 8 px extra click area: an 80 x 48
  touch target) sits centred above the brightness bar: round top, nearly flat bottom (a 4 px radius foot), one
  Material Symbols Rounded icon (audiotrack), filled and primary while a song plays, outlined while paused. Nothing
  loaded: 50 % and not clickable; the tab is always there, so the layout never moves. It fits every tile count and the
  transport row (the stack's top is 48 px instead of 44 px: tab at y 8 with the transport row and five tiles, where
  the circle's edge is at x 127 and the tab spans 148..212), so the 1.0.3 rule that hid the pill is gone. A tap still
  closes the drawer onto Now Playing and Back returns where the drawer was pulled from. Terminal has no tab (it lays
  the drawer out itself). Screenshots: `qs-tab-playing.png`, `qs-tab-paused.png`, `qs-tab-nothing-loaded.png`,
  `qs-tab-transport.png`, `qs-tab-6-tiles.png`, `qs-tab-tap-1..4.png` (tap, Now Playing, Back).
- **Icons centred on their ink.** LVGL centres a label's line box, not its glyph: a Material icon's ink sits where its
  font's ascent and descent put it (1.5 to 3 px high in a 46 to 56 px key), and a content-sized label centred in a
  button inherits that. `ui_glyph_center_box()` (fixed-size labels) now pads from the glyph's own metrics (box_w,
  box_h, ofs_x, ofs_y against line height and baseline) so the ink box is centred exactly in the label's box, translate
  cleared; the play triangle is centred by its weighted centroid instead (`ui_glyph_optical_dx`, read from the glyph's
  bitmap), so it looks centred, not its bounding box. The theme's `glyph_box` calls it, so do Now Playing's side keys
  after their font switch and the Quick Settings transport keys. Measured on preview screenshots with
  `tools/glyph_centre.py` (ink box centre / weighted centroid, px, + = right / down; crops in `centring/`):

  | Icon | Before | After |
  |---|---|---|
  | QS player (1.0.3 pill, note in a 32 px circle) | 0.0 / 0.0 x, 0.0 y; centroid -0.5 x, -4.4 y (the note's head is low-left, its flag high) | tab: 0.0 x, 0.0 y; centroid -0.2 x, +0.8 y (playing, paused, nothing loaded, transport) |
  | QS transport pause | 0.0 x, -3.0 y | 0.0 x, 0.0 y |
  | QS transport previous / next | 0.0 x, -1.5 y | 0.0 x, +0.5 y (odd ink height in an even box) |
  | QS tiles (Wi-Fi, Bluetooth, EQ, Search, Rescan) | 0.0 .. 0.5 | unchanged |
  | Now Playing previous / next | +-0.5 x, +2.0 y | +-0.5 x, 0.0 y |
  | Now Playing top chip (Cover only) | -1.5 x | -0.5 x |
  | Now Playing heart, queue, output | 0.0 .. 0.5 | unchanged |
  | Now Playing pause / play | pause 0.0; play not measured before | pause 0.0; play: box +3.0 x, centroid +0.4 x (optical) |
  | Home mini player pause / play, search | 0.0; play box +2.0 x, centroid +0.7 x | unchanged (the play triangle was already placed by its centroid) |

  The 0.5 px left are an odd-width ink in an even box (a half pixel cannot be drawn). Preview:
  `DISKOS_PREVIEW_GLYPHS=1` (ui/preview/README.md).
- **"Pause the music first" while paused.** Root cause: Install, the restart prompt and the automatic check and
  download all asked `ota_pcm_running()`, which is true as soon as any `/proc/asound/card*/pcm*p/sub*/status` says
  `state: RUNNING`. On the Disc the stock player most likely keeps its playback substream open and RUNNING through a pause (it
  writes silence or simply does not stop the stream), so a paused Disc looked like it was playing. Now one gate
  (`play_gate`, `ui/playgate.c`, `ui/tests/playgate_test.c`) decides:
  1. the UI's own play state (the play key's, every source: local, Cadence, Cast, AirPlay, Bluetooth DAC) is playing:
     playing;
  2. something is loaded (a song on Home / Now Playing, a receiver, a source other than local) and the UI says paused:
     not playing, whatever the PCM says;
  3. nothing loaded: a substream counts only if it is RUNNING and its `hw_ptr` or `appl_ptr` moved between two reads
     about 200 ms apart (Install and the restart prompt read twice; the background gates compare with the previous
     tick's read, 0.1 to 3 s old, and hold off one tick when there is none).
  Install logs which signal said playing: `ota: Install refused, playing: ui (local)` or `... playing: pcm
  /proc/asound/card0/pcm0p/sub0/status (hw_ptr N, appl_ptr N, moving)`; an allowed Install under a RUNNING substream
  logs `ota: Install allowed (ui not playing); <path> RUNNING, hw_ptr N, ignored`. The restart prompt logs
  `ota: restart prompt held, playing: ...`.
- **Smoother scrolling.** Measured in the preview with the new `scroll:` line (one per gesture, `DISKOS_M3E_FRAMETIME=1`
  or Debug Mode): Songs, Artists and Settings all ran at 29 to 31 frames a second with 33 to 61 ms between frames,
  while one redraw cost 0.13 to 0.20 ms (82 000 to 86 000 px, the list's area) and LVGL's whole pass 0.06 to 0.7 ms.
  No full-screen invalidation, no per-frame relayout: the cause is the tick. LVGL redraws and steps animations every
  33 ms (LV_DEF_REFR_PERIOD), and a fling moves the list by a fixed step per animation tick, so the coast is 30 steps a
  second with whatever jitter the loop adds. While a list moves under the finger or coasts (`ui/scrollfeel.c`), the
  display refresh, the animation timer and a polled touch read now run every 16 ms, the fling's per-tick loss is 5 %
  instead of 10 % (the same decay per second), and the fling's start speed is rescaled from "px per touch read" to
  "px per 16 ms tick", so it travels as far and as fast as before. At rest everything goes back to 33 ms. After: 60 to
  66 frames a second, longest gap 16 to 17 ms (one 44 ms gap, a cover load). `DISKOS_SCROLL_FAST=0` turns it off for an
  A/B. On the Disc a redraw is about ten times the PC's; if it exceeds 16 ms the frames simply come as fast as they
  can (the `scroll:` line says so).
- **Strict edge swipes.** The owner's log showed thumb scrolls near the left edge taken for Back (`TAP x=0 y=155` then
  `BACK swipe sx=11 dx=318 dy=0`: the panel's first sample at the glass edge, and a rule that looked only at the end
  points). `ui/gesture.c` (`ui/tests/gesture_test.c`, recorded-style paths) now asks of Back: a start within 34 px of the
  round left edge (measured from the circle at that row), a direction read over the first 24 px of travel that is to the
  right with |dx| >= 2.5 |dy|, still that steep at the end, dx >= 90, no sample jumping more than 140 px (the glitch),
  and no list scroll under the gesture. Once Back (or Home) is recognised mid-gesture the list lets go
  (`lv_indev_wait_release`); once a list scrolls, Back is off. Home: from the bottom band, early direction up, steep;
  the Quick Settings pull: from the top 40 px, early direction down (or 12 px steep before it is decided), no scroll.
  Now Playing's left / right page swipe needs a horizontal early direction. A refused Back logs `BACK refused sx= sy=
  dx= dy= dir= jump= scrolled=`.
- **Bluetooth DAC: "Phone audio".** A phone playing a video or a Reel streams A2DP while its media player (the music app
  AVRCP still reports) says paused, or has no player at all, so Now Playing showed the last song, paused, while sound
  came out. The Disc now also watches `org.bluez.MediaTransport1` (State `active` / `idle` / `pending`) and the
  ObjectManager's InterfacesAdded / Removed, and keeps Device1's Alias (else Name). When the transport is active while
  the player is paused or stopped for 5 s (at once when there is no player), Now Playing shows "Phone audio" and the
  phone's name, the generic note, no time, no ring, no previous / next, and only a pause key (it sends AVRCP Pause, no
  optimistic flip). It returns to the song when the player says playing or reports a new song, and a stream going idle
  shows the last song paused again. A player replaced (`player0` gone, `player1` added) keeps the transport and the
  phone's name. `ui/btsink_proto.c` (`bsk_phone_audio`, tests in `ui/tests/btsink_test.c`), preview run with
  `ui/preview/fakedbus/`: `bluetooth-dac-1-last-track.png` (paused song, stream just started),
  `bluetooth-dac-2-phone-audio.png`, `bluetooth-dac-3-track-again.png`.

To check on the Disc (the preview cannot):
- the tab and its icon on the real panel (sharpness of the 0.5 px cases); a tap from each screen, Back after it;
- Install while paused on a local song: allowed, and in Debug Mode the `ota: Install allowed ...; ... RUNNING` line
  confirms the paused-but-RUNNING substream (the root cause above, so far inferred from the symptom); while nothing is loaded and nothing plays, the
  pointers should be still; while the Disc plays, `Install refused, playing: ui (local)`;
- `scroll:` lines in Debug Mode on Songs (a long list) while dragging and flinging: fps, redraw ms on the X2000, and
  whether a fling coasts as far as in 1.0.3;
- edge swipes: Back from the left edge at several heights; thumb scrolls near the edge must log `BACK refused`; Home
  from the bottom, the drawer pull from the top;
- Bluetooth DAC with a phone: `dbus-monitor` on the Disc's system bus with the transport rule (is MediaTransport1's
  State sent as PropertiesChanged by the Disc's BlueZ?), the 5 s delay against a Reel's start, Device1 Alias, whether
  AVRCP Pause reaches a video app, InterfacesRemoved when the phone's music app quits, and the bluealsa PCM (not used:
  the transport's State is enough if BlueZ sends it).

Not done yet: covers embedded in the Disc's own files (only a sidecar JPEG is sent for `coverMissing`), HEAD before
GET, Keep on device for a playlist from the Disc, hardware next/previous on firmware other than V2.57 (no key reader
there); the AVRCP watcher is proven in the preview only (`dbus-monitor` on the Disc's system bus is untested) and the key
hook's only preview input is the play key (`key 112 0` or Space; the x2000_key reader opens on the Disc only).

1.0.5 (epoch 6), from the owner's report on 1.0.4 ("scrolling still goes back, mostly when going up", "the scroll
doesn't follow the finger", Reels on the Bluetooth DAC still showing the paused song, "remove the starting popup") and
the Disc's own log (Debug Mode, read-only):

- **The "Back" while scrolling was Home.** The owner reproduced it twice; both times the log says `TAP x=172 y=354` /
  `HOME swipe from screen 29` and `TAP x=205 y=322` / `HOME swipe from screen 3`, each followed by a `scroll:` line
  (the list did scroll), and no `BACK swipe` at all. A thumb scrolling the list up from low on the screen pushes up
  from the bottom edge. 1.0.4's Home rule (`gs_is_home`) asked only for a start at y >= 320 (a full-width 40 px band,
  36 px into the circle at x 205), an early direction up and 60 px: it never looked at `gs.scrolled`, and the
  mid-gesture take (`gs_took`) then made LVGL let go of the list and the release went Home without its time limit.
  Now `ui/gesture.c` holds every touch navigation in one function, `gs_decide()`, which `main.c` calls both while the
  finger moves (the take) and at the release; the screen branches only dispatch. Every rule (Back, Home, the Quick
  Settings pull and close, Now Playing's page swipe) refuses a gesture under which anything moved content (an LVGL
  list scroll, the cover flow's drag, the rim dial), and asks for its axis over the first 24 px (2.5 x), the first
  30 px (|across| <= 0.6 |along|), the whole path (the summed sideways wandering <= 0.6 x the travel) and the end
  (2.5 x):
  - Back: from within 34 px of the round left edge, right, at least 90 px; slower than 700 ms only from the edge band
    (as before).
  - Home: from within 24 px of the round bottom edge and x 120 to 240, up, at least 60 px (or the swipe setting), a
    flick: under 500 ms and at least 0.25 px/ms; never after a scroll. On a list that reaches the bottom of the glass,
    a Home swipe therefore only works where the list cannot scroll (the press starts on something that does not
    scroll, or the list is too short): the list wins, by the owner's rule.
  - The Quick Settings pull: from within 24 px of the round top edge and x 120 to 240; once the drawer follows the
    finger, LVGL lets go of the touch (no list scrolls under the drawer). Closing it by a swipe up: never after a scroll.
  Every navigation logs `<what> sx= sy= dx= dy= dt= scrolled= dir= path=x/y` (`BACK swipe`, `HOME swipe`, `QS pull`,
  `QS close`, `NP hub swipe`, `BACK swipe (Now Playing)`, `BACK swipe (cover flow)`), and an edge slide that was not one
  logs `BACK refused (<reason>) ...` or `HOME refused (<reason>) ...` (start, jump, scrolled, early-dir, short,
  first-30, end-dir, path-vertical / path-sideways, slow). No LVGL `GESTURE` handler or other touch path navigates
  (searched: `LV_EVENT_GESTURE`, `lv_indev_get_gesture_dir`: none; the other `screen_back()` calls are header buttons,
  app flows and the saver's wake). Tests (`ui/tests/gesture_test.c`, 44 checks) replay paths through the same calls as
  the touch loop: the owner's two Home starts pushed up with the list scrolling, 640 thumb paths along the left rim
  from y 120 to 300 and back (5 offsets into the band, 4 end curls up to 220 px right, 4 sample spacings, 8 to 40 ms a
  sample, with and without a scroll), a thumb arc down then right, a zigzag, a bent start, and the real swipes.
- **The list did not follow the finger.** Two causes, both measured in the preview with the new lag figure of the
  `scroll:` line (finger travel minus content travel per read, away from the list's ends):
  1. LVGL starts a scroll only after `scroll_limit` px (18 on the Disc) and then moves the list by each read's step:
     the travel before the start was never applied, so the list sat 18 px behind the finger for the whole drag (the
     preview, 14 px limit, 11 px steps: lag 11 px all along). `ui/scrollfeel.c` now catches the list up with the
     finger over the next reads when the scroll starts (half the gap, at least 6 px a read, only inside the list's
     range), and the limit is 14 px: lag 0 to 0.2 px on average, at most 5 px for two reads.
     `DISKOS_SCROLL_FOLLOW=0` turns the catch-up off for an A/B.
  2. A press on a row the list's edge cuts (the bottom rows on a round screen: exactly where a thumb starts a scroll up)
     focused it, and an LVGL button has `SCROLL_ON_FOCUS`: an animated scroll pulled the row into view while the finger
     dragged, so the list moved at about 0.6 of the finger for a quarter of a second (Settings, a drag up from y 322:
     lag up to 34 px; the culprit was a `scroll_y_anim` on the list during the drag), and a tap on such a row jumped the
     list. The Disc has no keypad focus to keep in view: the touch's press clears the flag on the pressed object and
     its parents before LVGL focuses it. After: lag 0.
  The rim dial for lists (a drag along the outer 34 px ring turned the list like a wheel, clockwise = down, up to 6x
  faster with speed) is off (`RIM_LISTS 0` in `main.c`): on the right half it moved the list against the finger, and it
  was never 1:1. The cover flow keeps its dial. The touch itself is read as it comes (the loop wakes on the panel's
  input and reads it every pass; the Disc's log shows a pass every 5 to 7 ms during a scroll). The `scroll:` line
  now ends with `drag lag max N px, mean M px over K reads (caught up C px)`.
- **Bluetooth DAC with Reels.** The Disc's log during Reels (1.0.4): the music app's `MediaPlayer1` flaps
  `playing 9086` / `paused 9086` / `playing 9087` / `paused 9086` ... (Position frozen), and the one `phone audio` the
  view reached was undone by the next `playing`: 1.0.4 went back to the song on any "playing" and restarted its 5 s on
  every "paused". The transport side was not the problem in that log (at the switch the stream was already active,
  read from `GetManagedObjects`); whether the stock BlueZ sends the transport's `PropertiesChanged` is still not seen
  in a log. Now (`ui/btsink_proto.c`, `bsk_phone_audio`):
  - a song counts as playing only once its Position has run 2.5 s in step with the clock (`BSK_PROGRESS_MS`: a run
    restarts when the value goes back, jumps, or lags the clock by more than 1 s); "Phone audio" ends only on that,
    a new song, or the stream stopping, never on a Status flip;
  - "Phone audio" comes when the stream flows and nothing proved the song moving for 5 s (paused / stopped) or 4.5 s
    (saying playing with a frozen Position, `BSK_FROZEN_MS`: longer than the first poll plus the 2.5 s proof, so a
    real start never flashes it);
  - every second while the source is Bluetooth DAC, `btsink.c` reads the whole BlueZ tree (`GetManagedObjects` with
    `dbus-send`): the transport's State, the player's Status and Position (BlueZ moves a playing Position on by itself
    between the phone's reports, so a real song keeps proving itself; a frozen one falls back to the phone's value at
    every flip) and the objects themselves (one missing from the reply is gone, signal or not). Without a fresh poll
    (3.5 s) a "playing" Status is believed as before;
  - the monitor listens to `PropertiesChanged` on every path under `/org/bluez` (any interface; 1.0.4 matched the
    player and the transport by `arg0` only), the ObjectManager, and `/org/bluealsa` (logged only). BlueALSA runs
    inside the stock player (`libbluealsa_play.so`), so `org.bluealsa` exists only while the sink runs; its PCM1 in
    this build has no `Running` property (`Delay`, `SoftVolume`, `Sampling`, `Transport`... only), so it cannot tell
    whether audio flows: not used.
  Debug Mode logs every raw signal (`btsink: <s.ms> sig path=... member=... <strings and numbers>`), every poll
  (`poll: stream active, player ..., status paused (changed), position 9086 ms (same)`) and Position-only changes; all
  `btsink:` lines carry the monotonic time. Tests: `reels_tests` in `ui/tests/btsink_test.c` (60 s of 750 ms flips
  around 9086 ms, 2 s "playing" stints with BlueZ's moving Position, a steady "playing" with a frozen Position, a real
  start from pause with the stream active, the transport vanishing without a signal).
- **No "Starting..." popup.** The toast after a list play (`ui_play_list_ex`) and Cadence's "Loading..." chip over the
  screen are gone; the play button's loader (1.0.2) is the only loading sign, and it covers Cadence's first bytes, a
  stall and a seek beyond the downloaded part (`cadence_play_loading`). A song tapped in Library, a playlist, the
  folder browser, Search results or Cadence's lists opens Now Playing, where the loader shows; Up Next returns to Now
  Playing. Error toasts ("Couldn't start playback", "Can't play this file.") stay.

To check on the Disc (the preview cannot):
- scroll lists with the thumb from low on the screen, up and down: no `HOME swipe` / `BACK swipe` lines, and the
  `HOME refused (scrolled)` / `BACK refused (...)` lines say why; a real Home flick from the bottom edge's middle on a
  screen that does not scroll there (Now Playing, Quick Settings' screens), a real Back from the left edge;
- the `scroll:` lines' `drag lag` while dragging slowly (expected about 0, at most a few px for a read or two);
- Bluetooth DAC with Reels in Debug Mode: the `sig` and `poll:` lines (how often the Status flips, whether the
  transport's `PropertiesChanged` appears, how far BlueZ's Position moves in a "playing" stint), "Phone audio" within
  about 5 s and staying through the flips, the song back within about 3.5 s of playing music again.
