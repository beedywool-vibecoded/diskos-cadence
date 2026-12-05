#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 diskOS contributors
# Headless screenshots of the host preview: shots.sh <out dir> <dest dir> <prefix> [screen ...]
# The theme comes from DISKOS_PREVIEW_CONF (e.g. "theme_preset=3"), merged into the sandbox's diskos.conf.
set -eu
out=$1; dest=$2; prefix=$3; shift 3
[ $# -gt 0 ] || set -- home nowplaying library settings
mkdir -p "$dest"
python3 -I -B "$(dirname "$0")/mksandbox.py" "$out/root" >/dev/null
for screen in "$@"; do
    DISKOS_PREVIEW_ROOT="$out/root" DISKOS_PREVIEW_HEADLESS=1 DISKOS_PREVIEW_QUIET=1 \
    DISKOS_PREVIEW_SHOT="$(cd "$dest" && pwd)/$prefix-$screen.png" DISKOS_PREVIEW_SHOT_MS="${DISKOS_PREVIEW_SHOT_MS:-6000}" \
        timeout 60 "$out/mq_ui-preview" "$screen"
    echo "$dest/$prefix-$screen.png"
done
