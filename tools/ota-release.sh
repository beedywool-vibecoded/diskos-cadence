#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# ota-release.sh - make (and with --publish, publish) a signed over-the-air UI update for this fork (docs/OTA.md).
#
# From a built mq_ui: the leaf key's root-signed authorization (keyauthz), the leaf-signed manifest (version and epoch
# from ui/version.h), then the same verifier the Disc runs (payload/diskos-verify.sh) against this repository's root
# public key (payload/diskos-root.pub.pem = what the installer bakes into /etc/diskos-ota). Default: a dry run that
# leaves the six release assets in a scratch folder. --publish creates GitHub release dc-<version> with them.
#
# Private keys stay in the key folder (default ~/.local/share/diskos-cadence-ota, never in a repository); this script
# reads them only through openssl and never prints them.
set -euo pipefail

REPO_ROOT=$(cd "$(dirname "$0")/.." && pwd)
KEYS=${DISKOS_OTA_KEYS:-$HOME/.local/share/diskos-cadence-ota}
GH_REPO=beedywool-vibecoded/diskos-cadence
UI=$REPO_ROOT/payload/mq_ui
OUT=
LEAF=leaf1
KEY_EPOCH=1
CHANNEL=stable
PUBLISH=0
NOTES=

usage() {
    cat <<'EOF'
Usage: tools/ota-release.sh [--ui PATH] [--out DIR] [--keys DIR] [--leaf NAME] [--key-epoch N] [--notes TEXT] [--publish]

  --ui PATH       the mq_ui to release (default: payload/mq_ui)
  --out DIR       where the six assets go (default: a new folder under ${TMPDIR:-/tmp})
  --keys DIR      the key folder (default: ~/.local/share/diskos-cadence-ota, or $DISKOS_OTA_KEYS)
  --leaf NAME     the signing (leaf) key: <keys>/NAME.key.pem (default: leaf1)
  --key-epoch N   keyepoch written when this leaf's keyauthz is made for the first time (default: 1)
  --notes TEXT    release notes (with --publish)
  --publish       create GitHub release dc-<version> on beedywool-vibecoded/diskos-cadence (default: dry run)
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --ui) UI=$2; shift 2 ;;
        --out) OUT=$2; shift 2 ;;
        --keys) KEYS=$2; shift 2 ;;
        --leaf) LEAF=$2; shift 2 ;;
        --key-epoch) KEY_EPOCH=$2; shift 2 ;;
        --notes) NOTES=$2; shift 2 ;;
        --publish) PUBLISH=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown argument: $1" >&2; usage >&2; exit 2 ;;
    esac
done

die() { echo "ota-release: $*" >&2; exit 1; }
sha() { sha256sum "$1" | cut -d' ' -f1; }

# ---- inputs ------------------------------------------------------------------------------------------------------
VERSION=$(sed -n 's/^#define CADENCE_VERSION "\([0-9.]*\)"$/\1/p' "$REPO_ROOT/ui/version.h")
EPOCH=$(sed -n 's/^#define CADENCE_EPOCH \([0-9]*\)$/\1/p' "$REPO_ROOT/ui/version.h")
[[ $VERSION =~ ^[0-9]{1,5}\.[0-9]{1,5}\.[0-9]{1,5}$ ]] || die "ui/version.h: CADENCE_VERSION is not N.N.N"
[[ $EPOCH =~ ^[0-9]{1,9}$ ]] || die "ui/version.h: CADENCE_EPOCH is not a number"
[[ $KEY_EPOCH =~ ^[0-9]{1,9}$ ]] || die "--key-epoch must be a number"
[[ $LEAF =~ ^[A-Za-z0-9._-]{1,32}$ ]] || die "--leaf: letters, digits, . _ - only"
TAG="dc-$VERSION"

[ -f "$UI" ] && [ ! -L "$UI" ] || die "no mq_ui at $UI"
[ "$(od -An -tx1 -N4 "$UI" | tr -d ' ')" = 7f454c46 ] || die "$UI is not an ELF file"
[ "$(od -An -tx1 -j18 -N2 "$UI" | tr -d ' ')" = 0800 ] || die "$UI is not a MIPS binary"
MARKER="diskos-cadence-release version=$VERSION epoch=$EPOCH;"
grep -aqF -- "$MARKER" "$UI" || die "$UI was not built from this ui/version.h (no '$MARKER' in it): rebuild it"

ROOTPUB=$REPO_ROOT/payload/diskos-root.pub.pem
ROOTKEY=$KEYS/root.key.pem
LEAFKEY=$KEYS/$LEAF.key.pem
[ -d "$KEYS" ] || die "no key folder $KEYS (docs/OTA.md)"
[ "$(stat -c %a "$KEYS")" = 700 ] || die "$KEYS must be mode 700"
[ -f "$LEAFKEY" ] || die "no leaf key $LEAFKEY"
for k in "$LEAFKEY" "$ROOTKEY"; do
    [ ! -e "$k" ] || [ "$(stat -c %a "$k")" = 600 ] || die "$k must be mode 600"
done
case "$(git -C "$KEYS" rev-parse --is-inside-work-tree 2>/dev/null || true)" in true) die "$KEYS is inside a git work tree: keys never live in a repository";; esac

# The root key that signs must be the one the installer bakes (payload/diskos-root.pub.pem).
if [ -f "$ROOTKEY" ]; then
    cmp -s <(openssl pkey -in "$ROOTKEY" -pubout 2>/dev/null) "$ROOTPUB" \
        || die "$ROOTKEY is not the key of payload/diskos-root.pub.pem"
fi

# ---- the leaf key's authorization (root-signed once per leaf, then reused: the root key can stay offline) --------
AUTHZ=$KEYS/$LEAF.keyauthz
if [ ! -f "$AUTHZ" ] || [ ! -f "$AUTHZ.sig" ]; then
    [ -f "$ROOTKEY" ] || die "no $AUTHZ yet and no root key to make it ($ROOTKEY)"
    printf 'diskos-keyauthz-v1\nkeyid=%s\nkeyepoch=%s\nrole=tier-a\npubkey_sha256=%s\n' \
        "$LEAF" "$KEY_EPOCH" "$(sha <(openssl pkey -in "$LEAFKEY" -pubout 2>/dev/null))" > "$AUTHZ.tmp"
    openssl dgst -sha256 -sign "$ROOTKEY" -out "$AUTHZ.sig.tmp" "$AUTHZ.tmp"
    mv "$AUTHZ.tmp" "$AUTHZ"; mv "$AUTHZ.sig.tmp" "$AUTHZ.sig"
    chmod 600 "$AUTHZ" "$AUTHZ.sig"
    echo "made $AUTHZ (keyepoch $KEY_EPOCH), signed with the root key"
fi

# ---- the bundle ---------------------------------------------------------------------------------------------------
if [ -z "$OUT" ]; then OUT=$(mktemp -d "${TMPDIR:-/tmp}/diskos-cadence-ota-$TAG.XXXXXX"); fi
mkdir -p "$OUT"
[ -z "$(ls -A "$OUT")" ] || die "$OUT is not empty"
B=$OUT/.bundle                       # the names the Disc's verifier expects
mkdir "$B"
cp "$AUTHZ" "$B/keyauthz"; cp "$AUTHZ.sig" "$B/keyauthz.sig"
openssl pkey -in "$LEAFKEY" -pubout -out "$B/leafpub.pem" 2>/dev/null
chmod 644 "$B/keyauthz" "$B/keyauthz.sig" "$B/leafpub.pem"
cp "$UI" "$B/mq_ui"
printf 'diskos-update-v1\ncomponent=mq_ui\nepoch=%s\nversion=%s\nsize=%s\nsha256=%s\nchannel=%s\n' \
    "$EPOCH" "$VERSION" "$(stat -c %s "$B/mq_ui")" "$(sha "$B/mq_ui")" "$CHANNEL" > "$B/update.manifest"
openssl dgst -sha256 -sign "$LEAFKEY" -out "$B/update.manifest.sig" "$B/update.manifest"

# ---- verify exactly as the Disc does (its floors: key epoch 1, UI epoch = this release's) --------------------------
echo "verifying with payload/diskos-verify.sh and payload/diskos-root.pub.pem ..."
sh "$REPO_ROOT/payload/diskos-verify.sh" "$ROOTPUB" 1 "$EPOCH" "$B" "$B/mq_ui" || die "the bundle does not verify"

for f in keyauthz keyauthz.sig leafpub.pem update.manifest update.manifest.sig mq_ui; do
    cp "$B/$f" "$OUT/diskos-ota-$f"
done
rm -rf "$B"
( cd "$OUT" && sha256sum diskos-ota-* > SHA256SUMS && chmod 644 diskos-ota-* SHA256SUMS )
echo "release $TAG (version $VERSION, epoch $EPOCH, leaf $LEAF) in $OUT:"
ls -l "$OUT"

[ "$PUBLISH" = 1 ] || { echo "dry run: nothing published (add --publish)"; exit 0; }

# ---- publish ------------------------------------------------------------------------------------------------------
command -v gh >/dev/null || die "gh is not installed"
if gh release view "$TAG" -R "$GH_REPO" >/dev/null 2>&1; then die "release $TAG already exists"; fi
# Updates must order: the new version and epoch above the latest published release's.
LATEST=$(gh release view -R "$GH_REPO" --json tagName -q .tagName 2>/dev/null || true)
if [ -n "$LATEST" ]; then
    T=$(mktemp -d)
    gh release download "$LATEST" -R "$GH_REPO" -p diskos-ota-update.manifest -D "$T" >/dev/null 2>&1 || true
    if [ -f "$T/diskos-ota-update.manifest" ]; then
        LV=$(sed -n 's/^version=//p' "$T/diskos-ota-update.manifest"); LE=$(sed -n 's/^epoch=//p' "$T/diskos-ota-update.manifest")
        [ "$EPOCH" -gt "$LE" ] || die "epoch $EPOCH is not above the latest release's ($LATEST: $LE): bump CADENCE_EPOCH"
        [ "$(printf '%s\n%s\n' "$LV" "$VERSION" | sort -V | tail -n1)" = "$VERSION" ] && [ "$LV" != "$VERSION" ] \
            || die "version $VERSION is not above the latest release's ($LATEST: $LV): bump CADENCE_VERSION"
    fi
    rm -rf "$T"
fi
gh release create "$TAG" -R "$GH_REPO" --target "$(git -C "$REPO_ROOT" rev-parse HEAD)" --latest \
    --title "Cadence $VERSION" --notes "${NOTES:-Cadence $VERSION (update epoch $EPOCH). Installs over Wi-Fi from Settings > Device > Updates.}" \
    "$OUT"/diskos-ota-keyauthz "$OUT"/diskos-ota-keyauthz.sig "$OUT"/diskos-ota-leafpub.pem \
    "$OUT"/diskos-ota-update.manifest "$OUT"/diskos-ota-update.manifest.sig "$OUT"/diskos-ota-mq_ui
echo "published $TAG"
