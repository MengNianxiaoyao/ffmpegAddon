#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/ffmpeg-common.sh"
export PKG_CONFIG_PATH="/opt/homebrew/lib/pkgconfig:/usr/local/lib/pkgconfig:${PKG_CONFIG_PATH:-}"
build_unix --enable-static --disable-shared --disable-autodetect
