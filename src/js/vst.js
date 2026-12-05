// VST3 plugins on the decks — page side.
//
//   page (this file) ── messages ──▶ vst-worker.js (Node) ──▶ native host
//        │                                                    ▲
//        └── AudioWorkletNode 'vst-insert' ◀── shared ring ───┘
//
// One insert slot per deck. The chosen plugin and its settings are saved
// per deck and reloaded at the next launch.
//
// Crash guards:
//  - a plugin that was being loaded (or asked for its settings, or for its
//    editor) when OpenMix last stopped unexpectedly is not reloaded
//    automatically;
//  - plugins are only scanned when the user asks (Scan / Add folder), one
//    file at a time; a file that crashed a scan is skipped by the next scans
//    until it changes (update, reinstall);
//  - a plugin that crashes while it is restored at launch is removed from
//    its deck, not restored again, and reported (restoreCrashed);
//  - a plugin that crashes or hangs while playing is switched off by the
//    native host and never called again: its deck plays dry, with the same
//    latency, so it stays in sync (not even restored by init() + restore()
//    after shutdown(): it comes back at the next launch);
//  - if OpenMix ever stops while the native host itself starts, the next
//    launch goes without VST3 once.
// Every call to the worker has a time-out, so a plugin that hangs can never
// leave the page waiting. A plugin whose own window waits for the user
// (licence, activation, "locate the samples"…) is not hung: the worker says
// so about once a second, the call waits for it and onDialog is told. A
// deck the host was too busy to restore (a plugin window of the page before
// a reload still waiting for the user) is restored once it answers.

const FRAMES = 128;   // Web Audio render quantum
const BLOCKS = 32;    // ring size (blocks)
const HDR_INTS = 16;
const H_FRAMES = 4;
const H_BLOCKS = 5;
const H_CH = 6;
const H_BPM = 8;
const SAVE_KEY = (i) => `vstSlot${i}`;
const LOADING_KEY = 'vstLoading';   // { deck, path, op } while a risky call runs
const LIST_KEY = 'vstPlugins';
const SCANNING_KEY = 'vstScanning'; // plugin file being scanned
const SKIP_KEY = 'vstScanSkip';     // { path: { mtime, at } } files that crashed a scan
const INIT_KEY = 'vstStarting';     // while the native host starts
// Plugin settings bigger than this are not kept: localStorage (about 5
// million characters for the whole app) must stay usable for everything
// else. Such a plugin comes back with its default settings.
const MAX_STATE_CHARS = 512 * 1024;
// Time-outs (ms). The native host has its own, a little shorter, which
// normally answer first: these only catch a worker that stopped answering
// (each word from the worker that it still waits starts them again).
const SCAN_NATIVE_MS = 30000;
const T = { init: 20000, load: 75000, editor: 35000, scan: SCAN_NATIVE_MS + 5000, state: 15000, short: 12000 };

const readJson = (k, def) => {
  try { return JSON.parse(localStorage.getItem(k)) ?? def; } catch { return def; }
};
// false = not saved (storage full or unavailable)
const writeJson = (k, v) => {
  try {
    if (v == null) localStorage.removeItem(k);
    else localStorage.setItem(k, JSON.stringify(v));
    return true;
  } catch (err) {
    console.warn(`[vst] could not save ${k}: ${(err && err.name) || err}`);
    return false;
  }
};

// "Foo.vst3" path → "Foo"
const pluginFileName = (p) => String(p).split(/[\\/]/).pop().replace(/\.vst3$/i, '');
// First line of an error, without file paths (it is shown in the interface)
const shortError = (err) =>
  String((err && err.message) || err).split(/\r?\n/)[0].replace(/(?:\\\\\?\\)?[A-Za-z]:[\\/][^\s"']*/g, '…').trim() || 'unavailable';
const codedError = (message, code) => Object.assign(new Error(message), { code });

export class VstHost {
  // opts.slotBase: first native slot used (a second host — tests — must not
  // share the decks' slots); opts.persist: false = never touch the saved
  // slots; opts.timeouts: shorter page time-outs (tests)
  constructor(engine, opts = {}) {
    this.engine = engine;
    this.slotBase = opts.slotBase || 0;
    this.persist = opts.persist !== false;
    this.T = { ...T, ...(opts.timeouts || {}) };
    this.available = false;
    this.error = null;       // why VST3 is unavailable (text)
    this.errorCode = null;   // 'startup_crash' when skipped once after a crash
    this.plugins = readJson(LIST_KEY, []);
    this.slots = engine.decks.map(() => null); // { plugin, node, latency, mix, crashed }
    this._seq = 0;
    this._queue = [];       // calls waiting for the worker (one runs at a time)
    this._busy = null;      // the call the worker is running
    this.stuck = false;     // the worker stopped answering: calls fail at once
    this._startup = false;  // between init() and restore(): see scan()
    this._tick = 0;
    this._sabs = engine.decks.map(() => null);
    this.scanSkipped = [];  // [{ path, name, reason: 'crashed' | 'timeout' }] last scan
    this._unloadLater = new Set(); // decks whose native unload was refused (busy)
    this._restoreLater = new Map(); // deck → its slot then: restore() found the host too busy
    this.lastSaveError = null; // 'too_large' | 'storage' | null
    // plugin that crashed OpenMix last time (not reloaded): its name
    this.lastCrash = null;
    // plugins that crashed (caught) while restore() reloaded them: removed
    // from their deck. [{ deck, name }]
    this.restoreCrashed = [];
    // optional app hook: (deckIdx, pluginName, 'crashed' | 'hung') when a
    // plugin was switched off
    this.onCrash = null;
    // optional app hook: (deckIdx, pluginName, open) when a plugin's own
    // window starts / stops waiting for the user (its licence or activation
    // dialog…); meanwhile the other VST actions wait. deckIdx is null for a
    // scan, and both deckIdx and the name are unknown (null, '') when the
    // window holding the call back is another plugin's (one the user opened
    // from its editor…). this.dialog = { deck, name } while it is open.
    this.onDialog = null;
    this.dialog = null;
    // optional app hook: (deckIdx, result) when a deck restore() could not
    // restore at once (host busy) was restored later: result = load()'s,
    // code 'crashed' when the plugin crashed (also in restoreCrashed)
    this.onRestore = null;
  }

  async init() {
    try {
      const info = await window.api.vstInfo();
      if (!info || !info.available) {
        this.error = (info && info.reason) || 'unavailable';
        return false;
      }
      if (typeof SharedArrayBuffer === 'undefined') {
        this.error = 'SharedArrayBuffer disabled';
        return false;
      }
      // OpenMix stopped while the native host was starting: this launch
      // goes without VST3 (so it can be switched off in ⚙); the next one
      // tries again
      if (this.persist && readJson(INIT_KEY, null)) {
        writeJson(INIT_KEY, null);
        this.error = 'skipped once after a crash at startup';
        this.errorCode = 'startup_crash';
        return false;
      }
      this.info = info;
      this.worker = new Worker(new URL('./vst-worker.js', import.meta.url));
      this.worker.onmessage = (e) => this._onReply(e.data);
      this.worker.onerror = (e) => this._onWorkerError(e);
      if (this.persist) {
        // a normal unload (close, reload) is not a crash: a plugin call
        // still running then must not be blamed at the next launch
        window.addEventListener('pagehide', () => {
          if (this._busy && this._busy.mark) writeJson(this._busy.mark.key, null);
        });
      }
      // (owner: OpenMix's window, enabled again by the native host if a
      // plugin dialog modal to it crashes)
      await this._call('init', { modulePath: info.modulePath, sampleRate: this.engine.ctx.sampleRate, blockSize: FRAMES, owner: info.owner || null },
        this.T.init, this.persist ? { key: INIT_KEY, value: Date.now() } : null);
      await this.engine.ctx.audioWorklet.addModule(new URL('./vst-worklet.js', import.meta.url));
      // Blocks to wait for: the sound card's callback (bursts of blocks) + margin
      const cb = Math.ceil(((this.engine.ctx.baseLatency || 0.01) * this.engine.ctx.sampleRate) / FRAMES);
      this.latencyBlocks = Math.max(4, Math.min(16, cb + 2));
      this.available = true;
      this._recoverScanCrash();
      // app.js asks for a scan right after init() while the plugin list is
      // empty. Scanning runs every plugin's code, so it only happens when
      // the user asks for it: that first request gets the cached list.
      this._startup = this.persist;
      // tempo of each deck for tempo-synced plugins (delays, LFOs…) + a
      // look every second for plugins that crashed or hang
      this._bpmTimer = setInterval(() => this._onTick(), 200);
      return true;
    } catch (err) {
      console.warn('[vst] host unavailable:', err);
      this.error = shortError(err);
      this.available = false;
      if (this.worker) {
        try { this.worker.terminate(); } catch { /* already gone */ }
        this.worker = null;
      }
      return false;
    }
  }

  // One call at a time; its time-out starts when the worker gets it.
  // mark = { key, value }: localStorage crash marker kept while it runs.
  // about = { deck, name }: the plugin it is for (onDialog)
  _call(cmd, args, ms = this.T.short, mark = null, about = null) {
    if (!this.worker) return Promise.reject(codedError('VST host not started', 'stopped'));
    if (this.stuck) return Promise.reject(codedError('the VST host is not responding', 'busy'));
    return new Promise((resolve, reject) => {
      this._queue.push({ cmd, args, ms, mark, about, resolve, reject });
      this._pump();
    });
  }

  _pump() {
    if (this._busy || !this._queue.length || !this.worker) return;
    const c = this._queue.shift();
    c.id = ++this._seq;
    this._busy = c;
    if (c.mark) writeJson(c.mark.key, c.mark.value);
    c.timer = setTimeout(() => this._onTimeout(c), c.ms);
    this.worker.postMessage({ id: c.id, cmd: c.cmd, args: c.args });
  }

  _onTimeout(c) {
    if (this._busy !== c) return;
    // the worker is stuck in this call: nothing more is queued behind it
    // (the crash marker stays until it answers)
    c.timedOut = true;
    this.stuck = true;
    c.reject(codedError('the VST host is not responding', 'timeout'));
    for (const q of this._queue.splice(0)) q.reject(codedError('the VST host is not responding', 'busy'));
  }

  // the worker script itself failed (cannot load…): no reply will come
  _onWorkerError(e) {
    const c = this._busy;
    if (!c || c.timedOut) return;
    clearTimeout(c.timer);
    this._busy = null;
    if (c.mark) writeJson(c.mark.key, null);
    if (c.dialog) this._setDialog(c, false);
    c.reject(new Error((e && e.message) || 'VST worker error'));
    this._pump();
  }

  _onReply(d) {
    const c = this._busy;
    if (!c || d.id !== c.id) return;
    if (d.wait) {
      // still running (the native host waits, maybe for a plugin window
      // that waits for the user): the worker is alive, the time-out starts again
      if (c.timedOut) return;
      clearTimeout(c.timer);
      c.timer = setTimeout(() => this._onTimeout(c), c.ms);
      // a plugin window opened or closed (own: this call's plugin's, its
      // code is the one running; else the call is queued behind it)
      const open = !!d.wait.dialog;
      const own = open && !!d.wait.running;
      if (open !== !!c.dialog || own !== !!c.dialogOwn) this._setDialog(c, open, own);
      return;
    }
    clearTimeout(c.timer);
    this._busy = null;
    if (c.mark) writeJson(c.mark.key, null);
    if (c.dialog) this._setDialog(c, false);
    if (c.timedOut) {
      // it answers again; a plugin the page gave up on is not left loaded
      this.stuck = false;
      if (c.cmd === 'load' && d.ok && d.res && (d.res.ok || d.res.loaded)) this._unloadNative(c.args.slot - this.slotBase);
    } else if (d.ok) {
      c.resolve(d.res);
    } else {
      c.reject(codedError(d.error, d.code));
    }
    this._pump();
  }

  // A plugin's own window waits for the user while this call runs, or
  // stopped waiting: onDialog(deckIdx, pluginName, open). The plugin is
  // only named when the window is this call's own plugin's; a closing
  // window is named as it was when it opened. (Called again with open =
  // true when the window waiting becomes this call's own.)
  _setDialog(c, open, own = false) {
    if (open) {
      const about = own ? c.about : null;
      c.dialogInfo = {
        deck: about && Number.isInteger(about.deck) ? about.deck : null,
        name: (about && about.name) || ''
      };
    }
    const { deck, name } = c.dialogInfo || { deck: null, name: '' };
    c.dialog = open;
    c.dialogOwn = open && own;
    this.dialog = open ? { deck, name } : null;
    if (typeof this.onDialog === 'function') {
      try { this.onDialog(deck, name, open); } catch { /* app hook */ }
    }
  }

  // The worker is gone (shutdown): every call still waiting fails, so a new
  // init() starts from a clean queue
  _failAll(err) {
    const c = this._busy;
    this._busy = null;
    if (c) {
      clearTimeout(c.timer);
      if (c.mark) writeJson(c.mark.key, null);
      if (c.dialog) this._setDialog(c, false);
      if (!c.timedOut) c.reject(err);
    }
    for (const q of this._queue.splice(0)) q.reject(err);
    this.stuck = false;
  }

  // Lists the installed VST3 plugins (cached; scanned when the user asks)
  async scan() {
    if (!this.available) return [];
    if (this._startup) return this.plugins; // (see init())
    if (!this._scanning) this._scanning = this._scanAll().finally(() => { this._scanning = null; });
    return this._scanning;
  }

  async _scanAll() {
    const files = await window.api.vstListFiles();
    const skip = (this.persist && readJson(SKIP_KEY, {})) || {};
    for (const p of Object.keys(skip)) if (!files.includes(p)) delete skip[p];
    const found = [];
    const skipped = [];
    let complete = true;
    this.scanProgress = { done: 0, total: files.length };
    for (const path of files) {
      const prev = skip[path];
      let r;
      try {
        // (a licence or nag dialog of the plugin while it is read: the scan
        // waits for it, onDialog names the file)
        r = await this._call('scanOne', { path, timeout: SCAN_NATIVE_MS, skipMtime: prev ? (prev.mtime ?? 'any') : null },
          this.T.scan, this.persist ? { key: SCANNING_KEY, value: path } : null, { deck: null, name: pluginFileName(path) });
      } catch {
        // the worker stopped answering: this scan ends with what it found
        skipped.push({ path, name: pluginFileName(path), reason: 'timeout' });
        complete = false;
        break;
      }
      this.scanProgress.done++;
      if (r.skipped) {
        if (prev && prev.mtime == null) prev.mtime = r.mtime;
        skipped.push({ path, name: pluginFileName(path), reason: 'crashed' });
        continue;
      }
      if (r.crashed) {
        skip[path] = { mtime: r.mtime || null, at: Date.now() };
        if (this.persist) writeJson(SKIP_KEY, skip);
        skipped.push({ path, name: pluginFileName(path), reason: 'crashed' });
        continue;
      }
      delete skip[path]; // (changed since it crashed, and fine now)
      if (r.timedOut) {
        // skipped this time only: slow plugins get another chance next scan
        skipped.push({ path, name: pluginFileName(path), reason: 'timeout' });
        continue;
      }
      found.push(...(r.plugins || []));
    }
    found.sort((a, b) => a.name.localeCompare(b.name));
    this.scanSkipped = skipped;
    if (this.persist) writeJson(SKIP_KEY, skip);
    // an interrupted scan does not replace a complete list with a shorter one
    if (complete || found.length >= this.plugins.length) {
      this.plugins = found;
      if (this.persist) writeJson(LIST_KEY, found);
    }
    return this.plugins;
  }

  // A scan that crashed OpenMix last time: that file is skipped from now on
  // (until it changes) and reported like a plugin that crashed while loading
  _recoverScanCrash() {
    if (!this.persist) return;
    const path = readJson(SCANNING_KEY, null);
    if (typeof path !== 'string') return;
    writeJson(SCANNING_KEY, null);
    const skip = readJson(SKIP_KEY, {}) || {};
    skip[path] = { mtime: null, at: Date.now() };
    writeJson(SKIP_KEY, skip);
    this.lastCrash = pluginFileName(path);
  }

  _ring(slot) {
    if (this._sabs[slot]) return this._sabs[slot];
    const bytes = (HDR_INTS + BLOCKS * 2 * FRAMES * 2) * 4;
    const sab = new SharedArrayBuffer(bytes);
    const hdr = new Int32Array(sab, 0, HDR_INTS);
    hdr[H_FRAMES] = FRAMES;
    hdr[H_BLOCKS] = BLOCKS;
    hdr[H_CH] = 2;
    const ring = { sab, fhdr: new Float32Array(sab, 0, HDR_INTS), hdr, attached: false };
    this._sabs[slot] = ring;
    return ring;
  }

  // Crash marker for a call that runs plugin code on this deck
  _mark(deckIdx, path, op) {
    return this.persist ? { key: LOADING_KEY, value: { deck: deckIdx, path, op } } : null;
  }

  // Loads a plugin on a deck (replaces the previous one). state = saved settings (base64)
  load(deckIdx, plugin, state) {
    this._restoreLater.delete(deckIdx); // (chosen now: no late restore over it)
    return this._load(deckIdx, plugin, state);
  }

  async _load(deckIdx, plugin, state) {
    if (!this.available) return { ok: false, error: this.error || 'unavailable', code: 'stopped' };
    const ring = this._ring(deckIdx);
    if (!ring.attached) {
      await this._call('attach', { slot: this.slotBase + deckIdx, sab: ring.sab });
      ring.attached = true;
    }
    const r = await this._call('load', { slot: this.slotBase + deckIdx, path: plugin.path, uid: plugin.uid, state: state || null },
      this.T.load, this._mark(deckIdx, plugin.path, 'load'), { deck: deckIdx, name: plugin.name });
    if (!r.ok) {
      // refused before anything changed (another plugin is not responding,
      // its dialog is open…): the deck keeps what it has
      if (r.code === 'busy' && !r.loaded) return r;
      await this.unload(deckIdx, true);
      return r;
    }
    this._unloadLater.delete(deckIdx); // (the native host replaced it)
    const deck = this.engine.decks[deckIdx];
    let slot = this.slots[deckIdx];
    if (!slot || !slot.node) {
      const node = new AudioWorkletNode(this.engine.ctx, 'vst-insert', {
        numberOfInputs: 1,
        numberOfOutputs: 1,
        outputChannelCount: [2],
        channelCount: 2,
        channelCountMode: 'explicit',
        processorOptions: { sab: ring.sab, frames: FRAMES, blocks: BLOCKS, latencyBlocks: this.latencyBlocks }
      });
      slot = { node, mix: 1 };
    }
    if (slot.crashed) {
      // the previous plugin crashed (switched to dry): the new one plays
      slot.mix = slot.mixBeforeCrash ?? 1;
      delete slot.crashed;
      delete slot.mixBeforeCrash;
    }
    slot.plugin = { path: plugin.path, uid: plugin.uid, name: r.name || plugin.name, vendor: plugin.vendor || '' };
    slot.pluginLatency = r.latency || 0;
    slot.latency = (this.latencyBlocks * FRAMES + slot.pluginLatency) / this.engine.ctx.sampleRate;
    this.slots[deckIdx] = slot;
    slot.node.parameters.get('mix').value = slot.mix;
    deck.setInsert(slot.node, slot.latency);
    this._pushBpm();
    this.save(deckIdx);
    return { ok: true, name: slot.plugin.name, latency: slot.latency };
  }

  async unload(deckIdx, quiet) {
    this._restoreLater.delete(deckIdx);
    const slot = this.slots[deckIdx];
    if (slot && slot.node) {
      this.engine.decks[deckIdx].setInsert(null, 0);
      try { slot.node.disconnect(); } catch { /* not connected */ }
    }
    this.slots[deckIdx] = null;
    if (this.available) await this._unloadNative(deckIdx, slot && slot.plugin && slot.plugin.name);
    if (!quiet && this.persist) writeJson(SAVE_KEY(deckIdx), null);
  }

  // Unloads the deck's plugin in the native host (a crashed plugin is not
  // called: the host just lets it go). Refused while a plugin does not
  // respond: tried again every second, so the plugin does not stay loaded
  // behind the page's back.
  async _unloadNative(deckIdx, name) {
    try {
      await this._call('unload', { slot: this.slotBase + deckIdx }, this.T.short, null, { deck: deckIdx, name: name || '' });
      this._unloadLater.delete(deckIdx);
    } catch (err) {
      if (err && (err.code === 'busy' || err.code === 'timeout')) this._unloadLater.add(deckIdx);
      else this._unloadLater.delete(deckIdx);
    }
  }

  openEditor(deckIdx) {
    const slot = this.slots[deckIdx];
    if (!slot) return Promise.resolve({ ok: false, error: 'no plugin loaded', code: 'no_plugin' });
    if (slot.crashed) return Promise.resolve({ ok: false, error: 'the plugin crashed', code: 'crashed' });
    return this._call('openEditor', { slot: this.slotBase + deckIdx, owner: this.info.owner || null }, this.T.editor,
      this._mark(deckIdx, slot.plugin.path, 'editor'), { deck: deckIdx, name: slot.plugin.name }).then((r) => {
      if (r && !r.ok && r.code === 'crashed') this._onPluginCrash(deckIdx, 'crashed');
      return r;
    });
  }

  // Dry/wet: 0 = bypass (the latency stays, so the sync never moves)
  setMix(deckIdx, mix) {
    const slot = this.slots[deckIdx];
    if (!slot || slot.crashed) return;
    slot.mix = Math.max(0, Math.min(1, mix));
    slot.node.parameters.get('mix').setTargetAtTime(slot.mix, this.engine.ctx.currentTime, 0.01);
    this.save(deckIdx, true);
  }

  // Saves the plugin + its settings for this deck (state read from the plugin).
  // false = not everything could be saved (see lastSaveError)
  async save(deckIdx, quick) {
    const slot = this.slots[deckIdx];
    if (!slot || !this.persist) return true;
    if (slot.crashed) return true; // its last saved settings are kept
    const prev = readJson(SAVE_KEY(deckIdx), null);
    // never another plugin's settings
    const same = prev && prev.plugin && prev.plugin.path === slot.plugin.path && prev.plugin.uid === slot.plugin.uid;
    let state = same ? prev.state || null : null;
    let tooLarge = same && !!prev.stateTooLarge;
    if (!quick) {
      try {
        const s = await this._call('getState', { slot: this.slotBase + deckIdx }, this.T.state,
          this._mark(deckIdx, slot.plugin.path, 'getState'), { deck: deckIdx, name: slot.plugin.name });
        tooLarge = !!s && s.length > MAX_STATE_CHARS;
        state = tooLarge ? null : s;
      } catch (err) {
        if (err && err.code === 'crashed') this._onPluginCrash(deckIdx, 'crashed');
        // otherwise: keeps the previous settings
      }
      if (this.slots[deckIdx] !== slot) return false; // replaced meanwhile
      if (slot.crashed) return true;
    }
    const entry = { plugin: slot.plugin, mix: slot.mix, state };
    if (tooLarge) entry.stateTooLarge = true;
    if (writeJson(SAVE_KEY(deckIdx), entry)) {
      this.lastSaveError = tooLarge ? 'too_large' : null;
      return !tooLarge;
    }
    // storage full: at least the plugin and its dry/wet come back
    writeJson(SAVE_KEY(deckIdx), { plugin: slot.plugin, mix: slot.mix, state: null });
    this.lastSaveError = 'storage';
    return false;
  }

  // (a save still running — a plugin window waiting for the user… — is not
  // started a second time)
  saveAll() {
    if (!this._savingAll) {
      this._savingAll = Promise.all(this.slots.map((s, i) => (s && !s.crashed ? this.save(i) : null)))
        .finally(() => { this._savingAll = null; });
    }
    return this._savingAll;
  }

  // Reloads the plugins saved per deck. Skips one that crashed OpenMix
  // (lastCrash), and, when it runs again after shutdown(), one that crashed
  // or hung earlier in this session (its deck stays dry until the next
  // launch: it is never called again in this process).
  async restore() {
    this._startup = false;
    this._restoreLater.clear();
    this.restoreCrashed = [];
    if (!this.available || !this.persist) return;
    const crashed = readJson(LOADING_KEY, null);
    writeJson(LOADING_KEY, null);
    for (let i = 0; i < this.slots.length; i++) {
      const saved = readJson(SAVE_KEY(i), null);
      if (!saved || !saved.plugin) continue;
      if (crashed && crashed.deck === i && crashed.path === saved.plugin.path) {
        this.lastCrash = saved.plugin.name;
        writeJson(SAVE_KEY(i), null);
        continue;
      }
      if (this.slots[i] && this.slots[i].crashed) continue;
      await this._restoreDeck(i, saved);
    }
  }

  // One deck of restore(). late: tried again after the host was busy
  async _restoreDeck(i, saved, late = false) {
    const r = await this._load(i, saved.plugin, saved.state)
      .catch((e) => ({ ok: false, error: String((e && e.message) || e), code: e && e.code }));
    if (!r.ok && r.code === 'busy') {
      // the host is busy (a plugin window — from before a reload — waits
      // for the user): tried again once a second until it answers, unless
      // the deck changes meanwhile
      this._restoreLater.set(i, this.slots[i] || null);
      return r;
    }
    this._restoreLater.delete(i);
    if (r.ok && saved.mix != null) this.setMix(i, saved.mix);
    if (!r.ok && r.code === 'crashed') {
      // it crashed while loading (caught): removed from its deck, not tried
      // again at every launch (a time-out is: the next launch retries)
      this.restoreCrashed.push({ deck: i, name: saved.plugin.name });
      writeJson(SAVE_KEY(i), null);
    }
    if (late && typeof this.onRestore === 'function') {
      try { this.onRestore(i, r); } catch { /* app hook */ }
    }
    return r;
  }

  // Before the page goes away (language change, restart…): saves the
  // plugins' settings, then unloads them. Without it the native host frees
  // them itself when the worker ends, without saving the last edits. The
  // inserts stay on the decks and play dry; init() then restore() bring the
  // plugins back if the page stays after all.
  async shutdown(ms = 3000) {
    clearInterval(this._bpmTimer);
    this._bpmTimer = null;
    if (!this.available) return;
    const within = (p) => Promise.race([p, new Promise((resolve) => setTimeout(resolve, ms))]);
    await within(this.saveAll().catch(() => {}));
    await within(this._call('shutdown', {}, ms).catch(() => {}));
    this.available = false;
    try { this.worker.terminate(); } catch { /* already gone */ }
    this.worker = null;
    this._failAll(codedError('VST host not started', 'stopped'));
    this._unloadLater.clear();
    this._restoreLater.clear();
    // (the native host let go of the rings: attached again by the next load)
    for (const ring of this._sabs) if (ring) ring.attached = false;
  }

  status(deckIdx) {
    return this._call('status', { slot: this.slotBase + deckIdx });
  }

  // blocks the plugin delivered too late (the dry sound was played instead)
  underruns(deckIdx) {
    const ring = this._sabs[deckIdx];
    return ring ? Atomics.load(ring.hdr, 3) : 0;
  }

  _onTick() {
    this._pushBpm();
    // once a second, when the worker is idle: unloads the native host
    // refused, restores it was too busy for, then: has a plugin crashed or hung?
    if (++this._tick % 5 || this._busy || this._queue.length || this.stuck) return;
    for (const i of this._unloadLater) {
      if (this.slots[i]) {
        this._unloadLater.delete(i); // another plugin replaced it since
      } else {
        this._unloadNative(i);
        return;
      }
    }
    for (const [i, slot] of this._restoreLater) {
      const saved = this.slots[i] === slot ? readJson(SAVE_KEY(i), null) : null;
      if (!saved || !saved.plugin) {
        this._restoreLater.delete(i); // another plugin there, or removed, since
        continue;
      }
      this._restoreDeck(i, saved, true);
      return;
    }
    const decks = [];
    this.slots.forEach((s, i) => { if (s && !s.crashed) decks.push(i); });
    if (!decks.length) return;
    this._call('statuses', { slots: decks.map((i) => this.slotBase + i) }).then((list) => {
      list.forEach((st, j) => {
        if (st && (st.crashed || st.hung)) this._onPluginCrash(decks[j], st.crashed ? 'crashed' : 'hung');
      });
    }).catch(() => {});
  }

  // The native host switched the plugin off and never calls it again. The
  // worklet already plays the dry sound with the same latency, so the deck
  // keeps its sync; the insert stays in place (removing it while the deck
  // plays would make it jump) and shows as bypassed. Its last saved
  // settings are kept for the next launch.
  _onPluginCrash(deckIdx, why) {
    const slot = this.slots[deckIdx];
    if (!slot || slot.crashed) return;
    slot.crashed = why;
    slot.mixBeforeCrash = slot.mix;
    slot.mix = 0;
    try { slot.node.parameters.get('mix').setTargetAtTime(0, this.engine.ctx.currentTime, 0.01); } catch { /* node gone */ }
    console.warn(`[vst] ${slot.plugin.name} on deck ${deckIdx + 1} ${why}: switched off`);
    if (typeof this.onCrash === 'function') {
      try { this.onCrash(deckIdx, slot.plugin.name, why); } catch { /* app hook */ }
    }
  }

  _pushBpm() {
    this.slots.forEach((slot, i) => {
      if (!slot) return;
      const d = this.engine.decks[i];
      const ring = this._sabs[i];
      if (!ring) return;
      ring.fhdr[H_BPM] = d.bpm ? d.bpm * (d.tempo || 1) : 0;
    });
  }
}
