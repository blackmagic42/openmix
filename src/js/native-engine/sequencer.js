// OpenMix native engine, renderer proxy (owner: jsproxy, native/engine/SPEC.md §10.10, §10.11):
// the Studio's sequencer. The engine is an EVENT PLAYER locked to the master
// deck: it plays one flat sequence of notes on 16 channels (a sampler sound
// played at the note's pitch, or a patch of the built-in synth). The music
// itself (patterns, the arrangement, swing) lives in the app (js/studio/),
// which flattens what must play and hands it over here.
//
// Everything sent is remembered, so the whole state goes out again when the
// engine becomes ready. A sample channel's sound is an AudioBuffer handed off
// through the sampler bank (sampler.js); its slot is pinned there. Native
// engine only: after a fallback to the Web engine `available` is false and
// nothing is sent.

export const SEQ_CHANNELS = 64;      // the engine's kSeqChannels
export const SEQ_TICKS_PER_BEAT = 96;
export const SEQ_MIN_BPM = 40;
export const SEQ_MAX_BPM = 300;

const clampNum = (v, lo, hi, def) => (Number.isFinite(v) ? Math.min(hi, Math.max(lo, v)) : def);

export class NativeSequencer {
  constructor(engine) {
    this._e = engine;
    this.channels = Array.from({ length: SEQ_CHANNELS }, () => null);  // { kind, buffer, root, gain, pan, mute, choke, oneShot }
    this.patches = Array.from({ length: SEQ_CHANNELS }, () => null);   // synth patches (plain objects)
    this.sequence = null;                                              // { length, loopStart, loopEnd, notes }
    this.bpm = 120;
    this.playing = false;
  }

  /** The native engine is running (no fallback): the sequencer can play. */
  get available() { return !this._e._web && this._e.status === 'native'; }

  // ---- what the engine reports (state snapshot) ----
  get _state() {
    const st = this._e._lastState;
    return st && st.seq ? st.seq : null;
  }
  /** The engine is running the sequence. */
  get running() { const s = this._state; return !!(s && s.playing); }
  /** Locked to the master deck (false: free-running at `bpm`). */
  get following() { const s = this._state; return !!(s && s.playing && s.following); }
  /** Position in the sequence, in beats (the playhead); -1 when stopped. */
  get beat() { const s = this._state; return s && s.playing && Number.isFinite(s.beat) ? s.beat : -1; }

  /** One instrument: { kind: 'none' | 'sample' | 'synth', buffer, root, gain, pan, mute, choke, oneShot }. */
  setChannel(ch, c) {
    if (!(ch >= 0 && ch < SEQ_CHANNELS)) return;
    this.channels[ch] = c ? { ...c } : null;
    this._pin();
    this._sendChannel(ch);
  }

  /** The synth patch of a channel (see SynthPatch in om/synth.h for the fields). */
  setPatch(ch, patch) {
    if (!(ch >= 0 && ch < SEQ_CHANNELS)) return;
    this.patches[ch] = patch ? { ...patch } : null;
    this._sendPatch(ch);
  }

  /** What plays: { length, loopStart?, loopEnd?, notes: [[tick, dur, channel, pitch, velocity], ...] } (ticks). */
  setSequence(seq) {
    this.sequence = seq || null;
    return this._sendSequence();
  }

  /** The tempo while no deck leads. */
  config({ bpm } = {}) {
    if (bpm != null) this.bpm = clampNum(bpm, SEQ_MIN_BPM, SEQ_MAX_BPM, 120);
    if (this.available) this._e._send({ cmd: 'seq.config', bpm: this.bpm });
  }

  play(on = true) {
    this.playing = !!on;
    if (this.available) this._e._send({ cmd: 'seq.play', on: this.playing });
  }

  /** Moves the position (ticks). */
  locate(tick) {
    if (this.available) this._e._send({ cmd: 'seq.locate', tick: Math.max(0, tick || 0) });
  }

  /** One note now, outside the sequence (the piano roll's keyboard): velocity 0..1, length in seconds. */
  note(ch, pitch, vel = 0.8, dur = 0.3) {
    if (!this.available || !(ch >= 0 && ch < SEQ_CHANNELS)) return;
    this._e._send({ cmd: 'seq.note', channel: ch, pitch: clampNum(pitch, 0, 127, 60), vel: clampNum(vel, 0, 1, 0.8), dur: clampNum(dur, 0.01, 10, 0.3) });
  }

  /** The engine is ready (first connection): everything is sent. */
  onReady() { this.resend(); }

  resend() {
    if (!this.available) return;
    this._pin();
    this._e._send({ cmd: 'seq.config', bpm: this.bpm });
    for (let ch = 0; ch < SEQ_CHANNELS; ch++) {
      this._sendPatch(ch);
      this._sendChannel(ch);
    }
    this._sendSequence();
    this._e._send({ cmd: 'seq.play', on: this.playing });
  }

  // The sounds of the sample channels keep their sampler slots.
  _pin() {
    this._e.sampler.pinned = new Set(this.channels.map((c) => (c && c.kind === 'sample' ? c.buffer : null)).filter(Boolean));
  }

  _sendChannel(ch) {
    if (!this.available) return;
    const c = this.channels[ch];
    if (!c || c.kind === 'none') {
      this._e._send({ cmd: 'seq.channel', channel: ch, kind: 'none' });
      return;
    }
    const cmd = {
      cmd: 'seq.channel', channel: ch, kind: c.kind === 'synth' ? 'synth' : 'sample',
      root: clampNum(c.root, 0, 127, 60), gain: clampNum(c.gain, 0, 4, 1), pan: clampNum(c.pan, -1, 1, 0),
      mute: !!c.mute, choke: !!c.choke, oneShot: c.oneShot !== false
    };
    if (cmd.kind === 'sample') cmd.slot = c.buffer ? this._e.sampler.preload(c.buffer) : -1;
    this._e._send(cmd);
  }

  _sendPatch(ch) {
    if (!this.available || !this.patches[ch]) return;
    this._e._link.request({ cmd: 'seq.synth', channel: ch, ...this.patches[ch] });
  }

  _sendSequence() {
    if (!this.available || !this.sequence) return Promise.resolve({ ok: false });
    const s = this.sequence;
    return this._e._link.request({
      cmd: 'seq.sequence', length: s.length, loopStart: s.loopStart || 0, loopEnd: s.loopEnd || s.length, notes: s.notes
    });
  }
}
