// Deterministic 16-bit PCM shared by the native tests and benchmark.
module.exports = function wave(sampleRate, sampleCount, channels = 1) {
    const result = Buffer.alloc(44 + sampleCount * channels * 2);
    result.write('RIFF', 0);
    result.writeUInt32LE(result.length - 8, 4);
    result.write('WAVEfmt ', 8);
    result.writeUInt32LE(16, 16);
    result.writeUInt16LE(1, 20);
    result.writeUInt16LE(channels, 22);
    result.writeUInt32LE(sampleRate, 24);
    result.writeUInt32LE(sampleRate * channels * 2, 28);
    result.writeUInt16LE(channels * 2, 32);
    result.writeUInt16LE(16, 34);
    result.write('data', 36);
    result.writeUInt32LE(result.length - 44, 40);
    for (let sample = 0; sample < sampleCount; sample += 1) {
        for (let channel = 0; channel < channels; channel += 1) {
            result.writeInt16LE(Math.round(Math.sin(sample * Math.PI * 880 / sampleRate) * 10000), 44 + (sample * channels + channel) * 2);
        }
    }
    return result;
};
