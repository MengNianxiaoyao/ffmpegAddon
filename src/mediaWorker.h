#pragma once

#include "ffmpegCommon.h"
#include <memory>
#include <utility>

// AsyncWorker turns exceptions from Execute() into OnError(). Only Result()
// runs on the JS thread and may construct Node values.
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
    void OnOK() final { deferred_.Resolve(Result()); }
    void OnError(const Napi::Error &error) final { deferred_.Reject(error.Value()); }
    Napi::Promise::Deferred deferred_;
};
