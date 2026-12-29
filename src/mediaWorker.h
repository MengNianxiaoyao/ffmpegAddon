#pragma once

#include "ffmpegCommon.h"
#include <memory>
#include <utility>

// AsyncWorker turns exceptions from Execute() into OnError(). Build the
// result and settle the promise on the JS thread.
class MediaWorker : public Napi::AsyncWorker
{
public:
    template <typename Worker, typename... Args>
    static Napi::Promise Start(Napi::Env env, Args &&...args)
    {
        auto worker = std::make_unique<Worker>(env, std::forward<Args>(args)...);
        auto promise = worker->deferred_.Promise();
        worker->Queue();
        worker.release(); // AsyncWorker owns its lifetime once queued.
        return promise;
    }

protected:
    explicit MediaWorker(Napi::Env env) : AsyncWorker(env), deferred_(Napi::Promise::Deferred::New(env)) {}

private:
    virtual Napi::Value Result() = 0;
    void OnOK() final
    {
        try
        {
            deferred_.Resolve(Result());
        }
        catch (const Napi::Error &error)
        {
            OnError(error);
        }
    }
    void OnError(const Napi::Error &error) final { deferred_.Reject(error.Value()); }
    Napi::Promise::Deferred deferred_;
};
