import type { Buffer } from 'node:buffer';
import type { FFmpegNativeAddon, FFmpegVideoInfo } from '..';

// Exercise both the package entry and the type used by process.dlopen consumers.
import addon = require('..');
const native: FFmpegNativeAddon = addon;

async function check() {
    const duration: number = await native.getDuration('voice');
    const info: FFmpegVideoInfo = await native.getVideoInfo('input.mp4');
    const image: Buffer = (await native.getVideoInfo('input.mp4', 'png')).image;
    await native.getVideoInfo('input.mp4', 'jpg');
    const encoded: void = await native.convertToNTSilkTct('input.wav', 'voice');
    const pcm: number = (await native.decodeAudioToPCM('voice', 'out.pcm', 24000)).sampleRate;
    const wav: 'wav' = (await native.decodeAudioToFmt('voice', 'out.wav', 'wav', 24000)).format;
    const voice: Buffer = await native.decodeAudioBuffer(new Uint8Array(44), 'ntsilk');
    const prepared: Buffer = (await native.prepareSilk('input.wav')).bytes;
    const seconds: number = (await native.prepareSilk(prepared, 1024)).duration;
    const audio: Buffer = await native.decodeAudioBuffer(voice, 'wav', 1024);
    const peaks: Buffer = await native.getSilkWaveform(voice);
    // @ts-expect-error A file path is not an audio byte buffer.
    await native.getSilkWaveform('voice');
    const success: boolean = (await native.convertFile('input.wav', 'out.wav', 'wav')).success;
    // @ts-expect-error The native thumbnail encoder supports JPEG and PNG only.
    await native.getVideoInfo('input.mp4', 'bmp24');
    // @ts-expect-error Opus is encoded in an Ogg container using the 'ogg' format.
    await native.decodeAudioToFmt('voice', 'out.opus', 'opus');
}
