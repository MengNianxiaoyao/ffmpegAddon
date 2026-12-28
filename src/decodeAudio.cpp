#include "decodeAudio.h"
#include "audioPipeline.h"
#include "mediaWorker.h"

namespace
{
// The caller determines the result shape, even for decodeAudioToFmt(..., "pcm").
enum class AudioCall { Format, PCM, NTSilk, File };

class AudioWorker final : public MediaWorker
{
public:
    AudioWorker(Napi::Env env, AudioCall call, std::string input, std::string output, std::string format, int rate)
        : MediaWorker(env), call_(call), input_(std::move(input)), output_(std::move(output)),
          format_(std::move(format)), rate_(rate) {}

private:
    void Execute() override
    {
        if (call_ == AudioCall::File)
            ConvertAudioFile(input_, output_, format_);
        else
            rate_ = TranscodeAudio(input_, output_, format_, rate_);
    }

    Value Result() override
    {
        if (call_ == AudioCall::NTSilk)
            return Env().Undefined();

        auto result = Object::New(Env());
        if (call_ == AudioCall::File)
        {
            result.Set("success", true);
            return result;
        }
        result.Set("result", true);
        result.Set("sampleRate", rate_);
        if (call_ == AudioCall::Format)
        {
            result.Set("channels", 1);
            result.Set("format", format_);
        }
        return result;
    }

    AudioCall call_;
    std::string input_, output_, format_;
    int rate_;
};

Value QueueAudio(const CallbackInfo &info, AudioCall call, const std::string &format, int rate)
{
    return MediaWorker::Start<AudioWorker>(info.Env(), call, info[0].As<String>().Utf8Value(),
                                           info[1].As<String>().Utf8Value(), format, rate);
}
}

Value DecodeAudioToFmt(const CallbackInfo &info)
{
    if (!info[0].IsString() || !info[1].IsString() || !info[2].IsString())
        throw TypeError::New(info.Env(), "Expected inputPath (string), outputPath (string), and targetFormat (string)");
    return QueueAudio(info, AudioCall::Format, info[2].As<String>().Utf8Value(),
                      info[3].IsNumber() ? info[3].As<Number>().Int32Value() : 0);
}

Value DecodeAudioToPCM(const CallbackInfo &info)
{
    if (!info[0].IsString() || !info[1].IsString())
        throw TypeError::New(info.Env(), "Expected inputPath (string) and outputPath (string)");
    return QueueAudio(info, AudioCall::PCM, "pcm", info[2].IsNumber() ? info[2].As<Number>().Int32Value() : 0);
}

Value ConvertToNTSilkTct(const CallbackInfo &info)
{
    if (!info[0].IsString() || !info[1].IsString())
        throw TypeError::New(info.Env(), "Expected input and output file path strings");
    return QueueAudio(info, AudioCall::NTSilk, "ntsilk", 0);
}

Value ConvertFile(const CallbackInfo &info)
{
    if (!info[0].IsString() || !info[1].IsString() || !info[2].IsString())
        throw TypeError::New(info.Env(), "Expected inputPath (string), outputPath (string), and outputFormat (string)");
    return QueueAudio(info, AudioCall::File, info[2].As<String>().Utf8Value(), 0);
}
