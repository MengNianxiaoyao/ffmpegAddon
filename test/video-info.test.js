const assert = require('node:assert/strict');
const { spawnSync } = require('node:child_process');
const { mkdtempSync, readFileSync, rmSync, writeFileSync } = require('node:fs');
const { tmpdir } = require('node:os');
const path = require('node:path');
const { test } = require('node:test');
const { brotliDecompressSync } = require('node:zlib');
const jpeg = require('jpeg-js');
const { PNG } = require('pngjs');

const addonPath = path.resolve(process.env.FFMPEG_ADDON_PATH || path.join(__dirname, '../build/Release/ffmpegAddon.node'));
const fixtureName = process.argv[4] || 'red-blue-360x480.mp4';
const fixturePath = path.join(__dirname, 'fixtures', fixtureName);
const imageFormat = process.argv[5] || 'jpg';

function checkInfo(info) {
    assert.equal(info.width, 360);
    assert.equal(info.height, 480);
    assert.equal(info.duration, 1);
    assert.equal(info.videoCodec, 'h264');
    assert.equal(info.format, imageFormat);
    assert.ok(Buffer.isBuffer(info.image));
    assert.ok(info.image.length > 0 && info.image.length < 1024 * 1024);
}

function checkPixels(image) {
    const decoded = imageFormat === 'png' ? PNG.sync.read(image) : jpeg.decode(image, { useTArray: true });
    assert.equal(decoded.width, 360);
    assert.equal(decoded.height, 480);
    for (const column of [16, 180, 344]) {
        const top = (80 * decoded.width + column) * 4;
        const bottom = (400 * decoded.width + column) * 4;
        if (fixtureName === 'black-360x480.mp4') {
            for (const offset of [top, bottom]) {
                assert.ok(decoded.data[offset] < 20 && decoded.data[offset + 1] < 20 && decoded.data[offset + 2] < 20);
            }
        } else {
            assert.ok(decoded.data[top] > 200 && decoded.data[top + 1] < 50 && decoded.data[top + 2] < 50, 'top half must remain red');
            assert.ok(decoded.data[bottom] < 50 && decoded.data[bottom + 1] < 50 && decoded.data[bottom + 2] > 200, 'bottom half must remain blue');
        }
    }
}

async function probe(concurrency) {
    const addon = require(addonPath);
    assert.throws(() => addon.getVideoInfo(fixturePath, 'invalid'), /jpg or png/);
    await assert.rejects(addon.getVideoInfo(path.join(__dirname, 'missing.mp4')), /Failed to open input/);
    let completed = 0;
    for (let batch = 0; batch < 100; batch += 1) {
        const results = await Promise.all(Array.from({ length: concurrency }, () => addon.getVideoInfo(fixturePath, imageFormat)));
        for (const result of results) checkInfo(result);
        completed += results.length;
        if (batch === 0 || batch === 99) checkPixels(results[0].image);
    }
    process.stdout.write(JSON.stringify({ completed }));
}

if (process.argv[2] === '--probe') {
    probe(Number(process.argv[3])).catch((error) => {
        console.error(error);
        process.exitCode = 1;
    });
} else {
    test('returns the first displayed keyframe before reordered H.264 pictures', async () => {
        const video = path.join(__dirname, 'fixtures', 'reordered.mp4');
        const info = await require(addonPath).getVideoInfo(video);
        assert.deepEqual([info.width, info.height, info.duration], [128, 96, 1]);
        const { data } = jpeg.decode(info.image, { useTArray: true });
        assert.ok(data[0] > 200 && data[1] < 50 && data[2] < 50, 'only the first frame is red');
    });

    test('flushes a delayed H.264 frame and scales only the cover', async () => {
        const addon = require(addonPath);
        const video = path.join(__dirname, 'fixtures', 'delayed-audio.mp4');
        const info = await addon.getVideoInfo(video);
        assert.deepEqual([info.width, info.height, info.duration], [2048, 512, 1]);
        const image = jpeg.decode(info.image, { useTArray: true });
        assert.deepEqual([image.width, image.height], [1920, 480]);
        assert.ok(image.data[0] > 200 && image.data.at(-2) > 200);
    });

    test('includes the full AAC track and its start offset in MP4 duration', async () => {
        const addon = require(addonPath);
        for (const [name, seconds] of [['long-audio.mp4', 1.5], ['offset-audio.mp4', 1.499333]]) {
            const video = path.join(__dirname, 'fixtures', name);
            assert.equal(await addon.getDuration(video), seconds, name);
            assert.equal((await addon.getVideoInfo(video)).duration, seconds, name);
        }
    });

    test('keeps high-frequency JPEG covers within 900 KiB and preserves source dimensions', async (t) => {
        const dir = mkdtempSync(path.join(tmpdir(), 'ffmpeg-cover-'));
        t.after(() => rmSync(dir, { recursive: true, force: true }));
        const video = path.join(dir, 'tiled.avi');
        writeFileSync(video, brotliDecompressSync(readFileSync(path.join(__dirname, 'fixtures', 'tiled.avi.br'))));
        const info = await require(addonPath).getVideoInfo(video);
        assert.deepEqual([info.width, info.height], [1920, 1920]);
        assert.ok(info.image.length <= 900 * 1024, `JPEG is ${info.image.length} bytes`);
        const image = jpeg.decode(info.image, { useTArray: true });
        assert.equal(image.width, image.height);
        assert.ok(image.width > 0 && image.width < info.width);
    });

    for (const fixture of ['black-360x480.mp4', 'red-blue-360x480.mp4']) {
        for (const concurrency of [1, 4]) {
          for (const format of ['jpg', 'png']) {
            test(`extracts ${format} thumbnails from ${fixture} with concurrency ${concurrency}`, () => {
                const result = spawnSync(process.execPath, [__filename, '--probe', String(concurrency), fixture, format], {
                    encoding: 'utf8',
                    timeout: 60000,
                    windowsHide: true,
                    env: { ...process.env, FFMPEG_ADDON_PATH: addonPath },
                });
                assert.ifError(result.error);
                assert.equal(result.signal, null, result.stderr);
                assert.equal(result.status, 0, `native probe exited with ${result.status}: ${result.stderr}`);
                assert.deepEqual(JSON.parse(result.stdout), { completed: 100 * concurrency });
            });
          }
        }
    }
}
