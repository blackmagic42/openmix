// Tests of the files the engine decodes by itself (owner: jsproxy, native/engine/SPEC.md §7.5):
// the deck is loaded as soon as the file is open and no sample goes through the
// page; waveform, beat grid and key follow; the caller decodes what the engine
// does not read; what is given up is forgotten on both sides; an engine restart
// or a lost load decodes the same file again into a stream of the same length.
import test from 'node:test';
import assert from 'node:assert/strict';
import { NativeEngine } from '../../src/js/native-engine.js';
import { OPEN_TIMEOUT_MS, STEMS_TIMEOUT_MS } from '../../src/js/native-engine/track-file.js';
import { makeEngine, makeOmEngine, makeWindow, FakeClock, FakeAudioBuffer, drive } from './helpers.mjs';

const A = { path: 'C:/music/a.wav', tempo: true, key: true, range: [70, 180] };
const B = { path: 'C:/music/b.wav', tempo: true, key: true, range: [70, 180] };
const STEMS = {
  vocals: 'C:/stems/1/vocals.wav', drums: 'C:/stems/1/drums.wav', bass: 'C:/stems/1/bass.wav', other: 'C:/stems/1/other.wav'
};
const ARRAYS = ['top', 'bottom', 'low', 'mid', 'high', 'fineTop', 'fineBottom'];
const TEMPO = { bpm: 124, beats: [0.1, 0.58, 1.07] };
const KEY = { pc: 9, minor: true };

const session = (omOpts = {}) => makeEngine(NativeEngine, { omOpts });
const ids = (list) => list.map((c) => c.loadId);
const events = (t, type) => t.events.filter((e) => e.type === type);
/** loadIds the page still follows, on either side of the proxy. */
const followed = (t) => [...new Set([...t.engine.files._byId.keys(), ...t.engine.pcm.streams.keys()])];

/** Has the engine read `request` and puts it on the deck, up to `stages`. */
async function load(t, deck, request, stages = t.om.host.fileStages) {
  const { host } = t.om;
  const before = host.fileStages;
  host.fileStages = stages;
  const file = await drive(t.clock, deck.openFile(request));
  deck.loadTrack({ buffer: file.buffer, bpm: 124, track: { name: request.path } });
  await t.clock.advance(20);
  host.fileStages = before;
  return file;
}

/** The same with a host that can be replaced (recovery.test.mjs); `prepare` gets the replacement. */
async function recoverySession(prepare = () => {}) {
  const clock = new FakeClock();
  const win = makeWindow();
  const hosts = [];
  let running = false;
  const om = makeOmEngine(clock, win, {
    onHost(host) {
      if (hosts.push(host) > 1) prepare(host);
      running = true;
    }
  });
  const { info } = om;
  om.info = async () => ({ ...(await info()), running });
  const t = await makeEngine(NativeEngine, { clock, win, om });
  const exit = () => {
    running = false;
    om.host.silent = true;
    om.exitCb({ code: 1 });
  };
  return { ...t, hosts, exit };
}

// ---- tracks -----------------------------------------------------------------------------

test('the deck is loaded as soon as the file is open; waveform and analysis follow; no sample goes through the page', async () => {
  const t = await session();
  const d = t.engine.decks[0];
  t.host.fileStages = ['open'];
  const file = await drive(t.clock, d.openFile(A));
  const [request] = t.host.loads;
  assert.deepEqual(request, { ...A, loadId: 1, kind: 'track', bands: true, epoch: 7, begun: false });
  const { buffer } = file;
  assert.deepEqual([buffer.length, buffer.sampleRate, buffer.duration, buffer.numberOfChannels, buffer.bitsPerSample],
    [480000, 48000, 10, 2, 16]);
  assert.equal(buffer.getChannelData, undefined, 'the facts only');
  assert.equal(t.host.cmds('deck.load').length, 0, 'the caller decides when');
  d.loadTrack({ buffer, bpm: 124, track: { name: 'a' } });
  d.play();
  await t.clock.advance(5);
  assert.deepEqual(ids(t.host.cmds('deck.load')), [1]);
  assert.equal(d.duration, 10);
  assert.equal(t.host.cmds('deck.play').length, 1, 'plays while the rest is being decoded');

  t.host.fileStage(request, 'pcm');
  await t.clock.advance(5);
  assert.equal(d._stream.complete, true);
  t.host.fileStage(request, 'wave');
  const peaks = await drive(t.clock, file.peaks);
  assert.deepEqual(t.host.arrays, ARRAYS, 'one after the other');
  assert.deepEqual(ARRAYS.map((k) => [peaks[k].constructor, peaks[k].length, peaks[k][0]]),
    ARRAYS.map((k, i) => (i < 5 ? [Float32Array, 4000, i + 1] : [Int8Array, 40000, i + 1])));
  assert.deepEqual([peaks.perSecond, peaks.finePps, peaks.duration], [400, 4000, 10]);
  assert.deepEqual(followed(t), [1], 'the analysis is still to come');
  t.host.fileStage(request, 'done', { tempo: TEMPO, key: KEY });
  assert.deepEqual(await drive(t.clock, file.analysis), { tempo: TEMPO, key: KEY, imported: null });

  assert.deepEqual(followed(t), []);
  assert.equal(t.host.chunks.length, 0);
  assert.equal(t.host.cmds('pcm.begin').length, 0);
  assert.equal(t.host.cmds('pcm.abort').length, 0);
});

test('only what is missing is asked for, an imported grid goes along, and a hi-res file stays in float32', async () => {
  const t = await session();
  t.host.fileFacts = { ...t.host.fileFacts, channels: 1, bits: 24, format: 'f32' };
  const beats = [0.5, 1, 1.5];
  const file = await drive(t.clock, t.engine.decks[2].openFile({ path: A.path, imported: beats }));
  const [r] = t.host.loads;
  assert.deepEqual([r.tempo, r.key, r.imported, 'range' in r], [false, false, beats, false]);
  assert.deepEqual([file.buffer.numberOfChannels, file.buffer.bitsPerSample, file.buffer.format], [1, 24, 'f32']);
});

for (const [name, prepare] of [
  ['the main process does not read this format', (t) => { t.om.loadFile = async () => ({ ok: false, error: 'unsupported' }); }],
  ['the main process fails', (t) => { t.om.loadFile = async () => { throw new Error('gone'); }; }],
  ['the bridge has no loadFile', (t) => { delete t.om.loadFile; }],
  ['the engine refuses the file', (t) => {
    t.host.fileStages = [];
    t.clock.setTimeout(() => t.host.fileStage(t.host.loads[0], 'error', { error: 'unsupported', message: 'not a PCM file' }), 5);
  }]
]) {
  test(`the caller decodes the file when ${name}`, async () => {
    const t = await session();
    prepare(t);
    const d = t.engine.decks[0];
    assert.equal(await drive(t.clock, d.openFile(A)), null);
    await t.clock.advance(5);
    assert.deepEqual(followed(t), []);
    assert.deepEqual(t.events.filter((e) => /track|pcm/.test(e.type)), [], 'nothing to tell the user');
    // ... and hands the samples over as before
    d.loadTrack({ buffer: new FakeAudioBuffer({ length: 100000 }), bpm: 120, track: { name: 'a' } });
    await t.clock.advance(100);
    assert.equal(d._stream.state, 'done');
    assert.equal(t.host.chunks.filter((c) => c.data).length, 2);
  });
}

test('a request that gets no answer is given up; a long decode ahead of it is no reason to', async () => {
  const t = await session();
  const [a, b] = t.engine.decks;
  t.host.fileStages = [];
  const t0 = t.clock.now();
  assert.equal(await drive(t.clock, a.openFile(A), OPEN_TIMEOUT_MS + 5000), null);
  assert.ok(t.clock.now() - t0 >= OPEN_TIMEOUT_MS);
  assert.deepEqual(followed(t), []);
  assert.deepEqual(ids(t.host.cmds('pcm.abort')), [1], 'the engine must not decode it any more');

  await load(t, a, A, ['open']);
  let got;
  b.openFile(B).then((file) => { got = file; });
  await t.clock.advance(3 * OPEN_TIMEOUT_MS);
  assert.equal(got, undefined, 'the engine is still busy with the first one');
  t.host.fileStage(t.host.loads[2], 'open');
  await t.clock.advance(5);
  assert.equal(got.path, B.path);
});

test('a file that is not wanted any more is forgotten on both sides', async () => {
  const t = await session();
  const [a, b] = t.engine.decks;
  t.host.fileStages = [];
  const first = a.openFile(A);
  const other = b.openFile(B);
  await t.clock.advance(5);
  // the next request for the same deck
  const second = a.openFile(B);
  assert.equal(await drive(t.clock, first), null);
  assert.deepEqual(ids(t.host.cmds('pcm.abort')), [1]);
  // a track that came from elsewhere
  a.loadTrack({ buffer: new FakeAudioBuffer({ length: 1000 }), bpm: 120, track: { name: 'x' } });
  assert.equal(await drive(t.clock, second), null);
  assert.deepEqual(ids(t.host.cmds('pcm.abort')), [1, 3]);
  // the event of a request the engine had already taken: told again that nobody wants it
  t.host.emit({ ev: 'file.open', loadId: 3, ...t.host.fileFacts });
  await t.clock.advance(20);
  assert.deepEqual(ids(t.host.cmds('pcm.abort')), [1, 3, 3]);
  // the other deck's file is untouched
  t.host.fileStage(t.host.loads[1], 'open');
  const file = await drive(t.clock, other);
  assert.equal(file.path, B.path);
  t.host.fileStage(t.host.loads[1], 'pcm');
  await t.clock.advance(5);
  // decoded, never loaded: the engine frees it
  file.cancel();
  await t.clock.advance(5);
  assert.deepEqual(ids(t.host.cmds('pcm.abort')), [1, 3, 3, 2]);
  assert.deepEqual([await file.peaks, await file.analysis], [null, null]);
  assert.deepEqual(followed(t), []);
});

test('replacing a track whose file is still being read stops the reading; a finished one keeps its results', async () => {
  const t = await session();
  const d = t.engine.decks[0];
  const slow = await load(t, d, A, ['open']);
  const next = await load(t, d, B, ['open', 'pcm']);
  assert.deepEqual(ids(t.host.cmds('pcm.abort')), [1]);
  assert.deepEqual([await slow.peaks, await slow.analysis], [null, null]);
  // the sound is complete: the waveform of a track that has left the deck is still of use (list, cache)
  d.loadTrack({});
  t.host.fileStage(t.host.loads[1], 'wave');
  t.host.fileStage(t.host.loads[1], 'done', { tempo: TEMPO });
  assert.equal((await drive(t.clock, next.peaks)).top.length, 4000);
  assert.deepEqual((await drive(t.clock, next.analysis)).tempo, TEMPO);
  assert.deepEqual(ids(t.host.cmds('pcm.abort')), [1]);
  assert.deepEqual(followed(t), []);
});

test('a missing waveform costs neither the sound nor the analysis', async () => {
  const t = await session();
  t.host.badArray = 'mid';
  const d = t.engine.decks[0];
  const file = await drive(t.clock, d.openFile(A));
  d.loadTrack({ buffer: file.buffer, bpm: 124, track: { name: 'a' } });
  assert.equal(await drive(t.clock, file.peaks), null);
  assert.deepEqual(t.host.arrays, ARRAYS.slice(0, 4), 'nothing more is asked for');
  assert.ok(await drive(t.clock, file.analysis));
  assert.equal(d._stream.complete, true);
  assert.deepEqual(followed(t), []);
});

test('a file that cannot be read to its end stays on the deck and goes on playing', async () => {
  const t = await session();
  const d = t.engine.decks[0];
  const file = await load(t, d, A, ['open']);
  d.play();
  t.host.fileStage(t.host.loads[0], 'error', { message: 'read error' });
  await t.clock.advance(20);
  assert.deepEqual(events(t, 'track-incomplete'),
    [{ type: 'track-incomplete', deck: 0, track: { name: A.path }, error: 'io' }]);
  assert.equal(events(t, 'track-refused').length, 0);
  assert.equal(t.host.cmds('deck.load').length, 1, 'no reload: it would cut the sound');
  assert.strictEqual(d.buffer, file.buffer);
  assert.equal(d.playing, true);
  assert.deepEqual([await file.peaks, await file.analysis], [null, null]);
  assert.deepEqual(followed(t), []);
});

test('a load the engine lost is done again once, into a stream of the same length', async () => {
  const t = await session();
  const d = t.engine.decks[0];
  t.host.fileStages = ['open', 'pcm', 'wave'];
  const file = await drive(t.clock, d.openFile(A));
  await t.clock.advance(20);
  t.host.streams.delete(1);
  d.loadTrack({ buffer: file.buffer, bpm: 124, track: { name: 'a' } });
  d.seek(4);
  await t.clock.advance(20);
  assert.deepEqual(ids(t.host.cmds('deck.load')), [1, 2]);
  const [begin] = t.host.cmds('pcm.begin');
  assert.deepEqual([begin.loadId, begin.kind, begin.format, begin.frames, begin.sampleRate], [2, 'track', 's16', 480000, 48000]);
  assert.deepEqual(t.host.loads[1], { ...A, loadId: 2, kind: 'track', bands: false, epoch: 7, begun: true });
  assert.equal(t.host.cmds('deck.seek').at(-1).t, 4);
  assert.equal(d._loadId, 2);
  assert.equal(d._stream.complete, true);
  t.host.fileStage(t.host.loads[1], 'done', { tempo: TEMPO });
  assert.deepEqual((await drive(t.clock, file.analysis)).tempo, TEMPO);
  assert.deepEqual(followed(t), []);
  assert.equal(t.fallbacks.length, 0);
});

test('an engine restart decodes the files of the decks again, asking only for what is still missing', async () => {
  const t = await recoverySession();
  const [a, b, c] = t.engine.decks;
  const fileA = await load(t, a, A);
  const fileB = await load(t, b, { ...B, imported: [1, 2, 3] }, ['open', 'pcm']);
  t.hosts[0].fileStages = [];
  const never = c.openFile(A);
  a.setTempo(1.02);
  a.seek(3);
  a.play();
  await t.clock.advance(20);
  const known = await fileA.peaks;
  t.exit();
  assert.equal(await drive(t.clock, never), null, 'no deck has it: the caller decodes it');
  await t.clock.advance(1500);
  assert.equal(t.engine.status, 'native');
  const next = t.hosts[1];
  assert.deepEqual(next.cmds('pcm.begin').map((x) => [x.loadId, x.frames]), [[1, 480000], [2, 480000]]);
  assert.deepEqual(next.cmds('deck.load').map((x) => [x.deck, x.loadId]), [[0, 1], [1, 2]]);
  assert.deepEqual(next.loads, [
    { path: A.path, loadId: 1, kind: 'track', bands: false, tempo: false, key: false, epoch: 7, begun: true },
    { ...B, imported: [1, 2, 3], loadId: 2, kind: 'track', bands: true, epoch: 7, begun: true }
  ]);
  assert.equal(next.chunks.length, 0);
  assert.equal(next.cmds('deck.play').length, 1);
  assert.equal(a._stream.complete, true);
  assert.strictEqual(await fileA.peaks, known);
  assert.equal((await drive(t.clock, fileB.peaks)).high.length, 4000, 'measured by the new engine');
  assert.ok(await drive(t.clock, fileB.analysis));
  assert.deepEqual(followed(t), []);
});

test('a file that changed on the disk empties its deck after one more try; the others play on', async () => {
  const t = await recoverySession((host) => {
    const { loadFile } = host;
    host.loadFile = (request) => {
      if (request.path !== A.path) return loadFile.call(host, request);
      host.loads.push(request);
      host.fileStage(request, 'error', { error: 'mismatch', message: 'the file changed' });
    };
  });
  const [a, b] = t.engine.decks;
  await load(t, a, A);
  await load(t, b, B);
  b.play();
  t.exit();
  await t.clock.advance(1500);
  const next = t.hosts[1];
  assert.equal(next.loads.filter((r) => r.path === A.path).length, 2);
  assert.deepEqual(events(t, 'track-refused'),
    [{ type: 'track-refused', deck: 0, track: { name: A.path }, error: 'mismatch', memory: false }]);
  assert.ok(a.buffer === null);
  assert.deepEqual(next.cmds('deck.unload').map((c) => c.deck), [0]);
  assert.equal(b._stream.complete, true);
  assert.equal(b.playing, true);
  assert.equal(t.engine.status, 'native');
  assert.deepEqual(followed(t), []);
});

// ---- stems ------------------------------------------------------------------------------

test('the engine reads the separated stems itself, onto the timeline of the track', async () => {
  const t = await session();
  const d = t.engine.decks[1];
  await load(t, d, A);
  t.host.fileFacts = { ...t.host.fileFacts, lag: 1200 };
  const res = await drive(t.clock, d.openStems(STEMS));
  assert.deepEqual(res, { lag: 0.025 });
  assert.deepEqual(t.host.loads[1], {
    kind: 'stems', loadIds: [2, 3, 4], paths: Object.values(STEMS), track: 1, lag: null, epoch: 7, begun: false
  });
  await t.clock.advance(5);
  const [cmd] = t.host.cmds('deck.stems');
  assert.deepEqual([cmd.deck, cmd.vocals, cmd.drums, cmd.bass], [1, 2, 3, 4]);
  assert.equal(d.stemsOn, false, 'ready, not enabled');
  assert.deepEqual([d.stems.vocals.length, d.stems.other], [480000, null]);
  d.loadStems(d.stems);
  await t.clock.advance(5);
  assert.equal(d.stemsOn, true);
  assert.equal(t.host.decks[1].stemsOn, true);
  assert.equal(t.host.cmds('deck.stems').length, 1);
  assert.equal(t.host.chunks.length, 0);
  assert.deepEqual(followed(t), []);
});

test('stems the engine cannot read are left to the caller; those it has no room for are not', async () => {
  const t = await session();
  const d = t.engine.decks[0];
  assert.equal(await drive(t.clock, d.openStems(STEMS)), null, 'no track to align them to');
  assert.equal(t.host.loads.length, 0);
  await load(t, d, A);
  t.host.fileStages = [];
  const refused = async (fields) => {
    const p = d.openStems(STEMS);
    await t.clock.advance(5);
    t.host.fileStage(t.host.loads.at(-1), 'error', fields);
    return drive(t.clock, p);
  };
  assert.equal(await refused({ error: 'unsupported' }), null);
  assert.equal(events(t, 'pcm-memory').length, 0);
  assert.equal(await refused({ error: 'outOfMemory' }), false);
  assert.deepEqual(events(t, 'pcm-memory'), [{ type: 'pcm-memory', kind: 'stems' }], 'told once, not once per stem');
  assert.equal(await drive(t.clock, d.openStems(STEMS), STEMS_TIMEOUT_MS + 5000), null, 'no answer');
  assert.ok(d.stems === null);
  assert.equal(t.host.cmds('deck.stems').length, 0);
  assert.deepEqual(followed(t), []);
});

test('changing the track gives up the stems being read for the previous one', async () => {
  const t = await session();
  const d = t.engine.decks[0];
  await load(t, d, A);
  t.host.fileStages = ['open'];
  const p = d.openStems(STEMS);
  await t.clock.advance(5);
  d.loadTrack({});
  assert.equal(await drive(t.clock, p), null);
  assert.deepEqual(ids(t.host.cmds('pcm.abort')).sort(), [2, 3, 4]);
  assert.ok(d.stems === null);
  assert.deepEqual(followed(t), []);
});

test('stems the deck does not take are freed', async () => {
  const t = await session();
  const d = t.engine.decks[0];
  await load(t, d, A);
  t.host.fileStages = ['open'];
  const p = d.openStems(STEMS);
  await t.clock.advance(5);
  t.host.fileStage(t.host.loads[1], 'pcm');
  t.host.streams.delete(3);
  await drive(t.clock, p);
  await t.clock.advance(10);
  assert.equal(t.host.cmds('deck.stems').length, 1);
  assert.deepEqual(ids(t.host.cmds('pcm.abort')).sort(), [2, 3, 4]);
  assert.equal(d._stemStreams, null);
  assert.deepEqual(followed(t), []);
});

test('an engine restart reads the stems again with the lag it knows, and restores the mix', async () => {
  const t = await recoverySession();
  const d = t.engine.decks[0];
  await load(t, d, A);
  t.hosts[0].fileFacts = { ...t.hosts[0].fileFacts, lag: -700 };
  await drive(t.clock, d.openStems(STEMS));
  d.loadStems(d.stems);
  d.toggleStem('vocals');
  d.play();
  await t.clock.advance(20);
  t.exit();
  await t.clock.advance(1500);
  const next = t.hosts[1];
  assert.deepEqual(next.loads[1], {
    kind: 'stems', loadIds: [2, 3, 4], paths: Object.values(STEMS), track: 0, lag: -700, epoch: 7, begun: true
  });
  assert.deepEqual(next.cmds('pcm.begin').map((c) => c.kind), ['track', 'stem', 'stem', 'stem']);
  assert.equal(d._stemRecoveryPending, true);
  next.state();
  await t.clock.advance(10);
  assert.equal(events(t, 'stems-restored').length, 1);
  assert.equal(d.stemsOn, true);
  assert.deepEqual(next.decks[0].stemGains, [0, 1, 1, 1]);
  assert.equal(next.chunks.length, 0);
  assert.deepEqual(followed(t), []);
});

test('stems that cannot be read after a restart are separated from the deck: the user asks for them again', async () => {
  const t = await recoverySession((host) => { host.fileStages = []; });
  const d = t.engine.decks[0];
  await load(t, d, A);
  await drive(t.clock, d.openStems(STEMS));
  d.loadStems(d.stems);
  await t.clock.advance(20);
  t.exit();
  await t.clock.advance(1500);
  const next = t.hosts[1];
  for (const stage of ['open', 'pcm']) next.fileStage(next.loads[0], stage);
  next.fileStage(next.loads[1], 'error', { error: 'io', message: 'no such file' });
  await t.clock.advance(20);
  assert.ok(d.stems === null);
  assert.equal(d.stemsOn, false);
  assert.deepEqual(events(t, 'stems-unavailable').at(-1), { type: 'stems-unavailable', deck: 0, pending: false });
  assert.equal(d._stream.complete, true, 'the track itself is back');
  assert.equal(events(t, 'track-refused').length, 0);
});
