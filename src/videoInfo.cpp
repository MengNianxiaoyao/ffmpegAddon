#include "videoInfo.h"
#include "mediaInput.h"
#include "mediaWorker.h"
#include <algorithm>
#include <cstring>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace
{
// Keep some headroom below QQ's 1 MiB cover limit.
constexpr int MaxEdge = 1920;
constexpr size_t MaxJpegBytes = 900 * 1024;
constexpr int MinQuality = 30;

auto FirstFrame(AVFormatContext *input, const AVStream *stream, const AVCodec *codec)
{
    auto decoder = OpenDecoder(stream, codec);
    auto packet = OwnFFmpeg<av_packet_free>(av_packet_alloc());
    auto frame = OwnFFmpeg<av_frame_free>(av_frame_alloc());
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
            av_packet_unref(packet.get());
        }
        const int result = avcodec_receive_frame(decoder.get(), frame.get());
        if (result == AVERROR(EAGAIN))
            continue;
        CheckFFmpeg(result, "Failed to extract video frame");
        return frame;
    }
}

auto ScaleCover(const AVFrame *frame)
{
    auto rgb = OwnFFmpeg<av_frame_free>(av_frame_alloc());
    rgb->format = AV_PIX_FMT_RGB24;
    rgb->width = frame->width;
    rgb->height = frame->height;
    const int edge = std::max(frame->width, frame->height);
    if (edge > MaxEdge)
    {
        const double scale = static_cast<double>(MaxEdge) / edge;
        rgb->width = std::max(2, static_cast<int>(frame->width * scale) & ~1);
        rgb->height = std::max(2, static_cast<int>(frame->height * scale) & ~1);
    }

    // swscale needs aligned rows, including padding for the last SIMD store.
    CheckFFmpeg(av_frame_get_buffer(rgb.get(), 32), "Failed to allocate cover");
    std::unique_ptr<SwsContext, decltype(&sws_freeContext)> scaler(
        sws_getContext(frame->width, frame->height, static_cast<AVPixelFormat>(frame->format),
                       rgb->width, rgb->height, AV_PIX_FMT_RGB24, SWS_BILINEAR, nullptr, nullptr, nullptr),
        sws_freeContext);
    if (!scaler)
        throw std::runtime_error("Failed to create video scaler");
    if (sws_scale(scaler.get(), frame->data, frame->linesize, 0, frame->height, rgb->data, rgb->linesize) != rgb->height)
        throw std::runtime_error("Failed to scale video frame");
    return rgb;
}

void AppendImage(void *context, void *data, int size)
{
    auto &image = *static_cast<std::vector<uint8_t> *>(context);
    const auto *bytes = static_cast<const uint8_t *>(data);
    image.insert(image.end(), bytes, bytes + size);
}

class GetVideoInfoWorker final : public MediaWorker
{
public:
    GetVideoInfoWorker(Napi::Env env, std::string path, std::string format)
        : MediaWorker(env), path_(std::move(path)), format_(std::move(format)) {}

private:
    void Execute() override
    {
        auto input = OpenMedia(path_);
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

        auto rgb = ScaleCover(frame.get());
        auto *pixels = rgb->data[0];
        const int stride = rgb->linesize[0];
        if (format_ == "png")
        {
            if (!stbi_write_png_to_func(AppendImage, &image_, rgb->width, rgb->height, 3, pixels, stride))
                throw std::runtime_error("Failed to encode PNG cover");
            return;
        }

        // Only the JPEG writer requires tightly packed rows. Compact in place
        // after swscale has finished; adjacent source and destination rows overlap.
        const int rowBytes = rgb->width * 3;
        if (stride != rowBytes)
        {
            for (int row = 1; row < rgb->height; ++row)
                std::memmove(pixels + row * rowBytes, pixels + row * stride, rowBytes);
        }
        for (int quality = 85;; quality = std::max(MinQuality, quality - 15))
        {
            image_.clear();
            if (!stbi_write_jpg_to_func(AppendImage, &image_, rgb->width, rgb->height, 3, pixels, quality))
                throw std::runtime_error("Failed to encode JPEG cover");
            if (image_.size() <= MaxJpegBytes || quality == MinQuality)
                return;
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
        result.Set("image", Napi::Buffer<uint8_t>::Copy(Env(), image_.data(), image_.size()));
        return result;
    }

    std::string path_, format_, videoCodec_;
    std::vector<uint8_t> image_;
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
