#pragma once

#include "ffmpegCommon.h"

Value DecodeAudioToFmt(const CallbackInfo &info);
Value DecodeAudioBuffer(const CallbackInfo &info);
Value PrepareSilk(const CallbackInfo &info);
Value GetSilkWaveform(const CallbackInfo &info);
Value DecodeAudioToPCM(const CallbackInfo &info);
Value ConvertToNTSilkTct(const CallbackInfo &info);
Value ConvertFile(const CallbackInfo &info);
