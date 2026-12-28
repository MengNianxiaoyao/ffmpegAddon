#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/ffmpeg-common.sh"

# MSVC needs native include and library paths; FFmpeg's install prefix is MSYS-style.
prefix_win=$(cygpath -w "$PREFIX")
mkdir -p "$PREFIX/lib/pkgconfig"
cat > "$PREFIX/lib/pkgconfig/lame.pc" <<EOF
prefix=${prefix_win//\\/\\\\}
exec_prefix=\${prefix}
libdir=\${exec_prefix}\\lib
includedir=\${prefix}\\include

Name: lame
Description: LAME MP3 encoder
Version: 3.100
Libs: -LIBPATH:\${libdir} mp3lame.lib
Cflags: -I\${includedir}
EOF

export PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
export LIB="$prefix_win\lib;$LIB"
export INCLUDE="$prefix_win\include;$INCLUDE"
build_ffmpeg --toolchain=msvc --arch=x86_64 --target-os=win64 \
  --extra-cflags="-Gy -Gw -I$prefix_win\include" --extra-ldflags="-LIBPATH:$prefix_win\lib"
