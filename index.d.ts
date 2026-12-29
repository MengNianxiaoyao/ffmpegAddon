import type { Buffer } from 'node:buffer';

/** Output formats exposed by SnowLuma's get_record action. */
export type AudioOutFormat = 'mp3' | 'amr' | 'wma' | 'm4a' | 'spx' | 'ogg' | 'wav' | 'flac';
export type AudioFormat = AudioOutFormat | 'pcm' | 'ntsilk';
export type ThumbnailFormat = 'jpg' | 'png';

export interface FFmpegVideoInfo {
    /** Dimensions of the source video, even when the cover was scaled down. */
    width: number;
    height: number;
    /** Seconds. */
    duration: number;
    format: ThumbnailFormat;
    videoCodec: string;
    image: Buffer;
}

/** Duration in seconds, including sub-second SILK audio. */
export function getDuration(filePath: string): Promise<number>;
/** The default cover format is JPEG. */
export function getVideoInfo(filePath: string, format?: ThumbnailFormat): Promise<FFmpegVideoInfo>;
export function convertToNTSilkTct(inputPath: string, outputPath: string): Promise<void>;
export function decodeAudioToFmt<F extends AudioFormat>(
    inputPath: string,
    outputPath: string,
    format: F,
    sampleRate?: number,
): Promise<{ result: true; channels: 1; sampleRate: number; format: F }>;
/** Transcode a snapshot of the input, with a 256 MiB default output limit. */
export function decodeAudioBuffer(input: Uint8Array, format: AudioFormat, maxOutputBytes?: number): Promise<Buffer>;
/** Upload-ready audio and source duration in seconds. Existing SILK is preserved byte for byte. */
export function prepareSilk(input: string | Uint8Array, maxOutputBytes?: number): Promise<{ bytes: Buffer; duration: number }>;
/** 30 peak amplitudes (0–255) from SILK audio, or 30 values of 25 for silence. */
export function getSilkWaveform(input: Uint8Array): Promise<Buffer>;
export function decodeAudioToPCM(
    inputPath: string,
    outputPath: string,
    sampleRate?: number,
): Promise<{ result: true; sampleRate: number }>;
/** Legacy audio conversion using an FFmpeg muxer name. Prefer decodeAudioToFmt. */
export function convertFile(inputPath: string, outputPath: string, format: string): Promise<{ success: true }>;

export type FFmpegNativeAddon = typeof import('./index.js');
