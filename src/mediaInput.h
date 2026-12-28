#pragma once

#include "ffmpegCommon.h"
#include <memory>
#include <stdexcept>

inline void CheckFFmpeg(int result, const char *operation)
{
    if (result < 0)
    {
        char message[AV_ERROR_MAX_STRING_SIZE];
        av_strerror(result, message, sizeof(message));
        throw std::runtime_error(std::string(operation) + ": " + message);
    }
}

// FFmpeg's free functions take a pointer to the owning pointer.
template <auto Release>
struct FFmpegDeleter
{
    template <typename T>
    void operator()(T *value) const { Release(&value); }
};

template <typename T, auto Release>
using FFmpegPtr = std::unique_ptr<T, FFmpegDeleter<Release>>;

template <auto Release, typename T>
auto OwnFFmpeg(T *value)
{
    if (!value)
        throw std::bad_alloc();
    return FFmpegPtr<T, Release>(value);
}

inline auto OpenMedia(const std::string &path)
{
    AVFormatContext *raw = nullptr;
    CheckFFmpeg(avformat_open_input(&raw, path.c_str(), nullptr, nullptr), "Failed to open input");
    auto input = OwnFFmpeg<avformat_close_input>(raw);
    CheckFFmpeg(avformat_find_stream_info(input.get(), nullptr), "Failed to find stream info");
    return input;
}

inline auto OpenDecoder(const AVStream *stream, const AVCodec *codec)
{
    auto decoder = OwnFFmpeg<avcodec_free_context>(avcodec_alloc_context3(codec));
    CheckFFmpeg(avcodec_parameters_to_context(decoder.get(), stream->codecpar), "Failed to copy decoder parameters");
    CheckFFmpeg(avcodec_open2(decoder.get(), codec, nullptr), "Failed to open decoder");
    return decoder;
}
