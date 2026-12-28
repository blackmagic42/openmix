// Renderer integration for the isolated C++ WAV analyzer.
// No audio device, Electron process or files are required.
import test from 'node:test';
import assert from 'node:assert/strict';
import { setImmediate as tick } from 'node:timers/promises';

const path = String.raw`C:\OpenMix-Test\fixture.wav`;
const sampleRate = 44100;
const frames = 229;
const channels = 2;

function audioNode() {
  return { frequency: {}, Q: {}, connect(dst) { return dst; }, start() {} };
}

async function setup(t) {
  const events = [];
  const win = {};
  let reads = 0;
  const left = new Float32Array(frames);
  const right = new Float32Array(frames);
  left[109] = -0.5;
  right[109] = 0.5;
  left[110] = 0.75;
  right[220] = -0.75;
  left[228] = 1.25;
  right[228] = -1.5;
  const buffer = {
    sampleRate, length: frames, numberOfChannels: channels,
    duration: frames / sampleRate,
    getChannelData(i) { reads++; return i === 0 ? left : right; }
  };

  class OfflineAudioContext {
    constructor(count, length, rate) {
      assert.equal(count, 3);
      assert.equal(rate, 16000);
      this.destination = audioNode();
      this.data = Array.from({ length: count }, () => new Float32Array(length));
      this.data[0][0] = -0.25;
      this.data[1][40] = 0.5;
      this.data[2][80] = -0.75;
    }
    createBufferSource() { return audioNode(); }
    createBiquadFilter() { return audioNode(); }
    createChannelMerger() { return audioNode(); }
    async startRendering() {
      events.push('render');
      await tick();
      return { getChannelData: i => this.data[i] };
    }
  }

  for (const [key, value] of Object.entries({ window: win, OfflineAudioContext })) {
    const old = Object.getOwnPropertyDescriptor(globalThis, key);
    Object.defineProperty(globalThis, key, { configurable: true, writable: true, value });
    t.after(() => {
      if (old) Object.defineProperty(globalThis, key, old);
      else Reflect.deleteProperty(globalThis, key);
    });
  }
  const { computeBandPeaks } = await import('../../src/js/waveform.js');
  const run = async (respond, opts = { path }, pps = 400) => {
    events.length = 0;
    reads = 0;
    win.omEngine = respond ? {
      wavEnvelope(req) { events.push(req); return respond(req); }
    } : undefined;
    const result = await computeBandPeaks(buffer, pps, opts);
    return { result, reads, events: events.slice() };
  };
  return { run };
}

function nativeReply() {
  return {
    ok: true, sampleRate, frames, channels, perSecond: 400, finePps: 4000,
    top: Float32Array.of(0.125, 0.375, 0.625),
    bottom: Float32Array.of(-0.25, -0.5, -0.75),
    fineTop: Int8Array.from({ length: 21 }, (_, i) => 100 - i),
    fineBottom: Int8Array.from({ length: 21 }, (_, i) => i - 95)
  };
}

function checkLocal(result) {
  assert.deepEqual(result.top, Float32Array.of(0.5, 0.75, 1.25));
  assert.deepEqual(result.bottom, Float32Array.of(-0.5, -0.75, -1.5));
  assert.equal(result.fineTop.length, 21);
  assert.equal(result.fineBottom.length, 21);
  assert.equal(result.fineTop[9], 64);
  assert.equal(result.fineBottom[9], -63);
  assert.equal(result.fineTop[10], 95);
  assert.equal(result.fineBottom[19], -95);
  assert.equal(result.fineTop[20], 127);
  assert.equal(result.fineBottom[20], -127);
}

function checkBands(result) {
  assert.deepEqual(result.low, Float32Array.of(0.25, 0, 0));
  assert.deepEqual(result.mid, Float32Array.of(0, 0.5, 0));
  assert.deepEqual(result.high, Float32Array.of(0, 0, 0.75));
  assert.equal(result.duration, frames / sampleRate);
  assert.equal(result.perSecond, 400);
}

test('WAV: native extrema arrive during rendering without rescanning the original PCM', async t => {
  const { run } = await setup(t);
  const reply = nativeReply();
  const { result, reads, events } = await run(async () => reply);
  assert.deepEqual(events, [{ path, sampleRate, frames, channels }, 'render']);
  assert.equal(reads, 0, 'native result must avoid the two PCM scans');
  for (const key of ['top', 'bottom', 'fineTop', 'fineBottom']) {
    assert.strictEqual(result[key], reply[key], `unnecessary copy of ${key}`);
  }
  assert.equal(result.finePps, 4000);
  checkBands(result);
});

test('WAV: invalid replies and IPC failures preserve signed stereo extrema and timing', async t => {
  const { run } = await setup(t);
  const reference = await run();
  checkLocal(reference.result);
  checkBands(reference.result);
  for (const respond of [
    async () => { throw new Error('unavailable'); },
    async () => ({ ok: false, error: 'busy' }),
    async () => ({ ...nativeReply(), frames: frames + 1 }),
    async () => ({ ...nativeReply(), sampleRate: 48000 }),
    async () => ({ ...nativeReply(), channels: 1 }),
    async () => ({ ...nativeReply(), finePps: 2000 }),
    async () => ({ ...nativeReply(), fineTop: new Int8Array(20) }),
    async () => ({ ...nativeReply(), fineBottom: new Uint8Array(21) }),
    async () => ({ ...nativeReply(), top: Float32Array.of(0, NaN, 0) }),
    async () => ({ ...nativeReply(), bottom: Float32Array.of(0, 0.5, 0) })
  ]) {
    const actual = await run(respond);
    assert.equal(actual.events.length, 2);
    assert.ok(actual.reads > 0);
    assert.deepEqual(actual.result, reference.result);
  }
});

test('WAV: a late helper cannot block loading or overwrite another track', { timeout: 2000 }, async t => {
  const { run } = await setup(t);
  let resolveLate;
  const pending = new Promise(resolve => { resolveLate = resolve; });
  const first = await run(() => pending);
  checkLocal(first.result);
  const next = nativeReply();
  const second = await run(async () => next);
  assert.strictEqual(second.result.top, next.top);
  const late = nativeReply();
  late.top[0] = 0.9375;
  resolveLate(late);
  await tick();
  checkLocal(first.result);
  assert.equal(second.result.top[0], 0.125);
});

test('WAV: compressed files, thumbnails and unsupported paths skip the native WAV helper', async t => {
  const { run } = await setup(t);
  for (const [opts, pps] of [
    [{ path: 'example.wav' }, 400],
    [{ path: String.raw`C:\OpenMix-Test\fixture.mp3` }, 400],
    [{ path: String.raw`\\server\share\fixture.wav` }, 400],
    [{ path, fine: false }, 400],
    [{ path }, 317],
    [{}, 400]
  ]) {
    const { result, events, reads } = await run(async () => nativeReply(), opts, pps);
    assert.deepEqual(events, ['render']);
    assert.ok(reads > 0);
    assert.equal(result.perSecond, pps);
    if (opts.fine === false) {
      assert.equal(result.finePps, 0);
      assert.equal(result.fineTop.length, 0);
      assert.equal(result.fineBottom.length, 0);
    }
  }
});
