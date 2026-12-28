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

        writeFileSync(voice, Buffer.concat([header, packets, Buffer.from([0xff, 0xff])]));
        assert.equal(await addon.getDuration(voice), 0.14);
        await addon.decodeAudioToPCM(voice, pcm);
        assert.equal(readFileSync(pcm).length, 7 * 480 * 2);

        writeFileSync(voice, Buffer.concat([header, packets, Buffer.from([1])]));
        await assert.rejects(addon.getDuration(voice), /Invalid data/);
        await assert.rejects(addon.decodeAudioToPCM(voice, pcm), /Invalid data/);
    }

    // Cross the AVIO buffer boundary with a mix of two- and five-frame packets.
    const long = Buffer.concat([Buffer.from('#!SILK_V3'), ...Array(500).fill(packets)]);
    writeFileSync(voice, long);
    assert.equal(await addon.getDuration(voice), 70);
    await addon.decodeAudioToPCM(voice, pcm);
    assert.equal(readFileSync(pcm).length, 70 * 24000 * 2);
    const oversized = Buffer.concat([Buffer.from([1, 4]), Buffer.alloc(1025)]);
    for (const tail of [Buffer.from([0, 0]), Buffer.from([3, 0, 1, 2, 3]), oversized, packets.subarray(0, -1)]) {
        writeFileSync(voice, Buffer.concat([long, tail]));
        await assert.rejects(addon.getDuration(voice), /Invalid data/);
    }
});

test('SnowLuma: extensionless NT SILK decodes to all eight get_record formats', async (t) => {
    const dir = mkdtempSync(path.join(tmpdir(), 'ffmpeg-silk-'));
    t.after(() => rmSync(dir, { recursive: true, force: true }));
    const input = path.join(dir, 'input.wav');
    const voice = path.join(dir, 'voice');
    writeFileSync(input, wave(24000, 24000));
    assert.equal(await addon.convertToNTSilkTct(input, voice), undefined);
    assert.equal(await addon.getDuration(voice), 1);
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
    }
    const wav = path.join(dir, 'resampled.wav');
    assert.deepEqual(await addon.decodeAudioToFmt(voice, wav, 'wav', 16000), {
        result: true, channels: 1, sampleRate: 16000, format: 'wav',
    });
    assert.equal(readFileSync(wav).readUInt32LE(24), 16000);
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
