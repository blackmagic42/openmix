// Tests of engine-load-file and engine-analyse-file in engine-main.js (owner: host,
// native/engine/SPEC.md §7.5, §7.6, §15.6): the main process checks the paths the page names
// and hands the real ones to the engine host, on its trusted channel, or to the analyser.
// Plain Node: Electron is stubbed, no process is started.
import test from 'node:test';
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { EventEmitter } from 'node:events';
import fs from 'node:fs';
import fsp from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';

const require = createRequire(import.meta.url);
const children = [];
const electron = {
  utilityProcess: {
    fork(_script, args) {
      const child = Object.assign(new EventEmitter(), {
        args, messages: [], stdout: null, stderr: null, killed: false,
        postMessage(m) { this.messages.push(m); },
        kill() { this.killed = true; this.emit('exit', 0); }
      });
      children.push(child);
      setImmediate(() => child.emit('message', { type: 'ready', ok: true, version: 'test', protocol: 2 }));
      return child;
    }
  },
  MessageChannelMain: class { constructor() { this.port1 = {}; this.port2 = {}; } },
  dialog: {}, shell: {}
};
const where = require.resolve('electron');
require.cache[where] = { id: where, filename: where, loaded: true, exports: electron };
const { install } = require('../../engine-main.js');

const skip = process.platform === 'win32' ? false : 'the native engine is Windows-only for now';

/** engine-main.js installed for a fake main window; `load` and `analyse` call it like the page would. */
async function session(t, options = {}) {
  const dir = await fsp.realpath(await fsp.mkdtemp(path.join(os.tmpdir(), 'om-load-test-')));
  t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
  const file = (name) => {
    const p = path.join(dir, name);
    fs.writeFileSync(p, 'x');
    return p;
  };
  const handlers = new Map();
  const wc = Object.assign(new EventEmitter(), { mainFrame: {}, postMessage() {}, send() {} });
  const event = { sender: wc, senderFrame: wc.mainFrame };
  const app = Object.assign(new EventEmitter(), { getPath: () => dir, quit() {} });
  const modulePath = file('engine.node');
  const api = install({
    ipcMain: { handle: (name, fn) => handlers.set(name, fn), on() {} },
    app, getWindow: () => ({ isDestroyed: () => false, webContents: wc }),
    modulePath, dataDir: dir, quitGraceMs: 10, log() {}, ...options
  });
  t.after(() => api.shutdown());
  const load = (request, e = event) => handlers.get('engine-load-file')(e, request);
  const analyse = (request, e = event) => handlers.get('engine-analyse-file')(e, request);
  const connect = () => handlers.get('engine-connect')(event);
  const sent = () => children.at(-1).messages.filter((m) => m.type === 'load-file').map((m) => m.request);
  const first = children.length;
  const analysers = () => children.slice(first).filter((c) => c.args.includes('--analyse'));
  return { dir, file, load, analyse, connect, sent, analysers, api, app, modulePath, event, wc };
}
const until = async (ready) => {
  for (let i = 0; i < 400 && !ready(); i++) await new Promise((r) => setTimeout(r, 5));
  assert.ok(ready());
};

test('a WAV file: the host gets the request, field by field, with the real path', { skip }, async (t) => {
  const s = await session(t);
  const wav = s.file('Été.WAV');
  const request = { loadId: 4, epoch: 3, kind: 'track', bands: true, tempo: 1, range: [85, 170], begun: false };
  assert.deepEqual(await s.load({ ...request, path: wav }), { ok: false, error: 'engine not running' });
  assert.equal((await s.connect()).ok, true);
  const named = path.join(s.dir, '.', 'été.wav');   // (Windows names are not case-sensitive)
  assert.deepEqual(await s.load({ ...request, path: named, extra: 'x' }), { ok: true });
  assert.deepEqual(s.sent(), [{
    ...request, tempo: true, key: false, path: wav, sampleRate: undefined, imported: undefined
  }]);
});

test('every format the engine reads by itself is sent to it, alone or as stems', { skip }, async (t) => {
  const s = await session(t);
  await s.connect();
  const files = ['a.wav', 'b.aif', 'c.AIFF', 'd.aifc', 'e.Flac', 'f.MP3'].map(s.file);
  for (const [i, p] of files.entries()) assert.deepEqual(await s.load({ loadId: i + 1, path: p, kind: 'track' }), { ok: true }, p);
  assert.deepEqual(s.sent().map((r) => r.path), files);
  assert.deepEqual(await s.load({ kind: 'stems', loadIds: [7, 8, 9], paths: files.slice(2) }), { ok: true });
  assert.deepEqual(s.sent().at(-1).paths, files.slice(2));
});

test('anything else than a local file of these formats is left to the page: nothing reaches the host', { skip }, async (t) => {
  const s = await session(t);
  await s.connect();
  const wav = s.file('a.wav');
  fs.mkdirSync(path.join(s.dir, 'folder.wav'));
  const ask = async (p, loadId = 1) => (await s.load({ loadId, path: p })).error;
  for (const name of ['a.m4a', 'a.aac', 'a.ogg', 'a.opus', 'a.webm', 'a.mp3.txt', 'mp3']) {
    assert.equal(await ask(s.file(name)), 'unsupported', name);
  }
  for (const p of ['a.wav', '\\\\server\\share\\a.wav', '\\\\?\\' + wav, `${s.dir}\\..\\a.wav`, `${wav}:hidden.wav`, `${wav}\0.wav`, null, 7]) {
    assert.equal(await ask(p), 'unsupported', String(p));
  }
  assert.equal(await ask(path.join(s.dir, 'none.wav')), 'not found');
  assert.equal(await ask(path.join(s.dir, 'folder.wav')), 'not a file');
  for (const loadId of [0, -1, 1.5, 2 ** 32, '1', null]) assert.equal(await ask(wav, loadId), 'invalid loadId', String(loadId));
  assert.equal((await s.load(undefined)).error, 'unsupported');
  assert.deepEqual(s.sent(), []);
});

test('a link named like a track does not open something else', { skip }, async (t) => {
  const s = await session(t);
  await s.connect();
  const target = path.join(s.dir, 'private');
  fs.mkdirSync(target);
  for (const name of ['link.wav', 'link.mp3']) {
    try {
      fs.symlinkSync(target, path.join(s.dir, name), 'junction');
    } catch (e) {
      t.skip(`no link can be made here (${e.code})`);
      return;
    }
    assert.equal((await s.load({ loadId: 1, path: path.join(s.dir, name) })).error, 'invalid target', name);
  }
  assert.deepEqual(s.sent(), []);
});

test('a separated set: four files, three streams, or nothing', { skip }, async (t) => {
  const s = await session(t);
  await s.connect();
  const paths = ['vocals', 'drums', 'bass', 'other'].map((n) => s.file(`${n}.wav`));
  const request = { kind: 'stems', loadIds: [5, 6, 7], epoch: 1, paths, track: 4, lag: null, begun: false };
  assert.deepEqual(await s.load({ ...request, path: paths[0], bands: true }), { ok: true });
  assert.deepEqual(s.sent(), [request]);
  const refused = async (change) => (await s.load({ ...request, ...change })).error;
  assert.equal(await refused({ paths: paths.slice(1) }), 'unsupported');
  assert.equal(await refused({ paths: null }), 'unsupported');
  assert.equal(await refused({ paths: [...paths.slice(0, 3), path.join(s.dir, 'x.m4a')] }), 'unsupported');
  assert.equal(await refused({ paths: [...paths.slice(0, 3), path.join(s.dir, 'none.wav')] }), 'not found');
  assert.equal(await refused({ loadIds: [5, 6] }), 'invalid loadId');
  assert.equal(await refused({ loadIds: [5, 6, 0] }), 'invalid loadId');
  assert.equal(s.sent().length, 1);
});

test('only the main frame of the main window is listened to', { skip }, async (t) => {
  const s = await session(t);
  await s.connect();
  const request = { loadId: 1, path: s.file('a.wav') };
  for (const e of [{ sender: {}, senderFrame: s.wc.mainFrame }, { sender: s.wc, senderFrame: {} }, { sender: s.wc, senderFrame: null }]) {
    assert.deepEqual(await s.load(request, e), { ok: false, error: 'not the main frame' });
  }
  assert.deepEqual(s.sent(), []);
});

test('the library: one analyser process for all the files, several at once, answers in any order', { skip }, async (t) => {
  const s = await session(t);
  const [a, b] = ['a.mp3', 'b.flac'].map(s.file);
  const first = s.analyse({ path: a, columns: 150, tempo: 1, range: [85, 170], maxSeconds: 1800, extra: 'x' });
  const second = s.analyse({ path: b, key: true });
  await until(() => s.analysers()[0]?.messages.length === 2);
  assert.equal(s.analysers().length, 1);
  const [child] = s.analysers();
  const [m1, m2] = child.messages.toSorted((x, y) => x.job.path.localeCompare(y.job.path));
  assert.deepEqual(m1, { id: m1.id, modulePath: s.modulePath, job: { path: a, columns: 150, tempo: true, key: false, range: [85, 170], maxSeconds: 1800 } });
  assert.deepEqual(m2.job, { path: b, columns: undefined, tempo: false, key: true, range: undefined, maxSeconds: undefined });
  child.emit('message', { id: m2.id, result: { ok: true, duration: 2 } });
  child.emit('message', { id: 99, result: { ok: true } });
  child.emit('message', { id: m1.id, result: { ok: false, error: 'io' } });
  assert.deepEqual(await Promise.all([first, second]), [{ ok: false, error: 'io' }, { ok: true, duration: 2 }]);
});

test('the library: only a local file of these formats, for the main frame, is analysed', { skip }, async (t) => {
  const s = await session(t);
  const wav = s.file('a.wav');
  fs.mkdirSync(path.join(s.dir, 'folder.wav'));
  const refused = async (p, e) => (await s.analyse({ path: p }, e)).error;
  for (const p of [s.file('a.m4a'), 'a.wav', `\\server\share\a.wav`, `${wav}:x.wav`, null]) assert.equal(await refused(p), 'unsupported', String(p));
  assert.equal(await refused(path.join(s.dir, 'none.wav')), 'not found');
  assert.equal(await refused(path.join(s.dir, 'folder.wav')), 'not a file');
  assert.equal(await refused(wav, { sender: s.wc, senderFrame: {} }), 'not the main frame');
  assert.equal((await s.analyse(undefined)).error, 'unsupported');
  assert.deepEqual(s.analysers(), []);
  const without = await session(t, { modulePath: path.join(s.dir, 'missing.node') });
  assert.equal((await without.analyse({ path: wav })).error, 'unsupported');
  assert.deepEqual(without.analysers(), []);
});

test('the library: a file that brings the analyser down, or never ends, does not stop the next ones', { skip }, async (t) => {
  const s = await session(t, { analyserTimeoutMs: 40 });
  const [a, b, c] = ['a.wav', 'b.wav', 'c.wav'].map(s.file);
  const both = [s.analyse({ path: a }), s.analyse({ path: b })];
  await until(() => s.analysers()[0]?.messages.length === 2);
  s.analysers()[0].emit('exit', 5);
  for (const r of await Promise.all(both)) assert.deepEqual(r, { ok: false, error: 'crashed', code: 5 });
  const hung = await s.analyse({ path: a });
  assert.equal(hung.error, 'crashed');
  assert.deepEqual([s.analysers().length, s.analysers()[1].killed], [2, true]);
  const third = s.analyse({ path: c });
  await until(() => s.analysers()[2]?.messages.length === 1);
  s.analysers()[2].emit('message', { id: s.analysers()[2].messages[0].id, result: { ok: true } });
  assert.deepEqual(await third, { ok: true });
});

test('the library: the analyser is closed once idle, and when OpenMix quits', { skip }, async (t) => {
  const s = await session(t, { analyserIdleMs: 30 });
  const wav = s.file('a.wav');
  const answer = async () => {
    const n = s.analysers().length;
    const p = s.analyse({ path: wav });
    await until(() => s.analysers().length > n && s.analysers().at(-1).messages.length);
    const child = s.analysers().at(-1);
    child.emit('message', { id: child.messages[0].id, result: { ok: true } });
    await p;
    return child;
  };
  const child = await answer();
  assert.equal(child.killed, false);
  await until(() => child.killed);
  const running = s.analyse({ path: wav });
  await until(() => s.analysers().length === 2 && s.analysers()[1].messages.length);
  let prevented = false;
  s.app.emit('will-quit', { preventDefault: () => { prevented = true; } });
  assert.deepEqual([s.analysers()[1].killed, prevented], [true, false], 'nothing to wait for');
  assert.equal((await running).error, 'crashed');
});
