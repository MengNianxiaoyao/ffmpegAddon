#pragma once

#include <cstdint>
#include <string>
#include <vector>

int TranscodeAudio(const std::string &inputPath, const std::string &outputPath,
                   const std::string &format, int requestedSampleRate);
void ConvertAudioFile(const std::string &inputPath, const std::string &outputPath, const std::string &muxer);
std::vector<uint8_t> TranscodeBuffer(std::vector<uint8_t> &input, const std::string &format, size_t maxBytes);
std::vector<uint8_t> SilkWaveform(std::vector<uint8_t> &input);
