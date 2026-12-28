import test from 'node:test';
import assert from 'node:assert/strict';

const storage = new Map();
globalThis.localStorage = {
  getItem: (key) => storage.get(key) ?? null,
  setItem: (key, value) => storage.set(key, value)
};
const { Library, playlistAddedAt } = await import('../src/js/library.js');

function library(t) {
  const lib = new Library(null, { onListChanged() {}, onStatus() {} });
  t.after(() => lib.stopSaving());
  return lib;
}

const track = (name, addedAt) => ({ name, key: name, path: name + '.mp3', preview: 'cached', addedAt });
const names = (tracks) => tracks.map((tr) => tr.name);
const start = Date.UTC(2026, 11, 19, 12);

test.beforeEach(() => storage.clear());

test('dates belong to the playlist entry and survive a save and reload', async (t) => {
  let saved, now = start;
  t.mock.method(Date, 'now', () => now);
  globalThis.window = { api: {
    cacheSaveSync(cache) { saved = JSON.stringify(cache); return true; },
    cacheLoad: async () => JSON.parse(saved),
    fsRoots: async () => []
  } };
  t.after(() => { delete globalThis.window; });
  const lib = library(t);
  const a = lib.createPlaylist('A');
  const first = lib.addToPlaylist(a, { name: 'Cloud', sc: true, scId: 7, preview: 'cached' });
  now += 1000;
  assert.equal(lib.addToPlaylist(a, first), null);
  assert.equal(first.addedAt, start);
  const b = lib.createPlaylist('B');
  assert.equal(lib.addToPlaylist(b, first).addedAt, now);
  lib.removeFromPlaylist(b, 0);
  now += 1000;
  assert.equal(lib.addToPlaylist(b, first).addedAt, now);
  lib.setMode('pl');
  lib.openPlaylist(b);
  lib.toggleSort('addedAt');
  lib.flushSave();

  const restored = library(t);
  await restored.init();
  assert.deepEqual(restored.playlists.map((p) => p.tracks[0].addedAt), [start, now]);
  restored.setMode('pl');
  restored.openPlaylist(restored.playlists[1]);
  assert.deepEqual(restored.sort, { col: 'addedAt', dir: -1 });
  restored.openPlaylist(restored.playlists[0]);
  assert.deepEqual(restored.sort, { col: 'addedAt', dir: 1 });
});

test('chronological by default, stable for ties and legacy rows, independent of file sorting', (t) => {
  storage.set('libSort', JSON.stringify({ col: 'title', dir: -1 }));
  const lib = library(t);
  const p = lib.createPlaylist('Set');
  p.tracks = [track('Late', start + 1), track('Old'), track('Early B', start), track('Older', null), track('Early A', start)];
  lib.setMode('pl');
  lib.openPlaylist(p);
  assert.deepEqual(names(lib.filtered), ['Old', 'Older', 'Early B', 'Early A', 'Late']);
  assert.equal(playlistAddedAt(p.tracks[1]), null);
  assert.equal(playlistAddedAt({ addedAt: 1e20 }), null);
  lib.toggleSort('addedAt');
  assert.deepEqual(names(lib.filtered), ['Late', 'Early B', 'Early A', 'Old', 'Older']);
  assert.equal(lib.selectedTrack().name, 'Old');
  lib.setSearch('early');
  assert.deepEqual(names(lib.filtered), ['Early B', 'Early A']);
  assert.deepEqual(names(lib.playlistTracks(p)), ['Late', 'Early B', 'Early A', 'Old', 'Older']);
  lib.setSearch('');
  lib.toggleSort('addedAt');
  assert.deepEqual(names(lib.filtered), ['Late', 'Old', 'Early B', 'Older', 'Early A']);
  lib.setMode('local');
  assert.deepEqual(lib.sort, { col: 'title', dir: -1 });
  assert.equal(lib.inPlaylist, false);
});

test('dragging switches to manual order without changing addition dates', (t) => {
  const lib = library(t);
  const p = lib.createPlaylist('Set');
  p.tracks = [track('C', start + 2), track('A', start), track('B', start + 1)];
  lib.setMode('pl');
  lib.openPlaylist(p);
  lib.moveInPlaylist(p, 0, 1);
  assert.deepEqual(names(lib.filtered), ['C', 'A', 'B']);
  assert.equal(lib.sort.col, null);
  lib.toggleSort('addedAt');
  assert.deepEqual(names(lib.filtered), ['A', 'B', 'C']);
  assert.equal(lib.filtered[2].addedAt, start + 2);
});

test('Rekordbox reimport only dates new memberships, including repeated tracks', (t) => {
  let now = start;
  t.mock.method(Date, 'now', () => now);
  const lib = library(t);
  const a = track('A');
  const p = lib.createPlaylist('Set');
  p.tracks = [track('Legacy')];
  const result = lib.importRekordboxPlaylists([
    { name: 'Set', tracks: [a, track('Legacy')] },
    { name: 'Other', tracks: [a] }
  ]);
  assert.deepEqual(result, { created: 1, updated: 1 });
  assert.notEqual(p.tracks[0], lib.playlists[1].tracks[0]);
  now += 1000;
  const rescanned = { ...a, key: 'local', path: 'a.MP3' };
  lib.importRekordboxPlaylists([{ name: 'Set', tracks: [track('B'), rescanned, track('Legacy'), rescanned] }]);
  assert.deepEqual(p.tracks.map(playlistAddedAt), [now, start, null, now]);
  assert.deepEqual(names(lib.playlistTracks(p)), ['Legacy', 'A', 'B', 'A']);
});

test('SoundCloud only shows dates when supplied, with no change to other views', (t) => {
  const lib = library(t);
  lib.setMode('sc');
  lib.scTracks = [track('Late', start + 1), track('Early', start)];
  lib.applyFilter();
  assert.equal(lib.showAddedAt, true);
  assert.deepEqual(names(lib.filtered), ['Early', 'Late']);
  lib.toggleSort('addedAt');
  assert.deepEqual(names(lib.filtered), ['Late', 'Early']);
  lib.scTracks = [track('B'), track('A')];
  lib.applyFilter();
  assert.equal(lib.showAddedAt, false);
  assert.equal(lib.sort.col, null);
  assert.deepEqual(names(lib.filtered), ['B', 'A']);
  assert.equal(storage.has('libSort'), false);
});
