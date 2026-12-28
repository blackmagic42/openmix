// Library.loadForDeck with a file the engine reads by itself (native-engine/track-file.js):
// what is asked for, what waits for the analysis, what goes into the cache, and the cases
// that come back to the decoder of the page.
import test from 'node:test';
import assert from 'node:assert/strict';

const storage = new Map();
globalThis.localStorage = {
  getItem: (key) => storage.get(key) ?? null,
  setItem: (key, value) => storage.set(key, value)
};
const { Library } = await import('../src/js/library.js');

const PATH = 'C:/music/a.wav';
const TEMPO = { bpm: 124.02, beatOffset: 0.31, beats: [0.31, 0.79, 1.28], barAnchor: 2 };
const KNOWN = { v: 13, bpm: 120, beatOffset: 0.5, beats: [0.5, 1, 1.5], barAnchorAuto: 1, musicKey: 'x', duration: 10 };
const settle = () => new Promise((r) => setImmediate(r));

function session(t, cached) {
  const calls = { opened: [], read: 0, decoded: 0, cancelled: 0, keys: [], updated: 0 };
  globalThis.window = { api: {
    readFile: async () => { calls.read++; return new Uint8Array(64); },
    cacheSaveSync: () => true
  } };
  t.after(() => { delete globalThis.window; });
  const decoded = { length: 48000, sampleRate: 48000, duration: 1, numberOfChannels: 2, getChannelData: () => new Float32Array(48000) };
  const audioCtx = { decodeAudioData: async () => { calls.decoded++; return decoded; } };
  const lib = new Library(audioCtx, {
    onListChanged() {}, onStatus() {}, onTrackUpdated() { calls.updated++; }, onKeyDetected: (_track, code) => calls.keys.push(code)
  });
  t.after(() => lib.stopSaving());
  const track = { name: 'a', path: PATH };
  const key = keyOf(lib, track);
  if (cached) lib.cache[key] = structuredClone(cached);
  const answers = {};
  const file = {
    buffer: { length: 480000, sampleRate: 48000, duration: 10, numberOfChannels: 2, bitsPerSample: 24 },
    peaks: Promise.resolve({ top: [] }),
    analysis: new Promise((r) => { answers.analysis = r; }),
    want: null,
    cancel() { calls.cancelled++; }
  };
  const openFile = async (request) => {
    calls.opened.push(request);
    file.want = { tempo: request.tempo, key: request.key, range: request.range, imported: request.imported };
    return file;
  };
  return { lib, track, calls, file, answers, openFile, decoded, entry: () => lib.cache[key] };
}

/** The cache key of a track, found through the one call that writes an entry for it. */
function keyOf(lib, track) {
  const before = new Set(Object.keys(lib.cache));
  lib.setGridMeta(track, { gridShift: 0 });
  const key = Object.keys(lib.cache).find((k) => !before.has(k));
  delete lib.cache[key];
  return key;
}

test('a known track: loaded without waiting for anything; its samples never come to the page', async (t) => {
  const s = session(t, KNOWN);
  const r = await s.lib.loadForDeck(s.track, null, undefined, { openFile: s.openFile });
  assert.deepEqual(s.calls.opened, [{ path: PATH, tempo: false, key: false, range: [85, 170], imported: null }]);
  assert.strictEqual(r.buffer, s.file.buffer);
  assert.strictEqual(r.wave, s.file.peaks);
  assert.deepEqual([r.bpm, r.beatOffset, r.beats, r.barAnchor, r.musicKey], [120, 0.5, KNOWN.beats, 1, 'x']);
  assert.deepEqual([s.calls.read, s.calls.decoded], [0, 0]);
  assert.equal(s.track.bitsPerSample, 24);
  assert.ok(!('bitsPerSample' in JSON.parse(JSON.stringify(s.track))), 'not saved with the track');
});

test('a new track waits for its beat grid; grid and key go into the cache', async (t) => {
  const s = session(t);
  storage.set('bpmRange', '100-200');
  t.after(() => storage.clear());
  let r;
  const p = s.lib.loadForDeck(s.track, null, undefined, { openFile: s.openFile }).then((x) => { r = x; });
  await settle();
  assert.equal(r, undefined);
  assert.deepEqual([s.calls.opened[0].tempo, s.calls.opened[0].key, s.calls.opened[0].range], [true, true, [100, 200]]);
  s.answers.analysis({ tempo: TEMPO, key: { code: '8A' }, imported: null });
  await p;
  await settle();
  assert.deepEqual([r.bpm, r.beatOffset, r.beats, r.barAnchor], [124.02, 0.31, TEMPO.beats, 2]);
  assert.deepEqual(s.entry(), { v: 13, bpm: 124.02, beatOffset: 0.31, beats: TEMPO.beats, barAnchorAuto: 2, duration: 10, musicKey: '8A' });
  assert.deepEqual(s.calls.keys, ['8A']);
  assert.deepEqual([s.track.bpm, s.track.duration, s.track.musicKey], [124.02, 10, '8A']);
  assert.equal(s.calls.decoded, 0);
});

test('a corrected tempo is kept when an older analysis is done again', async (t) => {
  const s = session(t, { ...KNOWN, v: 12, manualBpm: true });
  const p = s.lib.loadForDeck(s.track, null, undefined, { openFile: s.openFile });
  s.answers.analysis({ tempo: TEMPO, key: null, imported: null });
  const r = await p;
  assert.equal(s.calls.opened[0].tempo, true);
  assert.deepEqual([r.bpm, r.beatOffset, r.beats], [120, 0.5, KNOWN.beats]);
  assert.equal(s.entry().v, 13);
});

test('an imported grid is aligned once on the audio the engine decoded', async (t) => {
  const beats = Array.from({ length: 12 }, (_, i) => 0.5 + i / 2);
  const shifted = beats.map((b) => b + 0.051);
  const s = session(t, { ...KNOWN, rb: true, beats });
  let p = s.lib.loadForDeck(s.track, null, undefined, { openFile: s.openFile });
  s.answers.analysis(null);                    // not measured this time
  let r = await p;
  assert.deepEqual(s.calls.opened[0].imported, beats);
  assert.deepEqual(r.beats, beats);
  assert.equal(s.entry().rbAligned, undefined, 'at the next load, then');

  s.file.analysis = Promise.resolve({ tempo: null, key: null, imported: { beats: shifted, shift: 0.051 } });
  p = s.lib.loadForDeck(s.track, null, undefined, { openFile: s.openFile });
  r = await p;
  assert.deepEqual([r.beats, r.beatOffset, s.entry().rbAligned], [shifted, shifted[0], true]);
  await s.lib.loadForDeck(s.track, null, undefined, { openFile: s.openFile });
  assert.equal(s.calls.opened[2].imported, null);
});

test('a file the engine does not read is read and decoded by the page', async (t) => {
  const s = session(t, KNOWN);
  const r = await s.lib.loadForDeck(s.track, null, undefined, { openFile: async () => null });
  assert.strictEqual(r.buffer, s.decoded);
  assert.equal(r.wave, null, 'the caller measures it');
  assert.deepEqual([s.calls.read, s.calls.decoded], [1, 1]);
  // (and by a page that has no engine to ask)
  assert.strictEqual((await s.lib.loadForDeck(s.track, null)).buffer, s.decoded);
});

test('a new track the engine could not read to its end is decoded by the page before it is loaded', async (t) => {
  const s = session(t);
  const p = s.lib.loadForDeck(s.track, null, undefined, { openFile: s.openFile });
  s.answers.analysis(null);
  const r = await p;
  assert.strictEqual(r.buffer, s.decoded);
  assert.equal(r.wave, null);
  assert.equal(s.calls.opened.length, 1);
  assert.equal(r.bpm, null, '(one second: too short for a tempo)');
});

test('a loading given up while the engine analyzes the file: the engine is told', async (t) => {
  const s = session(t);
  let cancelled = false;
  const p = s.lib.loadForDeck(s.track, null, () => cancelled, { openFile: s.openFile });
  await settle();
  cancelled = true;
  s.answers.analysis({ tempo: TEMPO, key: null, imported: null });
  await assert.rejects(p, (e) => e.cancelled === true);
  assert.equal(s.calls.cancelled, 1);
  assert.equal(s.entry(), undefined);
});
