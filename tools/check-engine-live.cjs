'use strict';

// Release integration test. Isolated NULL output, no audio hardware or user files.
const assert = require('node:assert/strict');
const { setTimeout: sleep } = require('node:timers/promises');
const addon = require('../native/engine/build/Release/openmix_engine.node');

const rate = 48000;
const period = Number(process.argv[2] || 128);
const seconds = Number(process.argv[3] || 5);
assert.ok([64, 128, 256].includes(period));
assert.ok(Number.isInteger(seconds) && seconds >= 2 && seconds <= 43200);
assert.equal(addon.protocol(), 2);

let state;
let seq = 0;
let measuring = false;
let peakLoad = 0;
let snapshots = 0;
let activeSnapshots = 0;
const applied = [];
const errors = [];
const replies = new Map();
const engine = addon.create({
  nullDevice: true, nullRealtime: true, nullSampleRate: rate,
  nullBlockFrames: period, nullChannels: 4, stateHz: 60
}, (text) => {
  const ev = JSON.parse(text);
  if (ev.ev === 'state') {
    state = ev;
    if (measuring) {
      snapshots++;
      peakLoad = Math.max(peakLoad, ev.device.maxLoad || 0, ev.device.load || 0);
      if (ev.decks.length === 4 && ev.decks.every(d => d.playing)) activeSnapshots++;
    }
  } else if (ev.ev === 'applied') applied.push(ev);
  else if (ev.ev === 'reply') replies.set(ev.id, ev);
  else if (ev.ev === 'error' || ev.ev === 'pcm.error' ||
           (ev.ev === 'diag' && ['events-dropped', 'overflow', 'queue-full', 'rt-alloc', 'rt-free', 'stall'].includes(ev.kind))) {
    if (errors.length < 20) errors.push(ev);
  }
});

function send(commands) {
  const batch = commands.map(c => ({ ...c, seq: ++seq, at: engine.now() }));
  assert.equal(engine.command(JSON.stringify(batch)), null, 'C++ rejected the command batch');
  return batch;
}

function loadPcm(loadId, kind, chunkFrames) {
  const frames = 3 * chunkFrames;
  const data = new Float32Array(2 * chunkFrames);
  // Deterministic numerical fixture for the silent DSP pipeline.
  for (let i = 0; i < data.length; i++) data[i] = ((i % 997) - 498) / 8192;
  assert.equal(engine.pcmBegin({ loadId, kind, format: 'f32', sourceChannels: 2,
    sampleRate: rate, frames, headroom: 1, peak: 0.0625 }), 0);
  for (let offset = 0; offset < frames; offset += chunkFrames) {
    assert.equal(engine.pcmWrite(loadId, offset, chunkFrames, 2, data), 0);
  }
  assert.equal(engine.pcmEnd(loadId), 0);
  return frames;
}

async function waitFor(predicate, message) {
  const deadline = performance.now() + 5000;
  while (!predicate() && performance.now() < deadline) await sleep(10);
  assert.ok(predicate(), message);
}

async function main() {
  try {
    engine.start();
    send([{ cmd: 'hello', id: 1, protocol: 2, client: 'openmix-live-check', reset: true }]);
    await waitFor(() => replies.has(1) && state, 'Missing handshake or state');
    const hello = replies.get(1);
    assert.ok(hello.ok);
    assert.ok(Number.isInteger(hello.chunkFrames) && hello.chunkFrames > 0);
    const commands = [];
    for (let deck = 0; deck < 4; deck++) {
      const id = 10 + deck * 4;
      const frames = loadPcm(id, 'track', hello.chunkFrames);
      for (let k = 1; k <= 3; k++) loadPcm(id + k, 'stem', hello.chunkFrames);
      commands.push(
        { cmd: 'deck.load', id: 100 + deck, deck, loadId: id, grid: { bpm: 120, beatOffset: 0 } },
        { cmd: 'deck.stems', id: 200 + deck, deck, vocals: id + 1, drums: id + 2, bass: id + 3 },
        { cmd: 'deck.stemsOn', deck, on: true },
        { cmd: 'deck.stemGain', deck, stem: 'vocals', v: 0, tau: 0.01 },
        { cmd: 'deck.keylock', deck, on: true },
        { cmd: 'deck.tempo', deck, r: 1.03 + deck * 0.01 },
        { cmd: 'deck.loop', deck, start: 0, end: frames / rate * 0.8 },
        { cmd: 'fx.set', unit: `fx${deck}`, type: 'echo', enabled: true, level: 0.3, beats: 0.5 },
        { cmd: 'deck.play', deck }
      );
    }
    commands.push({ cmd: 'fx.sends' });
    send(commands);
    await waitFor(() => state && state.decks.length === 4 && state.decks.every(d => d.playing), 'Four decks did not start');
    for (let i = 0; i < 4; i++) {
      assert.equal(replies.get(100 + i)?.ok, true, `Track ${i + 1} refused`);
      assert.equal(replies.get(200 + i)?.ok, true, `Stems ${i + 1} refused`);
    }
    await sleep(500);
    const first = state;
    const start = performance.now();
    measuring = true;
    const when = engine.now() + 0.25;
    const batch = send([0.1, 0.2, 0.3, 0.4, 0.5].map(x => ({ cmd: 'xf.set', x, when })));
    await sleep(seconds * 1000);
    measuring = false;
    const end = state;
    const elapsed = (performance.now() - start) / 1000;
    const blocks = end.block - first.block;
    const scheduled = applied.filter(e => batch.some(c => c.seq === e.seq));
    const xruns = end.device.xruns - first.device.xruns;
    console.log(JSON.stringify({
      version: addon.version(), protocol: addon.protocol(), output: 'NULL',
      requestedPeriod: period, elapsedSeconds: +elapsed.toFixed(3), blocks,
      snapshots, activeSnapshots, peakLoadPercent: +(peakLoad * 100).toFixed(2),
      xruns, scheduledOrder: scheduled.map(e => e.seq), expectedOrder: batch.map(c => c.seq),
      scheduledTimes: scheduled.map(e => e.t), device: end.device,
      health: end.health, pcmMiB: +(end.pcmBytes / 1048576).toFixed(2), errors
    }, null, 2));
    assert.equal(end.device.rate, rate);
    assert.equal(end.device.period, period);
    assert.ok(blocks > elapsed * rate / period * 0.8, 'Insufficient audio progress');
    assert.ok(snapshots > 0);
    assert.equal(activeSnapshots, snapshots, 'A deck stopped during the test');
    assert.deepEqual(scheduled.map(e => e.seq), batch.map(c => c.seq), 'Simultaneous command order');
    assert.ok(scheduled.every(e => !e.late && Number.isFinite(e.t) && e.t === scheduled[0].t), 'Commands split or reported late');
    assert.deepEqual(errors, []);
    assert.equal(xruns, 0, 'Audio overruns during measurement');
    console.log('PASS - Four decks, stems, keylock, FX and scheduled commands');
  } finally {
    // Release only the isolated test instance created above.
    engine.destroy();
  }
}

main().catch(error => { console.error(error); process.exitCode = 1; });
