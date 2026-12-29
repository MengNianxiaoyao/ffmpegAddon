#pragma once

#include "ffmpegCommon.h"
#include <algorithm>
#include <cstring>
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

inline auto OpenMedia(const std::string &path, AVMediaType decodeType = AVMEDIA_TYPE_UNKNOWN,
                      AVIOContext *io = nullptr, bool passSilk = false)
{
    AVFormatContext *raw = nullptr;
    if (io)
    {
        raw = avformat_alloc_context();
        if (!raw)
            throw std::bad_alloc();
        raw->pb = io; // avformat_open_input marks a supplied context as custom I/O.
    }
    AVDictionary *options = nullptr;
    if (decodeType == AVMEDIA_TYPE_UNKNOWN || passSilk)
        CheckFFmpeg(av_dict_set(&options, "ntsilk_duration_only", "1", 0), "Failed to set SILK duration option");
    int result = avformat_open_input(&raw, path.c_str(), nullptr, &options);
    av_dict_free(&options);
    CheckFFmpeg(result, "Failed to open input");
    auto input = OwnFFmpeg<avformat_close_input>(raw);
    // These headers already describe the input. Probing again
    // decodes and buffers packets that the caller is about to read.
    if (input->nb_streams == 1)
    {
        const AVStream *stream = input->streams[0];
        const AVCodecParameters *par = stream->codecpar;
        if (par->codec_id == AV_CODEC_ID_NTSILK_S16LE)
            return input;
        if (stream->duration > 0 && par->sample_rate > 0 && par->ch_layout.nb_channels > 0 &&
            (par->codec_id == AV_CODEC_ID_PCM_S16LE || par->codec_id == AV_CODEC_ID_PCM_F32LE) &&
            !std::strcmp(input->iformat->name, "wav"))
            return input;
    }
    // For aligned, indexed MP4 tracks the longest track gives the duration.
    // Leave edit offsets and audio decoder configuration to FFmpeg's probe.
    if (decodeType != AVMEDIA_TYPE_AUDIO && (input->nb_streams == 1 || input->nb_streams == 2) &&
        input->iformat == av_find_input_format("mov"))
    {
        const AVStream *video = input->streams[0];
        const AVStream *audio = input->nb_streams == 2 ? input->streams[1] : nullptr;
        if (audio && video->codecpar->codec_type == AVMEDIA_TYPE_AUDIO)
            std::swap(video, audio);
        auto indexed = [](const AVStream *s) {
            return s->start_time == 0 && s->duration > 0 && s->nb_frames > 0 && s->codecpar->extradata_size > 0;
        };
        const auto codec = video->codecpar->codec_id;
        if (indexed(video) && (codec == AV_CODEC_ID_H264 || codec == AV_CODEC_ID_HEVC) &&
            (!audio || (indexed(audio) && audio->codecpar->codec_id == AV_CODEC_ID_AAC)))
        {
            auto duration = [](const AVStream *s) { return av_rescale_q(s->duration, s->time_base, {1, AV_TIME_BASE}); };
            if (input->duration == AV_NOPTS_VALUE)
                input->duration = audio ? std::max(duration(video), duration(audio)) : duration(video);
            return input;
        }
    }
    CheckFFmpeg(avformat_find_stream_info(input.get(), nullptr), "Failed to find stream info");
    return input;
}

inline double MediaDuration(const AVFormatContext *input)
{
    if (input->duration != AV_NOPTS_VALUE)
        return static_cast<double>(input->duration) / AV_TIME_BASE;

    bool known = false;
    double duration = 0;
    for (unsigned i = 0; i < input->nb_streams; ++i)
    {
        const AVStream *stream = input->streams[i];
        if (stream->duration != AV_NOPTS_VALUE)
        {
            known = true;
            duration = std::max(duration, stream->duration * av_q2d(stream->time_base));
        }
    }
    if (!known)
        throw std::runtime_error("Input does not contain a known duration");
    return duration;
}

inline auto OpenDecoder(const AVStream *stream, const AVCodec *codec)
{
    auto decoder = OwnFFmpeg<avcodec_free_context>(avcodec_alloc_context3(codec));
    CheckFFmpeg(avcodec_parameters_to_context(decoder.get(), stream->codecpar), "Failed to copy decoder parameters");
    CheckFFmpeg(avcodec_open2(decoder.get(), codec, nullptr), "Failed to open decoder");
    return decoder;
}
