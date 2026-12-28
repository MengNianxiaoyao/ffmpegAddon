#include "decodeAudio.h"
#include "audioPipeline.h"
#include "mediaWorker.h"
#include <cmath>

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

class BufferWorker final : public MediaWorker
{
public:
    BufferWorker(Napi::Env env, Uint8Array input, std::string format = {}, size_t maxBytes = 0)
        : MediaWorker(env), format_(std::move(format)), maxBytes_(maxBytes)
    {
        // Snapshot the view before queuing: JS can mutate or transfer it immediately.
        bytes_.assign(input.Data(), input.Data() + input.ByteLength());
    }

private:
    void Execute() override
    {
        bytes_ = maxBytes_ ? TranscodeBuffer(bytes_, format_, maxBytes_) : SilkWaveform(bytes_);
    }

    Value Result() override { return TakeBuffer(bytes_); }

    std::vector<uint8_t> bytes_;
    std::string format_;
    size_t maxBytes_;
};

Uint8Array AudioBytes(const CallbackInfo &info)
{
    if (!info[0].IsTypedArray() || info[0].As<TypedArray>().TypedArrayType() != napi_uint8_array ||
        !info[0].As<TypedArray>().ByteLength())
        throw TypeError::New(info.Env(), "Expected a non-empty Buffer or Uint8Array");
    return info[0].As<Uint8Array>();
}
}

Value DecodeAudioBuffer(const CallbackInfo &info)
{
    auto bytes = AudioBytes(info);
    if (!info[1].IsString())
        throw TypeError::New(info.Env(), "Expected targetFormat (string)");
    double limit = 256 * 1024 * 1024;
    if (!info[2].IsUndefined())
    {
        if (!info[2].IsNumber())
            throw TypeError::New(info.Env(), "Expected maxOutputBytes (number)");
        limit = info[2].As<Number>().DoubleValue();
        if (limit < 1 || limit > 9007199254740991.0 || limit != std::floor(limit))
            throw RangeError::New(info.Env(), "maxOutputBytes must be a positive safe integer");
    }
    return MediaWorker::Start<BufferWorker>(info.Env(), bytes, info[1].As<String>().Utf8Value(), static_cast<size_t>(limit));
}

Value GetSilkWaveform(const CallbackInfo &info)
{
    return MediaWorker::Start<BufferWorker>(info.Env(), AudioBytes(info));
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
