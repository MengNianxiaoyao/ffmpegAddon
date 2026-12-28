#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/ffmpeg-common.sh"
build_unix --disable-x86asm --disable-inline-asm
