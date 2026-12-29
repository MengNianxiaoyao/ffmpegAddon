#include "audioPipeline.h"
#include "mediaInput.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

namespace
{
struct AudioFormat
{
    const char *muxer;
    // convertFile specifies just the muxer and uses its default audio codec.
    AVCodecID codec = AV_CODEC_ID_NONE;
    AVSampleFormat sampleFormat = AV_SAMPLE_FMT_NONE;
    int bitRate = 0;
};

const std::map<std::string, AudioFormat> audioFormats = {
    {"mp3", {"mp3", AV_CODEC_ID_MP3, AV_SAMPLE_FMT_S16P, 128000}},
    {"amr", {"amr", AV_CODEC_ID_AMR_NB, AV_SAMPLE_FMT_S16, 12200}},
    {"wma", {"asf", AV_CODEC_ID_WMAV2, AV_SAMPLE_FMT_FLTP, 128000}},
    {"m4a", {"ipod", AV_CODEC_ID_AAC, AV_SAMPLE_FMT_FLTP, 128000}},
    {"spx", {"ogg", AV_CODEC_ID_SPEEX, AV_SAMPLE_FMT_S16, 24600}},
    {"ogg", {"ogg", AV_CODEC_ID_OPUS, AV_SAMPLE_FMT_FLTP, 48000}},
    {"wav", {"wav", AV_CODEC_ID_PCM_S16LE, AV_SAMPLE_FMT_S16, 0}},
    {"flac", {"flac", AV_CODEC_ID_FLAC, AV_SAMPLE_FMT_S16, 0}},
    {"pcm", {"s16le", AV_CODEC_ID_PCM_S16LE, AV_SAMPLE_FMT_S16, 0}},
    {"ntsilk", {"ntsilk_s16le", AV_CODEC_ID_NTSILK_S16LE, AV_SAMPLE_FMT_S16, 0}},
};

const AudioFormat &FindFormat(const std::string &format)
{
    const auto selected = audioFormats.find(format);
    if (selected == audioFormats.end())
        throw std::runtime_error("Unsupported output format");
    return selected->second;
}

// Seekable custom I/O lets muxers patch sizes and indexes after encoding.
class MemoryIO
{
public:
    explicit MemoryIO(MediaBuffer &bytes, bool write = false) : bytes_(bytes)
    {
        const int size = static_cast<int>(std::min<size_t>(32768, write ? bytes.limit() + 1 : bytes.size()));
        auto *buffer = static_cast<uint8_t *>(av_malloc(size));
        if (!buffer)
            throw std::bad_alloc();
        io_ = avio_alloc_context(buffer, size, write, this, write ? nullptr : Read, write ? Write : nullptr, Seek);
        if (!io_)
        {
            av_free(buffer);
            throw std::bad_alloc();
        }
    }

    ~MemoryIO()
    {
        av_freep(&io_->buffer); // FFmpeg can replace the original probe buffer.
        avio_context_free(&io_);
    }

    MemoryIO(const MemoryIO &) = delete;
    MemoryIO &operator=(const MemoryIO &) = delete;
    AVIOContext *get() const { return io_; }

private:
    static int64_t Seek(void *opaque, int64_t offset, int whence)
    {
        auto &io = *static_cast<MemoryIO *>(opaque);
        if (whence == AVSEEK_SIZE)
            return io.bytes_.size();
        // avio_seek resolves relative offsets before calling us.
        if (whence != SEEK_SET || offset < 0 || static_cast<size_t>(offset) > io.bytes_.size())
            return AVERROR(EINVAL);
        io.pos_ = offset;
        return offset;
    }

    static int Read(void *opaque, uint8_t *dst, int size)
    {
        auto &io = *static_cast<MemoryIO *>(opaque);
        const size_t count = std::min<size_t>(size, io.bytes_.size() - io.pos_);
        if (!count)
            return AVERROR_EOF;
        std::memcpy(dst, io.bytes_.data() + io.pos_, count);
        io.pos_ += count;
        return static_cast<int>(count);
    }

    static int Write(void *opaque, const uint8_t *src, int size)
    {
        auto &io = *static_cast<MemoryIO *>(opaque);
        const size_t end = io.pos_ + size;
        if (end > io.bytes_.limit())
            return AVERROR(EFBIG);
        auto &bytes = io.bytes_;
        try
        {
            // NT SILK is append-only. With packet flushing disabled, a partial
            // first block contains the entire stream, including the header.
            if (io.io_->min_packet_size && !bytes.size() && size < io.io_->buffer_size)
                bytes.resizeFixed(end);
            else if (end > bytes.size())
                bytes.resize(end);
        }
        catch (const std::bad_alloc &)
        {
            return AVERROR(ENOMEM);
        }
        std::memcpy(bytes.data() + io.pos_, src, size);
        io.pos_ = end;
        return size;
    }

    AVIOContext *io_;
    MediaBuffer &bytes_;
    size_t pos_ = 0;
};

int SelectSampleRate(const AVCodec *codec, int requestedRate, int inputRate)
{
    if (requestedRate < 0 || inputRate <= 0)
        throw std::runtime_error("Invalid audio sample rate");
    if (codec->id == AV_CODEC_ID_AMR_NB)
    {
        if (requestedRate > 0 && requestedRate != 8000)
            throw std::runtime_error("Requested sample rate is not supported by the encoder");
        return 8000;
    }
    const void *config = nullptr;
    CheckFFmpeg(avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_SAMPLE_RATE, 0, &config, nullptr),
                "Failed to query encoder sample rates");
    const auto *rates = static_cast<const int *>(config);
    if (!rates)
        return requestedRate > 0 ? requestedRate : inputRate;
    int closest = rates[0];
    for (const int *rate = rates; *rate; ++rate)
    {
        if (*rate == requestedRate)
            return requestedRate;
        if (std::abs(*rate - inputRate) < std::abs(closest - inputRate))
            closest = *rate;
    }
    if (requestedRate > 0)
        throw std::runtime_error("Requested sample rate is not supported by the encoder");
    return closest;
}

template <typename Consume>
void DecodeFrames(AVCodecContext *decoder, AVFrame *frame, const AVPacket *packet, Consume consume)
{
    CheckFFmpeg(avcodec_send_packet(decoder, packet), "Failed to send audio packet");
    int result;
    while ((result = avcodec_receive_frame(decoder, frame)) >= 0)
        consume(frame);
    if (result != AVERROR(EAGAIN) && result != AVERROR_EOF)
        CheckFFmpeg(result, "Failed to decode audio");
}

class AudioStream
{
public:
    AudioStream(AVFormatContext *output, const AVStream *source, const AVCodec *decoder, const AVCodec *encoder,
                const AudioFormat &format, int requestedRate)
        : output_(output), decoder_(OpenDecoder(source, decoder)),
          encoder_(OwnFFmpeg<avcodec_free_context>(avcodec_alloc_context3(encoder)))
    {
        encoder_->sample_rate = SelectSampleRate(encoder, requestedRate, decoder_->sample_rate);
        encoder_->time_base = {1, encoder_->sample_rate};
        if (format.codec == AV_CODEC_ID_NONE)
        {
            const void *config = nullptr;
            CheckFFmpeg(avcodec_get_supported_config(nullptr, encoder, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0, &config, nullptr),
                        "Failed to query encoder sample formats");
            encoder_->sample_fmt = config ? *static_cast<const AVSampleFormat *>(config) : decoder_->sample_fmt;
            if (decoder_->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
                av_channel_layout_default(&encoder_->ch_layout, decoder_->ch_layout.nb_channels);
            else
                CheckFFmpeg(av_channel_layout_copy(&encoder_->ch_layout, &decoder_->ch_layout), "Failed to copy channel layout");
        }
        else
        {
            encoder_->sample_fmt = format.sampleFormat;
            encoder_->bit_rate = format.bitRate;
            av_channel_layout_default(&encoder_->ch_layout, 1);
        }
        if (encoder->capabilities & AV_CODEC_CAP_EXPERIMENTAL)
            encoder_->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
        if (output_->oformat->flags & AVFMT_GLOBALHEADER)
            encoder_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        CheckFFmpeg(avcodec_open2(encoder_.get(), encoder, nullptr), "Failed to open encoder");

        outputStream_ = avformat_new_stream(output_, nullptr);
        if (!outputStream_)
            throw std::bad_alloc();
        outputStream_->time_base = encoder_->time_base;
        CheckFFmpeg(avcodec_parameters_from_context(outputStream_->codecpar, encoder_.get()), "Failed to copy encoder parameters");
        if (decoder_->sample_rate == encoder_->sample_rate && decoder_->sample_fmt == encoder_->sample_fmt &&
            decoder_->ch_layout.nb_channels == encoder_->ch_layout.nb_channels &&
            (decoder_->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC ||
             av_channel_layout_compare(&decoder_->ch_layout, &encoder_->ch_layout) == 0))
            return;

        SwrContext *resampler = nullptr;
        CheckFFmpeg(swr_alloc_set_opts2(&resampler, &encoder_->ch_layout, encoder_->sample_fmt, encoder_->sample_rate,
                                        &decoder_->ch_layout, decoder_->sample_fmt, decoder_->sample_rate, 0, nullptr),
                    "Failed to allocate resampler");
        resampler_.reset(resampler);
        CheckFFmpeg(swr_init(resampler_.get()), "Failed to initialize resampler");
        resampledFrame_ = OwnFFmpeg<av_frame_free>(av_frame_alloc());
    }

    int SampleRate() const { return encoder_->sample_rate; }

    void Decode(const AVPacket *packet)
    {
        DecodeFrames(decoder_.get(), decodedFrame_.get(), packet, [this](AVFrame *frame) {
            if (resampler_)
                Resample(frame);
            else
                Submit(frame);
        });
    }

    void Finish()
    {
        Decode(nullptr);
        if (resampler_)
            while (Resample(nullptr) > 0) {}
        if (buffered_)
        {
            // avcodec_send_frame pads the final frame for fixed-size encoders.
            pending_->nb_samples = buffered_;
            Encode(pending_.get());
        }
        Encode(nullptr);
    }

private:
    void PrepareFrame(AVFrame *frame, int sampleCount)
    {
        if (frame->nb_samples >= sampleCount && av_frame_is_writable(frame))
            return;
        av_frame_unref(frame);
        frame->format = encoder_->sample_fmt;
        frame->sample_rate = encoder_->sample_rate;
        frame->nb_samples = sampleCount;
        CheckFFmpeg(av_channel_layout_copy(&frame->ch_layout, &encoder_->ch_layout), "Failed to copy channel layout");
        CheckFFmpeg(av_frame_get_buffer(frame, 0), "Failed to allocate audio frame");
    }

    int Resample(const AVFrame *frame)
    {
        const int inputSamples = frame ? frame->nb_samples : 0;
        const int capacity = swr_get_out_samples(resampler_.get(), inputSamples);
        CheckFFmpeg(capacity, "Failed to size resampled audio");
        if (capacity == 0)
            return 0;
        PrepareFrame(resampledFrame_.get(), capacity);
        const int converted = swr_convert(resampler_.get(), resampledFrame_->extended_data, capacity,
                                          frame ? const_cast<const uint8_t **>(frame->extended_data) : nullptr, inputSamples);
        CheckFFmpeg(converted, "Failed to resample audio");
        if (converted > 0)
        {
            const int allocated = resampledFrame_->nb_samples;
            resampledFrame_->nb_samples = converted;
            Submit(resampledFrame_.get());
            resampledFrame_->nb_samples = allocated;
        }
        return converted;
    }

    void Submit(AVFrame *frame)
    {
        const int size = encoder_->frame_size;
        if (!size || (!buffered_ && frame->nb_samples == size))
            return Encode(frame);

        // Assemble fixed-size frames directly, keeping at most one partial frame.
        if (!pending_)
            pending_ = OwnFFmpeg<av_frame_free>(av_frame_alloc());
        for (int offset = 0; offset < frame->nb_samples;)
        {
            if (!buffered_)
                PrepareFrame(pending_.get(), size);
            const int count = std::min(size - buffered_, frame->nb_samples - offset);
            CheckFFmpeg(av_samples_copy(pending_->extended_data, frame->extended_data, buffered_, offset, count,
                                         encoder_->ch_layout.nb_channels, encoder_->sample_fmt),
                        "Failed to assemble audio frame");
            offset += count;
            buffered_ += count;
            if (buffered_ == size)
            {
                Encode(pending_.get());
                buffered_ = 0;
            }
        }
    }

    void Encode(AVFrame *frame)
    {
        if (frame)
        {
            frame->pts = nextPts_;
            nextPts_ += frame->nb_samples;
        }
        CheckFFmpeg(avcodec_send_frame(encoder_.get(), frame), "Failed to encode audio frame");
        int result;
        while ((result = avcodec_receive_packet(encoder_.get(), outputPacket_.get())) >= 0)
        {
            outputPacket_->stream_index = outputStream_->index;
            av_packet_rescale_ts(outputPacket_.get(), encoder_->time_base, outputStream_->time_base);
            CheckFFmpeg(av_interleaved_write_frame(output_, outputPacket_.get()), "Failed to write encoded audio");
        }
        if (result != AVERROR(EAGAIN) && result != AVERROR_EOF)
            CheckFFmpeg(result, "Failed to receive encoded audio");
    }

    AVFormatContext *output_;
    AVStream *outputStream_;
    FFmpegPtr<AVCodecContext, avcodec_free_context> decoder_, encoder_;
    FFmpegPtr<SwrContext, swr_free> resampler_;
    FFmpegPtr<AVFrame, av_frame_free> decodedFrame_ = OwnFFmpeg<av_frame_free>(av_frame_alloc());
    FFmpegPtr<AVFrame, av_frame_free> resampledFrame_, pending_;
    int buffered_ = 0;
    FFmpegPtr<AVPacket, av_packet_free> outputPacket_ = OwnFFmpeg<av_packet_free>(av_packet_alloc());
    int64_t nextPts_ = 0;
};

void CloseOutput(AVFormatContext *output)
{
    if (output->pb && !(output->flags & AVFMT_FLAG_CUSTOM_IO))
        avio_closep(&output->pb);
    avformat_free_context(output);
}

int Convert(AVFormatContext *input, const std::string &outputPath, const AudioFormat &format, int requestedRate,
            AVIOContext *io = nullptr)
{
    AVFormatContext *raw = nullptr;
    CheckFFmpeg(avformat_alloc_output_context2(&raw, nullptr, format.muxer, outputPath.c_str()), "Failed to allocate output context");
    std::unique_ptr<AVFormatContext, decltype(&CloseOutput)> output(raw, CloseOutput);
    const bool useMuxerDefaults = format.codec == AV_CODEC_ID_NONE;
    const AVCodec *encoder = avcodec_find_encoder(useMuxerDefaults ? output->oformat->audio_codec : format.codec);
    if (!encoder)
        throw std::runtime_error("Encoder not found");

    // Input indexes can include video or other skipped tracks. Each AudioStream
    // keeps the actual output stream assigned by the muxer.
    std::map<int, AudioStream> streams;
    if (useMuxerDefaults)
    {
        for (unsigned i = 0; i < input->nb_streams; ++i)
        {
            const AVStream *source = input->streams[i];
            if (source->codecpar->codec_type != AVMEDIA_TYPE_AUDIO)
                continue;
            if (const AVCodec *decoder = avcodec_find_decoder(source->codecpar->codec_id))
                streams.try_emplace(source->index, output.get(), source, decoder, encoder, format, requestedRate);
        }
        if (streams.empty())
            throw std::runtime_error("No decodable audio stream");
    }
    else
    {
        const AVCodec *decoder = nullptr;
        const int index = av_find_best_stream(input, AVMEDIA_TYPE_AUDIO, -1, -1, &decoder, 0);
        CheckFFmpeg(index, "No decodable audio stream");
        streams.try_emplace(index, output.get(), input->streams[index], decoder, encoder, format, requestedRate);
    }

    auto packet = OwnFFmpeg<av_packet_free>(av_packet_alloc());
    if (io)
    {
        output->flags |= AVFMT_FLAG_CUSTOM_IO;
        output->pb = io;
    }
    else if (!(output->oformat->flags & AVFMT_NOFILE))
        CheckFFmpeg(avio_open(&output->pb, outputPath.c_str(), AVIO_FLAG_WRITE), "Failed to open output file");
    CheckFFmpeg(avformat_write_header(output.get(), nullptr), "Failed to write audio header");
    int read;
    while ((read = av_read_frame(input, packet.get())) >= 0)
    {
        auto stream = streams.find(packet->stream_index);
        if (stream != streams.end())
            stream->second.Decode(packet.get());
        av_packet_unref(packet.get());
    }
    if (read != AVERROR_EOF)
        CheckFFmpeg(read, "Failed to read audio packet");
    for (auto &stream : streams)
        stream.second.Finish();
    CheckFFmpeg(av_write_trailer(output.get()), "Failed to finish audio container");
    if (io)
    {
        avio_flush(io);
        CheckFFmpeg(io->error, "Failed to write audio buffer");
    }
    else if (output->pb)
        CheckFFmpeg(avio_closep(&output->pb), "Failed to close output file");
    return streams.begin()->second.SampleRate();
}
}

int TranscodeAudio(const std::string &inputPath, const std::string &outputPath,
                   const std::string &format, int requestedSampleRate)
{
    const auto &selected = FindFormat(format);
    auto input = OpenMedia(inputPath, AVMEDIA_TYPE_AUDIO);
    return Convert(input.get(), outputPath, selected, requestedSampleRate);
}

void ConvertAudioFile(const std::string &inputPath, const std::string &outputPath, const std::string &muxer)
{
    auto input = OpenMedia(inputPath, AVMEDIA_TYPE_AUDIO);
    Convert(input.get(), outputPath, {muxer.c_str()}, 0);
}

MediaBuffer &TranscodeBuffer(const std::string &path, MediaBuffer &bytes, const std::string &format,
                             MediaBuffer &result, double *sourceDuration)
{
    const auto &selected = FindFormat(format);
    std::optional<MemoryIO> source;
    if (bytes.size())
        source.emplace(bytes);
    auto input = OpenMedia(path, AVMEDIA_TYPE_AUDIO, source ? source->get() : nullptr, sourceDuration != nullptr);
    const size_t maxBytes = result.limit();
    if (sourceDuration)
    {
        // Use the original duration, before the encoder pads its last frame.
        *sourceDuration = MediaDuration(input.get());
        if (input->nb_streams == 1 && input->streams[0]->codecpar->codec_id == AV_CODEC_ID_NTSILK_S16LE)
        {
            // Preserve the exact header and end marker, including QQ AI's 0x03 prefix.
            const int64_t size = avio_size(input->pb);
            if (size < 0)
                throw std::runtime_error("Failed to determine SILK size");
            if (static_cast<size_t>(size) > maxBytes)
                throw std::runtime_error("converted audio too large: limit " + std::to_string(maxBytes));
            if (source)
                return bytes;
            if (avio_seek(input->pb, 0, SEEK_SET) < 0)
                throw std::runtime_error("Failed to rewind SILK input");
            result.resizeFixed(size);
            for (size_t offset = 0; offset < result.size();)
            {
                const int count = static_cast<int>(std::min<size_t>(result.size() - offset, INT_MAX));
                const int read = avio_read(input->pb, result.data() + offset, count);
                if (read != count)
                    throw std::runtime_error("Failed to read SILK input");
                offset += read;
            }
            return result;
        }
    }
    MemoryIO output(result, true);
    if (selected.codec == AV_CODEC_ID_NTSILK_S16LE)
        output.get()->min_packet_size = output.get()->buffer_size;
    if (selected.codec == AV_CODEC_ID_PCM_S16LE)
    {
        // Send whole PCM packets straight to the output. Bound the initial
        // allocation based on untrusted duration metadata; writes still check the limit.
        output.get()->direct = 1;
        if (input->nb_streams == 1)
        {
            const AVStream *stream = input->streams[0];
            const int rate = stream->codecpar->sample_rate;
            if (stream->duration > 0 && rate > 0)
            {
                const int64_t samples = av_rescale_q(stream->duration, stream->time_base, {1, rate});
                if (samples > 0 && samples <= 4 * 1024 * 1024)
                    result.reserve(std::min<size_t>(maxBytes, 2 * samples + (format == "wav" ? 256 : 0)));
            }
        }
    }
    try
    {
        Convert(input.get(), "output." + format, selected, 0, output.get());
    }
    catch (const std::runtime_error &)
    {
        if (output.get()->error == AVERROR(EFBIG))
            throw std::runtime_error("converted audio too large: limit " + std::to_string(maxBytes));
        throw;
    }
    return result;
}

void SilkWaveform(MediaBuffer &bytes, uint8_t *result)
{
    MemoryIO source(bytes);
    auto input = OpenMedia("", AVMEDIA_TYPE_AUDIO, source.get());
    if (input->nb_streams != 1 || input->streams[0]->codecpar->codec_id != AV_CODEC_ID_NTSILK_S16LE)
        throw std::runtime_error("Expected SILK audio");
    auto decoder = OpenDecoder(input->streams[0], avcodec_find_decoder(AV_CODEC_ID_NTSILK_S16LE));
    auto packet = OwnFFmpeg<av_packet_free>(av_packet_alloc());
    auto frame = OwnFFmpeg<av_frame_free>(av_frame_alloc());

    // Each 20 ms SILK frame has 480 mono samples at 24 kHz. Every final
    // window boundary is therefore a multiple of 16, even for multi-frame packets.
    constexpr int bins = SilkWaveformBins, group = 480 / bins;
    std::vector<uint8_t> peaks;
    auto collect = [&](AVFrame *decoded) {
        const auto *samples = reinterpret_cast<const int16_t *>(decoded->data[0]);
        for (int i = 0; i < decoded->nb_samples; i += group)
        {
            int peak = 0;
            for (int j = 0; j < group; ++j)
                peak = std::max(peak, std::abs(static_cast<int>(samples[i + j])));
            peaks.push_back(static_cast<uint8_t>((peak * 255 + 16383) / 32767));
        }
    };
    int read;
    while ((read = av_read_frame(input.get(), packet.get())) >= 0)
    {
        DecodeFrames(decoder.get(), frame.get(), packet.get(), collect);
        av_packet_unref(packet.get());
    }
    if (read != AVERROR_EOF)
        CheckFFmpeg(read, "Failed to read SILK packet");
    DecodeFrames(decoder.get(), frame.get(), nullptr, collect);

    const auto width = peaks.size() / bins;
    if (width)
        for (size_t i = 0; i < bins; ++i)
            result[i] = *std::max_element(peaks.begin() + i * width, peaks.begin() + (i + 1) * width);
    if (!width || std::all_of(result, result + bins, [](uint8_t peak) { return peak == 0; }))
        std::fill_n(result, bins, 25);
}
