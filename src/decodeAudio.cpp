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

enum class BufferCall { Transcode, PrepareSilk, Waveform };

class BufferWorker final : public MediaWorker
{
public:
    BufferWorker(Napi::Env env, BufferCall call, Value input, std::string format = {}, size_t maxBytes = SilkWaveformBins)
        : MediaWorker(env), call_(call), input_(input, call == BufferCall::PrepareSilk),
          output_(env, maxBytes, call == BufferCall::Waveform ? SilkWaveformBins : 0), format_(std::move(format))
    {
        if (input.IsString())
            path_ = input.As<String>().Utf8Value();
    }

private:
    void Execute() override
    {
        if (call_ == BufferCall::Waveform)
            SilkWaveform(input_, output_.data());
        else
            result_ = &TranscodeBuffer(path_, input_, format_, output_, call_ == BufferCall::PrepareSilk ? &duration_ : nullptr);
    }

    Value Result() override
    {
        auto bytes = result_->Take(Env());
        if (call_ != BufferCall::PrepareSilk)
            return bytes;
        auto result = Object::New(Env());
        result.Set("bytes", bytes);
        result.Set("duration", duration_);
        return result;
    }

    BufferCall call_;
    MediaBuffer input_, output_;
    MediaBuffer *result_ = &output_;
    std::string path_, format_;
    double duration_ = 0;
};

Uint8Array AudioBytes(const CallbackInfo &info)
{
    if (!info[0].IsTypedArray() || info[0].As<TypedArray>().TypedArrayType() != napi_uint8_array ||
        !info[0].As<TypedArray>().ByteLength())
        throw TypeError::New(info.Env(), "Expected a non-empty Buffer or Uint8Array");
    return info[0].As<Uint8Array>();
}

size_t OutputLimit(Value value)
{
    if (value.IsUndefined())
        return 256 * 1024 * 1024;
    if (!value.IsNumber())
        throw TypeError::New(value.Env(), "Expected maxOutputBytes (number)");
    const double limit = value.As<Number>().DoubleValue();
    if (limit < 1 || limit > 9007199254740991.0 || limit != std::floor(limit))
        throw RangeError::New(value.Env(), "maxOutputBytes must be a positive safe integer");
    return static_cast<size_t>(limit);
}
}

Value DecodeAudioBuffer(const CallbackInfo &info)
{
    auto bytes = AudioBytes(info);
    if (!info[1].IsString())
        throw TypeError::New(info.Env(), "Expected targetFormat (string)");
    return MediaWorker::Start<BufferWorker>(info.Env(), BufferCall::Transcode, bytes,
                                            info[1].As<String>().Utf8Value(), OutputLimit(info[2]));
}

Value PrepareSilk(const CallbackInfo &info)
{
    if (!info[0].IsString())
        AudioBytes(info);
    return MediaWorker::Start<BufferWorker>(info.Env(), BufferCall::PrepareSilk, info[0], "ntsilk", OutputLimit(info[1]));
}

Value GetSilkWaveform(const CallbackInfo &info)
{
    return MediaWorker::Start<BufferWorker>(info.Env(), BufferCall::Waveform, AudioBytes(info));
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
