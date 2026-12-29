#include "getDuration.h"
#include "mediaInput.h"
#include "mediaWorker.h"

class GetDurationWorker final : public MediaWorker
{
public:
    GetDurationWorker(Napi::Env env, std::string path) : MediaWorker(env), path_(std::move(path)) {}

private:
    void Execute() override
    {
        duration_ = MediaDuration(OpenMedia(path_).get());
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
