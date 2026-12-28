// OpenMix native engine, renderer proxy (owner: jsproxy, native/engine/SPEC.md §7.5):
// what the engine decodes from files by itself. One decode in the engine
// process gives the sound, the waveform, the colour bands, the beat grid and
// the key: no sample goes through the renderer any more (a 6 min track used to
// cost it a decode, 130 MB and the copy of all its chunks).
//
//   deck.openFile({ path, tempo, key, range, imported })
//     -> a TrackFile once the engine has opened the file: `buffer` (the facts
//        of an AudioBuffer, without samples) goes to deck.loadTrack at once,
//        `peaks` and `analysis` follow when the engine has them;
//     -> null when the engine does not read this file: the caller decodes it
//        with Chromium, as before.
//   deck.openStems({ vocals, drums, bass, other })
//     -> the separated stems of the loaded track on the deck (StemFiles): the
//        engine reads the four files, merges bass and other (INST) and moves
//        them onto the timeline of the track.
//
// The page names loadIds and paths to the main process, which checks the
// paths (§15.6); everything else comes back as engine events (file.open,
// pcm.done, file.wave, file.done, pcm.error). A file outlives its streams:
// after an engine restart, or a load the engine lost, the deck gets new
// streams of the same length and the same files are decoded into them.

export const OPEN_TIMEOUT_MS = 10000;
export const STEMS_TIMEOUT_MS = 30000;     // (read below normal priority, one set at a time)
export const WAVE_PPS = 400;
export const FINE_PPS = 4000;

// Arrays of a decoded file, in the order they are asked for (one per message)
const ARRAYS = ['top', 'bottom', 'low', 'mid', 'high', 'fineTop', 'fineBottom'];
const FINE = new Set(['fineTop', 'fineBottom']);
const STREAMS = ['vocals', 'drums', 'bass'];

function deferred() {
  let resolve;
  const promise = new Promise((r) => { resolve = r; });
  return { promise, resolve };
}

/** deck.buffer (or a stem) that only exists in the engine: an AudioBuffer's facts, no samples. */
export class FileBuffer {
  constructor(file, ev) {
    this.file = file;
    this.length = ev.frames;
    this.sampleRate = ev.sampleRate;
    this.duration = ev.frames / ev.sampleRate;
    this.numberOfChannels = Math.max(1, Math.min(2, ev.channels | 0));
    this.bitsPerSample = ev.bits | 0;
    this.format = ev.format === 'f32' ? 'f32' : 's16';
  }
}

export class TrackFile {
  constructor(files, { path, tempo = false, key = false, range = null, imported = null }) {
    this._files = files;
    this.path = path;
    this.want = { tempo: !!tempo, key: !!key, range, imported };
    this.buffer = null;                    // FileBuffer, once open
    this.stream = null;                    // its stream in the engine (pcm.js FileStream)
    this.error = null;                     // why the engine could not load it
    this._arrays = null;
    this._opened = deferred();
    this._peaks = deferred();
    this._analysis = deferred();
    this._left = { peaks: true, analysis: true };
    /** computeBandPeaks' result (waveform.js), or null when there is none. */
    this.peaks = this._peaks.promise;
    /** { tempo, key, imported } (null: not asked, or not found), or null when the load failed. */
    this.analysis = this._analysis.promise;
  }

  /** Resolves with this file once its stream exists in the engine, or null. */
  async open() {
    if (!await this._files._ready() || this.error) this._settle('unavailable');
    else this._files._startTrack(this);
    return await this._opened.promise ? this : null;
  }

  /** The stream deck.load will name: the first one, or a new one when that one is lost or used. */
  attach(deck) {
    let s = this.stream;
    if (!s || s.owner || s.sched !== this._files._e.pcm || s.state === 'error' || s.state === 'aborted') {
      s = this._files._startTrack(this, true);
    }
    s.owner = deck;
    return s;
  }

  /** Not wanted any more (another track was asked for); a deck's own track is left alone. */
  cancel() {
    const s = this.stream;
    if (s && s.owner) return;
    this._settle('cancelled');
    if (s) this._files.drop(s);
  }

  /** Its deck gave up on a stream that never ended: another track, or an unreadable file. */
  release() {
    this._files._byId.delete(this.stream.loadId);
    this._settle('released');
  }

  _onOpen(s, ev) {
    if (!this.buffer) this.buffer = new FileBuffer(this, ev);
    s.buffer = this.buffer;
    this._opened.resolve(true);
  }

  _onError(s, error) {
    // A deck may load the file again, and then get the rest of it (core.js _reloadTrack).
    if (!s.owner || !s.active) this._settle(error);
  }

  _gotPeaks(p) {
    this._left.peaks = false;
    this._arrays = null;
    this._peaks.resolve(p);
  }

  _gotAnalysis(a) {
    this._left.analysis = false;
    this._analysis.resolve(a);
  }

  /** Nothing more will come: whoever still waits is told so. */
  _settle(error) {
    this.error = this.error || error;
    this._opened.resolve(false);
    if (this._left.peaks) this._gotPeaks(null);
    if (this._left.analysis) this._gotAnalysis(null);
  }
}

export class StemFiles {
  constructor(files, { vocals, drums, bass, other }) {
    this._files = files;
    this.path = vocals;
    this.paths = [vocals, drums, bass, other];
    this.streams = null;                   // { vocals, drums, bass }: pcm.js FileStreams
    this.stems = null;                     // deck.stems, once complete (FileBuffers)
    this.lag = null;                       // frames they were moved by, measured the first time
    this.error = null;                     // why the engine could not load them
  }

  /** Resolves with true once the three streams are complete in the engine. */
  async open(deck) {
    if (!await this._files._ready() || !deck._loadId) this._settle('unavailable');
    if (this.error) return false;
    const { vocals, drums, bass } = this._files._startStems(this, deck._loadId);
    const states = await Promise.all([vocals.whenDone, drums.whenDone, bass.whenDone]);
    if (!states.every((state) => state === 'done')) this._settle('aborted');
    if (this.error) return false;
    this.stems = { vocals: vocals.buffer, drums: drums.buffer, bass: bass.buffer, other: null };
    return true;
  }

  /** The streams deck.stems will name: the first ones, or new ones when those are lost or used. */
  attach(deck) {
    let ss = this.streams;
    if (STREAMS.some((k) => ss[k].owner || !ss[k].complete || ss[k].sched !== this._files._e.pcm)) {
      ss = this._files._startStems(this, 0, true);
    }
    for (const k of STREAMS) ss[k].owner = deck;
    return ss;
  }

  /** Another track (or another set) was asked for before these were on the deck. */
  cancel() {
    this._settle('cancelled');
    if (this.streams) for (const k of STREAMS) this._files.drop(this.streams[k]);
  }

  _onOpen(s, ev) {
    this.lag = ev.lag || 0;
    if (!s.buffer) s.buffer = new FileBuffer(this, ev);
  }

  _onError(s, error) { this._settle(error); }

  _settle(error) { this.error = this.error || error; }
}

export class TrackFiles {
  constructor(engine) {
    this._e = engine;
    this._byId = new Map();                // loadId -> FileStream, until its last event
    this._heardAt = 0;                     // env.now() of the last event of a file
  }

  create(request) { return new TrackFile(this, request || {}); }
  createStems(paths) { return new StemFiles(this, paths || {}); }

  async _ready() {
    const e = this._e;
    if (e.status === 'connecting') await e.whenSettled;
    return e.status === 'native' && !!e._link && !e._link.closed && typeof e.env.omEngine?.loadFile === 'function';
  }

  /** Asks the engine to decode the file into a new stream (`again`: for a deck that loads it again). */
  _startTrack(file, again = false) {
    const s = this._e.pcm.startFile({ file });
    if (file.stream) this._byId.delete(file.stream.loadId);
    file.stream = s;
    file._arrays = null;
    if (again) s.buffer = file.buffer;
    const { tempo, key, range, imported } = file.want;
    const rest = file._left.analysis;
    this._ask([s], {
      loadId: s.loadId, path: file.path, kind: 'track',
      bands: file._left.peaks, tempo: rest && tempo, key: rest && key,
      ...(rest && range ? { range } : null), ...(rest && imported ? { imported } : null)
    }, again, OPEN_TIMEOUT_MS);
    return s;
  }

  /** The same for a separated set: three streams, aligned to the stream `track` the first time. */
  _startStems(set, track, again = false) {
    const streams = STREAMS.map(() => this._e.pcm.startFile({ file: set, kind: 'stem' }));
    const [vocals, drums, bass] = streams;
    set.streams = { vocals, drums, bass };
    if (again) for (const k of STREAMS) set.streams[k].buffer = set.stems[k];
    this._ask(streams, {
      kind: 'stems', loadIds: streams.map((s) => s.loadId), paths: set.paths, track, lag: again ? set.lag : null
    }, again, STEMS_TIMEOUT_MS);
    // (pcm.done is the last event of a stem)
    for (const s of streams) s.whenDone.then(() => this._byId.delete(s.loadId));
    return set.streams;
  }

  /**
   * Sends a request to the engine. A deck that loads a file again knows the
   * format already: the streams are made right away, so that deck.load (or
   * deck.stems) and the deck's state can follow at once.
   */
  _ask(streams, request, again, timeout) {
    const e = this._e;
    const failed = (error) => { for (const s of streams) this._failed(s, error); };
    const post = () => {
      Promise.resolve(e.env.omEngine.loadFile({ ...request, epoch: e._epoch, begun: again })).then(
        (r) => { if (!r || !r.ok) failed((r && r.error) || 'refused'); },
        (err) => failed(String((err && err.message) || err)));
    };
    for (const s of streams) this._byId.set(s.loadId, s);
    if (again) {
      Promise.all(streams.map((s) => e._link.request({
        cmd: 'pcm.begin', loadId: s.loadId, kind: s.kind, format: s.buffer.format, sourceChannels: 2,
        sampleRate: s.buffer.sampleRate, frames: s.buffer.length, headroom: 0, peak: 0
      }))).then((replies) => {
        const refused = replies.find((r) => !r.ok);
        if (refused) failed(refused.error || 'pcm.begin failed');
        else if (streams.every((s) => s.active)) post();
      });
    } else {
      post();
    }
    this._watch(streams[0], timeout);
  }

  /** The engine decodes a few files at a time: only a silence of all of them means a lost request. */
  _watch(s, timeout) {
    const env = this._e.env;
    const t0 = env.now();
    const check = () => {
      if (!s.active || s.opened) return;
      const busy = [...this._byId.values()].some((x) => x.opened && x.active);
      if (busy || env.now() - Math.max(t0, this._heardAt) < timeout) env.setTimeout(check, 1000);
      else if (s.kind === 'stem') for (const k of STREAMS) this._failed(s.file.streams[k], 'timeout');
      else this._failed(s, 'timeout');
    };
    env.setTimeout(check, 1000);
  }

  /** A stream no deck uses: the engine forgets it, whether decoded or not. */
  drop(s) {
    const { pcm } = this._e;
    this._byId.delete(s.loadId);
    if (s.sched !== pcm) return;
    if (s.active) pcm.abort(s);
    else this._e._send({ cmd: 'pcm.abort', loadId: s.loadId });
  }

  // ---- engine events -------------------------------------------------------------

  _of(ev) {
    this._heardAt = this._e.env.now();
    return this._byId.get(ev.loadId) || null;
  }

  _trackOf(ev) {
    const s = this._of(ev);
    return s && s.kind === 'track' ? s.file : null;
  }

  onOpen(ev) {
    const s = this._of(ev);
    if (!s) {
      // cancelled while the engine was opening it
      this._e._send({ cmd: 'pcm.abort', loadId: ev.loadId });
      return;
    }
    s.opened = true;
    s.file._onOpen(s, ev);
  }

  /** The waveform is ready: its arrays are asked for one after the other on the pcm port. */
  onWave(ev) {
    const file = this._trackOf(ev);
    if (!file || !file._left.peaks) return;
    file._arrays = {};
    this._next(file);
  }

  _next(file) {
    const { stream: s, buffer: b, _arrays: got } = file;
    const name = ARRAYS.find((n) => !(n in got));
    if (name) {
      this._e._link?.postPcm({ loadId: s.loadId, array: name });
      return;
    }
    file._gotPeaks({ ...got, finePps: FINE_PPS, perSecond: WAVE_PPS, duration: b.duration });
    this._forget(file);
  }

  onArray(m) {
    const file = this._trackOf(m);
    if (!file || !file._arrays || m.array in file._arrays) return;
    const b = file.buffer;
    const fine = FINE.has(m.array);
    const bins = Math.max(1, Math.ceil(b.length * (fine ? FINE_PPS : WAVE_PPS) / b.sampleRate));
    if (!(m.data instanceof (fine ? Int8Array : Float32Array)) || m.data.length !== bins) {
      this._e.env.log.warn?.(`[engine] no waveform for ${file.path} (${m.array})`);
      file._gotPeaks(null);
      this._forget(file);
      return;
    }
    file._arrays[m.array] = m.data;
    this._next(file);
  }

  onDone(ev) {
    const file = this._trackOf(ev);
    if (!file) return;
    if (file._left.analysis) file._gotAnalysis({ tempo: ev.tempo || null, key: ev.key || null, imported: ev.imported || null });
    this._forget(file);
  }

  /** pcm.error, whatever the stage; the stream itself is core.js's business (_onPcmFail). */
  onError(ev) {
    const s = this._of(ev);
    if (!s) return;
    this._byId.delete(ev.loadId);
    if (ev.message) this._e.env.log.warn?.(`[engine] ${s.file.path}: ${ev.error} (${ev.message})`);
    s.file._onError(s, ev.error || 'error');
  }

  _failed(s, error) {
    if (!s.active) return;
    this.onError({ loadId: s.loadId, error });
    this._e.pcm.onError(s.loadId, error);
  }

  _forget(file) {
    if (!file._left.peaks && !file._left.analysis) this._byId.delete(file.stream.loadId);
  }

  /** The engine is gone: the files of the decks are decoded again by the next one (attach). */
  stop() {
    for (const s of this._byId.values()) if (!s.owner) s.file._settle('engine gone');
    this._byId.clear();
  }
}
