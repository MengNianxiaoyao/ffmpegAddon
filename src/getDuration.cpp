#include "getDuration.h"
#include "mediaInput.h"
#include "mediaWorker.h"
#include <algorithm>

class GetDurationWorker final : public MediaWorker
{
public:
    GetDurationWorker(Napi::Env env, std::string path) : MediaWorker(env), path_(std::move(path)) {}

private:
    void Execute() override
    {
        auto input = OpenMedia(path_);
        if (input->nb_streams == 1 && input->streams[0]->codecpar->codec_id == AV_CODEC_ID_NTSILK_S16LE)
        {
            // A SILK packet can hold one to five 20 ms frames. Only duration
            // queries need to inspect every packet before returning.
            auto packet = OwnFFmpeg<av_packet_free>(av_packet_alloc());
            int64_t samples = 0;
            int read;
            while ((read = av_read_frame(input.get(), packet.get())) >= 0)
            {
                samples += packet->duration;
                av_packet_unref(packet.get());
            }
            if (read != AVERROR_EOF)
                CheckFFmpeg(read, "Failed to read SILK packet");
            duration_ = static_cast<double>(samples) / input->streams[0]->codecpar->sample_rate;
            return;
        }
        if (input->duration != AV_NOPTS_VALUE)
        {
            duration_ = static_cast<double>(input->duration) / AV_TIME_BASE;
            return;
        }

        bool hasDuration = false;
        for (unsigned i = 0; i < input->nb_streams; ++i)
        {
            const AVStream *stream = input->streams[i];
            if (stream->duration != AV_NOPTS_VALUE)
            {
                hasDuration = true;
                duration_ = std::max(duration_, stream->duration * av_q2d(stream->time_base));
            }
        }
        if (!hasDuration)
            SetError("Input does not contain a known duration");
    }

    Value Result() override { return Number::New(Env(), duration_); }

    std::string path_;
    double duration_ = 0;
};

Value GetDuration(const CallbackInfo &info)
{
    if (!info[0].IsString())
        throw TypeError::New(info.Env(), "Expected a file path string");
    return MediaWorker::Start<GetDurationWorker>(info.Env(), info[0].As<String>().Utf8Value());
}
