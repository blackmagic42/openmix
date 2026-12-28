// The background analysis of the library (library.js): what the engine measures by itself
// (window.omEngine.analyseFile, native/engine/SPEC.md §7.6), what is left to the decoder of
// the page, what goes on while a deck plays, and what of the DJ's work is never overwritten.
import test from 'node:test';
import assert from 'node:assert/strict';

const storage = new Map();
globalThis.localStorage = {
  getItem: (key) => storage.get(key) ?? null,
  setItem: (key, value) => storage.set(key, value)
};
const { Library } = await import('../src/js/library.js');

const TEMPO = { bpm: 126, beatOffset: 0.25, beats: [0.25, 0.726, 1.202], barAnchor: 2, rigid: true, q: 90 };
const COLUMNS = { top: new Array(150).fill(0.5), bottom: new Array(150).fill(-0.5), color: new Array(150).fill(0xff8000) };
const answer = (over = {}) => ({ ok: true, duration: 240, sampleRate: 44100, channels: 2, bits: 16, preview: COLUMNS, tempo: TEMPO, key: { code: 9 }, ...over });
const settle = async (n = 20) => { for (let i = 0; i < n; i++) await new Promise((r) => setImmediate(r)); };

/** A library whose folder holds `names`; `engine(job)` answers for the engine. */
function session(t, names, engine = () => answer()) {
  const calls = { jobs: [], read: [], decoded: 0, status: [], updated: [], drawn: [], running: 0, most: 0 };
  const files = names.map((n) => (typeof n === 'string' ? { name: n } : n))
    .map((f) => ({ path: `C:/music/${f.name}`, size: 1000, mtime: 5, ...f }));
  globalThis.document = { createElement: () => ({
    getContext: () => ({ fillRect: (...a) => calls.drawn.push(a), set fillStyle(v) { calls.color = v; } }),
    toDataURL: () => `data:preview-${calls.drawn.length}`
  }) };
  globalThis.window = {
    api: {
      fsList: async () => [], scanFolder: async () => ({ files }), cacheSaveSync: () => true, cacheSave: async () => true,
      readFile: async (p) => { calls.read.push(p); return new Uint8Array(64); }
    },
    omEngine: { analyseFile: async (job) => {
      calls.jobs.push(job);
      calls.most = Math.max(calls.most, ++calls.running);
      try { return await engine(job, calls); } finally { calls.running--; }
    } }
  };
  t.after(() => { delete globalThis.window; delete globalThis.document; });
  t.mock.timers.enable({ apis: ['setTimeout'] });
  const deck = { playing: false };
  // (what the page decodes is refused here: only the attempt matters)
  const lib = new Library({ decodeAudioData: async () => { calls.decoded++; throw new Error('not audio'); } }, {
    onListChanged() {}, onStatus: (m) => calls.status.push(m), onTrackUpdated: (x) => calls.updated.push(x.name), canAnalyze: () => !deck.playing
  });
  t.after(() => lib.stopSaving());
  const entry = (name) => { const f = files.find((x) => x.name === name); return lib.cache[`${f.path}|${f.size}|${f.mtime}`]; };
  const track = (name) => lib.tracks.find((x) => x.name === name);
  const store = (name, value) => { const f = files.find((x) => x.name === name); lib.cache[`${f.path}|${f.size}|${f.mtime}`] = value; };
  const wait = async (ms) => { t.mock.timers.tick(ms); await settle(); };
  return { lib, calls, deck, entry, track, store, wait };
}

test('a folder: every file measured once by the engine, nothing decoded in the page', async (t) => {
  const names = ['a.mp3', 'b.wav', 'c.FLAC', 'd.aif', 'e.aiff', 'f.aifc'];
  const s = session(t, names);
  await s.lib.scan('C:/music');
  await settle();
  assert.deepEqual(s.calls.jobs.map((j) => j.path), names.map((n) => `C:/music/${n}`));
  assert.deepEqual(s.calls.jobs[0], { path: 'C:/music/a.mp3', columns: 150, tempo: true, key: true, range: [85, 170], maxSeconds: 1800 });
  assert.deepEqual([s.calls.read, s.calls.decoded], [[], 0]);
  const e = s.entry('a.mp3');
  assert.deepEqual({ ...e, preview: typeof e.preview }, {
    v: 13, bpm: 126, beatOffset: 0.25, beats: TEMPO.beats, barAnchorAuto: 2, duration: 240, preview: 'string', previewQ: false, musicKey: 9, keyFail: false
  });
  const { bpm, musicKey, duration, analyzed, previewQ } = s.track('f.aifc');
  assert.deepEqual({ bpm, musicKey, duration, analyzed, previewQ }, { bpm: 126, musicKey: 9, duration: 240, analyzed: true, previewQ: false });
  assert.equal(s.calls.color, '#ff8000');
  assert.deepEqual(s.calls.drawn[0].map((v) => +v.toFixed(3)), [0, 6.76, 1, 12.48]);
  assert.match(s.calls.status.at(-1), /^6 /);
});

test('only what is missing is asked for, and what was found stays', async (t) => {
  const s = session(t, ['a.mp3', 'b.mp3', 'c.mp3', 'd.mp3'], (job) => answer(job.tempo ? {} : { tempo: null, preview: job.columns ? COLUMNS : null, key: job.key ? { code: 4 } : null }));
  const known = { v: 13, bpm: 100, beatOffset: 0.1, beats: [0.1, 0.7], barAnchorAuto: 1, duration: 9, preview: 'data:x', previewQ: false, musicKey: 3 };
  s.store('a.mp3', { ...known });
  s.store('b.mp3', { ...known, musicKey: null });
  s.store('c.mp3', { ...known, preview: null });
  s.store('d.mp3', { ...known, musicKey: null, keyFail: true });
  await s.lib.scan('C:/music');
  await settle();
  const asked = s.calls.jobs.map(({ path, columns, tempo, key }) => [path.at(-5), columns, tempo, key]);
  assert.deepEqual(asked, [['b', 0, false, true], ['c', 150, false, false]]);
  assert.deepEqual([s.entry('b.mp3').musicKey, s.entry('b.mp3').preview, s.entry('b.mp3').bpm, s.entry('b.mp3').beats], [4, 'data:x', 100, known.beats]);
  assert.deepEqual([s.entry('c.mp3').musicKey, s.entry('c.mp3').barAnchorAuto], [3, 1]);
  assert.match(s.entry('c.mp3').preview, /^data:preview/);
});

test('what the DJ does during the analysis is kept', async (t) => {
  let release;
  const held = new Promise((r) => { release = r; });
  const s = session(t, ['a.mp3', 'b.mp3', 'c.mp3'], async () => { await held; return answer(); });
  s.store('c.mp3', { v: 1, bpm: 130, beatOffset: 0.4, beats: [0.4, 0.9], rb: true });
  await s.lib.scan('C:/music');
  await settle();
  s.lib.setHotCues(s.track('a.mp3'), [1.5, null, 3]);
  s.lib.setGridData(s.track('b.mp3'), { beats: [0.2, 1.2], barAnchor: 3, bpm: 63 });
  release();
  await settle();
  assert.deepEqual([s.entry('a.mp3').hotCues, s.entry('a.mp3').bpm], [[1.5, null, 3], 126]);
  const b = s.entry('b.mp3');
  assert.deepEqual([b.bpm, b.beats, b.barAnchor, b.manualBpm, b.barAnchorAuto, b.musicKey], [63, [0.2, 1.2], 3, true, 0, 9]);
  assert.equal(s.track('b.mp3').bpm, 63);
  assert.deepEqual([s.entry('c.mp3').bpm, s.entry('c.mp3').beats, s.entry('c.mp3').rb], [130, [0.4, 0.9], true], 'a Rekordbox grid');
});

test('what the engine does not read, or refuses, is decoded by the page; an unreadable file is not tried again', async (t) => {
  const s = session(t, ['a.m4a', 'b.mp3', 'c.ogg'], () => ({ ok: false, error: 'unsupported' }));
  await s.lib.scan('C:/music');
  await settle();
  assert.deepEqual(s.calls.jobs.map((j) => j.path), ['C:/music/b.mp3'], 'the others are not even asked for');
  assert.equal(s.calls.decoded, 3);
  assert.deepEqual(s.lib.tracks.map((x) => [x.analyzed, x.keyTried]), [[true, true], [true, true], [true, true]]);
  assert.deepEqual([s.entry('a.m4a'), s.entry('b.mp3')], [undefined, undefined]);
});

test('a long file is left for later, whoever finds out', async (t) => {
  const s = session(t, ['a.mp3', { name: 'b.wav', size: 400 * 1024 * 1024 }], () => ({ ok: false, error: 'tooLong', duration: 7200 }));
  await s.lib.scan('C:/music');
  await settle();
  assert.deepEqual(s.calls.jobs.map((j) => j.path), ['C:/music/a.mp3']);
  assert.equal(s.calls.decoded, 0);
  assert.deepEqual([s.entry('a.mp3'), s.entry('b.wav')], [undefined, undefined]);
  assert.match(s.calls.status.at(-1), /2 .*2 /, 'both are counted in the status line');
});

test('a deck plays: one file at a time, with pauses, and nothing is decoded in the page', async (t) => {
  const s = session(t, ['x.m4a', 'a.mp3', 'b.mp3', 'c.mp3', 'd.mp3'], (job) => (job.path.endsWith('b.mp3') ? { ok: false, error: 'unsupported' } : answer()));
  s.deck.playing = true;
  await s.lib.scan('C:/music');
  await settle();
  const said = s.calls.status.length;
  assert.deepEqual(s.calls.jobs.map((j) => j.path), ['C:/music/a.mp3']);
  await s.wait(600);
  assert.equal(s.calls.jobs.length, 1, 'still pausing');
  await s.wait(100);
  assert.equal(s.calls.jobs.length, 2);
  assert.deepEqual([s.calls.most, s.calls.decoded, s.calls.status.length], [1, 0, said]);
  assert.equal(s.track('a.mp3').bpm, 126);
  // b.mp3 has to be decoded by the page: it waits for the end of the music, and so does the rest
  await s.wait(1500);
  assert.deepEqual([s.calls.jobs.length, s.calls.decoded], [2, 0]);
  s.deck.playing = false;
  await s.wait(1500);
  assert.equal(s.calls.jobs.length, 4);
  assert.equal(s.calls.decoded, 2, 'b.mp3 and x.m4a');
  assert.ok(s.lib.tracks.every((x) => x.analyzed));
});

test('another folder opened meanwhile: the answers of the first one are dropped', async (t) => {
  let release;
  const held = new Promise((r) => { release = r; });
  const s = session(t, ['a.mp3'], async (_job, calls) => { if (calls.jobs.length === 1) await held; return answer({ duration: calls.jobs.length }); });
  await s.lib.scan('C:/music');
  await settle();
  const first = s.track('a.mp3');
  await s.lib.scan('C:/music');
  await settle();
  release();
  await settle();
  assert.equal(first.analyzed, false);
  assert.equal(s.entry('a.mp3').duration, 2);
});

test('a forced re-analysis: the engine again, without the limit, and the corrections are gone', async (t) => {
  const s = session(t, []);
  const track = { name: 'a', path: 'C:/music/a.mp3', key: 'k', bpm: 63 };
  s.lib.cache.k = { v: 13, bpm: 63, beats: [1, 2], manual: true, manualBpm: true, gridShift: 0.1, barAnchor: 3, rb: true, hotCues: [1], preview: 'data:x' };
  const res = await s.lib.reanalyze(track);
  assert.deepEqual(s.calls.jobs, [{ path: track.path, columns: 0, tempo: true, key: true, range: [85, 170], maxSeconds: 0 }]);
  assert.deepEqual(res, TEMPO);
  assert.deepEqual(s.lib.cache.k, {
    v: 13, bpm: 126, beatOffset: 0.25, beats: TEMPO.beats, barAnchorAuto: 2, duration: 240, musicKey: 9, hotCues: [1], preview: 'data:x'
  });
  assert.deepEqual([track.bpm, track.beatOffset, track.musicKey, track.analyzed], [126, 0.25, 9, true]);
});

test('SoundCloud tracks already listened to: colours and key from one pass, also during the mix', async (t) => {
  const s = session(t, [], (job) => (job.path.endsWith('2.mp3') ? { ok: false, error: 'unsupported' } : answer({ tempo: null })));
  globalThis.window.api.scCachedPath = async (id) => (id === 3 ? null : `C:/sc-cache/${id}.mp3`);
  s.deck.playing = true;
  const list = [1, 2, 3].map((scId) => ({ sc: true, scId, name: `t${scId}`, bpm: 120, preview: 'data:sc', previewQ: true }));
  s.lib._queueScColors(list);
  s.lib._queueScKeys(list);
  await settle();
  await s.wait(600);
  assert.deepEqual(s.calls.jobs.map(({ path, columns, tempo, key }) => [path, columns, tempo, key]), [
    ['C:/sc-cache/1.mp3', 150, false, true], ['C:/sc-cache/2.mp3', 150, false, true]
  ]);
  const { preview, ...rest } = s.lib.cache['sc:1'];
  assert.match(preview, /^data:preview/);
  assert.deepEqual(rest, { v: 1, previewQ: false, previewSrc: 'audio', musicKey: 9 });
  assert.deepEqual([list[0].previewQ, list[0].musicKey, list[0].preview], [false, 9, preview]);
  assert.deepEqual([list[1].preview, s.lib.cache['sc:2']], ['data:sc', undefined], 'not readable here either');
});
