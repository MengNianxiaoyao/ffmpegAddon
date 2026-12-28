const assert = require('node:assert/strict');
const { mkdtempSync, readFileSync, rmSync, writeFileSync } = require('node:fs');
const { tmpdir } = require('node:os');
const path = require('node:path');
const { test } = require('node:test');
const wave = require('./wave');

const addon = process.env.FFMPEG_ADDON_PATH ? require(path.resolve(process.env.FFMPEG_ADDON_PATH)) : require('..');

test('SnowLuma: getVideoInfo(path) returns a JPEG and the original video dimensions', async () => {
    const video = path.join(__dirname, 'fixtures/red-blue-360x480.mp4');
    const info = await addon.getVideoInfo(video);
    assert.equal(info.format, 'jpg');
    assert.equal(info.image.readUInt16BE(0), 0xffd8);
    assert.deepEqual([info.width, info.height, info.duration], [360, 480, 1]);
    assert.throws(() => addon.getVideoInfo(video, 'bmp24'), /jpg or png/);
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
