#!/usr/bin/env bash
set -euo pipefail

prefix="$PWD/ffmpeg_out"
case "$(uname -s)" in
  MINGW*|MSYS*)
    # Keep MSYS2 from treating MSVC switches such as /machine:X64 as paths.
    export MSYS2_ARG_CONV_EXCL='*'
    export AWK=gawk
    (
      cd lame-3.100
      cp configMS.h config.h
      nmake -f Makefile.MSVC COMP=MSVC ASM=NO MSVCVER=Win64 MACHINE=/machine:X64 libmp3lame-static.lib
      mkdir -p "$prefix/lib" "$prefix/include/lame"
      cp output/libmp3lame-static.lib "$prefix/lib/mp3lame.lib"
      cp include/lame.h "$prefix/include/lame/"
      cp include/lame.h "$prefix/include/"
    )
    bash scripts/build_ffmpeg_win.sh "$prefix"
    ;;
  Linux|Darwin)
    case "$(uname -s)-$(uname -m)" in
      Linux-x86_64) platform=linux; jobs=$(nproc) ;;
      Linux-aarch64) platform=linux_arm64; jobs=$(nproc) ;;
      Darwin-*) platform=mac; jobs=$(sysctl -n hw.ncpu) ;;
      *) echo 'Unsupported build architecture' >&2; exit 1 ;;
    esac
    (
      cd lame-3.100
      options=(--prefix="$prefix" --enable-static --disable-shared --with-pic)
      if [[ $platform == linux ]]; then options+=(--enable-nasm); fi
      ./configure "${options[@]}" CFLAGS=-fPIC
      make -j"$jobs"
      make install
    )
    bash "scripts/build_ffmpeg_$platform.sh" "$prefix"
    ;;
  *) echo 'Unsupported build system' >&2; exit 1 ;;
esac
