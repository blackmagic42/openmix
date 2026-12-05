// OpenMix: the built-in drum kit of the step sequencer (sequencer.js). Eight
// short sounds computed here, sample by sample, from sines and filtered noise:
// no sample file, nothing downloaded, the same sound on every launch (the
// noise comes from a seeded generator). Each one is a mono AudioBuffer the
// sampler of the native engine plays like any pad sound.

export const KIT_RATE = 48000;

// The sounds, in the order of the sequencer's default rows.
export const KIT_SOUNDS = ['kick', 'snare', 'clap', 'hat', 'openhat', 'tom', 'rim', 'shaker'];

// Deterministic white noise in [-1, 1) (xorshift32).
function noiseSource(seed) {
  let x = seed >>> 0 || 1;
  return () => {
    x ^= x << 13; x >>>= 0;
    x ^= x >>> 17;
    x ^= x << 5; x >>>= 0;
    return x / 2147483648 - 1;
  };
}

// One-pole high-pass, in place (cutoff in Hz).
function highPass(buf, hz) {
  const a = 1 / (1 + 2 * Math.PI * hz / KIT_RATE);
  let prevIn = 0;
  let prevOut = 0;
  for (let i = 0; i < buf.length; i++) {
    const v = buf[i];
    prevOut = a * (prevOut + v - prevIn);
    prevIn = v;
    buf[i] = prevOut;
  }
}

// Band-pass biquad (RBJ cookbook, constant peak gain), in place.
function bandPass(buf, hz, q) {
  const w = 2 * Math.PI * hz / KIT_RATE;
  const alpha = Math.sin(w) / (2 * q);
  const a0 = 1 + alpha;
  const b0 = alpha / a0;
  const b2 = -alpha / a0;
  const a1 = -2 * Math.cos(w) / a0;
  const a2 = (1 - alpha) / a0;
  let x1 = 0; let x2 = 0; let y1 = 0; let y2 = 0;
  for (let i = 0; i < buf.length; i++) {
    const x = buf[i];
    const y = b0 * x + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1; x1 = x; y2 = y1; y1 = y;
    buf[i] = y;
  }
}

// Scales to the given peak and fades the last 3 ms out (no click at the end).
function finish(buf, peak) {
  let max = 0;
  for (let i = 0; i < buf.length; i++) max = Math.max(max, Math.abs(buf[i]));
  const g = max > 0 ? peak / max : 0;
  const fade = Math.min(buf.length, Math.round(0.003 * KIT_RATE));
  for (let i = 0; i < buf.length; i++) {
    const left = buf.length - 1 - i;
    buf[i] *= g * (left < fade ? left / fade : 1);
  }
  return buf;
}

const sec = (s) => Math.round(s * KIT_RATE);

const SYNTH = {
  // a sine falling from 155 to 45 Hz, with a short click
  kick() {
    const b = new Float32Array(sec(0.42));
    let phase = 0;
    for (let i = 0; i < b.length; i++) {
      const t = i / KIT_RATE;
      phase += 2 * Math.PI * (45 + 110 * Math.exp(-t / 0.035)) / KIT_RATE;
      b[i] = Math.sin(phase) * Math.exp(-t / 0.16) + 0.25 * Math.exp(-t / 0.002) * (i % 2 ? -1 : 1);
    }
    return finish(b, 0.9);
  },
  // two sines of the drum head and high-passed noise of the snares
  snare() {
    const n = sec(0.26);
    const noise = new Float32Array(n);
    const rnd = noiseSource(0x51a7e);
    for (let i = 0; i < n; i++) noise[i] = rnd() * Math.exp(-(i / KIT_RATE) / 0.085);
    highPass(noise, 1400);
    const b = new Float32Array(n);
    for (let i = 0; i < n; i++) {
      const t = i / KIT_RATE;
      const body = (Math.sin(2 * Math.PI * 185 * t) + 0.6 * Math.sin(2 * Math.PI * 330 * t)) * Math.exp(-t / 0.05);
      b[i] = 0.55 * body + noise[i];
    }
    return finish(b, 0.8);
  },
  // three quick bursts of band-passed noise, then a tail
  clap() {
    const n = sec(0.28);
    const b = new Float32Array(n);
    const rnd = noiseSource(0xc1a9);
    for (let i = 0; i < n; i++) {
      const t = i / KIT_RATE;
      let env = 0;
      for (const start of [0, 0.011, 0.022]) if (t >= start) env = Math.max(env, Math.exp(-(t - start) / 0.004));
      if (t >= 0.03) env = Math.max(env, 0.8 * Math.exp(-(t - 0.03) / 0.075));
      b[i] = rnd() * env;
    }
    bandPass(b, 1250, 1.1);
    return finish(b, 0.8);
  },
  hat() {
    const n = sec(0.07);
    const b = new Float32Array(n);
    const rnd = noiseSource(0x4a7);
    for (let i = 0; i < n; i++) b[i] = rnd() * Math.exp(-(i / KIT_RATE) / 0.018);
    highPass(b, 7000);
    highPass(b, 7000);
    return finish(b, 0.5);
  },
  openhat() {
    const n = sec(0.36);
    const b = new Float32Array(n);
    const rnd = noiseSource(0x0be7);
    for (let i = 0; i < n; i++) b[i] = rnd() * Math.exp(-(i / KIT_RATE) / 0.13);
    highPass(b, 6500);
    highPass(b, 6500);
    return finish(b, 0.5);
  },
  tom() {
    const b = new Float32Array(sec(0.38));
    let phase = 0;
    for (let i = 0; i < b.length; i++) {
      const t = i / KIT_RATE;
      phase += 2 * Math.PI * (82 + 60 * Math.exp(-t / 0.06)) / KIT_RATE;
      b[i] = Math.sin(phase) * Math.exp(-t / 0.15);
    }
    return finish(b, 0.8);
  },
  rim() {
    const b = new Float32Array(sec(0.05));
    for (let i = 0; i < b.length; i++) {
      const t = i / KIT_RATE;
      b[i] = (Math.sin(2 * Math.PI * 1720 * t) + 0.7 * Math.sin(2 * Math.PI * 930 * t)) * Math.exp(-t / 0.009);
    }
    return finish(b, 0.7);
  },
  // band-passed noise that swells for 15 ms, then dies
  shaker() {
    const n = sec(0.11);
    const b = new Float32Array(n);
    const rnd = noiseSource(0x5ba4e);
    for (let i = 0; i < n; i++) {
      const t = i / KIT_RATE;
      b[i] = rnd() * Math.min(1, t / 0.015) * Math.exp(-Math.max(0, t - 0.015) / 0.03);
    }
    bandPass(b, 5200, 0.9);
    return finish(b, 0.45);
  }
};

/** The samples of one kit sound (Float32Array, mono, KIT_RATE), or null. */
export function synthKitSound(id) {
  return SYNTH[id] ? SYNTH[id]() : null;
}

/**
 * Builds the kit: { id: AudioBuffer }. makeBuffer(length, sampleRate) returns
 * an AudioBuffer-like object with copyToChannel (default: a real AudioBuffer).
 */
export function buildKit(makeBuffer = (length, sampleRate) => new AudioBuffer({ length, numberOfChannels: 1, sampleRate })) {
  const kit = {};
  for (const id of KIT_SOUNDS) {
    const data = synthKitSound(id);
    const buffer = makeBuffer(data.length, KIT_RATE);
    buffer.copyToChannel(data, 0);
    kit[id] = buffer;
  }
  return kit;
}
