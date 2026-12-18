#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
rev=b591b1fc0f69af869a2462963b96ef8aeeb456b6
out="$PWD/decoder"
info="$out/FFmpeg-info"
mkdir -p "$info"
cp build-ffmpeg.sh "$info/"
if [[ -f ../../.github/workflows/framecheck.yml ]]; then cp ../../.github/workflows/framecheck.yml "$info/"; fi
if [[ -d upstream/.git ]]; then
  test "$(git -C upstream rev-parse HEAD)" = "$rev"
  git -C upstream archive --prefix=ffmpeg-8.1.4/ "$rev" | xz -T2 > "$info/ffmpeg-8.1.4.tar.xz"
else
  cp ffmpeg-8.1.4.tar.xz "$info/"
fi
tar -xJf "$info/ffmpeg-8.1.4.tar.xz"
export GIT_CEILING_DIRECTORIES="$PWD"
cd ffmpeg-8.1.4
test "$(cat RELEASE)" = "8.1.4"
cp COPYING.* LICENSE.md "$info/"
printf '%s\n' "FFmpeg 8.1.4, GNU LGPL version 2.1 or later, no local patches." \
  "https://github.com/FFmpeg/FFmpeg/tree/$rev" \
  "Rebuild on Ubuntu 24.04 in a fresh folder containing build-ffmpeg.sh and ffmpeg-8.1.4.tar.xz." \
  "Install gcc-mingw-w64-x86-64-win32, nasm, xz-utils and make and run bash build-ffmpeg.sh." \
  "Replace ffmpeg.exe in the application directory with decoder/ffmpeg.exe." > "$info/SOURCES.txt"
dpkg-query -W 'gcc-mingw*' 'binutils-mingw*' 'mingw-w64*' nasm make > "$info/toolchain.txt"
./configure --target-os=mingw32 --arch=x86_64 --enable-cross-compile \
  --cross-prefix=x86_64-w64-mingw32- --cc=x86_64-w64-mingw32-gcc-win32 \
  --disable-autodetect --disable-pthreads --enable-w32threads \
  --disable-network --disable-avdevice --disable-shared --enable-static \
  --disable-debug --disable-doc --disable-ffplay --disable-ffprobe \
  --disable-everything --enable-protocol=file,pipe \
  --enable-demuxer=mov,matroska,flv,avi,mpegts,mpegps,h264,hevc,asf,ivf \
  --enable-decoder=h264,hevc,ffv1,utvideo,huffyuv,mjpeg,vp8,vp9,mpeg4,mpeg2video,prores,rawvideo,wmv3 \
  --enable-parser=h264,hevc,vp8,vp9,mpeg4video,mpegvideo,mjpeg \
  --enable-filter=scale,crop,format,buffer,buffersink,trim,null,transpose,hflip,vflip,rotate \
  --enable-encoder=rawvideo \
  --enable-muxer=framehash,rawvideo \
  --extra-ldflags=-static
make -j"$(nproc)" ffmpeg.exe
cp ffmpeg.exe "$out/"
cp ffbuild/config.mak config.h config_components.h "$info/"
x86_64-w64-mingw32-objdump -p ffmpeg.exe | grep 'DLL Name' > "$info/imports.txt"
(cd "$out" && sha256sum ffmpeg.exe FFmpeg-info/ffmpeg-8.1.4.tar.xz > FFmpeg-info/SHA256SUMS)
