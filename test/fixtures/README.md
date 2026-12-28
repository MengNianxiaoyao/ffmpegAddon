# Video thumbnail regression fixture

`red-blue-360x480.mp4` is a synthetic, one-frame H.264 video: red in the top half and blue in the bottom half. Its width exercises the RGB24 SIMD tail that overwrites a tightly allocated destination. The colors also detect missing row-stride handling when encoding a padded frame as JPEG.

`black-360x480.mp4` is the 1,953-byte minimal reproducer for the same heap corruption.

`delayed-audio.mp4` contains one H.264 frame with frame reordering enabled and a stereo AAC track at stream index 1. It tests decoder flushing, cover downscaling and the audio stream mapping in `convertFile`.

`reordered.mp4` starts with a red H.264 keyframe followed by four blue pictures, including B-frames. The cover must show the initial keyframe.

`long-audio.mp4` and `offset-audio.mp4` pair one second of video with a longer AAC track or a delayed one. Both duration APIs must include the end of the audio track.

`tiled.avi.br` is a Brotli-compressed MJPEG frame. Repeating an 8×8 high-frequency pattern keeps the fixture small while forcing the JPEG writer to reduce the cover dimensions.

Generate the fixtures with:

```sh
ffmpeg -f lavfi -i 'color=c=red:size=360x480:rate=1:duration=1,drawbox=x=0:y=240:w=360:h=240:color=blue:t=fill' -c:v libx264 -preset ultrafast -pix_fmt yuv420p -an red-blue-360x480.mp4
ffmpeg -f lavfi -i 'color=c=black:size=360x480:rate=1:duration=1' -c:v libx264 -preset ultrafast -pix_fmt yuv420p -an black-360x480.mp4
ffmpeg -f lavfi -i 'color=blue:s=128x96:r=5:d=1,drawbox=color=red:t=fill:enable=eq(n\,0)' -c:v libx264 -bf 2 -x264-params 'b-adapt=0:scenecut=0' -an reordered.mp4
ffmpeg -f lavfi -i 'color=c=red:size=2048x512:rate=1:duration=1,drawbox=x=0:y=256:w=2048:h=256:color=blue:t=fill' -f lavfi -i 'sine=frequency=440:sample_rate=24000:duration=1' -map 0:v -map 1:a -c:v libx264 -pix_fmt yuv420p -bf 2 -c:a aac -b:a 24k -ac 2 delayed-audio.mp4
ffmpeg -f lavfi -i 'color=blue:s=320x240:r=25:d=1' -f lavfi -i 'anullsrc=r=48000:cl=stereo:d=1.5' -c:v libx264 -c:a aac long-audio.mp4
ffmpeg -f lavfi -i 'color=blue:s=320x240:r=25:d=1' -itsoffset 0.5 -f lavfi -i 'anullsrc=r=48000:cl=stereo:d=1' -c:v libx264 -c:a aac offset-audio.mp4
v='mod(73*mod(X\,8)*mod(Y\,8)+31*mod(X\,8)+83*mod(Y\,8)\,256)'
ffmpeg -f lavfi -i "nullsrc=s=1920x1920:r=1,geq=lum=$v:cb=$v:cr=$v" -c:v mjpeg -huffman default -q:v 4 -frames:v 1 -an tiled.avi
node -e 'const fs = require("node:fs"), z = require("node:zlib"); fs.writeFileSync("tiled.avi.br", z.brotliCompressSync(fs.readFileSync("tiled.avi"), {params: {[z.constants.BROTLI_PARAM_QUALITY]: 6}}))'
```

After building the addon, run `pnpm test:video`. To test an existing binary, set `FFMPEG_ADDON_PATH` to its absolute path. Tests run repeated serial and concurrent calls in child processes, so a native crash is reported as a test failure.
