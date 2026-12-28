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

    Napi::Buffer<uint8_t> TakeBuffer(std::vector<uint8_t> &bytes)
    {
        if (bytes.empty())
            return Napi::Buffer<uint8_t>::New(Env(), 0);
#ifdef _WIN32
        // External Buffer finalizers can wake a closing libuv handle on Windows.
        return Napi::Buffer<uint8_t>::Copy(Env(), bytes.data(), bytes.size());
#else
        auto *data = bytes.data();
        const auto size = bytes.size();
        // Keep the vector alive with the Buffer. Sandboxed runtimes get a copy.
        return Napi::Buffer<uint8_t>::NewOrCopy(Env(), data, size,
            [storage = std::move(bytes)](Napi::Env, uint8_t *) {});
#endif
    }

private:
    virtual Napi::Value Result() = 0;
    void OnOK() final { deferred_.Resolve(Result()); }
    void OnError(const Napi::Error &error) final { deferred_.Reject(error.Value()); }
    Napi::Promise::Deferred deferred_;
};
