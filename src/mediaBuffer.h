#pragma once

#include "ffmpegCommon.h"
#include <algorithm>
#include <cstring>

// Fixed-size input snapshots and growable output are private to one worker
// until Take() hands the finished bytes to JS.
class MediaBuffer
{
public:
    MediaBuffer(Napi::Env env, size_t limit, size_t size = 0);
    MediaBuffer(Napi::Value input, bool passThrough);
    MediaBuffer(const MediaBuffer &) = delete;
    MediaBuffer &operator=(const MediaBuffer &) = delete;

    size_t size() const { return size_; }
    size_t limit() const { return limit_; }
    uint8_t *data() const { return data_; }
    void clear() { size_ = 0; }
    void reserve(size_t capacity);
    void resizeFixed(size_t size)
    {
        // The caller has checked the final size against the output limit.
        limit_ = size;
#ifdef _WIN32
        fixed_ = true;
#endif
        resize(size);
    }
    void resize(size_t size)
    {
        if (size > capacity_)
            reserve(std::max(size, std::min(limit_, capacity_ * 2)));
        size_ = size;
    }

    void append(const uint8_t *bytes, size_t count)
    {
        // stb emits JPEG entropy data one byte at a time.
        if (count == 1 && size_ < capacity_)
        {
            data_[size_++] = *bytes;
            return;
        }
        const size_t offset = size_;
        resize(offset + count);
        std::memcpy(data_ + offset, bytes, count);
    }

    Napi::Buffer<uint8_t> Take(Napi::Env env);
#ifdef _WIN32
    ~MediaBuffer();
#endif

private:
    size_t limit_ = 0, size_ = 0, capacity_ = 0;
    uint8_t *data_ = nullptr;
    std::vector<uint8_t> storage_;
#ifdef _WIN32
    static void Grow(napi_env env, napi_value, void *context, void *request);
    void Allocate(Napi::Env env, size_t capacity);
    void ResizeStore(size_t size);
    Napi::ObjectReference store_;
    Napi::FunctionReference resize_;
    napi_threadsafe_function grow_ = nullptr;
    bool fixed_ = false;
#endif
};
