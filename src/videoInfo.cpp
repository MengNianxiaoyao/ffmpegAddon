#include "videoInfo.h"
#include "mediaBuffer.h"
#include "mediaInput.h"
#include "mediaWorker.h"
#include <algorithm>

extern "C"
{
#include <libavutil/opt.h>
}

namespace
{
constexpr int MaxEdge = 1920;
constexpr size_t MaxJpegBytes = 900 * 1024;

// JPEG uses centered samples. Expand limited-range video levels and repeat
// the last pixel or row when a block crosses the visible frame boundary.
template<int Size>
void LoadBlock(const AVFrame *frame, int plane, int x, int y, float *block)
{
    const bool full = frame->color_range == AVCOL_RANGE_JPEG || frame->format == AV_PIX_FMT_YUVJ420P;
    const float scale = full ? 1.f : 255.f / (plane ? 224 : 219);
    const float offset = plane ? 128 * scale : 128 + (full ? 0 : 16 * scale);
    const int width = plane ? (frame->width + 1) / 2 : frame->width;
    const int height = plane ? (frame->height + 1) / 2 : frame->height;
    const int count = std::min(Size, width - x);
    for (int row = 0; row < Size; ++row, block += Size)
    {
        const auto *src = frame->data[plane] + std::min(y + row, height - 1) * frame->linesize[plane] + x;
        for (int col = 0; col < count; ++col)
            block[col] = src[col] * scale - offset;
        std::fill(block + count, block + Size, block[count - 1]);
    }
}

bool LoadYuv420(void *context, const void *data, int x, int y, float *luma, float *u, float *v)
{
    // Stop an oversized attempt before encoding the remaining blocks.
    if (static_cast<const MediaBuffer *>(context)->size() > MaxJpegBytes)
        return false;
    const auto *frame = static_cast<const AVFrame *>(data);
    LoadBlock<16>(frame, 0, x, y, luma);
    LoadBlock<8>(frame, 1, x / 2, y / 2, u);
    LoadBlock<8>(frame, 2, x / 2, y / 2, v);
    return true;
}
}

#define STBIW_JPEG_YUV420 LoadYuv420
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace
{
auto FirstFrame(AVFormatContext *input, const AVStream *stream, const AVCodec *codec)
{
    auto decoder = OpenDecoder(stream, codec);
    auto packet = OwnFFmpeg<av_packet_free>(av_packet_alloc());
    auto frame = OwnFFmpeg<av_frame_free>(av_frame_alloc());
    bool first = true;
    for (;;)
    {
        const int read = av_read_frame(input, packet.get());
        if (read == AVERROR_EOF)
        {
            // A short video may have every frame buffered for reordering.
            CheckFFmpeg(avcodec_send_packet(decoder.get(), nullptr), "Failed to flush video decoder");
        }
        else
        {
            CheckFFmpeg(read, "Failed to read video packet");
            if (packet->stream_index != stream->index)
            {
                av_packet_unref(packet.get());
                continue;
            }
            CheckFFmpeg(avcodec_send_packet(decoder.get(), packet.get()), "Failed to send video packet");
            // An indexed MP4 starting with a keyframe at PTS 0 needs no later
            // pictures to resolve display order. Drain just this access unit.
            if (first && packet->pts == 0 && stream->start_time == 0 && stream->nb_frames > 1 &&
                (packet->flags & (AV_PKT_FLAG_KEY | AV_PKT_FLAG_DISCARD | AV_PKT_FLAG_CORRUPT)) == AV_PKT_FLAG_KEY &&
                (codec->id == AV_CODEC_ID_H264 || codec->id == AV_CODEC_ID_HEVC) &&
                input->iformat == av_find_input_format("mov"))
            {
                CheckFFmpeg(avcodec_send_packet(decoder.get(), nullptr), "Failed to drain video keyframe");
                const int result = avcodec_receive_frame(decoder.get(), frame.get());
                if (result >= 0)
                    return frame;
                if (result != AVERROR_EOF)
                    CheckFFmpeg(result, "Failed to extract video keyframe");
                // A packet can contain only one field. Replay it and continue.
                decoder = OpenDecoder(stream, codec);
                CheckFFmpeg(avcodec_send_packet(decoder.get(), packet.get()), "Failed to replay video packet");
            }
            first = false;
            av_packet_unref(packet.get());
        }
        const int result = avcodec_receive_frame(decoder.get(), frame.get());
        if (result == AVERROR(EAGAIN))
            continue;
        CheckFFmpeg(result, "Failed to extract video frame");
        return frame;
    }
}

auto ScaleCover(const AVFrame *frame, AVPixelFormat format, int maxEdge)
{
    auto cover = OwnFFmpeg<av_frame_free>(av_frame_alloc());
    cover->format = format;
    cover->color_range = AVCOL_RANGE_JPEG;
    cover->width = frame->width;
    cover->height = frame->height;
    const int edge = std::max(frame->width, frame->height);
    if (edge > maxEdge)
    {
        const double scale = static_cast<double>(maxEdge) / edge;
        cover->width = std::max(2, static_cast<int>(frame->width * scale) & ~1);
        cover->height = std::max(2, static_cast<int>(frame->height * scale) & ~1);
    }

    // swscale needs aligned rows, including padding for the last SIMD store.
    CheckFFmpeg(av_frame_get_buffer(cover.get(), 32), "Failed to allocate cover");
    std::unique_ptr<SwsContext, decltype(&sws_freeContext)> scaler(sws_alloc_context(), sws_freeContext);
    if (!scaler)
        throw std::bad_alloc();
    auto set = [&](const char *key, int value) { CheckFFmpeg(av_opt_set_int(scaler.get(), key, value, 0), key); };
    set("srcw", frame->width);
    set("srch", frame->height);
    set("src_format", frame->format);
    set("src_range", frame->color_range == AVCOL_RANGE_JPEG);
    set("dstw", cover->width);
    set("dsth", cover->height);
    set("dst_format", format);
    set("dst_range", 1);
    set("sws_flags", SWS_BILINEAR);
    CheckFFmpeg(sws_init_context(scaler.get(), nullptr, nullptr), "Failed to configure video scaler");
    if (sws_scale(scaler.get(), frame->data, frame->linesize, 0, frame->height, cover->data, cover->linesize) != cover->height)
        throw std::runtime_error("Failed to scale video frame");
    return cover;
}

void AppendImage(void *context, void *data, int size)
{
    static_cast<MediaBuffer *>(context)->append(static_cast<const uint8_t *>(data), size);
}

uint8_t *AllocatePng(void *context, int size)
{
    auto &image = *static_cast<MediaBuffer *>(context);
    try
    {
        image.resize(size);
        return image.data();
    }
    catch (const std::bad_alloc &)
    {
        return nullptr; // Let stb release the compressed data before reporting failure.
    }
}

class GetVideoInfoWorker final : public MediaWorker
{
public:
    GetVideoInfoWorker(Napi::Env env, std::string path, std::string format)
        : MediaWorker(env), path_(std::move(path)), format_(std::move(format)),
          image_(env, format_ == "png" ? MaxEdge * MaxEdge * 4 : MaxJpegBytes + 4096) {}

private:
    void Execute() override
    {
        auto input = OpenMedia(path_, AVMEDIA_TYPE_VIDEO);
        const AVCodec *codec = nullptr;
        const int index = av_find_best_stream(input.get(), AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
        CheckFFmpeg(index, "No video stream");
        const AVStream *stream = input->streams[index];
        auto frame = FirstFrame(input.get(), stream, codec);
        width_ = frame->width;
        height_ = frame->height;
        videoCodec_ = avcodec_get_name(stream->codecpar->codec_id);
        if (input->duration != AV_NOPTS_VALUE)
            duration_ = static_cast<double>(input->duration) / AV_TIME_BASE;
        else if (stream->duration != AV_NOPTS_VALUE)
            duration_ = stream->duration * av_q2d(stream->time_base);

        input.reset();
        if (format_ == "png")
        {
            auto rgb = ScaleCover(frame.get(), AV_PIX_FMT_RGB24, MaxEdge);
            frame.reset();
            int size;
            if (!stbiw__write_png(rgb->data[0], rgb->linesize[0], rgb->width, rgb->height, 3, &size, AllocatePng, &image_))
                throw std::runtime_error("Failed to encode PNG cover");
            return;
        }

        if (std::max(width_, height_) > MaxEdge ||
            (frame->format != AV_PIX_FMT_YUV420P && frame->format != AV_PIX_FMT_YUVJ420P))
            frame = ScaleCover(frame.get(), AV_PIX_FMT_YUV420P, MaxEdge);
        for (;;)
        {
            for (int quality : {85, 60, 35})
            {
                image_.clear();
                const int ok = stbi_write_jpg_to_func(AppendImage, &image_, frame->width, frame->height, 3, frame.get(), quality);
                if (image_.size() > MaxJpegBytes)
                    continue;
                if (!ok)
                    throw std::runtime_error("Failed to encode JPEG cover");
                return;
            }
            frame = ScaleCover(frame.get(), AV_PIX_FMT_YUV420P, std::max(frame->width, frame->height) * 3 / 4);
        }
    }

    Value Result() override
    {
        auto result = Object::New(Env());
        result.Set("width", width_);
        result.Set("height", height_);
        result.Set("duration", duration_);
        result.Set("format", format_);
        result.Set("videoCodec", videoCodec_);
        result.Set("image", image_.Take(Env()));
        return result;
    }

    std::string path_, format_, videoCodec_;
    MediaBuffer image_;
    int width_, height_;
    double duration_ = 0;
};
}

Value GetVideoInfo(const CallbackInfo &info)
{
    if (!info[0].IsString())
        throw TypeError::New(info.Env(), "Expected a file path string");
    std::string format = "jpg";
    if (!info[1].IsUndefined())
    {
        if (!info[1].IsString())
            throw TypeError::New(info.Env(), "Expected image format jpg or png");
        format = info[1].As<String>().Utf8Value();
        if (format != "jpg" && format != "png")
            throw TypeError::New(info.Env(), "Expected image format jpg or png");
    }
    return MediaWorker::Start<GetVideoInfoWorker>(info.Env(), info[0].As<String>().Utf8Value(), std::move(format));
}
