// References of the track analysis (owner: analysis), computed inside the
// hidden page of make_analysis_goldens.js by the ORIGINAL sources: bpm.js,
// key.js and waveform.js are imported from src/js, never copied. For every
// case of signals.js it writes, in the output folder:
//   <case>.json        description and checksum of the signal, results of
//                      detectBPM, detectKey and alignImportedGrid, time taken
//                      by each function (ms)
//   <case>.bands.f32   low, mid and high of computeBandPeaks, one after the
//                      other (float32)
// and manifest.json (case list, Chromium version).
const fs = require('fs');
const path = require('path');
const { pathToFileURL } = require('url');
const { ipcRenderer } = require('electron');
const { synthesize, checksum, CASES } = require('./signals.js');

const q = new URLSearchParams(location.search);
const OUT = q.get('out');
const ROOT = q.get('root');
const ONLY = q.get('only') || '';
const log = (m) => ipcRenderer.send('log', m);

async function timed(fn) {
  const t0 = performance.now();
  const value = await fn();
  return { value, ms: Math.round((performance.now() - t0) * 10) / 10 };
}

async function renderCase(c, mods) {
  const { spec } = c;
  const channels = synthesize(spec).slice(0, spec.channels);
  const buffer = new AudioBuffer({ length: spec.frames, numberOfChannels: spec.channels, sampleRate: spec.rate });
  channels.forEach((d, i) => buffer.copyToChannel(d, i));
  const tempo = await timed(() => mods.bpm.detectBPM(buffer, c.range));
  const key = await timed(() => mods.key.detectKey(buffer));
  const bands = await timed(() => mods.waveform.computeBandPeaks(buffer, 400, { fine: false }));
  const { low, mid, high } = bands.value;
  const raw = new Float32Array(low.length * 3);
  raw.set(low, 0);
  raw.set(mid, low.length);
  raw.set(high, low.length * 2);
  fs.writeFileSync(path.join(OUT, `${c.name}.bands.f32`), Buffer.from(raw.buffer));
  fs.writeFileSync(path.join(OUT, `${c.name}.json`), JSON.stringify({
    name: c.name,
    spec,
    checksum: checksum(channels),
    range: c.range,
    tempo: tempo.value,
    key: key.value,
    bins: low.length,
    imported: c.imported.map((beats) => ({ beats, result: mods.bpm.alignImportedGrid(buffer, beats) })),
    ms: { tempo: tempo.ms, key: key.ms, bands: bands.ms }
  }));
  const t = tempo.value, k = key.value;
  log(`${c.name}: ${t ? `${t.bpm} BPM, ${t.beats ? t.beats.length : 0} beats, ${t.rigid ? 'rigid' : 'dynamic'}, q ${t.q}` : 'no tempo'}; ` +
    `${k ? `key ${k.code} (${k.confidence.toFixed(3)}, tuning ${k.tuning.toFixed(2)})` : 'no key'}; ` +
    `tempo ${tempo.ms} ms, key ${key.ms} ms, bands ${bands.ms} ms`);
}

(async () => {
  try {
    const load = (file) => import(pathToFileURL(path.join(ROOT, 'src', 'js', file)).href);
    const mods = { bpm: await load('bpm.js'), key: await load('key.js'), waveform: await load('waveform.js') };
    const names = [];
    for (const make of CASES) {
      const c = make();
      if (ONLY && !c.name.includes(ONLY)) continue;
      await renderCase(c, mods);
      names.push(c.name);
    }
    if (!ONLY) {
      fs.writeFileSync(path.join(OUT, 'manifest.json'), JSON.stringify({
        suite: 'analysis',
        generator: 'native/engine/tests/analysis/goldens/make_analysis_goldens.js',
        chrome: process.versions.chrome,
        electron: process.versions.electron,
        cases: names
      }, null, 1));
    }
    ipcRenderer.send('done', { ok: true, cases: names.length });
  } catch (e) {
    ipcRenderer.send('done', { ok: false, error: String((e && e.stack) || e) });
  }
})();
