// End-to-end regression test of the compiled C++ WAV decoder and Node-API binding.
// Uses a deterministic numerical fixture inside the engine build directory.
// Run with node --test test/native-engine/wav-envelope-native.test.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { existsSync, writeFileSync, mkdtempSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { join } from 'node:path';

const require = createRequire(import.meta.url);
const build = fileURLToPath(new URL('../../native/engine/build/', import.meta.url));
const modulePath = join(build, 'Release', 'openmix_engine.node');
const skip = existsSync(modulePath) ? false : 'Release native engine has not been built';

const sampleRate = 44100;
const frames = 4411;
const channels = 2;

// Signed PCM values at exact rounding boundaries, across a 4096-frame
// decoder block and in the last partial bin. No audio device is opened.
const impulses = [
  [220, 8192, 0],
  [221, 0, -8192],
  [4095, 16384, 0],
  [4096, 0, -16384],
  [4410, 24576, -24576]
];

function fixture() {
  const dataBytes = frames * channels * 2;
  const wav = Buffer.alloc(44 + dataBytes);
  wav.write('RIFF', 0);
  wav.writeUInt32LE(36 + dataBytes, 4);
  wav.write('WAVE', 8);
  wav.write('fmt ', 12);
  wav.writeUInt32LE(16, 16);
  wav.writeUInt16LE(1, 20);
  wav.writeUInt16LE(channels, 22);
  wav.writeUInt32LE(sampleRate, 24);
  wav.writeUInt32LE(sampleRate * channels * 2, 28);
  wav.writeUInt16LE(channels * 2, 32);
  wav.writeUInt16LE(16, 34);
  wav.write('data', 36);
  wav.writeUInt32LE(dataBytes, 40);
  for (const [i, left, right] of impulses) {
    wav.writeInt16LE(left, 44 + i * 4);
    wav.writeInt16LE(right, 46 + i * 4);
  }
  const dir = mkdtempSync(join(build, 'wav-regression-'));
  const path = join(dir, 'Contrôle stéréo.wav');
  writeFileSync(path, wav, { flag: 'wx' });
  return path;
}

function checkBins(actual, Type, length, values, label) {
  assert.ok(actual instanceof Type, `${label} returned the wrong typed array`);
  assert.equal(actual.length, length, `${label} length`);
  const expected = new Type(length);
  for (const [index, value] of values) expected[index] = value;
  for (let i = 0; i < length; i++) {
    assert.equal(actual[i], expected[i], `${label}[${i}]`);
  }
}

test('compiled C++ WAV decoder: real file, stereo extrema, Unicode, rounding, block boundary and EOF', { skip }, t => {
  const native = require(modulePath);
  assert.equal(typeof native.wavEnvelope, 'function');
  const path = fixture();
  const r = native.wavEnvelope(path, sampleRate, frames, channels);
  assert.equal(r.ok, true, r.error);
  assert.equal(r.sampleRate, sampleRate);
  assert.equal(r.frames, frames);
  assert.equal(r.channels, channels);
  assert.equal(r.duration, frames / sampleRate);
  assert.equal(r.perSecond, 400);
  assert.equal(r.finePps, 4000);
  assert.equal(r.bytes, 41 * 8 + 401 * 2);
  checkBins(r.top, Float32Array, 41, [[1, 0.25], [37, 0.5], [40, 0.75]], 'top');
  checkBins(r.bottom, Float32Array, 41, [[2, -0.25], [37, -0.5], [40, -0.75]], 'bottom');
  checkBins(r.fineTop, Int8Array, 401, [[19, 32], [371, 64], [400, 95]], 'fineTop');
  checkBins(r.fineBottom, Int8Array, 401, [[20, -32], [371, -63], [400, -95]], 'fineBottom');
  assert.ok(Number.isFinite(r.decodeMs) && r.decodeMs >= 0);
  assert.ok(Number.isFinite(r.copyMs) && r.copyMs >= 0);
  t.diagnostic(`Engine ${native.version()} | decode ${r.decodeMs.toFixed(3)} ms | copy ${r.copyMs.toFixed(3)} ms | ${r.bytes} bytes`);

  // A second call must own independent arrays and leave the first intact.
  const second = native.wavEnvelope(path, sampleRate, frames, channels);
  assert.equal(second.ok, true, second.error);
  assert.deepEqual(second.top, r.top);
  assert.deepEqual(second.fineBottom, r.fineBottom);
  second.top[1] = 0;
  assert.equal(r.top[1], 0.25);

  for (const [rate, count, ch] of [
    [48000, frames, 2], [sampleRate, frames, 1],
    [sampleRate, frames - 1, 2], [sampleRate, frames + 1, 2],
    [sampleRate, 0, 2], [sampleRate, frames, 3],
    [NaN, frames, 2], [sampleRate, Infinity, 2],
    [sampleRate, frames + 0.5, 2]
  ]) {
    const bad = native.wavEnvelope(path, rate, count, ch);
    assert.equal(bad.ok, false, `accepted invalid reference ${rate}/${count}/${ch}`);
    assert.equal(typeof bad.error, 'string');
    assert.equal(bad.top, undefined, 'partial waveform escaped a failed decode');
  }
  assert.equal(native.wavEnvelope(path, 4000, 4294967295, 2).error, 'waveform memory limit');
  assert.equal(native.wavEnvelope(path + '\0.wav', sampleRate, frames, 2).error, 'invalid path');
  assert.equal(native.wavEnvelope('', sampleRate, frames, 2).error, 'invalid path');
});
