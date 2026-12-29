// FFmpeg N-API addon (modular structure)
#include "ffmpegCommon.h"
#include "getDuration.h"
#include "decodeAudio.h"
#include "videoInfo.h"

Object Init(Env env, Object exports)
{
    exports.Set("getDuration", Function::New(env, GetDuration));
    exports.Set("getVideoInfo", Function::New(env, GetVideoInfo));
    exports.Set("convertToNTSilkTct", Function::New(env, ConvertToNTSilkTct));
    exports.Set("decodeAudioToFmt", Function::New(env, DecodeAudioToFmt));
    exports.Set("decodeAudioBuffer", Function::New(env, DecodeAudioBuffer));
    exports.Set("prepareSilk", Function::New(env, PrepareSilk));
    exports.Set("getSilkWaveform", Function::New(env, GetSilkWaveform));
    exports.Set("decodeAudioToPCM", Function::New(env, DecodeAudioToPCM));
    exports.Set("convertFile", Function::New(env, ConvertFile));
    return exports;
}

NODE_API_MODULE(ffmpegAddon, Init)
