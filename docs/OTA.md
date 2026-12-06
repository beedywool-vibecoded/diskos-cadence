# Over-the-air updates of this fork

[First install](FIRST_INSTALL.md) | [Install (full guide)](INSTALL.md)

This fork updates its own UI (`/usr/data/mq_ui`) over Wi-Fi from **its own GitHub releases**
(`beedywool-vibecoded/diskos-cadence`), signed with **its own keys**. It never asks upstream (`b0hemia/diskos`) and
never accepts an upstream update: upstream's bundles are signed by upstream's root key, which a Disc flashed from this
repository does not trust, and upstream's `vN.N.N` tags are not this fork's tag form.

## What the Disc does

1. **Check.** With Settings > Device > Updates > **Automatic Update Checks** on (the default), the Disc asks
   `https://api.github.com/repos/beedywool-vibecoded/diskos-cadence/releases/latest`, only when Wi-Fi is up, the UI is
   idle (Home or Settings, screen on), nothing plays and no update is already waiting. The existing rate rules apply
   (`ui/ota_policy.c`): one automatic check right after the setting is first on, then at most one a day, and after a
   restart only once the Disc has been awake for a day. Settings > Device > Updates > **Update diskOS** checks at once.
2. **Download in the background.** If the latest release is a `dc-N.N.N` tag newer than the running Cadence version
   and carries the six assets, the Disc downloads them on Wi-Fi (no dialog), stops if music starts or Wi-Fi drops,
   and tries again later (10 minutes apart, up to 6 times per start).
3. **Verify, then stage.** The download is checked by the read-only verifier `/etc/diskos-ota/diskos-verify.sh`
   against the root public key baked into the read-only system (`/etc/diskos-ota/root.pub.pem`) and the epoch floors
   (`/etc/diskos-ota/epochs`). Only a verified bundle is moved to `/usr/data/updates/pending`.
4. **Ask first.** Settings > Device > Updates then shows **Update ready** with a dot and an **Install** action, and a
   one-time hint says "Update ready. Install it in Settings." Nothing installs by itself.
5. **Install = restart into a trial.** Install asks "Restart now?"; while music plays it says "Pause the music first,
   then tap Install." At boot, `S97diskos_install` verifies the bundle again and starts it as a trial. After a few
   minutes of real playback (or a "Keep" answer) it is kept; if it fails to start, or the user picks "Go back", the
   Disc rolls back to the previous build by itself.

Screenshots (host preview, Material): `docs/assets/m3e/material-ota-update-ready.png`,
`material-ota-install.png`, `material-ota-pause-first.png`, `material-ota-device-info.png`.

## Versions and epochs

`ui/version.h` holds both numbers; `tools/ota-release.sh` reads them and refuses a binary that was not built from
them (the `diskos-cadence-release version=... epoch=...;` marker in `mq_ui`).

- `CADENCE_VERSION` (`N.N.N`): this fork's release. The tag is `dc-<CADENCE_VERSION>`, the manifest's `version` is the
  same, and the Disc only takes a strictly newer one. Device Info shows `1.2.3 · Cadence 1.0.0` (`DISKOS_VERSION` is
  the upstream diskOS release the fork is based on).
- `CADENCE_EPOCH`: the manifest's `epoch`, **one more on every release**. The Disc refuses a bundle below the floor
  baked at flash time (`MIN_UI_EPOCH`, the installer's `DEFAULT_MIN_UI_EPOCH`, today 1) and below the last accepted
  epoch + 1, so an old signed bundle can never be replayed.

| Release | `CADENCE_VERSION` | `CADENCE_EPOCH` |
|---|---|---|
| First install with the fork's key (this baseline) | 1.0.0 | 1 |
| Next release | 1.0.1 (or 1.1.0) | 2 |

## Keys

| File | Where | What |
|---|---|---|
| Root private key | `~/.local/share/diskos-cadence-ota/root.key.pem` | Signs leaf keys' authorizations only. Never in a repository. |
| Root public key | `payload/diskos-root.pub.pem` (committed) | Baked into every image the installer builds without `--no-ota` as `/etc/diskos-ota/root.pub.pem`. |
| Leaf private key | `~/.local/share/diskos-cadence-ota/leaf1.key.pem` | Signs each release's manifest. |
| Leaf authorization | `~/.local/share/diskos-cadence-ota/leaf1.keyauthz` (+ `.sig`) | Made once by the root key; shipped with every release. |
| Release assets made so far | `~/.local/share/diskos-cadence-ota/releases/dc-1.0.0/` | The dry run of the flashed baseline (`payload/mq_ui` of commit "payload: the UI with Cadence, the Material fixes and this fork's own updates"), not published. |

The folder is mode 700 and every file in it 600. P-256 (prime256v1) keys, SHA-256 signatures.

Root public key SHA-256 (of `payload/diskos-root.pub.pem`):

```
febc7898aa7eab11750af3be1f8c37b05954d1352e83cf527c9162201e9483f0
```

> **Back up `~/.local/share/diskos-cadence-ota/` now** (an encrypted USB stick or a password manager; two copies).
> Losing the **root private key** means no new leaf key can ever be authorized: when the leaf key is lost or must
> be replaced, Discs can then only be updated by flashing again with a new root key. Losing only the leaf key is
> fine while the root key exists (rotate it, below). Anyone with the root or leaf private key can sign an update
> every Disc flashed from this repository will install: never commit, upload or share these files.

## Making a release

1. Bump `CADENCE_VERSION` and add 1 to `CADENCE_EPOCH` in `ui/version.h`; commit.
2. Build `mq_ui` with the pinned Docker builder ([DEV_WORKFLOW.md](DEV_WORKFLOW.md)) and copy it to
   `payload/mq_ui` (so a fresh install and the update are the same build); commit and push.
3. Dry run (the default; nothing leaves the computer):

   ```bash
   tools/ota-release.sh                       # or --ui path/to/mq_ui --out some/empty/folder
   ```

   It writes the leaf authorization the first time (`--key-epoch`, default 1), the manifest, signs it, runs
   `payload/diskos-verify.sh` on the result with `payload/diskos-root.pub.pem` exactly as the Disc does, and leaves
   the six assets (`diskos-ota-keyauthz`, `diskos-ota-keyauthz.sig`, `diskos-ota-leafpub.pem`,
   `diskos-ota-update.manifest`, `diskos-ota-update.manifest.sig`, `diskos-ota-mq_ui`) plus `SHA256SUMS` in a new
   folder.
4. Publish:

   ```bash
   tools/ota-release.sh --publish --notes "What changed"
   ```

   It refuses an existing tag, or a version or epoch that is not above the latest published release's, then runs
   `gh release create dc-<version> --latest` at the current commit with the six assets. Discs see it at their next
   check. A release without the six assets (or with another tag form) is announced at most, never downloaded.

The end-to-end proof without a Disc is `tests/test_ota_fork.py`: with `DISKOS_OTA_RELEASE_DIR=<dry-run folder>` it
checks a real release against `payload/diskos-root.pub.pem`, in a sandbox that mimics `/etc/diskos-ota`, both with
the verifier and with the UI's own `ota.c` (built for the host, `ui/tests/ota_stage_test.c`) downloading from a local
fake of the GitHub API. It accepts the fork's bundle and refuses an upstream-signed one (upstream's real v1.2.3
metadata, `tests/fixtures/upstream-ota-v1.2.3/`; `DISKOS_OTA_UPSTREAM_MQ_UI=<its diskos-ota-mq_ui>` adds the real
binary), a tampered `mq_ui` or manifest, a substituted leaf key, a lower epoch (baked floor and accepted floor), the
same version again and an upstream `v` tag.

## Rotating the leaf key (keyauthz)

The root key never signs releases, only leaf authorizations, so it can stay offline.

1. `openssl ecparam -name prime256v1 -genkey -noout -out ~/.local/share/diskos-cadence-ota/leaf2.key.pem` and
   `chmod 600` it.
2. `tools/ota-release.sh --leaf leaf2 --key-epoch 2` makes `leaf2.keyauthz` (signed by the root key) on its first
   run and signs with `leaf2` from then on.
3. To revoke a leaked leaf for good, raise `MIN_KEY_EPOCH` in the next flashed image
   (`DISKOS_MIN_KEY_EPOCH=2` when installing): its authorization's `keyepoch` (1) is then below the floor.
   Discs that are not reflashed keep trusting the old leaf: a leak of a leaf key still needs a reflash to close fully.

## Turning it off

- On the Disc: Settings > Device > Updates > Allow diskOS Updates (off discards a waiting update), or just
  Automatic Update Checks (no background check or download; Update diskOS still checks when tapped).
- At install: `--no-ota` builds an image without `/etc/diskos-ota`: no update can ever be staged.
- In a build: `EXTRA_CFLAGS=-DDISKOS_OTA_REPO=\"\"` removes the update source (the UI says it has none).
