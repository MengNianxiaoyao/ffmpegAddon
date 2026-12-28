const assert = require('node:assert/strict');
const { mkdtempSync, readFileSync, rmSync, writeFileSync } = require('node:fs');
const { tmpdir } = require('node:os');
const path = require('node:path');
const { test } = require('node:test');
const wave = require('./wave');

const addonPath = process.env.FFMPEG_ADDON_PATH ? path.resolve(process.env.FFMPEG_ADDON_PATH) : require.resolve('..');
const nativeModule = { exports: {} };
process.dlopen(nativeModule, addonPath);
const addon = nativeModule.exports;

// Independent reference: divide the whole decoded PCM into 30 equal windows.
function waveform(pcm) {
    const bins = Buffer.alloc(30);
    const samples = pcm.length / 2;
    for (let i = 0; i < samples; ++i) {
        const bin = Math.floor(i * bins.length / samples);
        const amplitude = Math.round(Math.abs(pcm.readInt16LE(i * 2)) * 255 / 32767);
        bins[bin] = Math.max(bins[bin], amplitude);
    }
    return bins.some(Boolean) ? bins : bins.fill(25);
}

test('SnowLuma: getVideoInfo(path) returns a JPEG and the original video dimensions', async () => {
    const video = path.join(__dirname, 'fixtures/red-blue-360x480.mp4');
    const info = await addon.getVideoInfo(video);
    assert.equal(info.format, 'jpg');
    assert.equal(info.image.readUInt16BE(0), 0xffd8);
    assert.deepEqual([info.width, info.height, info.duration], [360, 480, 1]);
    assert.throws(() => addon.getVideoInfo(video, 'bmp24'), /jpg or png/);
});

test('SnowLuma: SILK duration counts complete packets and rejects truncated records', async (t) => {
    const dir = mkdtempSync(path.join(tmpdir(), 'ffmpeg-duration-'));
    t.after(() => rmSync(dir, { recursive: true, force: true }));
    const input = path.join(dir, 'input.wav');
    const voice = path.join(dir, 'voice.ntsilk');
    for (const seconds of [0.02, 1, 2.5]) {
        writeFileSync(input, wave(24000, seconds * 24000));
        await addon.convertToNTSilkTct(input, voice);
        const encoded = readFileSync(voice);
        // Standard SILK omits the leading QQ container byte.
        for (const [name, data] of [['voice.silk', encoded.subarray(1)], ['voice.ntsilk', encoded], ['voice', encoded]]) {
            const record = path.join(dir, name);
            writeFileSync(record, data);
            assert.equal(await addon.getDuration(record), seconds, name);
            writeFileSync(record, data.subarray(0, -1));
            await assert.rejects(addon.getDuration(record), /Invalid data/, name);
        }
    }
});

test('SnowLuma: SILK headers and multi-frame packets work without a file extension', async (t) => {
    const dir = mkdtempSync(path.join(tmpdir(), 'ffmpeg-packets-'));
    t.after(() => rmSync(dir, { recursive: true, force: true }));
    const voice = path.join(dir, 'voice');
    const pcm = path.join(dir, 'decoded.pcm');
    // SILK SDK Encoder.c, 24 kHz silence, -packetlength 40 and 100 (lengths included).
    const packets = Buffer.from('1400e9b7038144fe03742cfd03029a91dc48e8fb28f7' +
        '3200e9b7038144fe03742cfd03029a91dc48e8fb28fd220dbcc15caccfff262b33c600a9149995d2b060c9e1c9606e54ac6dd37f', 'hex');
    for (const prefix of ['', '\x02', '\x03']) {
        const header = Buffer.from(`${prefix}#!SILK_V3`);
        writeFileSync(voice, header);
        assert.equal(await addon.getDuration(voice), 0);
        await addon.decodeAudioToPCM(voice, pcm);
        assert.equal(readFileSync(pcm).length, 0);
        assert.deepEqual(await addon.getSilkWaveform(header), Buffer.alloc(30, 25));
        assert.deepEqual(await addon.decodeAudioBuffer(header, 'pcm'), Buffer.alloc(0));

        writeFileSync(voice, Buffer.concat([header, packets, Buffer.from([0xff, 0xff])]));
        assert.equal(await addon.getDuration(voice), 0.14);
        await addon.decodeAudioToPCM(voice, pcm);
        assert.equal(readFileSync(pcm).length, 7 * 480 * 2);
        assert.deepEqual(await addon.getSilkWaveform(readFileSync(voice)), waveform(readFileSync(pcm)));

        writeFileSync(voice, Buffer.concat([header, packets, Buffer.from([1])]));
        await assert.rejects(addon.getDuration(voice), /Invalid data/);
        await assert.rejects(addon.decodeAudioToPCM(voice, pcm), /Invalid data/);
        await assert.rejects(addon.getSilkWaveform(readFileSync(voice)), /Invalid data/);
        await assert.rejects(addon.decodeAudioBuffer(readFileSync(voice), 'wav'), /Invalid data/);
    }

    // Cross the AVIO buffer boundary with a mix of two- and five-frame packets.
    const long = Buffer.concat([Buffer.from('#!SILK_V3'), ...Array(500).fill(packets)]);
    writeFileSync(voice, long);
    assert.equal(await addon.getDuration(voice), 70);
    await addon.decodeAudioToPCM(voice, pcm);
    assert.equal(readFileSync(pcm).length, 70 * 24000 * 2);
    assert.deepEqual(await addon.getSilkWaveform(long), waveform(readFileSync(pcm)));
    const oversized = Buffer.concat([Buffer.from([1, 4]), Buffer.alloc(1025)]);
    for (const tail of [Buffer.from([0, 0]), Buffer.from([3, 0, 1, 2, 3]), oversized, packets.subarray(0, -1)]) {
        writeFileSync(voice, Buffer.concat([long, tail]));
        await assert.rejects(addon.getDuration(voice), /Invalid data/);
    }
});

test('SnowLuma: file and Buffer conversions agree for all eight get_record formats', async (t) => {
    const dir = mkdtempSync(path.join(tmpdir(), 'ffmpeg-silk-'));
    t.after(() => rmSync(dir, { recursive: true, force: true }));
    const input = path.join(dir, 'input.wav');
    const voice = path.join(dir, 'voice');
    writeFileSync(input, wave(24000, 24000));
    assert.equal(await addon.convertToNTSilkTct(input, voice), undefined);
    assert.equal(await addon.getDuration(voice), 1);
    const silk = readFileSync(voice);
    for (const format of ['mp3', 'amr', 'wma', 'm4a', 'spx', 'ogg', 'wav', 'flac']) {
        const output = path.join(dir, `out.${format}`);
        const result = await addon.decodeAudioToFmt(voice, output, format);
        assert.equal(result.result, true);
        assert.equal(result.format, format);
        assert.equal(result.channels, 1);
        assert.ok(result.sampleRate > 0);
        const pcm = path.join(dir, 'decoded.pcm');
        const meta = await addon.decodeAudioToPCM(output, pcm, 24000);
        assert.deepEqual(meta, { result: true, sampleRate: 24000 });
        const audio = readFileSync(pcm);
        assert.ok(audio.length >= 43200 && audio.length <= 57600, `${format}: ${audio.length} bytes`);
        assert.ok(audio.some(byte => byte !== 0), `${format} decoded to silence`);

        const file = readFileSync(output);
        const bytes = await addon.decodeAudioBuffer(silk, format, file.length);
        assert.ok(Buffer.isBuffer(bytes));
        assert.equal(bytes.length, file.length, format);
        // Ogg assigns a different stream serial number to each file.
        if (format !== 'ogg' && format !== 'spx') assert.deepEqual(bytes, file, format);
        assert.deepEqual(await addon.decodeAudioBuffer(bytes, 'pcm'), await addon.decodeAudioBuffer(file, 'pcm'), format);
        await assert.rejects(addon.decodeAudioBuffer(silk, format, file.length - 1), /converted audio too large/);
    }
    const wav = path.join(dir, 'resampled.wav');
    assert.deepEqual(await addon.decodeAudioToFmt(voice, wav, 'wav', 16000), {
        result: true, channels: 1, sampleRate: 16000, format: 'wav',
    });
    assert.equal(readFileSync(wav).readUInt32LE(24), 16000);
});

test('SnowLuma: SILK peaks match decoded PCM for short, nonuniform and silent clips', async () => {
    for (const frames of [1, 7, 53]) {
        const wav = wave(24000, frames * 480);
        for (let i = 44; i < wav.length; i += 2) {
            wav.writeInt16LE(Math.round(wav.readInt16LE(i) * (i / wav.length) * 3), i);
        }
        const silk = await addon.decodeAudioBuffer(wav, 'ntsilk');
        const pcm = await addon.decodeAudioBuffer(silk, 'pcm');
        assert.equal(pcm.length, frames * 960);
        const expected = waveform(pcm);
        assert.ok(new Set(expected).size > 1);
        for (const input of [silk, silk.subarray(1), Buffer.concat([Buffer.from([3]), silk.subarray(1)])]) {
            assert.deepEqual(await addon.getSilkWaveform(input), expected);
        }
    }
    const silence = await addon.decodeAudioBuffer(wave(24000, 24000).fill(0, 44), 'ntsilk');
    assert.deepEqual(await addon.getSilkWaveform(silence), Buffer.alloc(30, 25));
});

test('Buffer workers snapshot just the supplied view before queuing concurrent requests', async () => {
    const silk = await addon.decodeAudioBuffer(wave(24000, 24000), 'ntsilk');
    const expected = await addon.decodeAudioBuffer(silk, 'wav');
    assert.equal(expected.readUInt32LE(4), expected.length - 8);
    assert.equal(expected.readUInt32LE(expected.indexOf('data') + 4), 48000);
    const peaks = await addon.getSilkWaveform(silk);
    await Promise.all(Array.from({ length: 8 }, async (_, i) => {
        const view = new Uint8Array(silk.length + 10).subarray(5, -5);
        view.set(silk);
        const result = Promise.all([addon.decodeAudioBuffer(view, 'wav'), addon.getSilkWaveform(view)]);
        if (i % 2) view.fill(0);
        else structuredClone(view, { transfer: [view.buffer] });
        assert.deepEqual(await result, [expected, peaks]);
    }));
});

if (process.platform === 'win32') {
    test('Windows results use Node-owned buffers that can be transferred before shutdown', async () => {
        const { image } = await addon.getVideoInfo(path.join(__dirname, 'fixtures/red-blue-360x480.mp4'));
        const silk = await addon.decodeAudioBuffer(wave(24000, 480), 'ntsilk');
        const peaks = await addon.getSilkWaveform(silk);
        for (const bytes of [image, silk, peaks]) {
            const expected = Uint8Array.from(bytes);
            assert.deepEqual(structuredClone(bytes, { transfer: [bytes.buffer] }), expected);
            assert.equal(bytes.byteLength, 0);
        }
    });
}

test('Buffer methods reject invalid input, formats and byte limits', async () => {
    const wav = wave(24000, 480);
    for (const input of [null, 'path', Buffer.alloc(0), new Uint16Array(4)]) {
        assert.throws(() => addon.decodeAudioBuffer(input, 'wav'), /Uint8Array/);
        assert.throws(() => addon.getSilkWaveform(input), /Uint8Array/);
    }
    for (const limit of [0, -1, NaN, Infinity, 1.5, 2 ** 53, '100']) {
        assert.throws(() => addon.decodeAudioBuffer(wav, 'wav', limit), /maxOutputBytes/);
    }
    assert.throws(() => addon.decodeAudioBuffer(wav), /targetFormat/);
    await assert.rejects(addon.decodeAudioBuffer(wav, 'invalid'), /Unsupported output format/);
    await assert.rejects(addon.decodeAudioBuffer(Buffer.from('invalid'), 'wav'), /Failed to open input/);
    await assert.rejects(addon.getSilkWaveform(wav), /Expected SILK/);
});

test('legacy convertFile still returns success for WAV audio', async (t) => {
    const dir = mkdtempSync(path.join(tmpdir(), 'ffmpeg-convert-'));
    t.after(() => rmSync(dir, { recursive: true, force: true }));
    const input = path.join(dir, 'input.wav');
    const output = path.join(dir, 'output.wav');
    writeFileSync(input, wave(24000, 24000));
    assert.deepEqual(await addon.convertFile(input, output, 'wav'), { success: true });
    assert.equal(await addon.getDuration(output), 1);
});
