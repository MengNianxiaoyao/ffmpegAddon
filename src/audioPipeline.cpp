#include "audioPipeline.h"
#include "mediaInput.h"
#include <algorithm>
#include <cmath>
#include <map>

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
        CheckFFmpeg(avcodec_send_packet(decoder_.get(), packet), "Failed to send audio packet");
        int result;
        while ((result = avcodec_receive_frame(decoder_.get(), decodedFrame_.get())) >= 0)
        {
            if (resampler_)
                Resample(decodedFrame_.get());
            else
                Submit(decodedFrame_.get());
        }
        if (result != AVERROR(EAGAIN) && result != AVERROR_EOF)
            CheckFFmpeg(result, "Failed to decode audio");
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
    if (output->pb)
        avio_closep(&output->pb);
    avformat_free_context(output);
}

int Convert(const std::string &inputPath, const std::string &outputPath, const AudioFormat &format, int requestedRate)
{
    auto input = OpenMedia(inputPath, AVMEDIA_TYPE_AUDIO);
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
        const int index = av_find_best_stream(input.get(), AVMEDIA_TYPE_AUDIO, -1, -1, &decoder, 0);
        CheckFFmpeg(index, "No decodable audio stream");
        streams.try_emplace(index, output.get(), input->streams[index], decoder, encoder, format, requestedRate);
    }

    auto packet = OwnFFmpeg<av_packet_free>(av_packet_alloc());
    if (!(output->oformat->flags & AVFMT_NOFILE))
        CheckFFmpeg(avio_open(&output->pb, outputPath.c_str(), AVIO_FLAG_WRITE), "Failed to open output file");
    CheckFFmpeg(avformat_write_header(output.get(), nullptr), "Failed to write audio header");
    int read;
    while ((read = av_read_frame(input.get(), packet.get())) >= 0)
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
    if (output->pb)
        CheckFFmpeg(avio_closep(&output->pb), "Failed to close output file");
    return streams.begin()->second.SampleRate();
}
}

int TranscodeAudio(const std::string &inputPath, const std::string &outputPath,
                   const std::string &format, int requestedSampleRate)
{
    const auto selectedFormat = audioFormats.find(format);
    if (selectedFormat == audioFormats.end())
        throw std::runtime_error("Unsupported output format");
    return Convert(inputPath, outputPath, selectedFormat->second, requestedSampleRate);
}

void ConvertAudioFile(const std::string &inputPath, const std::string &outputPath, const std::string &muxer)
{
    Convert(inputPath, outputPath, {muxer.c_str()}, 0);
}
