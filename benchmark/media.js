const assert = require('node:assert/strict');
const { createHash } = require('node:crypto');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const wave = require('../test/wave');

const binary = process.env.FFMPEG_ADDON_PATH ? path.resolve(process.env.FFMPEG_ADDON_PATH) : require.resolve('..');
const addon = require(binary);
const samples = 50;

async function measure(operation) {
    const times = [];
    for (let i = -5; i < samples; i++) {
        const start = performance.now();
        await operation();
        if (i >= 0) times.push(performance.now() - start);
    }
    times.sort((a, b) => a - b);
    const percentile = p => Number(times[Math.ceil(p * samples) - 1].toFixed(3));
    return { p50: percentile(0.5), p95: percentile(0.95) };
}

async function run() {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'ffmpeg-bench-'));
    try {
        const input = path.join(dir, 'input.wav');
        const voice = path.join(dir, 'voice');
        const output = path.join(dir, 'out.wav');
        const video = path.join(__dirname, '../test/fixtures/red-blue-360x480.mp4');
        fs.writeFileSync(input, wave(24000, 24000));
        const encode = () => addon.convertToNTSilkTct(input, voice);
        const decode = () => addon.decodeAudioToFmt(voice, output, 'wav');
        const duration = () => addon.getDuration(voice);
        const cover = () => addon.getVideoInfo(video);
        await encode();
        assert.equal(await duration(), 1);
        assert.equal((await decode()).format, 'wav');
        assert.equal(await addon.getDuration(output), 1);
        assert.equal((await cover()).format, 'jpg');

        const milliseconds = {};
        for (const [name, operation] of Object.entries({ encode, duration, decode, cover })) {
            milliseconds[name] = await measure(operation);
        }
        const encoded = fs.readFileSync(voice);
        if (addon.prepareSilk) {
            const wav = fs.readFileSync(input);
            const preparePath = () => addon.prepareSilk(input);
            const prepareBytes = () => addon.prepareSilk(wav);
            const passSilk = () => addon.prepareSilk(encoded);
            for (const [name, operation] of Object.entries({ preparePath, prepareBytes, passSilk })) {
                assert.deepEqual(await operation(), { bytes: encoded, duration: 1 });
                milliseconds[name] = await measure(operation);
            }
        }
        if (addon.decodeAudioBuffer && addon.getSilkWaveform) {
            const decodeBuffer = () => addon.decodeAudioBuffer(encoded, 'wav');
            const waveform = () => addon.getSilkWaveform(encoded);
            assert.deepEqual(await decodeBuffer(), fs.readFileSync(output));
            assert.equal((await waveform()).length, 30);
            milliseconds.decodeBuffer = await measure(decodeBuffer);
            milliseconds.waveform = await measure(waveform);
        }
        // Repeat the encoded second without repeating the NT SILK header.
        fs.writeFileSync(voice, Buffer.concat([encoded, ...Array(29).fill(encoded.subarray(10))]));
        assert.equal(await duration(), 30);
        milliseconds.duration30s = await measure(duration);
        const peakRssKiB = process.resourceUsage().maxRSS;
        const bytes = fs.readFileSync(binary);
        console.log(JSON.stringify({
            binary, size: bytes.length, sha256: createHash('sha256').update(bytes).digest('hex'),
            node: process.version, platform: process.platform, arch: process.arch, cpu: os.cpus()[0].model,
            samples, milliseconds, peakRssKiB,
        }, null, 2));
    } finally {
        fs.rmSync(dir, { recursive: true, force: true });
    }
}

run().catch(error => {
    console.error(error);
    process.exitCode = 1;
});
