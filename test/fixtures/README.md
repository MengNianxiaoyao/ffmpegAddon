# Video thumbnail regression fixture

`red-blue-360x480.mp4` is a synthetic, one-frame H.264 video: red in the top half and blue in the bottom half. Its width exercises the RGB24 SIMD tail that overwrites a tightly allocated destination. The colors also detect missing row-stride handling when encoding a padded frame as JPEG.

`black-360x480.mp4` is the 1,953-byte minimal reproducer for the same heap corruption.

`delayed-audio.mp4` contains one H.264 frame with frame reordering enabled and a stereo AAC track at stream index 1. It tests decoder flushing, cover downscaling and the audio stream mapping in `convertFile`.

Generate the fixtures with:

```sh
ffmpeg -f lavfi -i 'color=c=red:size=360x480:rate=1:duration=1,drawbox=x=0:y=240:w=360:h=240:color=blue:t=fill' -c:v libx264 -preset ultrafast -pix_fmt yuv420p -an red-blue-360x480.mp4
ffmpeg -f lavfi -i 'color=c=black:size=360x480:rate=1:duration=1' -c:v libx264 -preset ultrafast -pix_fmt yuv420p -an black-360x480.mp4
ffmpeg -f lavfi -i 'color=c=red:size=2048x512:rate=1:duration=1,drawbox=x=0:y=256:w=2048:h=256:color=blue:t=fill' -f lavfi -i 'sine=frequency=440:sample_rate=24000:duration=1' -map 0:v -map 1:a -c:v libx264 -pix_fmt yuv420p -bf 2 -c:a aac -b:a 24k -ac 2 delayed-audio.mp4
```

After building the addon, run `pnpm test:video`. To test an existing binary, set `FFMPEG_ADDON_PATH` to its absolute path. Tests run repeated serial and concurrent calls in child processes, so a native crash is reported as a test failure.
