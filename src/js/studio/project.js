// OpenMix Studio: the PROJECT (what the user composes) and what the engine is
// given to play. A project is channels (instruments: a sound played at the
// notes' pitch, or a patch of the built-in synth) and patterns (notes on
// those channels). The native engine only plays a flat list of notes
// (native-engine/sequencer.js): flattenPattern() builds it, with the swing
// applied. The SONG is the arrangement: clips of patterns placed on tracks
// along the timeline; flattenSong() turns it into the same flat list. The
// project is saved in localStorage.studioProject.

import { KIT_SOUNDS } from '../seq-kit.js';
import { DEFAULT_EDIT, sanitizeEdit } from './sample.js';

export const TPB = 96;            // ticks per beat (the engine's kSeqTicksPerBeat)
export const STEP = TPB / 4;      // one 16th note
export const BAR = TPB * 4;
export const MAX_CHANNELS = 64;   // the engine's kSeqChannels
export const MAX_BARS = 16;
export const SONG_TRACKS = 8;     // lanes of the arrangement
export const SONG_MAX_BARS = 512;
export const STORE_KEY = 'studioProject';

export const CHANNEL_COLORS = ['#ff5d5d', '#ffb547', '#f2e85c', '#7bd96a', '#3fd5c8', '#2fb9f5', '#7e8bff', '#c77dff',
  '#ff7ac8', '#ff9466', '#b4e04a', '#52e0a0', '#5cc8ff', '#9aa5ff', '#e39bff', '#ffa3b8'];

// Patches of the built-in synth (fields: om/synth.h SynthPatch).
const BASE_PATCH = {
  wave1: 'saw', wave2: 'saw', octave2: 0, mono: false, mix2: 0, detune: 0, sub: 0, cutoff: 18000, resonance: 0,
  envAmount: 0, keyTrack: 0, attack: 0.003, decay: 0.25, sustain: 0.7, release: 0.15, fAttack: 0.003, fDecay: 0.25,
  fSustain: 0, gain: 0.5
};
export const SYNTH_PRESETS = {
  bass: { wave2: 'square', mix2: 0.4, octave2: -1, cutoff: 420, resonance: 0.3, envAmount: 2.4, fDecay: 0.18, decay: 0.25, sustain: 0.6, release: 0.08, mono: true, gain: 0.6 },
  sub: { wave1: 'sine', sub: 0.5, cutoff: 900, sustain: 0.85, decay: 0.2, release: 0.08, mono: true, gain: 0.7 },
  acid: { cutoff: 300, resonance: 0.8, envAmount: 3.5, fDecay: 0.15, decay: 0.2, sustain: 0.3, release: 0.05, mono: true, gain: 0.5 },
  lead: { mix2: 0.8, detune: 14, cutoff: 3200, resonance: 0.2, envAmount: 1, keyTrack: 0.5, attack: 0.005, decay: 0.3, sustain: 0.7, release: 0.15, gain: 0.4 },
  pluck: { wave2: 'square', mix2: 0.5, cutoff: 900, resonance: 0.3, envAmount: 3, keyTrack: 0.5, fDecay: 0.12, decay: 0.22, sustain: 0, release: 0.12, gain: 0.5 },
  pad: { mix2: 1, detune: 18, cutoff: 1400, resonance: 0.1, envAmount: 0.6, attack: 0.35, decay: 0.8, sustain: 0.8, release: 0.7, fAttack: 0.5, fDecay: 1, fSustain: 0.6, gain: 0.3 },
  keys: { wave1: 'triangle', wave2: 'sine', octave2: 1, mix2: 0.3, cutoff: 5000, keyTrack: 0.6, decay: 0.6, sustain: 0.25, release: 0.25, gain: 0.5 },
  organ: { wave1: 'sine', wave2: 'sine', octave2: 1, mix2: 0.5, sub: 0.4, attack: 0.005, sustain: 1, release: 0.06, gain: 0.4 },
  strings: { mix2: 1, detune: 10, cutoff: 2500, attack: 0.15, decay: 0.5, sustain: 0.85, release: 0.4, gain: 0.3 },
  bell: { wave1: 'sine', wave2: 'sine', octave2: 2, mix2: 0.45, detune: 31, decay: 1.2, sustain: 0, release: 0.8, gain: 0.4 }
};
export const PRESET_IDS = Object.keys(SYNTH_PRESETS);
export function presetPatch(id) {
  return { ...BASE_PATCH, ...(SYNTH_PRESETS[id] || {}) };
}

let nextId = 1;
const newId = () => `${Date.now().toString(36)}-${nextId++}`;

export function sampleChannel(sound, name, color) {
  // sound: 'kit:<id>' | 'pad:<n>' | 'file:<path>'; edit: its adjustments (sample.js)
  return { id: newId(), name, kind: 'sample', sound, edit: { ...DEFAULT_EDIT }, root: 60, gain: 1, pan: 0, mute: false, solo: false, choke: true, oneShot: true, color };
}
export function synthChannel(preset, name, color) {
  return { id: newId(), name, kind: 'synth', preset, patch: presetPatch(preset), root: 60, gain: 1, pan: 0, mute: false, solo: false, color };
}
export function newPattern(name, bars = 2) {
  return { id: newId(), name, bars, notes: [] };  // notes: { c: channel index, t: tick, d: length, p: pitch, v: velocity }
}

/** A first project that makes music at once: the kit, a bass, a lead, a pad, and a two-bar idea. */
export function defaultProject(kitName = (id) => id, presetName = (id) => id) {
  const channels = KIT_SOUNDS.map((id, i) => sampleChannel(`kit:${id}`, kitName(id), CHANNEL_COLORS[i]));
  channels.push(synthChannel('bass', presetName('bass'), CHANNEL_COLORS[8]));
  channels.push(synthChannel('pluck', presetName('pluck'), CHANNEL_COLORS[5]));
  channels.push(synthChannel('pad', presetName('pad'), CHANNEL_COLORS[7]));
  const p = newPattern('Pattern 1', 2);
  const add = (c, step, pitch = 60, len = 1, vel = 100) => p.notes.push({ c, t: step * STEP, d: len * STEP, p: pitch, v: vel });
  for (let bar = 0; bar < 2; bar++) {
    const o = bar * 16;
    [0, 4, 8, 12].forEach((s) => add(0, o + s));                 // kick
    [4, 12].forEach((s) => add(2, o + s, 60, 1, 96));            // clap
    [2, 6, 10, 14].forEach((s) => add(3, o + s, 60, 1, 84));     // closed hat
  }
  add(4, 30, 60, 1, 70);                                         // one open hat before the turn
  // bass in A minor (A1, then up to C2 and E2), a pluck answering it
  [[0, 33, 3], [3, 33, 1], [6, 33, 2], [10, 36, 2], [14, 31, 2], [16, 33, 3], [19, 33, 1], [22, 40, 2], [26, 38, 2], [30, 36, 2]]
    .forEach(([s, pitch, len]) => add(8, s, pitch, len, 104));
  [[2, 69], [5, 72], [8, 76], [11, 72], [18, 69], [21, 72], [24, 79], [27, 76]].forEach(([s, pitch]) => add(9, s, pitch, 2, 88));
  const song = newSong();
  song.clips.push(newClip(0, p.id, 0, 8 * BAR));  // the idea, four times
  return { version: 1, bpm: 120, swing: 0, snap: STEP, loopOffset: 0, mode: 'pattern', channels, patterns: [p], current: 0, song };
}

const num = (v, lo, hi, def) => (Number.isFinite(v) ? Math.min(hi, Math.max(lo, v)) : def);

// ---- the song (arrangement) ----
export function newSong() {
  return {
    tracks: Array.from({ length: SONG_TRACKS }, (_, i) => ({ name: `Track ${i + 1}`, mute: false, solo: false })),
    clips: [],          // { id, track, pattern (a pattern's id), start, length (ticks), mute }
    loopStart: 0,
    loopEnd: 0,         // 0 = the end of the song
    snap: BAR
  };
}
export function newClip(track, patternId, start, length) {
  return { id: newId(), track, pattern: patternId, start, length, mute: false };
}
function sanitizeSong(raw, patterns) {
  const song = newSong();
  if (!raw || typeof raw !== 'object') {
    // a project saved before the arrangement existed: its first pattern, four times
    if (patterns[0]) song.clips.push(newClip(0, patterns[0].id, 0, 4 * patterns[0].bars * BAR));
    return song;
  }
  const ids = new Set(patterns.map((p) => p.id));
  if (Array.isArray(raw.tracks)) {
    raw.tracks.slice(0, SONG_TRACKS).forEach((tr, i) => {
      if (tr) song.tracks[i] = { name: String(tr.name || `Track ${i + 1}`).slice(0, 40), mute: !!tr.mute, solo: !!tr.solo };
    });
  }
  const maxTick = SONG_MAX_BARS * BAR;
  song.clips = (Array.isArray(raw.clips) ? raw.clips : []).filter((c) => c && ids.has(c.pattern) && Number.isFinite(c.start)).map((c) => ({
    id: typeof c.id === 'string' ? c.id : newId(), track: Math.round(num(c.track, 0, SONG_TRACKS - 1, 0)), pattern: c.pattern,
    start: Math.round(num(c.start, 0, maxTick - STEP, 0)), length: Math.round(num(c.length, STEP, maxTick, BAR)), mute: !!c.mute
  }));
  song.loopStart = Math.round(num(raw.loopStart, 0, maxTick, 0));
  song.loopEnd = Math.round(num(raw.loopEnd, 0, maxTick, 0));
  song.snap = Math.round(num(raw.snap, 1, 4 * BAR, BAR));
  return song;
}

/** The colour of a pattern (its clips, its tab). */
export function patternColor(project, patternId) {
  const i = Math.max(0, project.patterns.findIndex((p) => p.id === patternId));
  return CHANNEL_COLORS[(i * 5 + 5) % CHANNEL_COLORS.length];
}

/** Length of the song in ticks: the end of its last clip, whole bars, at least four. */
export function songLength(project) {
  let end = 0;
  for (const c of project.song.clips) end = Math.max(end, c.start + c.length);
  return Math.max(4 * BAR, Math.ceil(end / BAR) * BAR);
}

/** Keeps what is valid of a saved project (null when there is nothing usable). */
export function sanitizeProject(raw) {
  if (!raw || !Array.isArray(raw.channels) || !Array.isArray(raw.patterns) || !raw.patterns.length) return null;
  const channels = raw.channels.slice(0, MAX_CHANNELS).filter((c) => c && (c.kind === 'sample' || c.kind === 'synth')).map((c, i) => {
    const base = {
      id: typeof c.id === 'string' ? c.id : newId(), name: String(c.name || `Channel ${i + 1}`).slice(0, 40), kind: c.kind,
      root: Math.round(num(c.root, 0, 127, 60)), gain: num(c.gain, 0, 2, 1), pan: num(c.pan, -1, 1, 0), mute: !!c.mute,
      solo: !!c.solo, color: typeof c.color === 'string' ? c.color : CHANNEL_COLORS[i % CHANNEL_COLORS.length]
    };
    if (c.kind === 'sample') return { ...base, sound: typeof c.sound === 'string' ? c.sound : null, edit: sanitizeEdit(c.edit), choke: c.choke !== false, oneShot: c.oneShot !== false };
    return { ...base, preset: typeof c.preset === 'string' ? c.preset : 'lead', patch: { ...presetPatch(c.preset), ...(c.patch && typeof c.patch === 'object' ? c.patch : {}) } };
  });
  if (!channels.length) return null;
  const patterns = raw.patterns.slice(0, 64).filter(Boolean).map((p, i) => {
    const bars = Math.round(num(p.bars, 1, MAX_BARS, 2));
    const notes = (Array.isArray(p.notes) ? p.notes : []).filter((n) => n && Number.isFinite(n.t) && Number.isFinite(n.p)).map((n) => ({
      c: Math.round(num(n.c, 0, MAX_CHANNELS - 1, 0)), t: Math.round(num(n.t, 0, bars * BAR - 1, 0)),
      d: Math.round(num(n.d, 1, MAX_BARS * BAR, STEP)), p: Math.round(num(n.p, 0, 127, 60)), v: Math.round(num(n.v, 1, 127, 100))
    })).filter((n) => n.c < channels.length);
    return { id: typeof p.id === 'string' ? p.id : newId(), name: String(p.name || `Pattern ${i + 1}`).slice(0, 40), bars, notes };
  });
  return {
    version: 1, bpm: num(raw.bpm, 40, 300, 120), swing: num(raw.swing, 0, 0.6, 0), snap: Math.round(num(raw.snap, 1, BAR, STEP)),
    loopOffset: Math.round(num(raw.loopOffset, 0, 3, 0)), mode: raw.mode === 'song' ? 'song' : 'pattern', channels, patterns,
    current: Math.round(num(raw.current, 0, patterns.length - 1, 0)), song: sanitizeSong(raw.song, patterns)
  };
}

export function loadProject(kitName, presetName) {
  let raw = null;
  try { raw = JSON.parse(localStorage.getItem(STORE_KEY)); } catch { /* nothing saved */ }
  return sanitizeProject(raw) || defaultProject(kitName, presetName);
}

export function saveProject(project) {
  try { localStorage.setItem(STORE_KEY, JSON.stringify(project)); } catch { /* non-blocking */ }
}

/** A channel is silent when it is muted, or when another channel is soloed. */
export function effectiveMute(project, index) {
  const c = project.channels[index];
  if (!c) return true;
  return c.mute || (project.channels.some((x) => x.solo) && !c.solo);
}

/** What the engine plays for a pattern: { length, loopStart, loopEnd, notes: [[tick, dur, channel, pitch, velocity]] }. */
export function flattenPattern(project, pattern) {
  const length = pattern.bars * BAR;
  const swing = Math.round((project.swing || 0) * STEP);
  const notes = [];
  for (const n of pattern.notes) {
    if (n.c >= project.channels.length || n.t >= length) continue;
    let t = n.t;
    if (swing > 0 && Math.floor(t / STEP) % 2 === 1) t += swing;  // every second 16th is late
    notes.push([Math.min(t, length - 1), Math.max(1, n.d), n.c, n.p, n.v]);
  }
  notes.sort((a, b) => a[0] - b[0]);
  return { length, loopStart: 0, loopEnd: length, notes };
}

/** A channel is removed: its notes go, the notes of the channels after it follow their channel. */
export function removeChannel(project, index) {
  project.channels.splice(index, 1);
  for (const p of project.patterns) {
    p.notes = p.notes.filter((n) => n.c !== index);
    for (const n of p.notes) if (n.c > index) n.c -= 1;
  }
}

/**
 * What the engine plays in SONG mode: every clip repeats its pattern for the
 * clip's length (a note cut by the end of its clip ends there); muted clips
 * and tracks are left out.
 */
export function flattenSong(project) {
  const song = project.song;
  const length = songLength(project);
  const swing = Math.round((project.swing || 0) * STEP);
  const byId = new Map(project.patterns.map((p) => [p.id, p]));
  const soloed = song.tracks.some((tr) => tr.solo);
  const notes = [];
  for (const clip of song.clips) {
    const track = song.tracks[clip.track];
    if (!track || clip.mute || track.mute || (soloed && !track.solo)) continue;
    const p = byId.get(clip.pattern);
    if (!p) continue;
    const plen = p.bars * BAR;
    for (let rep = 0; rep < clip.length; rep += plen) {
      for (const n of p.notes) {
        if (n.c >= project.channels.length || n.t >= plen) continue;
        let t = n.t;
        if (swing > 0 && Math.floor(t / STEP) % 2 === 1) t += swing;
        const at = rep + t;
        if (at >= clip.length || clip.start + at >= length) continue;
        notes.push([clip.start + at, Math.max(1, Math.min(n.d, clip.length - at)), n.c, n.p, n.v]);
      }
    }
  }
  notes.sort((a, b) => a[0] - b[0]);
  const loopStart = Math.min(song.loopStart || 0, length - TPB);
  const loopEnd = song.loopEnd > loopStart ? Math.min(song.loopEnd, length) : length;
  return { length, loopStart, loopEnd, notes };
}

/** A pattern is removed: so are its clips. */
export function removePattern(project, index) {
  const [gone] = project.patterns.splice(index, 1);
  if (gone) project.song.clips = project.song.clips.filter((c) => c.pattern !== gone.id);
}
