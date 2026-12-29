#include "mediaBuffer.h"

// Snapshot only the given view: JS can mutate or transfer it after queuing.
MediaBuffer::MediaBuffer(Napi::Value input, bool passThrough)
{
    if (input.IsString())
        return;
    auto bytes = input.As<Napi::Uint8Array>();
    size_ = capacity_ = bytes.ByteLength();
#ifdef _WIN32
    // Only an upload can return its input. Release other snapshots with the
    // worker instead of waiting for V8 to collect a second ArrayBuffer.
    if (passThrough)
    {
        auto buffer = Napi::ArrayBuffer::New(input.Env(), size_);
        store_ = Napi::Persistent(buffer.As<Napi::Object>());
        data_ = static_cast<uint8_t *>(buffer.Data());
        std::memcpy(data_, bytes.Data(), size_);
        return;
    }
#endif
    storage_.assign(bytes.Data(), bytes.Data() + size_);
    data_ = storage_.data();
}

#ifdef _WIN32
#include <future>

// External Buffer finalizers can wake a closing libuv handle on Windows.
// Reserve virtual address space, committing only the pages we actually use.
MediaBuffer::MediaBuffer(Napi::Env env, size_t limit, size_t size) : limit_(limit), size_(size)
{
    capacity_ = std::min<size_t>(65536, limit);
    Napi::ArrayBuffer buffer;
    if (size == limit)
        buffer = Napi::ArrayBuffer::New(env, size);
    else
    {
        auto options = Napi::Object::New(env);
        // A caller may supply Number.MAX_SAFE_INTEGER even for a tiny output.
        constexpr size_t maxReservation = size_t{1} << 32;
        limit_ = std::min(limit, maxReservation);
        options.Set("maxByteLength", static_cast<double>(limit_));
        buffer = env.Global().Get("ArrayBuffer").As<Napi::Function>()
                     .New({Napi::Number::New(env, static_cast<double>(capacity_)), options}).As<Napi::ArrayBuffer>();
        resize_ = Napi::Persistent(buffer.Get("resize").As<Napi::Function>());
    }
    store_ = Napi::Persistent(buffer.As<Napi::Object>());
    data_ = static_cast<uint8_t *>(buffer.Data());
    if (capacity_ < limit_ && napi_create_threadsafe_function(env, nullptr, nullptr, Napi::String::New(env, "media:grow"),
            0, 1, nullptr, nullptr, this, Grow, &grow_) != napi_ok)
        throw Napi::Error::New(env);
}

MediaBuffer::~MediaBuffer()
{
    if (grow_)
        napi_release_threadsafe_function(grow_, napi_tsfn_release);
}

void MediaBuffer::ResizeStore(size_t size)
{
    auto buffer = store_.Value().As<Napi::ArrayBuffer>();
    resize_.Call(buffer, {Napi::Number::New(buffer.Env(), static_cast<double>(size))});
    if (buffer.ByteLength() != size || (size && buffer.Data() != data_))
        throw Napi::Error::New(buffer.Env(), "Failed to resize media buffer in place");
}

struct Growth
{
    size_t capacity;
    std::promise<bool> done;
};

void MediaBuffer::Grow(napi_env env, napi_value, void *context, void *request)
{
    auto &change = *static_cast<Growth *>(request);
    // Move before signalling: the worker may destroy the request immediately.
    auto done = std::move(change.done);
    // Node drains outstanding requests with a null env during Worker shutdown.
    if (env)
    {
        try
        {
            static_cast<MediaBuffer *>(context)->ResizeStore(change.capacity);
        }
        catch (const Napi::Error &)
        {
            done.set_value(false);
            return;
        }
    }
    done.set_value(env != nullptr);
}

Napi::Buffer<uint8_t> MediaBuffer::Take(Napi::Env env)
{
    if (size_ != capacity_)
        ResizeStore(size_);
    napi_value result;
    if (node_api_create_buffer_from_arraybuffer(env, store_.Value(), 0, size_, &result) != napi_ok)
        throw Napi::Error::New(env);
    return Napi::Buffer<uint8_t>(env, result);
}
#else
MediaBuffer::MediaBuffer(Napi::Env, size_t limit, size_t size) : limit_(limit), size_(size), capacity_(size), storage_(size)
{
    data_ = storage_.data();
}

Napi::Buffer<uint8_t> MediaBuffer::Take(Napi::Env env)
{
    if (!size_)
        return Napi::Buffer<uint8_t>::New(env, 0);
    // Keep the storage alive with the Buffer. Sandboxed runtimes get a copy.
    return Napi::Buffer<uint8_t>::NewOrCopy(env, data_, size_,
        [storage = std::move(storage_)](Napi::Env, uint8_t *) {});
}
#endif

void MediaBuffer::reserve(size_t capacity)
{
    if (capacity <= capacity_)
        return;
    if (capacity > limit_)
        throw std::bad_alloc();
#ifdef _WIN32
    // Only the JS thread may resize. The worker stops touching the backing
    // store until the callback completes, keeping the request alive too.
    Growth change{capacity, {}};
    auto done = change.done.get_future();
    const auto status = napi_call_threadsafe_function(grow_, &change, napi_tsfn_nonblocking);
    if (status == napi_closing)
        grow_ = nullptr; // Node has released our thread's reference.
    if (status != napi_ok || !done.get())
        throw std::bad_alloc();
#else
    storage_.resize(capacity);
    data_ = storage_.data();
#endif
    capacity_ = capacity;
}
