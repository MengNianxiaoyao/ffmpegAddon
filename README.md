# FFmpeg Node Addon

兼容 SnowLuma 的 Node-API 原生模块，支持音频转码、SILK 编解码、语音波形、时长读取和视频封面提取。所有接口都返回 Promise，完整类型见 [index.d.ts](index.d.ts)。

## 接口

- `getDuration(path)` 返回秒数，保留小数。SILK 按包内实际帧数计时，每帧 20 毫秒。支持标准头及带 `0x02`、`0x03` 前缀的语音文件，无需扩展名。
- `getVideoInfo(path, format?)` 返回 `{ width, height, duration, format, videoCodec, image }`。宽高是原视频尺寸，`duration` 单位为秒。`image` 是首帧封面的 Buffer，最长边不超过 1920 像素。默认 `jpg`，超过 900 KiB 时先降低质量，再按比例缩小封面。`png` 不限制字节数。
- `convertToNTSilkTct(input, output)` 写入 QQ 使用的 NT SILK，成功时返回 `undefined`。
- `prepareSilk(input, maxOutputBytes?)` 接受本地路径或音频字节，返回 `{ bytes: Buffer, duration: number }`。`bytes` 可直接上传，已有 SILK 保留原始文件头、音频包及结束标记，其他格式在内存中转为 NT SILK。`duration` 是编码补帧前的原始秒数，保留小数。无需临时输入或输出文件。
- `getSilkWaveform(input)` 直接从 SILK 字节计算 30 个等长时间窗口的峰值，返回 30 字节的 Buffer。每个值为 0–255；整段静音或只有合法文件头时全部填 25。
- `decodeAudioToPCM(input, output, sampleRate?)` 写入无文件头的单声道 16 位小端 PCM，返回 `{ result: true, sampleRate }`。
- `decodeAudioToFmt(input, output, format, sampleRate?)` 选择最佳音轨，输出单声道，返回 `{ result: true, channels: 1, sampleRate, format }`。支持 `mp3`、`amr`、`wma`、`m4a`、`spx`、`ogg`（Opus）、`wav`、`flac`、`pcm` 和 `ntsilk`。
- `decodeAudioBuffer(input, format, maxOutputBytes?)` 在内存中转码并返回 Buffer，格式和默认采样率与 `decodeAudioToFmt` 相同。
- `convertFile(input, output, muxer)` 使用 FFmpeg 封装器名称（如 `wav`、`flac`、`s16le`）和默认音频编码器，按输入音轨和声道转换，返回 `{ success: true }`。目标格式须支持对应的音轨数和声道布局。

字节输入接受非空 Buffer 或 Uint8Array，调用时只复制当前视图，之后可以复用或转移输入。`prepareSilk` 和 `decodeAudioBuffer` 的输出上限默认为 256 MiB，`maxOutputBytes` 须为正安全整数。超限时拒绝 Promise，已有 SILK 直通也受此限制。

Windows x64 需要 Node-API 10 和可变长 ArrayBuffer，测试版本见 [.node-version](.node-version)。音频、波形和封面直接写入 Node 持有的存储，完成后按实际长度返回同一块内存的 Buffer 视图。音频转码和封面任务排队时不分配输出存储；已有 SILK 直通及小于 32 KiB 的 SILK 编码结果按实际大小使用定长存储，其余输出开始处理后才按上限预留虚拟地址空间，按需扩容，单个输出最多 4 GiB。不再使用的输入快照和失败输出随任务释放，不必等待下一次 GC。普通外部 Buffer 的释放回调在 Windows 退出时可能触发 libuv 断言，因此这里使用 Node 管理的存储。Linux 和 macOS 使用外部 Buffer，运行时禁止外部存储时由 Node 复制。

文件接口请使用不同的输入、输出路径。采样率单位为 Hz。省略时自动选择编码器支持的最接近输入的采样率；显式指定不支持的采样率会导致转码失败。

## 从源码构建

使用 [.node-version](.node-version) 指定的 Node.js 和 [package.json](package.json) 中的 pnpm 版本。需要 Git、Bash、curl、tar、CMake 3.15+ 和 C++17 编译器。各平台依赖安装命令见 [构建工作流](.github/workflows/build-ffmpeg-and-addon.yml)。

- Linux x64 / arm64：安装 GCC、Make、pkg-config 和汇编工具。
- macOS x64 / arm64：安装 Xcode 命令行工具和 pkg-config，x64 还需要 NASM。CI 分别在 Intel 和 Apple Silicon 上原生构建和测试，最低系统版本为 macOS 11.0。Intel 构建使用经 SHA-256 校验的 NASM 3.02 官方二进制包。
- Windows x64：使用 Visual Studio 2022 的 x64 开发环境和 Git Bash。构建 LAME 和 FFmpeg 时切换到继承该环境的 MSYS2 UCRT64，确保 `cl.exe`、`nmake`、`make`、`gawk`、`nasm` 和 `pkg-config` 可用。

在干净的仓库根目录执行。首次构建时，[源码准备脚本](scripts/prepare-sources.sh) 获取固定提交的 FFmpeg 和 SILK，应用 `patches/` 和 `silk-patches/`，并校验 LAME 3.100 源码包。已有源码目录时脚本会停止，避免覆盖本地修改。[音频依赖配置](scripts/audio-codecs/CMakeLists.txt) 单独固定并校验 OpenCORE AMR 和 Speex。

```bash
pnpm install --frozen-lockfile
bash scripts/prepare-sources.sh
cmake -S scripts/audio-codecs -B build/audio-codecs -DCMAKE_BUILD_TYPE=Release "-DCMAKE_INSTALL_PREFIX=$PWD/ffmpeg_out"
cmake --build build/audio-codecs --config Release --parallel 2
cmake --install build/audio-codecs --config Release

# Windows 仅这一步使用 MSYS2，在同一仓库根目录执行。
bash scripts/build-media.sh

# Windows 切回 Git Bash。
pnpm run build
```

静态库和头文件安装在 `ffmpeg_out/`。只修改插件源码时，保留该目录及 `silk-v3-decoder/`，重新运行 `pnpm run build` 即可。此命令会清理 `build/`，产物为 `build/Release/ffmpegAddon.node`，可在仓库根目录通过 `require('.')` 加载。

## 验证和集成

`pnpm typecheck` 检查接口声明，`pnpm test` 运行全量测试。可用 `pnpm test:audio` 或 `pnpm test:video` 单独运行音视频回归，视频素材生成方法见 [fixtures](test/fixtures/README.md)。

`pnpm bench` 对 SILK 编码、上传准备（路径、字节和 SILK 直通）、时长读取（1 秒和 30 秒）、文件解码、内存转码、波形和视频封面提取分别预热 5 次、采样 50 次，输出 p50 / p95 耗时（毫秒）、进程峰值 RSS（KiB）、模块大小及 SHA-256。测试和基准均可通过 `FFMPEG_ADDON_PATH` 指定已有 `.node` 文件的绝对路径。基准会跳过旧版插件缺少的内存接口。

五个平台的 CI 都对 `ffmpegAddon.<platform>.<arch>.node` 运行全量测试，包括使用 `process.dlopen` 加载模块的 [SnowLuma 接口兼容测试](test/snowluma.test.js)。每个 `ffmpeg-addon-*` 压缩包只含该平台通过测试的 `.node`，可直接放入 SnowLuma 的 `packages/runtime/native/ffmpeg/`。静态库仅用于构建，类型声明保留在仓库中。下载包的 SHA-256 可与 GitHub Actions 的产物摘要核对。

真实的 SnowLuma 集成测试在本地运行，公开 CI 无需访问私有仓库。在 Windows 或 Linux 上准备 SnowLuma 的独立副本（验证基线 `88377ed6d006ce2b835a23c27e79cfd5b10e6efd`），将对应平台的模块替换到 `packages/runtime/native/ffmpeg/`，在副本根目录执行 `pnpm --filter @snowluma/protocol... install --frozen-lockfile` 和 `pnpm test:native`。该版本的原生测试不覆盖 macOS。

## Thanks

[ntsilk](https://github.com/ntsilk/ntsilk)
