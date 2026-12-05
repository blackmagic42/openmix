// OpenMix Studio: SAMPLES. Any sound of a sample channel (an imported mp3 /
// wav / flac..., a sound of the built-in kit, a sampler pad) can be adjusted:
// start and end (trim), fades, gain, normalize, reverse, tuning. The channel
// keeps the adjustments (its `edit`), never a changed file: renderSample()
// builds the sound the engine plays from the untouched source, so every
// adjustment can be changed again later.
//
// Pure functions on AudioBuffer-like objects (length, numberOfChannels,
// sampleRate, copyFromChannel / copyToChannel / getChannelData): no DOM here.

export const DEFAULT_EDIT = { start: 0, end: 1, fadeIn: 0, fadeOut: 0, gain: 1, tune: 0, reverse: false, normalize: false };
export const MIN_FRAMES = 64;       // shortest sound left by the trim
export const PEAK_BUCKET = 256;     // frames per bucket of the drawing peaks

const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));
const num = (v, lo, hi, def) => (Number.isFinite(v) ? clamp(v, lo, hi) : def);

/** A valid edit from anything saved (missing fields = no change). */
export function sanitizeEdit(raw) {
  const e = raw && typeof raw === 'object' ? raw : {};
  let start = num(e.start, 0, 1, 0);
  let end = num(e.end, 0, 1, 1);
  if (end <= start) { start = 0; end = 1; }
  return {
    start, end, fadeIn: num(e.fadeIn, 0, 30, 0), fadeOut: num(e.fadeOut, 0, 30, 0), gain: num(e.gain, 0, 4, 1),
    tune: Math.round(num(e.tune, -2400, 2400, 0)), reverse: !!e.reverse, normalize: !!e.normalize
  };
}

/** Nothing is changed: the source itself can be played. */
export function isIdentity(edit) {
  return edit.start <= 0 && edit.end >= 1 && !edit.fadeIn && !edit.fadeOut && edit.gain === 1 && !edit.tune && !edit.reverse && !edit.normalize;
}

/** The frames [a, b) of the source an edit keeps. */
export function editRange(src, edit) {
  const len = src.length;
  let a = Math.floor(clamp(edit.start, 0, 1) * len);
  let b = Math.ceil(clamp(edit.end, 0, 1) * len);
  if (b - a < MIN_FRAMES) {
    b = Math.min(len, a + MIN_FRAMES);
    a = Math.max(0, b - MIN_FRAMES);
  }
  return [a, b];
}

/**
 * The sound the engine plays: the kept part of the source, reversed, faded,
 * normalized and scaled as asked. The tuning is carried by the sample rate
 * (the engine plays a buffer at its own rate: a higher rate = a higher
 * pitch), so nothing is resampled here. make({ length, numberOfChannels,
 * sampleRate }) builds the result (default: a real AudioBuffer).
 */
export function renderSample(src, edit, make = (o) => new AudioBuffer(o)) {
  const [a, b] = editRange(src, edit);
  const n = b - a;
  const channels = Math.min(2, src.numberOfChannels);
  const rate = clamp(Math.round(src.sampleRate * Math.pow(2, (edit.tune || 0) / 1200)), 3000, 768000);
  const out = make({ length: n, numberOfChannels: channels, sampleRate: rate });
  const data = [];
  let peak = 0;
  for (let c = 0; c < channels; c++) {
    const d = new Float32Array(n);
    src.copyFromChannel(d, c, a);
    if (edit.reverse) d.reverse();
    if (edit.normalize) for (let i = 0; i < n; i++) { const v = Math.abs(d[i]); if (v > peak) peak = v; }
    data.push(d);
  }
  const g = (Number.isFinite(edit.gain) ? edit.gain : 1) * (edit.normalize && peak > 0 ? 0.98 / peak : 1);
  // fades in seconds of the SOURCE (what the editor shows), never longer than the sound
  let fi = Math.round((edit.fadeIn || 0) * src.sampleRate);
  let fo = Math.round((edit.fadeOut || 0) * src.sampleRate);
  if (fi + fo > n) {
    const k = n / (fi + fo);
    fi = Math.floor(fi * k);
    fo = Math.floor(fo * k);
  }
  for (let c = 0; c < channels; c++) {
    const d = data[c];
    if (g !== 1) for (let i = 0; i < n; i++) d[i] *= g;
    for (let i = 0; i < fi; i++) d[i] *= i / fi;
    for (let i = 0; i < fo; i++) d[n - 1 - i] *= i / fo;
    out.copyToChannel(d, c);
  }
  return out;
}

/** Drawing peaks of a source: min / max of the mono mix per PEAK_BUCKET frames. */
export function buildPeaks(src) {
  const len = src.length;
  const buckets = Math.ceil(len / PEAK_BUCKET);
  const min = new Float32Array(buckets);
  const max = new Float32Array(buckets);
  const l = src.getChannelData(0);
  const r = src.numberOfChannels > 1 ? src.getChannelData(1) : null;
  for (let k = 0; k < buckets; k++) {
    let lo = 1, hi = -1;
    const end = Math.min(len, (k + 1) * PEAK_BUCKET);
    for (let i = k * PEAK_BUCKET; i < end; i++) {
      const v = r ? (l[i] + r[i]) * 0.5 : l[i];
      if (v < lo) lo = v;
      if (v > hi) hi = v;
    }
    min[k] = lo;
    max[k] = hi;
  }
  return { min, max, mono: r ? null : l, left: l, right: r };
}

/** The zero crossing of the left channel nearest to `frame`, within `range` frames (else `frame`). */
export function nearestZeroCrossing(src, frame, range = 256) {
  const d = src.getChannelData(0);
  const len = d.length;
  const f = clamp(Math.round(frame), 1, len - 1);
  for (let k = 0; k <= range; k++) {
    for (const i of [f + k, f - k]) {
      if (i < 1 || i >= len) continue;
      if ((d[i - 1] <= 0 && d[i] > 0) || (d[i - 1] >= 0 && d[i] < 0)) return i;
    }
  }
  return f;
}

/** "1.234 s" / "56 ms". */
export function formatTime(sec) {
  return sec >= 1 ? `${sec.toFixed(3)} s` : `${Math.round(sec * 1000)} ms`;
}
