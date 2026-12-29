#pragma once

#include "mediaBuffer.h"
#include <string>

int TranscodeAudio(const std::string &inputPath, const std::string &outputPath,
                   const std::string &format, int requestedSampleRate);
void ConvertAudioFile(const std::string &inputPath, const std::string &outputPath, const std::string &muxer);
MediaBuffer &TranscodeBuffer(const std::string &path, MediaBuffer &bytes, const std::string &format,
                             MediaBuffer &result, double *sourceDuration);
constexpr int SilkWaveformBins = 30;
void SilkWaveform(MediaBuffer &input, uint8_t *result);
