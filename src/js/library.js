// Two-source library: local files and SoundCloud.
// BPM + beat grid analysis in the background (with cache), selection with
// keyboard / gamepad, loading onto a deck.

import { detectBPM, alignImportedGrid } from './bpm.js';
import { computeBandPeaks } from './waveform.js';
import { detectKey, camelot } from './key.js';
import { t as i18n } from './i18n.js';

function takeDecodeBuffer({ buffer, byteOffset, byteLength }) {
  // The decoder may detach a complete, single-use IPC buffer.
  if (buffer instanceof ArrayBuffer && byteOffset === 0 && byteLength === buffer.byteLength) return buffer;
  return new Uint8Array(buffer, byteOffset, byteLength).slice().buffer;
}

const pause = (ms) => new Promise((r) => setTimeout(r, ms));

// Colored mini waveform (RGB by frequency band) encoded as a dataURL. One
// column per pixel: top (0 to 1), bottom (-1 to 0), color (0xRRGGBB)
const PREVIEW_W = 150;
const PREVIEW_H = 26;
function drawPreview({ top, bottom, color }) {
  const c = document.createElement('canvas');
  c.width = PREVIEW_W;
  c.height = PREVIEW_H;
  const ctx = c.getContext('2d');
  const mid = PREVIEW_H / 2;
  for (let x = 0; x < PREVIEW_W; x++) {
    ctx.fillStyle = `#${color[x].toString(16).padStart(6, '0')}`;
    const y0 = mid - top[x] * (PREVIEW_H * 0.48);
    const y1 = mid - bottom[x] * (PREVIEW_H * 0.48);
    ctx.fillRect(x, y0, 1, Math.max(1, y1 - y0));
  }
  return c.toDataURL('image/png');
}
function bandColor(low, mid, high) {
  const max = Math.max(low, mid, high, 1e-6);
  return [low, mid, high].reduce((rgb, v) => rgb * 256 + Math.round((v / max) * 255), 0);
}

// The preview built from the peaks computed for the deck (no
// recomputation: loading a track produces its real preview for free)
export function previewFromPeaks(peaks) {
  const W = PREVIEW_W;
  const len = peaks.top.length;
  if (!len) return null;
  const columns = { top: [], bottom: [], color: [] };
  for (let x = 0; x < W; x++) {
    const a = Math.floor((x / W) * len);
    const b = Math.max(a + 1, Math.floor(((x + 1) / W) * len));
    let top = 0;
    let bot = 0;
    let l = 0;
    let m = 0;
    let h = 0;
    for (let k = a; k < b && k < len; k++) {
      if (peaks.top[k] > top) top = peaks.top[k];
      if (peaks.bottom[k] < bot) bot = peaks.bottom[k];
      l += peaks.low[k];
      m += peaks.mid[k];
      h += peaks.high[k];
    }
    columns.top.push(top);
    columns.bottom.push(bot);
    columns.color.push(bandColor(l, m, h));
  }
  return drawPreview(columns);
}

// Bit depth of a lossless file from its header (WAV, FLAC, AIFF), or null.
// Read once per load (no extra I/O: the bytes are already in memory); the
// native engine stores tracks deeper than 16 bits as float32 instead of int16
// (native/engine/SPEC.md §7.2.2). Lossy formats -> null.
export function sniffBitsPerSample(bytes) {
  const b = bytes;
  if (!b || b.length < 36) return null;
  const tag = (o) => String.fromCharCode(b[o], b[o + 1], b[o + 2], b[o + 3]);
  const u16le = (o) => b[o] | (b[o + 1] << 8);
  const u32le = (o) => (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0;
  const u16be = (o) => (b[o] << 8) | b[o + 1];
  const u32be = (o) => ((b[o] << 24) | (b[o + 1] << 16) | (b[o + 2] << 8) | b[o + 3]) >>> 0;
  let p = 0;
  if (b[0] === 0x49 && b[1] === 0x44 && b[2] === 0x33 && b.length > 10) {
    // ID3v2 in front of a FLAC: syncsafe size
    p = 10 + ((b[6] & 0x7f) << 21 | (b[7] & 0x7f) << 14 | (b[8] & 0x7f) << 7 | (b[9] & 0x7f)) + ((b[5] & 0x10) ? 10 : 0);
  }
  if (tag(p) === 'fLaC' && b.length >= p + 26 && (b[p + 4] & 0x7f) === 0) {
    const o = p + 8 + 10;   // STREAMINFO: 20 bits rate, 3 bits channels - 1, 5 bits bits - 1
    return (((b[o + 2] & 1) << 4) | (b[o + 3] >> 4)) + 1;
  }
  if (tag(0) === 'RIFF' && tag(8) === 'WAVE') {
    for (let o = 12; o + 8 <= b.length && o < 1 << 20;) {
      const size = u32le(o + 4);
      if (tag(o) === 'fmt ' && o + 8 + 16 <= b.length) {
        const fmt = u16le(o + 8);
        const bits = u16le(o + 22);
        if (fmt === 3) return 32;                                   // IEEE float
        if (fmt === 0xfffe && size >= 24 && o + 8 + 20 <= b.length) return u16le(o + 26) || bits;  // valid bits
        return bits || null;
      }
      o += 8 + size + (size & 1);
    }
    return null;
  }
  if (tag(0) === 'FORM' && (tag(8) === 'AIFF' || tag(8) === 'AIFC')) {
    for (let o = 12; o + 8 <= b.length && o < 1 << 20;) {
      const size = u32be(o + 4);
      if (tag(o) === 'COMM' && o + 8 + 8 <= b.length) return u16be(o + 14) || null;
      o += 8 + size + (size & 1);
    }
  }
  return null;
}

// QUICK PREVIEW of a file the engine does not read (m4a, ogg…), WITHOUT
// the full analysis: decoded directly at 11 kHz (resampled off the main
// thread by the browser — 4× less memory than a normal decode) then two
// one-pole filters for the low/mid/high color. Light enough to run
// DURING the mix: the library shows the shape of tracks without loading them.
async function makeQuickPreview(arrayBuffer) {
  const SR = 11025;
  const dec = new OfflineAudioContext(2, 1, SR);
  const buf = await dec.decodeAudioData(arrayBuffer);
  const W = PREVIEW_W;
  const L = buf.getChannelData(0);
  const R = buf.numberOfChannels > 1 ? buf.getChannelData(1) : L;
  const n = L.length;
  if (!n) return null;
  const a200 = 1 - Math.exp((-2 * Math.PI * 200) / SR);
  const a2k = 1 - Math.exp((-2 * Math.PI * 2000) / SR);
  let lp200 = 0;
  let lp2k = 0;
  const columns = { top: [], bottom: [], color: [] };
  for (let x = 0; x < W; x++) {
    const i0 = Math.floor((x / W) * n);
    const i1 = Math.floor(((x + 1) / W) * n);
    let hi = 0;
    let lo = 0;
    let el = 0;
    let em = 0;
    let eh = 0;
    for (let i = i0; i < i1; i++) {
      const a = L[i];
      const b = R[i];
      if (a > hi) hi = a;
      if (b > hi) hi = b;
      if (a < lo) lo = a;
      if (b < lo) lo = b;
      const v = (a + b) * 0.5;
      lp200 += a200 * (v - lp200);
      lp2k += a2k * (v - lp2k);
      el += Math.abs(lp200);
      em += Math.abs(lp2k - lp200);
      eh += Math.abs(v - lp2k);
    }
    columns.top.push(hi);
    columns.bottom.push(lo);
    columns.color.push(bandColor(el, em, eh));
    // yield now and then: never freeze the UI
    if (x % 25 === 24) await pause(0);
  }
  return { url: drawPreview(columns), duration: buf.duration };
}

// Preview of a SOUNDCLOUD track from the waveform SoundCloud
// publishes itself (a few KB, no audio download): amplitude
// only — blue tint, the full color preview arrives on load.
function previewFromSamples(samples) {
  const W = PREVIEW_W;
  const H = PREVIEW_H;
  if (!samples || !samples.length) return null;
  const c = document.createElement('canvas');
  c.width = W;
  c.height = H;
  const ctx = c.getContext('2d');
  const mid = H / 2;
  let max = 0;
  for (const v of samples) if (v > max) max = v;
  if (!max) return null;
  for (let x = 0; x < W; x++) {
    const a = Math.floor((x / W) * samples.length);
    const b = Math.max(a + 1, Math.floor(((x + 1) / W) * samples.length));
    let v = 0;
    for (let k = a; k < b && k < samples.length; k++) if (samples[k] > v) v = samples[k];
    // Modern masters are "brickwalled" (almost everything at full level): the
    // cubic curve brings out breaks and build-ups instead of a solid block
    const r = Math.pow(v / max, 3);
    // the louder, the lighter (the track's dynamics at a glance)
    ctx.fillStyle = `rgb(${Math.round(40 + 140 * r)},${Math.round(110 + 110 * r)},${Math.round(230 + 25 * r)})`;
    const h = Math.max(1, r * (H * 0.48));
    ctx.fillRect(x, mid - h, 1, h * 2);
  }
  return c.toDataURL('image/png');
}

// --- SORTING the list (click on a column header) ---
// Navigation rows (folders, playlists, accounts…) stay at the top,
// in their order; only TRACKS are sorted.
const isNavRow = (t) => t.plRow || t.fsRow || t.fsUpRow || t.scRootRow || t.plRootRow ||
  t.scLikes || t.scAccountRow || t.scPlaylist;
const splitName = (t) => {
  const sep = (t.name || '').indexOf(' - ');
  return sep > 0
    ? { artist: t.name.slice(0, sep), title: t.name.slice(sep + 3) }
    : { artist: '', title: t.name || '' };
};
const SORTERS = {
  title: (t) => splitName(t).title.toLowerCase(),
  artist: (t) => splitName(t).artist.toLowerCase(),
  bpm: (t) => t.bpm || null,
  dur: (t) => t.duration || null,
  // Keep undated entries (including legacy playlists) together, in
  // their original order, before new additions when sorting oldest first.
  addedAt: (t) => playlistAddedAt(t) ?? 0,
  // Camelot wheel order: 1A 1B 2A 2B … 12B
  key: (t) => {
    const c = camelot(t.musicKey);
    return c ? c.num * 2 + (c.letter === 'B' ? 1 : 0) : null;
  }
};

export function playlistAddedAt({ addedAt }) {
  return Number.isFinite(addedAt) && addedAt > 0 && addedAt <= 8.64e15 ? addedAt : null;
}

const DEFAULT_PLAYLIST_SORT = { col: 'addedAt', dir: 1 };
function playlistSort(p) {
  const s = p.sort;
  if (s && (s.col === null || Object.hasOwn(SORTERS, s.col)) && (s.dir === 1 || s.dir === -1)) return s;
  return DEFAULT_PLAYLIST_SORT;
}

function sortedRows(list, { col, dir }) {
  const by = col && SORTERS[col];
  if (!by) return list;
  const nav = list.filter(isNavRow);
  const tracks = list.filter((t) => !isNavRow(t));
  // Stable order. Unknown values (BPM not analyzed yet…) go last.
  const keyed = tracks.map((t, i) => ({ t, i, v: by(t) }));
  keyed.sort((a, b) => {
    if (a.v == null && b.v == null) return a.i - b.i;
    if (a.v == null) return 1;
    if (b.v == null) return -1;
    const c = typeof a.v === 'string' ? a.v.localeCompare(b.v) : a.v - b.v;
    return c ? c * dir : a.i - b.i;
  });
  return [...nav, ...keyed.map((k) => k.t)];
}

const trackKey = (t) => t.key || (t.sc ? `sc:${t.scId}` : `${t.path}|${t.size}|${Math.round(t.mtime)}`);

// The SoundCloud account a track belongs to, as main.js knows it: its id
// (rows tag it from main's answers, saved references keep it — null: no
// account named, the PC owner's is used). A reference saved before
// accounts had ids named its account by position: 'legacy:<n>', which
// main maps through the order the accounts had then (an account removed
// since never shifts it onto someone else's).
export function scAcctRef(t) {
  if (!t) return null;
  if (t.acctId !== undefined) return t.acctId || null;
  return Number.isInteger(t.acctIdx) ? `legacy:${t.acctIdx}` : null;
}
// What a saved reference keeps of it (see scAcctRef)
function scAcctFields(t) {
  if (t.acctId !== undefined) return { acctId: t.acctId || null };
  return Number.isInteger(t.acctIdx) ? { acctIdx: t.acctIdx } : {};
}
// A copy in OpenMix's SoundCloud playback cache (sc-cache\<id>.mp3, or an
// account's own <id>.<tag>.mp3), as sc-fetch-track hands them out — not a
// copy saved in the music folder
const inScCache = (p) => /[\\/]sc-cache[\\/]\d+(\.[0-9a-f]{12})?\.mp3$/i.test(String(p || ''));

// Background work (analysis, previews) leaves very long files alone — DJ
// mixes, recordings: decoding one whole takes gigabytes of memory. They are
// analyzed when loaded on a deck, like any other file.
const LONG_S = 30 * 60;
const LOSSLESS_RE = /\.(wav|flac|aiff?)$/i;
async function tooLongForBackground(t) {
  const dur = t.fullDuration || t.duration;
  if (dur) return dur > LONG_S;
  if (!t.path || !t.size) return false;
  const lossless = LOSSLESS_RE.test(t.path);
  const mb = t.size / (1024 * 1024);
  if (mb > (lossless ? 350 : 75)) return true;
  // big enough to be long at a low bitrate: its headers tell
  if (mb < (lossless ? 120 : 30) || !window.api.mediaDuration) return false;
  const d = await window.api.mediaDuration(t.path).catch(() => null);
  if (d) t.duration = d;
  return !!d && d > LONG_S;
}
// What the engine measures from the file itself, in a process of its own
// (native/engine/SPEC.md §7.6). It goes by the content: some may still be refused
const ENGINE_RE = /\.(wav|aiff?|aifc|flac|mp3)$/i;
const engineReads = (p) => !!(window.omEngine && window.omEngine.analyseFile) && ENGINE_RE.test(p || '');

// SoundCloud tracks only ever seen in a list keep a small preview in the
// library (SoundCloud's waveform): this many, the ones seen most recently
const SC_PREVIEW_KEEP = 3000;
// Something the DJ did by hand on a track (see pruneMissing)
const hasCues = (c) => !!c && Array.isArray(c.hotCues) && c.hotCues.some((x) => x != null);
const handGrid = (c) => !!c && !!(c.manual || c.manualBpm || c.manualOffset || c.gridShift != null || c.barAnchor != null);
const handWork = (c) => hasCues(c) || handGrid(c);
// Manual corrections (÷2×2) and imported Rekordbox grids are preserved,
// everything else benefits from a fresh grid
const keepsGrid = (c) => (handGrid(c) || !!c.rb) && c.bpm != null;
// Two entries of the same track merged (see relocateTrack): `over` wins
// field by field, except the grid, taken whole from one of them (gridShift
// and barAnchor are relative to that entry's beats) — the one fixed by
// hand, else `over` if it has one — and cues are never lost
const GRID_FIELDS = ['v', 'bpm', 'beatOffset', 'beats', 'barAnchorAuto', 'gridShift', 'barAnchor',
  'manual', 'manualBpm', 'manualOffset', 'rb', 'rbAligned'];
function mergeEntry(base, over) {
  const out = { ...base, ...over };
  const hasGrid = (c) => c.bpm != null || !!c.beats;
  const src = handGrid(over) ? over : handGrid(base) ? base : hasGrid(over) ? over : base;
  for (const f of GRID_FIELDS) {
    if (f in src) out[f] = src[f];
    else delete out[f];
  }
  if (!hasCues(out)) {
    const withCues = [over, base].find(hasCues);
    if (withCues) out.hotCues = withCues.hotCues;
  }
  return out;
}

// Analysis algorithm version: bumping it forces a re-analysis
// (manual corrections and previews are always kept)
// v12 = section-based analysis (bass/chill): re-anchored each time the beat comes back
const ANALYSIS_V = 13;

export class Library {
  constructor(audioCtx, callbacks) {
    this.audioCtx = audioCtx;
    this.cb = callbacks; // { onListChanged, onTrackUpdated, onStatus }
    this.mode = 'local'; // 'local' | 'sc' | 'hist'
    this.tracks = [];    // local files
    this.scTracks = [];  // SoundCloud tracks or playlists
    this.history = [];   // last tracks played
    this.playlists = []; // user-created playlists
    this.plOpen = null;  // currently open playlist
    this.scTitle = null;
    // SoundCloud multi-account (b2b): the current view always belongs to
    // ONE account (scAcctIdx) and each account keeps its playlist list
    // cached so that ⬅ falls back to ITS OWN, not the friend's.
    // scAcctId: the same account by its id, what searches and pasted links
    // name (a position would point at someone else's account once one is
    // removed) — null: none chosen yet, the PC owner's (see scViewAcct)
    this.scAcctIdx = null;
    this.scAcctId = null;
    this.scPlaylistsByAcct = {};
    this.scAccountsView = false; // the "account list" view is displayed
    this.scAccountCount = 0;     // refreshed by refreshScStatus (app.js)
    this.filtered = [];
    this.selection = 0;
    this.search = '';
    this.cache = {};
    this.played = {};    // tracks played DURING THIS SESSION (key → date), see isTaken
    this._scanId = 0;
    this.scanTruncated = false; // the open folder is only partly listed (see scan)
    // Saving (see _scheduleSave): a change not on disk yet, the save
    // running, its backup to refresh, a failure shown, and _readOnly: the
    // library file couldn't be read at launch, nothing is written over it
    this._saveTimer = null;
    this._dirty = false;
    this._saving = null;
    this._saveBackup = false;
    this._saveError = false;
    this._readOnly = false;
    // sort chosen by clicking the headers (remembered)
    this._libSort = { col: null, dir: 1 };
    this._scPlaylistSort = DEFAULT_PLAYLIST_SORT;
    try {
      const sv = JSON.parse(localStorage.getItem('libSort'));
      if (sv && sv.col !== 'addedAt' && Object.hasOwn(SORTERS, sv.col)) {
        this._libSort = { col: sv.col, dir: sv.dir === -1 ? -1 : 1 };
      }
    } catch { /* default sort */ }
    this._previewBusy = false;
    this._scWaveQueue = [];
    this._scWaveRunning = 0;
  }

  get inPlaylist() {
    return this.mode === 'pl' && !!this.plOpen;
  }

  get showAddedAt() {
    return this.inPlaylist || (this.mode === 'sc' && this.scTracks.some(playlistAddedAt));
  }

  get sort() {
    if (this.inPlaylist) return playlistSort(this.plOpen);
    return this.showAddedAt ? this._scPlaylistSort : this._libSort;
  }

  // Header click: ascending → descending → original order
  toggleSort(col) {
    if (col === 'addedAt' && !this.showAddedAt) return;
    const current = this.sort;
    const next = current.col !== col ? { col, dir: 1 }
      : current.dir === 1 ? { col, dir: -1 } : { col: null, dir: 1 };
    if (this.inPlaylist) {
      this.plOpen.sort = next;
      this.savePlaylists();
    } else if (this.showAddedAt) {
      this._scPlaylistSort = next;
    } else {
      this._libSort = next;
      try { localStorage.setItem('libSort', JSON.stringify(next)); } catch { /* nothing */ }
    }
    const cur = this.filtered[this.selection];
    this.applyFilter();
    // the selection follows the track, not its position
    const ni = cur ? this.filtered.indexOf(cur) : -1;
    if (ni >= 0 && ni !== this.selection) {
      this.selection = ni;
      this.cb.onListChanged();
    }
  }

  // Pulls everything already known about a track from the central cache
  _fromCache(t) {
    const cached = this.cache[trackKey(t)];
    if (!cached) return t;
    if (t.sc) cached.seen = Date.now(); // (see _pruneScPreviews; saved with the next change)
    if (cached.v >= 2) {
      t.bpm = cached.bpm;
      t.beatOffset = cached.beatOffset;
      t.analyzed = cached.v >= ANALYSIS_V;
    }
    if (cached.preview && !t.preview) {
      t.preview = cached.preview;
      t.previewQ = !!cached.previewQ;
    }
    if (cached.musicKey != null) t.musicKey = cached.musicKey;
    return t;
  }

  // BPM analysis range chosen in the settings (default: 85-170)
  _range() {
    const r = localStorage.getItem('bpmRange') || '85-170';
    if (r === 'auto') return { lo: 85, hi: 170 };
    const [a, b] = r.split('-').map(Number);
    return a && b ? { lo: a, hi: b } : { lo: 85, hi: 170 };
  }

  // Invalidates all analyses (BPM range change, for example).
  // Grids imported from Rekordbox are kept: they are the
  // reference, not a calculation to redo.
  invalidateAnalysis() {
    let n = 0;
    for (const k of Object.keys(this.cache)) {
      const c = this.cache[k];
      if (c && typeof c === 'object' && c.v && !c.rb) {
        c.v = 0;
        n++;
      }
    }
    this.tracks.forEach(t => { t.analyzed = false; });
    this.scTracks.forEach(t => { if (!t.scPlaylist) t.analyzed = false; });
    this._scheduleSave();
    if (this.cache.__folder) this.scan(this.cache.__folder);
    return n;
  }

  // Imports the beat grids computed by Rekordbox (ANLZ files
  // on this PC). Matched by file name, ties broken by duration.
  // The imported grid becomes the track's reference (rb flag): re-analysis
  // no longer overwrites it, but manual GRID / ÷2×2 still take priority.
  async importRekordboxGrids() {
    const list = await window.api.rbGrids();
    if (!list || !list.length) return 0;
    const byName = new Map();
    for (const g of list) {
      const arr = byName.get(g.name) || [];
      arr.push(g);
      byName.set(g.name, arr);
    }
    let count = 0;
    const all = [...this.tracks, ...this.scTracks.filter(t => t.path)];
    for (const t of all) {
      const base = String(t.path || t.name || '').split(/[\\/]/).pop().toLowerCase();
      const cands = byName.get(base);
      if (!cands) continue;
      const key = trackKey(t);
      const prev = this.cache[key] || {};
      const dur = prev.duration || t.duration || null;
      let g = cands[0];
      if (cands.length > 1 && dur) {
        g = cands.reduce((a, b) => Math.abs(a.lastBeat - dur) < Math.abs(b.lastBeat - dur) ? a : b);
      }
      // The last beat cannot be past the end of the file: otherwise it is
      // not the same track (same name, another version)
      if (dur && g.lastBeat > dur + 3) continue;
      this.cache[key] = {
        ...prev,
        v: ANALYSIS_V,
        rb: true,
        bpm: g.bpm,
        beatOffset: g.beats[0],
        beats: g.beats,
        barAnchorAuto: g.anchor,
        duration: prev.duration || null
      };
      // The Rekordbox grid REPLACES beats: manual adjustments relative to
      // the OLD array no longer make sense — clear them (invariant:
      // gridShift/barAnchor are always relative to the saved beats)
      delete this.cache[key].gridShift;
      delete this.cache[key].barAnchor;
      delete this.cache[key].manual;
      delete this.cache[key].manualBpm;
      delete this.cache[key].manualOffset;
      t.bpm = g.bpm;
      t.beatOffset = g.beats[0];
      t.analyzed = true;
      count++;
      this.cb.onTrackUpdated(t);
    }
    if (count) this._scheduleSave();
    return count;
  }

  list() {
    if (this.mode === 'sc') return this.scTracks;
    if (this.mode === 'hist') return this.history;
    if (this.mode === 'pl') {
      if (this.plOpen) return this.plOpen.tracks;
      return this.playlists.map(p => ({
        plRow: true,
        pl: p,
        name: `📁 ${p.name}`,
        count: p.tracks.length
      }));
    }
    // ROOTS VIEW ("home"): SoundCloud, Playlists and the PC's
    // roots — the starting point for browsing with the encoder, like the left
    // column. Root names already carry their icon.
    if (this.rootsView) {
      return [
        { scRootRow: true, name: 'SoundCloud' },
        { plRootRow: true, name: 'Playlists' },
        ...(this.fsDirs || []).map(d => ({ fsRow: true, path: d.path, name: d.native ? i18n('dl_native_root') : d.name }))
      ];
    }
    // Local mode: ".." row (go up) then browsable subfolders
    // ABOVE the tracks — even an empty folder stays browsable
    const dirRows = (this.fsDirs || []).map(d => ({
      fsRow: true,
      path: d.path,
      name: `📁 ${d.name}`
    }));
    if (this.fsDir) dirRows.unshift({ fsUpRow: true, name: i18n('parent_folder') });
    return dirRows.length ? [...dirRows, ...this.tracks] : this.tracks;
  }

  // Go back to the STARTING POINT of navigation (PC roots + SoundCloud
  // + Playlists) — where BACK always ends up
  async showRoots() {
    this._scanId++; // stops a scan in progress
    this.rootsView = true;
    this.fsDir = null;
    this.tracks = [];
    this.fsDirs = (await window.api.fsRoots()) || [];
    this.selection = 0;
    this.applyFilter();
    this.cb.onStatus(i18n('library_root_hint'));
  }

  async init() {
    this.cache = (await window.api.cacheLoad()) || {};
    // The library file couldn't be read as it is (main.js: readJsonSafe):
    // restored from its backup, damaged and set aside, or unreadable for
    // now — then nothing is written over it during this session
    const issue = this.cache.__loadError || null;
    delete this.cache.__loadError;
    this._readOnly = !!(issue && issue.status === 'unreadable');
    this.history = this.cache.__history || [];
    // "Already played" marks only apply to the CURRENT session: on
    // every launch, everything starts white again (David's request). Clean up
    // the old permanent version if it is still lying around in the cache.
    this.played = {};
    delete this.cache.__played;
    this._refoldOctaves();
    this.playlists = this.cache.__playlists || [];
    this.plOpen = null;
    this._forgetScCachePaths();
    this._pruneScPreviews();
    if (issue && this.cb.onCacheIssue) this.cb.onCacheIssue(issue);
    const last = this.cache.__folder;
    if (last) await this.scan(last);
    else await this.showRoots(); // first launch: browsing starts at the roots
  }

  // SoundCloud entries of the history and the playlists keep no path into
  // the playback cache (it empties itself, and loadForDeck asks
  // sc-fetch-track for the copy anyway). Copies older versions saved in the
  // music folder keep theirs.
  _forgetScCachePaths() {
    let n = 0;
    const fix = (r) => {
      if (r && r.sc && inScCache(r.path)) {
        r.path = null;
        n++;
      }
    };
    this.history.forEach(fix);
    this.playlists.forEach((p) => (p.tracks || []).forEach(fix));
    if (n) this._scheduleSave();
  }

  // SoundCloud tracks only ever seen in a list keep their small preview:
  // the SC_PREVIEW_KEEP seen most recently stay, the others are fetched
  // again if they show up (a few KB each). An entry holding anything else
  // (BPM, grid, key, cues…) always stays.
  _pruneScPreviews() {
    const only = [];
    for (const [k, c] of Object.entries(this.cache)) {
      if (!k.startsWith('sc:') || !c || typeof c !== 'object') continue;
      if (c.bpm != null || c.beats || c.musicKey != null || c.rb || handWork(c)) continue;
      only.push([k, Number(c.seen) || 0]);
    }
    if (only.length <= SC_PREVIEW_KEEP) return;
    only.sort((a, b) => a[1] - b[1]);
    for (const [k] of only.slice(0, only.length - SC_PREVIEW_KEEP)) delete this.cache[k];
    this._scheduleSave();
  }

  // ONE TIME ONLY: analyses already cached above the octave ceiling
  // (double tempo, e.g. Bon Appétit read as 212 instead of 106 — see FOLD_HI in
  // bpm.js) are queued for re-analysis. A BPM typed in / ÷2×2 by hand and
  // Rekordbox grids are respected; grid adjustments (◀ ▶, GRID)
  // made on a double-tempo grid no longer make sense: cleared.
  _refoldOctaves() {
    if (this.cache.__octFold >= 1) return;
    const { hi } = this._range();
    const foldHi = Math.max(hi * 1.06, 180);
    let n = 0;
    for (const k of Object.keys(this.cache)) {
      const c = this.cache[k];
      if (!c || typeof c !== 'object' || k.startsWith('__') || !(c.bpm > foldHi)) continue;
      if (c.manualBpm || c.rb) continue;
      delete c.manual;
      delete c.manualOffset;
      delete c.gridShift;
      delete c.barAnchor;
      c.v = 2; // BPM kept for display, re-analyzed on the next pass
      n++;
    }
    this.cache.__octFold = 1;
    if (n) console.log(`[midi] analysis: ${n} double-tempo tracks queued for re-analysis`);
    this._scheduleSave();
  }

  // --- Playlists ---
  savePlaylists() {
    this.cache.__playlists = this.playlists;
    this._scheduleSave();
  }

  // (a SoundCloud track's copy in the playback cache is not kept: the cache
  // empties itself, loading asks sc-fetch-track again — see loadForDeck)
  trackRef(track) {
    return {
      key: trackKey(track),
      name: track.name,
      path: track.sc && inScCache(track.path) ? null : track.path || null,
      sc: !!track.sc,
      scId: track.scId || null,
      // Original SoundCloud account (its id): downloading a private/Go+
      // track to disk must reuse THE SAME token
      ...(track.sc ? scAcctFields(track) : {}),
      bpm: track.bpm || null,
      beatOffset: track.beatOffset != null ? track.beatOffset : null,
      duration: track.duration || null,
      preview: track.preview || null,
      musicKey: track.musicKey ?? null,
      analyzed: true
    };
  }

  createPlaylist(name) {
    const p = { id: String(Date.now()), name, tracks: [] };
    this.playlists.push(p);
    this.savePlaylists();
    if (this.mode === 'pl' && !this.plOpen) this.applyFilter();
    return p;
  }

  importRekordboxPlaylists(found) {
    // Rekordbox's collection date belongs to the file. Timestamp new
    // memberships together so ties retain the order from the XML.
    const importedAt = Date.now();
    let created = 0, updated = 0;
    for (const { name, tracks } of found) {
      let p = this.playlists.find((item) => item.name === name);
      if (p) {
        updated++;
      } else {
        p = { id: `rb-${importedAt}-${created}`, name, tracks: [] };
        this.playlists.push(p);
        created++;
      }
      // Scanning a file can change its key from rb:… to a local key.
      // Match by path and keep each occurrence's date, even if unknown.
      const previous = new Map();
      for (const ref of p.tracks) {
        if (!ref.path) continue;
        const path = ref.path.toLowerCase();
        if (!previous.has(path)) previous.set(path, []);
        previous.get(path).push(ref);
      }
      p.tracks = tracks.map((track) => {
        const old = previous.get(track.path.toLowerCase())?.shift();
        return { ...track, addedAt: old ? old.addedAt : importedAt };
      });
    }
    this.savePlaylists();
    return { created, updated };
  }

  addToPlaylist(p, track) {
    const ref = this.trackRef(track);
    if (p.tracks.some(t => t.key === ref.key)) return null;
    ref.addedAt = Date.now();
    p.tracks.push(ref);
    this.savePlaylists();
    if (this.mode === 'pl') this.applyFilter();
    return ref;
  }

  removeFromPlaylist(p, idx) {
    p.tracks.splice(idx, 1);
    this.savePlaylists();
    if (this.mode === 'pl') this.applyFilter();
  }

  moveInPlaylist(p, from, to) {
    if (from === to || from < 0 || to < 0 || from >= p.tracks.length || to >= p.tracks.length) return;
    // A drag starts a manual order from the order the DJ sees.
    if (playlistSort(p).col) {
      const source = p.tracks[from], target = p.tracks[to];
      p.tracks = this.playlistTracks(p);
      from = p.tracks.indexOf(source);
      to = p.tracks.indexOf(target);
      p.sort = { col: null, dir: 1 };
    }
    const [item] = p.tracks.splice(from, 1);
    p.tracks.splice(to, 0, item);
    this.savePlaylists();
    this.applyFilter();
  }

  // Play and export the whole playlist in its displayed order, even
  // when a search temporarily hides some of its tracks.
  playlistTracks(p) {
    return sortedRows(p.tracks, playlistSort(p));
  }

  deletePlaylist(p) {
    const idx = this.playlists.indexOf(p);
    if (idx >= 0) this.playlists.splice(idx, 1);
    this.savePlaylists();
    if (this.mode === 'pl') this.applyFilter();
  }

  openPlaylist(p) {
    this.plOpen = p;
    this.selection = 0;
    this.applyFilter();
  }

  closePlaylist() {
    this.plOpen = null;
    this.selection = 0;
    this.applyFilter();
  }

  // History: called every time a track is loaded onto a deck
  // Tracks ALREADY PLAYED DURING THIS SESSION (loaded onto a deck since
  // OpenMix was launched): shown in green in the browser. Nothing is
  // kept from one session to the next: on relaunch, everything is white again.
  isTaken(t) {
    if (!t || !t.name) return false;
    return !!this.played[trackKey(t)];
  }

  // A file was FILED elsewhere (moved or copied): its analysis (BPM,
  // grid, cues, key) follows it under its new key, and playlists /
  // history point to the new location if it was moved
  relocateTrack(track, info) {
    const oldKey = trackKey(track);
    const nt = { path: info.path, size: info.size, mtime: info.mtime };
    const newKey = trackKey(nt);
    const old = this.cache[oldKey];
    if (old && oldKey !== newKey) {
      if (info.moved) {
        // The old place is gone: one entry, under the new key (an old entry
        // left there by an earlier visit only fills what this one lacks). A
        // duplicate (the same file was already there, the original went to
        // the bin) keeps what that file had, and takes the rest from the
        // original — cues and grids are never dropped.
        const there = this.cache[newKey];
        this.cache[newKey] = !there ? old : info.dedup ? mergeEntry(old, there) : mergeEntry(there, old);
        delete this.cache[oldKey];
      } else if (!this.cache[newKey]) {
        this.cache[newKey] = JSON.parse(JSON.stringify(old));
      }
    }
    if (info.moved) {
      const fix = (r) => {
        if (r && r.key === oldKey) {
          r.key = newKey;
          r.path = info.path;
          r.name = info.name;
        }
      };
      this.playlists.forEach((p) => p.tracks.forEach(fix));
      this.history.forEach(fix);
      if (this.played[oldKey]) this.played[newKey] = this.played[oldKey];
    }
    this._scheduleSave();
  }

  // File moved / renamed outside the view (folder moved, renamed…):
  // { from, to, size, mtime } — its analysis and its playlists follow
  relocateMoved(m) {
    const name = String(m.to).split(/[\\/]/).pop().replace(/\.[^.]+$/, '');
    this.relocateTrack({ path: m.from, size: m.size, mtime: m.mtime },
      { path: m.to, size: m.size, mtime: m.mtime, moved: true, name });
  }

  // Remove the mark from one track (right-click) or from all of them
  unmarkPlayed(t) {
    delete this.played[trackKey(t)];
  }

  clearPlayed() {
    this.played = {};
  }

  addHistory(track) {
    const entry = {
      key: trackKey(track),
      name: track.name,
      path: track.sc && inScCache(track.path) ? null : track.path || null, // (see trackRef)
      sc: !!track.sc,
      scId: track.scId || null,
      // its SoundCloud account, replaying it from the history uses it again
      ...(track.sc ? scAcctFields(track) : {}),
      bpm: track.bpm || null,
      beatOffset: track.beatOffset != null ? track.beatOffset : null,
      duration: track.duration || null,
      preview: track.preview || null,
      musicKey: track.musicKey ?? null,
      analyzed: true,
      at: Date.now()
    };
    this.history = this.history.filter(h => h.key !== entry.key);
    this.history.unshift(entry);
    this.played[entry.key] = entry.at; // permanent "already played" mark
    if (this.history.length > 300) this.history.length = 300;
    this.cache.__history = this.history;
    this._scheduleSave();
    if (this.mode === 'hist') this.applyFilter();
  }

  // The play history is erased (⚙ Privacy & data, History right-click):
  // the library's backup gets the same content at the save, so the entries
  // don't stay there either. The session's "already played" marks are a
  // separate thing (clearPlayed).
  clearHistory() {
    const n = this.history.length;
    this.history = [];
    this.cache.__history = this.history;
    this._scheduleSave(true);
    if (this.mode === 'hist') this.applyFilter();
    return n;
  }

  // One entry (right-click in the History tab): found by identity or by key
  // (unique: addHistory removes the same track's older entry)
  removeFromHistory(track) {
    const key = track && (track.key || trackKey(track));
    const kept = this.history.filter((h) => h !== track && h.key !== key);
    if (kept.length === this.history.length) return false;
    this.history = kept;
    this.cache.__history = this.history;
    this._scheduleSave(true);
    if (this.mode === 'hist') this.applyFilter();
    return true;
  }

  setMode(mode) {
    if (this.mode === mode) return;
    this.mode = mode;
    this.selection = 0;
    this.applyFilter();
  }

  async chooseFolder() {
    const dir = await window.api.pickFolder();
    if (!dir) return;
    this.cache.__folder = dir;
    this._scheduleSave();
    this.setMode('local');
    await this.scan(dir);
  }

  async scan(dir) {
    const scanId = ++this._scanId;
    this.cb.onStatus(i18n('scanning_folder', { dir }));
    // Rekordbox-style navigation: SUBFOLDERS are shown at the top of the
    // list (the encoder enters them, BACK goes up to the parent folder)
    this.rootsView = false;
    this.fsDir = dir;
    this.fsDirs = [];
    window.api.fsList(dir).then((dirs) => {
      if (scanId !== this._scanId) return;
      this.fsDirs = dirs || [];
      this.applyFilter();
    });
    const res = await window.api.scanFolder(dir);
    if (scanId !== this._scanId) return;
    // { files, truncated, max }: a folder too big (or too deep) is only
    // partly listed — the status line says so
    const files = Array.isArray(res) ? res : (res && Array.isArray(res.files) ? res.files : []);
    this.scanTruncated = !!(res && res.truncated);
    this.scanMax = (res && res.max) || 4000;
    this.tracks = files.map(f => {
      const cached = this.cache[trackKey(f)];
      const ok = cached && cached.v >= 2;
      const fresh = cached && cached.v >= ANALYSIS_V;
      return {
        ...f,
        bpm: ok ? cached.bpm : null,
        beatOffset: ok ? cached.beatOffset : null,
        duration: ok ? cached.duration : null,
        preview: cached && cached.preview ? cached.preview : null,
        previewQ: !!(cached && cached.previewQ),
        musicKey: cached && cached.musicKey != null ? cached.musicKey : null,
        keyTried: !!(cached && cached.keyFail),
        analyzed: !!fresh
      };
    });
    this.applyFilter();
    this.cb.onStatus(i18n('library_scanning_status', { n: this.tracks.length }) + this._statusNote());
    this._analyzeQueue(scanId);
    this._previewQueue(scanId);
  }

  // What the status line adds about the open folder: only partly listed
  // (see scan), long files left for later (see _analyzeVoie)
  _statusNote(longSkipped = 0) {
    let note = '';
    if (longSkipped) note += i18n('library_long_skipped_note', { n: longSkipped });
    if (this.scanTruncated) note += i18n('scan_truncated_note', { n: this.scanMax || 4000 });
    return note;
  }

  // ---------------------------------------------------------------------
  // SoundCloud
  // ---------------------------------------------------------------------

  // The account searches and pasted links go with: the view's, by its id
  // (null: the PC owner's)
  scViewAcct() {
    return this.scAcctId ?? null;
  }

  // acctIdx: the position of the account a row or tree entry belongs to;
  // none (a pasted link, the saved session's): the view's account
  async loadScUrl(url, acctIdx) {
    this.cb.onStatus(i18n('sc_connecting'));
    const given = acctIdx !== undefined && acctIdx !== null;
    const res = await window.api.scResolve(url, given ? acctIdx : this.scViewAcct());
    if (!res.ok) {
      this.cb.onStatus(i18n('sc_error', { error: res.error }));
      return false;
    }
    if (!given) acctIdx = this.scAcctIdx;
    // The view now belongs to this account: ⬅ and downloads
    // will use ITS token. When switching accounts without knowing its
    // playlists, forget the previous account's — ⬅ must never show
    // the friend's playlists under the wrong name
    const switching = this.scAcctIdx !== acctIdx;
    this.scAcctIdx = acctIdx;
    this.scAcctId = res.accountId ?? null;
    this.scAccountsView = false;
    if (this.scPlaylistsByAcct[acctIdx]) this.scPlaylists = this.scPlaylistsByAcct[acctIdx];
    else if (switching) this.scPlaylists = null;
    // acctIdx: the view's account on screen (navigation), acctId: the same
    // account for what gets saved (see scAcctRef)
    const acctId = res.accountId ?? null;
    if (res.kind === 'user') {
      const rows = res.playlists.map(p => ({ ...p, acctIdx, acctId }));
      this.scTracks = rows;
      this.scPlaylists = rows;
      this.scTitle = i18n('sc_user_playlists_title', { user: res.title });
    } else {
      this.scTracks = res.tracks.map(t => ({
        ...t,
        sc: true,
        acctIdx,
        acctId,
        bpm: null,
        beatOffset: null,
        analyzed: false,
        path: null
      }));
      // Retrieve what is already known (BPM, key, preview) from the cache
      for (const t of this.scTracks) this._fromCache(t);
      this._queueScWaves(this.scTracks);
      this.scTitle = res.title;
    }
    this.cache.__scUrl = url;
    this._scheduleSave();
    this.setMode('sc');
    this.selection = 0;
    this.applyFilter();
    this.cb.onStatus(i18n('sc_playlist_status', { title: this.scTitle, n: this.scTracks.length }));
    return true;
  }

  // Search the WHOLE SoundCloud catalog — beyond playlists.
  // Results load/stream like any other SC track.
  async searchSc(query) {
    this.cb.onStatus(i18n('sc_searching', { query }));
    // The search uses the CURRENT account's token: a Go+ result
    // must download with the right account, not anonymously
    const acctIdx = this.scAcctIdx;
    const res = await window.api.scSearch(query, this.scViewAcct());
    if (!res.ok) {
      this.cb.onStatus(i18n('sc_error', { error: res.error }));
      return false;
    }
    this.scAccountsView = false;
    this.scTracks = res.tracks.map(t => ({
      ...t,
      sc: true,
      acctIdx,
      acctId: res.accountId ?? null,
      bpm: null,
      beatOffset: null,
      analyzed: false,
      path: null
    }));
    // BPM, key and previews already known, retrieved from the cache
    for (const t of this.scTracks) this._fromCache(t);
    this._queueScWaves(this.scTracks);
    this.scTitle = i18n('sc_search_title', { query });
    this.search = ''; // results must not be filtered again locally
    this.setMode('sc');
    this.selection = 0;
    this.applyFilter();
    this.cb.onStatus(i18n('sc_search_results', { n: this.scTracks.length, query }));
    return true;
  }

  // ---------------------------------------------------------------------

  applyFilter() {
    const q = this.search.trim().toLowerCase();
    const src = this.list();
    const list = q
      ? src.filter(t => t.name.toLowerCase().includes(q))
      : src;
    this.filtered = sortedRows(list, this.sort);
    // History / playlists: their entries kept the preview (often
    // empty or blue) from the moment they were added — refresh them
    // from the cache and fill in the missing colors
    if (this.mode === 'hist' || this.inPlaylist) {
      const items = src.filter((t) => !isNavRow(t));
      for (const t of items) {
        if (!t._enriched) { t._enriched = true; this._fromCache(t); }
      }
      this._queueScColors(items);
    }
    this.selection = Math.min(this.selection, Math.max(0, this.filtered.length - 1));
    this.cb.onListChanged();
  }

  setSearch(q) {
    this.search = q;
    this.selection = 0;
    this.applyFilter();
  }

  moveSelection(delta) {
    if (!this.filtered.length) return;
    this.selection = Math.min(this.filtered.length - 1, Math.max(0, this.selection + delta));
    this.cb.onSelectionChanged();
  }

  // Back ⬅ in the SoundCloud tab — 3 levels in b2b: tracks of a
  // playlist → current account's playlists → account list (and only
  // 2 levels, as before, when there is a single account)
  scBack() {
    if (this.scAccountsView) return false; // already at the very top
    if (this.scPlaylists && this.scPlaylists.length && this.scTracks !== this.scPlaylists) {
      this.scTracks = this.scPlaylists;
      this.scTitle = 'Playlists';
      this.setMode('sc');
      this.selection = 0;
      this.applyFilter();
      this.cb.onStatus(`${this.scPlaylists.length} playlists`);
      return true;
    }
    if ((this.scAccountCount || 0) >= 2) {
      this.loadScAccounts();
      return true;
    }
    return false;
  }

  // List of connected SoundCloud accounts — the ROOT level of the tab
  // when mixing b2b (≥ 2 accounts): everyone finds THEIR OWN tracks there
  async loadScAccounts() {
    const s = await window.api.scStatus();
    const accounts = (s && s.accounts) || [];
    this.scAccountCount = accounts.length;
    this.scTracks = accounts.map((a, i) => ({
      scAccountRow: true,
      acctIdx: i,
      acctId: a.id || null, // removing it names it by id: never the wrong one
      owner: !!a.owner,     // the DJ's own account (its right-click menu)
      name: `${a.name || i18n('sc_account_default_name', { n: i + 1 })}${a.expired ? i18n('sc_account_reconnect_suffix') : ''}`
    }));
    this.scAccountsView = true;
    this.scTitle = i18n('sc_accounts_title');
    this.setMode('sc');
    this.selection = 0;
    this.applyFilter();
    this.cb.onStatus(i18n('sc_accounts_status', { n: accounts.length }));
    return true;
  }

  // Playlists of the requested SoundCloud account (default: account 0 = as before)
  async loadScMine(acctIdx = 0) {
    this.cb.onStatus(i18n('sc_fetching_playlists'));
    const res = await window.api.scMyPlaylists(acctIdx);
    if (!res.ok) {
      this.cb.onStatus(i18n('sc_error', { error: res.error }));
      return res;
    }
    // Each row (❤️ Likes included) is tagged with ITS account: the right
    // token follows the playlist all the way to the track downloads
    const rows = res.playlists.map(p => ({ ...p, acctIdx, acctId: res.accountId ?? null }));
    this.scAcctIdx = acctIdx;
    this.scAcctId = res.accountId ?? null;
    this.scAccountsView = false;
    this.scPlaylistsByAcct[acctIdx] = rows;
    this.scTracks = rows;
    this.scPlaylists = rows;
    this.scTitle = i18n('sc_user_playlists_title', { user: res.username });
    this.setMode('sc');
    this.selection = 0;
    this.applyFilter();
    this.cb.onStatus(i18n('sc_user_playlists_status', { n: rows.length, user: res.username }));
    return res;
  }

  // The requested account's LIKED tracks, presented as a playlist
  async loadScLikes(acctIdx = 0) {
    this.cb.onStatus(i18n('sc_fetching_likes'));
    const res = await window.api.scMyLikes(acctIdx);
    if (!res.ok) {
      this.cb.onStatus(i18n('sc_error', { error: res.error }));
      return false;
    }
    const switching = this.scAcctIdx !== acctIdx;
    this.scAcctIdx = acctIdx;
    this.scAcctId = res.accountId ?? null;
    this.scAccountsView = false;
    // ⬅ must fall back to THIS account's playlists (or nothing if unknown)
    if (this.scPlaylistsByAcct[acctIdx]) this.scPlaylists = this.scPlaylistsByAcct[acctIdx];
    else if (switching) this.scPlaylists = null;
    this.scTracks = res.tracks.map(t => ({
      ...t,
      sc: true,
      acctIdx,
      acctId: res.accountId ?? null,
      bpm: null,
      beatOffset: null,
      analyzed: false,
      path: null
    }));
    for (const t of this.scTracks) this._fromCache(t);
    this._queueScWaves(this.scTracks);
    // In b2b, say WHOSE likes these are — solo keeps the historical label
    this.scTitle = (this.scAccountCount >= 2 && res.username)
      ? i18n('sc_user_likes_title', { user: res.username })
      : '❤ Likes';
    this.setMode('sc');
    this.selection = 0;
    this.applyFilter();
    this.cb.onStatus(i18n('sc_likes_status', { n: this.scTracks.length }));
    return true;
  }

  selectedTrack() {
    return this.filtered[this.selection] || null;
  }

  // Track COVER ART: read once (file tags or SoundCloud
  // artwork), shrunk to 64 px and stored in the cache — null is also
  // stored (a file without cover art is not re-read on every load)
  async coverFor(track) {
    const key = trackKey(track);
    const c = this.cache[key];
    // Only the POSITIVE cache is trusted: a stored null is
    // retried (artwork can show up later, e.g. SC artwork)
    if (c && c.cover) return c.cover;
    // SoundCloud: the online ARTWORK first — the downloaded mp3 in the
    // cache has no tags, it was hiding the cover art
    const src = (track.sc && track.artwork) ? track.artwork : (track.path || track.artwork || null);
    let url = null;
    if (src) {
      try {
        const pic = await window.api.readCover(src);
        if (pic) {
          url = await new Promise((resolve) => {
            const im = new Image();
            im.onload = () => {
              const cv = document.createElement('canvas');
              cv.width = 64;
              cv.height = 64;
              const g = cv.getContext('2d');
              const s = Math.max(64 / im.width, 64 / im.height);
              g.drawImage(im, (64 - im.width * s) / 2, (64 - im.height * s) / 2,
                im.width * s, im.height * s);
              resolve(cv.toDataURL('image/jpeg', 0.78));
            };
            im.onerror = () => resolve(null);
            im.src = `data:${pic.format};base64,${pic.data}`;
          });
        }
      } catch { /* no cover art */ }
    }
    const entry = this.cache[key] || { v: 2 };
    entry.cover = url;
    this.cache[key] = entry;
    this._scheduleSave();
    return url;
  }

  _playing() {
    return !!this.cb.canAnalyze && !this.cb.canAnalyze();
  }

  // Waits until no deck plays (false: no longer wanted meanwhile)
  async _quiet(stale) {
    while (this._playing()) {
      await pause(1500);
      if (stale()) return false;
    }
    return !stale();
  }

  // What the engine finds in a file: { duration, preview, tempo, key } (the
  // last three as asked for, null when there is none), { long: true } beyond
  // maxSeconds, or null: this page has to decode the file
  async _askEngine(path, { preview = false, tempo = false, key = false, maxSeconds = 0 }) {
    if (!engineReads(path)) return null;
    const { lo, hi } = this._range();
    const a = await window.omEngine.analyseFile({
      path, columns: preview ? PREVIEW_W : 0, tempo, key, range: [lo, hi], maxSeconds
    }).catch(() => null);
    if (a && a.error === 'tooLong') return { long: true };
    if (!a || !a.ok) return null;
    return { duration: a.duration, preview: a.preview && drawPreview(a.preview), tempo: a.tempo, key: a.key };
  }

  // The same from this page's own decoder, for the formats the engine does not read
  async _decodeAndMeasure(path, { preview = false, tempo = false, key = false }, stale = () => false) {
    const buffer = await this._decode(path);
    if (stale()) return null;
    const perSecond = Math.max(2, PREVIEW_W / Math.max(1, buffer.duration));
    return {
      duration: buffer.duration,
      tempo: tempo ? await detectBPM(buffer, this._range()) : null,
      preview: preview ? previewFromPeaks(await computeBandPeaks(buffer, perSecond, { fine: false })) : null,
      key: key ? await detectKey(buffer).catch(() => null) : null
    };
  }

  // PARALLEL ANALYSIS: several tracks processed AT THE SAME TIME, one per
  // "lane": a multi-core machine analyzes a library ~3× faster than one at
  // a time. Capped so as not to saturate the RAM with the tracks this page
  // decodes itself (several tens of MB each).
  async _analyzeQueue(scanId) {
    const cores = navigator.hardwareConcurrency || 4;
    const lanes = Math.max(1, Math.min(3, Math.floor(cores / 2)));
    // (what this page decodes goes last: it would hold the others up while a deck plays)
    const list = [true, false].flatMap((mine) => this.tracks.filter((t) => engineReads(t.path) === mine));
    let next = 0;
    const state = { save: Date.now() };
    const nextTrack = () => {
      while (next < list.length) {
        const t = list[next++];
        if (!(t.analyzed && t.preview && !t.previewQ) || (t.musicKey == null && !t.keyTried)) return t;
      }
      return null;
    };
    await Promise.all(
      Array.from({ length: lanes }, (_, lane) => this._analyzeVoie(scanId, nextTrack, state, lane))
    );
    if (scanId === this._scanId) {
      this._analysisStatus(state);
      this._scheduleSave();
    }
  }

  // While a deck is playing, the sound comes first ("the sound lags"): a
  // single lane goes on, with pauses, on files the engine measures in its
  // own low-priority process. Nothing is decoded in this page before
  // playback stops (like Demucs).
  async _analyzeVoie(scanId, nextTrack, state, lane) {
    const stale = () => scanId !== this._scanId;
    for (;;) {
      if (lane && !(await this._quiet(stale))) return;
      const t = nextTrack();
      if (!t || stale()) return;
      const since = performance.now();
      const tooLong = () => {
        // A DJ mix, a recording…: analyzed when loaded on a deck instead
        // (counted as done here: nothing more happens in the background)
        t.analyzed = true;
        t.keyTried = true;
        state.long = (state.long || 0) + 1;
      };
      if (await tooLongForBackground(t).catch(() => false)) {
        if (stale()) return;
        tooLong();
        if (!this._playing()) this._analysisStatus(state);
        continue;
      }
      try {
        const key = trackKey(t);
        const want = { tempo: !t.analyzed, preview: !t.preview || !!t.previewQ, key: (this.cache[key] || {}).musicKey == null };
        let found = await this._askEngine(t.path, { ...want, maxSeconds: LONG_S });
        if (!found) {
          if (!(await this._quiet(stale))) return;
          found = await this._decodeAndMeasure(t.path, want, stale);
        }
        if (stale()) return;
        if (found.long) tooLong();
        else {
          this._storeAnalysis(t, want, found);
          // Save AT MOST every 60 s: the full cache (up to
          // several tens of MB) was written back to disk every 5
          // tracks and fought over the disk head with the files being
          // analyzed. Closing the app is still covered by flushSave().
          if (Date.now() - state.save > 60000) {
            state.save = Date.now();
            this._scheduleSave();
          }
          this.cb.onTrackUpdated(t);
        }
      } catch {
        t.analyzed = true; // unreadable file: don't insist
        t.keyTried = true;
      }
      // (during a mix, the status line is left to what the DJ does)
      if (!this._playing()) this._analysisStatus(state);
      else await pause(Math.max(700, performance.now() - since));
    }
  }

  // The analysis of a track goes into the cache. The entry is read now, not
  // before: the DJ may have set cues or corrected the grid meanwhile
  _storeAnalysis(t, want, found) {
    const key = trackKey(t);
    const prev = this.cache[key] || {};
    const res = found.tempo;
    const keepBpm = !want.tempo || keepsGrid(prev);
    t.duration = found.duration;
    t.bpm = keepBpm ? prev.bpm ?? null : (res ? res.bpm : null);
    t.beatOffset = keepBpm && prev.beatOffset != null ? prev.beatOffset : (res ? res.beatOffset : null);
    const newBeats = keepBpm && prev.beats ? prev.beats : (res ? res.beats : null);
    const newAnchor = !keepBpm && res ? res.barAnchor || 0 : prev.barAnchorAuto || 0;
    if (want.preview) {
      t.preview = found.preview;
      t.previewQ = false;
    }
    // KEY (once per track, kept in the cache)
    let mk = prev.musicKey;
    if (mk == null && want.key) {
      t.keyTried = true;
      if (found.key) mk = found.key.code;
    }
    if (mk != null) t.musicKey = mk;
    t.analyzed = true;
    this.cache[key] = { ...prev, v: ANALYSIS_V, bpm: t.bpm, beatOffset: t.beatOffset, beats: newBeats, barAnchorAuto: newAnchor, duration: t.duration, preview: t.preview, previewQ: false, musicKey: mk ?? null, keyFail: want.key && mk == null };
  }

  _analysisStatus(state) {
    // (only the ANALYSIS is counted: a failed preview on an unreadable file
    // must not show "1 remaining" forever)
    const remaining = this.tracks.filter(x => !x.analyzed).length;
    this.cb.onStatus((remaining
      ? i18n('library_analyzing_status', { n: this.tracks.length, remaining })
      : i18n('library_analysis_done', { n: this.tracks.length })) + this._statusNote(state.long || 0));
  }

  // QUICK PREVIEWS of the files the engine does not read — including DURING
  // the mix (their full analysis, on the other hand, waits until nothing is
  // playing). One track at a time, with a pause in between while playing:
  // the sound always comes first.
  async _previewQueue(scanId) {
    this._previewWant = scanId;
    if (this._previewBusy) return; // the running loop will restart for this folder
    this._previewBusy = true;
    try {
      for (const t of this.tracks) {
        if (scanId !== this._scanId) return;
        if (t.preview || !t.path || engineReads(t.path)) continue;
        if (await tooLongForBackground(t).catch(() => false)) continue; // (see tooLongForBackground)
        if (scanId !== this._scanId) return;
        try {
          const raw = await window.api.readFile(t.path);
          if (scanId !== this._scanId) return;
          const q = await makeQuickPreview(takeDecodeBuffer(raw));
          if (!q || t.preview) continue;
          t.preview = q.url;
          t.previewQ = true;
          if (!t.duration) t.duration = q.duration;
          const key = trackKey(t);
          const c = this.cache[key] || { v: 1 };
          if (!c.preview) {
            c.preview = q.url;
            c.previewQ = true;
            c.previewSrc = 'audio';
            if (!c.duration) c.duration = q.duration;
            this.cache[key] = c;
          }
          this.cb.onTrackUpdated(t);
        } catch { /* unreadable file: the analysis will report it */ }
        await pause(this._playing() ? 700 : 30);
      }
      this._scheduleSave();
    } finally {
      this._previewBusy = false;
      // another folder was opened during the loop: process it
      if (this._previewWant === this._scanId && this._previewWant !== scanId) {
        this._previewQueue(this._scanId);
      }
    }
  }

  // SOUNDCLOUD waveforms (published by SoundCloud, a few KB each)
  _queueScWaves(list) {
    for (const t of list) {
      if (t.sc && t.waveform && !t.preview && !t._waveAsked) {
        t._waveAsked = true;
        this._scWaveQueue.push(t);
      }
    }
    const pump = async () => {
      this._scWaveRunning++;
      try {
        while (this._scWaveQueue.length) {
          const t = this._scWaveQueue.shift();
          if (t.preview) continue;
          const res = await window.api.scWaveform(t.waveform).catch(() => null);
          const url = res && res.ok ? previewFromSamples(res.samples) : null;
          if (!url || t.preview) continue;
          t.preview = url;
          t.previewQ = true;
          const key = trackKey(t);
          const c = this.cache[key] || { v: 1 };
          if (!c.preview) {
            c.preview = url;
            c.previewQ = true;
            c.previewSrc = 'sc';
            this.cache[key] = c;
            this._scheduleSave();
          } else if (c.previewSrc === 'audio' || !c.previewQ) {
            t.preview = c.preview; // the color was already there
          }
          this.cb.onTrackUpdated(t);
        }
      } finally {
        this._scWaveRunning--;
      }
    };
    while (this._scWaveRunning < 4 && this._scWaveQueue.length) pump();
    this._queueScColors(list);
    this._queueScKeys(list);
  }

  // TRUE COLORS (low / mid / high) for SoundCloud tracks
  // already listened to: their full audio is in the cache, the preview
  // is derived from it like for a PC file — including during the mix, one track
  // at a time. (The waveform published by SoundCloud only has amplitude:
  // that is what stayed all blue.) The engine finds the key in the same pass.
  _queueScColors(list) {
    if (!this._scColorQueue) this._scColorQueue = [];
    for (const t of list) {
      const src = (t.sc && t.scId) || (!t.sc && t.path);
      if (src && !t._colorAsked && (!t.preview || t.previewQ)) {
        t._colorAsked = true;
        this._scColorQueue.push(t);
      }
    }
    if (this._scColorRunning) return;
    this._scColorRunning = true;
    (async () => {
      try {
        while (this._scColorQueue.length) {
          const t = this._scColorQueue.shift();
          const key = trackKey(t);
          const c0 = this.cache[key];
          if (c0 && c0.preview && c0.previewSrc === 'audio') {
            if (t.preview !== c0.preview) { t.preview = c0.preview; this.cb.onTrackUpdated(t); }
            continue;
          }
          if (await tooLongForBackground(t).catch(() => false)) continue; // (see tooLongForBackground)
          const p = t.sc ? await window.api.scCachedPath(t.scId).catch(() => null) : t.path;
          if (!p) continue;
          try {
            const found = await this._askEngine(p, { preview: true, key: !(c0 && c0.musicKey != null), maxSeconds: LONG_S });
            if (found && found.long) continue;
            const url = found ? found.preview : (await makeQuickPreview(takeDecodeBuffer(await window.api.readFile(p))) || {}).url;
            const c = this.cache[key] || { v: 1 };
            if (found && found.key && c.musicKey == null) c.musicKey = found.key.code;
            // a real preview (track already loaded onto a deck) keeps priority
            if (url && !(c.preview && !c.previewQ)) {
              c.preview = url;
              c.previewQ = !found;
              c.previewSrc = 'audio';
            }
            if (!c.preview) continue;
            this.cache[key] = c;
            t.preview = c.preview;
            t.previewQ = !!c.previewQ;
            if (c.musicKey != null) t.musicKey = c.musicKey;
            this._scheduleSave();
            this.cb.onTrackUpdated(t);
          } catch { /* unreadable file */ }
          await pause(this._playing() ? 600 : 20);
        }
      } finally {
        this._scColorRunning = false;
      }
    })();
  }

  // KEY of SoundCloud tracks already listened to (full audio in the cache):
  // computed when nothing is playing, once the colors, which bring most of
  // the keys, are done
  _queueScKeys(list) {
    if (!this._scKeyQueue) this._scKeyQueue = [];
    for (const t of list) {
      if (t.sc && t.scId && t.musicKey == null && !t._keyAsked && t.bpm) {
        t._keyAsked = true;
        this._scKeyQueue.push(t);
      }
    }
    if (this._scKeyRunning) return;
    this._scKeyRunning = true;
    (async () => {
      try {
        while (this._scKeyQueue.length) {
          while (this._scColorRunning || this._playing()) await pause(1500);
          const t = this._scKeyQueue.shift();
          if (t.musicKey != null || (t.fullDuration || t.duration || 0) > LONG_S) continue;
          const key = trackKey(t);
          if (this.cache[key] && this.cache[key].musicKey != null) {
            t.musicKey = this.cache[key].musicKey;
            this.cb.onTrackUpdated(t);
            continue;
          }
          const p = await window.api.scCachedPath(t.scId).catch(() => null);
          if (!p) continue;
          try {
            const want = { key: true };
            const { key: k } = await this._askEngine(p, { ...want, maxSeconds: LONG_S }) || await this._decodeAndMeasure(p, want);
            if (!k) continue;
            const c = this.cache[key] || { v: 1 };
            c.musicKey = k.code;
            this.cache[key] = c;
            t.musicKey = k.code;
            this._scheduleSave();
            this.cb.onTrackUpdated(t);
          } catch { /* unreadable file: never mind */ }
        }
      } finally {
        this._scKeyRunning = false;
      }
    })();
  }

  // Real color preview (from the deck's peaks) as soon as a track is
  // loaded — replaces the quick / SoundCloud preview
  setPreviewFromPeaks(track, peaks) {
    const key = trackKey(track);
    const c = this.cache[key] || { v: 1 };
    if (c.preview && !c.previewQ) return;
    const url = previewFromPeaks(peaks);
    if (!url) return;
    c.preview = url;
    c.previewQ = false;
    this.cache[key] = c;
    track.preview = url;
    track.previewQ = false;
    this._scheduleSave();
    this.cb.onTrackUpdated(track);
  }

  async _decode(path) {
    const raw = await window.api.readFile(path);
    const ab = takeDecodeBuffer(raw);
    return this.audioCtx.decodeAudioData(ab);
  }

  // Loads the track (SoundCloud download if needed, then full decode).
  // isCancelled(): another track was requested on this deck in the meantime — we
  // bail out as early as possible (before decoding, before analysis…)
  // openFile(request): the engine reads the file by itself when it can — ONE
  // decode for the sound, the waveform and the analysis, nothing copied
  // through this page (native-engine/track-file.js). Otherwise (null) the file
  // is read and decoded here
  async loadForDeck(track, onProgress, isCancelled = () => false, { openFile = null } = {}) {
    let file = null; // the engine's file, when it is the one decoding
    let known = null; // cache entry the engine was asked with
    const isFresh = (c) => !!c && c.v >= ANALYSIS_V && c.bpm != null;
    const stop = () => {
      if (isCancelled()) {
        if (file) file.cancel();
        const e = new Error('Loading cancelled');
        e.cancelled = true;
        throw e;
      }
    };
    const fetchSc = async () => {
      if (onProgress) onProgress(i18n('sc_downloading'));
      // The account tagged on the track goes with it: its own Go+/private tracks
      const res = await window.api.scFetchTrack(track.scId, scAcctRef(track));
      stop();
      if (!res.ok) throw new Error(res.error);
      track.path = res.path;
      // 30 s preview clip (Go+ track without a subscribed account): WARN, and
      // do not burn a clip's BPM into the analysis cache
      if (res.full === false) {
        track.snippet = true;
        this.cb.onStatus(res.warning || i18n('preview_30s_connect'));
      }
    };
    let fetched = false;
    // No copy yet, or the playback cache's (history, playlists and saved
    // sessions keep its path): main hands over the copy this track's
    // account may play — at once when it is cached — never just the file
    // found at that path (another account's copy, or a preview since)
    if (track.sc && (!track.path || (track.scId && inScCache(track.path)))) {
      await fetchSc();
      fetched = true;
    }
    if (onProgress) onProgress(i18n('reading_file'));
    // A SoundCloud track whose copy is gone or can't be read any more
    // (history and saved sessions keep the cache's path, and the cache
    // empties itself — or that account was removed): fetched again
    // instead of failing
    const refetch = !!(track.sc && track.scId && !fetched);
    // hi-res source? (the native engine keeps it in float32) — not saved with the track
    const setBits = (bits) => {
      if (bits) Object.defineProperty(track, 'bitsPerSample', { value: bits, writable: true, configurable: true, enumerable: false });
    };
    const openInEngine = async () => {
      if (!openFile || !track.path) return null;
      const c = known = this.cache[trackKey(track)] || {};
      const { lo, hi } = this._range();
      // an imported grid is aligned on the audio in the same pass (see below)
      const grid = c.rb && !c.rbAligned && c.bpm != null && c.beats && c.beats.length > 8 ? c.beats : null;
      const f = await openFile({
        path: track.path, tempo: !isFresh(c), key: c.musicKey == null && !track.snippet, range: [lo, hi], imported: grid
      });
      if (f) setBits(f.buffer.bitsPerSample);
      return f;
    };
    const decodeHere = async () => {
      let raw = await window.api.readFile(track.path).catch((err) => {
        if (refetch) return null;
        throw err;
      });
      if (!raw && refetch) {
        stop();
        track.path = null;
        await fetchSc();
        if (onProgress) onProgress(i18n('reading_file'));
        file = await openInEngine();
        if (file) return file.buffer;
        raw = await window.api.readFile(track.path);
      }
      // null: no path, or a file OpenMix doesn't read (not audio — e.g. a
      // Rekordbox entry pointing elsewhere — or OpenMix's own data files)
      if (!raw) throw new Error(i18n('file_not_readable'));
      stop(); // cancelled while reading the file: don't even decode
      setBits(sniffBitsPerSample(raw));
      if (onProgress) onProgress(i18n('decoding'));
      return this.audioCtx.decodeAudioData(takeDecodeBuffer(raw));
    };
    file = await openInEngine();
    stop();
    let buffer = file ? file.buffer : await decodeHere();
    stop();
    let { bpm, beatOffset } = track;
    // Freshness is checked in the central CACHE, not in the track's
    // snapshot (history / playlist entries carried an
    // analyzed:true that blocked re-analysis forever)
    let cachedNow = this.cache[trackKey(track)];
    if (file && !file.want.tempo && !isFresh(cachedNow)) cachedNow = known;
    const fresh = isFresh(cachedNow);
    if (fresh) {
      bpm = cachedNow.bpm;
      beatOffset = cachedNow.beatOffset != null ? cachedNow.beatOffset : beatOffset;
      track.bpm = bpm;
      track.beatOffset = beatOffset;
    }
    if (!fresh || bpm == null) {
      if (onProgress) onProgress(i18n('analyzing_bpm_progress'));
      let res = null;
      if (file) {
        const found = await file.analysis;
        stop();
        if (found) res = found.tempo;
        else {
          // the engine could not read it to the end: decoded here, like any other file
          file = null;
          openFile = null;
          buffer = await decodeHere();
          stop();
        }
      }
      if (!file) res = await detectBPM(buffer, this._range());
      stop();
      const prev = this.cache[trackKey(track)] || {};
      const keepBpm = keepsGrid(prev);
      bpm = keepBpm ? prev.bpm : (res ? res.bpm : null);
      beatOffset = keepBpm && prev.beatOffset != null ? prev.beatOffset : (res ? res.beatOffset : null);
      const newBeats = keepBpm && prev.beats ? prev.beats : (res ? res.beats : null);
      const newAnchor = !keepBpm && res ? res.barAnchor || 0 : prev.barAnchorAuto || 0;
      track.bpm = bpm;
      track.beatOffset = beatOffset;
      track.duration = buffer.duration;
      track.analyzed = true;
      // 30 S PREVIEW CLIP: its grid and BPM are WORTHLESS for the real
      // track — do not burn them into the cache, otherwise the track
      // would stay wrong even after the subscribed account is connected
      if (!track.snippet) {
        this.cache[trackKey(track)] = { ...prev, v: ANALYSIS_V, bpm, beatOffset, beats: newBeats, barAnchorAuto: newAnchor, duration: buffer.duration };
        this._scheduleSave();
      } else {
        track.analyzed = false; // to re-analyze once the full track is obtained
      }
      this.cb.onTrackUpdated(track);
    }
    const cached = this.cache[trackKey(track)] || {};
    // Imported Rekordbox grid: realigned ONCE onto our decoder's
    // timeline (LAME mp3s are ~51 ms apart between decoders — otherwise the
    // beat lines land just next to the kicks)
    if (cached.rb && !cached.rbAligned && cached.beats && cached.beats.length > 8) {
      let aligned = null;
      if (!file) aligned = alignImportedGrid(buffer, cached.beats);
      else if (!file.want.imported) aligned = { beats: cached.beats, shift: 0 }; // just found on this very audio
      else aligned = ((await file.analysis) || {}).imported; // (missing: aligned at the next load)
      stop();
      if (aligned) {
        const { beats: shifted, shift } = aligned;
        if (shift) {
          cached.beats = shifted;
          cached.beatOffset = shifted[0];
          beatOffset = shifted[0];
          track.beatOffset = beatOffset;
        }
        cached.rbAligned = true;
        this.cache[trackKey(track)] = cached;
        this._scheduleSave();
      }
    }
    // KEY: known → right away; otherwise computed IN THE BACKGROUND
    // (the track is playable without waiting) then announced to the deck
    if (cached.musicKey != null) {
      track.musicKey = cached.musicKey;
    } else if (!track.snippet && !isCancelled()) {
      const found = file ? file.analysis.then((a) => a && a.key) : detectKey(buffer);
      found.then((k) => {
        if (!k) return;
        const c = this.cache[trackKey(track)] || { v: 2 };
        c.musicKey = k.code;
        this.cache[trackKey(track)] = c;
        track.musicKey = k.code;
        this._scheduleSave();
        this.cb.onTrackUpdated(track);
        if (this.cb.onKeyDetected) this.cb.onKeyDetected(track, k.code);
      }).catch(() => {});
    }
    return {
      buffer,
      // the waveform (computeBandPeaks' result) the engine is measuring, or
      // null: it is up to the caller
      wave: file ? file.peaks : null,
      bpm,
      beatOffset,
      musicKey: cached.musicKey ?? null,
      hotCues: cached.hotCues || [],
      beats: cached.beats || null,
      gridShift: cached.gridShift || 0,
      // manual GRID takes priority, otherwise the detected anchor (downbeat/phrase)
      barAnchor: cached.barAnchor != null ? cached.barAnchor : (cached.barAnchorAuto || 0)
    };
  }

  // Full track data for the USB export (grid, cues…)
  // (sc: a SoundCloud track — never exported, see export-playlist in main.js)
  exportData(track) {
    const c = this.cache[trackKey(track)] || {};
    return {
      sc: !!track.sc,
      path: track.path || null,
      name: track.name,
      duration: c.duration || track.duration || null,
      bpm: c.bpm || track.bpm || null,
      beats: c.beats || null,
      hotCues: c.hotCues || null
    };
  }

  // Manual shift / anchoring of the dynamic grid (◀ ▶ arrows and GRID)
  setGridMeta(track, { gridShift, barAnchor }) {
    const key = trackKey(track);
    const c = this.cache[key] || { v: ANALYSIS_V };
    if (gridShift != null) c.gridShift = gridShift;
    if (barAnchor != null) c.barAnchor = barAnchor;
    c.manual = true; // manual adjustment: re-analysis must no longer overwrite it
    this.cache[key] = c;
    this._scheduleSave();
  }

  // Full grid replacement (÷2 / ×2 on a dynamic grid)
  setGridData(track, { beats, barAnchor, bpm }) {
    track.bpm = bpm;
    const key = trackKey(track);
    const c = this.cache[key] || { v: ANALYSIS_V };
    c.beats = beats;
    c.barAnchor = barAnchor || 0;
    c.bpm = bpm;
    c.v = ANALYSIS_V;
    c.manualBpm = true;
    this.cache[key] = c;
    this._scheduleSave();
    this.cb.onTrackUpdated(track);
  }

  // Stores the hot cues set on this track
  setHotCues(track, cues) {
    const key = trackKey(track);
    const c = this.cache[key] || { v: 2, bpm: track.bpm, duration: track.duration, beatOffset: track.beatOffset };
    c.hotCues = cues;
    this.cache[key] = c;
    this._scheduleSave();
  }

  // Stores a BPM octave correction (grid ÷2 / ×2) for this track
  setBpmValue(track, bpm) {
    track.bpm = bpm;
    const key = trackKey(track);
    const c = this.cache[key] || { v: ANALYSIS_V, duration: track.duration, beatOffset: track.beatOffset };
    c.bpm = bpm;
    c.v = ANALYSIS_V;
    c.manualBpm = true; // manual correction: preserved across re-analyses
    this.cache[key] = c;
    this._scheduleSave();
    this.cb.onTrackUpdated(track);
  }

  // Stores the manual grid realignment (GRID button) for this track
  setBeatOffset(track, offset) {
    track.beatOffset = offset;
    const key = trackKey(track);
    const c = this.cache[key] || { v: ANALYSIS_V, bpm: track.bpm, duration: track.duration };
    c.beatOffset = offset;
    c.v = ANALYSIS_V;
    c.manualOffset = true; // manual anchoring: preserved, the BPM can still be refined
    this.cache[key] = c;
    this._scheduleSave();
  }

  // FORCED re-analysis: clears manual corrections and redoes everything
  async reanalyze(track) {
    if (!track.path) throw new Error(i18n('load_track_first'));
    const want = { tempo: true, key: true };
    const { tempo: res, key: k, duration } = await this._askEngine(track.path, want) || await this._decodeAndMeasure(track.path, want);
    if (!res) throw new Error(i18n('track_analysis_failed'));
    const key = trackKey(track);
    const c = this.cache[key] || {};
    delete c.manual;
    delete c.manualBpm;
    delete c.manualOffset;
    delete c.gridShift;
    delete c.barAnchor;
    delete c.rb; // explicit re-analysis of the track: start over from our own calculation
    c.v = ANALYSIS_V;
    c.bpm = res.bpm;
    c.beatOffset = res.beatOffset;
    c.beats = res.beats || null;
    c.barAnchorAuto = res.barAnchor || 0;
    c.duration = duration;
    if (k) {
      c.musicKey = k.code;
      track.musicKey = k.code;
    }
    this.cache[key] = c;
    track.bpm = res.bpm;
    track.beatOffset = res.beatOffset;
    track.analyzed = true;
    this._scheduleSave();
    this.cb.onTrackUpdated(track);
    return res;
  }

  // Saves are grouped (800 ms after the last change) and one at a time: a
  // change made while a save runs is saved right after it, with the library
  // as it is then. backup: the library's backup gets the same content (the
  // history was cleared: its entries mustn't stay there). A save that
  // fails is tried again (30 s later, at the next change, at closing).
  _scheduleSave(backup = false) {
    if (this._readOnly) return;
    this._dirty = true;
    if (backup) this._saveBackup = true;
    clearTimeout(this._saveTimer);
    this._saveTimer = setTimeout(() => {
      this._saveTimer = null;
      this._saveNow();
    }, 800);
  }

  async _saveNow() {
    if (this._saving) return this._saving; // (it saves the new changes when it ends)
    this._saving = (async () => {
      while (this._dirty) {
        this._dirty = false;
        const backup = this._saveBackup;
        this._saveBackup = false;
        let ok = false;
        try {
          ok = await window.api.cacheSave(this.cache, backup ? { backup: true } : undefined);
        } catch {
          ok = false;
        }
        if (ok === null) {
          // OpenMix is restarting or deleting its data: not a failure
          this._dirty = true;
          return false;
        }
        if (!ok) {
          this._dirty = true;
          if (backup) this._saveBackup = true;
          this._saveFailed();
          return false;
        }
        if (this._saveError) {
          this._saveError = false;
          if (this.cb.onSaveError) this.cb.onSaveError(false);
        }
      }
      return true;
    })();
    try {
      return await this._saving;
    } finally {
      this._saving = null;
    }
  }

  // Shown once per failure (disk full, file locked…), cleared by the next
  // save that works
  _saveFailed() {
    if (!this._saveError) {
      this._saveError = true;
      if (this.cb.onSaveError) this.cb.onSaveError(true);
    }
    clearTimeout(this._retryTimer);
    this._retryTimer = setTimeout(() => {
      if (this._dirty && !this._saveTimer) this._saveNow();
    }, 30000);
  }

  // On CLOSE: whatever isn't saved yet (a pending save, a change made
  // during the last one, a save that failed) is written SYNCHRONOUSLY —
  // otherwise an adjustment made < 800 ms before quitting was lost. A save
  // still running with everything in it ends on its own: main waits for it.
  flushSave() {
    clearTimeout(this._saveTimer);
    this._saveTimer = null;
    if (this._readOnly || !this._dirty || !window.api.cacheSaveSync) return;
    const backup = this._saveBackup;
    if (window.api.cacheSaveSync(this.cache, backup ? { backup: true } : undefined)) {
      this._dirty = false;
      this._saveBackup = false;
    }
  }

  // Before a restart (it skips beforeunload): what isn't saved goes through
  // main's write queue, after any save still being written
  async flushSaveQueued() {
    clearTimeout(this._saveTimer);
    this._saveTimer = null;
    await this._saveNow();
  }

  // Nothing is saved any more ("Delete all my OpenMix data": OpenMix restarts)
  stopSaving() {
    clearTimeout(this._saveTimer);
    clearTimeout(this._retryTimer);
    this._saveTimer = null;
    this._dirty = false;
    this._readOnly = true;
  }

  // ⚙ Privacy & data — manual cleanup: forgets what the library keeps
  // about files that are gone (their folder is there, the file isn't).
  // Never automatic: an unplugged USB drive is not a deleted file, and
  // main never calls a file gone when its folder can't be reached. Entries
  // holding work done by hand (cues, grid fixes, a BPM set by hand) stay.
  // → { removed, kept, unknown } (unknown: on a drive or folder that isn't
  // there now — left alone)
  async pruneMissing() {
    const keysByPath = new Map();
    for (const k of Object.keys(this.cache)) {
      if (k.startsWith('__') || k.startsWith('sc:')) continue;
      const p = k.split('|')[0];
      if (!p) continue;
      if (!keysByPath.has(p)) keysByPath.set(p, []);
      keysByPath.get(p).push(k);
    }
    if (!keysByPath.size || !window.api.pathsCheck) return { removed: 0, kept: 0, unknown: 0 };
    const res = await window.api.pathsCheck([...keysByPath.keys()]);
    let removed = 0;
    let kept = 0;
    for (const p of (res && res.missing) || []) {
      for (const k of keysByPath.get(p) || []) {
        if (handWork(this.cache[k])) {
          kept++;
        } else {
          delete this.cache[k];
          removed++;
        }
      }
    }
    // (the backup too: what was cleaned up stays gone)
    if (removed) this._scheduleSave(true);
    return { removed, kept, unknown: (res && res.unknown) || 0 };
  }
}
