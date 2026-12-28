// Tests of the fallback to the Web engine (owner: jsproxy, native/engine/SPEC.md §17.6):
// kill awaited first, transport frozen, outputs set before any sound, WSOLA
// nodes awaited before key / keylock, playback resumed for every deck at the
// same instant, VST suspects skipped, the same facade identities (the context
// shim held by Library included), onFallback(reason).
import test from 'node:test';
import assert from 'node:assert/strict';
import { NativeEngine } from '../../src/js/native-engine.js';
import { SUSPECTS_KEY } from '../../src/js/native-engine/vst-host.js';
import { makeEngine, makeOmEngine, makeWindow, FakeClock, FakeAudioBuffer, drive } from './helpers.mjs';

const buf = (sec) => new FakeAudioBuffer({ length: Math.round(sec * 48000), sampleRate: 48000 });

function fakeVstHostClass(log) {
  return class FakeWebVstHost {
    constructor(engine) { this.engine = engine; this.slots = [null, null, null, null]; this.plugins = []; this.available = false; }
    async init() { this.available = true; log.push('vst.init'); return true; }
    async load(i, plugin) { log.push(`vst.load ${i} ${plugin.path}`); this.slots[i] = { plugin, mix: 1 }; return { ok: true, name: plugin.name }; }
    setMix(i, m) { log.push(`vst.mix ${i} ${m}`); }
  };
}

/** A native session: 2 decks loaded, deck 0 playing with keylock, outputs chosen, a VST on deck 1. */
async function session(opts = {}) {
  const clock = new FakeClock();
  const win = makeWindow();
  const om = makeOmEngine(clock, win);
  const order = [];
  const kill = om.kill;
  om.kill = () => new Promise((resolve) => {
    order.push('kill requested');
    clock.setTimeout(() => { order.push('host exited'); resolve(kill()); }, 300);
  });
  const vstLog = [];
  const t = await makeEngine(NativeEngine, {
    clock, win, om, wsolaAfterMs: 400,
    storage: {
      audioOutput: 'h1',
      vstSlot1: JSON.stringify({ plugin: { path: 'C:/VST3/Crashy.vst3', uid: 'c', name: 'Crashy' }, mix: 1, state: null }),
      vstSlot2: JSON.stringify({ plugin: { path: 'C:/VST3/Good.vst3', uid: 'g', name: 'Good' }, mix: 0.5, state: 'AAA' })
    },
    devices: [{ kind: 'audiooutput', deviceId: 'h1', label: 'Speakers' }, { kind: 'audiooutput', deviceId: 'p1', label: 'DDJ-FLX6' }],
    VstHost: fakeVstHostClass(vstLog),
    ...opts
  });
  const { engine, host } = t;
  // the web engine log shares the order log
  const webLog = t.webLog;
  const [d0, d1] = engine.decks;
  d0.loadTrack({ buffer: buf(120), bpm: 124, beatOffset: 0.1, track: { name: 'A', path: 'C:/m/a.mp3' }, hotCues: [5, null, 9] });
  d1.loadTrack({ buffer: buf(200), bpm: 126, beatOffset: 0, track: { name: 'B', path: 'C:/m/b.mp3' } });
  d0.setKeylock(true);
  d0.setKey(2);
  d0.setTempo(1.04);
  d1.setVolume(0.4);
  d1.setEq('low', -1);
  engine.setCrossfader(0.25);
  engine.setMasterVolume(0.7);
  engine.fx[0].setType('reverb');
  engine.fx[0].setEnabled(true);
  engine.fxAssign[0][1] = true;
  engine.updateFxSends();
  await drive(clock, engine.setPhonesDevice('p1'));
  await clock.advance(5);
  host.state();
  await clock.advance(1);
  d0.seek(30);
  d0.play();
  await clock.advance(1);
  host.seek(0, 30);
  host.play(0);
  host.state();
  await clock.advance(1);
  // a VST on deck 1, loaded natively
  const vh = engine.createVstHost();
  await drive(clock, vh.init());
  await drive(clock, vh.load(1, { path: 'C:/VST3/Crashy.vst3', uid: 'c', name: 'Crashy' }));
  await clock.advance(500);
  host.state();
  await clock.advance(1);
  return { ...t, order, webLog, vstLog, vh, d0, d1 };
}

test('C++ host exit freezes transport immediately, preserves the mix and settles pending requests without Web Audio', async () => {
  const s = await session();
  const { engine, clock, host, order, webLog, d0, d1 } = s;
  const ctxShim = engine.ctx;
  const fx0 = engine.fx[0];
  const originalBuffer = d0.buffer;
  const link = engine._link;
  host.silent = true;
  const pending = link.request({ cmd: 'rec.status' });
  await clock.advance(1);
  const posAtDeath = d0.currentTime();
  const timeAtDeath = engine.engineNow();
  assert.ok(posAtDeath > 30, `playing: ${posAtDeath}`);
  assert.ok(link.pending.size > 0);
  s.om.exitCb({ code: 3221225477 });
  assert.equal(engine.status, 'failed');
  await clock.advance(100);
  assert.equal(link.closed, true);
  assert.equal(link.pending.size, 0);
  const reply = await pending;
  assert.equal(reply.ok, false);
  assert.match(reply.error, /engine host exited/);
  assert.equal(engine.isNative, false);
  assert.equal(engine.masterPeak(), 0);
  assert.equal(engine.phonesOk, false);
  assert.equal(engine.recording, false);
  assert.equal(engine.recDest, null);
  assert.equal((await engine.startRecording()).ok, false);
  await clock.advance(10000);
  assert.equal(engine.status, 'failed');
  assert.equal(engine.engineNow(), timeAtDeath);
  assert.ok(Math.abs(d0.currentTime() - posAtDeath) < 0.000001, 'no position drift during failure');
  assert.deepEqual(order, [], 'an exited host needs no kill request');
  assert.deepEqual(webLog, [], 'no Web Audio initialization or playback');
  assert.equal(engine._web, null);
  assert.equal(engine.decks[0], d0);
  assert.equal(engine.decks[1], d1);
  assert.equal(engine.ctx, ctxShim);
  assert.equal(engine.fx[0], fx0);
  assert.equal(d0.buffer, originalBuffer);
  assert.deepEqual(d0.hotCues.slice(0, 3), [5, null, 9]);
  assert.equal(d0.keylock, true);
  assert.equal(d0.keyShift, 2);
  assert.equal(d1.volume, 0.4);
  assert.equal(d1.eq.low, -1);
  assert.equal(d1.playing, false);
  assert.equal(fx0.type, 'reverb');
  assert.equal(fx0.enabled, true);
  assert.equal(engine.fxAssign[0][1], true);
  assert.equal(engine.crossfader, 0.25);
  assert.equal(engine.masterVolume, 0.7);
  assert.equal(s.fallbacks.length, 1);
  assert.match(s.fallbacks[0], /engine host exited/);
  assert.equal(engine.nativeInfo().reason, s.fallbacks[0]);
  assert.equal(s.events.filter((e) => e.type === 'engine-failed').length, 1);
});

test('VST: C++ host failure preserves suspects and the next native session restores only safe plugins', async () => {
  const s = await session();
  const { engine, clock, vstLog, vh, storage } = s;
  s.om.exitCb({ code: 1 });
  await clock.advance(100);
  assert.equal(engine.status, 'failed');
  assert.equal(engine._web, null);
  assert.deepEqual(s.webLog, []);
  assert.deepEqual(vstLog, [], 'no Web VST host started');
  assert.equal(vh.available, false);
  assert.equal(vh.masterAvailable, false);
  const suspects = JSON.parse(storage.getItem(SUSPECTS_KEY));
  assert.deepEqual(suspects, [{ deck: 1, path: 'C:/VST3/Crashy.vst3' }]);
  const next = await makeEngine(NativeEngine, { storage: {
    [SUSPECTS_KEY]: storage.getItem(SUSPECTS_KEY),
    vstSlot1: storage.getItem('vstSlot1'),
    vstSlot2: storage.getItem('vstSlot2')
  } });
  const restored = next.engine.createVstHost();
  assert.equal(await drive(next.clock, restored.init()), true);
  await drive(next.clock, restored.restore());
  await next.clock.advance(1);
  assert.equal(next.engine.status, 'native');
  assert.deepEqual(next.host.cmds('vst.load').map((c) => [c.deck, c.path]), [[2, 'C:/VST3/Good.vst3']]);
  assert.equal(restored.slots[1], null, 'suspect skipped');
  assert.equal(restored.slots[2].mix, 0.5, 'safe plugin mix preserved');
  assert.equal(restored.lastCrash, JSON.parse(storage.getItem('vstSlot1')).plugin.name);
  assert.deepEqual(next.webLog, []);
  next.engine._closeLink('test complete');
});

test('C++ handshake timeout preserves mixer settings and rejects pending decoding explicitly', async () => {
  const clock = new FakeClock();
  const win = makeWindow();
  const om = makeOmEngine(clock, win, { neverPorts: true });
  const t = await makeEngine(NativeEngine, { clock, win, om, noConnect: true });
  const { engine } = t;
  engine.setCrossfader(0.8);
  engine.decks[2].setVolume(0.3);
  engine.decks[2].setEq('mid', 0.5);
  assert.equal(engine.crossfader, 0.8, 'mirrors answer at once');
  assert.equal(engine.decks[2].volume, 0.3);
  const decode = engine.ctx.decodeAudioData(new ArrayBuffer(4)).then(() => null, (err) => err);
  await clock.advance(9000);
  assert.equal(engine.status, 'connecting');
  await clock.advance(1500);
  assert.equal(engine.status, 'failed');
  assert.equal(await engine.whenSettled, 'failed');
  assert.match(t.fallbacks[0], /hello timeout/);
  assert.equal(engine.crossfader, 0.8);
  assert.equal(engine.decks[2].volume, 0.3);
  assert.equal(engine.decks[2].eq.mid, 0.5);
  const error = await decode;
  assert.ok(error instanceof Error, 'pending decode must settle with an explicit error');
  assert.match(error.message, /hello timeout|unavailable|not active/i);
  assert.equal(engine._web, null);
  assert.deepEqual(t.webLog, []);
  assert.equal(t.events.filter((e) => e.type === 'engine-failed').length, 1);
});

test('missing C++ module reports the failure without starting another engine', async () => {
  const clock = new FakeClock();
  const win = makeWindow();
  const om = makeOmEngine(clock, win, { available: false });
  const t = await makeEngine(NativeEngine, { clock, win, om });
  assert.equal(t.engine.status, 'failed');
  assert.equal(await t.engine.whenSettled, 'failed');
  assert.match(t.fallbacks[0], /unavailable/);
  assert.ok(!om.calls.includes('kill'));
  assert.ok(!om.calls.includes('connect'));
  assert.equal(t.engine._web, null);
  assert.deepEqual(t.webLog, []);
  assert.equal((await t.engine.startRecording()).ok, false);
});

test('device initialization failure and unrecoverable stalls never activate Web Audio', async () => {
  const clock = new FakeClock();
  const win = makeWindow();
  const om = makeOmEngine(clock, win, { onHost: (h) => { h.deviceOpen = { ok: false, error: 'AUDCLNT_E_DEVICE_INVALIDATED' }; } });
  const t = await makeEngine(NativeEngine, { clock, win, om });
  assert.equal(t.engine.status, 'failed');
  assert.match(t.fallbacks[0], /device\.open failed/);
  assert.equal(t.engine._link.closed, true);
  assert.deepEqual(t.webLog, []);

  const t2 = await makeEngine(NativeEngine);
  t2.host.emit({ ev: 'device', reason: 'stalled', status: {} });
  await t2.clock.advance(2000);
  assert.equal(t2.engine.status, 'failed');
  assert.match(t2.fallbacks[0], /stalled/);
  assert.equal(t2.engine._link.closed, true);
  assert.equal(t2.engine.phonesOk, false);
  assert.equal(t2.engine.masterPeak(), 0);
  assert.deepEqual(t2.webLog, []);
});

test('repeated failure notifications preserve the first diagnostic and never duplicate playback', async () => {
  const s = await session();
  s.om.exitCb({ code: 1 });
  s.host.emit({ ev: 'device', reason: 'stalled' });
  await s.clock.advance(3000);
  s.om.exitCb({ code: 2 });
  await s.clock.advance(100);
  assert.equal(s.fallbacks.length, 1);
  assert.match(s.fallbacks[0], /code 1\)/);
  assert.equal(s.engine.status, 'failed');
  assert.equal(s.engine._web, null);
  assert.deepEqual(s.webLog, []);
  assert.equal(s.events.filter((e) => e.type === 'engine-failed').length, 1);
});

test('VST: a plugin hanging during loading remains quarantined on the next C++ startup', async () => {
  const vstLog = [];
  const plugin = { path: 'C:/VST3/Hang.vst3', uid: 'h', name: 'Hang' };
  const t = await makeEngine(NativeEngine, {
    storage: { vstSlot0: JSON.stringify({ plugin, mix: 1, state: null }) },
    VstHost: fakeVstHostClass(vstLog)
  });
  const vh = t.engine.createVstHost();
  await drive(t.clock, vh.init());
  t.host.silent = true;
  const pending = vh.load(0, plugin);
  await t.clock.advance(3500);
  await t.clock.advance(1500);
  assert.equal(t.engine.status, 'failed');
  assert.equal(t.engine._web, null);
  assert.equal(t.engine._link.closed, true);
  assert.equal(t.engine._link.pending.size, 0);
  const result = await pending;
  assert.equal(result.ok, false);
  assert.deepEqual(JSON.parse(t.storage.getItem(SUSPECTS_KEY)), [{ deck: 0, path: plugin.path }]);
  assert.deepEqual(vstLog, []);
  assert.deepEqual(t.webLog, []);
  const next = await makeEngine(NativeEngine, { storage: {
    [SUSPECTS_KEY]: t.storage.getItem(SUSPECTS_KEY),
    vstSlot0: t.storage.getItem('vstSlot0')
  } });
  const restored = next.engine.createVstHost();
  assert.equal(await drive(next.clock, restored.init()), true);
  await drive(next.clock, restored.restore());
  await next.clock.advance(1);
  assert.equal(next.engine.status, 'native');
  assert.equal(next.host.cmds('vst.load').length, 0);
  assert.equal(restored.slots[0], null);
  assert.equal(restored.lastCrash, 'Hang');
  assert.deepEqual(next.webLog, []);
  next.engine._closeLink('test complete');
});

test('VST stays opt-in in native mode: vst-info "disabled" (Settings > VST3 off) = no scan, no load, no restore', async () => {
  // Found by e2e-proxy (merge with the hardening branch, owner decision 5): NativeVstHost.init()
  // never asked window.api.vstInfo(), so the engine scanned and loaded plugins with VST3 turned off.
  const calls = [];
  const api = {
    vstInfo: async () => { calls.push('vstInfo'); return { available: false, reason: 'disabled' }; },
    vstListFiles: async () => { calls.push('vstListFiles'); return ['C:/VST3/Good.vst3']; }
  };
  const t = await makeEngine(NativeEngine, { api, storage: { vstSlot0: JSON.stringify({ plugin: { path: 'C:/VST3/Good.vst3', uid: 'g', name: 'Good' }, mix: 1 }) } });
  const vh = t.engine.createVstHost();
  assert.equal(await drive(t.clock, vh.init()), false);
  assert.equal(vh.available, false);
  assert.equal(vh.error, 'disabled');
  assert.deepEqual(await drive(t.clock, vh.scan()), []);
  await drive(t.clock, vh.restore());
  assert.ok(!calls.includes('vstListFiles'), 'no plugin file listed or scanned');
  assert.equal(t.host.cmds('vst.load').length, 0, 'nothing loaded in the engine');
  // any other reason (e.g. the old Web-engine host module not built) leaves the native host available
  const t2 = await makeEngine(NativeEngine, { api: { vstInfo: async () => ({ available: false, reason: 'native host not built (npm run build:vst)' }) } });
  const vh2 = t2.engine.createVstHost();
  assert.equal(await drive(t2.clock, vh2.init()), true);
});

test('VST underruns(): the vst.late events counted by the proxy when the snapshot has no insert counter', async () => {
  // before the first snapshot that reports the plugin (or an engine that leaves insert at {state:0, late:0})
  const t = await makeEngine(NativeEngine);
  const vh = t.engine.createVstHost();
  await drive(t.clock, vh.init());
  assert.equal((await drive(t.clock, vh.load(1, { path: 'C:/VST3/Slow.vst3', uid: 's', name: 'Slow' }))).ok, true);
  t.host.emit({ ev: 'vst.late', deck: 1, count: 3 });
  t.host.emit({ ev: 'vst.late', deck: 1, count: 2 });
  t.host.state();
  await t.clock.advance(5);
  assert.equal(vh.underruns(1), 5);
  assert.equal(vh.underruns(0), 0);
});

test('VST underruns(): the snapshot insert counter once it reports the plugin (SPEC 15.5)', async () => {
  // integration (7 Nov): the core fills state.decks[i].insert {state, late} every block from VstHost::insertState()
  const t = await makeEngine(NativeEngine);
  const vh = t.engine.createVstHost();
  await drive(t.clock, vh.init());
  assert.equal((await drive(t.clock, vh.load(1, { path: 'C:/VST3/Slow.vst3', uid: 's', name: 'Slow' }))).ok, true);
  t.host.emit({ ev: 'vst.late', deck: 1, count: 2 });   // events come at most once per second: they undercount
  t.host.decks[1].insert = { state: 3, late: 42 };      // OM_INSERT_LATE, 42 late blocks
  t.host.state();
  await t.clock.advance(5);
  assert.equal(vh.underruns(1), 42);
  t.host.decks[1].insert = { state: 2, late: 42 };      // bypassed: the counter stays
  t.host.state();
  await t.clock.advance(5);
  assert.equal(vh.underruns(1), 42);
  assert.equal(vh.underruns(0), 0);
});

test('PCM memory limit (review round, process / IPC #6): a track refused "memory" is reloaded once, then only its deck is emptied and app.js told; stems / sampler sounds refused tell app.js once', async () => {
  const t = await makeEngine(NativeEngine);
  t.host.beginReply = { ok: false, error: 'memory' };
  // a sampler sound refused: one 'pcm-memory' event, not repeated within 10 s
  t.engine.preloadSample(buf(0.5));
  await t.clock.advance(5);
  t.engine.preloadSample(buf(0.4));
  await t.clock.advance(5);
  assert.deepEqual(t.events.filter((e) => e.type === 'pcm-memory').map((e) => e.kind), ['sample']);
  assert.ok(t.log.lines.some((l) => /PCM memory limit reached: sample refused \(\d+ MB held by the engine\)/.test(l)));
  assert.equal(t.engine.status, 'native', 'a refused sampler sound is no reason to fall back');
  // a track refused: reloaded once (a new pcm.begin), refused again: this deck is given up
  const begins0 = t.host.cmds('pcm.begin').filter((c) => c.kind === 'track').length;
  const track = { name: 'big' };
  t.engine.decks[0].loadTrack({ buffer: buf(30), bpm: 120, track });
  await t.clock.advance(3000);
  assert.equal(t.host.cmds('pcm.begin').filter((c) => c.kind === 'track').length - begins0, 2, 'sent, then reloaded once');
  assert.deepEqual(t.events.filter((e) => e.type === 'track-refused'),
    [{ type: 'track-refused', deck: 0, track, error: 'memory', memory: true }]);
  assert.equal(t.engine.decks[0].buffer, null);
  assert.deepEqual(t.host.cmds('deck.unload').map((c) => c.deck), [0]);
  assert.equal(t.engine.status, 'native', 'the other decks play on');
  assert.equal(t.engine._link.closed, false);
  assert.equal(t.fallbacks.length, 0);
  assert.deepEqual(t.webLog, [], 'no Web Audio engine after a PCM memory refusal');
});
