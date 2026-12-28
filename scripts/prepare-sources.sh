#!/usr/bin/env bash
set -euo pipefail

FFMPEG_COMMIT=7107f093d7dafaf60f30a350eba8926aded39952
SILK_COMMIT=507be6bca8ce1fb977a061481f1d79e8c610e309
LAME_SHA256=ddfe36cab873794038ae2c1210557ad34857a4b6bdc515785d1da9e175b1da1e

# Patches require pristine checkouts. Never reset a maintainer's local sources.
for dir in ffmpeg_src silk-v3-decoder lame-3.100; do
  if [[ -e $dir ]]; then
    echo "$dir already exists; prepare sources in a clean checkout" >&2
    exit 1
  fi
done

fetch_source() {
  git init -q "$1"
  git -C "$1" fetch --depth=1 "https://github.com/$2.git" "$3"
  git -C "$1" -c core.autocrlf=false checkout --detach "$3"
}

fetch_source ffmpeg_src FFmpeg/FFmpeg "$FFMPEG_COMMIT"
fetch_source silk-v3-decoder kn007/silk-v3-decoder "$SILK_COMMIT"
git -C silk-v3-decoder apply --ignore-whitespace ../silk-patches/0001-initialize-packet-inspection.patch
(
  cd ffmpeg_src
  git apply --whitespace=fix ../patches/*.patch
)

archive=$(mktemp)
trap 'rm -f "$archive"' EXIT
curl -fLsS --retry 3 https://sourceforge.net/projects/lame/files/lame/3.100/lame-3.100.tar.gz/download -o "$archive"
if command -v sha256sum >/dev/null; then
  echo "$LAME_SHA256  $archive" | sha256sum -c -
else
  echo "$LAME_SHA256  $archive" | shasum -a 256 -c -
fi
tar xzf "$archive"
