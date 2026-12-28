// Test tracks of the analysis references (owner: analysis), rendered from a
// small description so that no large WAV file is needed: page.js renders them
// for the JavaScript analysis, tests/analysis/analysis_signals.h renders the
// same samples from the same description (stored in each <case>.json). Only
// + - * / and floor are used on the samples, which every IEEE machine rounds
// alike; a checksum of the samples proves that both sides analyzed the same
// signal. Any change here must be made in analysis_signals.h too.

const TWO_PI = 6.283185307179586;
const S3 = -1 / 6, S5 = 1 / 120, S7 = -1 / 5040, S9 = 1 / 362880, S11 = -1 / 39916800;

// sin(2 pi x), Taylor series on a quarter of a turn
function sine(turns) {
  let x = turns - Math.floor(turns + 0.5);
  if (x > 0.25) x = 0.5 - x;
  else if (x < -0.25) x = -0.5 - x;
  const a = x * TWO_PI;
  const b = a * a;
  return a * (1 + b * (S3 + b * (S5 + b * (S7 + b * (S9 + b * S11)))));
}

// Layers: { type, left, right, length (s), times (s), ... }
//  drum   f0 -> f1 (Hz) sweep of time constant tc (s), squared decay
//  noise  xorshift32 noise from `seed`, cubed decay
//  tone   sum of the `freqs` (Hz), linear fades of `ramp` seconds
function synthesize(spec) {
  const { rate, frames } = spec;
  const L = new Float32Array(frames);
  const R = new Float32Array(frames);
  for (const y of spec.layers) {
    let s = y.seed | 0;
    const len = Math.floor(y.length * rate);
    for (const t of y.times) {
      const start = Math.floor(t * rate + 0.5);
      for (let n = 0; n < len; n++) {
        const u = n / rate;
        let v = 0;
        if (y.type === 'drum') {
          const e = 1 - n / len;
          v = e * e * sine(y.f1 * u + ((y.f0 - y.f1) * u) / (1 + u / y.tc));
        } else if (y.type === 'noise') {
          s ^= s << 13;
          s ^= s >>> 17;
          s ^= s << 5;
          const e = 1 - n / len;
          v = e * e * e * (s / 2147483648);
        } else {
          for (const f of y.freqs) v += sine(f * u);
          v *= Math.min(1, n / (y.ramp * rate), (len - n) / (y.ramp * rate));
        }
        const i = start + n;
        if (i < 0 || i >= frames) continue;
        L[i] += y.left * v;
        R[i] += y.right * v;
      }
    }
  }
  return [L, R];
}

// FNV-1a over the 32-bit words of the samples
function checksum(channels) {
  let h = 0x811c9dc5 | 0;
  for (const c of channels) {
    const words = new Uint32Array(c.buffer, c.byteOffset, c.length);
    for (let i = 0; i < words.length; i++) h = Math.imul(h ^ words[i], 16777619);
  }
  return h >>> 0;
}

// ---------------------------------------------------------------------------
// Cases
// ---------------------------------------------------------------------------
const hz = (midi) => 440 * Math.pow(2, (midi - 69) / 12);
const every = (from, step, to) => {
  const out = [];
  for (let k = 0; from + k * step < to; k++) out.push(from + k * step);
  return out;
};
const outside = (times, a, b) => times.filter((t) => t < a || t >= b);

const kick = (times, amp = 0.8, more = {}) => ({ type: 'drum', left: amp, right: amp, length: 0.28, f0: 180, f1: 48, tc: 0.018, times, ...more });
const snare = (times, amp = 0.35) => [
  { type: 'noise', left: amp, right: amp * 0.8, length: 0.14, seed: 0x2545f491, times },
  { type: 'drum', left: amp * 0.7, right: amp * 0.7, length: 0.1, f0: 260, f1: 190, tc: 0.02, times }
];
const hat = (times, amp = 0.16, seed = 0x1b873593) => ({ type: 'noise', left: amp * 0.7, right: amp, length: 0.05, seed, times });
const bass = (times, midi, length, amp = 0.3) => ({ type: 'tone', left: amp, right: amp, length, ramp: 0.004, freqs: [hz(midi), hz(midi + 12)], times });
const chord = (times, midis, length, amp = 0.05, cents = 0) => ({
  type: 'tone', left: amp, right: amp * 0.9, length, ramp: 0.05, freqs: midis.map((m) => hz(m + cents / 100)), times
});

// Four chords, eight beats each, over the whole track
function progression(t0, beat, seconds, chords, amp, cents) {
  return chords.map((midis, i) => chord(every(t0 + i * 8 * beat, chords.length * 8 * beat, seconds), midis, 8 * beat, amp, cents));
}
const A_MINOR = [[57, 60, 64, 69], [53, 57, 60, 65], [48, 55, 60, 64], [55, 59, 62, 67]];   // Am F C G
const E_MAJOR = [[52, 56, 59, 64], [57, 61, 64, 69], [59, 63, 66, 71], [52, 59, 64, 68]];   // E A B E

function fourOnTheFloor(bpm, t0, seconds, o = {}) {
  const beat = 60 / bpm;
  return [
    kick(every(t0, beat, seconds), o.kick),
    ...snare(every(t0 + beat, 2 * beat, seconds), o.snare),
    hat(every(t0 + beat / 2, beat, seconds), o.hat),
    bass(every(t0 + beat / 2, beat, seconds), 33, beat * 0.4, o.bass),
    ...progression(t0, beat, seconds, o.chords || A_MINOR, o.pad, o.cents)
  ];
}

// Deterministic jitter of a human drummer (s)
function jitter(times, amount, seed) {
  let s = seed | 0;
  return times.map((t) => {
    s ^= s << 13;
    s ^= s >>> 17;
    s ^= s << 5;
    return t + amount * (s / 2147483648);
  });
}

// Beat times of a tempo that goes from bpm0 to bpm1, then keeps swaying
function drifting(bpm0, bpm1, t0, seconds) {
  const out = [];
  for (let t = t0; t < seconds;) {
    out.push(t);
    const x = t / seconds;
    t += 60 / (bpm0 + (bpm1 - bpm0) * x + 1.5 * Math.sin(9 * x));
  }
  return out;
}

function track(name, rate, seconds, layers, o = {}) {
  return {
    name,
    range: o.range || null,
    imported: o.imported || [],
    spec: { rate, channels: o.channels || 2, frames: Math.floor(seconds * rate), layers }
  };
}

const CASES = [
  () => {
    // the reference club track, with imported grids shifted by other decoders
    const grid = every(0.35, 60 / 128, 75);
    const imported = [0.026, -0.051, 0.002, 0.1].map((d) => grid.map((t) => Math.round((t + d) * 1000) / 1000).filter((t) => t >= 0));
    imported.push(grid.slice(0, 7));
    return track('house-128', 44100, 75, fourOnTheFloor(128, 0.35, 75), { imported });
  },
  () => {
    // breaks without kick, swung hats
    const s = 100.123, beat = 60 / 124;
    const layers = fourOnTheFloor(124, 1.2, s);
    layers[0].times = outside(outside(layers[0].times, 30, 45), 70, 72);
    layers[4].times = outside(layers[4].times, 28, 46);
    layers.push(hat(every(1.2 + beat * 0.62, beat, s), 0.12, 0x5bd1e995));
    return track('breaks-124', 48000, s, layers);
  },
  () => {
    const s = 61.7, bar = 4 * 60 / 174;
    return track('dnb-174', 44100, s, [
      kick(every(0.1, bar, s)), kick(every(0.1 + bar * 0.625, bar, s), 0.7),
      ...snare(every(0.1 + bar * 0.25, bar / 2, s), 0.5),
      hat(every(0.1, bar / 8, s), 0.1),
      ...progression(0.1, bar / 4, s, E_MAJOR)
    ]);
  },
  () => track('hard-190', 44100, 52, fourOnTheFloor(190, 0.05, 52)),
  () => track('hard-190-wide', 44100, 52, fourOnTheFloor(190, 0.05, 52), { range: { lo: 100, hi: 200 } }),
  () => track('slow-70', 44100, 66, fourOnTheFloor(70, 0.8, 66, { chords: E_MAJOR })),
  () => {
    const s = 83, times = drifting(118, 126, 0.4, s);
    return track('drift', 44100, s, [
      kick(times), ...snare(times.filter((_, k) => k % 2 === 1)),
      hat(times.map((t) => t + 0.24)), ...progression(0.4, 0.5, s, A_MINOR)
    ]);
  },
  () => {
    const s = 72, beat = 60 / 103;
    const times = jitter(every(0.5, beat, s), 0.012, 0x3c6ef372);
    return track('live-103', 44100, s, [
      kick(times.filter((_, k) => k % 4 !== 3)), ...snare(times.filter((_, k) => k % 2 === 1)),
      hat(jitter(every(0.5, beat / 2, s), 0.01, 0x510e527f), 0.1),
      bass(jitter(every(0.5 + beat * 0.75, beat * 2, s), 0.015, 0x1f83d9ab), 36, 0.2)
    ]);
  },
  () => track('mono-132', 22050, 64, fourOnTheFloor(132, 0.2, 64), {
    channels: 1,
    imported: [every(0.2 + 0.0512, 60 / 132, 64)]
  }),
  () => track('hires-130.5', 96000, 41.3, fourOnTheFloor(130.5, 0.6, 41.3)),
  () => track('fraction-127.3', 44100, 70, fourOnTheFloor(127.3, 0.15, 70)),
  () => {
    // dotted kicks pull the autocorrelation to 96 or 108
    const s = 70, beat = 60 / 144;
    return track('dotted-144', 44100, s, [
      kick(every(0.3, beat * 1.5, s)), hat(every(0.3, beat, s), 0.3), hat(every(0.3, beat / 2, s), 0.1, 0x5bd1e995),
      ...snare(every(0.3 + beat, beat * 4, s), 0.4)
    ]);
  },
  () => track('few-onsets', 44100, 29, fourOnTheFloor(120, 0.5, 29)),   // no sweep under 30 s
  () => track('fast-short-200', 44100, 24, [kick(every(0.2, 0.3, 24)), hat(every(0.35, 0.3, 24))]),
  () => track('too-short', 44100, 4, fourOnTheFloor(120, 0.1, 4)),
  () => track('silence', 44100, 41, []),
  () => track('noise', 44100, 45, [{ type: 'noise', left: 0.4, right: 0.3, length: 45, seed: 0x1234567, times: [0] }]),
  () => track('long-120', 11025, 930, [
    kick(every(0.25, 0.5, 930)), hat(every(0.5, 0.5, 930)),
    ...progression(0.25, 0.5, 930, A_MINOR)
  ]),
  () => {
    // opposite channels cancel in the mono folds, not in the filters
    const layers = fourOnTheFloor(126, 0.3, 48);
    for (const y of layers) if (y.type === 'tone') y.right = -y.left;
    layers[0].right = layers[0].left * 0.5;
    return track('antiphase', 44100, 48, layers);
  },
  () => track('loud', 48000, 47.77, fourOnTheFloor(138, 0.45, 47.77, { kick: 2.4, snare: 1.2, pad: 0.2 })),
  () => track('quiet', 44100, 47, fourOnTheFloor(122, 0.45, 47, { kick: 3e-5, snare: 1e-5, hat: 5e-6, bass: 1e-5, pad: 2e-6 })),
  () => track('detuned', 44100, 60, fourOnTheFloor(125, 0.2, 60, { cents: -32, chords: E_MAJOR, kick: 0.4, bass: 0 })),
  () => track('rate-8k', 8000, 50, fourOnTheFloor(120, 0.3, 50)),
  () => track('rate-16k', 16000, 50, fourOnTheFloor(120, 0.3, 50)),
  () => track('rate-32k', 32000, 45.01, fourOnTheFloor(121, 0.3, 45)),
  () => track('rate-192k', 192000, 33.3, fourOnTheFloor(129, 0.3, 33.3)),
  () => track('piano', 44100, 40, progression(0, 0.5, 40, A_MINOR, 0.12)),   // no drum at all
  () => track('one-frame', 44100, 1.5 / 44100, [{ type: 'tone', left: 1, right: 1, length: 1, ramp: 1e-9, freqs: [11025], times: [-1 / 44100] }]),
  () => track('three-frames', 44100, 3.5 / 44100, [{ type: 'noise', left: 1, right: 0.5, length: 1, seed: 77, times: [0] }])
];

module.exports = { sine, synthesize, checksum, CASES };
